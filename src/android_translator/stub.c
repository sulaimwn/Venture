// SPDX-License-Identifier: GPL-3.0-or-later
// Stands in, on a phone, for a game library that exists only as 32-bit ARM
// code. One file serves every such library: it goes by the name it was
// installed under.
#include <dlfcn.h>
#include <jni.h>
#include <string.h>

jint venture_a32_load(JavaVM*, const char* library);
void venture_a32_native_activity(const char* library, void* activity, const void* saved, size_t size);

static const char* name(void) {
  static Dl_info self;
  if (!dladdr((void*)&JNI_OnLoad, &self) || !self.dli_fname) return "";
  const char* slash = strrchr(self.dli_fname, '/');
  return slash ? slash + 1 : self.dli_fname;
}

__attribute__((visibility("default"))) jint JNI_OnLoad(JavaVM* vm, void* reserved) {
  (void)reserved;
  return venture_a32_load(vm, name());
}
// Where Android enters the library of a NativeActivity.
__attribute__((visibility("default"))) void ANativeActivity_onCreate(void* activity, void* saved, size_t size) {
  venture_a32_native_activity(name(), activity, saved, size);
}
