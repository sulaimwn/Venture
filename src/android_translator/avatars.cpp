// SPDX-License-Identifier: GPL-3.0-or-later
// Meta's library of avatars looks for a system app of the headset, and ends a
// game that runs without it. Here each of its functions says that there is no
// avatar, as for a player who has none.
#include "android_translator/host.h"
#include "core/process.h"

namespace venture::a32_host {
namespace {
void absent(hle::CallContext& ctx) { ctx.return_x(0); }
}  // namespace

void register_avatars() {
  constexpr const char* kLibrary = "libovravatarloader.so";
  hle::a32::register_adapter("libovravatar.so", "<no avatar>", absent);  // described in core/a32_abi.cpp
  const auto thunk = hle::make_thunk("libovravatar.so", "<no avatar>", absent);
  auto lib = std::make_shared<HleLibrary>(kLibrary, std::vector<std::string>{process_config().guest_native_lib_dir() + "/" + kLibrary});
  for (const char* name : {
#include "android_translator/avatar_names.inc"
       })
    lib->add_function(name, thunk);
  Linker::get().register_hle_library(std::move(lib));
}
}  // namespace venture::a32_host
