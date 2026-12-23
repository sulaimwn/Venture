// SPDX-License-Identifier: GPL-3.0-or-later
// android.app.NativeActivity for 32-bit games, Unreal's among them: Android
// enters those by ANativeActivity_onCreate, which the stand-in (stub.c) passes
// on to here. The game's code gets 32-bit copies of Android's two records, and
// what Android calls afterwards goes to the functions the game put into its
// copy. Windows are the phone's own, by 32-bit names. Loopers, queues, assets and
// the configuration are the desktop runtime's: only its loopers know the file
// numbers that 32-bit code has. The phone's input is copied into its queue.
#include "android/errors.h"  // first: its names are macros in the system's headers

#include <jni.h>

#include <cstdlib>
#include <cstring>
#include <format>
#include <map>
#include <mutex>
#include <stdexcept>
#include <string>

#include "android/framework_bridge.h"
#include "android/handles32.h"
#include "android/input.h"
#include "android/package_assets.h"
#include "android_translator/host.h"
#include "common/log.h"
#include "core/address_space.h"
#include "core/guest_heap.h"
#include "core/guest_storage.h"
#include "core/process.h"
#include "core/thread.h"
#include "hle/libandroid/parts.h"
#include "java/internal.h"
#include "java/jni32.h"
#include "java/jvm.h"

// The NDK's <android/native_activity.h>, <android/input.h> and <android/looper.h>,
// which the runtime's own android/ folder hides here.
extern "C" {
struct AAssetManager;
struct AInputEvent;
struct AInputQueue;
struct ALooper;
struct ANativeWindow;
struct ARect { int32_t left, top, right, bottom; };
struct ANativeActivity;
struct ANativeActivityCallbacks {
  void (*onStart)(ANativeActivity*);
  void (*onResume)(ANativeActivity*);
  void* (*onSaveInstanceState)(ANativeActivity*, size_t*);
  void (*onPause)(ANativeActivity*);
  void (*onStop)(ANativeActivity*);
  void (*onDestroy)(ANativeActivity*);
  void (*onWindowFocusChanged)(ANativeActivity*, int);
  void (*onNativeWindowCreated)(ANativeActivity*, ANativeWindow*);
  void (*onNativeWindowResized)(ANativeActivity*, ANativeWindow*);
  void (*onNativeWindowRedrawNeeded)(ANativeActivity*, ANativeWindow*);
  void (*onNativeWindowDestroyed)(ANativeActivity*, ANativeWindow*);
  void (*onInputQueueCreated)(ANativeActivity*, AInputQueue*);
  void (*onInputQueueDestroyed)(ANativeActivity*, AInputQueue*);
  void (*onContentRectChanged)(ANativeActivity*, const ARect*);
  void (*onConfigurationChanged)(ANativeActivity*);
  void (*onLowMemory)(ANativeActivity*);
};
struct ANativeActivity {
  ANativeActivityCallbacks* callbacks;
  JavaVM* vm;
  JNIEnv* env;
  jobject clazz;
  const char *internalDataPath, *externalDataPath;
  int32_t sdkVersion;
  void* instance;
  AAssetManager* assetManager;
  const char* obbPath;
};
using LooperCallback = int (*)(int fd, int events, void* data);
void ANativeActivity_finish(ANativeActivity*);
void ANativeActivity_setWindowFormat(ANativeActivity*, int32_t);
void ANativeActivity_setWindowFlags(ANativeActivity*, uint32_t, uint32_t);
void ANativeActivity_showSoftInput(ANativeActivity*, uint32_t);
void ANativeActivity_hideSoftInput(ANativeActivity*, uint32_t);
ALooper* ALooper_forThread();
void AInputQueue_attachLooper(AInputQueue*, ALooper*, int, LooperCallback, void*);
void AInputQueue_detachLooper(AInputQueue*);
int32_t AInputQueue_getEvent(AInputQueue*, AInputEvent**);
bool AInputQueue_preDispatchEvent(AInputQueue*, AInputEvent*);
void AInputQueue_finishEvent(AInputQueue*, AInputEvent*, int);
int32_t AInputEvent_getType(const AInputEvent*);
int32_t AInputEvent_getDeviceId(const AInputEvent*);
int32_t AInputEvent_getSource(const AInputEvent*);
int32_t AKeyEvent_getAction(const AInputEvent*);
int32_t AKeyEvent_getFlags(const AInputEvent*);
int32_t AKeyEvent_getKeyCode(const AInputEvent*);
int32_t AKeyEvent_getScanCode(const AInputEvent*);
int32_t AKeyEvent_getMetaState(const AInputEvent*);
int32_t AKeyEvent_getRepeatCount(const AInputEvent*);
int64_t AKeyEvent_getDownTime(const AInputEvent*);
int64_t AKeyEvent_getEventTime(const AInputEvent*);
int32_t AMotionEvent_getAction(const AInputEvent*);
int32_t AMotionEvent_getFlags(const AInputEvent*);
int32_t AMotionEvent_getMetaState(const AInputEvent*);
int32_t AMotionEvent_getButtonState(const AInputEvent*);
int64_t AMotionEvent_getDownTime(const AInputEvent*);
int64_t AMotionEvent_getEventTime(const AInputEvent*);
size_t AMotionEvent_getPointerCount(const AInputEvent*);
int32_t AMotionEvent_getPointerId(const AInputEvent*, size_t);
int32_t AMotionEvent_getToolType(const AInputEvent*, size_t);
float AMotionEvent_getAxisValue(const AInputEvent*, int32_t, size_t);
}

namespace venture::a32_host {
namespace {
using hle::CallContext;

// The records as 32-bit code has them.
struct Record {
  std::uint32_t callbacks, vm, env, clazz, internalDataPath, externalDataPath;
  std::int32_t sdkVersion;
  std::uint32_t instance, assetManager, obbPath;
};
enum Slot : unsigned {
  kStart, kResume, kSaveInstanceState, kPause, kStop, kDestroy, kWindowFocusChanged, kWindowCreated, kWindowResized,
  kWindowRedrawNeeded, kWindowDestroyed, kQueueCreated, kQueueDestroyed, kContentRectChanged, kConfigurationChanged,
  kLowMemory, kSlots
};
static_assert(sizeof(Record) == 40 && sizeof(ANativeActivityCallbacks) == kSlots * sizeof(void*));

std::uint32_t narrow(GuestAddr address) { return h2g32(g2h(address)); }

// Runs a function of the game for one of Android's calls, on Android's thread.
std::uint32_t run(JNIEnv* env, GuestAddr function, const hle::a32::CallBuilder32& words) noexcept {
  try {
    java::LocalFrame frame(env, 64);
    if (!frame.valid()) return 0;
    auto& thread = GuestThread::adopt_current();
    java::jni32::PinScope pins;
    java::jni32::NativeScope tokens;
    return static_cast<std::uint32_t>(thread.call32(function, words).x0);
  } catch (const std::exception& e) {
    log::error("activity", "{:#x}: {}", function, e.what());
  } catch (...) {
    log::error("activity", "{:#x} ended its thread", function);
  }
  return 0;
}
std::uint32_t enter(ANativeActivity* activity, Slot slot, std::initializer_list<std::uint32_t> more = {}) noexcept {
  const auto record = static_cast<std::uint32_t>(reinterpret_cast<std::uintptr_t>(activity->instance));
  const auto function = g2h<std::uint32_t>(g2h<Record>(record)->callbacks)[slot];
  if (!function) return 0;
  hle::a32::CallBuilder32 words;
  words.pointer(record);
  for (const auto word : more) words.value(word);
  return run(activity->env, function, words);
}
template <Slot slot> void plain(ANativeActivity* activity) { enter(activity, slot); }
template <Slot slot> void with_window(ANativeActivity* activity, ANativeWindow* window) {
  enter(activity, slot, {name_object(Kind::window, window)});
}

// The phone's queue and the game's. Events are answered at once as not handled, so that Android
// does with Back what it does for any program; the game gets a copy.
struct Queue { AInputQueue* phone; android::InputQueue* game; };
android::InputEvent copy(const AInputEvent* event) {
  android::InputEvent out;
  out.type = AInputEvent_getType(event);
  out.device_id = AInputEvent_getDeviceId(event);
  out.source = AInputEvent_getSource(event);
  if (out.type == 1) {
    out.action = AKeyEvent_getAction(event), out.flags = AKeyEvent_getFlags(event);
    out.key_code = AKeyEvent_getKeyCode(event), out.scan_code = AKeyEvent_getScanCode(event);
    out.meta_state = AKeyEvent_getMetaState(event), out.repeat_count = AKeyEvent_getRepeatCount(event);
    out.down_time = AKeyEvent_getDownTime(event), out.event_time = AKeyEvent_getEventTime(event);
  } else if (out.type == 2) {
    out.action = AMotionEvent_getAction(event), out.flags = AMotionEvent_getFlags(event);
    out.meta_state = AMotionEvent_getMetaState(event), out.button_state = AMotionEvent_getButtonState(event);
    out.down_time = AMotionEvent_getDownTime(event), out.event_time = AMotionEvent_getEventTime(event);
    out.pointers.resize(AMotionEvent_getPointerCount(event));
    for (std::size_t i = 0; i < out.pointers.size(); ++i) {
      out.pointers[i].id = AMotionEvent_getPointerId(event, i), out.pointers[i].tool_type = AMotionEvent_getToolType(event, i);
      for (int axis = 0; axis < 48; ++axis) out.pointers[i].axes[axis] = AMotionEvent_getAxisValue(event, axis, i);
    }
  }
  return out;
}
int pump(int, int, void* about) {
  const auto& queue = *static_cast<const Queue*>(about);
  for (AInputEvent* event = nullptr; AInputQueue_getEvent(queue.phone, &event) >= 0;) {
    if (AInputQueue_preDispatchEvent(queue.phone, event)) continue;
    try {
      android::enqueue_input(queue.game, copy(event));
    } catch (const std::exception& e) {
      log::warn("activity", "an input event is lost: {}", e.what());
    }
    AInputQueue_finishEvent(queue.phone, event, 0);
  }
  return 1;
}
std::map<ANativeActivity*, Queue> queues;  // of Android's thread for the screen alone
std::uint32_t name(android::InputQueue* queue) {
  return static_cast<std::uint32_t>(android::handles32::encode(h2g(queue), "AInputQueue"));
}
void queue_created(ANativeActivity* activity, AInputQueue* phone) {
  auto& queue = queues[activity] = {phone, android::create_input_queue()};
  AInputQueue_attachLooper(phone, ALooper_forThread(), 0, pump, &queue);
  enter(activity, kQueueCreated, {name(queue.game)});
}
void queue_destroyed(ANativeActivity* activity, AInputQueue* phone) {
  AInputQueue_detachLooper(phone);
  const auto found = queues.find(activity);
  if (found == queues.end()) return;
  enter(activity, kQueueDestroyed, {name(found->second.game)});
  android::destroy_input_queue(found->second.game);
  queues.erase(found);
}
void with_focus(ANativeActivity* activity, int focused) { enter(activity, kWindowFocusChanged, {std::uint32_t(focused)}); }
void with_rect(ANativeActivity* activity, const ARect* rect) {
  GuestStorage storage;
  const auto place = storage.resize(sizeof(*rect));
  std::memcpy(g2h(place), rect, sizeof(*rect));
  enter(activity, kContentRectChanged, {narrow(place)});
}
void* save(ANativeActivity* activity, size_t* size) {
  GuestStorage storage;
  const auto place = storage.resize(4);
  *g2h<std::uint32_t>(place) = 0;
  *size = 0;
  const auto data = enter(activity, kSaveInstanceState, {narrow(place)});
  if (!data) return nullptr;
  const auto bytes = *g2h<std::uint32_t>(place);
  auto* const kept = std::malloc(bytes ? bytes : 1);  // Android frees it, as the game's own is freed here
  if (kept) std::memcpy(kept, g2h(data), *size = bytes);
  guest_heap::allocator.free(g2h(data));
  return kept;
}

std::mutex activities_mutex;
std::map<std::uint32_t, ANativeActivity*> activities;
void destroyed(ANativeActivity* activity) {
  enter(activity, kDestroy);
  std::lock_guard lock(activities_mutex);
  activities.erase(static_cast<std::uint32_t>(reinterpret_cast<std::uintptr_t>(activity->instance)));
}

ANativeActivity* activity(CallContext& c) {
  std::lock_guard lock(activities_mutex);
  const auto it = activities.find(static_cast<std::uint32_t>(c.x(0)));
  return it != activities.end() ? it->second : nullptr;
}

void open_assets() {
  static std::once_flag once;
  std::call_once(once, [] {
    if (!android::PackageAssets::get().open_apk(process_config().apk))
      log::warn("activity", "The game's files inside its APK cannot be read");
  });
}
}  // namespace

void register_native_activity(HleLibrary& lib) {
  hle::android_hle::register_assets(lib);
  hle::android_hle::register_configuration(lib);
  hle::android_hle::register_looper(lib);
  hle::android_hle::register_input(lib);
  add(lib, "AAssetManager_fromJava", [](CallContext& c) {
    open_assets();
    c.return_x(c.x(1) ? android::package_asset_manager() : 0);
  });

  add(lib, "ANativeActivity_finish", [](CallContext& c) { if (auto* a = activity(c)) ANativeActivity_finish(a); });
  add(lib, "ANativeActivity_setWindowFormat", [](CallContext& c) {
    if (auto* a = activity(c)) ANativeActivity_setWindowFormat(a, static_cast<int32_t>(c.x(1)));
  });
  add(lib, "ANativeActivity_setWindowFlags", [](CallContext& c) {
    if (auto* a = activity(c)) ANativeActivity_setWindowFlags(a, static_cast<uint32_t>(c.x(1)), static_cast<uint32_t>(c.x(2)));
  });
  add(lib, "ANativeActivity_showSoftInput", [](CallContext& c) {
    if (auto* a = activity(c)) ANativeActivity_showSoftInput(a, static_cast<uint32_t>(c.x(1)));
  });
  add(lib, "ANativeActivity_hideSoftInput", [](CallContext& c) {
    if (auto* a = activity(c)) ANativeActivity_hideSoftInput(a, static_cast<uint32_t>(c.x(1)));
  });
}

JNIEnv* activity_env(void* activity) { return static_cast<ANativeActivity*>(activity)->env; }
jobject activity_object(void* activity) { return static_cast<ANativeActivity*>(activity)->clazz; }

void create_native_activity(const char* library, void* made, const void* saved, std::size_t size) {
  auto* const activity = static_cast<ANativeActivity*>(made);
  auto* const env = activity->env;
  auto* const image = Linker::get().open(library, kRtldNow, nullptr);
  const auto entry = image ? image->find_symbol("ANativeActivity_onCreate") : 0;
  if (!entry) throw std::runtime_error("it has no ANativeActivity_onCreate");
  open_assets();

  const auto memory = AddressSpace::get().allocate(sizeof(Record) + 4 * kSlots, kProtRead | kProtWrite, "[native activity]");
  if (!memory) throw std::bad_alloc();
  std::memset(g2h(memory), 0, sizeof(Record) + 4 * kSlots);
  const auto text = [](const char* words) { return words ? h2g32(low_string(words)) : 0; };
  *g2h<Record>(memory) = {
      narrow(memory + sizeof(Record)), narrow(java::guest_vm()), narrow(java::guest_env(GuestThread::adopt_current())),
      java::jni32::reference(env->NewGlobalRef(activity->clazz), JNIGlobalRefType), text(activity->internalDataPath),
      text(activity->externalDataPath), process_config().sdk_level, 0, narrow(android::package_asset_manager()),
      text(activity->obbPath)};
  *activity->callbacks = {plain<kStart>, plain<kResume>, save, plain<kPause>, plain<kStop>, destroyed, with_focus,
                          with_window<kWindowCreated>, with_window<kWindowResized>, with_window<kWindowRedrawNeeded>,
                          with_window<kWindowDestroyed>, queue_created, queue_destroyed, with_rect,
                          plain<kConfigurationChanged>, plain<kLowMemory>};
  activity->instance = reinterpret_cast<void*>(static_cast<std::uintptr_t>(memory));
  {
    std::lock_guard lock(activities_mutex);
    activities.emplace(static_cast<std::uint32_t>(memory), activity);
  }
  GuestStorage state;
  hle::a32::CallBuilder32 words;
  words.pointer(memory);
  if (saved && size) {
    const auto place = state.resize(size);
    std::memcpy(g2h(place), saved, size);
    words.pointer(place).value(static_cast<std::uint32_t>(size));
  } else {
    words.pointer(0).value(std::uint32_t{0});
  }
  log::info("activity", "{} starts as a native activity", library);
  run(env, entry, words);
}
}  // namespace venture::a32_host
