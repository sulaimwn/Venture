// SPDX-License-Identifier: GPL-3.0-or-later
// OpenXR for a translated game: the ILP32 adapters of the desktop runtime
// (src/runtime/hle/openxr/a32.cpp) in front of the 64-bit libopenxr_loader.so
// beside this library. Only what names the game's own Java and EGL objects
// changes on the way.
#include <dlfcn.h>
#include <unistd.h>

#include <atomic>
#include <map>
#include <memory>
#include <mutex>
#include <string>

#include "android_translator/host.h"
#include "common/log.h"
#include "core/guest_storage.h"
#include "core/process.h"
#include "core/thread.h"
#include "gfx/a32_handles.h"
#include "hle/openxr/openxr.h"
#include "java/internal.h"
#include "java/jni32.h"

namespace venture::hle::openxr {
namespace {
constexpr const char* kLibrary = "libopenxr_loader.so";
std::atomic<XrInstance> g_instance{};

PFN_xrVoidFunction host(const char* name) {
  static const auto get = [] {
    auto* library = dlopen(kLibrary, RTLD_NOW);
    auto* out = library ? reinterpret_cast<PFN_xrGetInstanceProcAddr>(dlsym(library, "xrGetInstanceProcAddr")) : nullptr;
    if (!out) log::error("xr", "The device's {}: {}", kLibrary, dlerror());
    return out;
  }();
  PFN_xrVoidFunction out = nullptr;
  if (get && XR_FAILED(get(g_instance.load(), name, &out))) out = nullptr;
  return out;
}
#define FORWARD(name, arguments)                                           \
  const auto function = reinterpret_cast<decltype(&name)>(host(#name));    \
  return function ? function arguments : XR_ERROR_FUNCTION_UNSUPPORTED;

// The structures of the chain are copies made for this call.
template <class T>
T* chained(const void* next, int type) {
  for (auto* item = static_cast<const XrBaseInStructure*>(next); item; item = item->next)
    if (int(item->type) == type) return const_cast<T*>(reinterpret_cast<const T*>(item));
  return nullptr;
}
GuestAddr java_vm() { return reinterpret_cast<std::uintptr_t>(java::host_vm()); }
GuestAddr java_object(GuestAddr name) {
  if (!name) return 0;
  static std::mutex mutex;
  static jobject kept = nullptr;
  std::lock_guard lock(mutex);
  java::jni32::PinScope pins;
  auto* env = java::env_no_attach();
  auto* object = java::jni32::object(static_cast<std::uint32_t>(name));
  if (!kept || !env->IsSameObject(kept, object)) kept = env->NewGlobalRef(object);
  return reinterpret_cast<std::uintptr_t>(kept);
}
GuestAddr egl(gfx::a32::Handle kind, GuestAddr name) {
  return reinterpret_cast<std::uintptr_t>(gfx::a32::decode(kind, static_cast<std::uint32_t>(name)));
}

std::map<std::string, GuestAddr, std::less<>>& thunks() {
  static std::map<std::string, GuestAddr, std::less<>> all;
  return all;
}
}  // namespace

namespace guest {
#include "android_translator/openxr_forward.inc"

XrResult xrInitializeLoaderKHR(const XrLoaderInitInfoBaseHeaderKHR* info) {
  if (auto* android = chained<AndroidInit>(info, XR_TYPE_LOADER_INIT_INFO_ANDROID_KHR)) {
    android->vm = java_vm();
    android->context = java_object(android->context);
  }
  FORWARD(xrInitializeLoaderKHR, (info))
}
XrResult xrCreateInstance(const XrInstanceCreateInfo* info, XrInstance* out) {
  if (auto* android = info ? chained<AndroidInstance>(info->next, XR_TYPE_INSTANCE_CREATE_INFO_ANDROID_KHR) : nullptr) {
    android->vm = java_vm();
    android->activity = java_object(android->activity);
  }
  const auto create = reinterpret_cast<PFN_xrCreateInstance>(host("xrCreateInstance"));
  const auto result = create ? create(info, out) : XR_ERROR_FUNCTION_UNSUPPORTED;
  if (XR_SUCCEEDED(result)) g_instance = *out;
  return result;
}
XrResult xrCreateSession(XrInstance instance, const XrSessionCreateInfo* info, XrSession* out) {
  using gfx::a32::Handle;
  if (auto* gles = info ? chained<GlesBinding>(info->next, XR_TYPE_GRAPHICS_BINDING_OPENGL_ES_ANDROID_KHR) : nullptr) try {
      gles->display = egl(Handle::display, gles->display);
      gles->config = egl(Handle::config, gles->config);
      gles->context = egl(Handle::context, gles->context);
    } catch (const gfx::a32::BadHandle&) {
      log::warn("xr", "xrCreateSession: not this process's EGL objects");
      return XR_ERROR_GRAPHICS_DEVICE_INVALID;
    }
  FORWARD(xrCreateSession, (instance, info, out))
}
XrResult xrGetOpenGLESGraphicsRequirementsKHR(XrInstance instance, XrSystemId system, GlesRequirements* out) {
  FORWARD(xrGetOpenGLESGraphicsRequirementsKHR, (instance, system, out))
}
XrResult xrConvertTimespecTimeToTimeKHR(XrInstance instance, const Timespec* from, XrTime* to) {
  FORWARD(xrConvertTimespecTimeToTimeKHR, (instance, from, to))
}
XrResult xrConvertTimeToTimespecTimeKHR(XrInstance instance, XrTime from, Timespec* to) {
  FORWARD(xrConvertTimeToTimespecTimeKHR, (instance, from, to))
}
XrResult xrSetAndroidApplicationThreadKHR(XrSession session, std::int32_t type, std::uint32_t tid) {
  // As in vrapi.cpp: the guest counts its threads itself.
  auto* thread = GuestThread::current();
  if (!thread || static_cast<std::uint32_t>(thread->tid()) != tid) return XR_SUCCESS;
  FORWARD(xrSetAndroidApplicationThreadKHR, (session, type, static_cast<std::uint32_t>(gettid())))
}
// A function is there for the game when the device has it and a 32-bit form exists.
XrResult xrGetInstanceProcAddr(XrInstance, const char* name, PFN_xrVoidFunction* out) {
  if (!name || !out) return XR_ERROR_VALIDATION_FAILURE;
  *out = nullptr;
  const auto it = thunks().find(std::string_view(name));
  if (it == thunks().end() || !host(name)) return XR_ERROR_FUNCTION_UNSUPPORTED;
  *out = reinterpret_cast<PFN_xrVoidFunction>(static_cast<std::uintptr_t>(it->second));
  return XR_SUCCESS;
}
#undef FORWARD
}  // namespace guest
}  // namespace venture::hle::openxr

namespace venture::a32_host {
void register_openxr() {
  using namespace hle::openxr;
  register_a32_adapters();
  auto lib = std::make_shared<HleLibrary>(kLibrary, std::vector<std::string>{process_config().guest_native_lib_dir() + "/" + kLibrary});
  const auto offer = [&](const char* name) {
    if (!hle::a32::callable(kLibrary, name)) return;
    const auto thunk = hle::make_thunk(kLibrary, name, hle::a32::diagnostic);  // the adapter by this name serves it
    thunks().emplace(name, thunk);
    lib->add_function(name, thunk);
  };
#define VENTURE_XR_COMMAND(name, extension, manual) offer(#name);
#include "hle/openxr/generated/commands.inc"
#undef VENTURE_XR_COMMAND
  for (auto name : {"xrSetAndroidApplicationThreadKHR", "xrGetOpenGLESGraphicsRequirementsKHR", "xrConvertTimespecTimeToTimeKHR",
                    "xrConvertTimeToTimespecTimeKHR"})
    offer(name);
  if (const auto it = thunks().find("xrInitializeLoaderKHR"); it != thunks().end())
    lib->add_function("_Z21xrInitializeLoaderKHRPK29XrLoaderInitInfoBaseHeaderKHR", it->second);
  Linker::get().register_hle_library(std::move(lib));
}
}  // namespace venture::a32_host
