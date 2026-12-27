// SPDX-License-Identifier: GPL-3.0-or-later
// Loads a game's 32-bit libraries under the ARM32 translator, inside the
// game's own process. ART runs the game's Java and loads arm64 libraries; for
// each 32-bit one it finds a stand-in of the same name (stub.c), which comes
// here. Everything the game's code then loads itself goes through the guest
// linker.
#include <dlfcn.h>
#include <jni.h>
#include <sys/stat.h>
#include <sys/system_properties.h>
#include <unistd.h>

#include <array>
#include <chrono>
#include <cstdlib>
#include <filesystem>
#include <format>
#include <mutex>
#include <optional>
#include <string>
#include <thread>

#include "android_translator/host.h"
#include "audio/audio.h"
#include "common/environment.h"
#include "common/log.h"
#include "common/paths.h"
#include "core/address_space.h"
#include "core/guest_heap.h"
#include "core/low_address_space.h"
#include "core/process.h"
#include "core/process_image.h"
#include "core/process_runtime.h"
#include "core/signals.h"
#include "core/startup_stack.h"
#include "core/thread_runtime.h"
#include "cpu/cpu.h"
#include "hle/registry.h"
#include "java/internal.h"
#include "java/method_hooks.h"
#include "platform/low_memory.h"
#include "platform/memory.h"
#include "platform/profile.h"

namespace venture::java {
// JVMTI hooks of Java methods, which mods use on a PC.
jint dispatch_method_hook(JNIEnv*, jmethodID, jobject, std::span<const jvalue>, jvalue*) { return 0; }
void register_method_hook_library() {}
bool stop_jvm(std::string* error) {  // DestroyJavaVM from the guest: ART refuses it too
  if (error) *error = "Android's VM cannot be destroyed";
  return false;
}
}  // namespace venture::java

namespace venture {
// Everything a game's libraries may ask for by name (tests/start.cpp).
void a32_host::register_libraries() {
  register_all_hle_libraries();
  register_android();
  audio::register_libraries();
  register_graphics();
  register_vrapi();
  register_openxr();
  register_avatars();
  register_more();
  java::register_jni_library();
}
namespace {
// ART keeps its heap and whatever it maps later below 4 GiB as well. A Quest
// gave a 32-bit game its whole 4 GiB, of which few games used half. Rayman 2's
// first level alone needs over 512 MiB of heap.
constexpr std::uint64_t guest_memory = 2048ull << 20, guest_heap_size = 1024ull << 20;

struct Environment {
  std::string package, apk, libraries, data, cache, outside;
  bool leads_unreal;  // the app keeps Unreal's shared folders in outside/files
  int target_sdk;     // the game's targetSdkVersion, 0 when the app does not say
};
std::string text(JNIEnv* env, jobjectArray array, jsize index) {
  auto string = static_cast<jstring>(env->GetObjectArrayElement(array, index));
  if (!string) return {};
  const auto* chars = env->GetStringUTFChars(string, nullptr);
  std::string out = chars ? chars : "";
  if (chars) env->ReleaseStringUTFChars(string, chars);
  env->DeleteLocalRef(string);
  return out;
}
void check(JNIEnv* env, const char* step) {
  if (!env->ExceptionCheck()) return;
  env->ExceptionDescribe();
  env->ExceptionClear();
  throw std::runtime_error(std::string("Java exception: ") + step);
}
Environment environment(JNIEnv* env, jclass helper) {
  const auto method = env->GetStaticMethodID(helper, "environment", "()[Ljava/lang/String;");
  check(env, "NativeLoader.environment");
  auto values = static_cast<jobjectArray>(env->CallStaticObjectMethod(helper, method));
  check(env, "NativeLoader.environment()");
  // Later versions of the app say more.
  const auto later = [&](jsize index) { return env->GetArrayLength(values) > index ? text(env, values, index) : std::string(); };
  Environment out{text(env, values, 0), text(env, values, 1), text(env, values, 2), text(env, values, 3), text(env, values, 4),
                  later(5), later(6) == "1", std::atoi(later(7).c_str())};
  env->DeleteLocalRef(values);
  return out;
}

// Developer options as on a PC, where they are environment variables:
// adb shell setprop debug.venture.a32 "VENTURE_GL_DEBUG=1 VENTURE_TRACE_A32_HLE=1"
void developer_options() {
  char value[PROP_VALUE_MAX]{};
  if (__system_property_get("debug.venture.a32", value) <= 0) return;
  std::string_view rest(value);
  while (!rest.empty()) {
    const auto end = std::min(rest.find(' '), rest.size());
    const auto option = rest.substr(0, end);
    if (const auto equals = option.find('='); option.starts_with("VENTURE_") && equals != option.npos) {
      log::info("a32", "Developer option {}", option);
      setenv(std::string(option.substr(0, equals)).c_str(), std::string(option.substr(equals + 1)).c_str(), 1);
    }
    rest.remove_prefix(std::min(end + 1, rest.size()));
  }
}

// The other half of the report on a game that hangs: where each of the process' threads is outside the 32-bit code, by
// what its stack holds of return addresses, and the time it has used. Of the engine's own functions only the place is known.
void log_host_threads() {
  const auto place = [](std::uintptr_t at) {
    Dl_info info{};
    if (!dladdr(reinterpret_cast<void*>(at), &info) || !info.dli_fname) return std::string();
    const std::string_view path = info.dli_fname;
    return std::format("{}+{:x}{}{}", path.substr(path.rfind('/') + 1), at - reinterpret_cast<std::uintptr_t>(info.dli_fbase), info.dli_sname ? " " : "", info.dli_sname ? info.dli_sname : "");
  };
  for (const auto& thread : platform::profile_threads()) {
    std::array<std::uintptr_t, 400> words{};
    std::uintptr_t now = 0;
    std::size_t count = 0;
    std::uint64_t ns = 0;
    if (!platform::profile_cpu_time(thread, ns) || !platform::profile_host_stack(thread, words, now, count)) continue;
    auto line = place(now);
    int found = 0;
    for (std::size_t i = 0; i < count && found < 10; ++i) {
      std::uint32_t before = 0;  // a call goes before a return address; anything else here only looks like one
      if (words[i] < 0x10000 || (words[i] & 3) || !platform::read_memory(words[i] - 4, &before, 4)) continue;
#ifdef __aarch64__
      if ((before & 0xfc000000) != 0x94000000 && (before & 0xfffffc1f) != 0xd63f0000) continue;
#endif
      if (const auto from = place(words[i]); !from.empty()) line += " < " + from, ++found;
    }
    log::error("a32", "thread {} ({}), {} ms: {}", thread.id, thread.name, ns / 1'000'000, line.empty() ? "in translated code" : line);
  }
}

// The app's helper. Android's own classes, which open a game without Java code of its own, do not see it: `loader` does.
jclass find_helper(JNIEnv* env, jobject loader) {
  if (!loader) return env->FindClass("com/venture/runtime/NativeLoader");
  const auto load = env->GetMethodID(env->GetObjectClass(loader), "loadClass", "(Ljava/lang/String;)Ljava/lang/Class;");
  return static_cast<jclass>(env->CallObjectMethod(loader, load, env->NewStringUTF("com.venture.runtime.NativeLoader")));
}

void start(JavaVM* vm, JNIEnv* env, jobject game_loader) {
  developer_options();
  // 32-bit code maps and protects 4 KiB pages, which larger ones cannot do.
  if (const auto page = getpagesize(); page != 4096)
    throw std::runtime_error(std::format("this device's {} KiB memory pages cannot hold 32-bit code", page / 1024));
  auto helper = find_helper(env, game_loader);
  check(env, "com.venture.runtime.NativeLoader");
  const auto device = environment(env, helper);
  log::info("a32", "Translating the 32-bit libraries of {}", device.package);

  auto& config = process_config();
  config.package = device.package;
  config.apk = device.apk;
  config.device_lib_dir = device.libraries;
  config.data_dir = device.data;
  config.guest_cache_dir = device.cache;
  config.outside_dir = device.outside;
  config.leads_unreal = device.leads_unreal;
  config.target_sdk = device.target_sdk;
  // The translator's own files: extracted libraries, by the APK they came from.
  struct stat apk{};
  if (stat(device.apk.c_str(), &apk)) throw std::runtime_error("cannot read " + device.apk);
  const std::filesystem::path own = std::filesystem::path(device.cache) / "venture-a32";
  setenv("VENTURE_DATA_DIR", own.c_str(), 1);
  environment::refresh();
  config.cache_dir = own / std::format("{:x}-{:x}", apk.st_size, static_cast<long long>(apk.st_mtime));
  config.native_lib_dir = config.cache_dir / "lib";
  std::error_code ignored;
  if (std::filesystem::is_directory(own, ignored))
    for (const auto& entry : std::filesystem::directory_iterator(own, ignored))
      if (entry.path() != config.cache_dir) std::filesystem::remove_all(entry.path(), ignored);
  std::filesystem::create_directories(config.native_lib_dir);
  select_process_isa(GuestIsa::a32);
  config.properties["ro.build.version.sdk"] = std::to_string(config.sdk_level);

  platform::share_low_memory(guest_memory);
  guest_heap::set_arena_size(guest_heap_size);
  AddressSpace::get().initialize(GuestIsa::a32);
  extract_native_libraries();
  freeze_process_isa();

  java::set_host_vm(vm);
  java::init_bridge(env, helper);
  check(env, "the JNI bridge");
  a32_host::register_libraries();
  process_image::publish();
  Linker::get().set_search_paths({paths::utf8(config.native_lib_dir)});
  // The app's process is the guest's: its exit() ends it at once.
  set_terminal_guest_process_exit(true);

  // Classes that native-created threads look up are the game's.
  auto type = env->GetObjectClass(helper);
  auto loader = env->CallObjectMethod(helper, env->GetMethodID(type, "getClassLoader", "()Ljava/lang/ClassLoader;"));
  check(env, "the game's class loader");
  java::set_app_class_loader(loader);
  // An app that stands in for Meta's store app as well has this function, and a helper that takes the 32-bit one.
  if (auto* const phone = dlopen("libopenxr_loader.so", RTLD_NOW))
    if (auto* const find = dlsym(phone, "platform_function")) {
      const auto take = env->GetStaticMethodID(helper, "platform", "(J)V");
      check(env, "NativeLoader.platform");
      env->CallStaticVoidMethod(helper, take, static_cast<jlong>(a32_host::platform_lookup(find)));
      check(env, "NativeLoader.platform()");
    }
  env->DeleteLocalRef(loader);
  env->DeleteLocalRef(type);
  env->DeleteLocalRef(helper);
  // VENTURE_A32_THREADS=<seconds>: every guest thread's stack that often, to
  // see where a game that hangs is waiting.
  if (const auto* seconds = environment::getenv("VENTURE_A32_THREADS"); seconds && std::atoi(seconds) > 0)
    std::thread([period = std::chrono::seconds(std::atoi(seconds))] {
      for (;;) {
        std::this_thread::sleep_for(period);
        signals::try_log_guest_threads_raw("periodic", true);
        signals::log_guest_threads("where they come from");
        log_host_threads();
      }
    }).detach();
  const auto layout = low32::layout();
  log::info("a32", "Ready: {} MiB of guest memory in {} ranges, {}", layout.total >> 20, layout.ranges, cpu_backend().info().name);
}
}  // namespace
}  // namespace venture

namespace {
// Starts the translator with the first library. Says what is wrong, or nothing.
std::string started(JavaVM* vm, JNIEnv* env, jobject loader = nullptr) {
  static std::mutex mutex;
  static std::optional<std::string> failure;  // empty string: started
  std::lock_guard lock(mutex);
  if (!failure) try {
    venture::start(vm, env, loader);
    failure = "";
  } catch (const std::exception& e) {
    failure = e.what();
  }
  return *failure;
}
}  // namespace

// The JNI_OnLoad of a stand-in: `library` is the 32-bit library of that name.
extern "C" __attribute__((visibility("default"))) jint venture_a32_load(JavaVM* vm, const char* library) {
  using namespace venture;
  JNIEnv* env = nullptr;
  if (vm->GetEnv(reinterpret_cast<void**>(&env), JNI_VERSION_1_6) != JNI_OK) return JNI_ERR;
  auto error = started(vm, env);
  if (error.empty() && java::load_guest_library(library, java::current_loader(), &error)) return JNI_VERSION_1_6;
  log::error("a32", "{}: {}", library, error);
  return JNI_ERR;
}

// The ANativeActivity_onCreate of a stand-in. Most games have loaded the library by then, some leave that to Android.
extern "C" __attribute__((visibility("default"))) void venture_a32_native_activity(const char* library, void* activity,
                                                                                    const void* saved, std::size_t size) {
  using namespace venture;
  auto* const env = a32_host::activity_env(activity);
  JavaVM* vm = nullptr;
  std::string error = "Java's VM is not there";
  if (env->GetJavaVM(&vm) == JNI_OK) try {
    // Android's own class makes this call: the game's class loader is that of its screen.
    java::LocalFrame frame(env);
    auto type = env->GetObjectClass(a32_host::activity_object(activity));
    auto loader = env->CallObjectMethod(type, env->GetMethodID(env->GetObjectClass(type), "getClassLoader", "()Ljava/lang/ClassLoader;"));
    error = started(vm, env, loader);
    if (error.empty() && java::load_guest_library(library, loader, &error)) return a32_host::create_native_activity(library, activity, saved, size);
  } catch (const std::exception& e) {
    error = e.what();
  }
  log::error("a32", "{}: {}", library, error);
  if (!env->ExceptionCheck()) env->ThrowNew(env->FindClass("java/lang/UnsatisfiedLinkError"), error.c_str());
}
