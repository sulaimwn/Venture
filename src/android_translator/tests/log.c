// Android's log for a test program that is linked statically: to stderr. The
// NDK has liblog only as a shared library.
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>

int __android_log_write(int priority, const char* tag, const char* text) {
  (void)priority;
  return fprintf(stderr, "%s: %s\n", tag ? tag : "", text);
}
int __android_log_buf_write(int buffer, int priority, const char* tag, const char* text) {
  (void)buffer;
  return __android_log_write(priority, tag, text);
}
int __android_log_vprint(int priority, const char* tag, const char* format, va_list arguments) {
  char text[1024];
  vsnprintf(text, sizeof(text), format, arguments);
  return __android_log_write(priority, tag, text);
}
int __android_log_print(int priority, const char* tag, const char* format, ...) {
  va_list arguments;
  va_start(arguments, format);
  const int written = __android_log_vprint(priority, tag, format, arguments);
  va_end(arguments);
  return written;
}
void __android_log_assert(const char* condition, const char* tag, const char* format, ...) {
  (void)format;
  __android_log_write(7, tag, condition ? condition : "assertion failed");
  abort();
}
