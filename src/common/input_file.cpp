#include "common/input_file.h"

#include <stdexcept>
#include <vector>

#ifndef _WIN32
#include <cerrno>
#include <charconv>
#include <fcntl.h>
#include <string_view>
#include <sys/stat.h>
#include <unistd.h>
#endif

namespace venture::paths {
#ifndef _WIN32
namespace {
// The descriptor "/proc/self/fd/<n>" names, or -1 for any other path.
int named_descriptor(const fs::path &file) {
  constexpr std::string_view prefix = "/proc/self/fd/";
  const std::string text = utf8(file);
  if (!text.starts_with(prefix) || text.size() == prefix.size()) return -1;
  int fd = -1;
  const char *end = text.data() + text.size();
  const auto parsed = std::from_chars(text.data() + prefix.size(), end, fd);
  return parsed.ec == std::errc{} && parsed.ptr == end ? fd : -1;
}
}  // namespace
#endif

InputFile::InputFile(const fs::path &file) {
#ifndef _WIN32
  if (const int named = named_descriptor(file); named >= 0) {
    // Its own descriptor, so it outlives the one it was named by.
    fd_ = ::fcntl(named, F_DUPFD_CLOEXEC, 0);
    struct stat info {};
    open_ = fd_ >= 0 && ::fstat(fd_, &info) == 0 && S_ISREG(info.st_mode);
    if (open_) size_ = std::uint64_t(info.st_size);
    return;
  }
#endif
  stream_.open(file, std::ios::binary);
  std::error_code ec;
  size_ = fs::file_size(file, ec);
  open_ = stream_.is_open() && !ec;
}

InputFile::~InputFile() {
#ifndef _WIN32
  if (fd_ >= 0) ::close(fd_);
#endif
}

std::size_t InputFile::read(std::uint64_t offset, void *buffer, std::size_t n) {
  if (!open_) return 0;
#ifndef _WIN32
  if (fd_ >= 0) {
    // By offset: the descriptor's own position is shared with its duplicates.
    std::size_t total = 0;
    while (total < n) {
      const auto got = ::pread(fd_, static_cast<char *>(buffer) + total, n - total, off_t(offset + total));
      if (got < 0 && errno == EINTR) continue;
      if (got < 0) failed_ = true;
      if (got <= 0) break;
      total += std::size_t(got);
    }
    return total;
  }
#endif
  stream_.clear();
  stream_.seekg(std::streamoff(offset));
  stream_.read(static_cast<char *>(buffer), std::streamsize(n));
  if (stream_.bad()) failed_ = true;
  return std::size_t(stream_.gcount());
}

void copy_input(const fs::path &file, const fs::path &target) {
#ifndef _WIN32
  if (named_descriptor(file) >= 0) {
    InputFile in(file);
    if (!in) throw std::runtime_error("Could not read " + utf8(file.filename()) + ".");
    std::ofstream out(target, std::ios::binary | std::ios::trunc);
    std::vector<char> buffer(1 << 20);
    std::uint64_t total = 0;
    while (out) {
      const auto n = in.read(total, buffer.data(), buffer.size());
      if (!n) break;
      out.write(buffer.data(), std::streamsize(n));
      total += n;
    }
    out.close();
    if (!out) throw std::runtime_error("Could not write " + utf8(target.filename()) + ".");
    if (in.failed() || total != in.size())
      throw std::runtime_error("The selected file changed or could not be read while copying.");
    return;
  }
#endif
  fs::copy_file(file, target, fs::copy_options::overwrite_existing);
}
}  // namespace venture::paths
