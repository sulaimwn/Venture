// SPDX-License-Identifier: GPL-3.0-or-later
// Lets 32-bit code call functions that are written as any other: their
// arguments are taken from where 32-bit ARM passes them, their results put
// where it looks for them.
#pragma once
#include <bit>
#include <cstdint>
#include <string_view>
#include <tuple>
#include <type_traits>

#include "core/a32_abi.h"
#include "core/hle.h"

namespace venture::a32_host {
struct Address { std::uint32_t at = 0; };  // of something of the game's

template <class T> T take(hle::CallContext& c, hle::a32::ArgCursor32& at) {
  if constexpr (std::is_same_v<T, hle::CallContext&>) return c;
  else if constexpr (std::is_same_v<T, Address>) return Address{at.word()};
  else if constexpr (std::is_pointer_v<T>) {
    const auto place = at.word();
    return place ? g2h<std::remove_pointer_t<T>>(place) : nullptr;
  } else if constexpr (sizeof(T) == 8) return std::bit_cast<T>(at.pair());
  else if constexpr (std::is_same_v<T, float>) return std::bit_cast<float>(at.word());
  else return static_cast<T>(at.word());
}
template <class T> void give(hle::CallContext& c, T value) {
  if constexpr (std::is_same_v<T, Address>) c.return_x(value.at);
  else if constexpr (std::is_pointer_v<T>) c.return_x(value ? h2g32(value) : 0);
  else if constexpr (sizeof(T) == 8) {
    const auto bits = std::bit_cast<std::uint64_t>(value);
    c.return_x(static_cast<std::uint32_t>(bits));
    c.return_x1(static_cast<std::uint32_t>(bits >> 32));
  } else c.return_x(static_cast<std::uint32_t>(value));
}
template <auto F> struct Plain;
template <class R, class... A, R (*F)(A...)> struct Plain<F> {
  static void call(hle::CallContext& c) {
    hle::a32::trace_enter(c);
    hle::a32::ArgCursor32 at(c.cpu(), c.registers32());
    std::tuple<A...> arguments{take<A>(c, at)...};
    if constexpr (std::is_void_v<R>) std::apply(F, arguments);
    else give(c, std::apply(F, arguments));
    hle::a32::trace_leave(c);
  }
};
struct Function { std::string_view name; hle::Handler handler; };
#define PLAIN(name, function) {name, &Plain<&function>::call}
}  // namespace venture::a32_host
