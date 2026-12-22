#pragma once
#include "common/paths.h"
#include <cstddef>
#include <cstdint>
#include <fstream>

namespace venture::paths {
// A file read by offset. A path naming one of this process's descriptors
// ("/proc/self/fd/<n>", what a picked Android document is read through) is read
// from that descriptor: opening the path again asks for access to the file
// itself, which scoped storage (Android 11 and later) refuses.
class InputFile {
public:
  explicit InputFile(const fs::path &file);
  ~InputFile();
  InputFile(const InputFile &) = delete;
  InputFile &operator=(const InputFile &) = delete;
  explicit operator bool() const { return open_; }
  std::uint64_t size() const { return size_; }
  // Bytes read: fewer than `n` at the end of the file or after an error (failed()).
  std::size_t read(std::uint64_t offset, void *buffer, std::size_t n);
  bool failed() const { return failed_; }

private:
  std::ifstream stream_;
  std::uint64_t size_ = 0;
  int fd_ = -1;
  bool open_ = false, failed_ = false;
};
// Copies `file` over `target`, reading a path that names a descriptor from that
// descriptor (InputFile). Throws when either file fails.
void copy_input(const fs::path &file, const fs::path &target);
}  // namespace venture::paths
