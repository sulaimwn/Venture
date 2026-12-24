// SPDX-License-Identifier: GPL-3.0-or-later
// Meta's services for a 32-bit game. Its copy of Meta's SDK is a loader, which
// asks the headset's store app for a function that finds the others by name.
// An app that has one of its own gives it here (entry.cpp), and gets called
// with what a 32-bit game can hold.
#include <map>
#include <mutex>
#include <string>
#include <string_view>

#include "android_translator/host.h"
#include "core/guest_heap.h"
#include "core/guest_storage.h"

namespace venture::a32_host {
namespace {
using hle::CallContext;
constexpr const char* kLibrary = "libovrplatform.so";  // described in core/a32_abi.cpp

// Calls the app's own function.
template <class R, class... A>
R ask(CallContext& c, A... arguments) { return reinterpret_cast<R (*)(A...)>(c.user())(arguments...); }
std::uint32_t word(CallContext& c, int index) { return static_cast<std::uint32_t>(c.x(index)); }
void give(CallContext& c, std::uint64_t value) {
  c.return_x(static_cast<std::uint32_t>(value));
  c.return_x1(static_cast<std::uint32_t>(value >> 32));
}
// A game holds a message by the place of its 64-bit address.
void* message(CallContext& c) { return word(c, 0) ? *g2h<void*>(word(c, 0)) : nullptr; }

void number(CallContext& c) { give(c, ask<std::uint64_t>(c)); }
void number_of_message(CallContext& c) { give(c, ask<std::uint64_t>(c, message(c))); }
void words(CallContext& c) {
  const auto* text = ask<const char*>(c);
  c.return_x(text ? h2g32(low_string(text)) : 0);
}
void words_of_message(CallContext& c) { c.return_x(h2g32(low_string(ask<const char*>(c, message(c))))); }
void pop(CallContext& c) {
  auto* const next = ask<void*>(c);
  if (!next) return c.return_x(0);
  auto** const place = static_cast<void**>(guest_heap::allocator.aligned(sizeof(void*), 16));
  *place = next;
  c.return_x(h2g32(place));
}
void give_back(CallContext& c) {
  if (!word(c, 0)) return;
  ask<void>(c, message(c));
  guest_heap::allocator.free(g2h<void>(word(c, 0)));
}
void itself(CallContext&) {}  // a message is its own error
void nothing(CallContext& c) {
  static const auto empty = h2g32(guest_heap::allocator.zero_aligned(1, 4096, 16));
  c.return_x(empty);
}
void page(CallContext& c) { give(c, ask<std::uint64_t>(c, static_cast<const char*>(nullptr), static_cast<int>(word(c, 1)))); }
void read_id(CallContext& c) { give(c, ask<std::uint64_t>(c, g2h<std::uint64_t>(word(c, 0)), g2h<const char>(word(c, 1)))); }
void write_id(CallContext& c) {
  give(c, ask<std::uint64_t>(c, g2h<char>(word(c, 0)), std::size_t(word(c, 1)), word(c, 2) | std::uint64_t(word(c, 3)) << 32));
}

hle::Handler handler(std::string_view name) {
  static constexpr struct { std::string_view name; hle::Handler handler; } known[]{
      {"ovr_PopMessage", pop},
      {"ovr_FreeMessage", give_back},
      {"ovr_Message_GetType", number_of_message},
      {"ovr_Message_GetRequestID", number_of_message},
      {"ovr_Message_IsError", number_of_message},
      {"ovr_Message_GetError", itself},
      {"ovr_Message_GetNativeMessage", itself},
      {"ovr_Message_GetPlatformInitialize", nothing},
      {"ovr_Error_GetMessage", words},
      {"ovr_Error_GetDisplayableMessage", words},
      {"ovr_GetLoggedInUserLocale", words},
      {"ovr_ApplicationLifecycle_GetLaunchDetails", nothing},
      {"ovr_LaunchDetails_GetLaunchType", number},
      {"ovr_LaunchDetails_GetRoomID", number},
      {"ovr_Message_GetString", words_of_message},
      {"ovrID_FromString", read_id},
      {"ovrID_ToString", write_id},
      {"ovr_HTTP_GetWithMessageType", page},
  };
  for (const auto& one : known)
    if (one.name == name) return one.handler;
  if (name.starts_with("ovr_LaunchDetails_") || name.ends_with("_ToString") || name.ends_with("_toString")) return words;
  static constexpr struct { std::string_view name; bool text; } getters[]{
#define VENTURE_MODEL_GETTER(name, model, field, result, how, type) {name, std::string_view(#result) == "string"},
#include "hle/ovrplatform/model_getters.inc"
#undef VENTURE_MODEL_GETTER
  };
  for (const auto& one : getters)
    if (one.name == name) return one.text ? words : number;
  if (name.ends_with("_Create") || name.ends_with("_New")) return nothing;
  return number;
}

void look_up(CallContext& c) {
  static std::mutex mutex;
  static std::map<std::string, GuestAddr, std::less<>> known;
  const std::string name = word(c, 0) ? g2h<const char>(word(c, 0)) : "";
  std::lock_guard lock(mutex);
  auto& address = known[name];
  if (!address) {
    hle::a32::register_adapter(kLibrary, name, handler(name));
    address = hle::make_thunk(kLibrary, name, handler(name), ask<void*>(c, name.c_str()));
  }
  c.return_x(address);
}
}  // namespace

std::uint32_t platform_lookup(void* find) {
  hle::a32::register_adapter(kLibrary, "<function lookup>", look_up);
  return static_cast<std::uint32_t>(hle::make_thunk(kLibrary, "<function lookup>", look_up, find));
}
}  // namespace venture::a32_host
