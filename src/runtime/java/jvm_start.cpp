// Starts and stops HotSpot, the host VM on a PC.
#include "common/environment.h"
#include "common/paths.h"
#include <algorithm>
#include <condition_variable>
#include <cstdlib>
#include <filesystem>
#include <stdexcept>
#include <string_view>

#include "common/log.h"
#include "core/process.h"
#include "core/profile.h"
#include "java/internal.h"
#include "java/method_hooks.h"
#include "platform/java_host.h"

namespace venture::java {
namespace {
std::mutex lifecycle_mutex;
std::condition_variable lifecycle_changed;
enum class State { New, Starting, Running, Failed, Stopping, Stopped };
State state = State::New;
std::thread::id starter;
std::vector<NativeRegistrar> registrars;
std::string startup_error;
}  // namespace
bool start_jvm(const JvmOptions& options, std::string* error) {
  register_jni_library();
  {
    std::unique_lock lock(lifecycle_mutex);
    if (state == State::Starting && starter == std::this_thread::get_id()) return host_vm() != nullptr;
    lifecycle_changed.wait(lock, [] { return state != State::Starting; });
    if (state == State::Running) return true;
    if (state != State::New) {
      if (error) *error = startup_error.empty() ? "JVM cannot be restarted" : startup_error;
      return false;
    }
    state = State::Starting;
    starter = std::this_thread::get_id();
  }
  try {
    if (options.java_home.empty()) throw std::invalid_argument("java_home is required");
    auto create = reinterpret_cast<jint(JNICALL*)(JavaVM**, void**, void*)>(
        platform::jvm_entry(paths::from_utf8(options.java_home)));
    // Native engines keep their large assets outside Java. HotSpot's RAM-based
    // ergonomics otherwise commit ~1 GiB initially on a 64 GiB test host.
    // Keep room to grow; explicit extra_options below can override these limits.
    // android.graphics uses java.desktop (java.awt.image, ImageIO, Font) as a
    // pure library; headless keeps it off any display, e.g. Wayland-only hosts.
    // The heap stays above 4 GiB: HotSpot would otherwise place it just below,
    // where native games reserve fixed windows (a 32-bit game address space at
    // 0x80000000). Oops stay compressed and zero-based.
    std::vector<std::string> values{"-Xss4m", "-XX:+UseG1GC", "-Xms32m", "-Xmx1g", "-XX:HeapBaseMinAddress=4g",
                                    "-Djava.awt.headless=true"};
    if (!options.agent_path.empty()) {
      const auto agent = paths::from_utf8(options.agent_path);
      if (!agent.is_absolute() || !std::filesystem::is_regular_file(agent))
        throw std::runtime_error("Bundled JVM agent is missing or not an absolute path");
      values.push_back("-agentpath:" + options.agent_path);
    }
    bool diagnostics = false;
#ifndef NDEBUG
    diagnostics = true;
#endif
    if (const auto* setting = venture::environment::getenv("VENTURE_JVM_DIAGNOSTICS")) {
      const std::string_view value(setting);
      if (value != "0" && value != "1")
        throw std::invalid_argument("VENTURE_JVM_DIAGNOSTICS must be 0 or 1");
      diagnostics = value == "1";
    }
    if (diagnostics) {
      values.push_back("-Xcheck:jni");
      values.push_back("-Xverify:all");
    }
    log::info("jvm", "JNI diagnostics {}", diagnostics ? "enabled" : "disabled");
    std::string path = "-Djava.class.path=";
    for (const auto& item : options.class_path) {
      if (path.back() != '=') path += platform::class_path_separator;
      path += item;
    }
    values.push_back(path);
    // HotSpot's fatal error report (the native stack of a crash in a driver or
    // layer) goes beside the runtime log, where debug reports find it, instead
    // of the working directory.
    if (const auto log_file = log::file(); !log_file.empty()) {
      auto stem = paths::from_utf8(log_file);
      stem.replace_extension();
      values.push_back("-XX:ErrorFile=" + paths::utf8(stem) + "-hs_err-%p.log");
    }
    for (auto& option : platform::jvm_host_options()) values.push_back(std::move(option));
    values.insert(values.end(), options.extra_options.begin(), options.extra_options.end());
    const auto& device = *process_config().device_identity;
    values.push_back("-Dventure.device.model=" + std::string(device.model));
    values.push_back("-Dventure.device.name=" + std::string(device.device));
    values.push_back("-Dventure.guest.abi=" + process_config().abi);
    values.push_back("-Dventure.device.memory=" + std::to_string(guest_usable_memory()));
    std::vector<JavaVMOption> native;
    for (auto& value : values) native.push_back({value.data(), nullptr});
    JavaVMInitArgs args{JNI_VERSION_1_8, static_cast<jint>(native.size()), native.data(), JNI_FALSE};
    JavaVM* instance = nullptr;
    void* env = nullptr;
    jint result = create(&instance, &env, &args);
    if (result != JNI_OK) throw std::runtime_error("JNI_CreateJavaVM failed: " + std::to_string(result));
    set_host_vm(instance);
    thread_state().env = static_cast<JNIEnv*>(env);
    if (!options.agent_path.empty())
      initialize_method_hooks(paths::from_utf8(options.agent_path));
    init_bridge(thread_state().env);
    if (thread_state().env->ExceptionCheck())
      throw std::runtime_error("NativeLoader initialization failed (pending Java exception)");
    std::size_t next = 0;
    for (;;) {
      NativeRegistrar registrar;
      {
        std::lock_guard lock(lifecycle_mutex);
        if (next == registrars.size()) {
          state = State::Running;
          break;
        }
        registrar = registrars[next++];
      }
      registrar(thread_state().env);
      if (thread_state().env->ExceptionCheck())
        throw std::runtime_error("framework native registrar left a pending exception");
    }
    lifecycle_changed.notify_all();
#if defined(__aarch64__) || defined(_M_ARM64)
    constexpr const char* host_arch = "arm64";
#else
    constexpr const char* host_arch = "x64";
#endif
    log::info("java", "HotSpot started (JNI bridge {} / host {})",
              process_config().isa() == GuestIsa::a32 ? "ARM32" : "ARM64", host_arch);
    profile::mark("jvm_ready");
    return true;
  } catch (const std::exception& e) {
    {
      std::lock_guard lock(lifecycle_mutex);
      state = State::Failed;
      startup_error = e.what();
    }
    lifecycle_changed.notify_all();
    log::error("java", "{}", e.what());
    if (error) *error = e.what();
    return false;
  }
}
void add_framework_natives(NativeRegistrar registrar) {
  if (!registrar) throw std::invalid_argument("null framework registrar");
  bool invoke;
  {
    std::lock_guard lock(lifecycle_mutex);
    if (std::ranges::find(registrars, registrar) != registrars.end()) return;
    if (state == State::Failed || state == State::Stopped)
      throw std::runtime_error("JVM not available for framework registration");
    registrars.push_back(registrar);
    invoke = state == State::Running;
  }
  if (invoke) {
    auto* env = host_env();
    registrar(env);
    if (env->ExceptionCheck()) throw std::runtime_error("framework registrar left a pending exception");
  }
}
bool stop_jvm(std::string* error) {
  auto* current = host_vm();
  if (!current) return true;
  if (thread_state().native_depth) {
    if (error) *error = "cannot destroy JVM from a Java-to-native transition";
    return false;
  }
  {
    std::lock_guard lock(lifecycle_mutex);
    if (state == State::Starting || state == State::Stopping) {
      if (error) *error = "JVM lifecycle transition already in progress";
      return false;
    }
    state = State::Stopping;
  }
  stop_method_hooks();
  jint status = current->DestroyJavaVM();
  if (status != JNI_OK) {
    {
      std::lock_guard lock(lifecycle_mutex);
      state = State::Failed;
    }
    if (error) *error = "DestroyJavaVM failed: " + std::to_string(status);
    return false;
  }
  set_host_vm(nullptr);
  thread_state().env = nullptr;
  thread_state().attached_here = false;
  {
    std::lock_guard lock(lifecycle_mutex);
    state = State::Stopped;
  }
  return true;
}
}  // namespace venture::java
