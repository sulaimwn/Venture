// SPDX-License-Identifier: GPL-3.0-or-later
// ARM32 code on this device through the JIT alone, with its timings:
// arithmetic, Thumb, exclusives, NEON, and the cost of leaving translated code.
#include <dynarmic/interface/A32/a32.h>
#include <dynarmic/interface/A32/config.h>
#include <dynarmic/interface/exclusive_monitor.h>

#include <array>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <vector>

namespace {
using namespace Dynarmic;
struct Callbacks final : A32::UserCallbacks {
  A32::Jit* jit = nullptr;
  std::vector<std::uint8_t> memory = std::vector<std::uint8_t>(1 << 16);
  std::uint64_t calls = 0;
  bool stop_on_call = true, failed = false;

  template <class T>
  T read(A32::VAddr at) {
    T out{};
    if (at + sizeof(T) <= memory.size()) std::memcpy(&out, &memory[at], sizeof(T));
    else failed = true;
    return out;
  }
  template <class T>
  void write(A32::VAddr at, T value) {
    if (at + sizeof(T) <= memory.size()) std::memcpy(&memory[at], &value, sizeof(T));
    else failed = true;
  }
  std::optional<std::uint32_t> MemoryReadCode(A32::VAddr at) override { return read<std::uint32_t>(at); }
  std::uint64_t MemoryRead(A32::VAddr at, std::size_t size) override {
    std::uint64_t out = 0;
    if (at + size <= memory.size()) std::memcpy(&out, &memory[at], size);
    else failed = true;
    return out;
  }
  void MemoryWrite(A32::VAddr at, std::uint64_t value, std::size_t size) override {
    if (at + size <= memory.size()) std::memcpy(&memory[at], &value, size);
    else failed = true;
  }
  bool MemoryWriteExclusive32(A32::VAddr at, std::uint32_t v, std::uint32_t expected) override {
    if (read<std::uint32_t>(at) != expected) return false;
    write(at, v);
    return true;
  }
  void CallSVC(std::uint32_t) override {
    ++calls;
    if (stop_on_call) jit->HaltExecution();
  }
  void ExceptionRaised(A32::VAddr, A32::Exception) override { failed = true; jit->HaltExecution(); }
  void AddTicks(std::uint64_t) override {}
  std::uint64_t GetTicksRemaining() override { return 1'000'000'000; }
};

struct Machine {
  Callbacks callbacks;
  ExclusiveMonitor monitor{1};
  A32::Jit jit;
  static A32::UserConfig config(Callbacks& callbacks, ExclusiveMonitor& monitor) {
    A32::UserConfig out;
    out.callbacks = &callbacks;
    out.global_monitor = &monitor;
    out.processor_id = 0;
    out.enable_cycle_counting = false;
    return out;
  }
  explicit Machine(std::initializer_list<std::uint32_t> code) : jit(config(callbacks, monitor)) {
    callbacks.jit = &jit;
    std::memcpy(callbacks.memory.data(), code.begin(), code.size() * 4);
    jit.SetCpsr(0x10);
  }
  double run() {
    jit.Regs()[15] = 0;
    const auto start = std::chrono::steady_clock::now();
    jit.Run();
    return std::chrono::duration<double, std::nano>(std::chrono::steady_clock::now() - start).count();
  }
};
bool check(const char* what, bool ok) {
  std::printf("%-28s %s\n", what, ok ? "ok" : "FAILED");
  return ok;
}
}  // namespace

int main() {
  bool ok = true;
  {
    Machine m({0xe0800001, 0xef000000});  // add r0, r0, r1; svc #0
    m.jit.Regs()[0] = 40;
    m.jit.Regs()[1] = 2;
    const double first = m.run();
    ok &= check("ARM: 40 + 2", m.jit.Regs()[0] == 42 && !m.callbacks.failed);
    std::printf("  first block %.0f us\n", first / 1000);
  }
  {
    // blx to Thumb at 16: adds r0, #7; bx lr; then svc.
    Machine m({0xe3a03011, 0xe12fff33, 0xef000000, 0, 0x47703007});
    m.jit.Regs()[0] = 35;
    m.run();
    ok &= check("Thumb call and return", m.jit.Regs()[0] == 42 && !m.callbacks.failed);
  }
  {
    // 1000 times: ldrex r2, [r1]; add r2, #1; strex r3, r2, [r1]; cmp r3, #0; bne; subs r0, #1; bne
    Machine m({0xe1912f9f, 0xe2822001, 0xe1813f92, 0xe3530000, 0x1afffffa, 0xe2500001, 0x1afffff8, 0xef000000});
    m.jit.Regs()[0] = 1000;
    m.jit.Regs()[1] = 0x1000;
    m.run();
    ok &= check("exclusive counter", m.callbacks.read<std::uint32_t>(0x1000) == 1000 && !m.callbacks.failed);
  }
  {
    Machine m({0xf2200842, 0xef000000});  // vadd.i32 q0, q0, q1
    for (int i = 0; i < 8; ++i) m.jit.ExtRegs()[i] = i < 4 ? 40u + i : 2;
    m.run();
    ok &= check("NEON add", m.jit.ExtRegs()[0] == 42 && m.jit.ExtRegs()[3] == 45 && !m.callbacks.failed);
  }
  {
    constexpr std::uint32_t loops = 50'000'000;
    Machine m({0xe0822003, 0xe2233001, 0xe2500001, 0x1afffffb, 0xef000000});  // add; eor; subs; bne
    m.jit.Regs()[0] = loops;
    const double spent = m.run();
    ok &= check("integer loop", !m.callbacks.failed && m.jit.Regs()[0] == 0);
    std::printf("  %.2f ns a turn of 4 instructions\n", spent / loops);
  }
  {
    constexpr std::uint32_t loops = 1'000'000;
    Machine m({0xef000001, 0xe2500001, 0x1afffffc, 0xef000000});  // svc #1; subs; bne
    m.callbacks.stop_on_call = false;
    m.jit.Regs()[0] = loops;
    m.callbacks.memory[12] = 0;
    // The last call must stop it: an undefined instruction does.
    const std::uint32_t undefined = 0xe7f000f0;
    std::memcpy(&m.callbacks.memory[12], &undefined, 4);
    const double spent = m.run();
    m.callbacks.failed = false;
    ok &= check("calls out of the guest", m.callbacks.calls == loops);
    std::printf("  %.1f ns a call\n", spent / loops);
  }
  std::puts(ok ? "smoke: passed" : "smoke: FAILED");
  return ok ? 0 : 1;
}
