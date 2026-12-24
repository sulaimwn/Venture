// SPDX-License-Identifier: GPL-3.0-or-later
// A 32-bit "game" that calls what more.cpp carries out and checks the answers.
// Built with the NDK for armeabi-v7a as the library of a NativeActivity, and
// opened in an app that has the translator. Its last line in the log says how
// it went.
#include <android/log.h>
#include <android/native_activity.h>
#include <android/trace.h>
#include <arpa/inet.h>
#include <dirent.h>
#include <fcntl.h>
#include <ftw.h>
#include <ifaddrs.h>
#include <libgen.h>
#include <locale.h>
#include <malloc.h>
#include <poll.h>
#include <sched.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/random.h>
#include <sys/select.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/time.h>
#include <termios.h>
#include <unistd.h>
#include <wchar.h>
#include <wctype.h>
#include <xlocale.h>
#include <zlib.h>

#include <string>
#include <vector>

#undef bcopy
#undef bzero
extern "C" {
// Of older Androids, or behind the headers' own names.
struct Sha { uint32_t state[5], count[2]; unsigned char waiting[64]; };
void SHA1Init(Sha*);
void SHA1Update(Sha*, const unsigned char*, unsigned);
void SHA1Final(unsigned char*, Sha*);
int __poll_chk(pollfd*, nfds_t, int, size_t);
ssize_t __readlink_chk(const char*, char*, size_t, size_t);
ssize_t __recvfrom_chk(int, void*, size_t, size_t, int, sockaddr*, socklen_t*);
char* index(const char*, int);
char* rindex(const char*, int);
int bcmp(const void*, const void*, size_t);
void bcopy(const void*, void*, size_t);
void bzero(void*, size_t);
void* valloc(size_t);
int getresuid(uid_t*, uid_t*, uid_t*);
int nobody_has_this(int, const char*);
}

namespace {
int g_wrong = 0, g_right = 0;
#define SAY(...) __android_log_print(ANDROID_LOG_INFO, "Guest", __VA_ARGS__)
#define CHECK(what) ((what) ? void(++g_right) : (++g_wrong, void(SAY("wrong: line %d, %s", __LINE__, #what))))

void sockets() {
  int ends[2];
  CHECK(!socketpair(AF_UNIX, SOCK_STREAM, 0, ends));
  CHECK(write(ends[1], "hello", 5) == 5);
  fd_set set;
  FD_ZERO(&set);
  FD_SET(ends[0], &set);
  CHECK(FD_ISSET(ends[0], &set) && !FD_ISSET(ends[1], &set));
  timeval soon{1, 0};
  CHECK(select(ends[0] + 1, &set, nullptr, nullptr, &soon) == 1 && FD_ISSET(ends[0], &set));
  FD_CLR(ends[0], &set);
  CHECK(!FD_ISSET(ends[0], &set));
  pollfd one{ends[0], POLLIN, 0};
  CHECK(__poll_chk(&one, 1, 1000, sizeof(one)) == 1 && one.revents & POLLIN);
  char text[8]{};
  CHECK(__recvfrom_chk(ends[0], text, sizeof(text), sizeof(text), 0, nullptr, nullptr) == 5 && !strcmp(text, "hello"));
  alignas(cmsghdr) char room[2 * CMSG_SPACE(4)]{};
  msghdr message{};
  message.msg_control = room, message.msg_controllen = sizeof(room);
  auto* first = CMSG_FIRSTHDR(&message);
  first->cmsg_len = CMSG_LEN(4);
  auto* second = CMSG_NXTHDR(&message, first);
  CHECK(reinterpret_cast<char*>(second) == room + CMSG_SPACE(4));
  second->cmsg_len = CMSG_LEN(4);
  CHECK(!CMSG_NXTHDR(&message, second));
  close(ends[0]), close(ends[1]);

  ifaddrs* all = nullptr;
  bool home = false;
  CHECK(!getifaddrs(&all));
  for (auto* i = all; i; i = i->ifa_next)
    if (i->ifa_addr && i->ifa_addr->sa_family == AF_INET && reinterpret_cast<sockaddr_in*>(i->ifa_addr)->sin_addr.s_addr == htonl(INADDR_LOOPBACK))
      home = !strcmp(i->ifa_name, "lo") && i->ifa_netmask && reinterpret_cast<sockaddr_in*>(i->ifa_netmask)->sin_addr.s_addr == htonl(0xff000000);
  CHECK(home);
  freeifaddrs(all);
}

int g_removed = 0;
void folders(const std::string& home) {
  const auto top = home + "/tree";
  mkdir(top.c_str(), 0700), mkdir((top + "/b").c_str(), 0700);
  for (const char* name : {"/c", "/a", "/b/deep", "/.hidden"}) close(open((top + name).c_str(), O_CREAT | O_WRONLY, 0600));
  dirent** list = nullptr;
  const int count = scandir(top.c_str(), &list, [](const dirent* e) { return int(e->d_name[0] != '.'); }, alphasort);
  CHECK(count == 3);
  if (count == 3) CHECK(!strcmp(list[0]->d_name, "a") && !strcmp(list[1]->d_name, "b") && !strcmp(list[2]->d_name, "c"));
  for (int i = 0; i < count; ++i) free(list[i]);
  free(list);
  CHECK(scandir((home + "/none").c_str(), &list, nullptr, nullptr) == -1);
  const auto visit = [](const char* path, const struct stat* about, int kind, FTW* where) {
    CHECK(kind == (S_ISDIR(about->st_mode) ? FTW_DP : FTW_F));
    CHECK(path[where->base - 1] == '/' && (where->level > 0) == !!strstr(path, "/tree/"));
    ++g_removed;
    return remove(path);
  };
  CHECK(!nftw(top.c_str(), visit, 16, FTW_DEPTH | FTW_PHYS) && g_removed == 6 && access(top.c_str(), F_OK));
  const auto folder = [](const char* path) { std::string copy = path; return std::string(dirname(copy.data())); };
  CHECK(folder("/a/b/c") == "/a/b" && folder("/a/b/") == "/a" && folder("x") == "." && folder("/x") == "/" && folder("") == "." && folder("/") == "/" && folder("a//b") == "a");
  char place[256];
  CHECK(__readlink_chk("/proc/self/exe", place, sizeof(place), sizeof(place)) > 0);
}

void words() {
  const auto plain = newlocale(LC_ALL_MASK, "C", nullptr);
  char* end = nullptr;
  CHECK(strtod_l("2.5x", &end, plain) == 2.5 && *end == 'x');
  CHECK(strtof_l("-0.125", nullptr, plain) == -0.125f && strtold("1e3", nullptr) == 1000 && strtold_l("0x10", nullptr, plain) == 16);
  CHECK(wcstold(L"3.75", nullptr) == 3.75);
  CHECK(isalpha_l('a', plain) && !isalpha_l('1', plain) && isdigit_l('1', plain) && isxdigit_l('f', plain) && isspace_l(' ', plain));
  CHECK(toupper_l('a', plain) == 'A' && tolower_l('A', plain) == 'a' && towupper_l(L'b', plain) == L'B' && iswalpha_l(L'b', plain));
  CHECK(!strcmp(localeconv()->decimal_point, ".") && !*localeconv()->thousands_sep && localeconv()->frac_digits == char(0xff));
  freelocale(plain);
  char text[]{"slashes/in/here"};
  CHECK(index(text, '/') == text + 7 && rindex(text, '/') == text + 10 && !bcmp(text, "slash", 5));
  bcopy(text, text + 1, 5);
  CHECK(!strncmp(text, "sslash", 6));
  bzero(text, 3);
  CHECK(!text[0] && !text[2] && text[3] == 'a');
}

void numbers() {
  Sha sha;
  unsigned char out[20];
  SHA1Init(&sha);
  SHA1Update(&sha, reinterpret_cast<const unsigned char*>("abc"), 3);
  SHA1Final(out, &sha);
  CHECK(out[0] == 0xa9 && out[1] == 0x99 && out[2] == 0x3e && out[3] == 0x36 && out[19] == 0x9d);
  const std::vector<unsigned char> many(1000, 'a');
  SHA1Init(&sha);
  for (int i = 0; i < 1000; ++i) SHA1Update(&sha, many.data(), many.size());
  SHA1Final(out, &sha);
  CHECK(out[0] == 0x34 && out[1] == 0xaa && out[2] == 0x97 && out[3] == 0x3c && out[19] == 0x6f);
  void* page = valloc(100);
  CHECK(page && !(uintptr_t(page) % 4096));
  free(page);
  CHECK(mallinfo().arena == 0);
  unsigned char random[32]{}, none[32]{};
  CHECK(getrandom(random, sizeof(random), 0) == sizeof(random) && memcmp(random, none, sizeof(none)));
  uid_t a = 0, b = 0, c = 0;
  CHECK(!getresuid(&a, &b, &c) && a == getuid() && b == a && c == a);
  sched_param how{7};
  CHECK(!sched_getparam(0, &how) && !how.sched_priority);
  itimerval timer{{1, 1}, {1, 1}};
  CHECK(!getitimer(ITIMER_REAL, &timer) && !timer.it_value.tv_sec && !timer.it_interval.tv_usec);
  termios screen;
  CHECK(tcgetattr(0, &screen) == -1);
  CHECK(!ATrace_isEnabled());
  ATrace_beginSection("one"), ATrace_endSection();
  CHECK(!nobody_has_this(1, "two"));
}

void packed(const std::string& home) {
  const auto path = home + "/packed.gz";
  auto file = gzopen(path.c_str(), "wb9");
  CHECK(file);
  CHECK(gzprintf(file, "%s %d %.2f %lld %s\n", "hi", 42, 1.5, 1LL << 40, "end") == 29);
  CHECK(gzputs(file, "second\n") == 7 && gzputc(file, '!') == '!' && gzwrite(file, "0123456789", 10) == 10);
  CHECK(gztell(file) == 47 && !gzflush(file, Z_SYNC_FLUSH) && !gzclose(file));
  struct stat about{};
  CHECK(!stat(path.c_str(), &about) && about.st_size > 20);
  file = gzopen(path.c_str(), "rb");
  char line[64];
  CHECK(file && gzgets(file, line, sizeof(line)) == line && !strcmp(line, "hi 42 1.50 1099511627776 end\n"));
  CHECK(gzgets(file, line, sizeof(line)) && !strcmp(line, "second\n") && gzgetc(file) == '!' && gzungetc('?', file) == '?' && gzgetc(file) == '?');
  CHECK(gzread(file, line, 64) == 10 && !memcmp(line, "0123456789", 10) && gzeof(file) && gzgetc(file) == -1);
  CHECK(gzseek(file, 3, SEEK_SET) == 3 && gzgetc(file) == '4' && !gzrewind(file) && gzgetc(file) == 'h' && !gzdirect(file));
  int error = 9;
  CHECK(gzerror(file, &error) && !error && !gzclose(file));
  CHECK(!gzopen((home + "/none.gz").c_str(), "rb"));
  file = gzdopen(open(path.c_str(), O_RDONLY), "rb");
  CHECK(file && gzgetc(file) == 'h' && !gzclose(file));
  unlink(path.c_str());

  // One stream for data with zlib's own frame, then without: as Unreal reads pictures.
  std::vector<unsigned char> in(5000), out(8000), back(5000);
  for (size_t i = 0; i < in.size(); ++i) in[i] = static_cast<unsigned char>(i * i >> 5);
  z_stream s{};
  CHECK(!deflateInit2(&s, 6, Z_DEFLATED, -15, 8, Z_DEFAULT_STRATEGY) && deflateBound(&s, 5000) >= 5000 && deflateBound(&s, 5000) < 8000);
  s.next_in = in.data(), s.avail_in = in.size(), s.next_out = out.data(), s.avail_out = out.size();
  CHECK(deflate(&s, Z_FINISH) == Z_STREAM_END);
  const auto size = s.total_out;
  CHECK(!deflateEnd(&s));
  z_stream t{};
  CHECK(!inflateInit2(&t, 15) && !inflateReset2(&t, -15));
  t.next_in = out.data(), t.avail_in = size, t.next_out = back.data(), t.avail_out = back.size();
  CHECK(inflate(&t, Z_FINISH) == Z_STREAM_END && back == in && !inflateEnd(&t));
  CHECK(crc32(0, in.data(), 5000) == crc32_combine(crc32(0, in.data(), 2000), crc32(0, in.data() + 2000, 3000), 3000));
}
}  // namespace

extern "C" __attribute__((visibility("default"))) void ANativeActivity_onCreate(ANativeActivity* activity, void*, size_t) {
  const std::string home = activity->internalDataPath;
  mkdir(home.c_str(), 0700);
  SAY("sockets"), sockets();
  SAY("folders"), folders(home);
  SAY("words"), words();
  SAY("numbers"), numbers();
  SAY("packed files"), packed(home);
  SAY("%d checks held, %d did not", g_right, g_wrong);
}
