// SPDX-License-Identifier: GPL-3.0-or-later
// libmediandk.so for a translated game: Unity plays its videos, and the sound
// in them, through it. The device's own library does the work; here its
// objects get 32-bit names, and its buffers, which lie above 4 GiB, copies
// that the game can reach. Unity looks up every name at once and gives the
// library up for a single one that is missing, so the whole list of 2017.1 to
// 2020.3 is here. Its other way, through Java, cannot work: Android would get
// the game's own numbers for files, and the game buffers it cannot address.
#include <dlfcn.h>
#include <media/NdkMediaCodec.h>
#include <media/NdkMediaDataSource.h>
#include <media/NdkMediaExtractor.h>
#include <media/NdkMediaFormat.h>
#include <unistd.h>

#include <algorithm>
#include <cstring>
#include <map>
#include <memory>
#include <mutex>
#include <span>
#include <string>
#include <vector>

#include "android_translator/host.h"
#include "android_translator/plain.h"
#include "common/log.h"
#include "core/guest_call32.h"
#include "core/guest_storage.h"
#include "core/libc_host_files.h"
#include "core/thread.h"
#include "core/token32.h"
#include "hle/libc/libc_a.h"
#include "hle/libc/vfs.h"

namespace venture::a32_host {
namespace {
constexpr int kOk = AMEDIA_OK, kNoSuchObject = AMEDIA_ERROR_INVALID_OBJECT, kNoSuchThing = AMEDIA_ERROR_INVALID_PARAMETER;

void* symbol(const char* name) {
  static void* const library = [] {
    auto* const out = dlopen("libmediandk.so", RTLD_NOW);
    if (!out) log::error("media", "The device's libmediandk.so: {}", dlerror());
    return out;
  }();
  return library ? dlsym(library, name) : nullptr;
}
// The device's own function. All of them are there since Android 9; without the library no object is ever made.
#define DEVICE(name) ([] { static const auto out = reinterpret_cast<decltype(&::name)>(symbol(#name)); return out; }())

// --- Objects ----------------------------------------------------------------------------
struct Format {
  AMediaFormat* real;
  ~Format() { DEVICE(AMediaFormat_delete)(real); }
};
// One of a codec's buffers: the device's, and the game's copy.
struct Buffer {
  std::uint8_t* real = nullptr;
  std::size_t size = 0;
  void* copy = nullptr;
  std::size_t room = 0;
  Buffer() = default;
  Buffer(const Buffer&) = delete;
  ~Buffer() { drop(); }
  void drop() {
    if (copy) hle::libc::deallocate(copy);
    copy = nullptr, room = 0;
  }
  void* take(std::uint8_t* from, std::size_t bytes) {
    if (bytes > room) {
      drop();
      copy = hle::libc::allocate(bytes);
      room = copy ? bytes : 0;
    }
    real = copy ? from : nullptr, size = bytes;
    return copy;
  }
  void done() {
    real = nullptr;
    if (room > 1 << 20) drop();  // whole pictures: there are many buffers, and little memory below 4 GiB
  }
};
struct Codec {
  AMediaCodec* real;
  std::mutex mutex;
  std::map<std::uint32_t, Buffer> in, out;
  ~Codec() { DEVICE(AMediaCodec_delete)(real); }
  void forget() {
    std::lock_guard lock(mutex);
    for (auto* all : {&in, &out})
      for (auto& [index, buffer] : *all) buffer.done();
  }
};
struct Extractor {
  AMediaExtractor* real;
  ~Extractor() { DEVICE(AMediaExtractor_delete)(real); }
};
// What the game reads its file with. The extractor may ask on after it was deleted, so these stay.
struct Source {
  AMediaDataSource* real = nullptr;
  std::mutex mutex;
  std::uint32_t user = 0, read = 0, size = 0, close = 0;
  GuestStorage copy;
};

Token32Registry& objects() {
  static auto* const out = new Token32Registry;
  return *out;
}
template <class T> std::shared_ptr<T> find(Address name) { return objects().resolve(Token32<T>{name.at}); }
template <class T> Address name(std::shared_ptr<T> object) { return {objects().insert(std::move(object)).value}; }
template <class T> int remove(Address name) { return objects().erase(Token32<T>{name.at}) ? kOk : kNoSuchObject; }
template <class T, class Real> Address keep(Real* real) {
  if (!real) return {};
  auto out = std::make_shared<T>();
  out->real = real;
  return name(std::move(out));
}

// --- What a file or a codec says about itself ----------------------------------------------
Address format_new() { return keep<Format>(symbol("AMediaFormat_new") ? DEVICE(AMediaFormat_new)() : nullptr); }
int format_delete(Address f) { return remove<Format>(f); }
const char* format_text(Address f) {
  const auto format = find<Format>(f);
  const auto* const text = format ? DEVICE(AMediaFormat_toString)(format->real) : nullptr;
  return low_string(text ? text : "");
}
template <class T, auto Get> bool format_get(Address f, const char* key, T* out) {
  const auto format = find<Format>(f);
  return format && key && out && Get()(format->real, key, out);
}
template <class T, auto Set> void format_set(Address f, const char* key, T value) {
  if (const auto format = find<Format>(f); format && key) Set()(format->real, key, value);
}
constexpr auto get_int = &format_get<std::int32_t, [] { return DEVICE(AMediaFormat_getInt32); }>;
constexpr auto get_long = &format_get<std::int64_t, [] { return DEVICE(AMediaFormat_getInt64); }>;
constexpr auto get_float = &format_get<float, [] { return DEVICE(AMediaFormat_getFloat); }>;
constexpr auto get_double = &format_get<double, [] { return DEVICE(AMediaFormat_getDouble); }>;
constexpr auto set_int = &format_set<std::int32_t, [] { return DEVICE(AMediaFormat_setInt32); }>;
constexpr auto set_long = &format_set<std::int64_t, [] { return DEVICE(AMediaFormat_setInt64); }>;
constexpr auto set_float = &format_set<float, [] { return DEVICE(AMediaFormat_setFloat); }>;
constexpr auto set_double = &format_set<double, [] { return DEVICE(AMediaFormat_setDouble); }>;
constexpr auto set_string = &format_set<const char*, [] { return DEVICE(AMediaFormat_setString); }>;
bool format_get_string(Address f, const char* key, std::uint32_t* out) {
  const auto format = find<Format>(f);
  const char* text = nullptr;
  if (!format || !key || !out || !DEVICE(AMediaFormat_getString)(format->real, key, &text) || !text) return false;
  *out = h2g32(low_string(text));
  return true;
}
bool format_get_buffer(Address f, const char* key, std::uint32_t* data, std::uint32_t* size) {
  const auto format = find<Format>(f);
  void* real = nullptr;
  std::size_t bytes = 0;
  if (!format || !key || !data || !size || !DEVICE(AMediaFormat_getBuffer)(format->real, key, &real, &bytes) || !real) return false;
  *data = static_cast<std::uint32_t>(low_data(std::as_bytes(std::span(static_cast<const std::uint8_t*>(real), bytes))));
  *size = static_cast<std::uint32_t>(bytes);
  return true;
}
void format_set_buffer(Address f, const char* key, const void* data, std::uint32_t size) {
  if (const auto format = find<Format>(f); format && key) DEVICE(AMediaFormat_setBuffer)(format->real, key, data, size);
}

// --- What takes a file apart ----------------------------------------------------------------
Address extractor_new() { return keep<Extractor>(symbol("AMediaExtractor_new") ? DEVICE(AMediaExtractor_new)() : nullptr); }
int extractor_delete(Address e) { return remove<Extractor>(e); }
int extractor_open_file(Address e, int file, std::int64_t from, std::int64_t size) {
  const auto extractor = find<Extractor>(e);
  if (!extractor) return kNoSuchObject;
  const int real = duplicate_host_fd_for_guest(file);
  if (real < 0) return kNoSuchThing;
  const int out = DEVICE(AMediaExtractor_setDataSourceFd)(extractor->real, real, from, size);
  ::close(real);  // Android has made its own
  return out;
}
int extractor_open(Address e, const char* where) {
  const auto extractor = find<Extractor>(e);
  if (!extractor) return kNoSuchObject;
  if (!where) return kNoSuchThing;
  // A path is the game's; an address on the net stays as it is.
  constexpr std::string_view file = "file://";
  const std::string_view asked = where, path = asked.starts_with(file) ? asked.substr(file.size()) : asked;
  std::string real(asked);
  hle::libc::MappedPath mapped;
  if (path.find("://") == path.npos && !hle::libc::resolve_path(path, hle::libc::at_cwd, &mapped) && !mapped.host.empty()) real = mapped.host.string();
  return DEVICE(AMediaExtractor_setDataSource)(extractor->real, real.c_str());
}
int extractor_open_source(Address e, Address s) {
  const auto extractor = find<Extractor>(e);
  const auto source = find<Source*>(s);
  if (!extractor) return kNoSuchObject;
  if (!source) return kNoSuchThing;
  return DEVICE(AMediaExtractor_setDataSourceCustom)(extractor->real, (*source)->real);
}
std::uint32_t extractor_tracks(Address e) {
  const auto extractor = find<Extractor>(e);
  return extractor ? static_cast<std::uint32_t>(DEVICE(AMediaExtractor_getTrackCount)(extractor->real)) : 0;
}
Address extractor_format(Address e, std::uint32_t track) {
  const auto extractor = find<Extractor>(e);
  return extractor ? keep<Format>(DEVICE(AMediaExtractor_getTrackFormat)(extractor->real, track)) : Address{};
}
int extractor_select(Address e, std::uint32_t track) {
  const auto extractor = find<Extractor>(e);
  return extractor ? DEVICE(AMediaExtractor_selectTrack)(extractor->real, track) : kNoSuchObject;
}
int extractor_unselect(Address e, std::uint32_t track) {
  const auto extractor = find<Extractor>(e);
  return extractor ? DEVICE(AMediaExtractor_unselectTrack)(extractor->real, track) : kNoSuchObject;
}
std::int32_t extractor_read(Address e, std::uint8_t* out, std::uint32_t room) {
  const auto extractor = find<Extractor>(e);
  return extractor && out ? static_cast<std::int32_t>(DEVICE(AMediaExtractor_readSampleData)(extractor->real, out, room)) : -1;
}
std::uint32_t extractor_flags(Address e) {
  const auto extractor = find<Extractor>(e);
  return extractor ? DEVICE(AMediaExtractor_getSampleFlags)(extractor->real) : 0;
}
int extractor_track(Address e) {
  const auto extractor = find<Extractor>(e);
  return extractor ? DEVICE(AMediaExtractor_getSampleTrackIndex)(extractor->real) : -1;
}
std::int64_t extractor_time(Address e) {
  const auto extractor = find<Extractor>(e);
  return extractor ? DEVICE(AMediaExtractor_getSampleTime)(extractor->real) : -1;
}
bool extractor_advance(Address e) {
  const auto extractor = find<Extractor>(e);
  return extractor && DEVICE(AMediaExtractor_advance)(extractor->real);
}
int extractor_seek(Address e, std::int64_t to, int how) {
  const auto extractor = find<Extractor>(e);
  return extractor ? DEVICE(AMediaExtractor_seekTo)(extractor->real, to, static_cast<SeekMode>(how)) : kNoSuchObject;
}

// --- A file that the game reads itself --------------------------------------------------------
// Android asks from threads of its own.
std::uint32_t ask(std::uint32_t function, const hle::a32::CallBuilder32& arguments) {
  try {
    return static_cast<std::uint32_t>(GuestThread::adopt_current().call32(function, arguments).x0);
  } catch (const std::exception& e) {
    log::error("media", "the game's own reader: {}", e.what());
  } catch (...) {  // the thread or the game ends
  }
  return UINT32_MAX;
}
ssize_t source_read(void* user, off64_t at, void* out, std::size_t size) {
  auto& s = *static_cast<Source*>(user);
  std::lock_guard lock(s.mutex);
  if (!s.read) return -1;
  const auto part = static_cast<std::uint32_t>(std::min<std::size_t>(size, 1 << 18));
  const auto copy = s.copy.address() ? s.copy.address() : s.copy.resize(1 << 18);
  const auto got = static_cast<std::int32_t>(ask(s.read, hle::a32::CallBuilder32{}.pointer(s.user).value(static_cast<std::int64_t>(at)).pointer(copy).value(part)));
  if (got > 0) std::memcpy(out, g2h<void>(copy), std::min(static_cast<std::uint32_t>(got), part));
  return got;
}
ssize_t source_size(void* user) {
  auto& s = *static_cast<Source*>(user);
  std::lock_guard lock(s.mutex);
  return s.size ? static_cast<std::int32_t>(ask(s.size, hle::a32::CallBuilder32{}.pointer(s.user))) : -1;
}
void source_close(void* user) {
  auto& s = *static_cast<Source*>(user);
  std::lock_guard lock(s.mutex);
  if (const auto close = std::exchange(s.close, 0)) ask(close, hle::a32::CallBuilder32{}.pointer(s.user));
}
Address source_new() {
  if (!symbol("AMediaDataSource_new")) return {};
  auto* const s = new Source;
  s->real = DEVICE(AMediaDataSource_new)();
  DEVICE(AMediaDataSource_setUserdata)(s->real, s);
  return name(std::make_shared<Source*>(s));
}
void source_delete(Address name) {
  if (const auto s = find<Source*>(name); s && remove<Source*>(name) == kOk) DEVICE(AMediaDataSource_delete)((*s)->real);
}
template <auto Member, auto Install> void source_set(Address name, Address value) {
  const auto found = find<Source*>(name);
  if (!found) return;
  auto& s = **found;
  std::lock_guard lock(s.mutex);
  s.*Member = value.at;
  Install(s.real);
}
constexpr auto source_user = &source_set<&Source::user, [](AMediaDataSource*) {}>;
constexpr auto source_reads = &source_set<&Source::read, [](AMediaDataSource* real) { DEVICE(AMediaDataSource_setReadAt)(real, source_read); }>;
constexpr auto source_tells = &source_set<&Source::size, [](AMediaDataSource* real) { DEVICE(AMediaDataSource_setGetSize)(real, source_size); }>;
constexpr auto source_ends = &source_set<&Source::close, [](AMediaDataSource* real) { DEVICE(AMediaDataSource_setClose)(real, source_close); }>;

// --- What makes pictures and sound of it --------------------------------------------------------
Address codec_for_type(const char* type) {
  return keep<Codec>(type && symbol("AMediaCodec_createDecoderByType") ? DEVICE(AMediaCodec_createDecoderByType)(type) : nullptr);
}
Address codec_by_name(const char* name) {
  return keep<Codec>(name && symbol("AMediaCodec_createCodecByName") ? DEVICE(AMediaCodec_createCodecByName)(name) : nullptr);
}
// Meta's plug-in would record the game with one.
Address no_encoder(const char*) { return {}; }
int codec_delete(Address c) { return remove<Codec>(c); }
int codec_configure(Address c, Address f, std::uint32_t window, std::uint32_t, std::uint32_t flags) {
  const auto codec = find<Codec>(c);
  const auto format = find<Format>(f);
  if (!codec || !format) return kNoSuchObject;
  auto* const surface = window ? static_cast<ANativeWindow*>(named_object(Kind::window, window)) : nullptr;
  if (window && !surface) return kNoSuchThing;
  const char* type = nullptr;
  DEVICE(AMediaFormat_getString)(format->real, "mime", &type);
  const int out = DEVICE(AMediaCodec_configure)(codec->real, format->real, surface, nullptr, flags);
  log::info("media", "A decoder for {}, {}: {}", type ? type : "?", surface ? "onto a surface" : "into memory", out);
  return out;
}
int codec_start(Address c) {
  const auto codec = find<Codec>(c);
  return codec ? DEVICE(AMediaCodec_start)(codec->real) : kNoSuchObject;
}
int codec_stop(Address c) {
  const auto codec = find<Codec>(c);
  if (!codec) return kNoSuchObject;
  codec->forget();
  return DEVICE(AMediaCodec_stop)(codec->real);
}
int codec_flush(Address c) {
  const auto codec = find<Codec>(c);
  if (!codec) return kNoSuchObject;
  codec->forget();
  return DEVICE(AMediaCodec_flush)(codec->real);
}
std::int32_t codec_next_input(Address c, std::int64_t wait) {
  const auto codec = find<Codec>(c);
  return codec ? static_cast<std::int32_t>(DEVICE(AMediaCodec_dequeueInputBuffer)(codec->real, wait)) : kNoSuchObject;
}
void* codec_input(Address c, std::uint32_t index, std::uint32_t* size) {
  const auto codec = find<Codec>(c);
  std::size_t room = 0;
  auto* const real = codec ? DEVICE(AMediaCodec_getInputBuffer)(codec->real, index, &room) : nullptr;
  if (!real) return nullptr;
  std::lock_guard lock(codec->mutex);
  auto* const copy = codec->in[index].take(real, room);
  if (size) *size = copy ? static_cast<std::uint32_t>(room) : 0;
  return copy;
}
int codec_give_input(Address c, std::uint32_t index, std::int32_t from, std::uint32_t size, std::uint64_t time, std::uint32_t flags) {
  const auto codec = find<Codec>(c);
  if (!codec) return kNoSuchObject;
  {
    std::lock_guard lock(codec->mutex);
    if (const auto it = codec->in.find(index); it != codec->in.end() && it->second.real) {
      auto& b = it->second;
      if (from < 0 || static_cast<std::uint64_t>(from) + size > b.size) return kNoSuchThing;
      std::memcpy(b.real + from, static_cast<const std::uint8_t*>(b.copy) + from, size);
      b.done();
    }
  }
  return DEVICE(AMediaCodec_queueInputBuffer)(codec->real, index, from, size, time, flags);
}
static_assert(sizeof(AMediaCodecBufferInfo) == 24 && offsetof(AMediaCodecBufferInfo, presentationTimeUs) == 8);  // on both sides
std::int32_t codec_next_output(Address c, AMediaCodecBufferInfo* info, std::int64_t wait) {
  const auto codec = find<Codec>(c);
  return codec && info ? static_cast<std::int32_t>(DEVICE(AMediaCodec_dequeueOutputBuffer)(codec->real, info, wait)) : kNoSuchObject;
}
void* codec_output(Address c, std::uint32_t index, std::uint32_t* size) {
  const auto codec = find<Codec>(c);
  std::size_t bytes = 0;
  auto* const real = codec ? DEVICE(AMediaCodec_getOutputBuffer)(codec->real, index, &bytes) : nullptr;
  if (size) *size = 0;
  if (!real || !bytes) return nullptr;  // a picture that goes to a surface
  std::lock_guard lock(codec->mutex);
  auto* const copy = codec->out[index].take(real, bytes);
  if (!copy) return nullptr;
  std::memcpy(copy, real, bytes);
  if (size) *size = static_cast<std::uint32_t>(bytes);
  return copy;
}
Address codec_output_format(Address c) {
  const auto codec = find<Codec>(c);
  return codec ? keep<Format>(DEVICE(AMediaCodec_getOutputFormat)(codec->real)) : Address{};
}
void codec_done_with(Codec& codec, std::uint32_t index) {
  std::lock_guard lock(codec.mutex);
  if (const auto it = codec.out.find(index); it != codec.out.end()) it->second.done();
}
int codec_release(Address c, std::uint32_t index, bool show) {
  const auto codec = find<Codec>(c);
  if (!codec) return kNoSuchObject;
  codec_done_with(*codec, index);
  return DEVICE(AMediaCodec_releaseOutputBuffer)(codec->real, index, show);
}
int codec_release_at(Address c, std::uint32_t index, std::int64_t time) {
  const auto codec = find<Codec>(c);
  if (!codec) return kNoSuchObject;
  codec_done_with(*codec, index);
  return DEVICE(AMediaCodec_releaseOutputBufferAtTime)(codec->real, index, time);
}
int codec_new_surface(Address c, std::uint32_t window) {
  const auto codec = find<Codec>(c);
  auto* const surface = static_cast<ANativeWindow*>(named_object(Kind::window, window));
  if (!codec) return kNoSuchObject;
  return surface ? DEVICE(AMediaCodec_setOutputSurface)(codec->real, surface) : kNoSuchThing;
}

constexpr Function kMedia[]{
    PLAIN("AMediaFormat_new", format_new), PLAIN("AMediaFormat_delete", format_delete), PLAIN("AMediaFormat_toString", format_text),
    {"AMediaFormat_getInt32", &Plain<get_int>::call}, {"AMediaFormat_getInt64", &Plain<get_long>::call},
    {"AMediaFormat_getFloat", &Plain<get_float>::call}, {"AMediaFormat_getDouble", &Plain<get_double>::call},
    PLAIN("AMediaFormat_getString", format_get_string), PLAIN("AMediaFormat_getBuffer", format_get_buffer),
    {"AMediaFormat_setInt32", &Plain<set_int>::call}, {"AMediaFormat_setInt64", &Plain<set_long>::call},
    {"AMediaFormat_setFloat", &Plain<set_float>::call}, {"AMediaFormat_setDouble", &Plain<set_double>::call},
    {"AMediaFormat_setString", &Plain<set_string>::call}, PLAIN("AMediaFormat_setBuffer", format_set_buffer),
    PLAIN("AMediaExtractor_new", extractor_new), PLAIN("AMediaExtractor_delete", extractor_delete), PLAIN("AMediaExtractor_setDataSourceFd", extractor_open_file),
    PLAIN("AMediaExtractor_setDataSource", extractor_open), PLAIN("AMediaExtractor_setDataSourceCustom", extractor_open_source),
    PLAIN("AMediaExtractor_getTrackCount", extractor_tracks), PLAIN("AMediaExtractor_getTrackFormat", extractor_format),
    PLAIN("AMediaExtractor_selectTrack", extractor_select), PLAIN("AMediaExtractor_unselectTrack", extractor_unselect),
    PLAIN("AMediaExtractor_readSampleData", extractor_read), PLAIN("AMediaExtractor_getSampleFlags", extractor_flags),
    PLAIN("AMediaExtractor_getSampleTrackIndex", extractor_track), PLAIN("AMediaExtractor_getSampleTime", extractor_time),
    PLAIN("AMediaExtractor_advance", extractor_advance), PLAIN("AMediaExtractor_seekTo", extractor_seek),
    PLAIN("AMediaDataSource_new", source_new), PLAIN("AMediaDataSource_delete", source_delete), {"AMediaDataSource_setUserdata", &Plain<source_user>::call},
    {"AMediaDataSource_setReadAt", &Plain<source_reads>::call}, {"AMediaDataSource_setGetSize", &Plain<source_tells>::call},
    {"AMediaDataSource_setClose", &Plain<source_ends>::call},
    PLAIN("AMediaCodec_createDecoderByType", codec_for_type), PLAIN("AMediaCodec_createCodecByName", codec_by_name),
    PLAIN("AMediaCodec_createEncoderByType", no_encoder), PLAIN("AMediaCodec_delete", codec_delete), PLAIN("AMediaCodec_configure", codec_configure),
    PLAIN("AMediaCodec_start", codec_start), PLAIN("AMediaCodec_stop", codec_stop), PLAIN("AMediaCodec_flush", codec_flush),
    PLAIN("AMediaCodec_dequeueInputBuffer", codec_next_input), PLAIN("AMediaCodec_getInputBuffer", codec_input),
    PLAIN("AMediaCodec_queueInputBuffer", codec_give_input), PLAIN("AMediaCodec_dequeueOutputBuffer", codec_next_output),
    PLAIN("AMediaCodec_getOutputBuffer", codec_output), PLAIN("AMediaCodec_getOutputFormat", codec_output_format),
    PLAIN("AMediaCodec_releaseOutputBuffer", codec_release), PLAIN("AMediaCodec_releaseOutputBufferAtTime", codec_release_at),
    PLAIN("AMediaCodec_setOutputSurface", codec_new_surface),
};
}  // namespace

void register_media(HleLibrary& library) {
  for (const auto& one : kMedia) add(library, one.name, one.handler);
}
}  // namespace venture::a32_host
