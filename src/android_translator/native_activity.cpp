// SPDX-License-Identifier: GPL-3.0-or-later
// android.app.NativeActivity for 32-bit games, Unreal's among them: Android
// enters those by ANativeActivity_onCreate, which the stand-in (stub.c) passes
// on to here. The game's code gets 32-bit copies of Android's two records, and
// what Android calls afterwards goes to the functions the game put into its
// copy. Loopers, queues, events and windows are the phone's own, by 32-bit
// names; assets and the configuration are the desktop runtime's.
#include "android/errors.h"  // first: its names are macros in the system's headers

#include <jni.h>

#include <bit>
#include <cstdlib>
#include <cstring>
#include <format>
#include <map>
#include <mutex>
#include <stdexcept>
#include <string>
#include <utility>

#include "android/framework_bridge.h"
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
int ALooper_addFd(ALooper*, int, int, int, LooperCallback, void*);
int ALooper_removeFd(ALooper*, int);
void AInputQueue_attachLooper(AInputQueue*, ALooper*, int, LooperCallback, void*);
void AInputQueue_detachLooper(AInputQueue*);
int32_t AInputQueue_hasEvents(AInputQueue*);
int32_t AInputQueue_getEvent(AInputQueue*, AInputEvent**);
bool AInputQueue_preDispatchEvent(AInputQueue*, AInputEvent*);
void AInputQueue_finishEvent(AInputQueue*, AInputEvent*, int);
#define WHOLE(name) int32_t name(const AInputEvent*);
#define WHOLE_OF(name) int32_t name(const AInputEvent*, size_t);
#define PART(name) float name(const AInputEvent*);
#define PART_OF(name) float name(const AInputEvent*, size_t);
#define PART_BEFORE(name) float name(const AInputEvent*, size_t, size_t);
#define MOMENT(name) int64_t name(const AInputEvent*);
#define EVENTS                                                                                       \
  WHOLE(AInputEvent_getType) WHOLE(AInputEvent_getDeviceId) WHOLE(AInputEvent_getSource)             \
  WHOLE(AKeyEvent_getAction) WHOLE(AKeyEvent_getFlags) WHOLE(AKeyEvent_getKeyCode)                   \
  WHOLE(AKeyEvent_getScanCode) WHOLE(AKeyEvent_getMetaState) WHOLE(AKeyEvent_getRepeatCount)         \
  WHOLE(AMotionEvent_getAction) WHOLE(AMotionEvent_getFlags) WHOLE(AMotionEvent_getMetaState)        \
  WHOLE(AMotionEvent_getButtonState) WHOLE(AMotionEvent_getEdgeFlags)                                \
  WHOLE_OF(AMotionEvent_getPointerId) WHOLE_OF(AMotionEvent_getToolType)                             \
  PART(AMotionEvent_getXOffset) PART(AMotionEvent_getYOffset)                                        \
  PART(AMotionEvent_getXPrecision) PART(AMotionEvent_getYPrecision)                                  \
  PART_OF(AMotionEvent_getRawX) PART_OF(AMotionEvent_getRawY) PART_OF(AMotionEvent_getX)             \
  PART_OF(AMotionEvent_getY) PART_OF(AMotionEvent_getPressure) PART_OF(AMotionEvent_getSize)         \
  PART_OF(AMotionEvent_getTouchMajor) PART_OF(AMotionEvent_getTouchMinor)                            \
  PART_OF(AMotionEvent_getToolMajor) PART_OF(AMotionEvent_getToolMinor)                              \
  PART_OF(AMotionEvent_getOrientation)                                                               \
  PART_BEFORE(AMotionEvent_getHistoricalX) PART_BEFORE(AMotionEvent_getHistoricalY)                  \
  PART_BEFORE(AMotionEvent_getHistoricalPressure)                                                    \
  MOMENT(AKeyEvent_getDownTime) MOMENT(AKeyEvent_getEventTime)                                       \
  MOMENT(AMotionEvent_getDownTime) MOMENT(AMotionEvent_getEventTime)
EVENTS
#undef WHOLE
#undef WHOLE_OF
#undef PART
#undef PART_OF
#undef PART_BEFORE
#undef MOMENT
size_t AMotionEvent_getPointerCount(const AInputEvent*);
size_t AMotionEvent_getHistorySize(const AInputEvent*);
float AMotionEvent_getAxisValue(const AInputEvent*, int32_t, size_t);
float AMotionEvent_getHistoricalAxisValue(const AInputEvent*, int32_t, size_t, size_t);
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
template <Slot slot> void with_queue(ANativeActivity* activity, AInputQueue* queue) {
  enter(activity, slot, {name_object(Kind::queue, queue)});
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

// The words of a call in their order, also those on the stack.
struct Words {
  explicit Words(CallContext& c) : cursor(c.cpu()) {}
  std::uint32_t next() { return static_cast<std::uint32_t>(cursor.next({hle::a32::Kind::U32})); }
  int number() { return static_cast<int>(next()); }
  template <class T> T* object(Kind kind) { return static_cast<T*>(named_object(kind, next())); }
  hle::a32::ArgCursor32 cursor;
};
void give(CallContext& c, std::int32_t value) { c.return_x(static_cast<std::uint32_t>(value)); }
void give(CallContext& c, float value) {
  hle::a32::ResultWriter32(c.cpu()).scalar({hle::a32::Kind::F32}, std::bit_cast<std::uint32_t>(value));
}
void give(CallContext& c, std::int64_t value) {
  hle::a32::ResultWriter32(c.cpu()).scalar({hle::a32::Kind::I64}, static_cast<std::uint64_t>(value));
}
AInputEvent* event(CallContext& c) { return static_cast<AInputEvent*>(named_object(Kind::event, c.x(0))); }
ANativeActivity* activity(CallContext& c) {
  std::lock_guard lock(activities_mutex);
  const auto it = activities.find(static_cast<std::uint32_t>(c.x(0)));
  return it != activities.end() ? it->second : nullptr;
}

// A function of the game that a looper calls, with what it is told.
struct Watch { std::uint32_t function, data; };
int called(int fd, int events, void* about) {
  const auto& watch = *static_cast<const Watch*>(about);
  hle::a32::CallBuilder32 words;
  words.value(fd).value(events).pointer(watch.data);
  return static_cast<int>(GuestThread::adopt_current().call32(watch.function, words).x0);
}
// What Android keeps for a looper's entry: the game's own word, or its function and that.
std::pair<LooperCallback, void*> watch(std::uint32_t function, std::uint32_t data) {
  if (!function) return {nullptr, reinterpret_cast<void*>(static_cast<std::uintptr_t>(data))};
  static std::mutex mutex;
  static std::map<std::pair<std::uint32_t, std::uint32_t>, Watch> watches;  // few, and kept: nobody says when one is done
  std::lock_guard lock(mutex);
  return {called, &watches.try_emplace({function, data}, Watch{function, data}).first->second};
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
  add(lib, "AAssetManager_fromJava", [](CallContext& c) {
    open_assets();
    c.return_x(c.x(1) ? android::package_asset_manager() : 0);
  });

  add(lib, "ALooper_addFd", [](CallContext& c) {
    Words words(c);
    auto* const looper = words.object<ALooper>(Kind::looper);
    const int fd = words.number(), ident = words.number(), events = words.number();
    const auto function = words.next();
    const auto [callback, data] = watch(function, words.next());
    give(c, looper ? ALooper_addFd(looper, fd, ident, events, callback, data) : -1);
  });
  add(lib, "ALooper_removeFd", [](CallContext& c) {
    Words words(c);
    auto* const looper = words.object<ALooper>(Kind::looper);
    give(c, looper ? ALooper_removeFd(looper, words.number()) : -1);
  });

  add(lib, "AInputQueue_attachLooper", [](CallContext& c) {
    Words words(c);
    auto* const queue = words.object<AInputQueue>(Kind::queue);
    auto* const looper = words.object<ALooper>(Kind::looper);
    const int ident = words.number();
    const auto function = words.next();
    const auto [callback, data] = watch(function, words.next());
    if (queue && looper) AInputQueue_attachLooper(queue, looper, ident, callback, data);
  });
  add(lib, "AInputQueue_detachLooper", [](CallContext& c) {
    if (auto* queue = Words(c).object<AInputQueue>(Kind::queue)) AInputQueue_detachLooper(queue);
  });
  add(lib, "AInputQueue_hasEvents", [](CallContext& c) {
    auto* const queue = Words(c).object<AInputQueue>(Kind::queue);
    give(c, queue ? AInputQueue_hasEvents(queue) : -1);
  });
  add(lib, "AInputQueue_getEvent", [](CallContext& c) {
    Words words(c);
    auto* const queue = words.object<AInputQueue>(Kind::queue);
    const auto place = words.next();
    AInputEvent* next = nullptr;
    const auto result = queue ? AInputQueue_getEvent(queue, &next) : -1;
    const auto name = result >= 0 ? name_object(Kind::event, next) : 0;
    if (place) hle::a32::write_bytes(place, &name, 4);
    give(c, result);
  });
  add(lib, "AInputQueue_preDispatchEvent", [](CallContext& c) {
    Words words(c);
    auto* const queue = words.object<AInputQueue>(Kind::queue);
    auto* const next = words.object<AInputEvent>(Kind::event);
    give(c, std::int32_t(queue && next && AInputQueue_preDispatchEvent(queue, next)));
  });
  add(lib, "AInputQueue_finishEvent", [](CallContext& c) {
    Words words(c);
    auto* const queue = words.object<AInputQueue>(Kind::queue);
    auto* const next = words.object<AInputEvent>(Kind::event);
    if (queue && next) AInputQueue_finishEvent(queue, next, words.number());
  });

#define ONE(name, ...) add(lib, #name, [](CallContext& c) { auto* e = event(c); give(c, e ? name(__VA_ARGS__) : decltype(name(__VA_ARGS__)){}); });
#define WHOLE(name) ONE(name, e)
#define WHOLE_OF(name) ONE(name, e, c.x(1))
#define PART(name) ONE(name, e)
#define PART_OF(name) ONE(name, e, c.x(1))
#define PART_BEFORE(name) ONE(name, e, c.x(1), c.x(2))
#define MOMENT(name) ONE(name, e)
  EVENTS
  ONE(AMotionEvent_getAxisValue, e, static_cast<int32_t>(c.x(1)), c.x(2))
  ONE(AMotionEvent_getHistoricalAxisValue, e, static_cast<int32_t>(c.x(1)), c.x(2), c.x(3))
#undef ONE
  add(lib, "AMotionEvent_getPointerCount", [](CallContext& c) { auto* e = event(c); c.return_x(e ? AMotionEvent_getPointerCount(e) : 0); });
  add(lib, "AMotionEvent_getHistorySize", [](CallContext& c) { auto* e = event(c); c.return_x(e ? AMotionEvent_getHistorySize(e) : 0); });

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
                          with_window<kWindowDestroyed>, with_queue<kQueueCreated>, with_queue<kQueueDestroyed>, with_rect,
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
