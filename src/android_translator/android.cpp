// SPDX-License-Identifier: GPL-3.0-or-later
// libandroid.so for a translated game: windows and loopers are the device's.
// Sensors read as absent: a headset game takes its poses from VrApi.
#include <jni.h>

#include <atomic>
#include <map>
#include <mutex>
#include <span>
#include <string>
#include <utility>
#include <vector>

#include "android_translator/host.h"
#include "common/log.h"
#include "core/guest_storage.h"
#include "java/internal.h"
#include "java/jni32.h"

// The NDK's <android/native_window_jni.h>: the runtime's own android/ folder hides
// that header here.
extern "C" {
struct ANativeWindow;
ANativeWindow* ANativeWindow_fromSurface(JNIEnv*, jobject);
void ANativeWindow_acquire(ANativeWindow*);
void ANativeWindow_release(ANativeWindow*);
int32_t ANativeWindow_getWidth(ANativeWindow*);
int32_t ANativeWindow_getHeight(ANativeWindow*);
int32_t ANativeWindow_getFormat(ANativeWindow*);
int32_t ANativeWindow_setBuffersGeometry(ANativeWindow*, int32_t, int32_t, int32_t);
}

namespace venture::a32_host {
namespace {
std::mutex names_mutex;
std::map<std::pair<Kind, void*>, std::uint32_t> names;
std::map<std::uint32_t, std::pair<Kind, void*>> objects;

using hle::CallContext;
ANativeWindow* window(CallContext& c) { return static_cast<ANativeWindow*>(named_object(Kind::window, c.x(0))); }
void give(CallContext& c, std::int32_t value) { c.return_x(static_cast<std::uint32_t>(value)); }

void from_surface(CallContext& c) {
  hle::a32::trace_enter(c);
  java::jni32::PinScope pins;
  const auto name = static_cast<std::uint32_t>(c.x(1));
  auto* const surface = java::jni32::object(name);
  auto* const out = surface ? ANativeWindow_fromSurface(java::env_no_attach(), surface) : nullptr;
  static std::atomic<int> told{0};
  if (!out && told.fetch_add(1) < 8)
    log::warn("android", "The game gets no window for its surface {:#x}: {}", name, surface ? "Android has none" : "there is no such object");
  c.return_x(name_object(Kind::window, out));
  hle::a32::trace_leave(c);
}
constexpr std::uint32_t sensor_manager = 0x53454e53, sensor_queue = 0x51554555;  // opaque, never dereferenced
void nothing(CallContext& c) { c.return_x(0); }
void refused(CallContext& c) { give(c, -22); }  // -EINVAL
}  // namespace

std::uint32_t name_object(Kind kind, void* object) {
  if (!object) return 0;
  std::lock_guard lock(names_mutex);
  auto [it, added] = names.try_emplace({kind, object}, 0);
  if (added) {
    it->second = 0x7a000000u + static_cast<std::uint32_t>(names.size()) * 16;
    objects.emplace(it->second, std::pair(kind, object));
  }
  return it->second;
}
void* named_object(Kind kind, std::uint32_t name) {
  std::lock_guard lock(names_mutex);
  const auto it = objects.find(name);
  return it != objects.end() && it->second.first == kind ? it->second.second : nullptr;
}
void add(HleLibrary& library, std::string_view name, hle::Handler handler, void* host, hle::Execution execution) {
  hle::a32::register_adapter(library.soname(), name, handler);
  library.add_function(name, hle::make_thunk(library.soname(), name, handler, host, execution,
      execution == hle::Execution::RunLoop ? nullptr : +[](CallContext& c) { c.info().handler(c); return true; }));
}

void register_android() {
  auto lib = std::make_shared<HleLibrary>("libandroid.so");
  add(*lib, "ANativeWindow_fromSurface", from_surface);
  add(*lib, "ANativeWindow_acquire", [](CallContext& c) { if (auto* w = window(c)) ANativeWindow_acquire(w); });
  add(*lib, "ANativeWindow_release", [](CallContext& c) { if (auto* w = window(c)) ANativeWindow_release(w); });
  add(*lib, "ANativeWindow_getWidth", [](CallContext& c) { auto* w = window(c); give(c, w ? ANativeWindow_getWidth(w) : -22); });
  add(*lib, "ANativeWindow_getHeight", [](CallContext& c) { auto* w = window(c); give(c, w ? ANativeWindow_getHeight(w) : -22); });
  add(*lib, "ANativeWindow_getFormat", [](CallContext& c) { auto* w = window(c); give(c, w ? ANativeWindow_getFormat(w) : -22); });
  add(*lib, "ANativeWindow_setBuffersGeometry", [](CallContext& c) {
    auto* w = window(c);
    give(c, w ? ANativeWindow_setBuffersGeometry(w, static_cast<std::int32_t>(c.x(1)), static_cast<std::int32_t>(c.x(2)),
                                                 static_cast<std::int32_t>(c.x(3))) : -22);
  });
  register_native_activity(*lib);
  register_display(*lib);
  add(*lib, "ASensorManager_getInstance", [](CallContext& c) { c.return_x(sensor_manager); });
  add(*lib, "ASensorManager_createEventQueue", [](CallContext& c) { c.return_x(sensor_queue); });
  add(*lib, "ASensorManager_getSensorList", [](CallContext& c) {
    const std::uint32_t none = 0;
    if (c.x(1)) hle::a32::write_bytes(c.x(1), &none, 4);
    c.return_x(0);
  });
  for (auto name : {"ASensorManager_getDefaultSensor", "ASensorManager_destroyEventQueue", "ASensorEventQueue_hasEvents",
                    "ASensorEventQueue_getEvents", "ASensor_getName", "ASensor_getVendor", "ASensor_getType",
                    "ASensor_getMinDelay", "ASensor_getResolution"})
    add(*lib, name, nothing);
  for (auto name : {"ASensorEventQueue_enableSensor", "ASensorEventQueue_disableSensor", "ASensorEventQueue_setEventRate"})
    add(*lib, name, refused);
  Linker::get().register_hle_library(std::move(lib));
  // Meta's plugin records videos with it when it is asked to. Its Unreal form of 2018 takes some
  // of the keys as data, which has to be there when it loads: pointers to their names.
  auto media = std::make_shared<HleLibrary>("libmediandk.so");
  register_media(*media);
  constexpr std::pair<const char*, const char*> keys[]{
#include "android_translator/media_keys.inc"
  };
  std::string names;
  std::vector<std::uint32_t> places;
  for (const auto& [symbol, value] : keys) {
    places.push_back(static_cast<std::uint32_t>(names.size()));
    names.append(value).push_back('\0');
  }
  const auto text = low_data(std::as_bytes(std::span(names)));
  for (auto& place : places) place += static_cast<std::uint32_t>(text);
  const auto pointers = low_data(std::as_bytes(std::span(places)));
  for (std::size_t i = 0; i < places.size(); ++i)
    media->add_data(std::string("AMEDIAFORMAT_KEY_") + keys[i].first, pointers + 4 * i);
  Linker::get().register_hle_library(std::move(media));
}
}  // namespace venture::a32_host
