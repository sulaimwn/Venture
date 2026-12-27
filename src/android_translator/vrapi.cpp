// SPDX-License-Identifier: GPL-3.0-or-later
// VrApi for a translated game: the A32 adapters of the desktop runtime
// (src/runtime/hle/vrapi/a32.cpp) in front of the arm64 libvrapi.so that
// Venture gives every adapted VrApi game (src/android_game/vrapi). The core
// lives in that library; here are only its functions, looked up by name.
#include <dlfcn.h>
#include <jni.h>
#include <unistd.h>

#include <map>
#include <memory>
#include <mutex>
#include <stdexcept>

#include "android_translator/host.h"
#include "android_translator/plain.h"
#include "common/log.h"
#include "core/guest_storage.h"
#include "core/process.h"
#include "core/thread.h"
#include "gfx/a32_handles.h"
#include "hle/vrapi/integration.h"
#include "hle/vrapi/vrapi.h"
#include "java/internal.h"
#include "java/jni32.h"
#include "xr/haptic_output.h"

namespace venture::hle::vrapi {
namespace {
void* symbol(const char* name) {
  static void* const library = [] {
    auto* out = dlopen("libvrapi.so", RTLD_NOW);
    if (!out) log::error("vrapi", "The device's libvrapi.so: {}", dlerror());
    return out;
  }();
  auto* out = library ? dlsym(library, name) : nullptr;
  if (!out) throw std::runtime_error(std::string("libvrapi.so has no ") + name);
  return out;
}
}  // namespace
namespace guest {
#define CORE(name, call)                                                     \
  static const auto core = reinterpret_cast<decltype(&name)>(symbol(#name)); \
  return core call;
#define FORWARD(result, name, parameters, arguments) \
  result name parameters { CORE(name, arguments) }
FORWARD(std::int32_t, vrapi_Initialize, (const Init* a), (a))
FORWARD(void, vrapi_Shutdown, (), ())
FORWARD(Mobile*, vrapi_EnterVrMode, (const Mode* a), (a))
FORWARD(void, vrapi_LeaveVrMode, (Mobile* a), (a))
FORWARD(double, vrapi_GetTimeInSeconds, (), ())
FORWARD(double, vrapi_GetPredictedDisplayTime, (Mobile* a, std::int64_t b), (a, b))
FORWARD(Tracking, vrapi_GetPredictedTracking2, (Mobile* a, double b), (a, b))
FORWARD(TrackingHead, vrapi_GetPredictedTracking, (Mobile* a, double b), (a, b))
FORWARD(std::int32_t, vrapi_WaitFrame, (Mobile* a, std::uint64_t b), (a, b))
FORWARD(std::int32_t, vrapi_BeginFrame, (Mobile* a, std::uint64_t b), (a, b))
FORWARD(std::int32_t, vrapi_SubmitFrame2, (Mobile* a, const Submit* b), (a, b))
FORWARD(void, vrapi_SubmitFrame, (Mobile* a, const LegacyFrame* b), (a, b))
FORWARD(TextureSwapChain*, vrapi_CreateTextureSwapChain4, (const SwapChainCreate* a), (a))
FORWARD(TextureSwapChain*, vrapi_CreateTextureSwapChain3,
        (std::int32_t a, std::int64_t b, std::int32_t c, std::int32_t d, std::int32_t e, std::int32_t f), (a, b, c, d, e, f))
FORWARD(TextureSwapChain*, vrapi_CreateTextureSwapChain2,
        (std::int32_t a, std::int32_t b, std::int32_t c, std::int32_t d, std::int32_t e, std::int32_t f), (a, b, c, d, e, f))
FORWARD(TextureSwapChain*, vrapi_CreateTextureSwapChain,
        (std::int32_t a, std::int32_t b, std::int32_t c, std::int32_t d, std::int32_t e, bool f), (a, b, c, d, e, f))
FORWARD(TextureSwapChain*, vrapi_CreateAndroidSurfaceSwapChain, (std::int32_t a, std::int32_t b), (a, b))
FORWARD(TextureSwapChain*, vrapi_CreateAndroidSurfaceSwapChain2, (std::int32_t a, std::int32_t b, bool c), (a, b, c))
FORWARD(TextureSwapChain*, vrapi_CreateAndroidSurfaceSwapChain3, (std::int32_t a, std::int32_t b, std::uint64_t c), (a, b, c))
FORWARD(std::int32_t, vrapi_GetTextureSwapChainLength, (TextureSwapChain* a), (a))
FORWARD(std::uint32_t, vrapi_GetTextureSwapChainHandle, (TextureSwapChain* a, std::int32_t b), (a, b))
FORWARD(void, vrapi_SetTextureSwapChainHandle, (TextureSwapChain* a, std::int32_t b, std::uint32_t c), (a, b, c))
FORWARD(std::int32_t, vrapi_GetTextureSwapChainSamplerState, (TextureSwapChain* a, TextureSamplerState* b), (a, b))
FORWARD(std::int32_t, vrapi_SetTextureSwapChainSamplerState, (TextureSwapChain* a, const TextureSamplerState* b), (a, b))
FORWARD(std::int32_t, vrapi_GetSystemPropertyInt, (const Java* a, std::int32_t b), (a, b))
FORWARD(float, vrapi_GetSystemPropertyFloat, (const Java* a, std::int32_t b), (a, b))
FORWARD(std::int32_t, vrapi_GetSystemPropertyFloatArray, (const Java* a, std::int32_t b, float* c, std::int32_t d), (a, b, c, d))
FORWARD(std::int32_t, vrapi_GetSystemStatusInt, (const Java* a, std::int32_t b), (a, b))
FORWARD(float, vrapi_GetSystemStatusFloat, (const Java* a, std::int32_t b), (a, b))
FORWARD(bool, vrapi_GetPropertyInt, (const Java* a, std::int32_t b, std::int32_t* c), (a, b, c))
FORWARD(void, vrapi_SetPropertyInt, (const Java* a, std::int32_t b, std::int32_t c), (a, b, c))
FORWARD(void, vrapi_SetPropertyFloat, (const Java* a, std::int32_t b, float c), (a, b, c))
FORWARD(std::int32_t, vrapi_SetClockLevels, (Mobile* a, std::int32_t b, std::int32_t c), (a, b, c))
FORWARD(std::int32_t, vrapi_SetExtraLatencyMode, (Mobile* a, std::int32_t b), (a, b))
FORWARD(std::int32_t, vrapi_SetDisplayRefreshRate, (Mobile* a, float b), (a, b))
FORWARD(std::int32_t, vrapi_SetTrackingSpace, (Mobile* a, std::int32_t b), (a, b))
FORWARD(Pose, vrapi_LocateTrackingSpace, (Mobile* a, std::int32_t b), (a, b))
FORWARD(Pose, vrapi_GetTrackingTransform, (Mobile* a, std::int32_t b), (a, b))
FORWARD(void, vrapi_RecenterPose, (Mobile* a), (a))
FORWARD(std::int32_t, vrapi_PollEvent, (Event* a), (a))
FORWARD(std::int32_t, vrapi_GetBoundaryGeometry, (Mobile* a, std::uint32_t b, std::uint32_t* c, Vec3* d), (a, b, c, d))
FORWARD(std::int32_t, vrapi_GetBoundaryOrientedBoundingBox, (Mobile* a, Pose* b, Vec3* c), (a, b, c))
FORWARD(std::int32_t, vrapi_GetBoundaryTriggerState, (Mobile* a, std::int32_t b, Boundary* c), (a, b, c))
FORWARD(std::int32_t, vrapi_EnumerateInputDevices, (Mobile* a, std::uint32_t b, InputHeader* c), (a, b, c))
FORWARD(std::int32_t, vrapi_GetInputDeviceCapabilities, (Mobile* a, InputHeader* b), (a, b))
FORWARD(std::int32_t, vrapi_GetCurrentInputState, (Mobile* a, std::uint32_t b, InputStateHeader* c), (a, b, c))
FORWARD(std::int32_t, vrapi_GetInputTrackingState, (Mobile* a, std::uint32_t b, double c, TrackingHead* d), (a, b, c, d))
FORWARD(std::int32_t, vrapi_SetRemoteEmulation, (Mobile* a, bool b), (a, b))
FORWARD(std::int32_t, vrapi_SetHapticVibrationSimple, (Mobile* a, std::uint32_t b, float c), (a, b, c))
FORWARD(std::int32_t, vrapi_SetHapticVibrationBuffer, (Mobile* a, std::uint32_t b, const HapticBuffer* c), (a, b, c))
FORWARD(std::int32_t, vrapi_GetHandPose, (Mobile* a, std::uint32_t b, double c, HandPoseHeader* d), (a, b, c, d))
FORWARD(std::int32_t, vrapi_GetHandSkeleton, (Mobile* a, std::int32_t b, std::uint32_t* c), (a, b, c))
FORWARD(std::int32_t, vrapi_GetHandMesh, (Mobile* a, std::int32_t b, std::uint32_t* c), (a, b, c))
FORWARD(ColorDesc, vrapi_GetHmdColorDesc, (Mobile* a), (a))
FORWARD(std::int32_t, vrapi_SetClientColorDesc, (Mobile* a, const ColorDesc* b), (a, b))
#undef FORWARD
#undef CORE
namespace {
std::mutex surfaces_mutex;
std::map<const TextureSwapChain*, std::uint32_t> surfaces;
}  // namespace
std::uint32_t android_surface(TextureSwapChain* chain) {
  std::lock_guard lock(surfaces_mutex);
  if (const auto known = surfaces.find(chain); known != surfaces.end()) return known->second;
  static const auto core = reinterpret_cast<jobject (*)(TextureSwapChain*)>(symbol("vrapi_GetTextureSwapChainAndroidSurface"));
  auto* const env = java::env_no_attach();
  const auto surface = env && chain ? core(chain) : nullptr;
  if (!surface) return 0;
  // Plug-ins keep it for as long as the chain, from any thread.
  const auto token = java::jni32::reference(env->NewGlobalRef(surface), JNIGlobalRefType);
  surfaces.emplace(chain, token);
  return token;
}
void vrapi_DestroyTextureSwapChain(TextureSwapChain* chain) {
  std::uint32_t surface = 0;
  {
    std::lock_guard lock(surfaces_mutex);
    if (const auto known = surfaces.find(chain); known != surfaces.end()) {
      surface = known->second;
      surfaces.erase(known);
    }
  }
  if (surface) java::jni32::delete_reference(surface, JNIGlobalRefType);  // nothing, if the game has done so
  static const auto core = reinterpret_cast<decltype(&vrapi_DestroyTextureSwapChain)>(symbol("vrapi_DestroyTextureSwapChain"));
  core(chain);
}
std::int32_t vrapi_SetPerfThread(Mobile* mobile, std::int32_t type, std::uint32_t tid) {
  // The guest counts its threads itself; the core wants the kernel's number.
  // Games name the calling thread; another one's hint is dropped.
  auto* thread = GuestThread::current();
  if (!thread || static_cast<std::uint32_t>(thread->tid()) != tid) return success;
  static const auto core = reinterpret_cast<decltype(&vrapi_SetPerfThread)>(symbol("vrapi_SetPerfThread"));
  return core(mobile, type, static_cast<std::uint32_t>(gettid()));
}
void set_tracking_transform(Mobile* mobile, const Pose* pose) {
  static const auto core = reinterpret_cast<void (*)(Mobile*, Pose)>(symbol("vrapi_SetTrackingTransform"));
  core(mobile, *pose);
}
std::int32_t test_point(Mobile* mobile, Vec3 point, bool* inside, Boundary* out) {
  static const auto core =
      reinterpret_cast<std::int32_t (*)(Mobile*, Vec3, bool*, Boundary*)>(symbol("vrapi_TestPointIsInBoundary"));
  return core(mobile, point, inside, out);
}
}  // namespace guest

bool still_open(const abi::Mobile*) { return false; }  // the core gives up what it is told to close
bool still_open(const abi::TextureSwapChain*) { return false; }
void host_java(abi::Java& java) {
  auto* env = java::env_no_attach();
  java.vm = reinterpret_cast<std::uintptr_t>(java::host_vm());
  java.env = reinterpret_cast<std::uintptr_t>(env);
  if (!java.activity) return;
  // The core may keep the activity: give it a reference of its own, once.
  static std::mutex mutex;
  static jobject activity = nullptr;
  std::lock_guard lock(mutex);
  java::jni32::PinScope pins;
  auto* object = java::jni32::object(static_cast<std::uint32_t>(java.activity));
  if (!activity || !env->IsSameObject(activity, object)) activity = env->NewGlobalRef(object);
  java.activity = reinterpret_cast<std::uintptr_t>(activity);
}
void host_mode(abi::Mode& mode) {
  using gfx::a32::Handle;
  auto decode = [](Handle kind, std::uint64_t name) -> std::uint64_t {
    return reinterpret_cast<std::uintptr_t>(gfx::a32::decode(kind, static_cast<std::uint32_t>(name)));
  };
  try {
    mode.display = decode(Handle::display, mode.display);
    mode.context = decode(Handle::context, mode.context);
  } catch (const gfx::a32::BadHandle&) {
    log::warn("vrapi", "EnterVrMode: not this process's EGL display or context; the current ones are used");
    mode.display = mode.context = 0;
  }
  mode.window = reinterpret_cast<std::uintptr_t>(
      a32_host::named_object(a32_host::Kind::window, static_cast<std::uint32_t>(mode.window)));
}
}  // namespace venture::hle::vrapi

namespace venture::xr {
// The desktop's haptic diagnostics; the arm64 library keeps its own.
void haptic_event(std::string_view, XrSession, const XrHapticActionInfo&, float, XrDuration, float, std::string_view, XrResult,
                  nlohmann::json) {}
}  // namespace venture::xr

namespace venture::a32_host {
namespace {
// The Gear VR's app framework asks for notes that its developers left on their phones.
Address local_preference(Address, Address unset) { return unset; }
void set_local_preference(Address, Address) {}
}  // namespace
void register_vrapi() {
  using hle::CallContext;
  using namespace hle::vrapi;
  register_a32_adapters();
  auto lib = std::make_shared<HleLibrary>("libvrapi.so",
      std::vector<std::string>{process_config().guest_native_lib_dir() + "/libvrapi.so"});
  add(*lib, "vrapi_Shutdown", [](CallContext&) { guest::vrapi_Shutdown(); });
  add(*lib, "vrapi_GetTimeInSeconds", [](CallContext& c) {
    hle::a32::ResultWriter32(c.cpu()).scalar({hle::a32::Kind::F64}, std::bit_cast<std::uint64_t>(guest::vrapi_GetTimeInSeconds()));
  });
  add(*lib, "vrapi_GetVersionString", [](CallContext& c) { c.return_x(h2g32(low_string("Venture VrApi compatibility 1.1"))); });
  // What the arm64 library refuses as well: the system's UI and boundary, and
  // Vulkan, whose handles have no 32-bit names here.
  for (auto name : {"vrapi_ShowSystemUI", "vrapi_ShowSystemUIWithExtra", "vrapi_RecenterInputPose", "vrapi_ReturnToHome",
                    "vrapi_DestroySystemVulkan"})
    add(*lib, name, [](CallContext& c) { c.return_x(0); });
  add(*lib, "vrapi_GetSystemPropertyString", [](CallContext& c) { c.return_x(h2g32(low_string(""))); });
  for (auto name : {"vrapi_GetBoundaryVisible", "vrapi_RequestBoundaryVisible", "vrapi_CreateSystemVulkan",
                    "vrapi_GetTextureSwapChainBufferVulkan", "vrapi_GetTextureSwapChainBufferFoveationVulkan"})
    add(*lib, name, [](CallContext& c) { c.return_x(static_cast<std::uint32_t>(abi::unsupported)); });
  for (const auto& one : {Function PLAIN("ovr_GetLocalPreferenceValueForKey", local_preference),
                          Function PLAIN("ovr_SetLocalPreferenceValueForKey", set_local_preference)}) {
    hle::a32::register_plain("libvrapi.so", one.name, one.handler);
    lib->add_function(one.name, hle::make_thunk("libvrapi.so", one.name, one.handler));
  }
  // What else such a library has under these names answers 0 and is told in the log. The game's
  // own copy of it would look for a headset's driver, or stop because nobody initialized it.
  lib->set_api({"vrapi_", "ovr_"});
  // Later additions, which the arm64 library refuses, too.
  for (auto name : {
           "vrapi_AnchorKeyboardOverlay", "vrapi_BeginCaptureSection", "vrapi_BodyConfigBodyTracking",
           "vrapi_BodyConfigHandTracking", "vrapi_BodyGetPose", "vrapi_BodyGetSkeleton", "vrapi_BodyGetState",
           "vrapi_BodyOverridePoseInputs", "vrapi_BodyRequestCalibration", "vrapi_BodySetOffsetPoseInputs",
           "vrapi_CaptureScalar", "vrapi_CloseKeyboardOverlay", "vrapi_CreateTextureSwapChainCrossProcess",
           "vrapi_EndCaptureSection", "vrapi_EnumerateSupportedTrackedObjectTypes",
           "vrapi_EnumerateSupportedTrackedObjectTypes_V1", "vrapi_GetBodyPose", "vrapi_GetBodySkeleton",
           "vrapi_GetCurrentInputState2", "vrapi_GetFrameMetric", "vrapi_GetPredictedTracking3",
           "vrapi_GetSystemPropertyInt64Array", "vrapi_SendTrexTestCommand", "vrapi_SetAADTLutData",
           "vrapi_SetAndroidSurfaceParameters", "vrapi_SetHapticVibrationBufferChannel",
           "vrapi_ShowKeyboardOverlay", "vrapi_StartTrackingObjectType",
           "vrapi_StartTrackingObjectType_V1", "vrapi_StopTrackingObjectType", "vrapi_StopTrackingObjectType_V1",
           "vrapi_SubmitFrame2_temp", "vrapi_UpdateFoveation", "vrapi_UpdateHmdInfo",
           "vrapi_temp_CreateSpatialAnchorSpace", "vrapi_temp_DestroySpace", "vrapi_temp_EraseSpace",
           "vrapi_temp_GetSpaceType", "vrapi_temp_GetSpaceUuid", "vrapi_temp_LoadSpace", "vrapi_temp_LocalizeSpace",
           "vrapi_temp_LocateSpace", "vrapi_temp_QuerySpaces", "vrapi_temp_SaveSpace"})
    add(*lib, name, [](CallContext& c) { c.return_x(static_cast<std::uint32_t>(abi::unsupported)); });
  add(*lib, "vrapi_GetTrackingSpace", [](CallContext& c) {
    static const auto core = reinterpret_cast<std::int32_t (*)(void*)>(symbol("vrapi_GetTrackingSpace"));
    c.return_x(static_cast<std::uint32_t>(core(nullptr)));
  });
  add(*lib, "vrapi_ShowFatalError", [](CallContext& c) {
    const auto text = [](std::uint64_t p) { return p ? std::string(g2h<const char>(p)) : std::string(); };
    log::error("vrapi", "The game gives up: {}: {}", text(c.x(1)), text(c.x(2)));
    c.return_x(0);
  });
  for (auto name : {
           "vrapi_Initialize", "vrapi_EnterVrMode", "vrapi_LeaveVrMode", "vrapi_GetPredictedDisplayTime",
           "vrapi_GetPredictedTracking", "vrapi_GetPredictedTracking2", "vrapi_WaitFrame", "vrapi_BeginFrame",
           "vrapi_SubmitFrame", "vrapi_SubmitFrame2", "vrapi_CreateTextureSwapChain",
           "vrapi_CreateTextureSwapChain2", "vrapi_CreateTextureSwapChain3", "vrapi_CreateTextureSwapChain4",
           "vrapi_DestroyTextureSwapChain", "vrapi_GetTextureSwapChainLength", "vrapi_GetTextureSwapChainHandle",
           "vrapi_SetTextureSwapChainHandle", "vrapi_GetTextureSwapChainSamplerState",
           "vrapi_SetTextureSwapChainSamplerState", "vrapi_GetSystemPropertyInt", "vrapi_GetSystemPropertyFloat",
           "vrapi_GetSystemPropertyFloatArray", "vrapi_GetSystemStatusInt", "vrapi_GetSystemStatusFloat",
           "vrapi_GetPropertyInt", "vrapi_SetPropertyInt", "vrapi_SetPropertyFloat", "vrapi_SetClockLevels",
           "vrapi_SetPerfThread", "vrapi_SetExtraLatencyMode", "vrapi_SetDisplayRefreshRate",
           "vrapi_SetTrackingSpace", "vrapi_LocateTrackingSpace", "vrapi_GetTrackingTransform",
           "vrapi_SetTrackingTransform", "vrapi_RecenterPose", "vrapi_PollEvent", "vrapi_GetBoundaryGeometry",
           "vrapi_GetBoundaryOrientedBoundingBox", "vrapi_GetBoundaryTriggerState", "vrapi_TestPointIsInBoundary",
           "vrapi_EnumerateInputDevices", "vrapi_GetInputDeviceCapabilities", "vrapi_GetCurrentInputState",
           "vrapi_GetInputTrackingState", "vrapi_SetRemoteEmulation", "vrapi_SetHapticVibrationSimple",
           "vrapi_SetHapticVibrationBuffer", "vrapi_GetHandPose", "vrapi_GetHandSkeleton", "vrapi_GetHandMesh",
           "vrapi_HandGetPose", "vrapi_HandGetSkeleton", "vrapi_HandGetMesh", "vrapi_GetSkeletonForHand", "vrapi_GetMeshForHand",
           "vrapi_CreateAndroidSurfaceSwapChain", "vrapi_CreateAndroidSurfaceSwapChain2", "vrapi_CreateAndroidSurfaceSwapChain3",
           "vrapi_GetTextureSwapChainAndroidSurface", "vrapi_GetHmdColorDesc", "vrapi_SetClientColorDesc",
           "vrapi_GetInstanceExtensionsVulkan", "vrapi_GetDeviceExtensionsVulkan"})
    lib->add_function(name, hle::make_thunk("libvrapi.so", name, hle::a32::diagnostic));  // the adapter by this name serves it
  for (auto [name, plain] : {std::pair{"_Z17vrapi_GetHandMeshP9ovrMobile14ovrHandedness_P18ovrHandMeshHeader_", "vrapi_GetHandMesh"},
                             std::pair{"_Z17vrapi_GetHandPoseP9ovrMobilejdP18ovrHandPoseHeader_", "vrapi_GetHandPose"},
                             std::pair{"_Z21vrapi_GetHandSkeletonP9ovrMobile14ovrHandedness_P22ovrHandSkeletonHeader_",
                                       "vrapi_GetHandSkeleton"},
                             std::pair{"_Z17vrapi_HandGetPoseP9ovrMobilejdP18ovrHandPoseHeader_", "vrapi_HandGetPose"},
                             std::pair{"_Z21vrapi_HandGetSkeletonP9ovrMobilejP22ovrHandSkeletonHeader_", "vrapi_HandGetSkeleton"},
                             std::pair{"_Z17vrapi_HandGetMeshP9ovrMobilejP18ovrHandMeshHeader_", "vrapi_HandGetMesh"},
                             std::pair{"_Z24vrapi_GetSkeletonForHandP9ovrMobile14ovrHandedness_P22ovrHandSkeletonHeader_",
                                       "vrapi_GetSkeletonForHand"},
                             std::pair{"_Z20vrapi_GetMeshForHandP9ovrMobile14ovrHandedness_P18ovrHandMeshHeader_",
                                       "vrapi_GetMeshForHand"}})
    lib->add_function(name, lib->find_symbol(plain));
  Linker::get().register_hle_library(std::move(lib));
}
}  // namespace venture::a32_host
