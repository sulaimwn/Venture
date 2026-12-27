// SPDX-License-Identifier: GPL-3.0-or-later
// The translator's start without Android and without a game: everything it
// offers is there under the names 32-bit libraries use. A name that lacks its
// description stops every 32-bit game, so this runs after each build.
#include <malloc.h>

#include <algorithm>
#include <array>
#include <chrono>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <span>
#include <string>
#include <utility>

#include <dynarmic/interface/profiling.h>

#include "android_translator/host.h"
#include "core/address_space.h"
#include "core/guest_heap.h"
#include "core/guest_storage.h"
#include "core/process.h"
#include "core/process_runtime.h"
#include "core/thread_runtime.h"
#include "gfx/dispatch.h"
#include "platform/low_memory.h"

namespace {
// Given "guest" and a folder: runs the test game there (guest.cpp, libguest.so) on the device of device.cpp.
int guest(const char* folder) {
  using namespace venture;
  process_config().native_lib_dir = folder;
  Linker::get().set_search_paths({folder});
  auto& thread = GuestThread::adopt_current();
  auto* library = Linker::get().open("libguest.so", kRtldNow, nullptr);
  if (!library) return std::cout << Linker::get().take_error() << '\n', 1;
  // ANativeActivity, whose first five and next words are callbacks, vm, env, clazz and the path of its files.
  static std::array<std::uint32_t, 10> activity{};
  activity[4] = h2g32(low_string((process_config().data_dir / "files").string()));
  thread.call(library->find_symbol("ANativeActivity_onCreate"), {low_data(std::as_bytes(std::span(activity))), 0, 0});
  return 0;
}
// Given "absent": names what the engine has for 64-bit code only, by library. A 32-bit game that calls one hears 0.
void absent() {
  using namespace venture;
  for (const char* name : {"libc.so", "libm.so", "libdl.so", "liblog.so", "libz.so", "libandroid.so", "libEGL.so", "libGLESv2.so", "libOpenSLES.so",
                           "libaaudio.so", "libmediandk.so", "libstdc++.so", "libjnigraphics.so", "libvrapi.so", "libopenxr_loader.so"}) {
    auto* library = dynamic_cast<HleLibrary*>(Linker::get().open(name, kRtldNow, nullptr));
    std::string names;
    int count = 0;
    if (library)
      for (const auto& [function, address] : library->functions())
        if (!hle::a32::callable(library->soname(), function)) names += ' ' + function, ++count;
    if (count) std::cout << name << " (" << count << "):" << names << std::endl;
  }
}
// Given "load", a folder and names in it: loads a game's own 32-bit libraries, which runs their constructors, and says
// what the JIT made of them and what it keeps for that beside the code.
int load(char** names, int count) {
  using namespace venture;
  static std::size_t blocks, code, linked;
  static bool first;
  static const auto heap = [] { return static_cast<std::size_t>(mallinfo().uordblks); };
  Dynarmic::SetCodeRegistrationCallback([](const void* begin, const void* end, std::string_view) {
    if (std::exchange(first, false)) linked = heap();
    ++blocks;
    code += static_cast<const std::byte*>(end) - static_cast<const std::byte*>(begin);
  });
  process_config().native_lib_dir = names[0];
  Linker::get().set_search_paths({names[0]});
  GuestThread::adopt_current();
  for (int i = 1; i < count; ++i) {
    const auto start = std::chrono::steady_clock::now();
    blocks = code = 0, first = true;
    auto* library = Linker::get().open(names[i], kRtldNow | kRtldGlobal, nullptr);
    const auto spent = std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count();
    if (!library) return std::cout << names[i] << ": " << Linker::get().take_error() << '\n', 1;
    std::cout << names[i] << ": " << spent << " s, " << blocks << " blocks, " << code / 1024 << " KiB of code (" << code / std::max<std::size_t>(blocks, 1)
              << " bytes each), " << (heap() - linked) / 1024 << " KiB beside it (" << (heap() - linked) / std::max<std::size_t>(blocks, 1) << " bytes each)" << std::endl;
  }
  return 0;
}
}  // namespace

int main(int argc, char** argv) try {
  using namespace venture;
  const bool loads = argc > 3 && !std::strcmp(argv[1], "load"), plays = argc == 3 && !std::strcmp(argv[1], "guest");
  mallopt(M_BIONIC_SET_HEAP_TAGGING_LEVEL, M_HEAP_TAGGING_LEVEL_NONE);  // as the app asks for
  auto& config = process_config();
  config.package = "com.example.game";
  config.abi = "armeabi-v7a";
  if (plays) {  // as on a phone
    const auto own = std::filesystem::temp_directory_path() / "venture-guest";
    config.device_lib_dir = "/data/app/com.example.game/lib/arm64";
    config.apk = own / "base.apk", config.data_dir = own / "data", config.outside_dir = own / "outside", config.guest_cache_dir = own / "cache";
    for (const auto& folder : {config.data_dir, config.outside_dir, config.guest_cache_dir}) std::filesystem::create_directories(folder);
  }
  select_process_isa(GuestIsa::a32);
  platform::share_low_memory((loads ? 2048ull : 1024ull) << 20);
  guest_heap::set_arena_size(256ull << 20);
  AddressSpace::get().initialize(GuestIsa::a32);
  freeze_process_isa();
  a32_host::register_libraries();
  if (loads) std::_Exit(load(argv + 2, argc - 2));
  if (plays) std::_Exit(guest(argv[2]));
  if (argc == 2 && !std::strcmp(argv[1], "absent")) absent(), std::_Exit(0);

  int missing = 0;
  const auto find = [&](const char* library, const char* name) {
    auto* opened = Linker::get().open(library, kRtldNow, nullptr);
    auto* offered = dynamic_cast<HleLibrary*>(opened);
    const auto address = offered ? offered->callable_symbol(name) : 0;
    if (!address) ++missing, std::cout << "missing: " << library << " " << name << '\n';
    return address;
  };
  // Of Unity's, Unreal's and native games of several years.
  for (const auto* name : {"vrapi_Initialize", "vrapi_EnterVrMode", "vrapi_SubmitFrame", "vrapi_SubmitFrame2", "vrapi_WaitFrame",
                           "vrapi_GetVersionString", "vrapi_CreateAndroidSurfaceSwapChain", "vrapi_CreateAndroidSurfaceSwapChain2",
                           "vrapi_CreateAndroidSurfaceSwapChain3", "vrapi_GetSystemPropertyString", "vrapi_GetTrackingSpace",
                           "vrapi_GetTrackingTransform", "vrapi_GetHandPose", "vrapi_GetBodyPose", "vrapi_ShowFatalError",
                           "vrapi_UpdateHmdInfo", "vrapi_temp_SaveSpace",
                           "vrapi_GetTextureSwapChainAndroidSurface", "vrapi_HandGetSkeleton", "vrapi_GetMeshForHand",
                           "ovr_GetLocalPreferenceValueForKey", "ovr_SetLocalPreferenceValueForKey",
                           "_Z17vrapi_GetHandPoseP9ovrMobilejdP18ovrHandPoseHeader_", "_Z17vrapi_HandGetPoseP9ovrMobilejdP18ovrHandPoseHeader_"})
    find("libvrapi.so", name);
  for (const auto* name : {"xrCreateInstance", "xrGetInstanceProcAddr", "xrEndFrame", "xrCreateSwapchainAndroidSurfaceKHR"}) find("libopenxr_loader.so", name);
  for (const auto* name : {"eglGetDisplay", "eglSwapBuffers", "eglCreateSync", "eglSwapBuffersWithDamageKHR", "eglGetNextFrameIdANDROID",
                           "eglGetFrameTimestampSupportedANDROID", "eglGetFrameTimestampsANDROID"})
    find("libEGL.so", name);
  // Unreal asks eglGetProcAddress for these and calls them without looking.
  for (const auto* name : {"eglCreateSyncKHR", "eglDestroySyncKHR", "eglClientWaitSyncKHR", "eglPresentationTimeANDROID"})
    if (!gfx::guest_proc_address(name)) ++missing, std::cout << "eglGetProcAddress does not find " << name << '\n';
  // What Unreal's native activity uses of Android.
  for (const auto* name : {"ANativeWindow_fromSurface", "ALooper_addFd", "ALooper_pollAll", "AInputQueue_attachLooper",
                           "AInputQueue_getEvent", "AInputEvent_getSource", "AKeyEvent_getKeyCode", "AMotionEvent_getX",
                           "AMotionEvent_getAxisValue", "AAssetManager_fromJava", "AAssetManager_open", "AAssetDir_getNextFileName",
                           "AAsset_getBuffer", "AAsset_openFileDescriptor64", "AConfiguration_fromAssetManager",
                           "AConfiguration_getLanguage", "ANativeActivity_setWindowFormat", "ANativeActivity_finish"})
    find("libandroid.so", name);
  // Google's frame pacing, in Unity: without them it starts by halves.
  for (const auto* name : {"AChoreographer_getInstance", "AChoreographer_postFrameCallback", "AChoreographer_postFrameCallbackDelayed",
                           "AChoreographer_registerRefreshRateCallback", "AChoreographer_unregisterRefreshRateCallback"})
    find("libandroid.so", name);
  find("libc.so", "pthread_mutex_lock");
  if (!a32_host::platform_lookup(nullptr)) ++missing, std::cout << "no lookup of Meta's functions\n";
  // Unity 2020.3 gives the library up when one of these is missing.
  for (const auto* name : {"AMediaCodec_configure", "AMediaCodec_createCodecByName", "AMediaCodec_createDecoderByType", "AMediaCodec_createEncoderByType",
                           "AMediaCodec_delete", "AMediaCodec_dequeueInputBuffer", "AMediaCodec_dequeueOutputBuffer", "AMediaCodec_flush",
                           "AMediaCodec_getInputBuffer", "AMediaCodec_getOutputBuffer", "AMediaCodec_getOutputFormat", "AMediaCodec_queueInputBuffer",
                           "AMediaCodec_releaseOutputBuffer", "AMediaCodec_releaseOutputBufferAtTime", "AMediaCodec_start", "AMediaCodec_stop",
                           "AMediaDataSource_delete", "AMediaDataSource_new", "AMediaDataSource_setClose", "AMediaDataSource_setGetSize",
                           "AMediaDataSource_setReadAt", "AMediaDataSource_setUserdata", "AMediaExtractor_advance", "AMediaExtractor_delete",
                           "AMediaExtractor_getSampleFlags", "AMediaExtractor_getSampleTime", "AMediaExtractor_getSampleTrackIndex",
                           "AMediaExtractor_getTrackCount", "AMediaExtractor_getTrackFormat", "AMediaExtractor_new", "AMediaExtractor_readSampleData",
                           "AMediaExtractor_seekTo", "AMediaExtractor_selectTrack", "AMediaExtractor_setDataSource", "AMediaExtractor_setDataSourceCustom",
                           "AMediaExtractor_setDataSourceFd", "AMediaExtractor_unselectTrack", "AMediaFormat_delete", "AMediaFormat_getBuffer",
                           "AMediaFormat_getFloat", "AMediaFormat_getInt32", "AMediaFormat_getInt64", "AMediaFormat_getString", "AMediaFormat_new",
                           "AMediaFormat_setBuffer", "AMediaFormat_setFloat", "AMediaFormat_setInt32", "AMediaFormat_setInt64", "AMediaFormat_setString",
                           "AMediaFormat_toString"})
    find("libmediandk.so", name);
  if (const auto key = find("libmediandk.so", "AMEDIAFORMAT_KEY_BIT_RATE"))
    if (const auto text = *g2h<std::uint32_t>(key); std::strcmp(g2h<const char>(text), "bitrate")) {
      ++missing;
      std::cout << "AMEDIAFORMAT_KEY_BIT_RATE is " << g2h<const char>(text) << '\n';
    }
  // Given a file with a name at the start of each line: which of them no library offers, or cannot carry out. With "all", all of the latter.
  if (argc > 1 && !std::strcmp(argv[1], "all")) {
    for (const char* library : {"libc.so", "libm.so", "libdl.so", "liblog.so", "libz.so", "libandroid.so", "libEGL.so", "libOpenSLES.so", "libmediandk.so", "libstdc++.so"})
      if (const auto* offered = dynamic_cast<HleLibrary*>(Linker::get().open(library, kRtldNow, nullptr)))
        for (const auto& [name, address] : offered->functions())
          if (!offered->callable_symbol(name)) std::cout << "not carried out (" << library << "): " << name << '\n';
  } else if (argc > 1) {
    std::ifstream list(argv[1]);
    for (std::string line; std::getline(list, line);) {
      const auto name = line.substr(0, line.find(' '));
      std::string there;
      bool works = false;
      for (const char* library : {"libc.so", "libm.so", "libdl.so", "liblog.so", "libz.so", "libandroid.so", "libEGL.so", "libGLESv1_CM.so", "libGLESv2.so", "libGLESv3.so",
                                  "libOpenSLES.so", "libOpenMAXAL.so", "libmediandk.so", "libstdc++.so", "libaaudio.so", "libcamera2ndk.so", "libjnigraphics.so",
                                  "libnativewindow.so", "libvulkan.so", "libvrapi.so", "libopenxr_loader.so", "libovravatarloader.so"}) {
        Library* opened = nullptr;
        try {
          opened = Linker::get().open(library, kRtldNow, nullptr);
        } catch (const std::exception&) {
          continue;
        }
        const auto* offered = dynamic_cast<HleLibrary*>(opened);
        if (!offered) continue;
        if (offered->hle_symbol(name) || offered->find_symbol(name)) there = library;
        works |= offered->callable_symbol(name) != 0;
      }
      if (!works) std::cout << (there.empty() ? "nowhere: " : "not carried out (" + there + "): ") << line << '\n';
    }
  }
  std::cout << (missing ? "some names are missing" : "the translator starts, and its names are there") << std::endl;
  std::_Exit(missing != 0);
} catch (const std::exception& e) {
  std::cout << "the translator does not start: " << e.what() << std::endl;
  std::_Exit(1);
}
