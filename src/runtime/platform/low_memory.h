#pragma once
#include "core/guest.h"
#include <vector>

namespace venture::platform {
struct LowRange {
  GuestAddr start;
  std::uint64_t size;
};
#ifndef _WIN32
// For a process whose low memory is not ours alone (an Android app: ART keeps
// its heap there): writable host pages below 4 GiB are left where they are, and
// only `wanted` bytes of the free ranges are taken, from the top down, so the
// host can still allocate low memory. Call before anything reserves.
void share_low_memory(std::uint64_t wanted) noexcept;
#endif
// Process entry, before C++ constructors on Windows. Does not select a guest ISA.
// Failure is retained and reported if the process later selects A32.
void pre_reserve_low_memory() noexcept;
// Reserve the wrap guard without changing any existing host mapping. If false,
// A32 must use checked memory callbacks instead of identity fastmem.
bool reserve_low_memory_guard() noexcept;
// A32 identity fastmem computes host = guest (32 bits) and accesses at most 16
// bytes, so only an access starting in the last guest page reaches past 4 GiB.
// Safe when the wrap guard is ours or the last page is our own no-access
// reservation (the guest never maps it). Otherwise use checked callbacks.
bool a32_identity_fastmem_safe() noexcept;
// Before guest memory initialization: A64 selection returns only our early
// reservations to the host. Foreign mappings, including the guard, are retained.
void release_pre_reserved_low_memory();
// Startup only, before host libraries/worker threads. Rejects writable host pages
// below 4 GiB and reserves every hole (but see share_low_memory). Reuses the early reservation if present.
// Throws on failure; reservations are process lifetime and never released.
std::vector<LowRange> reserve_low_memory();
// Serialized by the A32 address-space lock. The caller owns these placeholders.
bool split_placeholder(GuestAddr base, std::uint64_t first_size);
bool coalesce_placeholders(GuestAddr base, std::uint64_t size);
bool replace_placeholder(GuestAddr base, std::uint64_t size);
bool restore_placeholder(GuestAddr base, std::uint64_t size, bool file_view);
// Whether the view of a shared file can be written.
#ifdef _WIN32
inline constexpr bool writable_file_views = false;
#else
inline constexpr bool writable_file_views = true;
#endif
// View of a shared file, without a fallback to high addresses.
int replace_file_placeholder(int fd, GuestAddr base, std::uint64_t size, std::uint64_t offset,
                             std::uint32_t prot);
}  // namespace venture::platform
