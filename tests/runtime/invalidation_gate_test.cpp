#include <doctest/doctest.h>
#include "cpu/invalidation_gate.h"
#include <array>
#include <atomic>
#include <chrono>
#include <memory>
#include <thread>
#include <vector>
using namespace venture;

TEST_CASE("invalidation gate never lets a run start with a completed invalidation unapplied") {
  // Each invalidator queues increasing ids and records how many have
  // completed. Every run checks that it applied at least that many: a run
  // that began after wait() returned must have seen the range.
  constexpr int threads = 4, per_thread = 3000;
  InvalidationGate gate;
  std::array<std::atomic<int>, threads> completed{};
  std::array<int, threads> applied{};
  std::atomic<bool> halt = false;
  std::atomic<int> finished = 0;
  bool ok = true;
  std::vector<std::thread> invalidators;
  // The owner thread is the one that constructed the gate; run it here.
  for (int t = 0; t < threads; ++t) {
    invalidators.emplace_back([&, t] {
      for (int i = 0; i < per_thread; ++i) {
        gate.wait(gate.queue(t, i, [&] { halt.store(true); }));
        completed[t].store(i + 1);
      }
      finished.fetch_add(1);
    });
  }
  while (finished.load() < threads) {
    std::array<int, threads> done{};
    for (int t = 0; t < threads; ++t) done[t] = completed[t].load();
    gate.enter([&](std::uint64_t t, std::uint64_t i) {
      ok &= applied[t] == static_cast<int>(i);
      applied[t] = static_cast<int>(i) + 1;
    });
    for (int t = 0; t < threads; ++t) ok &= applied[t] >= done[t];
    // "Execute" until halted, as Dynarmic checks its halt flag between blocks.
    for (int spin = 0; spin < 1000 && !halt.exchange(false); ++spin) std::this_thread::yield();
    gate.leave();
  }
  for (auto& thread : invalidators) thread.join();
  gate.enter([&](std::uint64_t t, std::uint64_t i) { applied[t] = static_cast<int>(i) + 1; });
  gate.leave();
  CHECK(ok);
  for (int t = 0; t < threads; ++t) CHECK(applied[t] == per_thread);
}

TEST_CASE("an invalidation that meets the owner on its way back into a run does not wait for that run") {
  // The halt ends the owner's run and is used up with that; before the
  // invalidator reads the epoch, the owner has counted itself into its next
  // run. That one applies the range and may go on without end: a game's thread
  // that counts up to a time in steps of 0 did.
  InvalidationGate gate;
  std::atomic<int> step = 0;
  std::atomic<bool> done = false;
  int applied = 0;
  const auto apply = [&](std::uint64_t, std::uint64_t) { ++applied; };
  gate.enter(apply);
  std::thread invalidator([&] {
    gate.wait(gate.queue(7, 1, [&] {
      step = 1;
      while (step != 2) std::this_thread::yield();
      std::this_thread::sleep_for(std::chrono::milliseconds(50));  // the owner waits for the lock by now
    }));
    done = true;
  });
  while (step != 1) std::this_thread::yield();
  gate.leave();
  step = 2;
  gate.enter(apply);
  CHECK(applied == 1);
  for (int i = 0; i < 2000 && !done; ++i) std::this_thread::sleep_for(std::chrono::milliseconds(1));
  CHECK(done.load());
  // One that comes during this run waits for its end, as ever.
  done = false;
  std::thread later([&] { gate.wait(gate.queue(8, 1, [&] { step = 3; })); done = true; });
  while (step != 3) std::this_thread::yield();
  std::this_thread::sleep_for(std::chrono::milliseconds(20));
  CHECK_FALSE(done.load());
  gate.leave();
  invalidator.join();
  later.join();
  CHECK(done.load());
}

TEST_CASE("a parked run does not hold up invalidation and applies it at its next entry") {
  // The owner blocks in a host call inside its run; an invalidator must not
  // wait for it to wake, and the range is applied when the run ends and the
  // next one begins.
  InvalidationGate gate;
  bool halted = false;
  std::vector<std::uint64_t> applied;
  gate.enter([&](std::uint64_t p, std::uint64_t) { applied.push_back(p); });
  gate.park();
  std::atomic<bool> done = false;
  std::thread invalidator([&] {
    gate.wait(gate.queue(7, 1, [&] { halted = true; }));
    done.store(true);
  });
  invalidator.join();  // returns while the owner is still parked
  CHECK(done.load());
  CHECK(halted);
  gate.unpark();
  CHECK(applied.empty());  // not applied inside the run that was halted
  gate.leave();
  gate.enter([&](std::uint64_t p, std::uint64_t) { applied.push_back(p); });
  gate.leave();
  CHECK(applied == std::vector<std::uint64_t>{7});

  // A range queued after unpark waits for the run to end again.
  gate.enter([](std::uint64_t, std::uint64_t) {});
  gate.park();
  gate.unpark();
  const auto epoch = gate.queue(8, 1, [] {});
  CHECK(epoch != 0);
  std::thread waiter([&] { gate.wait(epoch); });
  gate.leave();
  waiter.join();
}
