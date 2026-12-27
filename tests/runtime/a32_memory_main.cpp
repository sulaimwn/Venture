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
#include <utility>
#include <vector>
#ifdef __ANDROID__
#include <malloc.h>
#endif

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
    // The free ranges below 4 GiB of an app on Android 14, where 1 GiB of heap left no 384 MiB in one piece for
    // Unreal's Trace. The heap still grows past its first arena.
    if (argc == 2 && std::strcmp(argv[1], "--phone-layout") == 0) {
      using namespace venture;
      GuestAddr cursor = 0x10000000;
      for (const auto [begin, end] : {std::pair<GuestAddr, GuestAddr>{0x116d0000, 0x12c00000}, {0x52c00000, 0x70ba4000}, {0x9f4c4000, 0xebad6000}, {0xebad7000, 1ull << 32}}) {
        if (begin > cursor && platform::reserve(cursor, begin - cursor, true) != cursor) return 2;
        cursor = end;
      }
      platform::share_low_memory(2ull << 30);
      auto& as = AddressSpace::get();
      as.initialize(GuestIsa::a32);
      auto* first = guest_heap::allocate(4096);
      if (!first) return 3;
      constexpr std::uint32_t flags = kMapPrivate | kMapAnonymous;
      const auto library = as.map(0, 157ull << 20, kProtNone, flags, nullptr, 0, "library");
      const auto trace = as.map(0, 384ull << 20, kProtNone, flags, nullptr, 0, "Trace");
      std::cout << std::hex << "heap " << h2g(first) << " library " << library << " trace " << trace << std::dec << '\n';
      if (library <= 0 || trace <= 0) return 4;
      constexpr std::uint64_t piece = 24ull << 20;
      std::vector<void*> pieces;
      while (auto* p = guest_heap::allocate(piece)) {
        std::memset(p, 0x5a, 4096);
        if (!guest_heap::contains(h2g(p) + piece - 1) || !as.is_guest_accessible(h2g(p), piece, true)) return 5;
        pieces.push_back(p);
      }
      std::cout << (pieces.size() * piece >> 20) << " MiB of heap\n";
      if (pieces.size() * piece < 1100ull << 20) return 6;
      if (guest_heap::allocate(1000ull << 20)) return 7;
      auto* const last = pieces.back();
      if (guest_heap::usable_size(last) < piece || *static_cast<char*>(last) != 0x5a || static_cast<char*>(last)[4096] != 0) return 8;
      for (auto* p : pieces) guest_heap::deallocate(p);
      if (as.is_guest_accessible(h2g(last), 1, true) || guest_heap::contains(h2g(last))) return 9;
      // The same with small blocks.
      pieces.clear();
      while (auto* p = guest_heap::allocate(500000)) pieces.push_back(p);
      std::cout << (pieces.size() * 500000 >> 20) << " MiB of small blocks\n";
      if (pieces.size() * 500000 < 1000ull << 20) return 10;
      for (auto* p : pieces) guest_heap::deallocate(p);
      auto* again = guest_heap::allocate(400ull << 20);
      if (!again) return 11;
      guest_heap::deallocate(again);
      guest_heap::deallocate(first);
      std::cout << "phone layout: ok\n";
      return 0;
    }
#endif
#ifdef __ANDROID__
    // Linked statically this program lies below 4 GiB itself, and on a phone others may.
    venture::platform::share_low_memory(4ull << 30);
    mallopt(M_BIONIC_SET_HEAP_TAGGING_LEVEL, M_HEAP_TAGGING_LEVEL_NONE);  // as the app asks for
#endif
    venture::AddressSpace::get().initialize(venture::GuestIsa::a32);
    return doctest::Context(argc, argv).run();
  } catch (const std::exception& e) {
    std::cerr << e.what() << '\n';
    return 1;
  }
}
