// SPDX-License-Identifier: GPL-3.0-or-later
// The translator's start without Android and without a game: everything it
// offers is there under the names 32-bit libraries use. A name that lacks its
// description stops every 32-bit game, so this runs after each build.
#include <cstring>
#include <fstream>
#include <iostream>
#include <string>

#include "android_translator/host.h"
#include "core/address_space.h"
#include "core/guest_heap.h"
#include "core/process.h"
#include "core/process_runtime.h"
#include "gfx/dispatch.h"
#include "platform/low_memory.h"

int main(int argc, char** argv) try {
  using namespace venture;
  process_config().package = "com.example.game";
  process_config().abi = "armeabi-v7a";
  select_process_isa(GuestIsa::a32);
  platform::share_low_memory(1024ull << 20);
  guest_heap::set_arena_size(256ull << 20);
  AddressSpace::get().initialize(GuestIsa::a32);
  freeze_process_isa();
  a32_host::register_libraries();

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
                           "_Z17vrapi_GetHandPoseP9ovrMobilejdP18ovrHandPoseHeader_"})
    find("libvrapi.so", name);
  for (const auto* name : {"xrCreateInstance", "xrGetInstanceProcAddr", "xrEndFrame"}) find("libopenxr_loader.so", name);
  for (const auto* name : {"eglGetDisplay", "eglSwapBuffers"}) find("libEGL.so", name);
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
  find("libc.so", "pthread_mutex_lock");
  if (!a32_host::platform_lookup(nullptr)) ++missing, std::cout << "no lookup of Meta's functions\n";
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
