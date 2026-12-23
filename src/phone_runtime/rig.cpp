// SPDX-License-Identifier: GPL-3.0-or-later
#include "phone_runtime/rig.h"

#include "phone_runtime/math.h"

namespace venture::phone {
namespace {
constexpr float kMaxPitch = 88 * kPi / 180;
// Where the hands rest, from the eyes, and the point ahead they aim at.
constexpr XrVector3f kRest[2]{{-0.20f, -0.22f, -0.42f}, {0.20f, -0.22f, -0.42f}};
constexpr float kFocus = 4;
// A Touch controller's handle leans back from where it points.
const XrQuaternionf kGripFromAim = about_x(60 * kPi / 180);
constexpr XrVector3f kGripOffset{0, -0.01f, 0.05f};
// How quickly a hand follows its finger, and velocities follow the hands.
constexpr float kFollow = 0.035f, kReturn = 0.10f, kVelocity = 0.03f;
// A tap points, presses, lets go, then rests, each at least this long (nanoseconds).
constexpr std::int64_t kTapPoint = 100'000'000, kTapPress = 130'000'000, kTapRest = 150'000'000;
constexpr float kTapReach = 0.35f, kWalkSpeed = 1.4f;

float blend(float dt, float time) { return 1 - std::exp(-dt / time); }

// The rotation from a to b as an angular velocity over dt, in the stage.
XrVector3f angular_velocity(XrQuaternionf a, XrQuaternionf b, float dt) {
  auto d = multiply(b, inverse(a));
  if (d.w < 0) d = {-d.x, -d.y, -d.z, -d.w};
  const XrVector3f axis{d.x, d.y, d.z};
  const float sine = length(axis);
  if (sine < 1e-6f) return {};
  return axis * (2 * std::atan2(sine, d.w) / sine / dt);
}
}  // namespace

Rig::Rig() {
  settings_[std::size_t(Setting::vertical_fov)] = 75;
  settings_[std::size_t(Setting::eye_height)] = 1.6f;
  settings_[std::size_t(Setting::reach)] = 0.6f;
  settings_[std::size_t(Setting::walk)] = 0;
  settings_[std::size_t(Setting::refresh_rate)] = 60;
  height_ = settings_[std::size_t(Setting::eye_height)];
  for (int i = 0; i < 2; ++i) {
    hands_[i].position = kRest[i];
    hands_[i].direction = normalized(XrVector3f{0, 0, -kFocus} - kRest[i]);
  }
  advance(1);
}

void Rig::look(float yaw, float pitch) {
  std::lock_guard lock(mutex_);
  yaw_ = std::remainder(yaw_ + yaw, 2 * kPi);
  pitch_ = std::clamp(pitch_ + pitch, -kMaxPitch, kMaxPitch);
}
void Rig::button(Source source, Button button, float value) {
  if (std::size_t(source) >= std::size_t(Source::count) || std::size_t(button) >= std::size_t(Button::count)) return;
  std::lock_guard lock(mutex_);
  auto& held = buttons_[std::size_t(source)][std::size_t(button)];
  auto& press = presses_[std::size_t(source)][std::size_t(button)];
  value = std::clamp(value, 0.f, 1.f);
  if (value > 0.5f && held <= 0.5f) press = {true, false};
  if (value <= 0.5f && press.unread) {
    press.let_go = true;
    return;
  }
  press.let_go = false;
  held = value;
}
void Rig::buttons_read() {
  std::lock_guard lock(mutex_);
  if (!taps_.empty()) {
    auto& tap = taps_.front();
    if (tap.released) tap.release_read = true;
    else if (tap.pressed) tap.press_read = true;
  }
  for (std::size_t s = 0; s < buttons_.size(); ++s)
    for (std::size_t b = 0; b < buttons_[s].size(); ++b) {
      auto& press = presses_[s][b];
      if (press.let_go) buttons_[s][b] = 0;
      press = {};
    }
}
void Rig::stick(Source source, int hand, float x, float y) {
  if (std::size_t(source) >= std::size_t(Source::count) || hand < 0 || hand > 1) return;
  std::lock_guard lock(mutex_);
  sticks_[std::size_t(source)][hand] = {std::clamp(x, -1.f, 1.f), std::clamp(y, -1.f, 1.f)};
}
void Rig::hold(int hand, float x, float y) {
  if (hand < 0 || hand > 1) return;
  std::lock_guard lock(mutex_);
  auto& h = hands_[hand];
  h.held = true;
  h.x = std::clamp(x, -1.f, 1.f);
  h.y = std::clamp(y, -1.f, 1.f);
}
void Rig::release(int hand) {
  if (hand < 0 || hand > 1) return;
  std::lock_guard lock(mutex_);
  hands_[hand].held = false;
}
void Rig::tap(float x, float y) {
  std::lock_guard lock(mutex_);
  if (taps_.size() < 4) taps_.push_back({std::clamp(x, -1.f, 1.f), std::clamp(y, -1.f, 1.f)});
}
void Rig::recenter() {
  std::lock_guard lock(mutex_);
  yaw_ = pitch_ = 0;
  feet_ = {};
}
void Rig::set(Setting setting, float value) {
  if (std::size_t(setting) >= std::size_t(Setting::count) || !std::isfinite(value)) return;
  switch (setting) {
    case Setting::vertical_fov: value = std::clamp(value, 40.f, 110.f); break;
    case Setting::eye_height: value = std::clamp(value, 0.3f, 2.5f); break;
    case Setting::reach: value = std::clamp(value, 0.2f, 1.2f); break;
    case Setting::refresh_rate: value = std::clamp(value, 30.f, 144.f); break;
    default: break;
  }
  std::lock_guard lock(mutex_);
  settings_[std::size_t(setting)] = value;
}
float Rig::get(Setting setting) const {
  std::lock_guard lock(mutex_);
  return settings_[std::size_t(setting)];
}
void Rig::set_aspect(float aspect) {
  if (!std::isfinite(aspect) || aspect <= 0) return;
  std::lock_guard lock(mutex_);
  aspect_ = std::clamp(aspect, 0.3f, 4.f);
}
XrFovf Rig::fov_locked() const {
  const float up = settings_[std::size_t(Setting::vertical_fov)] * kPi / 360;
  const float side = std::atan(std::tan(up) * aspect_);
  return {-side, side, up, -up};
}
XrFovf Rig::fov() const {
  std::lock_guard lock(mutex_);
  return fov_locked();
}
void Rig::release_all() {
  std::lock_guard lock(mutex_);
  buttons_ = {};
  presses_ = {};
  sticks_ = {};
  taps_.clear();
  for (auto& h : hands_) h.held = false;
}

XrVector3f Rig::ray(float x, float y) const {
  const auto f = fov_locked();
  return normalized(XrVector3f{x * std::tan(f.angleRight), y * std::tan(f.angleUp), -1});
}
float Rig::pressed(Button button) const {
  float out = 0;
  for (const auto& source : buttons_) out = std::max(out, source[std::size_t(button)]);
  return out;
}

RigState Rig::advance(std::int64_t now) {
  std::lock_guard lock(mutex_);
  const bool first = last_ == 0;
  if (!first && now <= last_) return state_;
  // A long gap (the game was away) is one ordinary step, never a leap.
  const float dt = first ? 1 / 60.f : std::min(float(double(now - last_) * 1e-9), 0.1f);
  last_ = now;

  std::array<XrVector2f, 2> sticks{};
  for (const auto& source : sticks_)
    for (int i = 0; i < 2; ++i)
      if (std::hypot(source[i].x, source[i].y) > std::hypot(sticks[i].x, sticks[i].y)) sticks[i] = source[i];
  if (settings_[std::size_t(Setting::walk)] != 0) {
    feet_ = feet_ + rotate(about_y(yaw_), {sticks[0].x, 0, -sticks[0].y}) * (kWalkSpeed * dt);
    sticks[0] = {};
  }
  height_ += (settings_[std::size_t(Setting::eye_height)] - height_) * (first ? 1 : blend(dt, 0.1f));

  const auto before = state_;
  state_.head = {multiply(about_y(yaw_), about_x(pitch_)), {feet_.x, height_, feet_.z}};

  if (hands_[1].held) taps_.clear();
  while (!taps_.empty() && taps_.front().release_read && now - taps_.front().released >= kTapRest) taps_.pop_front();
  const bool tapping = !taps_.empty();
  if (tapping) {
    auto& tap = taps_.front();
    if (!tap.start) tap.start = now;
    if (!tap.pressed && now - tap.start >= kTapPoint) tap.pressed = now;
    else if (tap.pressed && !tap.released && tap.press_read && now - tap.pressed >= kTapPress) tap.released = now;
  }

  for (int i = 0; i < 2; ++i) {
    auto& h = hands_[i];
    const bool taps = i == 1 && tapping;
    auto position = kRest[i];
    auto direction = normalized(XrVector3f{0, 0, -kFocus} - position);
    float follow = kReturn;
    if (h.held || taps) {
      direction = taps ? ray(taps_.front().x, taps_.front().y) : ray(h.x, h.y);
      position = direction * (taps ? kTapReach : settings_[std::size_t(Setting::reach)]);
      follow = kFollow;
    }
    // A tap must point at its target before the trigger goes down.
    const float t = first || taps ? 1 : blend(dt, follow);
    h.position = h.position + (position - h.position) * t;
    h.direction = normalized(h.direction + (direction - h.direction) * t);

    auto& s = h.state;
    s.aim = compose(state_.head, {facing(h.direction), h.position});
    s.grip = compose(s.aim, {kGripFromAim, kGripOffset});
    s.trigger = pressed(i ? Button::right_trigger : Button::left_trigger);
    if (taps && taps_.front().pressed && !taps_.front().released) s.trigger = 1;
    s.squeeze = pressed(i ? Button::right_grip : Button::left_grip);
    s.stick = sticks[i];
    s.primary = pressed(i ? Button::a : Button::x) > 0.5f;
    s.secondary = pressed(i ? Button::b : Button::y) > 0.5f;
    s.stick_click = pressed(i ? Button::right_stick : Button::left_stick) > 0.5f;
    s.menu = i == 0 && pressed(Button::menu) > 0.5f;
    if (first) continue;
    const float v = blend(dt, kVelocity);
    const auto& old = before.hands[i];
    s.linear = old.linear + ((s.grip.position - old.grip.position) * (1 / dt) - old.linear) * v;
    s.angular = old.angular + (angular_velocity(old.grip.orientation, s.grip.orientation, dt) - old.angular) * v;
  }
  for (int i = 0; i < 2; ++i) state_.hands[i] = hands_[i].state;
  if (!first) {
    const float v = blend(dt, kVelocity);
    state_.linear = before.linear + ((state_.head.position - before.head.position) * (1 / dt) - before.linear) * v;
    state_.angular =
        before.angular + (angular_velocity(before.head.orientation, state_.head.orientation, dt) - before.angular) * v;
  }
  return state_;
}
}  // namespace venture::phone
