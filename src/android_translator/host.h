// SPDX-License-Identifier: GPL-3.0-or-later
// The Android side of the ARM32 translator: the system libraries a translated
// game calls, on the device's own. Each registers one HLE library.
#pragma once
#include <cstdint>
#include <memory>
#include <string_view>

#include "core/a32_abi.h"
#include "core/hle.h"
#include "core/linker.h"

class _jobject;
struct _JNIEnv;

namespace venture::a32_host {
void register_libraries(); // all of these, and the ones that need nothing of Android
void register_graphics();  // libEGL.so, libGLESv2.so (libGLESv3.so)
void register_android();   // libandroid.so and the empty libraries games only link against
void register_vrapi();     // libvrapi.so, on the arm64 libvrapi.so beside this library
void register_openxr();    // libopenxr_loader.so, likewise
void register_avatars();   // libovravatarloader.so, which finds no avatars
void register_more();       // what else 32-bit libraries call, in the libraries above and Android's others
// The 32-bit address of `find`, the app's own void* (*)(const char* name) for Meta's Platform SDK.
std::uint32_t platform_lookup(void* find);
void register_native_activity(HleLibrary&);  // the rest of libandroid.so: loopers, assets, input, NativeActivity
void register_display(HleLibrary&);  // libandroid.so's choreographer, by the phone's display
void register_media(HleLibrary&);  // the functions of libmediandk.so
void listen_to_driver();  // in a context that has become the thread's: developer options for what it draws (driver_log.cpp)

// Enters a loaded library as Android's NativeActivity does; `activity` is Android's record of it.
void create_native_activity(const char* library, void* activity, const void* saved, std::size_t size);
_JNIEnv* activity_env(void* activity);
_jobject* activity_object(void* activity);

// 32-bit names for the device's 64-bit objects. An object keeps its name for
// the life of the process: a stale one is as harmful as a stale pointer is.
enum class Kind { window };
std::uint32_t name_object(Kind, void*);
void* named_object(Kind, std::uint32_t);

// Adds one function with its A32 adapter. Handlers that may block or call back
// into the game leave the JIT first (RunLoop).
void add(HleLibrary&, std::string_view name, hle::Handler, void* host = nullptr,
         hle::Execution = hle::Execution::RunLoop);
}  // namespace venture::a32_host
