// SPDX-License-Identifier: GPL-3.0-or-later
// For games that show nothing, or that stop inside the graphics driver. Two
// developer options (entry.cpp):
//   VENTURE_GL_DEBUG=1  what the driver has against the game's calls, each
//     thing once for each function and with the calls before it; those also
//     when it crashes.
//   VENTURE_GL_FRAME=40  so many seconds after the start all calls of one
//     frame, and for those that draw: onto what, from what, and the picture's
//     colour in five places; and what layers VrApi gets of it.
#include <EGL/egl.h>
#include <GLES3/gl32.h>
#include <GLES2/gl2ext.h>
#include <dlfcn.h>
#include <signal.h>
#include <ucontext.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cstdlib>
#include <deque>
#include <format>
#include <map>
#include <memory>
#include <mutex>
#include <set>
#include <string>
#include <string_view>

#include "android_translator/host.h"
#include "common/environment.h"
#include "common/log.h"
#include "hle/vrapi/abi32.h"

namespace venture::a32_host {
namespace {
using hle::CallContext;
thread_local bool asks = false;  // the driver, for the log: what it has against that is not the game's
int option(const char* name) {
  const auto* value = environment::getenv(name);
  return value ? std::atoi(value) : 0;
}

// ---- One frame ----
std::string colours(bool numbers) {
  GLint at[4]{}, pack = 0;
  glGetIntegerv(GL_VIEWPORT, at);
  glGetIntegerv(GL_PIXEL_PACK_BUFFER_BINDING, &pack);
  if (pack) glBindBuffer(GL_PIXEL_PACK_BUFFER, 0);
  std::string out;
  for (const auto [x, y] : {std::pair{4, 4}, {2, 2}, {6, 2}, {2, 6}, {6, 6}}) {
    std::array<float, 4> one{};
    std::array<GLubyte, 4> bytes{};
    glReadPixels(at[0] + at[2] * x / 8, at[1] + at[3] * y / 8, 1, 1, GL_RGBA, numbers ? GL_FLOAT : GL_UNSIGNED_BYTE, numbers ? static_cast<void*>(one.data()) : bytes.data());
    if (!numbers) std::ranges::transform(bytes, one.begin(), [](GLubyte b) { return b / 255.0f; });
    out += std::format(" ({:.2f} {:.2f} {:.2f} {:.2f})", one[0], one[1], one[2], one[3]);
  }
  if (pack) glBindBuffer(GL_PIXEL_PACK_BUFFER, static_cast<GLuint>(pack));
  return out;
}
// Where the game draws to, and what is there now.
std::string target() {
  GLint drawn = 0, read = 0, kind = 0, name = 0, bits = 0, type = 0, code = 0, layer = 0, views = 0, smooth = 0;
  glGetIntegerv(GL_DRAW_FRAMEBUFFER_BINDING, &drawn);
  if (!drawn) return "onto the window";
  glGetIntegerv(GL_READ_FRAMEBUFFER_BINDING, &read);
  glGetIntegerv(GL_SAMPLE_BUFFERS, &smooth);
  const auto about = [&](GLenum what, GLint* out) { glGetFramebufferAttachmentParameteriv(GL_DRAW_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, what, out); };
  about(GL_FRAMEBUFFER_ATTACHMENT_OBJECT_TYPE, &kind);
  auto out = std::format("onto framebuffer {}", drawn);
  if (kind == GL_NONE) return out + " (no colours)";
  about(GL_FRAMEBUFFER_ATTACHMENT_OBJECT_NAME, &name);
  about(GL_FRAMEBUFFER_ATTACHMENT_RED_SIZE, &bits);
  about(GL_FRAMEBUFFER_ATTACHMENT_COMPONENT_TYPE, &type);
  about(GL_FRAMEBUFFER_ATTACHMENT_COLOR_ENCODING, &code);
  if (kind == GL_TEXTURE) about(GL_FRAMEBUFFER_ATTACHMENT_TEXTURE_LAYER, &layer), about(GL_FRAMEBUFFER_ATTACHMENT_TEXTURE_NUM_VIEWS_OVR, &views);
  out += std::format(" ({} {}, {} bits{}{}{}{})", kind == GL_TEXTURE ? "texture" : "renderbuffer", name, bits, type == GL_FLOAT ? " float" : "",
                     code == GL_SRGB ? " srgb" : "", views > 1 ? std::format(", {} eyes", views) : "", smooth ? ", smoothed" : "");
  if (glCheckFramebufferStatus(GL_DRAW_FRAMEBUFFER) != GL_FRAMEBUFFER_COMPLETE) return out + " INCOMPLETE";
  if (smooth) return out;  // cannot be read
  GLuint own = 0;
  if (views > 1) {  // nor can both eyes at once
    glGenFramebuffers(1, &own);
    glBindFramebuffer(GL_READ_FRAMEBUFFER, own);
    glFramebufferTextureLayer(GL_READ_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, static_cast<GLuint>(name), 0, 0);
  } else glBindFramebuffer(GL_READ_FRAMEBUFFER, static_cast<GLuint>(drawn));
  out += " now" + colours(type == GL_FLOAT);
  glBindFramebuffer(GL_READ_FRAMEBUFFER, static_cast<GLuint>(read));
  if (own) glDeleteFramebuffers(1, &own);
  return out;
}
// The program that draws, and the pictures it reads.
std::string source() {
  GLint program = 0, count = 0, active = 0;
  glGetIntegerv(GL_CURRENT_PROGRAM, &program);
  if (!program) return "no program";
  glGetProgramiv(static_cast<GLuint>(program), GL_ACTIVE_UNIFORMS, &count);
  glGetIntegerv(GL_ACTIVE_TEXTURE, &active);
  auto out = std::format("program {}", program);
  for (GLint i = 0; i < count; ++i) {
    std::array<char, 80> name{};
    GLint size = 0, unit = 0, texture = 0, width = 0, height = 0, format = 0;
    GLenum type = 0;
    glGetActiveUniform(static_cast<GLuint>(program), static_cast<GLuint>(i), GLsizei(name.size()), nullptr, &size, &type, name.data());
    GLenum kind = 0, bound = 0;
    switch (type) {
      case GL_SAMPLER_2D: case GL_SAMPLER_2D_SHADOW: kind = GL_TEXTURE_2D, bound = GL_TEXTURE_BINDING_2D; break;
      case GL_SAMPLER_2D_ARRAY: case GL_SAMPLER_2D_ARRAY_SHADOW: kind = GL_TEXTURE_2D_ARRAY, bound = GL_TEXTURE_BINDING_2D_ARRAY; break;
      case GL_SAMPLER_3D: kind = GL_TEXTURE_3D, bound = GL_TEXTURE_BINDING_3D; break;
      case GL_SAMPLER_CUBE: kind = GL_TEXTURE_CUBE_MAP, bound = GL_TEXTURE_BINDING_CUBE_MAP; break;
      case GL_SAMPLER_2D_MULTISAMPLE: kind = GL_TEXTURE_2D_MULTISAMPLE, bound = GL_TEXTURE_BINDING_2D_MULTISAMPLE; break;
      case GL_SAMPLER_EXTERNAL_OES: bound = GL_TEXTURE_BINDING_EXTERNAL_OES; break;
      default: continue;
    }
    glGetUniformiv(static_cast<GLuint>(program), glGetUniformLocation(static_cast<GLuint>(program), name.data()), &unit);
    glActiveTexture(GL_TEXTURE0 + static_cast<GLenum>(unit));
    glGetIntegerv(bound, &texture);
    if (texture && kind) {
      const auto side = kind == GL_TEXTURE_CUBE_MAP ? GLenum(GL_TEXTURE_CUBE_MAP_POSITIVE_X) : kind;
      glGetTexLevelParameteriv(side, 0, GL_TEXTURE_WIDTH, &width);
      glGetTexLevelParameteriv(side, 0, GL_TEXTURE_HEIGHT, &height);
      glGetTexLevelParameteriv(side, 0, GL_TEXTURE_INTERNAL_FORMAT, &format);
    }
    out += std::format(", {} {}: {} {}x{} {:#x}", name.data(), unit, texture, width, height, format);
  }
  glActiveTexture(static_cast<GLenum>(active));
  return out;
}
std::string manner() {
  std::string out;
  for (const auto& [what, name] : {std::pair{GL_BLEND, "blend"}, {GL_DEPTH_TEST, "depth"}, {GL_STENCIL_TEST, "stencil"}, {GL_SCISSOR_TEST, "scissor"}, {GL_CULL_FACE, "cull"}})
    if (glIsEnabled(static_cast<GLenum>(what))) out += std::string(out.empty() ? "" : " ") + name;
  GLint view[4]{};
  GLboolean mask[4]{};
  glGetIntegerv(GL_VIEWPORT, view);
  glGetBooleanv(GL_COLOR_WRITEMASK, mask);
  return std::format("{},{} {}x{}{}{}{}", view[0], view[1], view[2], view[3], out.empty() ? "" : ", ", out, mask[0] && mask[1] && mask[2] ? "" : ", NOT ALL COLOURS");
}

enum Stage { waits, records, over };
std::atomic<int> stage{over};
std::chrono::steady_clock::time_point begins;
bool ends_frame(std::string_view name) { return name == "vrapi_SubmitFrame" || name == "vrapi_SubmitFrame2" || name == "xrEndFrame"; }

// ---- What came before ----
thread_local std::unique_ptr<std::deque<std::string>> calls;
// Where each texture has its picture or numbers from: a compute shader gets it by its name alone.
std::mutex textures_mutex;
std::map<GLuint, std::string> textures;
thread_local std::array<std::uint32_t, 2> first{};  // of the call's words
void remember(std::string_view name) {
  const auto [one, two] = first;
  std::lock_guard lock(textures_mutex);
  if (name == "glBindImageTexture") {
    const auto known = textures.find(two);
    calls->back() += std::format(" {{texture {}: {}}}", two, known == textures.end() ? "nothing" : known->second);
  } else if (name == "glGenTextures" || name == "glDeleteTextures") {
    std::array<GLuint, 32> names{};
    const auto count = std::min<std::size_t>(one, names.size());
    if (!count || !two) return;
    hle::a32::read_bytes(two, names.data(), count * sizeof(GLuint));
    for (std::size_t i = 0; i < count; ++i)
      if (name == "glGenTextures") textures.erase(names[i]);
      else if (const auto known = textures.find(names[i]); known != textures.end()) known->second += ", deleted";
  } else if (name.starts_with("glTexStorage") || name.starts_with("glTexImage") || name.starts_with("glCompressedTexImage") || name.starts_with("glTexBuffer") ||
             name.starts_with("glCopyTexImage") || name.starts_with("glEGLImageTarget")) {
    GLint bound = 0;
    glGetIntegerv(one == GL_TEXTURE_2D ? GL_TEXTURE_BINDING_2D : one == GL_TEXTURE_2D_ARRAY ? GL_TEXTURE_BINDING_2D_ARRAY : one == GL_TEXTURE_3D ? GL_TEXTURE_BINDING_3D :
                  one == GL_TEXTURE_BUFFER ? GL_TEXTURE_BINDING_BUFFER : one == GL_TEXTURE_CUBE_MAP || (one >= GL_TEXTURE_CUBE_MAP_POSITIVE_X && one <= GL_TEXTURE_CUBE_MAP_NEGATIVE_Z) ?
                  GL_TEXTURE_BINDING_CUBE_MAP : GL_TEXTURE_BINDING_2D_MULTISAMPLE, &bound);
    if (bound) textures.insert_or_assign(static_cast<GLuint>(bound), calls->back());
  }
}
void tell(std::string_view why) {
  log::warn("gles", "{}{}", why, calls && !calls->empty() ? "; the calls before it:" : "");
  if (calls) for (const auto& call : *calls) log::warn("gles", "  {}", call);
}
// What VrApi gets to show: from where a picture is, what part of it, and how the rays of an eye meet it.
void layers(GuestAddr frame) {
  const auto read = [](GuestAddr at, auto& out) { hle::a32::read_bytes(at, &out, sizeof(out)); };
  const auto texture = [](const auto& t) {
    std::string out = std::format("chain {:#x} picture {}, part {} {} {} {}, rays", t.chain, t.index, t.rect.x, t.rect.y, t.rect.width, t.rect.height);
    for (const auto& row : t.tan_angles.m) out += std::format(" ({} {} {} {})", row[0], row[1], row[2], row[3]);
    return out;
  };
  namespace vr = hle::vrapi::abi32;
  vr::Submit all;
  read(frame, all);
  for (std::uint32_t i = 0; i < std::min(all.layer_count, 16u); ++i) {
    std::uint32_t at = 0;
    read(all.layers + 4ull * i, at);
    vr::LayerHeader head;
    read(at, head);
    log::info("frame", "  layer {}: type {}, flags {:#x}, blending {} {}", i, head.type, head.flags, head.src_blend, head.dst_blend);
    if (head.type != 1 && head.type != 3 && head.type != 17) continue;
    vr::Projection flat;
    vr::Cylinder curved;
    if (head.type == 1) read(at, flat); else read(at, curved);
    const auto& pose = (head.type == 1 ? flat.head : curved.head).pose;
    const auto& q = pose.orientation;
    const auto& p = pose.position;
    log::info("frame", "    drawn from {} {} {}, turned {} {} {} {}", p.x, p.y, p.z, q.x, q.y, q.z, q.w);
    for (int eye = 0; eye < 2; ++eye)
      log::info("frame", "    eye {}: {}", eye, head.type == 1 ? texture(flat.textures[eye]) : texture(curved.textures[eye]));
  }
}
void heard(CallContext& c, bool before) {
  const std::string_view library = c.info().library, name = c.info().name;
  if (library != "libGLESv2.so" && library != "libEGL.so" && library != "libvrapi.so" && library != "libopenxr_loader.so") return;
  const bool recorded = stage.load(std::memory_order_relaxed) == records;
  if (before) {
    if (!calls) calls = std::make_unique<std::deque<std::string>>();
    if (calls->size() == 48) calls->pop_front();
    calls->push_back(hle::a32::described(c));
    if (library == "libGLESv2.so") try {
        hle::a32::ArgCursor32 words(c.cpu());
        first = {words.word(), words.word()};
      } catch (const hle::a32::AbiError&) { first = {}; }
    if (recorded && name == "vrapi_SubmitFrame2") try { layers(c.x(1)); } catch (const hle::a32::AbiError&) {}
    return;
  }
  if (!calls || calls->empty()) return;
  if (const auto result = hle::a32::described_result(c); !result.empty()) calls->back() += " -> " + result;
  if (library == "libGLESv2.so" && name.find("Tex") != name.npos && eglGetCurrentContext() != EGL_NO_CONTEXT) try {
      asks = true;
      remember(name);
      asks = false;
    } catch (const hle::a32::AbiError&) { asks = false; }
  if (recorded) {
    log::info("frame", "{}", calls->back());
    const bool draws = name.starts_with("glDraw") && !name.starts_with("glDrawBuffers");
    if ((draws || name == "glClear" || name.starts_with("glClearBuffer") || name.starts_with("glBlit")) && eglGetCurrentContext() != EGL_NO_CONTEXT) {
      asks = true;
      if (draws) log::info("frame", "  {}; {}", manner(), source());
      log::info("frame", "  {}", target());
      while (glGetError() != GL_NO_ERROR) {}
      asks = false;
    }
  }
  if (!ends_frame(name)) return;
  int now = stage;
  if (now == records) stage = over, log::info("frame", "The frame is over");
  else if (now == waits && std::chrono::steady_clock::now() >= begins && stage.compare_exchange_strong(now, records)) log::info("frame", "A frame begins");
}

// ---- The driver ----
void GL_APIENTRY complaint(GLenum, GLenum type, GLuint, GLenum, GLsizei, const GLchar* words, const void*) {
  static std::mutex mutex;
  static std::set<std::string> told;
  if (type != GL_DEBUG_TYPE_ERROR || !words || asks) return;
  const auto by = calls && !calls->empty() ? calls->back().substr(0, calls->back().find('(')) : std::string("?");
  std::lock_guard lock(mutex);
  if (told.size() < 40 && told.insert(by + words).second) tell(std::format("The driver about {}: {}", by, words));
}
std::array<struct sigaction, 2> others;  // SIGSEGV's and SIGBUS'
void crashed(int signal, siginfo_t* info, void* raw) {
  const auto& machine = static_cast<ucontext_t*>(raw)->uc_mcontext;
#ifdef __aarch64__
  const auto pc = machine.pc;
#else
  const auto pc = machine.gregs[REG_RIP];
#endif
  static std::atomic<bool> once{false};
  Dl_info where{};
  if (dladdr(reinterpret_cast<void*>(pc), &where) && where.dli_fname && std::string_view(where.dli_fname).find("/egl/") != std::string_view::npos && !once.exchange(true))
    tell(std::format("The driver crashes in {}", where.dli_sname ? where.dli_sname : where.dli_fname));
  const auto& next = others[signal == SIGBUS];
  if (next.sa_flags & SA_SIGINFO) next.sa_sigaction(signal, info, raw);
  else if (next.sa_handler == SIG_DFL) ::signal(signal, SIG_DFL);  // the same instruction runs again
  else if (next.sa_handler != SIG_IGN) next.sa_handler(signal);
}
}  // namespace

void listen_to_driver() {
  static const bool complains = option("VENTURE_GL_DEBUG") > 0;
  static const int seconds = option("VENTURE_GL_FRAME");
  if (!complains && seconds <= 0) return;
  static std::once_flag once;
  std::call_once(once, [] {
    begins = std::chrono::steady_clock::now() + std::chrono::seconds(seconds);
    if (seconds > 0) stage = waits;
    hle::a32::watch_calls(heard);
    if (!complains) return;
    struct sigaction action{};
    action.sa_sigaction = crashed;
    action.sa_flags = SA_SIGINFO | SA_ONSTACK;
    for (const int signal : {SIGSEGV, SIGBUS}) sigaction(signal, &action, &others[signal == SIGBUS]);
  });
  if (!complains) return;
  static std::mutex mutex;
  static std::set<EGLContext> known;
  std::lock_guard lock(mutex);
  const auto listen = reinterpret_cast<PFNGLDEBUGMESSAGECALLBACKKHRPROC>(eglGetProcAddress("glDebugMessageCallbackKHR"));
  if (!listen || !known.insert(eglGetCurrentContext()).second) return;
  listen(complaint, nullptr);
  glEnable(GL_DEBUG_OUTPUT);
  glEnable(GL_DEBUG_OUTPUT_SYNCHRONOUS);
  log::info("gles", "Listening to the graphics driver");
}
}  // namespace venture::a32_host
