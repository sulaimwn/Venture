#define DOCTEST_CONFIG_IMPLEMENT
#include <doctest/doctest.h>
#include "core/address_space.h"
#include "core/guest_heap.h"
#include "core/low_address_space.h"
#include "core/process.h"
#include "platform/low_memory.h"
#include "platform/memory.h"
#include <cstring>
#include <iostream>

int main(int argc, char** argv) {
  venture::process_config().abi = "armeabi-v7a";
  try {
    if (argc == 2 && std::strcmp(argv[1], "--reject-host-writable") == 0) {
      constexpr venture::GuestAddr p = 0x40000000;
      if (venture::platform::reserve(p, 65536, true) != p ||
          !venture::platform::commit(p, 4096, venture::kProtRead | venture::kProtWrite))
        return 2;
      try {
        venture::AddressSpace::get().initialize(venture::GuestIsa::a32);
      } catch (const std::runtime_error& e) {
        std::cout << e.what() << '\n';
        if (!std::strstr(e.what(), "host-owned writable")) return 3;
        try {
          venture::AddressSpace::get().allocate(4096, venture::kProtRead, "must fail");
        } catch (const std::runtime_error&) {
          return 0;
        }
        return 4;  // no fallback after admission failure
      }
      return 1;
    }
#ifndef _WIN32
    // As in an Android app: the host has writable low memory and keeps it, the
    // guest gets part of what is free, and its heap fits in that.
    if (argc == 2 && std::strcmp(argv[1], "--beside-host") == 0) {
      using namespace venture;
      constexpr GuestAddr p = 0x40000000;
      constexpr std::uint64_t wanted = 1ull << 30;
      if (platform::reserve(p, 65536, true) != p || !platform::commit(p, 4096, kProtRead | kProtWrite)) return 2;
      *g2h<std::uint32_t>(p) = 42;
      platform::share_low_memory(wanted);
      guest_heap::set_arena_size(512ull << 20);
      AddressSpace::get().initialize(GuestIsa::a32);
      const auto layout = low32::layout();
      std::cout << (layout.total >> 20) << " MiB in " << layout.ranges << " ranges\n";
      if (layout.total < wanted || layout.total > wanted + 65536) return 3;
      if (!platform::a32_identity_fastmem_safe()) return 4;
      auto* block = static_cast<std::uint32_t*>(guest_heap::allocate(1 << 20));
      if (!block || !guest_heap::contains(h2g(block))) return 5;
      block[1000] = 7;
      if (!low32::writable(h2g(block), 1 << 20) || !low32::writable(p, 4) || low32::writable(p + 8192, 4)) return 6;
      if (AddressSpace::get().allocate(p, kProtRead | kProtWrite, "guest") == p || *g2h<std::uint32_t>(p) != 42) return 7;
      // A host buffer the guest is given is readable and writable, no further.
      if (low32::accessible(p, 4, true) || !low32::admit_host_range(p, 64) || !low32::accessible(p + 60, 4, true) ||
          low32::accessible(p + 64, 4, false)) return 8;
      guest_heap::deallocate(block);
      std::cout << "beside host: ok\n";
      return 0;
    }
#endif
    venture::AddressSpace::get().initialize(venture::GuestIsa::a32);
    return doctest::Context(argc, argv).run();
  } catch (const std::exception& e) {
    std::cerr << e.what() << '\n';
    return 1;
  }
}
