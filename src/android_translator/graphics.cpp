// SPDX-License-Identifier: GPL-3.0-or-later
// EGL and OpenGL ES for a translated game, on the device's driver: each guest
// call becomes the same call on the same thread. Only what ILP32 changes is
// done here: 32-bit names for EGL and sync objects, pointer arrays, strings
// and mapped buffers in the guest's address space. The desktop's libraries
// (src/runtime/hle/egl, hle/gles) emulate a Quest on ANGLE instead.
#define EGL_EGLEXT_PROTOTYPES
#define GL_GLEXT_PROTOTYPES
#include <EGL/egl.h>
#include <EGL/eglext.h>
#include <GLES3/gl32.h>
#include <GLES2/gl2ext.h>
#include <dlfcn.h>

#include <algorithm>
#include <atomic>
#include <cstring>
#include <initializer_list>
#include <map>
#include <mutex>
#include <set>
#include <string>
#include <vector>

#include "android_translator/host.h"
#include "android_translator/plain.h"
#include "common/log.h"
#include "core/guest_storage.h"
#include "gfx/a32_handles.h"
#include "gfx/dispatch.h"

namespace venture::gfx {
// The desktop checks framebuffers for ASTC textures its GPU cannot decode.
bool validate_gl_call(GlCheck) { return true; }

namespace {
using a32::Handle;
using hle::CallContext;
using hle::Execution;
constexpr auto kGles = "libGLESv2.so", kEgl = "libEGL.so";

// The guest's own EGL error (a stale 32-bit name), until eglGetError.
thread_local EGLint egl_error = EGL_SUCCESS;
// GL errors found before the driver saw the call, until glGetError.
thread_local GLenum gl_error = GL_NO_ERROR;
void fail_gl(GLenum error) {
  if (gl_error == GL_NO_ERROR) gl_error = error;
}

void* gl_symbol(const char* name) {
  static void* const library = dlopen("libGLESv3.so", RTLD_NOW);
  return library ? dlsym(library, name) : nullptr;
}
}  // namespace

namespace a32 {
void invalid_handle(CallContext& ctx, Handle kind) {
  if (ctx.info().library == kEgl)
    egl_error = kind == Handle::display ? EGL_BAD_DISPLAY : kind == Handle::config ? EGL_BAD_CONFIG :
                kind == Handle::context ? EGL_BAD_CONTEXT : kind == Handle::surface ? EGL_BAD_SURFACE : EGL_BAD_PARAMETER;
  else if (ctx.info().name != "glIsSync") fail_gl(GL_INVALID_VALUE);
  ctx.return_x(ctx.info().name == "glClientWaitSync" ? GL_WAIT_FAILED : 0);
}
void abi_failure(CallContext& ctx, int error) {
  hle::a32::fail(ctx, error);
  if (ctx.info().library == kEgl) egl_error = EGL_BAD_PARAMETER;
  else fail_gl(GL_INVALID_OPERATION);
  ctx.return_x(ctx.info().name == "glClientWaitSync" ? GL_WAIT_FAILED : 0);
}
}  // namespace a32

namespace {
// ---- EGL ----
EGLint get_error() {
  const auto host = eglGetError(), own = std::exchange(egl_error, EGL_SUCCESS);
  return own != EGL_SUCCESS ? own : host;
}
// Meta's sample code, which most native games began with, walks the whole list of configurations for one without
// depth and gives up where there is none, as with some drivers. The one with the least of it then says it has none.
std::atomic<bool> walks_configs{false};
EGLConfig plain_config(EGLDisplay display) {
  const auto value = [&](EGLConfig config, EGLint name) {
    EGLint out = 0;
    eglGetConfigAttrib(display, config, name, &out);
    return out;
  };
  EGLint count = 0;
  if (!eglGetConfigs(display, nullptr, 0, &count) || count <= 0) return nullptr;
  std::vector<EGLConfig> all(static_cast<std::size_t>(count));
  if (!eglGetConfigs(display, all.data(), count, &count)) return nullptr;
  all.resize(static_cast<std::size_t>(count));
  constexpr EGLint surfaces = EGL_WINDOW_BIT | EGL_PBUFFER_BIT;
  EGLConfig best = nullptr;
  EGLint extra = 0;
  for (auto* const config : all) {
    if (value(config, EGL_RED_SIZE) != 8 || value(config, EGL_GREEN_SIZE) != 8 || value(config, EGL_BLUE_SIZE) != 8 ||
        value(config, EGL_ALPHA_SIZE) != 8 || value(config, EGL_SAMPLES) || !(value(config, EGL_RENDERABLE_TYPE) & EGL_OPENGL_ES3_BIT_KHR) ||
        (value(config, EGL_SURFACE_TYPE) & surfaces) != surfaces)
      continue;
    const auto bits = value(config, EGL_DEPTH_SIZE) + value(config, EGL_STENCIL_SIZE);
    if (!bits) return nullptr;  // there is a plain one
    if (!best || bits < extra) best = config, extra = bits;
  }
  if (best) log::info("egl", "No configuration without depth among {}: one with {} bits of it is offered as such", count, extra);
  return best;
}
EGLBoolean config_attribute(EGLDisplay display, EGLConfig config, EGLint name, EGLint* out) {
  const auto ok = eglGetConfigAttrib(display, config, name, out);
  if (!ok || !out || !*out || (name != EGL_DEPTH_SIZE && name != EGL_STENCIL_SIZE) || !walks_configs) return ok;
  static std::once_flag once;
  static EGLConfig offered = nullptr;
  std::call_once(once, [&] { offered = plain_config(display); });
  if (offered && config == offered) *out = 0;
  return ok;
}
EGLBoolean configs(EGLDisplay display, const EGLint* attributes, std::uint32_t* out, EGLint capacity, EGLint* count, bool choose) {
  std::vector<EGLConfig> found(out && capacity > 0 ? static_cast<std::size_t>(capacity) : 0);
  EGLint written = 0;
  const auto ok = choose ? eglChooseConfig(display, attributes, out ? found.data() : nullptr, capacity, &written)
                         : eglGetConfigs(display, out ? found.data() : nullptr, capacity, &written);
  if (!ok) return ok;
  if (out)
    for (EGLint i = 0; i < std::min(written, capacity); ++i) {
      const auto name = a32::encode(Handle::config, found[i]);
      hle::a32::write_bytes(h2g(out) + 4ull * i, &name, 4);
    }
  if (count) hle::a32::write_bytes(h2g(count), &written, 4);
  return ok;
}
EGLBoolean choose_config(EGLDisplay d, const EGLint* attributes, std::uint32_t* out, EGLint capacity, EGLint* count) {
  return configs(d, attributes, out, capacity, count, true);
}
EGLBoolean get_configs(EGLDisplay d, std::uint32_t* out, EGLint capacity, EGLint* count) {
  if (out) walks_configs = true;
  return configs(d, nullptr, out, capacity, count, false);
}
EGLBoolean make_current(EGLDisplay d, EGLSurface draw, EGLSurface read, EGLContext context) {
  const auto ok = eglMakeCurrent(d, draw, read, context);
  if (ok && context) a32_host::listen_to_driver();
  return ok;
}
EGLSurface create_window_surface(EGLDisplay d, EGLConfig config, std::uintptr_t window, const EGLint* attributes) {
  auto* native = static_cast<ANativeWindow*>(a32_host::named_object(a32_host::Kind::window, static_cast<std::uint32_t>(window)));
  if (!native) {
    egl_error = EGL_BAD_NATIVE_WINDOW;
    return EGL_NO_SURFACE;
  }
  return eglCreateWindowSurface(d, config, native, attributes);
}
EGLDisplay get_display(std::uintptr_t) { return eglGetDisplay(EGL_DEFAULT_DISPLAY); }
EGLBoolean destroy_context(EGLDisplay d, EGLContext context) {
  const auto ok = eglDestroyContext(d, context);
  if (ok) a32::retire(Handle::context, context);
  return ok;
}
EGLBoolean destroy_surface(EGLDisplay d, EGLSurface surface) {
  const auto ok = eglDestroySurface(d, surface);
  if (ok) a32::retire(Handle::surface, surface);
  return ok;
}
// Without what has no 32-bit form here: hardware buffers, and fences as Android's own numbers for files.
const char* query_string(EGLDisplay d, EGLint name) {
  const auto* text = eglQueryString(d, name);
  if (!text || name != EGL_EXTENSIONS) return text ? low_string(text) : nullptr;
  std::string all;
  for (std::string_view rest(text); !rest.empty();) {
    const auto end = std::min(rest.find(' '), rest.size());
    const auto one = rest.substr(0, end);
    if (!one.empty() && one != "EGL_ANDROID_get_native_client_buffer" && one != "EGL_ANDROID_native_fence_sync" &&
        one != "EGL_KHR_reusable_sync" && !one.starts_with("EGL_KHR_stream") && !one.starts_with("EGL_KHR_lock_surface"))
      all.append(one).append(" ");
    rest.remove_prefix(std::min(end + 1, rest.size()));
  }
  return low_string(all);
}
template <class F> F egl_extension(const char* name) { return reinterpret_cast<F>(eglGetProcAddress(name)); }
EGLSyncKHR create_sync(EGLDisplay d, EGLenum type, const EGLint* attributes) {
  static const auto f = egl_extension<PFNEGLCREATESYNCKHRPROC>("eglCreateSyncKHR");
  return f ? f(d, type, attributes) : EGL_NO_SYNC_KHR;
}
EGLBoolean destroy_sync(EGLDisplay d, EGLSyncKHR sync) {
  static const auto f = egl_extension<PFNEGLDESTROYSYNCKHRPROC>("eglDestroySyncKHR");
  const auto ok = f ? f(d, sync) : EGL_FALSE;
  if (ok) a32::retire(Handle::egl_sync, sync);
  return ok;
}
EGLint client_wait_sync(EGLDisplay d, EGLSyncKHR sync, EGLint flags, EGLTimeKHR timeout) {
  static const auto f = egl_extension<PFNEGLCLIENTWAITSYNCKHRPROC>("eglClientWaitSyncKHR");
  return f ? f(d, sync, flags, timeout) : EGL_FALSE;
}
EGLint wait_sync(EGLDisplay d, EGLSyncKHR sync, EGLint flags) {
  static const auto f = egl_extension<PFNEGLWAITSYNCKHRPROC>("eglWaitSyncKHR");
  return f ? f(d, sync, flags) : EGL_FALSE;
}
EGLBoolean sync_attribute(EGLDisplay d, EGLSyncKHR sync, EGLint attribute, EGLint* value) {
  static const auto f = egl_extension<PFNEGLGETSYNCATTRIBKHRPROC>("eglGetSyncAttribKHR");
  return f ? f(d, sync, attribute, value) : EGL_FALSE;
}
EGLImageKHR create_image(EGLDisplay d, EGLContext context, EGLenum target, EGLClientBuffer buffer, const EGLint* attributes) {
  static const auto f = egl_extension<PFNEGLCREATEIMAGEKHRPROC>("eglCreateImageKHR");
  if (!f || target != EGL_GL_TEXTURE_2D_KHR) {  // an AHardwareBuffer has no 32-bit name here
    egl_error = EGL_BAD_PARAMETER;
    return EGL_NO_IMAGE_KHR;
  }
  return f(d, context, target, buffer, attributes);
}
EGLBoolean destroy_image(EGLDisplay d, EGLImageKHR image) {
  static const auto f = egl_extension<PFNEGLDESTROYIMAGEKHRPROC>("eglDestroyImageKHR");
  const auto ok = f ? f(d, image) : EGL_FALSE;
  if (ok) a32::retire(Handle::image, image);
  return ok;
}
EGLBoolean presentation_time(EGLDisplay d, EGLSurface surface, EGLnsecsANDROID time) {
  static const auto f = egl_extension<PFNEGLPRESENTATIONTIMEANDROIDPROC>("eglPresentationTimeANDROID");
  return f ? f(d, surface, time) : EGL_FALSE;
}
// Android announces these on nearly every phone, and Unity 2020 calls them without a look at what it got.
struct Place { EGLDisplay display; EGLSurface surface; };
Place place(a32_host::Address d, a32_host::Address s) { return {a32::decode(Handle::display, d.at), a32::decode(Handle::surface, s.at)}; }
EGLBoolean timestamp_supported(a32_host::Address d, a32_host::Address s, EGLint name) {
  static const auto f = egl_extension<PFNEGLGETFRAMETIMESTAMPSUPPORTEDANDROIDPROC>("eglGetFrameTimestampSupportedANDROID");
  const auto at = place(d, s);
  return f ? f(at.display, at.surface, name) : EGL_FALSE;
}
EGLBoolean timing_supported(a32_host::Address d, a32_host::Address s, EGLint name) {
  static const auto f = egl_extension<PFNEGLGETCOMPOSITORTIMINGSUPPORTEDANDROIDPROC>("eglGetCompositorTimingSupportedANDROID");
  const auto at = place(d, s);
  return f ? f(at.display, at.surface, name) : EGL_FALSE;
}
EGLBoolean next_frame(a32_host::Address d, a32_host::Address s, EGLuint64KHR* out) {
  static const auto f = egl_extension<PFNEGLGETNEXTFRAMEIDANDROIDPROC>("eglGetNextFrameIdANDROID");
  const auto at = place(d, s);
  return f ? f(at.display, at.surface, out) : EGL_FALSE;
}
EGLBoolean frame_timestamps(a32_host::Address d, a32_host::Address s, EGLuint64KHR frame, EGLint count, const EGLint* names, EGLnsecsANDROID* out) {
  static const auto f = egl_extension<PFNEGLGETFRAMETIMESTAMPSANDROIDPROC>("eglGetFrameTimestampsANDROID");
  const auto at = place(d, s);
  return f ? f(at.display, at.surface, frame, count, names, out) : EGL_FALSE;
}
EGLBoolean compositor_timing(a32_host::Address d, a32_host::Address s, EGLint count, const EGLint* names, EGLnsecsANDROID* out) {
  static const auto f = egl_extension<PFNEGLGETCOMPOSITORTIMINGANDROIDPROC>("eglGetCompositorTimingANDROID");
  const auto at = place(d, s);
  return f ? f(at.display, at.surface, count, names, out) : EGL_FALSE;
}
EGLBoolean swap_with_damage(a32_host::Address d, a32_host::Address s, const EGLint* rects, EGLint count) {
  static const auto f = egl_extension<PFNEGLSWAPBUFFERSWITHDAMAGEKHRPROC>("eglSwapBuffersWithDamageKHR");
  const auto at = place(d, s);
  return f ? f(at.display, at.surface, rects, count) : eglSwapBuffers(at.display, at.surface);
}
EGLBoolean damage_region(a32_host::Address d, a32_host::Address s, EGLint* rects, EGLint count) {
  static const auto f = egl_extension<PFNEGLSETDAMAGEREGIONKHRPROC>("eglSetDamageRegionKHR");
  const auto at = place(d, s);
  return f ? f(at.display, at.surface, rects, count) : EGL_FALSE;
}
GuestAddr get_proc_address(const char* name) { return name ? guest_proc_address(name) : 0; }

// ---- GLES: strings ----
struct Extensions {
  std::vector<std::string> names;
  std::string all;
  bool multisampled = false;  // GL_EXT_multisampled_render_to_texture
};
// What this layer cannot carry: callbacks and persistent mappings into the
// guest, 64-bit pointers handed out by the driver, and external OS memory.
bool offered(std::string_view name) {
  if (name.find("debug") != name.npos || name.find("external_buffer") != name.npos ||
      name.find("memory_object") != name.npos || name.find("semaphore") != name.npos) return false;
  return name != "GL_EXT_buffer_storage" && name != "GL_KHR_debug";
}
// Quest games that draw both eyes at once, and smoothed, need GL_OVR_multiview_multisampled_render_to_texture.
// Google's OpenGL ES on Vulkan, the driver of phones with Samsung's own chips among others, has multiview but
// not that, and such games stay black. They get both eyes there, without the smoothing.
constexpr std::string_view kViews = "GL_OVR_multiview", kSmoothViews = "GL_OVR_multiview_multisampled_render_to_texture";
std::atomic<bool> stand_in_for_smooth_views{false};
const Extensions& extensions() {
  static std::mutex mutex;
  static std::map<GLint, Extensions> by_version;
  std::lock_guard lock(mutex);
  GLint major = 0;
  glGetIntegerv(GL_MAJOR_VERSION, &major);
  while (major < 3 && glGetError() != GL_NO_ERROR) {}
  auto [it, added] = by_version.try_emplace(major);
  if (added) {
    const auto* text = reinterpret_cast<const char*>(glGetString(GL_EXTENSIONS));
    std::string_view rest(text ? text : "");
    while (!rest.empty()) {
      const auto end = std::min(rest.find(' '), rest.size());
      if (const auto name = rest.substr(0, end); !name.empty() && offered(name)) {
        it->second.names.emplace_back(name);
        it->second.all.append(name).append(" ");
      }
      rest.remove_prefix(std::min(end + 1, rest.size()));
    }
    if (it->second.names.empty()) {  // no current context
      by_version.erase(it);
      static const Extensions none;
      return none;
    }
    const auto has = [&](std::string_view name) { return std::ranges::find(it->second.names, name) != it->second.names.end(); };
    it->second.multisampled = has("GL_EXT_multisampled_render_to_texture");
    if (has(kViews) && !has(kSmoothViews)) {
      // Nor do they draw both eyes at once while a game measures the time it takes.
      std::erase(it->second.names, "GL_EXT_disjoint_timer_query");
      it->second.names.emplace_back(kSmoothViews);
      it->second.all.clear();
      for (const auto& name : it->second.names) it->second.all.append(name).append(" ");
      if (!stand_in_for_smooth_views.exchange(true)) log::info("gles", "This driver draws both eyes at once only without smoothing");
    }
  }
  return it->second;
}
// Android's own library has the function whatever the driver can do.
void smooth_views(GLenum target, GLenum attachment, GLuint texture, GLint level, GLsizei samples, GLint first, GLsizei count) {
  static const auto smooth = reinterpret_cast<PFNGLFRAMEBUFFERTEXTUREMULTISAMPLEMULTIVIEWOVRPROC>(
      eglGetProcAddress("glFramebufferTextureMultisampleMultiviewOVR"));
  static const auto plain = reinterpret_cast<PFNGLFRAMEBUFFERTEXTUREMULTIVIEWOVRPROC>(eglGetProcAddress("glFramebufferTextureMultiviewOVR"));
  extensions();
  if (stand_in_for_smooth_views && plain) plain(target, attachment, texture, level, first, count);
  else if (smooth) smooth(target, attachment, texture, level, samples, first, count);
}
// EGL gives native games an address for these on drivers that lack them, too. There they draw without smoothing.
bool without_samples() {
  const auto& all = extensions();  // empty without a context
  return !all.names.empty() && !all.multisampled;
}
void multisampled_storage(GLenum target, GLsizei samples, GLenum format, GLsizei width, GLsizei height) {
  static const auto smooth = egl_extension<PFNGLRENDERBUFFERSTORAGEMULTISAMPLEEXTPROC>("glRenderbufferStorageMultisampleEXT");
  if (smooth && !without_samples()) smooth(target, samples, format, width, height);
  else glRenderbufferStorage(target, format, width, height);
}
void multisampled_texture(GLenum target, GLenum attachment, GLenum kind, GLuint texture, GLint level, GLsizei samples) {
  static const auto smooth = egl_extension<PFNGLFRAMEBUFFERTEXTURE2DMULTISAMPLEEXTPROC>("glFramebufferTexture2DMultisampleEXT");
  if (smooth && !without_samples()) smooth(target, attachment, kind, texture, level, samples);
  else glFramebufferTexture2D(target, attachment, kind, texture, level);
}
// Android has an address for each function of OpenGL ES 3.2 whatever the driver can do, so Unity takes the plain names
// also where an older context has them from an extension alone. Google's driver (ANGLE) refuses those there: a game
// that copies its picture stayed black, and one that hands a buffer to a compute shader as an image ended in the driver.
void* earlier_name(const char* name, std::initializer_list<const char*> brought_by) {
  GLint major = 0, minor = 0;
  glGetIntegerv(GL_MAJOR_VERSION, &major);
  glGetIntegerv(GL_MINOR_VERSION, &minor);
  if (major * 10 + minor >= 32) return nullptr;
  const auto& here = extensions().names;
  for (const std::string_view one : brought_by)  // GL_EXT_copy_image: glCopyImageSubDataEXT
    if (std::ranges::find(here, one) != here.end())
      if (auto* const out = eglGetProcAddress((name + std::string(one.substr(3, 3))).c_str())) {
        static std::once_flag once;
        std::call_once(once, [&] { log::info("gles", "OpenGL ES {}.{}: functions of 3.2 go to its extensions", major, minor); });
        return reinterpret_cast<void*>(out);
      }
  return nullptr;
}
template <std::size_t N> struct Text {
  char text[N];
  consteval Text(const char (&t)[N]) { std::copy_n(t, N, text); }
};
template <auto Plain, Text Name, Text... Extensions> struct Since32;
template <class R, class... A, R (GL_APIENTRY* Plain)(A...), Text Name, Text... Extensions> struct Since32<Plain, Name, Extensions...> {
  static R call(A... arguments) {
    static const auto earlier = reinterpret_cast<R(GL_APIENTRY*)(A...)>(earlier_name(Name.text, {Extensions.text...}));
    return (earlier ? earlier : Plain)(arguments...);
  }
};
const GLubyte* gl_text(const char* text) { return text ? reinterpret_cast<const GLubyte*>(low_string(text)) : nullptr; }
const GLubyte* get_string(GLenum name) {
  if (name == GL_EXTENSIONS) return gl_text(extensions().all.c_str());
  return gl_text(reinterpret_cast<const char*>(glGetString(name)));
}
const GLubyte* get_string_i(GLenum name, GLuint index) {
  if (name != GL_EXTENSIONS) return gl_text(reinterpret_cast<const char*>(glGetStringi(name, index)));
  const auto& all = extensions();
  if (index < all.names.size()) return gl_text(all.names[index].c_str());
  fail_gl(GL_INVALID_VALUE);
  return nullptr;
}
void get_integer(GLenum name, GLint* value) {
  if (name == GL_NUM_EXTENSIONS) {
    const auto count = static_cast<GLint>(extensions().names.size());
    hle::a32::write_bytes(h2g(value), &count, 4);
  } else glGetIntegerv(name, value);
}
GLenum get_gl_error() {
  if (const auto own = std::exchange(gl_error, GL_NO_ERROR); own != GL_NO_ERROR) return own;
  return glGetError();
}

// ---- GLES: arrays of pointers ----
std::vector<const GLchar*> strings(GLsizei count, const std::uint32_t* input) {
  std::vector<const GLchar*> out(static_cast<std::size_t>(std::max(count, 0)));
  for (std::size_t i = 0; i < out.size(); ++i) {
    std::uint32_t address;
    hle::a32::read_bytes(h2g(input) + 4ull * i, &address, 4);
    out[i] = g2h<const GLchar>(address);
  }
  return out;
}
void shader_source(GLuint shader, GLsizei count, const std::uint32_t* input, const GLint* lengths) {
  glShaderSource(shader, count, strings(count, input).data(), lengths);
}
void varyings(GLuint program, GLsizei count, const std::uint32_t* input, GLenum mode) {
  glTransformFeedbackVaryings(program, count, strings(count, input).data(), mode);
}
void uniform_indices(GLuint program, GLsizei count, const std::uint32_t* input, GLuint* indices) {
  glGetUniformIndices(program, count, strings(count, input).data(), indices);
}
GLuint shader_program(GLenum type, GLsizei count, const std::uint32_t* input) {
  return glCreateShaderProgramv(type, count, strings(count, input).data());
}
void vertex_pointer(GLuint index, GLenum name, std::uint32_t* out) {
  void* pointer = nullptr;
  glGetVertexAttribPointerv(index, name, &pointer);
  const auto word = static_cast<std::uint32_t>(h2g(pointer));  // the guest's own address or offset
  hle::a32::write_bytes(h2g(out), &word, 4);
}

// ---- GLES: mapped buffers ----
// The driver's mapping lies above 4 GiB, so the guest writes a copy, which
// goes to the driver when it flushes or unmaps.
struct Mapping {
  std::byte* host;
  std::int64_t length;
  GLbitfield access;
  std::unique_ptr<GuestStorage> copy;
};
struct Mappings {
  std::mutex mutex;
  std::map<GLuint, Mapping> active;  // by buffer name; games share one set of names among their contexts
  std::multimap<std::int64_t, std::unique_ptr<GuestStorage>> spare;
  std::int64_t spare_bytes = 0;
};
Mappings& mappings() {
  static auto* out = new Mappings;
  return *out;
}
GLuint bound_buffer(GLenum target) {
  GLenum binding;
  switch (target) {
    case GL_ARRAY_BUFFER: binding = GL_ARRAY_BUFFER_BINDING; break;
    case GL_ELEMENT_ARRAY_BUFFER: binding = GL_ELEMENT_ARRAY_BUFFER_BINDING; break;
    case GL_COPY_READ_BUFFER: binding = GL_COPY_READ_BUFFER_BINDING; break;
    case GL_COPY_WRITE_BUFFER: binding = GL_COPY_WRITE_BUFFER_BINDING; break;
    case GL_PIXEL_PACK_BUFFER: binding = GL_PIXEL_PACK_BUFFER_BINDING; break;
    case GL_PIXEL_UNPACK_BUFFER: binding = GL_PIXEL_UNPACK_BUFFER_BINDING; break;
    case GL_UNIFORM_BUFFER: binding = GL_UNIFORM_BUFFER_BINDING; break;
    case GL_TRANSFORM_FEEDBACK_BUFFER: binding = GL_TRANSFORM_FEEDBACK_BUFFER_BINDING; break;
    case GL_SHADER_STORAGE_BUFFER: binding = GL_SHADER_STORAGE_BUFFER_BINDING; break;
    case GL_ATOMIC_COUNTER_BUFFER: binding = GL_ATOMIC_COUNTER_BUFFER_BINDING; break;
    case GL_DRAW_INDIRECT_BUFFER: binding = GL_DRAW_INDIRECT_BUFFER_BINDING; break;
    case GL_DISPATCH_INDIRECT_BUFFER: binding = GL_DISPATCH_INDIRECT_BUFFER_BINDING; break;
    case GL_TEXTURE_BUFFER: binding = GL_TEXTURE_BUFFER_BINDING; break;
    default: return 0;
  }
  GLint name = 0;
  glGetIntegerv(binding, &name);
  return static_cast<GLuint>(name);
}
void* map_range(GLenum target, std::int64_t offset, std::int64_t length, GLbitfield access) {
  auto* host = static_cast<std::byte*>(glMapBufferRange(target, offset, length, access));
  if (!host) return nullptr;
  auto& state = mappings();
  std::lock_guard lock(state.mutex);
  Mapping mapping{host, length, access, nullptr};
  if (auto it = state.spare.lower_bound(length); it != state.spare.end() && it->first <= 2 * length + 4096) {
    mapping.copy = std::move(it->second);
    state.spare_bytes -= it->first;
    state.spare.erase(it);
  } else {
    try {
      mapping.copy = std::make_unique<GuestStorage>();
      mapping.copy->resize(static_cast<std::uint64_t>(length));
    } catch (const std::exception&) {
      glUnmapBuffer(target);
      fail_gl(GL_OUT_OF_MEMORY);
      return nullptr;
    }
  }
  auto* guest = g2h(mapping.copy->address());
  // Bytes the guest does not write keep their value unless it gave them up.
  if ((access & GL_MAP_READ_BIT) || !(access & (GL_MAP_INVALIDATE_RANGE_BIT | GL_MAP_INVALIDATE_BUFFER_BIT)))
    std::memcpy(guest, host, static_cast<std::size_t>(length));
  state.active.insert_or_assign(bound_buffer(target), std::move(mapping));
  return guest;
}
void* map_whole(GLenum target, GLenum) {
  GLint size = 0;
  glGetBufferParameteriv(target, GL_BUFFER_SIZE, &size);
  return size > 0 ? map_range(target, 0, size, GL_MAP_WRITE_BIT) : nullptr;
}
void flush_range(GLenum target, std::int64_t offset, std::int64_t length) {
  auto& state = mappings();
  {
    std::lock_guard lock(state.mutex);
    if (const auto it = state.active.find(bound_buffer(target)); it != state.active.end() && offset >= 0 && length > 0 &&
        offset <= it->second.length && length <= it->second.length - offset)
      std::memcpy(it->second.host + offset, g2h(it->second.copy->address() + offset), static_cast<std::size_t>(length));
  }
  glFlushMappedBufferRange(target, offset, length);
}
GLboolean unmap(GLenum target) {
  auto& state = mappings();
  std::lock_guard lock(state.mutex);
  if (const auto it = state.active.find(bound_buffer(target)); it != state.active.end()) {
    auto& m = it->second;
    if ((m.access & GL_MAP_WRITE_BIT) && !(m.access & GL_MAP_FLUSH_EXPLICIT_BIT))
      std::memcpy(m.host, g2h(m.copy->address()), static_cast<std::size_t>(m.length));
    if (state.spare_bytes + m.length <= 16 << 20) {
      state.spare_bytes += m.length;
      state.spare.emplace(m.length, std::move(m.copy));
    }
    state.active.erase(it);
  }
  return glUnmapBuffer(target);
}
void buffer_pointer(GLenum target, GLenum name, std::uint32_t* out) {
  std::uint32_t word = 0;
  if (name == GL_BUFFER_MAP_POINTER) {
    auto& state = mappings();
    std::lock_guard lock(state.mutex);
    if (const auto it = state.active.find(bound_buffer(target)); it != state.active.end())
      word = h2g32(g2h(it->second.copy->address()));
  }
  hle::a32::write_bytes(h2g(out), &word, 4);
}
void delete_buffers(GLsizei count, const GLuint* names) {
  if (count > 0 && names) {
    auto& state = mappings();
    std::lock_guard lock(state.mutex);
    if (!state.active.empty()) for (GLsizei i = 0; i < count; ++i) state.active.erase(names[i]);
  }
  glDeleteBuffers(count, names);
}

// ---- GLES: sync and image objects ----
void delete_sync(GLsync sync) {
  glDeleteSync(sync);
  a32::retire(Handle::gl_sync, sync);
}
void image_texture(GLenum target, void* image) {
  static const auto f = egl_extension<PFNGLEGLIMAGETARGETTEXTURE2DOESPROC>("glEGLImageTargetTexture2DOES");
  if (f) f(target, image);
}

// ---- registration ----
std::recursive_mutex registry_mutex;
std::map<std::string, GuestAddr, std::less<>> gl_functions;
HleLibrary *gles_library = nullptr, *egl_functions = nullptr;

Execution execution(std::string_view name) {
  // What waits for the GPU, or allocates guest memory, leaves the JIT first.
  for (std::string_view slow : {"glFinish", "glClientWaitSync", "glReadPixels", "glReadnPixels", "glMapBuffer", "glUnmapBuffer",
                                "glFlushMappedBufferRange", "glDeleteBuffers", "glGetString", "glFenceSync", "glDeleteSync",
                                "glLinkProgram", "glCompileShader", "glProgramBinary", "glGetProgramiv", "glGetShaderiv",
                                "glShaderSource", "glGetQueryObject", "glTexImage", "glTexSubImage", "glCompressedTex"})
    if (name.starts_with(slow)) return Execution::RunLoop;
  return Execution::InJitFp;
}
bool in_jit(CallContext& c) {
  c.info().handler(c);
  return true;
}
GuestAddr add_gl(HleLibrary& library, const Command& command, void* host) {
  const auto how = execution(command.name);
  const auto thunk = hle::make_thunk(library.soname(), command.name, command.handler, host, how,
                                     how == Execution::RunLoop ? nullptr : in_jit);
  library.add_function(command.name, thunk);
  gl_functions.insert_or_assign(command.name, thunk);
  return thunk;
}
bool callback_command(std::string_view name) {
  return name.find("DebugMessage") != name.npos;
}
template <auto F> hle::Handler egl() {
  return [](CallContext& ctx) {
    if (ctx.info().name != "eglGetError") egl_error = EGL_SUCCESS;
    a32::invoke(F, ctx);
  };
}
// The same for functions that core/generated/a32_graphics.cpp does not describe.
template <auto F> void later_egl(CallContext& ctx) {
  egl_error = EGL_SUCCESS;
  try {
    a32_host::Plain<F>::call(ctx);
  } catch (const a32::BadHandle& e) {
    a32::invalid_handle(ctx, e.kind);
  }
}
}  // namespace

GuestAddr guest_proc_address(std::string_view name) {
  std::lock_guard lock(registry_mutex);
  if (const auto it = gl_functions.find(name); it != gl_functions.end())
    return hle::a32::callable(kGles, name) ? it->second : 0;
  if (name.starts_with("egl")) return egl_functions ? egl_functions->callable_symbol(name) : 0;
  // An extension's function the driver has beyond libGLESv3.so's exports.
  // Android's loader has few slots for those, so only on request.
  if (callback_command(name)) return 0;
  for (const auto& command : gl_commands())
    if (name == command.name) {
      auto* host = reinterpret_cast<void*>(eglGetProcAddress(command.name));
      return host && gles_library ? add_gl(*gles_library, command, host) : 0;
    }
  return 0;
}
}  // namespace venture::gfx

namespace venture::a32_host {
void register_graphics() {
  using namespace gfx;
  auto egl_library = std::make_shared<HleLibrary>(kEgl);
#define EGL(name, function) add(*egl_library, #name, egl<&function>())
  EGL(eglGetDisplay, get_display);
  EGL(eglInitialize, eglInitialize);
  EGL(eglTerminate, eglTerminate);
  EGL(eglGetError, get_error);
  EGL(eglChooseConfig, choose_config);
  EGL(eglGetConfigs, get_configs);
  EGL(eglGetConfigAttrib, config_attribute);
  EGL(eglCreateContext, eglCreateContext);
  EGL(eglDestroyContext, destroy_context);
  EGL(eglCreateWindowSurface, create_window_surface);
  EGL(eglCreatePbufferSurface, eglCreatePbufferSurface);
  EGL(eglDestroySurface, destroy_surface);
  EGL(eglMakeCurrent, make_current);
  EGL(eglGetCurrentContext, eglGetCurrentContext);
  EGL(eglGetCurrentDisplay, eglGetCurrentDisplay);
  EGL(eglGetCurrentSurface, eglGetCurrentSurface);
  EGL(eglSwapBuffers, eglSwapBuffers);
  EGL(eglSwapInterval, eglSwapInterval);
  EGL(eglQuerySurface, eglQuerySurface);
  EGL(eglQueryContext, eglQueryContext);
  EGL(eglQueryString, query_string);
  EGL(eglGetProcAddress, get_proc_address);
  EGL(eglBindAPI, eglBindAPI);
  EGL(eglQueryAPI, eglQueryAPI);
  EGL(eglReleaseThread, eglReleaseThread);
  EGL(eglWaitClient, eglWaitClient);
  EGL(eglWaitGL, eglWaitGL);
  EGL(eglWaitNative, eglWaitNative);
  EGL(eglSurfaceAttrib, eglSurfaceAttrib);
  EGL(eglCreateSyncKHR, create_sync);
  EGL(eglDestroySyncKHR, destroy_sync);
  EGL(eglClientWaitSyncKHR, client_wait_sync);
  EGL(eglWaitSyncKHR, wait_sync);
  EGL(eglGetSyncAttribKHR, sync_attribute);
  EGL(eglCreateImageKHR, create_image);
  EGL(eglDestroyImageKHR, destroy_image);
  EGL(eglPresentationTimeANDROID, presentation_time);
  EGL(eglBindTexImage, eglBindTexImage);
  EGL(eglReleaseTexImage, eglReleaseTexImage);
  // EGL 1.5's: a 32-bit EGLAttrib is an EGLint.
  EGL(eglCreateSync, create_sync);
  EGL(eglDestroySync, destroy_sync);
  EGL(eglClientWaitSync, client_wait_sync);
  EGL(eglWaitSync, wait_sync);
  EGL(eglGetSyncAttrib, sync_attribute);
  EGL(eglCreateImage, create_image);
  EGL(eglDestroyImage, destroy_image);
#undef EGL
  for (const auto& [name, handler] : {Function{"eglGetFrameTimestampSupportedANDROID", later_egl<&timestamp_supported>},
                                      Function{"eglGetFrameTimestampsANDROID", later_egl<&frame_timestamps>},
                                      Function{"eglGetNextFrameIdANDROID", later_egl<&next_frame>},
                                      Function{"eglGetCompositorTimingSupportedANDROID", later_egl<&timing_supported>},
                                      Function{"eglGetCompositorTimingANDROID", later_egl<&compositor_timing>},
                                      Function{"eglSwapBuffersWithDamageKHR", later_egl<&swap_with_damage>},
                                      Function{"eglSwapBuffersWithDamageEXT", later_egl<&swap_with_damage>},
                                      Function{"eglSetDamageRegionKHR", later_egl<&damage_region>}}) {
    hle::a32::register_plain(kEgl, name, handler);
    egl_library->add_function(name, hle::make_thunk(kEgl, name, handler));
  }

  auto gles = std::make_shared<HleLibrary>(kGles, std::vector<std::string>{"libGLESv3.so"});
#define ADAPT(name, function) hle::a32::register_adapter(kGles, #name, gfx::a32::wrap<&function>())
  ADAPT(glGetString, get_string);
  ADAPT(glGetStringi, get_string_i);
  ADAPT(glGetIntegerv, get_integer);
  ADAPT(glGetError, get_gl_error);
  ADAPT(glShaderSource, shader_source);
  ADAPT(glTransformFeedbackVaryings, varyings);
  ADAPT(glGetUniformIndices, uniform_indices);
  ADAPT(glCreateShaderProgramv, shader_program);
  ADAPT(glGetVertexAttribPointerv, vertex_pointer);
  ADAPT(glMapBufferRange, map_range);
  ADAPT(glMapBufferRangeEXT, map_range);
  ADAPT(glMapBufferOES, map_whole);
  ADAPT(glFlushMappedBufferRange, flush_range);
  ADAPT(glFlushMappedBufferRangeEXT, flush_range);
  ADAPT(glUnmapBuffer, unmap);
  ADAPT(glUnmapBufferOES, unmap);
  ADAPT(glGetBufferPointerv, buffer_pointer);
  ADAPT(glGetBufferPointervOES, buffer_pointer);
  ADAPT(glDeleteBuffers, delete_buffers);
  ADAPT(glFenceSync, glFenceSync);
  ADAPT(glDeleteSync, delete_sync);
  ADAPT(glIsSync, glIsSync);
  ADAPT(glWaitSync, glWaitSync);
  ADAPT(glClientWaitSync, glClientWaitSync);
  ADAPT(glGetSynciv, glGetSynciv);
  ADAPT(glEGLImageTargetTexture2DOES, image_texture);
  ADAPT(glFramebufferTextureMultisampleMultiviewOVR, smooth_views);
  ADAPT(glRenderbufferStorageMultisampleEXT, multisampled_storage);
  ADAPT(glFramebufferTexture2DMultisampleEXT, multisampled_texture);
#define SINCE_32(name, ...) ADAPT(name, (Since32<&::name, #name, __VA_ARGS__>::call))
#define INDEXED "GL_EXT_draw_buffers_indexed", "GL_OES_draw_buffers_indexed"
#define BASE_VERTEX "GL_EXT_draw_elements_base_vertex", "GL_OES_draw_elements_base_vertex"
#define BORDER "GL_EXT_texture_border_clamp", "GL_OES_texture_border_clamp"
#define BUFFER "GL_EXT_texture_buffer", "GL_OES_texture_buffer"
#define ROBUST "GL_KHR_robustness", "GL_EXT_robustness"
  SINCE_32(glCopyImageSubData, "GL_EXT_copy_image", "GL_OES_copy_image");
  SINCE_32(glTexBuffer, BUFFER);
  SINCE_32(glTexBufferRange, BUFFER);
  SINCE_32(glDrawElementsBaseVertex, BASE_VERTEX);
  SINCE_32(glDrawRangeElementsBaseVertex, BASE_VERTEX);
  SINCE_32(glDrawElementsInstancedBaseVertex, BASE_VERTEX);
  SINCE_32(glEnablei, INDEXED);
  SINCE_32(glDisablei, INDEXED);
  SINCE_32(glIsEnabledi, INDEXED);
  SINCE_32(glBlendEquationi, INDEXED);
  SINCE_32(glBlendEquationSeparatei, INDEXED);
  SINCE_32(glBlendFunci, INDEXED);
  SINCE_32(glBlendFuncSeparatei, INDEXED);
  SINCE_32(glColorMaski, INDEXED);
  SINCE_32(glTexParameterIiv, BORDER);
  SINCE_32(glTexParameterIuiv, BORDER);
  SINCE_32(glGetTexParameterIiv, BORDER);
  SINCE_32(glGetTexParameterIuiv, BORDER);
  SINCE_32(glSamplerParameterIiv, BORDER);
  SINCE_32(glSamplerParameterIuiv, BORDER);
  SINCE_32(glGetSamplerParameterIiv, BORDER);
  SINCE_32(glGetSamplerParameterIuiv, BORDER);
  SINCE_32(glFramebufferTexture, "GL_EXT_geometry_shader", "GL_OES_geometry_shader");
  SINCE_32(glPatchParameteri, "GL_EXT_tessellation_shader", "GL_OES_tessellation_shader");
  SINCE_32(glPrimitiveBoundingBox, "GL_EXT_primitive_bounding_box", "GL_OES_primitive_bounding_box");
  SINCE_32(glMinSampleShading, "GL_OES_sample_shading");
  SINCE_32(glTexStorage3DMultisample, "GL_OES_texture_storage_multisample_2d_array");
  SINCE_32(glBlendBarrier, "GL_KHR_blend_equation_advanced");
  SINCE_32(glGetGraphicsResetStatus, ROBUST);
  SINCE_32(glReadnPixels, ROBUST);
  SINCE_32(glGetnUniformfv, ROBUST);
  SINCE_32(glGetnUniformiv, ROBUST);
  SINCE_32(glGetnUniformuiv, "GL_KHR_robustness");
#undef ROBUST
#undef BUFFER
#undef BORDER
#undef BASE_VERTEX
#undef INDEXED
#undef SINCE_32
#undef ADAPT
  {
    std::lock_guard lock(registry_mutex);
    gles_library = gles.get(), egl_functions = egl_library.get();
    unsigned bound = 0;
    for (const auto& command : gl_commands())
      if (!callback_command(command.name))
        if (auto* host = gl_symbol(command.name)) {
          add_gl(*gles, command, host);
          ++bound;
        }
    log::info("gles", "{} OpenGL ES functions on the device's driver", bound);
  }
  Linker::get().register_hle_library(std::move(egl_library));
  Linker::get().register_hle_library(std::move(gles));
}
}  // namespace venture::a32_host
