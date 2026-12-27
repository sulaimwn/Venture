// SPDX-License-Identifier: GPL-3.0-or-later
// A 32-bit "game" that calls what more.cpp and media.cpp carry out and checks
// the answers. Built with the NDK for armeabi-v7a as the library of a
// NativeActivity, and opened in an app that has the translator. Its last line
// in the log says how it went. start.cpp runs what needs no Android.
#include <EGL/egl.h>
#include <EGL/eglext.h>
#include <android/choreographer.h>
#include <android/log.h>
#include <android/looper.h>
#include <android/native_activity.h>
#include <android/trace.h>
#include <arpa/inet.h>
#include <dirent.h>
#include <dlfcn.h>
#include <errno.h>
#include <fcntl.h>
#include <ftw.h>
#include <ifaddrs.h>
#include <libgen.h>
#include <locale.h>
#include <malloc.h>
#include <media/NdkMediaCodec.h>
#include <media/NdkMediaDataSource.h>
#include <media/NdkMediaExtractor.h>
#include <netdb.h>
#include <poll.h>
#include <pthread.h>
#include <sched.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/mman.h>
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

#include <algorithm>
#include <array>
#include <cstddef>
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
  const auto* here = gethostbyname2("127.0.0.1", AF_INET);
  CHECK(here && here->h_addrtype == AF_INET && *reinterpret_cast<in_addr_t*>(here->h_addr_list[0]) == htonl(INADDR_LOOPBACK));
  CHECK(!gethostbyname2("127.0.0.1", AF_INET6));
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

// A path that Windows would write "\\save.dat" at the end of, and other names that only Windows has a rule for.
void names(const std::string& home) {
  for (const std::string odd : {"files\\save.dat", "with a dot.", "with a space ", "a:b*c?"}) {
    const auto path = home + "/" + odd;
    const int file = open(path.c_str(), O_CREAT | O_WRONLY | O_TRUNC, 0600);
    CHECK(file >= 0 && write(file, "saved", 5) == 5 && !close(file));
    struct stat about{};
    CHECK(!stat(path.c_str(), &about) && about.st_size == 5);
    bool listed = false;
    auto* folder = opendir(home.c_str());
    while (const auto* entry = folder ? readdir(folder) : nullptr) listed |= odd == entry->d_name;
    CHECK(listed);
    if (folder) closedir(folder);
    CHECK(!rename(path.c_str(), (path + "2").c_str()) && access(path.c_str(), F_OK) && !unlink((path + "2").c_str()));
  }
  // The phone's own certificates.
  if (auto* folder = opendir("/system/etc/security/cacerts")) {
    int count = 0;
    while (readdir(folder)) ++count;
    CHECK(count > 50);
    closedir(folder);
  } else CHECK(access("/system/etc/security", F_OK));
}

// A text that a game keeps in a pack, read through a FILE of its own functions as many ports do it.
struct Pack { const char* text; int size, at, closed; };
void own_file() {
  static Pack pack{"first line\nsecond 42\nend", 24, 0, 0};
  static const auto read = [](void* from, char* out, int size) {
    auto& p = *static_cast<Pack*>(from);
    size = std::min(size, p.size - p.at);
    memcpy(out, p.text + p.at, size);
    return p.at += size, size;
  };
  static const auto seek = [](auto to, int how) {
    pack.at = int(how == SEEK_SET ? to : how == SEEK_CUR ? pack.at + to : pack.size + to);
    return static_cast<decltype(to)>(pack.at);
  };
  const auto close = [](void* from) { return static_cast<Pack*>(from)->closed++, 0; };
  for (const bool wide : {false, true}) {
    pack.at = 0;
    FILE* file = wide ? funopen64(&pack, read, nullptr, [](void*, fpos64_t to, int how) -> fpos64_t { return seek(to, how); }, close)
                     : funopen(&pack, read, nullptr, [](void*, fpos_t to, int how) -> fpos_t { return seek(to, how); }, close);
    CHECK(file);
    if (!file) continue;
    char line[32]{};
    int number = 0;
    CHECK(fgets(line, sizeof(line), file) && !strcmp(line, "first line\n") && fscanf(file, "%*s %d", &number) == 1 && number == 42);
    CHECK(!fseek(file, -3, SEEK_END) && ftell(file) == 21 && fread(line, 1, sizeof(line), file) == 3 && !memcmp(line, "end", 3) && feof(file));
    CHECK(!fseek(file, 6, SEEK_SET) && fgetc(file) == 'l' && !fclose(file) && pack.closed == 1 + wide);
  }
}

// Two databases' connections to one file, as SQLite's journal has them.
void shared_file(const std::string& home) {
  const auto path = home + "/shared.db-shm";
  const int file = open(path.c_str(), O_CREAT | O_RDWR | O_TRUNC, 0600);
  CHECK(file >= 0 && !ftruncate(file, 32768));
  const auto map = [&](int how, off_t from) { return static_cast<char*>(mmap(nullptr, 16384, how, MAP_SHARED, file, from)); };
  auto *one = map(PROT_READ | PROT_WRITE, 16384), *two = map(PROT_READ | PROT_WRITE, 16384), *written = map(PROT_WRITE, 0);
  CHECK(one != MAP_FAILED && two != MAP_FAILED && written != MAP_FAILED);
  if (one != MAP_FAILED && two != MAP_FAILED && written != MAP_FAILED) {
    strcpy(one + 5000, "one"), strcpy(written, "zero");
    char text[5]{};
    CHECK(!strcmp(two + 5000, "one") && pread(file, text, 4, 16384 + 5000) == 4 && !strcmp(text, "one"));
    CHECK(pwrite(file, "two", 4, 16384) == 4 && !strcmp(one, "two"));
    __atomic_fetch_add(reinterpret_cast<int*>(one + 100), 7, __ATOMIC_SEQ_CST);
    CHECK(__atomic_load_n(reinterpret_cast<int*>(two + 100), __ATOMIC_SEQ_CST) == 7 && !msync(one, 16384, MS_SYNC));
    CHECK(!munmap(one, 16384) && !munmap(two, 16384) && !munmap(written, 16384) && pread(file, text, 5, 0) == 5 && !strcmp(text, "zero"));
  }
  CHECK(!fchown(file, getuid(), gid_t(-1)) && !chown(path.c_str(), uid_t(-1), getuid()) && fchown(file, 0, 0) == -1 && errno == EPERM);
  close(file), unlink(path.c_str());
  CHECK(!dlopen("libaaudio.so", RTLD_NOW) && strstr(dlerror(), "libaaudio.so") && !dlerror());  // OpenSL ES instead
  auto* memory = static_cast<char*>(mmap(nullptr, 4096, PROT_READ | PROT_WRITE, MAP_SHARED | MAP_ANONYMOUS, -1, 0));
  CHECK(memory != MAP_FAILED && !*memory && (*memory = 1, !munmap(memory, 4096)));
}

// Android only writes a line about each of these mistakes.
void references(JNIEnv* env) {
  const auto text = env->NewStringUTF("four");
  const auto kept = env->NewGlobalRef(text);
  env->DeleteLocalRef(text), env->DeleteLocalRef(text), env->DeleteLocalRef(kept);
  CHECK(!env->ExceptionCheck() && env->GetStringLength(static_cast<jstring>(kept)) == 4);
  env->DeleteGlobalRef(kept), env->DeleteGlobalRef(kept), env->DeleteWeakGlobalRef(kept);
  CHECK(!env->ExceptionCheck());
}

// What the app's libvrapi.so tells and hears, through records that differ between the two sides. Only with tests/device.cpp,
// whose answers these are: an app would want a screen first.
struct Head { int32_t type; uint32_t flags; float scale[4]; int32_t blend[2]; uint32_t reserved; };
struct Pose32 { float pose[7], angular[3], linear[3], angular_acceleration[3], linear_acceleration[3]; uint32_t none; double time, prediction; };
struct Curved { Head head; alignas(8) Pose32 at; struct { uint32_t chain; int32_t index; float tangents[16], area[4], texture[16]; } two[2]; };
struct Old { int32_t type; uint32_t next; char layers[4 * 432]; int32_t count, flags; int64_t number; char rest[104]; };
static_assert(sizeof(Head) == 36 && sizeof(Pose32) == 96 && sizeof(Curved) == 440 && sizeof(Old) == 1856 && offsetof(Old, count) == 1736);
void headset() {
  auto* const library = dlopen("libvrapi.so", RTLD_NOW);
  CHECK(library);
  const auto call = [&](const char* name, auto... arguments) {
    const auto function = reinterpret_cast<int32_t (*)(decltype(arguments)...)>(dlsym(library, name));
    if (!function) return CHECK(!name), 0;
    return function(arguments...);
  };
  const char *unset = "unset", *key = "dev_gpuLevel";
  CHECK(reinterpret_cast<const char*>(call("ovr_GetLocalPreferenceValueForKey", key, unset)) == unset);
  call("ovr_SetLocalPreferenceValueForKey", key, "2");
  CHECK(!dlsym(library, "ovr_NobodyKnowsThis"));

  uint32_t java[3]{}, init[9]{1, 1, 1, 21, 0, 0x10300}, mode[12]{2};
  CHECK(!call("vrapi_Initialize", init));
  const auto mobile = call("vrapi_EnterVrMode", mode);
  const auto chain = call("vrapi_CreateTextureSwapChain", 0, 4, 64, 64, 1, 1);
  CHECK(mobile && chain && mobile != chain);
  // A controller, two hands and a gamepad; what has no records here in between is left out.
  uint32_t device[2]{};
  std::vector<uint32_t> found;
  for (uint32_t i = 0; !call("vrapi_EnumerateInputDevices", mobile, i, device) && i < 9; ++i) found.insert(found.end(), {device[0], device[1]});
  CHECK((found == std::vector<uint32_t>{4, 1, 32, 3, 32, 4, 16, 7}));
  for (const uint32_t type : {32u, 16u}) {
    uint32_t about[5]{type, 3, 0, 0, 0xfeedface};
    CHECK(!call("vrapi_GetInputDeviceCapabilities", mobile, about) && about[2] == 0x100 + type && about[3] == 0x203 && about[4] == 0xfeedface);
  }
  struct { uint32_t type, none; double time; float pinch[4], pointer[7]; uint32_t status, end; } hand{32, 0, 0, {}, {}, 0, 0xfeedface};
  CHECK(!call("vrapi_GetCurrentInputState", mobile, 4u, &hand) && hand.time == 1.25 && hand.pinch[0] == 0.5f && hand.pinch[3] == 4 && hand.status == 0xabc && hand.end == 0xfeedface);
  struct { uint32_t type, none; double time; uint32_t buttons; float axes[6]; uint32_t end; } pad{16, 0, 0, 0, {}, 0xfeedface};
  CHECK(!call("vrapi_GetCurrentInputState", mobile, 7u, &pad) && pad.time == 1.25 && pad.buttons == 7 && pad.axes[0] == 0.125f && pad.axes[5] == 0.75f && pad.end == 0xfeedface);
  // The hands' functions under both names: the older ones take a device's number, 3 or 4, for a side, 1 or 2.
  struct { uint32_t version; double time; } pose{0xdf000001, 0};
  CHECK(!call("vrapi_GetHandPose", mobile, 3u, 2.5, &pose) && pose.time == 5.5);
  CHECK(!call("vrapi_HandGetPose", mobile, 4u, 2.5, &pose) && pose.time == 6.5);
  uint32_t part[2]{};
  const auto side = [&](const char* name, uint32_t which) { return part[1] = 0, call(name, mobile, which, part) ? 0 : part[1]; };
  CHECK(side("vrapi_GetHandSkeleton", 1) == 0x71 && side("vrapi_GetSkeletonForHand", 2) == 0x72 && side("vrapi_HandGetSkeleton", 3) == 0x71);
  CHECK(side("vrapi_GetHandMesh", 2) == 0x72 && side("vrapi_GetMeshForHand", 1) == 0x71 && side("vrapi_HandGetMesh", 4) == 0x72);
  // Curved layers of three kinds in one frame.
  static Curved layers[3];
  uint32_t list[3];
  for (int i = 0; i < 3; ++i) {
    layers[i].head.type = std::array{3, 10, 17}[i];
    for (auto& eye : layers[i].two) eye.chain = chain, eye.index = 1, eye.texture[15] = 9;
    list[i] = reinterpret_cast<uint32_t>(&layers[i]);
  }
  struct { uint32_t flags, interval; uint64_t number; double time; uint64_t fence; uint32_t count, layers; } frame{0, 1, 1, 0, 0, 3, reinterpret_cast<uint32_t>(list)};
  CHECK(!call("vrapi_SubmitFrame2", mobile, &frame) && call("vrapi_GetSystemStatusInt", java, 1) == 31017);
  // Who has left VR still gets poses that can be calculated with.
  struct Turned { float x, y, z, w, position[3]; };
  struct Tracked { uint32_t status, padding; Turned head; float motion[12], padding2; double time, ahead; float eyes[4][4][4]; };
  static_assert(sizeof(Tracked) == 360);
  const auto find = [&](const char* name) { return dlsym(library, name); };
  const auto eyes = reinterpret_cast<Tracked (*)(uint32_t, double)>(find("vrapi_GetPredictedTracking2"))(0, 1);
  CHECK(eyes.head.w == 1 && !eyes.head.x && !eyes.status && eyes.eyes[0][0][0] == 1 && eyes.eyes[3][3][3] == 1 && !eyes.eyes[1][0][1]);
  const auto space = reinterpret_cast<Turned (*)(uint32_t, int)>(find("vrapi_LocateTrackingSpace"))(0x7fffff, 1);  // a handle that is no more
  CHECK(space.w == 1 && !space.x && !space.position[1]);
  // The older frame, alone and behind one and two of the plug-in's records.
  static Old old;
  old.count = 2, old.number = 41;
  static uint32_t sky[500]{0x10000002, reinterpret_cast<uint32_t>(&old)}, plugin[500]{0x10000001, reinterpret_cast<uint32_t>(sky)};
  for (void* first : {static_cast<void*>(&old), static_cast<void*>(sky), static_cast<void*>(plugin)}) {
    call("vrapi_SubmitFrame", mobile, static_cast<void*>(nullptr));
    CHECK(call("vrapi_GetSystemStatusInt", java, 1) == -1);
    call("vrapi_SubmitFrame", mobile, first);
    CHECK(call("vrapi_GetSystemStatusInt", java, 1) == 412);
  }
}

// Meta's plug-in for Unity asks this with a record that it never cleared: its pointer to further ones leads nowhere.
void uncleared() {
  auto* const library = dlopen("libopenxr_loader.so", RTLD_NOW);
  const auto ask = library ? reinterpret_cast<int32_t (*)(uint64_t, uint64_t, int32_t, void*)>(dlsym(library, "xrGetViewConfigurationProperties")) : nullptr;
  CHECK(ask);
  if (ask) for (const uint32_t next : {0u, 0xcccccccc, 0x40u, 0xfffffffcu}) {
    uint32_t out[5]{0x12345678, next, 0, 0, 0xfeedface};
    CHECK(!ask(1, 0x500000001, 2, out) && out[1] == next && out[2] == 2 && out[3] == 1 && out[4] == 0xfeedface);
  }
}

// Unity calls functions of OpenGL ES 3.2 by their plain names, also where the driver has them from extensions alone.
void extensions_of_old() {
  auto* const library = dlopen("libGLESv2.so", RTLD_NOW);
  const auto wrong = library ? reinterpret_cast<uint32_t (*)()>(dlsym(library, "glGetError")) : nullptr;
  const auto number = library ? reinterpret_cast<void (*)(uint32_t, int32_t*)>(dlsym(library, "glGetIntegerv")) : nullptr;
  const auto buffer = library ? reinterpret_cast<void (*)(uint32_t, uint32_t, uint32_t)>(dlsym(library, "glTexBuffer")) : nullptr;
  const auto copy = library ? reinterpret_cast<void (*)(uint32_t, uint32_t, int, int, int, int, uint32_t, uint32_t, int, int, int, int, int, int, int)>(dlsym(library, "glCopyImageSubData")) : nullptr;
  const auto barrier = library ? reinterpret_cast<void (*)()>(dlsym(library, "glBlendBarrier")) : nullptr;
  CHECK(wrong && number && buffer && copy && barrier);
  if (!barrier) return;
  int32_t is = 0;
  buffer(0x8c2a, 0x8236, 9);  // GL_TEXTURE_BUFFER, GL_R32UI
  number(0x8c2a, &is);
  CHECK(!wrong() && is == 9);
  copy(4, 0x0de1, 0, 1, 2, 0, 5, 0x0de1, 0, 3, 4, 0, 10, 20, 1);
  number(0x8c2a, &is);
  CHECK(!wrong() && is == 4531);
  barrier();  // no extension here has this one
  CHECK(wrong() == 0x502);
}

// Google's frame pacing, which is in Unity, waits for the display's pictures and asks how many it shows. The one here
// (device.cpp) shows 72 a second and then 90.
struct Display {
  AChoreographer* choreographer;
  int64_t rates[4], shown[4];
  long narrow;
  int told, pictures;
};
int64_t monotonic() {
  timespec now{};
  clock_gettime(CLOCK_MONOTONIC, &now);
  return now.tv_sec * 1000000000ll + now.tv_nsec;
}
void* paced(void* p) {
  auto& d = *static_cast<Display*>(p);
  CHECK(!AChoreographer_getInstance());  // it needs a looper
  ALooper_prepare(0);
  d.choreographer = AChoreographer_getInstance();
  CHECK(d.choreographer && d.choreographer == AChoreographer_getInstance());
  if (!d.choreographer) return nullptr;
  AChoreographer_registerRefreshRateCallback(d.choreographer, [](int64_t period, void* q) {
    auto& e = *static_cast<Display*>(q);
    if (e.told < 4) e.rates[e.told++] = period;
  }, p);
  static const AChoreographer_frameCallback64 next = [](int64_t at, void* q) {
    auto& e = *static_cast<Display*>(q);
    const int64_t ago = monotonic() - at;
    CHECK(ago > -50000000 && ago < 200000000);
    e.shown[e.pictures] = at;
    if (++e.pictures < 4) AChoreographer_postFrameCallback64(e.choreographer, next, q);
  };
  AChoreographer_postFrameCallback64(d.choreographer, next, p);
  const auto post = reinterpret_cast<void (*)(AChoreographer*, void (*)(long, void*), void*)>(dlsym(dlopen("libandroid.so", RTLD_NOW), "AChoreographer_postFrameCallback"));
  CHECK(post);
  if (post) post(d.choreographer, [](long at, void* q) { static_cast<Display*>(q)->narrow = at; }, p);
  for (const int64_t start = monotonic(); (d.told < 2 || d.pictures < 4 || !d.narrow) && monotonic() - start < 3000000000ll;) ALooper_pollOnce(50, nullptr, nullptr, nullptr);
  return nullptr;
}
void choreographer() {
  Display d{};
  pthread_t thread;
  const auto start = monotonic();
  CHECK(!pthread_create(&thread, nullptr, paced, &d) && !pthread_join(thread, nullptr));
  CHECK(d.told == 2 && d.rates[0] == 13888889 && d.rates[1] == 11111111);
  CHECK(d.pictures == 4 && d.shown[1] > d.shown[0] && d.shown[2] > d.shown[1] && d.shown[3] > d.shown[2]);
  CHECK(static_cast<uint32_t>(d.narrow) - static_cast<uint32_t>(start) < 3000000000u);  // the lower half of such a time
}

// When a frame was drawn and shown: phones announce it, and Unity 2020 asks. The answers are tests/device.cpp's.
void frame_times() {
  auto* const library = dlopen("libEGL.so", RTLD_NOW);
  CHECK(library);
  const auto get = [&](const char* name, auto* type) { return reinterpret_cast<decltype(type)>(dlsym(library, name)); };
  const auto display = get("eglGetDisplay", static_cast<EGLDisplay (*)(void*)>(nullptr))(nullptr);
  const auto surface = get("eglCreatePbufferSurface", static_cast<EGLSurface (*)(EGLDisplay, void*, void*)>(nullptr))(display, nullptr, nullptr);
  const auto text = get("eglQueryString", static_cast<const char* (*)(EGLDisplay, EGLint)>(nullptr));
  CHECK(!strcmp(text(display, EGL_EXTENSIONS), "EGL_KHR_image EGL_ANDROID_get_frame_timestamps ") && !strcmp(text(display, EGL_VERSION), "1.5"));
  // As Meta's sample code looks for a configuration: no depth, whatever the driver has.
  EGLConfig all[8]{}, plain = nullptr;
  EGLint count = 0, plain_ones = 0;
  const auto attribute = get("eglGetConfigAttrib", static_cast<EGLBoolean (*)(EGLDisplay, EGLConfig, EGLint, EGLint*)>(nullptr));
  CHECK(get("eglGetConfigs", static_cast<EGLBoolean (*)(EGLDisplay, EGLConfig*, EGLint, EGLint*)>(nullptr))(display, all, 8, &count) && count == 4);
  for (EGLint i = 0; i < count; ++i) {
    EGLint depth = 1, stencil = 1, samples = 1;
    CHECK(attribute(display, all[i], EGL_DEPTH_SIZE, &depth) && attribute(display, all[i], EGL_STENCIL_SIZE, &stencil) && attribute(display, all[i], EGL_SAMPLES, &samples));
    if (!depth && !stencil && !samples) plain = all[i], ++plain_ones;
  }
  CHECK(plain && plain == all[2] && plain_ones == 1);
  const auto address = get("eglGetProcAddress", static_cast<void* (*)(const char*)>(nullptr));
  const auto supported = reinterpret_cast<PFNEGLGETFRAMETIMESTAMPSUPPORTEDANDROIDPROC>(address("eglGetFrameTimestampSupportedANDROID"));
  const auto next = reinterpret_cast<PFNEGLGETNEXTFRAMEIDANDROIDPROC>(address("eglGetNextFrameIdANDROID"));
  const auto times = reinterpret_cast<PFNEGLGETFRAMETIMESTAMPSANDROIDPROC>(address("eglGetFrameTimestampsANDROID"));
  CHECK(supported && next && times && address("eglSwapBuffersWithDamageKHR") && address("eglCreateSync"));
  if (!supported || !next || !times) return;
  CHECK(supported(display, surface, EGL_RENDERING_COMPLETE_TIME_ANDROID) && !supported(display, surface, EGL_DEQUEUE_READY_TIME_ANDROID));
  EGLuint64KHR frame = 0;
  CHECK(next(display, surface, &frame) && frame == 0x500000007);
  const EGLint names[]{EGL_RENDERING_COMPLETE_TIME_ANDROID, EGL_DISPLAY_PRESENT_TIME_ANDROID};
  EGLnsecsANDROID out[3]{0, 0, 9};
  CHECK(times(display, surface, frame, 2, names, out) && out[0] == EGLnsecsANDROID(frame * 1000) + names[0] &&
        out[1] == EGLnsecsANDROID(frame * 1000) + names[1] && out[2] == 9);
  const auto error = get("eglGetError", static_cast<EGLint (*)()>(nullptr));
  CHECK(!supported(surface, surface, EGL_RENDERING_COMPLETE_TIME_ANDROID) && error() == EGL_BAD_DISPLAY && error() == EGL_SUCCESS);
}

// A second of sound, told apart, taken apart and unpacked as Unity does it with a video's.
std::vector<int16_t> g_sound;
std::string wave() {
  constexpr uint32_t rate = 22050;
  g_sound.resize(rate);
  for (size_t i = 0; i < g_sound.size(); ++i) g_sound[i] = static_cast<int16_t>(i * 37 % 20011 - 10000);
  const uint32_t bytes = g_sound.size() * 2;
  std::string out = "RIFF";
  const auto word = [&](uint32_t value, int size) { out.append(reinterpret_cast<const char*>(&value), size); };
  word(36 + bytes, 4), out += "WAVEfmt ", word(16, 4), word(1, 2), word(1, 2), word(rate, 4), word(rate * 2, 4), word(2, 2), word(16, 2);
  out += "data", word(bytes, 4), out.append(reinterpret_cast<const char*>(g_sound.data()), bytes);
  return out;
}
void play(AMediaExtractor* from) {
  CHECK(AMediaExtractor_getTrackCount(from) == 1);
  auto* format = AMediaExtractor_getTrackFormat(from, 0);
  const char* type = nullptr;
  int32_t rate = 0;
  int64_t length = 0;
  CHECK(format && AMediaFormat_getString(format, AMEDIAFORMAT_KEY_MIME, &type) && !strcmp(type, "audio/raw"));
  CHECK(AMediaFormat_getInt32(format, AMEDIAFORMAT_KEY_SAMPLE_RATE, &rate) && rate == 22050);
  CHECK(AMediaFormat_getInt64(format, AMEDIAFORMAT_KEY_DURATION, &length) && length > 990000 && length < 1010000);
  CHECK(!AMediaExtractor_selectTrack(from, 0));
  auto* codec = AMediaCodec_createDecoderByType("audio/raw");
  CHECK(codec && !AMediaCodec_configure(codec, format, nullptr, nullptr, 0) && !AMediaCodec_start(codec));
  std::string got;
  bool sent = false, done = false;
  for (int tries = 0; codec && !done && tries < 2000; ++tries) {
    if (!sent)
      if (const auto index = AMediaCodec_dequeueInputBuffer(codec, 5000); index >= 0) {
        size_t room = 0;
        auto* into = AMediaCodec_getInputBuffer(codec, index, &room);
        const auto size = into ? AMediaExtractor_readSampleData(from, into, room) : -1;
        sent = size < 0;
        CHECK(!AMediaCodec_queueInputBuffer(codec, index, 0, sent ? 0 : size, sent ? 0 : AMediaExtractor_getSampleTime(from), sent ? AMEDIACODEC_BUFFER_FLAG_END_OF_STREAM : 0));
        AMediaExtractor_advance(from);
      }
    AMediaCodecBufferInfo info{};
    if (const auto index = AMediaCodec_dequeueOutputBuffer(codec, &info, 5000); index >= 0) {
      size_t room = 0;
      if (const auto* out = AMediaCodec_getOutputBuffer(codec, index, &room); out && info.size > 0) got.append(reinterpret_cast<const char*>(out) + info.offset, info.size);
      done = info.flags & AMEDIACODEC_BUFFER_FLAG_END_OF_STREAM;
      AMediaCodec_releaseOutputBuffer(codec, index, false);
    }
  }
  CHECK(done && got.size() == g_sound.size() * 2 && !memcmp(got.data(), g_sound.data(), std::min(got.size(), g_sound.size() * 2)));
  if (codec) AMediaCodec_stop(codec), AMediaCodec_delete(codec);
  if (format) AMediaFormat_delete(format);
}
void media(const std::string& home) {
  auto* format = AMediaFormat_new();
  AMediaFormat_setInt64(format, "long", 5000000000), AMediaFormat_setFloat(format, "part", 0.75f), AMediaFormat_setString(format, "text", "words");
  AMediaFormat_setBuffer(format, "bytes", "\1\2\3", 3);
  int64_t whole = 0;
  float part = 0;
  const char* text = nullptr;
  void* bytes = nullptr;
  size_t size = 0;
  CHECK(AMediaFormat_getInt64(format, "long", &whole) && whole == 5000000000 && AMediaFormat_getFloat(format, "part", &part) && part == 0.75f);
  CHECK(AMediaFormat_getString(format, "text", &text) && !strcmp(text, "words") && !AMediaFormat_getString(format, "none", &text));
  CHECK(AMediaFormat_getBuffer(format, "bytes", &bytes, &size) && size == 3 && !memcmp(bytes, "\1\2\3", 3) && strstr(AMediaFormat_toString(format), "words"));
  CHECK(!AMediaFormat_delete(format) && !AMediaCodec_createEncoderByType("audio/mp4a-latm"));

  const auto path = home + "/sound.wav", sound = "before" + wave();
  int file = open(path.c_str(), O_CREAT | O_WRONLY | O_TRUNC, 0600);
  CHECK(write(file, sound.data(), sound.size()) == ssize_t(sound.size()) && !close(file));
  file = open(path.c_str(), O_RDONLY);
  auto* from = AMediaExtractor_new();
  CHECK(from && !AMediaExtractor_setDataSourceFd(from, file, 6, sound.size() - 6));
  close(file);
  play(from);
  CHECK(!AMediaExtractor_delete(from));
  unlink(path.c_str());

  static const std::string* reads = nullptr;
  reads = &sound;
  auto* source = AMediaDataSource_new();
  AMediaDataSource_setUserdata(source, const_cast<char*>("mine"));
  AMediaDataSource_setGetSize(source, [](void* user) { return strcmp(static_cast<char*>(user), "mine") ? -1 : ssize_t(reads->size() - 6); });
  AMediaDataSource_setReadAt(source, [](void*, off64_t at, void* out, size_t size) {
    if (at + 6 >= off64_t(reads->size())) return ssize_t(-1);
    size = std::min(size, size_t(reads->size() - 6 - at));
    memcpy(out, reads->data() + 6 + at, size);
    return ssize_t(size);
  });
  from = AMediaExtractor_new();
  CHECK(!AMediaExtractor_setDataSourceCustom(from, source));
  play(from);
  AMediaExtractor_delete(from), AMediaDataSource_delete(source);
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
  SAY("odd names"), names(home);
  SAY("a shared file"), shared_file(home);
  SAY("a file of its own functions"), own_file();
  SAY("media"), media(home);
  if (activity->env) SAY("references"), references(activity->env);
  else SAY("headset"), headset(), SAY("uncleared"), uncleared(), SAY("extensions of old"), extensions_of_old(), SAY("choreographer"), choreographer(), SAY("frame times"), frame_times();  // start.cpp's
  SAY("%d checks held, %d did not", g_right, g_wrong);
}
