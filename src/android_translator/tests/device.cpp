// SPDX-License-Identifier: GPL-3.0-or-later
// A device for the start tests, which run without Android: what the test game
// (guest.cpp) uses of libmediandk.so, of libEGL.so and libGLESv3.so, of the display's clock in libandroid.so, and of the
// app's libvrapi.so and libopenxr_loader.so.
// The linker sends the translator's dlopen and dlsym here. Buffers and texts lie above
// 4 GiB, as on a phone, and a game's own file is read from another thread, as
// Android does.
#define EGL_EGLEXT_PROTOTYPES
#include <EGL/egl.h>
#include <EGL/eglext.h>
#include <GLES3/gl32.h>
#include <GLES2/gl2ext.h>
#include <dlfcn.h>
#include <media/NdkMediaCodec.h>
#include <media/NdkMediaDataSource.h>
#include <media/NdkMediaExtractor.h>
#include <media/NdkMediaFormat.h>
#include <sys/mman.h>
#include <time.h>
#include <unistd.h>

#include <algorithm>
#include <array>
#include <cstring>
#include <deque>
#include <map>
#include <string>
#include <string_view>
#include <thread>
#include <utility>
#include <variant>
#include <vector>

#include <openxr/openxr.h>

#include "hle/vrapi/vrapi.h"

using Bytes = std::vector<std::uint8_t>;
struct AMediaFormat {
  std::map<std::string, std::variant<std::int32_t, std::int64_t, float, std::string, Bytes>> all;
  std::string text;
};
struct AMediaDataSource {
  void* user = nullptr;
  AMediaDataSourceReadAt read = nullptr;
  AMediaDataSourceGetSize size = nullptr;
};
struct AMediaExtractor {  // of a WAV file with a header of 44 bytes
  Bytes file;
  std::size_t at = 44;
  bool selected = false;
  std::int32_t word(std::size_t from, std::size_t size) const {
    std::int32_t out = 0;
    std::memcpy(&out, file.data() + from, size);
    return out;
  }
  std::size_t part() const { return std::min<std::size_t>(file.size() - at, 6000); }
};
struct AMediaCodec {  // hands on what it gets
  struct Piece { Bytes bytes; AMediaCodecBufferInfo info; };
  std::array<Bytes, 2> in{Bytes(8192), Bytes(8192)};
  std::array<bool, 2> taken{};
  std::deque<Piece> pieces;
  bool started = false, lent = false;
};

namespace {
// --- libmediandk.so --------------------------------------------------------------------
template <class T> bool get(AMediaFormat* f, const char* key, T* out) {
  const auto it = f->all.find(key);
  const auto* value = it == f->all.end() ? nullptr : std::get_if<T>(&it->second);
  if (value) *out = *value;
  return value;
}
template <class T> void set(AMediaFormat* f, const char* key, T value) { f->all.insert_or_assign(key, value); }
AMediaFormat* format_new() { return new AMediaFormat; }
media_status_t format_delete(AMediaFormat* f) { return delete f, AMEDIA_OK; }
bool get_string(AMediaFormat* f, const char* key, const char** out) {
  const auto it = f->all.find(key);
  const auto* value = it == f->all.end() ? nullptr : std::get_if<std::string>(&it->second);
  if (value) *out = value->c_str();
  return value;
}
void set_string(AMediaFormat* f, const char* key, const char* value) { f->all.insert_or_assign(key, std::string(value)); }
bool get_buffer(AMediaFormat* f, const char* key, void** data, std::size_t* size) {
  const auto it = f->all.find(key);
  auto* value = it == f->all.end() ? nullptr : std::get_if<Bytes>(&it->second);
  if (value) *data = value->data(), *size = value->size();
  return value;
}
void set_buffer(AMediaFormat* f, const char* key, const void* data, std::size_t size) {
  const auto* bytes = static_cast<const std::uint8_t*>(data);
  f->all.insert_or_assign(key, Bytes(bytes, bytes + size));
}
const char* to_string(AMediaFormat* f) {
  f->text.clear();
  for (const auto& [key, value] : f->all) f->text += key + (std::holds_alternative<std::string>(value) ? "=" + std::get<std::string>(value) : "") + ";";
  return f->text.c_str();
}

AMediaDataSource* source_new() { return new AMediaDataSource; }
void source_delete(AMediaDataSource* s) { delete s; }
void source_user(AMediaDataSource* s, void* user) { s->user = user; }
void source_read(AMediaDataSource* s, AMediaDataSourceReadAt read) { s->read = read; }
void source_size(AMediaDataSource* s, AMediaDataSourceGetSize size) { s->size = size; }
void source_close(AMediaDataSource*, AMediaDataSourceClose) {}

AMediaExtractor* extractor_new() { return new AMediaExtractor; }
media_status_t extractor_delete(AMediaExtractor* e) { return delete e, AMEDIA_OK; }
media_status_t opened(AMediaExtractor* e) { return e->file.size() > 44 && !std::memcmp(e->file.data(), "RIFF", 4) ? AMEDIA_OK : AMEDIA_ERROR_UNSUPPORTED; }
media_status_t open_file(AMediaExtractor* e, int file, off64_t from, off64_t size) {
  e->file.resize(static_cast<std::size_t>(size));
  return pread64(file, e->file.data(), e->file.size(), from) == size ? opened(e) : AMEDIA_ERROR_IO;
}
media_status_t open_source(AMediaExtractor* e, AMediaDataSource* s) {
  std::thread([&] {
    const auto size = s->size(s->user);
    e->file.resize(size > 0 ? static_cast<std::size_t>(size) : 0);
    for (std::size_t at = 0; at < e->file.size();) {
      const auto got = s->read(s->user, static_cast<off64_t>(at), e->file.data() + at, e->file.size() - at);
      if (got <= 0) return e->file.clear();
      at += static_cast<std::size_t>(got);
    }
  }).join();
  return opened(e);
}
std::size_t track_count(AMediaExtractor*) { return 1; }
AMediaFormat* track_format(AMediaExtractor* e, std::size_t) {
  auto* f = new AMediaFormat;
  const auto rate = e->word(24, 4), second = e->word(28, 4);
  f->all = {{"mime", std::string("audio/raw")}, {"sample-rate", rate}, {"channel-count", e->word(22, 2)},
            {"durationUs", std::int64_t(e->word(40, 4)) * 1000000 / second}};
  return f;
}
media_status_t select_track(AMediaExtractor* e, std::size_t) { return e->selected = true, AMEDIA_OK; }
media_status_t unselect_track(AMediaExtractor* e, std::size_t) { return e->selected = false, AMEDIA_OK; }
ssize_t read_sample(AMediaExtractor* e, std::uint8_t* out, std::size_t room) {
  const auto size = e->part();
  if (!e->selected || !size || size > room) return -1;
  std::memcpy(out, e->file.data() + e->at, size);
  return static_cast<ssize_t>(size);
}
std::uint32_t sample_flags(AMediaExtractor*) { return 1; }
int sample_track(AMediaExtractor* e) { return e->part() ? 0 : -1; }
std::int64_t sample_time(AMediaExtractor* e) { return e->part() ? std::int64_t(e->at - 44) * 1000000 / e->word(28, 4) : -1; }
bool advance(AMediaExtractor* e) { return e->at += e->part(), e->part() > 0; }
media_status_t seek(AMediaExtractor* e, std::int64_t time, SeekMode) {
  e->at = 44 + (static_cast<std::size_t>(time * e->word(28, 4) / 1000000) & ~std::size_t(1));
  return AMEDIA_OK;
}

AMediaCodec* codec_new(const char* type) { return std::strcmp(type, "audio/raw") ? nullptr : new AMediaCodec; }
media_status_t codec_delete(AMediaCodec* c) { return delete c, AMEDIA_OK; }
media_status_t configure(AMediaCodec*, const AMediaFormat* f, ANativeWindow*, AMediaCrypto*, std::uint32_t) {
  return f->all.contains("sample-rate") ? AMEDIA_OK : AMEDIA_ERROR_INVALID_PARAMETER;
}
media_status_t start(AMediaCodec* c) { return c->started = true, AMEDIA_OK; }
media_status_t stop(AMediaCodec* c) { return c->started = false, AMEDIA_OK; }
media_status_t flush(AMediaCodec* c) { return c->pieces.clear(), c->taken = {}, c->lent = false, AMEDIA_OK; }
ssize_t next_input(AMediaCodec* c, std::int64_t) {
  for (std::size_t i = 0; i < c->in.size(); ++i)
    if (c->started && !std::exchange(c->taken[i], true)) return static_cast<ssize_t>(i);
  return AMEDIACODEC_INFO_TRY_AGAIN_LATER;
}
std::uint8_t* input(AMediaCodec* c, std::size_t i, std::size_t* size) { return *size = c->in.at(i).size(), c->in[i].data(); }
media_status_t queue(AMediaCodec* c, std::size_t i, off_t from, std::size_t size, std::uint64_t time, std::uint32_t flags) {
  const auto* bytes = c->in.at(i).data() + from;
  c->pieces.push_back({Bytes(bytes, bytes + size), {0, static_cast<std::int32_t>(size), static_cast<std::int64_t>(time), flags}});
  std::ranges::fill(c->in[i], std::uint8_t(0xee));
  c->taken[i] = false;
  return AMEDIA_OK;
}
constexpr std::size_t output_index = 5;
ssize_t next_output(AMediaCodec* c, AMediaCodecBufferInfo* info, std::int64_t) {
  if (c->pieces.empty() || std::exchange(c->lent, true)) return AMEDIACODEC_INFO_TRY_AGAIN_LATER;
  *info = c->pieces.front().info;
  return output_index;
}
std::uint8_t* output(AMediaCodec* c, std::size_t i, std::size_t* size) {
  if (i != output_index || !c->lent) return nullptr;
  return *size = c->pieces.front().bytes.size(), c->pieces.front().bytes.data();
}
AMediaFormat* output_format(AMediaCodec*) { return new AMediaFormat{{{"pcm-encoding", 2}}, {}}; }
media_status_t release(AMediaCodec* c, std::size_t i, bool) {
  if (i != output_index || !std::exchange(c->lent, false)) return AMEDIA_ERROR_INVALID_PARAMETER;
  return c->pieces.pop_front(), AMEDIA_OK;
}
media_status_t release_at(AMediaCodec* c, std::size_t i, std::int64_t) { return release(c, i, true); }

const std::map<std::string_view, void*>& media() {
#define ONE(name, function) {#name, reinterpret_cast<void*>(static_cast<decltype(&::name)>(function))}
  static const std::map<std::string_view, void*> all{
      ONE(AMediaFormat_new, format_new), ONE(AMediaFormat_delete, format_delete), ONE(AMediaFormat_toString, to_string),
      ONE(AMediaFormat_getInt32, get), ONE(AMediaFormat_getInt64, get), ONE(AMediaFormat_getFloat, get),
      ONE(AMediaFormat_setInt32, set), ONE(AMediaFormat_setInt64, set), ONE(AMediaFormat_setFloat, set),
      ONE(AMediaFormat_getString, get_string), ONE(AMediaFormat_setString, set_string),
      ONE(AMediaFormat_getBuffer, get_buffer), ONE(AMediaFormat_setBuffer, set_buffer),
      ONE(AMediaDataSource_new, source_new), ONE(AMediaDataSource_delete, source_delete), ONE(AMediaDataSource_setUserdata, source_user),
      ONE(AMediaDataSource_setReadAt, source_read), ONE(AMediaDataSource_setGetSize, source_size), ONE(AMediaDataSource_setClose, source_close),
      ONE(AMediaExtractor_new, extractor_new), ONE(AMediaExtractor_delete, extractor_delete), ONE(AMediaExtractor_setDataSourceFd, open_file),
      ONE(AMediaExtractor_setDataSourceCustom, open_source), ONE(AMediaExtractor_getTrackCount, track_count),
      ONE(AMediaExtractor_getTrackFormat, track_format), ONE(AMediaExtractor_selectTrack, select_track),
      ONE(AMediaExtractor_unselectTrack, unselect_track), ONE(AMediaExtractor_readSampleData, read_sample),
      ONE(AMediaExtractor_getSampleFlags, sample_flags), ONE(AMediaExtractor_getSampleTrackIndex, sample_track),
      ONE(AMediaExtractor_getSampleTime, sample_time), ONE(AMediaExtractor_advance, advance), ONE(AMediaExtractor_seekTo, seek),
      ONE(AMediaCodec_createDecoderByType, codec_new), ONE(AMediaCodec_createCodecByName, codec_new), ONE(AMediaCodec_delete, codec_delete),
      ONE(AMediaCodec_configure, configure), ONE(AMediaCodec_start, start), ONE(AMediaCodec_stop, stop), ONE(AMediaCodec_flush, flush),
      ONE(AMediaCodec_dequeueInputBuffer, next_input), ONE(AMediaCodec_getInputBuffer, input), ONE(AMediaCodec_queueInputBuffer, queue),
      ONE(AMediaCodec_dequeueOutputBuffer, next_output), ONE(AMediaCodec_getOutputBuffer, output), ONE(AMediaCodec_getOutputFormat, output_format),
      ONE(AMediaCodec_releaseOutputBuffer, release), ONE(AMediaCodec_releaseOutputBufferAtTime, release_at)};
#undef ONE
  return all;
}

// --- the app's libvrapi.so ----------------------------------------------------------------
namespace vr = venture::hle::vrapi;
namespace abi = vr::abi;
// Opaque to the game: any place above 4 GiB.
template <class T> T* thing(int number) {
  static auto* const all = static_cast<std::byte*>(::mmap(nullptr, 4096, PROT_NONE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0));
  return reinterpret_cast<T*>(all + number);
}
int g_seen = 0;  // what the last frame had, for the game to ask
std::int32_t initialize(const abi::Init*) { return 0; }
abi::Mobile* enter(const abi::Mode*) { return thing<abi::Mobile>(1); }
abi::TextureSwapChain* chain(std::int32_t, std::int32_t, std::int32_t, std::int32_t, std::int32_t, bool) { return thing<abi::TextureSwapChain>(2); }
void no_chain(abi::TextureSwapChain*) {}
std::int32_t devices(abi::Mobile*, std::uint32_t index, abi::InputHeader* out) {
  constexpr abi::InputHeader all[]{{4, 1}, {64, 9}, {32, 3}, {32, 4}, {16, 7}};  // 64: a keyboard, which has no records in the translator
  if (index >= std::size(all)) return abi::no_device;
  return *out = all[index], 0;
}
std::int32_t capabilities(abi::Mobile*, abi::InputHeader* out) {
  auto& words = reinterpret_cast<abi::HandCapabilities*>(out)->capabilities;
  return words = 0x100 + out->type, reinterpret_cast<abi::HandCapabilities*>(out)->state_capabilities = 0x200 + out->id, 0;
}
std::int32_t input_state(abi::Mobile*, std::uint32_t id, abi::InputStateHeader* out) {
  out->time = 1.25;
  if (out->type == 32) {
    auto& hand = *reinterpret_cast<abi::HandState*>(out);
    hand.pinch[0] = 0.5f, hand.pinch[3] = float(id), hand.status = 0xabc;
  } else if (out->type == 16) {
    auto* words = reinterpret_cast<float*>(reinterpret_cast<std::byte*>(out) + sizeof(abi::InputStateHeader));
    std::memcpy(words, &id, 4);
    for (int i = 1; i < 7; ++i) words[i] = 0.125f * float(i);
  } else return abi::no_device;
  return 0;
}
std::int32_t hand_pose(abi::Mobile*, std::uint32_t id, double time, abi::HandPoseHeader* out) { return out->reserved = time + id, 0; }
std::int32_t hand_part(abi::Mobile*, std::int32_t side, std::uint32_t* out) { return out[1] = 0x70u + std::uint32_t(side), 0; }
void legacy_frame(abi::Mobile*, const abi::LegacyFrame* f) { g_seen = f ? int(f->frame_index) * 10 + f->layer_count : -1; }
std::int32_t frame(abi::Mobile*, const abi::Submit* f) {
  g_seen = 0;
  for (std::uint32_t i = 0; i < f->layer_count; ++i) {
    const auto& layer = *f->layers[i];
    const auto& two = reinterpret_cast<const abi::Cylinder&>(layer).textures;
    const bool whole = two[0].chain == thing<abi::TextureSwapChain>(2) && two[1].chain == two[0].chain && two[1].index == 1 && two[1].texture_matrix.m[3][3] == 9;
    g_seen = g_seen * 100 + (whole ? layer.type : 0);
  }
  return 0;
}
std::int32_t status(const abi::Java*, std::int32_t) { return g_seen; }
abi::Tracking tracked(abi::Mobile*, double) { return {}; }  // as the app answers a game that has left VR
const std::map<std::string_view, void*>& headset() {
#define ONE(name, function) {#name, reinterpret_cast<void*>(static_cast<decltype(&vr::guest::name)>(function))}
  static const std::map<std::string_view, void*> all{
      ONE(vrapi_Initialize, initialize), ONE(vrapi_EnterVrMode, enter), ONE(vrapi_CreateTextureSwapChain, chain),
      ONE(vrapi_DestroyTextureSwapChain, no_chain), ONE(vrapi_EnumerateInputDevices, devices), ONE(vrapi_GetInputDeviceCapabilities, capabilities),
      ONE(vrapi_GetCurrentInputState, input_state), ONE(vrapi_GetHandPose, hand_pose), ONE(vrapi_GetHandSkeleton, hand_part),
      ONE(vrapi_GetHandMesh, hand_part), ONE(vrapi_SubmitFrame, legacy_frame), ONE(vrapi_SubmitFrame2, frame), ONE(vrapi_GetSystemStatusInt, status),
      ONE(vrapi_GetPredictedTracking2, tracked)};
#undef ONE
  return all;
}

// --- libopenxr_loader.so ------------------------------------------------------------------
XrResult XRAPI_CALL view_kind(XrInstance, XrSystemId system, XrViewConfigurationType kind, XrViewConfigurationProperties* out) {
  if (system != 0x500000001 || out->next) return XR_ERROR_VALIDATION_FAILURE;
  return out->viewConfigurationType = kind, out->fovMutable = XR_TRUE, XR_SUCCESS;
}
XrResult XRAPI_CALL look_up(XrInstance, const char* name, PFN_xrVoidFunction* out) {
  *out = std::string_view(name) == "xrGetViewConfigurationProperties" ? reinterpret_cast<PFN_xrVoidFunction>(view_kind) : nullptr;
  return *out ? XR_SUCCESS : XR_ERROR_FUNCTION_UNSUPPORTED;
}
const std::map<std::string_view, void*>& loader() {
  static const std::map<std::string_view, void*> all{{"xrGetInstanceProcAddr", reinterpret_cast<void*>(look_up)}};
  return all;
}

// --- libandroid.so: a display that shows 72 pictures a second, and after a while 90 ---------
using Shown = void (*)(std::int64_t, void*);
struct { Shown call; void* data; } g_at_frame, g_at_rate;  // only the thread that listens to it comes here
int g_rates = 0;
void* own_looper(int) { return thing<void>(30); }
void* own_choreographer() { return thing<void>(31); }
void at_frame(void* c, Shown call, void* data) { if (c == own_choreographer()) g_at_frame = {call, data}; }
void at_rate(void* c, Shown call, void* data) { if (c == own_choreographer()) g_at_rate = {call, data}; }
int own_poll(int, int*, int*, void**) {
  if (const auto one = std::exchange(g_at_frame, {}); one.call) {
    constexpr std::int64_t step = 13'888'889;
    timespec now{};
    clock_gettime(CLOCK_MONOTONIC, &now);
    const auto shown = ((now.tv_sec * 1'000'000'000ll + now.tv_nsec) / step + 1) * step;
    now = {shown / 1'000'000'000, shown % 1'000'000'000};
    clock_nanosleep(CLOCK_MONOTONIC, TIMER_ABSTIME, &now, nullptr);
    one.call(shown, one.data);
  } else if (g_at_rate.call && g_rates < 2) {
    if (g_rates++) usleep(150'000);
    g_at_rate.call(g_rates == 1 ? 13'888'889 : 11'111'111, g_at_rate.data);
  } else usleep(100'000);
  return -2;  // ALOOPER_POLL_CALLBACK
}
const std::map<std::string_view, void*>& display() {
  static const std::map<std::string_view, void*> all{
      {"ALooper_prepare", reinterpret_cast<void*>(own_looper)}, {"ALooper_pollOnce", reinterpret_cast<void*>(own_poll)},
      {"AChoreographer_getInstance", reinterpret_cast<void*>(own_choreographer)}, {"AChoreographer_postFrameCallback64", reinterpret_cast<void*>(at_frame)},
      {"AChoreographer_registerRefreshRateCallback", reinterpret_cast<void*>(at_rate)}};
  return all;
}

// --- libEGL.so ----------------------------------------------------------------------------
bool ours(EGLDisplay d, EGLSurface s) { return d == thing<void>(10) && s == thing<void>(11); }
EGLBoolean next_frame(EGLDisplay d, EGLSurface s, EGLuint64KHR* out) { return *out = 0x500000007, ours(d, s); }
EGLBoolean timestamp_supported(EGLDisplay d, EGLSurface s, EGLint name) { return ours(d, s) && name == EGL_RENDERING_COMPLETE_TIME_ANDROID; }
EGLBoolean timestamps(EGLDisplay d, EGLSurface s, EGLuint64KHR frame, EGLint count, const EGLint* names, EGLnsecsANDROID* out) {
  for (EGLint i = 0; i < count; ++i) out[i] = EGLnsecsANDROID(frame * 1000) + names[i];
  return ours(d, s);
}

// --- libGLESv3.so: OpenGL ES 3.1, where two functions of 3.2 are extensions' and refused under their own names ------
GLenum refused = GL_NO_ERROR;
GLuint buffer_of_texture = 0;
void buffer_as_texture(GLenum target, GLenum format, GLuint buffer) { if (target == GL_TEXTURE_BUFFER && format == GL_R32UI) buffer_of_texture = buffer; }
void copy_image(GLuint from, GLenum, GLint, GLint, GLint, GLint, GLuint to, GLenum, GLint, GLint, GLint, GLint, GLsizei width, GLsizei height, GLsizei depth) {
  buffer_of_texture = from * 1000 + to * 100 + GLuint(width + height + depth);
}
}  // namespace

extern "C" {
EGLContext eglGetCurrentContext() { return thing<void>(12); }
GLenum glGetError() { return std::exchange(refused, GL_NO_ERROR); }
void glGetIntegerv(GLenum what, GLint* out) { *out = what == GL_MAJOR_VERSION ? 3 : what == GL_MINOR_VERSION ? 1 : what == GL_TEXTURE_BUFFER_BINDING ? GLint(buffer_of_texture) : 0; }
const GLubyte* glGetString(GLenum) { return reinterpret_cast<const GLubyte*>("GL_OES_copy_image GL_OES_texture_buffer GL_EXT_texture_buffer"); }
void glTexBuffer(GLenum, GLenum, GLuint) { refused = GL_INVALID_OPERATION; }
void glCopyImageSubData(GLuint, GLenum, GLint, GLint, GLint, GLint, GLuint, GLenum, GLint, GLint, GLint, GLint, GLsizei, GLsizei, GLsizei) { refused = GL_INVALID_OPERATION; }
void glBlendBarrier() { refused = GL_INVALID_OPERATION; }
EGLDisplay eglGetDisplay(EGLNativeDisplayType) { return thing<void>(10); }
EGLSurface eglCreatePbufferSurface(EGLDisplay, EGLConfig, const EGLint*) { return thing<void>(11); }
EGLint eglGetError() { return EGL_SUCCESS; }
// None without depth, as with ANGLE on Android 14's emulator; the third has the least.
EGLBoolean eglGetConfigs(EGLDisplay, EGLConfig* out, EGLint room, EGLint* count) {
  *count = out ? std::min(room, 4) : 4;
  for (EGLint i = 0; out && i < *count; ++i) out[i] = thing<void>(20 + i);
  return EGL_TRUE;
}
EGLBoolean eglGetConfigAttrib(EGLDisplay, EGLConfig config, EGLint name, EGLint* out) {
  const auto which = static_cast<int>(static_cast<std::byte*>(config) - static_cast<std::byte*>(thing<void>(20)));
  constexpr EGLint depth[]{24, 24, 16, 16}, stencil[]{8, 0, 0, 8}, samples[]{0, 4, 0, 0};
  *out = name == EGL_DEPTH_SIZE ? depth[which] : name == EGL_STENCIL_SIZE ? stencil[which] : name == EGL_SAMPLES ? samples[which] :
         name == EGL_RENDERABLE_TYPE ? EGL_OPENGL_ES2_BIT | EGL_OPENGL_ES3_BIT_KHR : name == EGL_SURFACE_TYPE ? EGL_WINDOW_BIT | EGL_PBUFFER_BIT : 8;
  return EGL_TRUE;
}
const char* eglQueryString(EGLDisplay, EGLint name) {
  return name == EGL_EXTENSIONS ? "EGL_KHR_image EGL_ANDROID_get_frame_timestamps EGL_ANDROID_native_fence_sync EGL_KHR_stream_attrib" : "1.5";
}
__eglMustCastToProperFunctionPointerType eglGetProcAddress(const char* name) {
  const std::string_view asked = name;
  const auto is = [](auto* function) { return reinterpret_cast<__eglMustCastToProperFunctionPointerType>(function); };
  return asked == "eglGetNextFrameIdANDROID" ? is(next_frame) : asked == "eglGetFrameTimestampSupportedANDROID" ? is(timestamp_supported) :
         asked == "eglGetFrameTimestampsANDROID" ? is(timestamps) : asked == "glTexBufferEXT" ? is(buffer_as_texture) :
         asked == "glCopyImageSubDataOES" ? is(copy_image) : nullptr;
}
}
namespace {
const std::map<std::string_view, void*>& driver() {
#define ONE(name) {#name, reinterpret_cast<void*>(name)}
  static const std::map<std::string_view, void*> all{ONE(glGetError), ONE(glGetIntegerv), ONE(glTexBuffer), ONE(glCopyImageSubData), ONE(glBlendBarrier)};
#undef ONE
  return all;
}
}  // namespace
extern "C" {
void* __real_dlopen(const char*, int);
void* __real_dlsym(void*, const char*);
void* __wrap_dlopen(const char* name, int flags) {
  if (name && !std::strcmp(name, "libmediandk.so")) return const_cast<std::map<std::string_view, void*>*>(&media());
  if (name && !std::strcmp(name, "libvrapi.so")) return const_cast<std::map<std::string_view, void*>*>(&headset());
  if (name && !std::strcmp(name, "libopenxr_loader.so")) return const_cast<std::map<std::string_view, void*>*>(&loader());
  if (name && !std::strcmp(name, "libGLESv3.so")) return const_cast<std::map<std::string_view, void*>*>(&driver());
  if (name && !std::strcmp(name, "libandroid.so")) return const_cast<std::map<std::string_view, void*>*>(&display());
  return __real_dlopen(name, flags);
}
void* __wrap_dlsym(void* library, const char* name) {
  if (library != &media() && library != &headset() && library != &loader() && library != &driver() && library != &display()) return __real_dlsym(library, name);
  const auto& all = *static_cast<const std::map<std::string_view, void*>*>(library);
  const auto it = all.find(name);
  return it == all.end() ? nullptr : it->second;
}
}
