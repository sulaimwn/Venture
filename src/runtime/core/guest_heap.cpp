#include "core/guest_heap.h"
#include "core/alloc_failure.h"
#include "core/os_quit.h"
#include "core/thread.h"
#include "common/environment.h"
#include "core/low_address_space.h"
#include "common/log.h"
#include "platform/memory.h"
#include <mimalloc.h>
#include <algorithm>
#include <array>
#include <atomic>
#include <cstring>
#include <map>
#include <mutex>
#include <unordered_map>
#include <utility>

#ifdef _WIN32
// mimalloc's static library registers its thread-exit callback with MSVC
// section pragmas (prim/windows/prim.c), which clang ignores for MinGW: the
// callback lands outside the TLS callback array and _mi_thread_done never
// runs, so every exited host thread kept its mimalloc thread data and
// segments. .CRT$XLY sorts after the C runtime's callback, so this runs after
// thread_local destructors (the guest heap's among them), as mimalloc's own
// "post" callback would.
namespace {
void __stdcall mimalloc_thread_exit(void*, unsigned long reason, void*) {
  constexpr unsigned long thread_detach = 3;  // DLL_THREAD_DETACH
  if (reason == thread_detach && !venture::os_quit::requested()) mi_thread_done();
}
}  // namespace
extern "C" __attribute__((section(".CRT$XLY"), used)) void (__stdcall* const venture_mimalloc_thread_exit)(
    void*, unsigned long, void*) = mimalloc_thread_exit;
#endif

namespace venture::guest_heap {
namespace {
// A refused guest allocation is logged with the limit it likely hit, and
// retried once after Venture's spare memory is given back and mimalloc
// returns its own free pages to the OS: a commit-limited machine often has
// that much headroom. Still failing, the guest sees its null as malloc defines.
template <class F>
void* retry_refused(std::uint64_t bytes, std::string_view what, F allocate) {
  alloc_failure::report(alloc_failure::Kind::guest_heap, what, bytes);
  alloc_failure::relieve();
  mi_collect(true);
  return allocate();
}
}  // namespace
void* allocate64(std::uint64_t n, std::uint64_t alignment) {
  if (auto* p = mi_malloc_aligned(n, alignment)) return p;
  return retry_refused(n, "guest malloc", [&] { return mi_malloc_aligned(n, alignment); });
}
void* zero_allocate64(std::uint64_t count, std::uint64_t n, std::uint64_t alignment) {
  if (auto* p = mi_calloc_aligned(count, n, alignment)) return p;
  if (n && count > UINT64_MAX / n) return nullptr;
  return retry_refused(count * n, "guest calloc", [&] { return mi_calloc_aligned(count, n, alignment); });
}
void* reallocate64(void* old, std::uint64_t n, std::uint64_t alignment) {
  if (auto* p = mi_realloc_aligned(old, n, alignment); p || !n) return p;
  return retry_refused(n, "guest realloc", [&] { return mi_realloc_aligned(old, n, alignment); });
}
Allocator allocator{allocate64, zero_allocate64, reallocate64, mi_free};
namespace {
std::atomic<bool> selected32{false};
}
void select32() {
  selected32 = true;
  allocator = {[](std::uint64_t n, std::uint64_t alignment) { return allocate(n, alignment); },
               [](std::uint64_t count, std::uint64_t n, std::uint64_t alignment) -> void* {
                 if (n && count > UINT64_MAX / n) return nullptr;
                 return allocate(count * n, alignment, true);
               },
               [](void* p, std::uint64_t n, std::uint64_t) { return reallocate(p, n); }, deallocate};
}
namespace {
std::atomic<GuestAddr> arena64_begin{0}, arena64_end{0};
}
std::pair<GuestAddr, GuestAddr> arena64() { return {arena64_begin.load(), arena64_end.load()}; }
void select64() {
  static std::once_flag once;
  std::call_once(once, [] {
    // Address space only: mimalloc commits and purges its own pages. First-fit
    // arena search (arena.c) keeps live memory at the low end.
    constexpr std::uint64_t window = 4ull << 30, size = 32ull << 30;
    // A fixed address keeps the heap stable across runs. It sits below 512 GiB,
    // as every pointer does in a Quest's 39-bit address space: code may treat a
    // higher one as garbage (Custom Types 0.17's GC descriptor check aborts
    // modded Beat Saber 1.37 when il2cpp's class tables are above 0xe000000000).
    // Later candidates stay below that and below the A64 mmap arena
    // (address_space.cpp, from 192 GiB); the last is the old 15 TiB address.
    std::uint64_t p = 0;
    for (const std::uint64_t candidate : {0x2000000000ull, 0x1000000000ull, 0xf0000000000ull}) {
      p = platform::reserve(candidate, size + window, true);
      if (p) break;
      log::info("memory", "A64 guest heap candidate {:#x} unavailable", candidate);
    }
    if (!p) p = platform::reserve(0xf0000000000ull, size + window, false);
    if (!p) {
      log::warn("memory", "A64 guest heap reservation failed; mimalloc reserves OS memory itself");
      return;
    }
    const auto start = (p + window - 1) & ~(window - 1);
    if (!mi_manage_os_memory(g2h(start), size, false, false, true, -1)) {
      platform::release(p, size + window);
      log::warn("memory", "A64 guest heap arena rejected; mimalloc reserves OS memory itself");
      return;
    }
    mi_option_set(mi_option_arena_reserve, 0);
    mi_option_set(mi_option_disallow_os_alloc, 1);
    arena64_begin = start;
    arena64_end = start + size;
    log::info("memory", "A64 guest heap arena [{:#x}, {:#x})", start, start + size);
  });
}
namespace {
constexpr std::uint64_t largest_arena = 1ull << 30, smallest_arena = 256ull << 20, segment_alignment = 64ull << 20;
std::atomic<std::uint64_t> arena_size{largest_arena};
struct Arena {
  mi_arena_id_t id = 0;
  GuestAddr base = 0;
  std::uint64_t size = 0;
  // Only live allocation pages are accessible. Mimalloc can decommit empty
  // arena segments without notifying AddressSpace; advertising the whole arena
  // as RW would make a fault callback dereference an uncommitted page.
  std::atomic<std::uint32_t>* live = nullptr;
  // One bit per 16-byte block start, set while that block is allocated. A
  // free takes the bit, so a second free of the same block (on any thread)
  // never reaches mimalloc.
  std::atomic<std::uint64_t>* blocks = nullptr;
};
// The first arena's, where untouched words stay uncommitted zero pages.
std::array<std::atomic<std::uint32_t>, largest_arena / 4096> first_live{};
std::array<std::atomic<std::uint64_t>, largest_arena / 16 / 64> first_blocks{};
// Entries below the count are complete and never change.
std::array<Arena, kMaxArenas> arenas;
std::atomic<std::size_t> arena_count{0};
std::mutex arenas_mutex;
const Arena* arena_of(GuestAddr p) {
  for (std::size_t i = 0, count = arena_count.load(std::memory_order_acquire); i < count; ++i)
    if (p >= arenas[i].base && p - arenas[i].base < arenas[i].size) return &arenas[i];
  return nullptr;
}
struct Heap {
  DetachedThreadHeap in;
  std::size_t preferred = 0;  // the arena that had room last
};
thread_local Heap heap;
// Large blocks that found no room in an arena, by address. mimalloc finds room
// for more than two of its segments only where the last of 64 in a row are free
// (bitmap.c:mi_bitmap_try_find_claim_field_across), never in an arena that is
// not a multiple of that, 256 MiB.
constexpr std::uint64_t own_mapping = 1ull << 20;
std::mutex mapped_mutex;
std::map<GuestAddr, std::uint64_t> mapped;
std::atomic<std::size_t> mapped_count{0};
void* map_block(std::uint64_t n, std::uint64_t alignment) {
  n = align_up(n, 4096);
  const auto p = low32::allocate(n, kProtRead | kProtWrite, "[A32 heap block]", alignment);
  if (!p) return nullptr;
  std::lock_guard lock(mapped_mutex);
  mapped.emplace(p, n);
  mapped_count.store(mapped.size(), std::memory_order_release);
  return g2h(p);
}
// The size of the block that holds p; 0: none does. With `take` p has to be its start, and it is no longer one.
std::uint64_t mapped_block(GuestAddr p, bool take = false) {
  if (!mapped_count.load(std::memory_order_acquire)) return 0;
  std::lock_guard lock(mapped_mutex);
  auto it = mapped.upper_bound(p);
  if (it == mapped.begin()) return 0;
  const auto [start, size] = *--it;
  if (take ? p != start : p - start >= size) return 0;
  if (take) {
    mapped.erase(it);
    mapped_count.store(mapped.size(), std::memory_order_release);
  }
  return size;
}
// Another arena, unless the count is no longer the caller's: for the first
// allocation, or for small ones that no arena has room for.
bool add_arena(std::size_t seen) {
  constexpr auto name = "[A32 mimalloc arena]";
  std::lock_guard lock(arenas_mutex);
  if (arena_count.load(std::memory_order_relaxed) != seen) return true;
  if (seen == arenas.size()) return false;
  // Real private reservation inside the placeholder arena, initially
  // uncommitted. Mimalloc owns commit/decommit of its 4 KiB pages.
  auto& a = arenas[seen];
  std::uint64_t size = arena_size;
  GuestAddr p;
  if (!seen) p = low32::allocate_heap(size, std::min(size, smallest_arena), segment_alignment, name);
  else {
    constexpr std::uint64_t segment = 4ull << 20;  // mimalloc's (hle/CMakeLists.txt)
    size = 128ull << 20;
    p = low32::extend_heap(size, 2 * segment, segment, name);
  }
  if (!p) return false;
  if (!mi_manage_os_memory_ex(g2h(p), size, false, false, true, -1, true, &a.id)) {
    low32::free(p);
    return false;
  }
  a.base = p, a.size = size;
  a.live = seen ? new std::atomic<std::uint32_t>[size / 4096]{} : first_live.data();
  a.blocks = seen ? new std::atomic<std::uint64_t>[size / 16 / 64]{} : first_blocks.data();
  low32::publish_heap(p);
  arena_count.store(seen + 1, std::memory_order_release);
  log::info("memory", "A32 mimalloc exclusive arena [{:#x}, {:#x}), id {}", p, p + size, a.id);
  return true;
}
void* allocate_in(std::size_t index, std::uint64_t n, std::uint64_t alignment, bool zero) {
  if (n >= arenas[index].size) return nullptr;
  auto& h = heap.in.heaps[index];
  if (!h) h = mi_heap_new_in_arena(arenas[index].id);
  if (!h) return nullptr;
  // mimalloc v2.2.4 arena.c:_mi_arena_alloc_aligned explicitly returns ENOMEM
  // for a requested arena id before its OS fallback. No global options needed.
  return zero ? mi_heap_zalloc_aligned(h, n, alignment) : mi_heap_malloc_aligned(h, n, alignment);
}
void* allocate_anywhere(std::uint64_t n, std::uint64_t alignment, bool zero) {
  for (;;) {
    const auto count = arena_count.load(std::memory_order_acquire);
    // A full arena is slow to say so: begin where there was room.
    for (std::size_t i = 0; i < count; ++i) {
      const auto index = (heap.preferred + i) % count;
      if (auto* p = allocate_in(index, n, alignment, zero)) {
        heap.preferred = index;
        return p;
      }
    }
    if (count && n >= own_mapping) return map_block(n, alignment);
    if (!add_arena(count)) return nullptr;
    heap.preferred = count;
  }
}
void pages(const void* p, std::uint64_t n, bool add) {
  if (!p || !n) return;
  const auto* a = arena_of(h2g(p));
  if (!a || h2g(p) + n - a->base > a->size) throw std::runtime_error("mimalloc escaped exclusive A32 arena");
  auto begin = (h2g(p) - a->base) / 4096, end = (h2g(p) + n - 1 - a->base) / 4096;
  for (auto i = begin; i <= end; ++i) {
    if (add)
      a->live[i].fetch_add(1, std::memory_order_release);
    else
      a->live[i].fetch_sub(1, std::memory_order_release);
  }
}
// VENTURE_HEAP_CHECK=1: every A32 block's owner and caller, so a free of a
// block that is not live is reported (and skipped) instead of corrupting a
// mimalloc free list. mimalloc's own double-free check sees only frees on the
// allocating thread.
struct Use {
  std::int32_t tid = -1;
  GuestAddr caller = 0;
};
struct Record {
  Use allocated, freed;
  bool live = false;
};
struct Check {
  bool enabled = [] {
    const char* v = environment::getenv("VENTURE_HEAP_CHECK");
    return v && *v && *v != '0';
  }();
  std::mutex mutex;
  std::unordered_map<GuestAddr, Record> blocks;
};
Check& check() {
  static Check c;
  return c;
}
Use use() {
  auto* t = GuestThread::current();
  if (!t) return {};
  if (!t->has_cpu()) return {t->tid(), 0};
  return {t->tid(), static_cast<GuestAddr>(t->cpu().x(14))};
}
void note_allocated(const void* p) {
  auto& c = check();
  std::lock_guard lock(c.mutex);
  auto& r = c.blocks[h2g(p)];
  r = {use(), {}, true};
}
// False when the block is not live: the free is reported and must be skipped.
bool note_freed(const void* p) {
  auto& c = check();
  const Use now = use();
  std::lock_guard lock(c.mutex);
  auto it = c.blocks.find(h2g(p));
  if (it == c.blocks.end()) {
    log::error("memory", "Heap check: free of unknown block {:#x} by tid {} (caller {:#x}); skipped", h2g(p),
               now.tid, now.caller);
    return false;
  }
  auto& r = it->second;
  if (!r.live) {
    log::error("memory",
               "Heap check: double free of {:#x} by tid {} (caller {:#x}); first freed by tid {} (caller {:#x}), "
               "allocated by tid {} (caller {:#x}); skipped",
               h2g(p), now.tid, now.caller, r.freed.tid, r.freed.caller, r.allocated.tid, r.allocated.caller);
    return false;
  }
  r.live = false;
  r.freed = now;
  return true;
}
std::pair<std::atomic<std::uint64_t>&, std::uint64_t> block_bit(const void* p) {
  const auto* a = arena_of(h2g(p));
  const auto offset = (h2g(p) - a->base) / 16;
  return {a->blocks[offset / 64], std::uint64_t(1) << (offset % 64)};
}
void mark_allocated(const void* p) {
  auto [word, bit] = block_bit(p);
  word.fetch_or(bit, std::memory_order_relaxed);
}
// False when the block is not allocated. mimalloc frees on the allocating
// thread onto a local list and from other threads onto a shared one; the
// same block on both makes a cycle that hangs the heap's teardown and
// corrupts later allocations. Android's allocators tolerate or abort on a
// double free; a guest that does one keeps running here, as on its device.
bool take_allocated(const void* p) {
  auto [word, bit] = block_bit(p);
  if (word.fetch_and(~bit, std::memory_order_relaxed) & bit) return true;
  static std::atomic<int> reports{0};
  if (reports.fetch_add(1, std::memory_order_relaxed) < 16) {
    const Use now = use();
    log::warn("memory", "Guest double free of {:#x} by tid {} (caller {:#x}) ignored", h2g(p), now.tid, now.caller);
  }
  return false;
}
}  // namespace
void* allocate(std::uint64_t n, std::uint64_t alignment, bool zero) {
  if (n >= 1ull << 32 || !alignment || (alignment & (alignment - 1)) || alignment > segment_alignment)
    return nullptr;
  auto* p = allocate_anywhere(n, alignment, zero);
  if (!p) p = retry_refused(n, "guest malloc (A32 arena)", [&] { return allocate_anywhere(n, alignment, zero); });
  if (p) {
    h2g32(p);
    if (arena_of(h2g(p))) {
      pages(p, mi_usable_size(p), true);
      mark_allocated(p);
    }
    if (check().enabled) note_allocated(p);
  }
  return p;
}
void deallocate(void* p) {
  if (!p) return;
  if (!contains(h2g(p))) throw std::invalid_argument("free of non-A32-heap address");
  if (check().enabled && !note_freed(p)) return;
  if (!arena_of(h2g(p))) {
    if (mapped_block(h2g(p), true)) low32::free(h2g(p));
    return;
  }
  if (!take_allocated(p)) return;
  pages(p, mi_usable_size(p), false);
  mi_free(p);
}
std::uint64_t usable_size(const void* p) {
  if (!p) return 0;
  if (!contains(h2g(p))) throw std::invalid_argument("non-A32-heap address");
  return arena_of(h2g(p)) ? mi_usable_size(p) : mapped_block(h2g(p));
}
void* reallocate(void* p, std::uint64_t n) {
  if (!p) return allocate(n);
  if (!n) {
    deallocate(p);
    return nullptr;
  }
  auto old = usable_size(p);
  // Also permits realloc on another guest thread without using the old heap.
  auto* out = allocate(n);
  if (out) {
    std::memcpy(out, p, std::min(n, old));
    deallocate(p);
  }
  return out;
}
DetachedThreadHeap::~DetachedThreadHeap() {
  if (os_quit::requested()) return;
  for (auto* value : heaps)
    if (value) mi_heap_delete(value);
}
DetachedThreadHeap detach_thread() { return std::move(heap.in); }
void release_thread() { auto retired = detach_thread(); }
void prepare_thread() {
  if (!arena_count.load(std::memory_order_acquire) && !add_arena(0)) throw std::bad_alloc();
  auto& first = heap.in.heaps[0];
  if (!first) first = mi_heap_new_in_arena(arenas[0].id);
  if (!first) throw std::bad_alloc();
}
void set_arena_size(std::uint64_t bytes) {
  if (bytes < segment_alignment || bytes > largest_arena || (bytes & (bytes - 1)))
    throw std::invalid_argument("A32 heap arena size");
  arena_size = bytes;
}
bool contains(GuestAddr p) { return arena_of(p) || mapped_block(p); }
bool owns(const void* p) {
  const auto address = h2g(p);
  if (selected32.load(std::memory_order_relaxed)) return contains(address);
  if (const auto begin = arena64_begin.load(std::memory_order_relaxed))
    return address >= begin && address < arena64_end.load(std::memory_order_relaxed);
  return mi_is_in_heap_region(p);
}
bool accessible(GuestAddr p, std::uint64_t n) {
  if (!n || p + n < p) return false;
  for (std::size_t i = 0, count = arena_count.load(std::memory_order_acquire); i < count; ++i) {
    const auto& a = arenas[i];
    if (p >= a.base + a.size || p + n <= a.base) continue;
    const auto first = std::max(p, a.base) - a.base, last = std::min(p + n, a.base + a.size) - 1 - a.base;
    for (auto page = first / 4096; page <= last / 4096; ++page)
      if (!a.live[page].load(std::memory_order_acquire)) return false;
  }
  return true;
}
}  // namespace venture::guest_heap
