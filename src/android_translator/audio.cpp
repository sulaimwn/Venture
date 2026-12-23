// What the audio mixer (src/runtime/audio) needs from its host on Android.
// miniaudio plays through AAudio, or OpenSL ES before Android 8.
#include "platform/audio_backend.h"
#include "platform/audio_endpoints.h"

#include "hle/ovrplatform/microphone.h"
#include "media/media.h"

namespace venture::platform {
void configure_audio_context(ma_context_config& config) { config.threadPriority = ma_thread_priority_high; }
bool watch_audio_endpoints(void (*)(void*), void*) { return false; }  // Android moves streams itself
}  // namespace venture::platform

namespace venture::ovrplatform {
void close_microphones() {}  // Meta's platform library is not provided
}  // namespace venture::ovrplatform

// OpenSL ES players of compressed files need the desktop's decoders, which are
// not part of the app: making one reports an unsupported source.
namespace venture::media {
struct Player::Impl {};
Input path_input(std::string_view) { return {}; }
Input fd_input(int, std::int64_t, std::int64_t) { return {}; }
Player::Player(PlayerApi) {}
Player::~Player() = default;
int Player::source(Input) { return unsupported; }
int Player::prepare() { return unsupported; }
int Player::start() { return bad_state; }
int Player::pause() { return bad_state; }
int Player::stop() { return bad_state; }
int Player::seek(std::int64_t) { return bad_state; }
void Player::loop(bool) {}
void Player::volume(float, float) {}
void Player::release() {}
bool Player::completed() const { return false; }
std::int64_t Player::position_us() const { return 0; }
std::int64_t Player::duration_us() const { return 0; }
std::shared_ptr<audio::Stream> Player::stream() const { return {}; }
}  // namespace venture::media
