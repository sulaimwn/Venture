#include <atomic>
#include <doctest/doctest.h>
#include "a32_test_memory.h"
#include "core/guest_call32.h"
#include "core/wait.h"
#include "core/thread.h"
#include "cpu/a32_backend.h"
#include "cpu/state.h"
#include "cpu/stubs.h"
#include "platform/memory.h"
#include <dynarmic/interface/profiling.h>
#include <algorithm>
#include <thread>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <bit>
#include <vector>

using namespace venture;
namespace {
constexpr std::uint32_t svc = 0xef000000 | kSvcReturnToHost;
constexpr GuestAddr data = test::A32Memory::base + 0x8000;
// Reserve filler code outside the small fixture. The registration callback
// measures actual emitted bytes, so this test cannot silently miss cache growth
// if the emitter's block size or initial commitment changes.
constexpr GuestAddr filler_base = test::A32Memory::base + test::A32Memory::size;
constexpr std::uint64_t filler_size = 16 * 1024 * 1024 + 4096;
struct FillerCode {
  FillerCode() {
    const auto mapped = AddressSpace::get().map(filler_base, filler_size,
        kProtRead | kProtWrite | kProtExec, kMapPrivate | kMapAnonymous | kMapFixedNoReplace,
        nullptr, 0, "[A32 cache growth fixture]");
    if (mapped != static_cast<std::int64_t>(filler_base))
      throw std::runtime_error("cannot map A32 cache growth code");
  }
  ~FillerCode() { AddressSpace::get().unmap(filler_base, filler_size); }
};
struct TranslationSpan {
  inline static thread_local TranslationSpan* current = nullptr;
  std::uintptr_t begin = UINTPTR_MAX, end = 0;
  unsigned blocks = 0;
  static void emitted(const void* first, const void* last, std::string_view) {
    if (!current) return;
    current->begin = std::min(current->begin, reinterpret_cast<std::uintptr_t>(first));
    current->end = std::max(current->end, reinterpret_cast<std::uintptr_t>(last));
    ++current->blocks;
  }
  TranslationSpan() { current = this; Dynarmic::SetCodeRegistrationCallback(emitted); }
  ~TranslationSpan() { Dynarmic::SetCodeRegistrationCallback(nullptr); current = nullptr; }
  std::size_t size() const { return end > begin ? end - begin : 0; }
};
GuestAddr stub(test::A32Memory& m, unsigned offset, GuestStub kind, std::uint32_t id = 0) {
  auto code = guest_stub(GuestIsa::a32, kind, id);
  std::memcpy(g2h(m.base + offset), code.words.data(), code.count * 4);
  return m.base + offset;
}
}
TEST_CASE("A32 ARM and Thumb execution, interworking and full state") {
  test::A32Memory m;
  auto backend = make_a32_backend({4, m.query}); auto cpu = backend->create_cpu();
  auto arm = m.arm(0, {0xe0800001, svc}); // add r0,r0,r1
  cpu->set_x(0, 40); cpu->set_x(1, 2); cpu->set_pc(arm);
  CHECK(cpu->run() == CpuExit::Svc); CHECK(cpu->x(0) == 42); CHECK(cpu->svc_immediate() == kSvcReturnToHost);
  auto thumb = m.thumb(0x100, {0x3001, 0x4770}); // adds r0,#1; bx lr
  auto caller = m.arm(0x200, {0xe12fff33, svc}); // blx r3
  cpu->set_x(0, 41); cpu->set_x(3, thumb); cpu->set_pc(caller);
  CHECK(cpu->run() == CpuExit::Svc); CHECK(cpu->x(0) == 42); CHECK((cpu->pstate() & 0x20) == 0);
  cpu->set_pc(thumb); CHECK(cpu->pc() == (thumb & ~1ull)); CHECK((cpu->pstate() & 0x20) != 0);
  CHECK_THROWS_AS(cpu->x(16), std::out_of_range); CHECK_THROWS_AS(cpu->set_x(30, 1), std::out_of_range);
  CHECK_THROWS_AS(cpu->set_pc(1ull << 32), std::overflow_error);
  for (int i = 0; i < 15; ++i) cpu->set_x(i, i * 17);
  for (int i = 0; i < 32; ++i) cpu->set_v(i, {0x1234567800000000ull + i, 0});
  cpu->set_pstate(0xa4008c30); // flags, Thumb and split IT bits.
  cpu->set_fpcr(0xa140009f); cpu->set_tpidrro(0x12345000); cpu->set_tpidr(0x56789000);
  CpuState32 saved(*cpu);
  cpu->set_pc(arm); cpu->set_fpcr(0); cpu->set_tpidr(0); cpu->set_tpidrro(0);
  for (int i = 0; i < 15; ++i) cpu->set_x(i, 0);
  for (int i = 0; i < 32; ++i) cpu->set_v(i, {});
  saved.restore(*cpu); CpuState32 restored(*cpu);
  CHECK(restored.r == saved.r); CHECK(restored.d == saved.d); CHECK(restored.cpsr == saved.cpsr);
  CHECK(restored.fpscr == saved.fpscr); CHECK(restored.tpidruro == saved.tpidruro); CHECK(restored.tpidrurw == saved.tpidrurw);
}
namespace {
struct A32AccessRace {
    inline static GuestAddr target;
    inline static std::uint32_t trigger;
    inline static bool armed, readonly;
    static bool query(GuestAddr p, std::uint64_t n, std::uint32_t prot) noexcept {
      const bool allowed = test::A32Memory::query(p, n, prot);
      if (allowed && armed && p == target && prot == trigger) {
        armed = false;
        bool changed = false;
        std::thread mutation([p, &changed] {
          changed = readonly ? platform::protect(align_down(p, 4096), 4096, kProtRead)
                             : platform::decommit(align_down(p, 4096), 4096);
        });
        mutation.join(); // deterministic: the old query succeeded, the access cannot
        CHECK(changed);
      }
      return allowed;
    }
  };

}
TEST_CASE("A32 precise read, write, execute faults and undefined instruction") {
  test::A32Memory m; auto backend = make_a32_backend({2, m.query}); auto cpu = backend->create_cpu();
  auto load = m.arm(0, {0xe3a0102a, 0xe5902000, 0xe2811001, svc});
  cpu->set_pc(load); cpu->set_x(0, 0); cpu->set_x(2, 0x1234);
  CHECK(cpu->run() == CpuExit::MemoryFault); CHECK(cpu->fault().address == 0);
  CHECK(cpu->pc() == load + 4); CHECK(cpu->x(1) == 42); CHECK(cpu->x(2) == 0x1234);
  auto write = m.arm(0x100, {0xe5801000, svc});
  m.protect(8, kProtRead); cpu->set_pc(write); cpu->set_x(0, data); cpu->set_x(1, 99);
  CHECK(cpu->run() == CpuExit::MemoryFault); CHECK(cpu->fault().write); CHECK(cpu->pc() == write);
  CHECK(*g2h<std::uint32_t>(data) == 0);
  cpu->set_pc(data); CHECK(cpu->run() == CpuExit::MemoryFault); CHECK(cpu->fault().execute);
  auto undef = m.arm(0x200, {0xe7f000f0, svc}); cpu->set_pc(undef);
  CHECK(cpu->run() == CpuExit::UndefinedInstruction); CHECK(cpu->pc() == undef);
}
TEST_CASE("A32 ARM and Thumb VFPv3 D32 and NEON") {
  test::A32Memory m; auto backend = make_a32_backend({2, m.query}); auto cpu = backend->create_cpu();
  auto ret = stub(m, 0x200, GuestStub::return_to_host);
  auto arm = m.arm(0, {0xf2000840, 0xee7efbad, 0xe12fff1e});
  auto thumb = m.thumb(0x100, {0xef00, 0x0840, 0xee7e, 0xfbad, 0x4770});
  for (auto p : {arm, thumb}) {
    cpu->set_v(0, {0x0101010101010101, 0}); cpu->set_v(1, {0x0202020202020202, 0});
    cpu->set_v(30, {std::bit_cast<std::uint64_t>(1.5), 0});
    cpu->set_v(29, {std::bit_cast<std::uint64_t>(2.25), 0});
    cpu->set_lr(ret); cpu->set_pc(p);
    CHECK(cpu->run() == CpuExit::Svc);
    CHECK(cpu->v(0).lo == 0x0202020202020202); CHECK(cpu->v(1).lo == 0x0404040404040404);
    CHECK(std::bit_cast<double>(cpu->v(31).lo) == 3.75);
  }
}
TEST_CASE("A32 LDREX STREX, kuser cmpxchg ABI and barrier") {
  test::A32Memory m; m.install_kuser();
  auto backend = make_a32_backend({4, m.query});
  // ldrex r2,[r0]; add r2,#1; strex r3,r2,[r0]; cmp r3,#0; bne retry;
  // subs r1,#1; bne retry; svc return
  auto increment = m.arm(0, {0xe1902f9f, 0xe2822001, 0xe1803f92, 0xe3530000,
                            0x1afffffa, 0xe2511001, 0x1afffff8, svc});
  std::array<std::thread, 2> workers;
  for (auto& worker : workers) worker = std::thread([&] {
    auto cpu = backend->create_cpu(); cpu->set_x(0, data); cpu->set_x(1, 10000); cpu->set_pc(increment);
    CHECK(cpu->run() == CpuExit::Svc);
  });
  for (auto& worker : workers) worker.join();
  CHECK(*g2h<std::uint32_t>(data) == 20000);
  auto cpu = backend->create_cpu(); auto ret = stub(m, 0x100, GuestStub::return_to_host);
  cpu->set_lr(ret); cpu->set_x(0, 20000); cpu->set_x(1, 42); cpu->set_x(2, data); cpu->set_pc(kKuserAddress + 0xfc0);
  CHECK(cpu->run() == CpuExit::Svc); CHECK(cpu->x(0) == 0); CHECK((cpu->pstate() & (1u << 29)) != 0);
  CHECK(*g2h<std::uint32_t>(data) == 42);
  cpu->set_x(0, 20000); cpu->set_pc(kKuserAddress + 0xfc0);
  CHECK(cpu->run() == CpuExit::Svc); CHECK(cpu->x(0) != 0); CHECK((cpu->pstate() & (1u << 29)) == 0);
  CHECK(*g2h<std::uint32_t>(data) == 42);
  cpu->set_pc(kKuserAddress + 0xfa0); CHECK(cpu->run() == CpuExit::Svc);
  // A DMB must preserve every guest flag, including flags consumed in-block.
  auto flags = m.arm(0x200, {0xe3500000, 0xf57ff05b, 0x03a01007, 0x13a01009, svc});
  for (unsigned value : {0u, 1u}) {
    cpu->set_x(0, value); cpu->set_pc(flags); CHECK(cpu->run() == CpuExit::Svc);
    CHECK(cpu->x(1) == (value == 0 ? 7 : 9));
    CHECK((cpu->pstate() & 0xf0000000u) == (value == 0 ? 0x60000000u : 0x20000000u));
  }
  cpu->set_tpidrro(0x34567000); cpu->set_pc(kKuserAddress + 0xfe0);
  CHECK(cpu->run() == CpuExit::Svc); CHECK(cpu->x(0) == 0x34567000);
  CHECK(*g2h<std::uint32_t>(kKuserAddress + 0xffc) == 3);
}
TEST_CASE("A32 STREX fails after another CPU changed the word and put its value back") {
  test::A32Memory m; m.install_kuser();
  auto backend = make_a32_backend({4, m.query});
  // A free list of four nodes {next, uses} without a counter in its head, as
  // LDREX and STREX allow. Each turn pops a node, uses it and pushes it back.
  auto turns = m.arm(0, {0xe1902f9f, 0xe3520000, 0x0afffffc,              // pop: ldrex r2,[r0]; empty: again
                         0xe5923000, 0xe1804f93, 0xe3540000, 0x1afffff8,  // ldr r3,[r2]; strex r4,r3,[r0]; bne pop
                         0xf57ff05b, 0xe5926004, 0xe2866001, 0xe5826004,  // dmb; ++r2->uses, which only the owner does
                         0xe1905f9f, 0xe5825000, 0xf57ff05b, 0xe1804f92,  // push: ldrex r5,[r0]; str r5,[r2]; dmb; strex
                         0xe3540000, 0x1afffff9, 0xe2511001, 0x1affffec, svc});
  constexpr unsigned nodes = 4, workers = 4, count = 1000000;
  auto* words = g2h<std::uint32_t>(data);
  const auto node = [](unsigned i) { return static_cast<std::uint32_t>(data + 64 + i * 64); };
  words[0] = node(0);
  for (unsigned i = 0; i < nodes; ++i) {
    g2h<std::uint32_t>(node(i))[0] = i + 1 < nodes ? node(i + 1) : 0;
    g2h<std::uint32_t>(node(i))[1] = 0;
  }
  std::array<std::thread, workers> threads;
  std::atomic<unsigned> waiting{workers};
  for (auto& thread : threads) thread = std::thread([&] {
    auto cpu = backend->create_cpu(); cpu->set_x(0, data); cpu->set_x(1, count); cpu->set_pc(turns);
    --waiting;
    while (waiting) std::this_thread::yield();  // together: creating a CPU takes longer than a short run
    CHECK(cpu->run() == CpuExit::Svc);
  });
  for (auto& thread : threads) thread.join();
  unsigned listed = 0, uses = 0;
  for (auto at = words[0]; at && listed <= nodes; at = g2h<std::uint32_t>(at)[0]) ++listed;
  for (unsigned i = 0; i < nodes; ++i) uses += g2h<std::uint32_t>(node(i))[1];
  CHECK(listed == nodes);
  CHECK(uses == workers * count);
}
TEST_CASE("A32 invalidation replaces every ARM and Thumb block in a range") {
  test::A32Memory m; auto backend = make_a32_backend({1, m.query}); auto cpu = backend->create_cpu();
  std::vector<GuestAddr> entries;
  for (unsigned i = 0; i < 6; ++i) {
    entries.push_back(m.arm(i * 32, {0xe3a00007, svc}));
    entries.push_back(m.thumb(0x200 + i * 32, {0x2007, 0x4770}));
  }
  auto outside = m.arm(0x2000, {0xe3a00007, svc});
  auto ret = stub(m, 0x3000, GuestStub::return_to_host);
  auto run = [&](GuestAddr p, unsigned expected) {
    cpu->set_lr(ret); cpu->set_pc(p);
    REQUIRE(cpu->run() == CpuExit::Svc); CHECK(cpu->x(0) == expected);
  };
  for (auto p : entries) run(p, 7);
  run(outside, 7);
  for (auto p : entries) {
    if (p & 1) *g2h<std::uint16_t>(p & ~1ull) = 0x2009;
    else *g2h<std::uint32_t>(p) = 0xe3a00009;
  }
  *g2h<std::uint32_t>(outside) = 0xe3a00009;
  backend->invalidate(m.base, 4096);
  for (auto p : entries) run(p, 9);
  run(outside, 7); // Blocks outside the range keep their cached translation.
  backend->invalidate(outside, 4);
  run(outside, 9);
  // Insert a wider block after several overlapping suffix blocks. ICL must
  // index every covered byte as well as handle broad retirement queries.
  std::array<std::uint32_t, 16> wide;
  wide.fill(0xe1a00000); wide[14] = 0xe3a00007; wide[15] = svc;
  auto start = m.base + 0x500;
  std::memcpy(g2h(start), wide.data(), sizeof(wide));
  for (unsigned i = 1; i <= 6; ++i) run(start + i * 4, 7);
  run(start, 7);
  *g2h<std::uint32_t>(start + 56) = 0xe3a00009;
  backend->invalidate(start, 4);
  run(start, 9);
  for (unsigned i = 1; i <= 6; ++i) run(start + i * 4, 7);
  backend->invalidate(start + 56, 4);
  for (unsigned i = 1; i <= 6; ++i) run(start + i * 4, 9);
}
// What the arm64 backend's code caches hold; the x86-64 one does not count.
#if defined(__aarch64__) || defined(_M_ARM64)
constexpr bool counted = true;
#else
constexpr bool counted = false;
#endif
TEST_CASE("A32 threads in endless loops do not hold up new code elsewhere") {
  // A loop that never ends by itself: each invalidation has to stop it, also
  // one that comes while the thread is on its way back from the one before.
  test::A32Memory m;
  auto backend = make_a32_backend({8, m.query});
  const GuestAddr loops[]{m.arm(0x100, {0xe3500000,          // cmp r0,#0
                                        0x0afffffd, svc}),   // beq the line before
                          m.thumb(0x200, {0xe7fe}),          // b .
                          m.arm(0x300, {0xe3500000, 0x0afffffd, svc})};
  const auto elsewhere = m.arm(0x4000, {svc});
  std::atomic<int> running = 0;
  std::atomic<bool> stop = false;
  std::array<std::atomic<Cpu*>, 3> cpus{};
  std::vector<std::thread> threads;
  for (int i = 0; i < 3; ++i)
    threads.emplace_back([&, i] {
      auto cpu = backend->create_cpu();
      cpu->set_pc(loops[i]);
      cpus[i] = cpu.get();
      ++running;
      while (!stop) cpu->run();
      while (cpus[i]) std::this_thread::yield();  // the test still asks it to stop
    });
  while (running < 3) std::this_thread::yield();
  std::atomic<int> done = 0;
  std::thread invalidator([&] {
    for (; done < 20000; ++done) backend->invalidate(elsewhere, 4);
  });
  int before = -1;
  for (int now = 0; now < 20000 && now != before; now = done) before = now, std::this_thread::sleep_for(std::chrono::seconds(1));
  CHECK(done.load() == 20000);
  stop = true;
  for (auto& cpu : cpus) cpu.load()->request_halt(), cpu = nullptr;
  invalidator.join();
  for (auto& thread : threads) thread.join();
}

TEST_CASE("A32 blocks keep short records, whose number falls with the code cache") {
  // 32-bit Unreal games compile hundreds of thousands of blocks on forty
  // threads: with kilobytes of records for each, Android ended them.
  FillerCode filler;
  constexpr unsigned count = 4000;
  auto* words = g2h<std::uint32_t>(filler_base);
  for (unsigned i = 0; i < count; ++i) {
    *words++ = 0xe5942000;  // ldr r2,[r4]
    *words++ = 0xe0800002;  // add r0,r0,r2
    *words++ = 0xeaffffff;  // b to the next instruction
  }
  *words = svc;
  test::A32Memory m;
  const auto query = [](GuestAddr p, std::uint64_t n, std::uint32_t prot) noexcept {
    return test::A32Memory::query(p, n, prot) || (p >= filler_base && p + n <= filler_base + filler_size && !(prot & ~(kProtRead | kProtExec)));
  };
  *g2h<std::uint32_t>(data) = 3;
  const auto before = Dynarmic::GetCacheTotals();
  {
    auto backend = make_a32_backend({1, query}); auto cpu = backend->create_cpu();
    for (int again = 0; again < 2; ++again) {
      cpu->set_x(0, 0); cpu->set_x(4, data); cpu->set_pc(filler_base);
      REQUIRE(cpu->run() == CpuExit::Svc);
      CHECK(cpu->x(0) == 3 * count);
    }
    const auto held = Dynarmic::GetCacheTotals();
    const auto records = (held.records - before.records) / count, code = (held.code - before.code) / count;
    MESSAGE(records, " bytes of records and ", code, " of code for a block");
    CHECK(held.records - before.records < 400 * count);
    CHECK(held.dropped == before.dropped);
    if (counted) CHECK(held.records > before.records);
  }
  const auto after = Dynarmic::GetCacheTotals();
  CHECK(after.records == before.records);
  CHECK(after.code == before.code);
}
TEST_CASE("A32 a block that changes again and again is linked anew, and the code cache does not fill with its past") {
  test::A32Memory m; auto backend = make_a32_backend({1, m.query}); auto cpu = backend->create_cpu();
  constexpr unsigned loads = 48, rounds = 4000;
  std::vector<std::uint32_t> code;
  const auto next = [&] { code.push_back(0xeaffffff); };
  code.push_back(0xe2800001); next();                                                       // add r0,r0,#1
  const auto changed = code.size();
  code.push_back(0xe3a01000);                                                               // mov r1,#0, then #1, #2...
  for (unsigned i = 0; i < loads; ++i) code.push_back(0xe5942000 | (i * 4)), code.push_back(0xe0800002);  // ldr r2,[r4,#4*i]; add r0,r0,r2
  next();
  code.push_back(0xe0800001);                                                               // add r0,r0,r1
  code.push_back(0xe2533001); code.push_back(0x1a000000 | ((0u - unsigned(code.size()) - 2) & 0xffffff));  // subs r3,r3,#1; bne to the start
  code.push_back(svc);
  std::memcpy(g2h(m.base), code.data(), code.size() * 4);
  for (unsigned i = 0; i < loads; ++i) g2h<std::uint32_t>(data)[i] = i;
  constexpr unsigned sum = loads * (loads - 1) / 2;
  const auto before = Dynarmic::GetCacheTotals();
  std::uint64_t most = 0;
  unsigned wrong = 0;
  for (unsigned i = 0; i < rounds; ++i) {
    g2h<std::uint32_t>(m.base)[changed] = 0xe3a01000 | (i & 0xff);
    backend->invalidate(m.base + changed * 4, 4);
    cpu->set_x(0, 0); cpu->set_x(3, 3); cpu->set_x(4, data); cpu->set_pc(m.base);
    REQUIRE(cpu->run() == CpuExit::Svc);
    wrong += cpu->x(0) != 3 * (1 + sum + (i & 0xff));
    most = std::max(most, Dynarmic::GetCacheTotals().code - before.code);
  }
  CHECK(wrong == 0);
  const auto kilobytes = most >> 10;
  MESSAGE("at most ", kilobytes, " KiB of code");
  CHECK(most < (18u << 20));
  if (counted) CHECK(Dynarmic::GetCacheTotals().dropped - before.dropped >= rounds - 1);
}
TEST_CASE("A32 an access that cannot be made directly costs its block one more compilation, not one each time") {
  test::A32Memory m; auto backend = make_a32_backend({1, m.query}); auto cpu = backend->create_cpu();
  const auto load = m.arm(0x600, {0xe5902000, 0xe5943000, svc});  // ldr r2,[r0]; ldr r3,[r4]
  const auto before = Dynarmic::GetCompileTotals();
  *g2h<std::uint32_t>(data) = 8;
  for (int i = 0; i < 50; ++i) {
    cpu->set_x(0, 0); cpu->set_x(4, data); cpu->set_pc(load);
    REQUIRE(cpu->run() == CpuExit::MemoryFault);
    CHECK(cpu->pc() == load);
    cpu->set_x(0, data); cpu->set_pc(load);
    REQUIRE(cpu->run() == CpuExit::Svc);
    CHECK(cpu->x(3) == 8);
  }
  CHECK(Dynarmic::GetCompileTotals().blocks - before.blocks <= 6);
}
TEST_CASE("A32 barrier interrupted by new code elsewhere goes on with the next instruction") {
  // Mono's locks are mcr p15 barriers, and another thread that compiles a
  // method halts every CPU. A CPU halted at the barrier must not start over at
  // the last computed branch target: each call runs both halves exactly once.
  test::A32Memory m; auto backend = make_a32_backend({2, m.query}); auto cpu = backend->create_cpu();
  auto arm = m.arm(0x300, {0xe2800001,   // add r0,r0,#1
                           0xee07cfba,   // mcr p15,0,r12,c7,c10,5
                           0xe2811001,   // add r1,r1,#1
                           0xe12fff1e}); // bx lr
  auto thumb = m.thumb(0x380, {0x3001,         // adds r0,#1
                               0xee07, 0xcfba, // mcr p15,0,r12,c7,c10,5
                               0x3101,         // adds r1,#1
                               0x4770});       // bx lr
  auto caller = m.arm(0x400, {0xe12fff33,   // blx r3
                              0xe2522001,   // subs r2,r2,#1
                              0x1afffffc,   // bne caller
                              svc});
  auto elsewhere = m.arm(0x4000, {svc});
  for (auto called : {arm, thumb}) {
    constexpr unsigned calls = 2'000'000;
    std::atomic<bool> done{false};
    std::thread compiler([&] {
      while (!done.load()) { backend->invalidate(elsewhere, 4); std::this_thread::yield(); }
    });
    cpu->set_x(0, 0); cpu->set_x(1, 0); cpu->set_x(2, calls); cpu->set_x(3, called);
    cpu->set_pstate(0x10); cpu->set_pc(caller);
    const auto exit = cpu->run();
    done.store(true); compiler.join();
    CHECK(exit == CpuExit::Svc);
    CHECK(cpu->x(0) == calls); CHECK(cpu->x(1) == calls);
  }
}
TEST_CASE("A32 VMSR FPSCR changes the rounding of the very next instructions") {
  test::A32Memory m; auto backend = make_a32_backend({2, m.query}); auto cpu = backend->create_cpu();
  auto block = m.arm(0x480, {0xeee10a10,   // vmsr fpscr,r0
                             0xee300a81,   // vadd.f32 s0,s1,s2
                             0xeee11a10,   // vmsr fpscr,r1
                             0xee701a81,   // vadd.f32 s3,s1,s2
                             svc});
  const auto run = [&](std::uint32_t first, std::uint32_t second) {
    cpu->set_fpcr(0); cpu->set_v(0, {std::uint64_t{std::bit_cast<std::uint32_t>(1.0f)} << 32, 0});
    cpu->set_v(1, {std::bit_cast<std::uint32_t>(0x1p-30f), 0});
    cpu->set_x(0, first); cpu->set_x(1, second); cpu->set_pstate(0x10); cpu->set_pc(block);
    REQUIRE(cpu->run() == CpuExit::Svc);
    return std::pair{std::bit_cast<float>(static_cast<std::uint32_t>(cpu->v(0).lo)), std::bit_cast<float>(static_cast<std::uint32_t>(cpu->v(1).lo >> 32))};
  };
  constexpr std::uint32_t nearest = 0, up = 1u << 22;
  const float above = std::bit_cast<float>(std::bit_cast<std::uint32_t>(1.0f) + 1);
  CHECK(run(nearest, up) == std::pair{1.0f, above});
  CHECK(run(up, nearest) == std::pair{above, 1.0f});
}
TEST_CASE("A32 fault keeps register, SP, VFP and flag writes made earlier in its block") {
  // Get/set elimination with precise aborts (see the A64 case): earlier writes survive.
  test::A32Memory m; auto backend = make_a32_backend({2, m.query}); auto cpu = backend->create_cpu();
  auto block = m.arm(0x300, {0xe3a0102a,   // mov r1,#42
                             0xee001a10,   // vmov s0,r1
                             0xe24dd010,   // sub sp,sp,#16
                             0xe351002a,   // cmp r1,#42 (Z,C)
                             0xe5902000,   // ldr r2,[r0]
                             0xe2811001,   // add r1,r1,#1
                             0xee001a10,   // vmov s0,r1
                             0xe28dd010,   // add sp,sp,#16
                             0xe3510064,   // cmp r1,#100 (N)
                             svc});
  cpu->set_x(13, 0x10000); cpu->set_pstate(0x10); cpu->set_v(0, {0x700000007ull, 0});
  cpu->set_x(0, 0); cpu->set_x(1, 0); cpu->set_x(2, 9); cpu->set_pc(block);
  REQUIRE(cpu->run() == CpuExit::MemoryFault);
  CHECK(cpu->pc() == block + 16); CHECK(cpu->fault().address == 0);
  CHECK(cpu->x(1) == 42); CHECK(cpu->x(2) == 9);
  CHECK(cpu->v(0).lo == 0x70000002aull);
  CHECK(cpu->sp() == 0x10000 - 16);
  CHECK((cpu->pstate() >> 28) == 0b0110);
  *g2h<std::uint32_t>(data) = 5;
  cpu->set_x(13, 0x10000); cpu->set_x(0, data); cpu->set_pc(block);
  REQUIRE(cpu->run() == CpuExit::Svc);
  CHECK(cpu->x(1) == 43); CHECK(cpu->x(2) == 5);
  CHECK(cpu->v(0).lo == 0x70000002bull);
  CHECK(cpu->sp() == 0x10000);
  CHECK((cpu->pstate() >> 28) == 0b1000);
}
