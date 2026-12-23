// The host VM of this process and its threads: attachment, pending exceptions
// and the class loader of native-created threads. jvm_start.cpp starts HotSpot
// on a PC; on a device the VM is ART's (src/android_translator).
#include <atomic>
#include <stdexcept>

#include "core/address_space.h"
#include "core/process.h"
#include "core/thread_lifetime.h"
#include "java/internal.h"
#include "java/jni32.h"

namespace venture::java {
namespace {
std::atomic<JavaVM*> vm{nullptr};
std::atomic<jobject> fallback_loader{nullptr};
// Android's jni.h declares the attached environment as JNIEnv**, the JDK's as void**.
struct attached {
  void** env;
  explicit attached(void** out) : env(out) {}
  operator void**() const { return env; }
  operator JNIEnv**() const { return reinterpret_cast<JNIEnv**>(env); }
};
ThreadState& local() { return thread_lifetime::local<ThreadState, struct JavaThreadState>(); }
}  // namespace
ThreadState& thread_state() { return local(); }
ThreadState::~ThreadState() {
  if (process_config().isa() == GuestIsa::a32) jni32::clear_thread();
  if (attached_here)
    if (auto* current = host_vm()) current->DetachCurrentThread();
  if (wrapper) AddressSpace::get().free(wrapper);
}
JavaVM* host_vm() { return vm.load(); }
void set_host_vm(JavaVM* value) { vm.store(value); }
JNIEnv* env_no_attach() {
  auto* current = host_vm();
  if (!current) return nullptr;
  void* env = nullptr;
  if (current->GetEnv(&env, JNI_VERSION_1_6) != JNI_OK) return nullptr;
  local().env = static_cast<JNIEnv*>(env);
  return local().env;
}
jint attach_host(bool daemon, JavaVMAttachArgs* args, JNIEnv** out) {
  *out = nullptr;
  auto* current = host_vm();
  if (!current) return JNI_ERR;
  void* env = nullptr;
  jint status = current->GetEnv(&env, JNI_VERSION_1_6);
  if (status == JNI_EDETACHED) {
    status =
        daemon ? current->AttachCurrentThreadAsDaemon(attached(&env), args) : current->AttachCurrentThread(attached(&env), args);
    if (status == JNI_OK) local().attached_here = true;
  }
  if (status == JNI_OK) {
    local().env = static_cast<JNIEnv*>(env);
    *out = local().env;
  }
  return status;
}
jint detach_host() {
  if (local().native_depth) return JNI_ERR;
  auto* current = host_vm();
  if (!current) return JNI_ERR;
  if (process_config().isa() == GuestIsa::a32) jni32::clear_thread();
  jint status = current->DetachCurrentThread();
  if (status == JNI_OK) {
    local().env = nullptr;
    local().attached_here = false;
    if (auto* thread = GuestThread::current()) thread->jni_env = 0;
  }
  return status;
}
JNIEnv* host_env() {
  JNIEnv* env = nullptr;
  auto status = attach_host(false, nullptr, &env);
  if (status != JNI_OK) throw std::runtime_error("JVM thread attach failed: " + std::to_string(status));
  return env;
}
void throw_java(JNIEnv* env, const char* type, const char* message) noexcept {
  if (!env || env->ExceptionCheck()) return;
  if (auto cls = env->FindClass(type)) {
    env->ThrowNew(cls, message);
    env->DeleteLocalRef(cls);
  }
}
bool declares_method(JNIEnv* env, jclass cls, const char* name, const char* signature, bool is_static) noexcept {
  if (is_static ? env->GetStaticMethodID(cls, name, signature) != nullptr
                : env->GetMethodID(cls, name, signature) != nullptr) return true;
  env->ExceptionClear();
  return false;
}
void throw_thread_death(JNIEnv* env) noexcept {
  if (env->ExceptionCheck()) return;
  auto cls = env->FindClass("java/lang/ThreadDeath");
  if (!cls) return;
  auto ctor = env->GetMethodID(cls, "<init>", "()V");
  auto error = ctor ? static_cast<jthrowable>(env->NewObject(cls, ctor)) : nullptr;
  if (error) { env->Throw(error); env->DeleteLocalRef(error); }
  env->DeleteLocalRef(cls);
}
jobject current_loader() { return local().has_loader ? local().loader : fallback_loader.load(); }
void set_app_class_loader(void* value) {
  JNIEnv* env = host_env();
  jobject ref = value ? env->NewGlobalRef(static_cast<jobject>(value)) : nullptr;
  if (value && !ref) throw std::runtime_error("cannot retain app class loader");
  // Retain previous loaders until shutdown: in-flight transitions borrow them.
  fallback_loader.store(ref);
}
}  // namespace venture::java
