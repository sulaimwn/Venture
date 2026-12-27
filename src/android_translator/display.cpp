// SPDX-License-Identifier: GPL-3.0-or-later
// The clock of the phone's display, for games that ask Android's choreographer
// for it. Google's frame pacing does, which is part of Unity: without one its
// two threads wait in steps of 0 and never end. The callbacks run on the
// runtime's own loopers (choreographer.cpp); the rate, and when a picture is
// shown, come from a thread that listens to the device's choreographer. It
// sleeps unless the rate changes.
#include "android/errors.h"  // first: its names are macros in the system's headers

#include <dlfcn.h>
#include <pthread.h>

#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <mutex>
#include <thread>
#include <type_traits>
#include <utility>

#include "android/choreographer.h"
#include "android_translator/host.h"
#include "common/log.h"
#include "hle/libandroid/parts.h"
#include "xr/display_timing.h"

namespace venture::a32_host {
namespace {
std::mutex mutex;
std::condition_variable heard;
bool known = false;

class Display {
 public:
  void listen() {
    // <android/looper.h> and <android/choreographer.h> are hidden here by the runtime's own android/ folder.
    void* const library = dlopen("libandroid.so", RTLD_NOW);
    const auto find = [&](auto& function, const char* name) {
      function = library ? reinterpret_cast<std::remove_reference_t<decltype(function)>>(dlsym(library, name)) : nullptr;
      return function != nullptr;
    };
    void* (*prepare)(int);
    int (*poll)(int, int*, int*, void**);
    void* (*instance)();
    if (!find(prepare, "ALooper_prepare") || !find(poll, "ALooper_pollOnce") || !find(instance, "AChoreographer_getInstance") ||
        !find(at_frame_, "AChoreographer_postFrameCallback64") || !prepare(0) || !(choreographer_ = instance()))
      return log::warn("android", "The display does not tell its rate: 60 pictures a second are assumed");
    if (find(at_rate_, "AChoreographer_registerRefreshRateCallback")) at_rate_(choreographer_, rate, this);
    else at_frame_(choreographer_, frame, this);
    while (poll(-1, nullptr, nullptr, nullptr) != -4) {}  // ALOOPER_POLL_ERROR
  }

 private:
  using Callback = void (*)(std::int64_t, void*);
  static void rate(std::int64_t period, void* self) {
    auto& d = *static_cast<Display*>(self);
    d.period_ = period;
    d.at_frame_(d.choreographer_, frame, self);
  }
  static void frame(std::int64_t now, void* self) {
    auto& d = *static_cast<Display*>(self);
    // Before Android 11 nobody tells the rate: it is the shortest of some steps from one picture to the next.
    if (!d.at_rate_ && d.frames_++ < 12) {
      if (const auto step = now - d.last_; d.last_ && step > 0 && (!d.period_ || step < d.period_)) d.period_ = step;
      d.last_ = now;
      return d.at_frame_(d.choreographer_, frame, self);
    }
    if (d.period_ < 1'000'000 || d.period_ > 1'000'000'000) return;
    xr::display_timing_state().period = d.period_;
    android::display_vsync(now, d.period_);
    std::lock_guard lock(mutex);
    if (std::exchange(known, true)) return;
    log::info("android", "The display shows {:.1f} pictures a second", 1e9 / static_cast<double>(d.period_));
    heard.notify_all();
  }
  void (*at_frame_)(void*, Callback, void*) = nullptr;
  void (*at_rate_)(void*, Callback, void*) = nullptr;
  void* choreographer_ = nullptr;
  std::int64_t period_ = 0, last_ = 0;
  int frames_ = 0;
};

void listen_to_display() {
  xr::display_timing_state().period = 16'666'667;
  std::thread([] {
    pthread_setname_np(pthread_self(), "DisplayClock");
    static Display display;
    display.listen();
  }).detach();
  // The first rate that a game hears should be the right one.
  std::unique_lock lock(mutex);
  heard.wait_for(lock, std::chrono::milliseconds(300), [] { return known; });
}
}  // namespace

void register_display(HleLibrary& lib) {
  hle::android_hle::register_choreographer(lib);
  android::on_first_choreographer(listen_to_display);
}
}  // namespace venture::a32_host
