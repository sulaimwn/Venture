// SPDX-License-Identifier: GPL-3.0-or-later
// Stands in, on a phone, for a game library that exists only as 32-bit ARM
// code. One file serves every such library: it goes by the name it was
// installed under.
#include <dlfcn.h>
#include <jni.h>
#include <string.h>

jint venture_a32_load(JavaVM*, const char* library);

__attribute__((visibility("default"))) jint JNI_OnLoad(JavaVM* vm, void* reserved) {
  (void)reserved;
  Dl_info self;
  if (!dladdr((void*)&JNI_OnLoad, &self) || !self.dli_fname) return JNI_ERR;
  const char* slash = strrchr(self.dli_fname, '/');
  return venture_a32_load(vm, slash ? slash + 1 : self.dli_fname);
}
