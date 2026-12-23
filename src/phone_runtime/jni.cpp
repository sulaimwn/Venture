// SPDX-License-Identifier: GPL-3.0-or-later
// PhoneRuntime.java's side of the phone runtime.
#include "phone_runtime/game_gles.h"
#include "phone_runtime/runtime.h"

#include <android/native_window_jni.h>

#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <string>

namespace {
using namespace venture::phone;
JavaVM* g_vm = nullptr;
jclass g_class = nullptr;
jmethodID g_vibrate_method = nullptr;

void java_vibrate(int milliseconds, int strength) {
  JNIEnv* env = nullptr;
  bool attached = false;
  if (g_vm->GetEnv(reinterpret_cast<void**>(&env), JNI_VERSION_1_6) == JNI_EDETACHED) {
    if (g_vm->AttachCurrentThread(&env, nullptr) != JNI_OK) return;
    attached = true;
  }
  if (!env) return;
  // Called between the game's own JNI calls: leave an exception of its alone.
  if (!env->ExceptionCheck()) {
    env->CallStaticVoidMethod(g_class, g_vibrate_method, jint(milliseconds), jint(strength));
    if (env->ExceptionCheck()) env->ExceptionClear();
  }
  if (attached) g_vm->DetachCurrentThread();
}

// VrApi games ask for the field of view before there is a session: Venture's
// libvrapi (hle/vrapi/properties.cpp) finds it here, in whole degrees. On the
// UI thread only.
void publish_view() {
  static std::string last;
  const auto fov = rig().fov();
  char text[32];
  std::snprintf(text, sizeof(text), "%d %d", int(std::lround(fov.angleRight * 360 / 3.14159265f)),
                int(std::lround(fov.angleUp * 360 / 3.14159265f)));
  if (last == text) return;
  last = text;
  setenv("VENTURE_PHONE_FOV", text, 1);
}
}  // namespace

#define NATIVE(type, name) \
  extern "C" __attribute__((visibility("default"))) JNIEXPORT type JNICALL Java_org_venture_1emu_game_PhoneRuntime_##name

NATIVE(void, start)(JNIEnv* env, jclass type, jint width, jint height) {
  env->GetJavaVM(&g_vm);
  g_class = static_cast<jclass>(env->NewGlobalRef(type));
  g_vibrate_method = env->GetStaticMethodID(type, "vibrate", "(II)V");
  if (env->ExceptionCheck()) env->ExceptionClear();
  else set_vibrate(java_vibrate);
  set_view_size(std::uint32_t(width), std::uint32_t(height));
  if (height > 0) rig().set_aspect(float(width) / float(height));
  publish_view();
  PHONE_LOG("phone runtime ready, %dx%d for each eye", width, height);
}
NATIVE(void, loaded)(JNIEnv*, jclass) { adapt_game_gles(); }
NATIVE(void, surface)(JNIEnv* env, jclass, jobject surface, jint width, jint height) {
  if (width > 0 && height > 0) rig().set_aspect(float(width) / float(height));
  publish_view();
  screen().set(surface ? ANativeWindow_fromSurface(env, surface) : nullptr);
}
NATIVE(void, visible)(JNIEnv*, jclass, jboolean visible) { set_visible(visible); }
NATIVE(void, look)(JNIEnv*, jclass, jfloat yaw, jfloat pitch) { rig().look(yaw, pitch); }
NATIVE(void, button)(JNIEnv*, jclass, jint source, jint button, jfloat value) {
  rig().button(Source(source), Button(button), value);
}
NATIVE(void, stick)(JNIEnv*, jclass, jint source, jint hand, jfloat x, jfloat y) {
  rig().stick(Source(source), hand, x, y);
}
NATIVE(void, hold)(JNIEnv*, jclass, jint hand, jfloat x, jfloat y) { rig().hold(hand, x, y); }
NATIVE(void, release)(JNIEnv*, jclass, jint hand) { rig().release(hand); }
NATIVE(void, tap)(JNIEnv*, jclass, jfloat x, jfloat y) { rig().tap(x, y); }
NATIVE(void, recenter)(JNIEnv*, jclass) { rig().recenter(); }
NATIVE(void, set)(JNIEnv*, jclass, jint setting, jfloat value) {
  rig().set(Setting(setting), value);
  if (Setting(setting) == Setting::vertical_fov) publish_view();
}
