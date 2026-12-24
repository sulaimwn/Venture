// SPDX-License-Identifier: GPL-3.0-or-later
// What 32-bit libraries call besides. Many are other names of functions that
// are there; the rest is carried out here, with its arguments as 32-bit ARM
// passes them. Some came with Androids of long ago only.
#include <ifaddrs.h>
#include <netinet/in.h>
#include <sys/random.h>
#include <unistd.h>
#include <zlib.h>

#include <algorithm>
#include <array>
#include <bit>
#include <chrono>
#include <cstring>
#include <initializer_list>
#include <map>
#include <mutex>
#include <string>
#include <string_view>
#include <thread>
#include <tuple>
#include <type_traits>
#include <vector>

#include "android_translator/host.h"
#include "core/a32_abi.h"
#include "core/guest_storage.h"
#include "core/libc_host_files.h"
#include "core/linker.h"
#include "common/log.h"
#include "core/thread.h"
#include "hle/libc/libc_a.h"

namespace venture::a32_host {
namespace {
using hle::CallContext;
using hle::a32::ArgCursor32;
using hle::libc::allocate;
using hle::libc::deallocate;
using hle::libc::set_error;
constexpr int kAgain = 11, kNoChild = 10, kInvalid = 22, kNoTerminal = 25, kNoSuchCall = 38;  // Linux' numbers

struct Address { std::uint32_t at = 0; };  // of something of the game's

template <class T> T take(CallContext& c, ArgCursor32& at) {
  if constexpr (std::is_same_v<T, CallContext&>) return c;
  else if constexpr (std::is_same_v<T, Address>) return Address{at.word()};
  else if constexpr (std::is_pointer_v<T>) {
    const auto place = at.word();
    return place ? g2h<std::remove_pointer_t<T>>(place) : nullptr;
  } else if constexpr (sizeof(T) == 8) return std::bit_cast<T>(at.pair());
  else return static_cast<T>(at.word());
}
template <class T> void give(CallContext& c, T value) {
  if constexpr (std::is_same_v<T, Address>) c.return_x(value.at);
  else if constexpr (std::is_pointer_v<T>) c.return_x(value ? h2g32(value) : 0);
  else if constexpr (sizeof(T) == 8) {
    const auto bits = std::bit_cast<std::uint64_t>(value);
    c.return_x(static_cast<std::uint32_t>(bits));
    c.return_x1(static_cast<std::uint32_t>(bits >> 32));
  } else c.return_x(static_cast<std::uint32_t>(value));
}
template <auto F> struct Plain;
template <class R, class... A, R (*F)(A...)> struct Plain<F> {
  static void call(CallContext& c) {
    ArgCursor32 at(c.cpu(), c.registers32());
    std::tuple<A...> arguments{take<A>(c, at)...};
    if constexpr (std::is_void_v<R>) std::apply(F, arguments);
    else give(c, std::apply(F, arguments));
  }
};

HleLibrary* library(const char* name) { return dynamic_cast<HleLibrary*>(Linker::get().open(name, kRtldNow, nullptr)); }
std::uint32_t call(CallContext& c, std::uint32_t function, std::initializer_list<std::uint64_t> arguments) {
  return static_cast<std::uint32_t>(c.thread().call(function, arguments));
}
// One of libc's own functions, as the game would call it.
std::uint32_t ask(CallContext& c, std::string_view name, std::initializer_list<std::uint64_t> arguments) {
  static std::mutex mutex;
  static std::map<std::string, GuestAddr, std::less<>> known;
  GuestAddr function = 0;
  {
    std::lock_guard lock(mutex);
    auto it = known.find(name);
    if (it == known.end()) it = known.emplace(name, library("libc.so")->callable_symbol(name)).first;
    function = it->second;
  }
  return function ? call(c, static_cast<std::uint32_t>(function), arguments) : 0;
}
// Memory that both sides see, for as long as this lasts.
class Scratch {
 public:
  explicit Scratch(std::size_t size) : place_(allocate(size)) { std::memset(place_, 0, size); }
  explicit Scratch(std::string_view text) : Scratch(text.size() + 1) { std::memcpy(place_, text.data(), text.size()); }
  ~Scratch() { deallocate(place_); }
  Scratch(const Scratch&) = delete;
  Scratch& operator=(const Scratch&) = delete;
  std::uint32_t at() const { return h2g32(place_); }
  std::uint32_t* words() const { return static_cast<std::uint32_t*>(place_); }
  char* text() const { return static_cast<char*>(place_); }

 private:
  void* place_;
};

int failure(int error) { set_error(error); return -1; }
int nothing() { return 0; }
int refused() { return failure(kNoSuchCall); }
int no_terminal() { return failure(kNoTerminal); }
int no_child() { return failure(kNoChild); }
// Nobody sends a game signals to wait for. Whoever asks again and again does so slowly.
void pause_a_little() { std::this_thread::sleep_for(std::chrono::milliseconds(100)); }
int wait_for_signal() { pause_a_little(); return kAgain; }
int wait_for_signal_with_details() { pause_a_little(); return failure(kAgain); }

// --- Sockets --------------------------------------------------------------------------
constexpr int kMostFiles = 1024;
void set_file(int file, std::uint8_t* set) { if (file >= 0 && file < kMostFiles) set[file / 8] |= std::uint8_t(1u << (file % 8)); }
void clear_file(int file, std::uint8_t* set) { if (file >= 0 && file < kMostFiles) set[file / 8] &= std::uint8_t(~(1u << (file % 8))); }
int has_file(int file, const std::uint8_t* set) { return file >= 0 && file < kMostFiles && set[file / 8] >> (file % 8) & 1; }
struct Message { std::uint32_t name, name_size, parts, part_count, control, control_size, flags; };
struct Control { std::uint32_t size; std::int32_t level, type; };
Address next_control(const Message* message, const Control* now) {
  if (!message || !now || now->size < sizeof(Control)) return {};
  const auto next = h2g32(now) + ((now->size + 3) & ~3u), end = message->control + message->control_size;
  return next + sizeof(Control) <= end ? Address{next} : Address{};
}
int receive_from(CallContext& c, int socket, Address out, std::uint32_t size, std::uint32_t, int flags, Address from, Address from_size) {
  return int(ask(c, "recvfrom", {std::uint32_t(socket), out.at, size, std::uint32_t(flags), from.at, from_size.at}));
}

struct Interface { std::uint32_t next, name, flags, address, mask, broadcast, data; };
std::size_t size_of(const sockaddr* address) {
  if (!address) return 0;
  return address->sa_family == AF_INET ? sizeof(sockaddr_in) : address->sa_family == AF_INET6 ? sizeof(sockaddr_in6) : 0;
}
int list_interfaces(std::uint32_t* out) {
  ifaddrs* all = nullptr;
  *out = 0;
  if (::getifaddrs(&all)) return failure(kNoSuchCall);
  for (const auto* one = all; one; one = one->ifa_next) {
    if (!size_of(one->ifa_addr)) continue;  // what an app may not see, or no address of the internet's
    const std::string_view name = one->ifa_name ? one->ifa_name : "";
    const auto room = (sizeof(Interface) + 3 * sizeof(sockaddr_in6) + name.size() + 1 + 3) & ~std::size_t(3);
    auto* const made = static_cast<Interface*>(allocate(room));
    std::memset(made, 0, room);
    auto* place = reinterpret_cast<char*>(made + 1);
    const auto keep = [&](const sockaddr* address) {
      const auto size = size_of(address);
      if (!size) return std::uint32_t(0);
      std::memcpy(place, address, size);
      return h2g32(std::exchange(place, place + sizeof(sockaddr_in6)));
    };
    made->address = keep(one->ifa_addr);
    made->mask = keep(one->ifa_netmask);
    made->broadcast = keep(one->ifa_broadaddr);
    std::memcpy(place, name.data(), name.size());
    made->name = h2g32(place);
    made->flags = one->ifa_flags;
    *out = h2g32(made);
    out = &made->next;
  }
  ::freeifaddrs(all);
  return 0;
}
void free_interfaces(Interface* one) {
  while (one) deallocate(std::exchange(one, one->next ? g2h<Interface>(one->next) : nullptr));
}

// --- Folders --------------------------------------------------------------------------
constexpr std::uint32_t kEntry = 280, kEntryName = 19;  // the record of a folder's entry
struct Walk {
  CallContext& c;
  Address visit;
  int flags;
  Scratch about{128}, where{8};
};
int walk(Walk& w, const std::string& path, int name_at, int level) {
  enum { file, folder, unread_folder, folder_after, unknown, link };
  constexpr int own_links = 1, inside_first = 4;
  const Scratch name(path);
  std::uint32_t kind = 0;
  const auto look = [&] {
    if (ask(w.c, w.flags & own_links ? "lstat" : "stat", {name.at(), w.about.at()})) return false;
    kind = w.about.words()[4] & 0170000;
    return true;
  };
  const auto visit = [&](int what) {
    w.where.words()[0] = std::uint32_t(name_at), w.where.words()[1] = std::uint32_t(level);
    return int(call(w.c, w.visit.at, {name.at(), w.about.at(), std::uint32_t(what), w.where.at()}));
  };
  if (!look()) return visit(unknown);
  if (kind != 0040000) return visit(kind == 0120000 ? link : file);
  const auto open = ask(w.c, "opendir", {name.at()});
  if (!open) return visit(unread_folder);
  std::vector<std::string> inside;
  while (const auto entry = ask(w.c, "readdir", {open})) {
    std::string one = g2h<const char>(entry + kEntryName);
    if (one != "." && one != "..") inside.push_back(std::move(one));
  }
  ask(w.c, "closedir", {open});
  if (!(w.flags & inside_first))
    if (const int stop = visit(folder)) return stop;
  for (const auto& one : inside) {
    const auto front = path.ends_with('/') ? path : path + '/';
    if (const int stop = walk(w, front + one, int(front.size()), level + 1)) return stop;
  }
  return w.flags & inside_first ? (look(), visit(folder_after)) : 0;
}
int walk_tree(CallContext& c, const char* path, Address visit, int, int flags) {
  if (!path || !visit.at) return failure(kInvalid);
  Walk w{c, visit, flags};
  const std::string from = path;
  return walk(w, from, int(from.find_last_of('/') + 1), 0);
}
int scan_folder(CallContext& c, Address path, std::uint32_t* out, Address wanted, Address order) {
  const auto open = ask(c, "opendir", {path.at});
  if (!open) return -1;
  std::vector<std::uint32_t> found;
  while (const auto entry = ask(c, "readdir", {open})) {
    if (wanted.at && !call(c, wanted.at, {entry})) continue;
    auto* const kept = allocate(kEntry);
    std::memcpy(kept, g2h<void>(entry), kEntry);
    found.push_back(h2g32(kept));
  }
  ask(c, "closedir", {open});
  const Scratch two(8);
  if (order.at) std::ranges::stable_sort(found, [&](std::uint32_t a, std::uint32_t b) {
    two.words()[0] = a, two.words()[1] = b;
    return int(call(c, order.at, {two.at(), two.at() + 4})) < 0;
  });
  auto* const list = static_cast<std::uint32_t*>(allocate(4 * std::max<std::size_t>(found.size(), 1)));
  std::ranges::copy(found, list);
  *out = h2g32(list);
  return int(found.size());
}
const char* folder_of(const char* path) {
  constexpr std::size_t most = 4096;
  thread_local char* out = static_cast<char*>(allocate(most));
  std::string_view rest = path ? path : "";
  const auto cut = [&](char ending) { while (rest.size() > 1 && rest.back() == ending) rest.remove_suffix(1); };
  cut('/');
  const auto at = rest.find_last_of('/');
  if (at == rest.npos) rest = ".";
  else rest = rest.substr(0, std::max<std::size_t>(at, 1)), cut('/');
  rest = rest.substr(0, most - 1);
  std::memcpy(out, rest.data(), rest.size());
  out[rest.size()] = '\0';
  return out;
}

// --- Memory, words and other small things --------------------------------------------
void clear(void* out, std::uint32_t size) { if (size) std::memset(out, 0, size); }
void copy_to_second(const void* from, void* to, std::uint32_t size) { if (size) std::memmove(to, from, size); }
void* whole_pages(std::uint32_t size) { return hle::libc::allocate_aligned(4096, size); }
int random_bytes(void* out, std::uint32_t size, std::uint32_t flags) { return int(::getrandom(out, size, flags)); }
void last_words(const char* text) { log::error("libc", "the game says why it stops: {}", text ? text : ""); }
// Its answer is a record of ten numbers, whose place the game gives.
void heap_numbers(CallContext& c) { std::memset(g2h<void>(c.x(0)), 0, 40); }
void clear_timer(void* out) { if (out) std::memset(out, 0, 16); }
int get_timer(int, void* out) { clear_timer(out); return 0; }
int set_timer(int, const void*, void* before) { clear_timer(before); return 0; }  // only profilers use it
int get_priority(int, std::int32_t* out) { *out = 0; return 0; }
int get_users(CallContext& c, std::uint32_t* real, std::uint32_t* effective, std::uint32_t* saved) {
  *real = *effective = *saved = ask(c, "getuid", {});
  return 0;
}
// How the plain "C" language writes numbers and money.
Address number_format() {
  static const std::uint32_t made = [] {
    constexpr std::size_t texts = 10, marks = 14;
    auto* const all = static_cast<std::uint32_t*>(allocate(4 * texts + marks + 2));
    for (std::size_t i = 0; i < texts; ++i) all[i] = h2g32(low_string(i ? "" : "."));
    std::memset(all + texts, 0xff, marks);
    return h2g32(all);
  }();
  return {made};
}

struct Sha1 {
  std::uint32_t state[5], bits[2];
  std::uint8_t waiting[64];
};
void sha1_block(Sha1& s, const std::uint8_t* in) {
  std::array<std::uint32_t, 80> w;
  for (std::size_t i = 0; i < 16; ++i) w[i] = std::uint32_t(in[4 * i]) << 24 | std::uint32_t(in[4 * i + 1]) << 16 | std::uint32_t(in[4 * i + 2]) << 8 | in[4 * i + 3];
  for (std::size_t i = 16; i < 80; ++i) w[i] = std::rotl(w[i - 3] ^ w[i - 8] ^ w[i - 14] ^ w[i - 16], 1);
  auto [a, b, c, d, e] = std::to_array(s.state);
  for (std::size_t i = 0; i < 80; ++i) {
    const auto f = i < 20 ? (b & c) | (~b & d) : i < 40 ? b ^ c ^ d : i < 60 ? (b & c) | (b & d) | (c & d) : b ^ c ^ d;
    constexpr std::uint32_t k[]{0x5a827999, 0x6ed9eba1, 0x8f1bbcdc, 0xca62c1d6};
    const auto next = std::rotl(a, 5) + f + e + k[i / 20] + w[i];
    e = d, d = c, c = std::rotl(b, 30), b = a, a = next;
  }
  const std::uint32_t more[]{a, b, c, d, e};
  for (std::size_t i = 0; i < 5; ++i) s.state[i] += more[i];
}
void sha1_begin(Sha1* s) { *s = {{0x67452301, 0xefcdab89, 0x98badcfe, 0x10325476, 0xc3d2e1f0}, {}, {}}; }
void sha1_add(Sha1* s, const std::uint8_t* in, std::uint32_t size) {
  auto held = s->bits[0] / 8 % 64;
  const auto all = (std::uint64_t(s->bits[1]) << 32 | s->bits[0]) + std::uint64_t(size) * 8;
  s->bits[0] = std::uint32_t(all), s->bits[1] = std::uint32_t(all >> 32);
  for (std::uint32_t i = 0; i < size; ++i) {
    s->waiting[held++] = in[i];
    if (held == 64) sha1_block(*s, s->waiting), held = 0;
  }
}
void sha1_end(std::uint8_t* out, Sha1* s) {
  std::uint8_t size[8];
  for (std::size_t i = 0; i < 8; ++i) size[i] = std::uint8_t(s->bits[i < 4] >> (24 - 8 * (i % 4)));
  constexpr std::uint8_t mark = 0x80, zero = 0;
  sha1_add(s, &mark, 1);
  while (s->bits[0] / 8 % 64 != 56) sha1_add(s, &zero, 1);
  sha1_add(s, size, 8);
  for (std::size_t i = 0; i < 20; ++i) out[i] = std::uint8_t(s->state[i / 4] >> (24 - 8 * (i % 4)));
}

// --- Packed files (zlib) -----------------------------------------------------------
// A game holds one by the place of this. zlib's macros look into it: nothing waits there, so they call the function.
struct Seen { std::uint32_t have, next; std::int64_t position; };
struct Packed { gzFile file; int game; };
std::mutex g_packed_lock;
std::map<std::uint32_t, Packed>& packed_files() { static auto* const all = new std::map<std::uint32_t, Packed>; return *all; }
gzFile packed(Address which) {
  std::lock_guard lock(g_packed_lock);
  const auto it = packed_files().find(which.at);
  return it == packed_files().end() ? nullptr : it->second.file;
}
Address adopt(int file, const char* mode, int game) {
  if (file < 0) return {};
  const auto opened = ::gzdopen(file, mode);
  if (!opened) return ::close(file), Address{};
  auto* const seen = allocate(sizeof(Seen));
  std::memset(seen, 0, sizeof(Seen));
  std::lock_guard lock(g_packed_lock);
  packed_files()[h2g32(seen)] = {opened, game};
  return {h2g32(seen)};
}
Address gz_open(const char* path, const char* mode) {
  constexpr int write = 1, create = 0100, empty = 01000, append = 02000;
  const std::string_view how = mode ? mode : "";
  if (!path || how.find_first_of("rwa") == how.npos || how.find('+') != how.npos) return set_error(kInvalid), Address{};
  const int flags = how.find('w') != how.npos ? write | create | empty : how.find('a') != how.npos ? write | create | append : 0;
  return adopt(open_host_fd_for_guest(path, flags, 0666), mode, -1);
}
Address gz_open_file(int file, const char* mode) { return mode ? adopt(duplicate_host_fd_for_guest(file), mode, file) : Address{}; }
int gz_close(Address which) {
  Packed one{};
  {
    std::lock_guard lock(g_packed_lock);
    const auto it = packed_files().find(which.at);
    if (it == packed_files().end()) return Z_STREAM_ERROR;
    one = it->second;
    packed_files().erase(it);
  }
  deallocate(g2h<void>(which.at));
  const int out = ::gzclose(one.file);
  if (one.game >= 0) close_guest_fd_for_native_library(one.game);
  return out;
}
// zlib's own function on the file, or `otherwise` when there is none.
template <class F> auto on(Address which, int otherwise, F&& use) {
  const auto file = packed(which);
  using R = decltype(use(file));
  return file ? use(file) : static_cast<R>(otherwise);
}
int gz_read(Address f, void* out, std::uint32_t size) { return on(f, -1, [&](gzFile file) { return ::gzread(file, out, size); }); }
int gz_write(Address f, const void* in, std::uint32_t size) { return on(f, 0, [&](gzFile file) { return ::gzwrite(file, in, size); }); }
std::uint32_t gz_read_items(void* out, std::uint32_t size, std::uint32_t count, Address f) {
  return on(f, 0, [&](gzFile file) { return std::uint32_t(::gzfread(out, size, count, file)); });
}
std::uint32_t gz_write_items(const void* in, std::uint32_t size, std::uint32_t count, Address f) {
  return on(f, 0, [&](gzFile file) { return std::uint32_t(::gzfwrite(in, size, count, file)); });
}
int gz_get(Address f) { return on(f, -1, [](gzFile file) { return (::gzgetc)(file); }); }
int gz_put(Address f, int letter) { return on(f, -1, [&](gzFile file) { return ::gzputc(file, letter); }); }
int gz_unget(int letter, Address f) { return on(f, -1, [&](gzFile file) { return ::gzungetc(letter, file); }); }
char* gz_line(Address f, char* out, int size) {
  const auto file = packed(f);
  return file && ::gzgets(file, out, size) ? out : nullptr;
}
int gz_text(Address f, const char* text) { return on(f, -1, [&](gzFile file) { return ::gzputs(file, text); }); }
int gz_flush(Address f, int how) { return on(f, Z_STREAM_ERROR, [&](gzFile file) { return ::gzflush(file, how); }); }
std::int32_t gz_seek(Address f, std::int32_t to, int from) { return on(f, -1, [&](gzFile file) { return std::int32_t(::gzseek(file, to, from)); }); }
std::int64_t gz_seek_far(Address f, std::int64_t to, int from) { return on(f, -1, [&](gzFile file) { return std::int64_t(::gzseek(file, z_off_t(to), from)); }); }
std::int32_t gz_tell(Address f) { return on(f, -1, [](gzFile file) { return std::int32_t(::gztell(file)); }); }
std::int64_t gz_tell_far(Address f) { return on(f, -1, [](gzFile file) { return std::int64_t(::gztell(file)); }); }
std::int32_t gz_offset(Address f) { return on(f, -1, [](gzFile file) { return std::int32_t(::gzoffset(file)); }); }
std::int64_t gz_offset_far(Address f) { return on(f, -1, [](gzFile file) { return std::int64_t(::gzoffset(file)); }); }
int gz_rewind(Address f) { return on(f, -1, [](gzFile file) { return ::gzrewind(file); }); }
int gz_at_end(Address f) { return on(f, 0, [](gzFile file) { return ::gzeof(file); }); }
int gz_plain(Address f) { return on(f, 0, [](gzFile file) { return ::gzdirect(file); }); }
int gz_buffer(Address f, std::uint32_t size) { return on(f, -1, [&](gzFile file) { return ::gzbuffer(file, size); }); }
int gz_how(Address f, int level, int strategy) { return on(f, Z_STREAM_ERROR, [&](gzFile file) { return ::gzsetparams(file, level, strategy); }); }
void gz_forgive(Address f) { if (const auto file = packed(f)) ::gzclearerr(file); }
const char* gz_error(Address f, std::int32_t* out) {
  const auto file = packed(f);
  int error = Z_STREAM_ERROR;
  const char* text = file ? ::gzerror(file, &error) : "";
  if (out) *out = error;
  return low_string(text ? text : "");
}
int gz_format(CallContext& c, Address f, Address format, Address arguments) {
  constexpr std::uint32_t most = 8192;
  const Scratch text(most);
  const int size = int(ask(c, "vsnprintf", {text.at(), most, format.at, arguments.at}));
  return size <= 0 ? size : gz_write(f, text.text(), std::min(std::uint32_t(size), most - 1));
}
void gz_print(CallContext& c) {  // its further arguments in a row, as the function above wants them
  constexpr std::size_t on_the_stack = 48;
  const Scratch row(4 * (2 + on_the_stack));
  row.words()[0] = std::uint32_t(c.x(2)), row.words()[1] = std::uint32_t(c.x(3));
  std::memcpy(row.words() + 2, g2h<void>(c.sp()), 4 * on_the_stack);
  give(c, gz_format(c, {std::uint32_t(c.x(0))}, {std::uint32_t(c.x(1))}, {row.at()}));
}
std::uint32_t crc_of(std::uint32_t before, const Bytef* in, std::uint32_t size) { return std::uint32_t(::crc32(before, in, size)); }
std::uint32_t adler_of(std::uint32_t before, const Bytef* in, std::uint32_t size) { return std::uint32_t(::adler32(before, in, size)); }
std::uint32_t crc_of_both(std::uint32_t a, std::uint32_t b, std::int64_t size) { return std::uint32_t(::crc32_combine(a, b, z_off_t(size))); }
std::uint32_t adler_of_both(std::uint32_t a, std::uint32_t b, std::int64_t size) { return std::uint32_t(::adler32_combine(a, b, z_off_t(size))); }
int unpack(Bytef* out, std::uint32_t* out_size, const Bytef* in, std::uint32_t* in_size) {
  uLongf to = *out_size;
  uLong from = *in_size;
  const int result = ::uncompress2(out, &to, in, &from);
  *out_size = std::uint32_t(to), *in_size = std::uint32_t(from);
  return result;
}

// --- Their names ----------------------------------------------------------------------
struct Function { std::string_view name; hle::Handler handler; };
#define PLAIN(name, function) {name, &Plain<&function>::call}
constexpr Function kLibc[]{
    PLAIN("__FD_SET_chk", set_file), PLAIN("__FD_CLR_chk", clear_file), PLAIN("__FD_ISSET_chk", has_file), PLAIN("__cmsg_nxthdr", next_control),
    PLAIN("__recvfrom_chk", receive_from), PLAIN("getifaddrs", list_interfaces), PLAIN("freeifaddrs", free_interfaces),
    PLAIN("nftw", walk_tree), PLAIN("nftw64", walk_tree), PLAIN("scandir", scan_folder), PLAIN("scandir64", scan_folder), PLAIN("dirname", folder_of),
    PLAIN("bzero", clear), PLAIN("explicit_bzero", clear), PLAIN("bcopy", copy_to_second), PLAIN("valloc", whole_pages), PLAIN("pvalloc", whole_pages),
    PLAIN("getrandom", random_bytes), PLAIN("android_set_abort_message", last_words), {"mallinfo", heap_numbers},
    PLAIN("getitimer", get_timer), PLAIN("setitimer", set_timer), PLAIN("sched_getparam", get_priority), PLAIN("sched_setparam", nothing),
    PLAIN("sched_setscheduler", nothing), PLAIN("getresuid", get_users), PLAIN("getresgid", get_users), PLAIN("localeconv", number_format),
    PLAIN("freelocale", nothing), PLAIN("SHA1Init", sha1_begin), PLAIN("SHA1Update", sha1_add), PLAIN("SHA1Final", sha1_end),
    PLAIN("tcgetattr", no_terminal), PLAIN("tcsetattr", no_terminal), PLAIN("tcflush", no_terminal), PLAIN("wait4", no_child),
    PLAIN("sigwait", wait_for_signal), PLAIN("sigwait64", wait_for_signal), PLAIN("sigwaitinfo", wait_for_signal_with_details),
    PLAIN("sigwaitinfo64", wait_for_signal_with_details), PLAIN("sigtimedwait", wait_for_signal_with_details), PLAIN("sigtimedwait64", wait_for_signal_with_details),
    // Where "0" would say that it was done, or go on for ever.
    PLAIN("getopt", refused), PLAIN("getopt_long", refused), PLAIN("getopt_long_only", refused), PLAIN("timer_create", refused), PLAIN("timer_settime", refused),
    PLAIN("posix_spawn", refused), PLAIN("posix_spawnp", refused), PLAIN("process_vm_readv", refused), PLAIN("ptrace", refused), PLAIN("mknod", refused),
};
constexpr Function kZlib[]{
    PLAIN("gzopen", gz_open), PLAIN("gzopen64", gz_open), PLAIN("gzdopen", gz_open_file), PLAIN("gzclose", gz_close), PLAIN("gzclose_r", gz_close),
    PLAIN("gzclose_w", gz_close), PLAIN("gzread", gz_read), PLAIN("gzwrite", gz_write), PLAIN("gzfread", gz_read_items), PLAIN("gzfwrite", gz_write_items),
    PLAIN("gzgetc", gz_get), PLAIN("gzgetc_", gz_get), PLAIN("gzputc", gz_put), PLAIN("gzungetc", gz_unget), PLAIN("gzgets", gz_line), PLAIN("gzputs", gz_text),
    PLAIN("gzflush", gz_flush), PLAIN("gzseek", gz_seek), PLAIN("gzseek64", gz_seek_far), PLAIN("gztell", gz_tell), PLAIN("gztell64", gz_tell_far),
    PLAIN("gzoffset", gz_offset), PLAIN("gzoffset64", gz_offset_far), PLAIN("gzrewind", gz_rewind), PLAIN("gzeof", gz_at_end), PLAIN("gzdirect", gz_plain),
    PLAIN("gzbuffer", gz_buffer), PLAIN("gzsetparams", gz_how), PLAIN("gzclearerr", gz_forgive), PLAIN("gzerror", gz_error), PLAIN("gzvprintf", gz_format),
    {"gzprintf", gz_print}, PLAIN("crc32_z", crc_of), PLAIN("adler32_z", adler_of), PLAIN("crc32_combine64", crc_of_both),
    PLAIN("adler32_combine64", adler_of_both), PLAIN("uncompress2", unpack),
};
constexpr Function kAndroid[]{
    PLAIN("ATrace_isEnabled", nothing), PLAIN("ATrace_beginSection", nothing), PLAIN("ATrace_endSection", nothing),
    PLAIN("ATrace_beginAsyncSection", nothing), PLAIN("ATrace_endAsyncSection", nothing), PLAIN("ATrace_setCounter", nothing),
};
#undef PLAIN
// With what comes after the other's arguments: a language, or the size of a buffer. A long double is a double here.
constexpr struct { const char *name, *known; } kOthers[]{
    {"__poll_chk", "poll"}, {"__readlink_chk", "readlink"}, {"__readlinkat_chk", "readlinkat"}, {"__fgets_chk", "fgets"}, {"bcmp", "memcmp"},
    {"index", "strchr"}, {"rindex", "strrchr"}, {"secure_getenv", "getenv"}, {"__android_get_device_api_level", "android_get_device_api_level"},
    {"strtod_l", "strtod"}, {"strtof_l", "strtof"}, {"strtold", "strtod"}, {"strtold_l", "strtod"},
    {"wcstod_l", "wcstod"}, {"wcstof_l", "wcstof"}, {"wcstold", "wcstod"}, {"wcstold_l", "wcstod"},
    {"isalnum_l", "isalnum"}, {"isalpha_l", "isalpha"}, {"isblank_l", "isblank"}, {"iscntrl_l", "iscntrl"}, {"isdigit_l", "isdigit"}, {"isgraph_l", "isgraph"},
    {"islower_l", "islower"}, {"isprint_l", "isprint"}, {"ispunct_l", "ispunct"}, {"isspace_l", "isspace"}, {"isupper_l", "isupper"}, {"isxdigit_l", "isxdigit"},
    {"tolower_l", "tolower"}, {"toupper_l", "toupper"}, {"iswalnum_l", "iswalnum"}, {"iswalpha_l", "iswalpha"}, {"iswblank_l", "iswblank"},
    {"iswcntrl_l", "iswcntrl"}, {"iswdigit_l", "iswdigit"}, {"iswgraph_l", "iswgraph"}, {"iswlower_l", "iswlower"}, {"iswprint_l", "iswprint"},
    {"iswpunct_l", "iswpunct"}, {"iswspace_l", "iswspace"}, {"iswupper_l", "iswupper"}, {"iswxdigit_l", "iswxdigit"}, {"towlower_l", "towlower"},
    {"towupper_l", "towupper"}, {"iswctype_l", "iswctype"}, {"wctype_l", "wctype"}, {"towctrans_l", "towctrans"}, {"wctrans_l", "wctrans"},
};
}  // namespace

void register_more() {
  const auto add = [](const char* where, std::span<const Function> all) {
    auto* const to = library(where);
    for (const auto& one : all) {
      hle::a32::register_plain(where, one.name, one.handler);
      to->add_function(one.name, hle::make_thunk(where, one.name, one.handler));
    }
  };
  add("libc.so", kLibc);
  add("libz.so", kZlib);
  add("libandroid.so", kAndroid);
  const auto also = [](const char* where, const char* name, const char* known) {
    auto* const in = library(where);
    const auto function = in->callable_symbol(known);
    if (!function) return log::error("a32-abi", "{} has no {}, which {} is", where, known, name);
    hle::a32::another_name(where, name);
    in->add_function(name, function);
  };
  for (const auto& one : kOthers) also("libc.so", one.name, one.known);
  also("libm.so", "__isinf", "isinf");
}
}  // namespace venture::a32_host
