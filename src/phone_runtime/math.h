// SPDX-License-Identifier: GPL-3.0-or-later
// Pose arithmetic for the phone runtime.
#pragma once
#include <openxr/openxr.h>

#include <algorithm>
#include <cmath>

namespace venture::phone {
inline constexpr float kPi = 3.14159265358979f;
inline constexpr XrPosef kIdentity{{0, 0, 0, 1}, {0, 0, 0}};

inline XrVector3f operator+(XrVector3f a, XrVector3f b) { return {a.x + b.x, a.y + b.y, a.z + b.z}; }
inline XrVector3f operator-(XrVector3f a, XrVector3f b) { return {a.x - b.x, a.y - b.y, a.z - b.z}; }
inline XrVector3f operator*(XrVector3f a, float s) { return {a.x * s, a.y * s, a.z * s}; }
inline float dot(XrVector3f a, XrVector3f b) { return a.x * b.x + a.y * b.y + a.z * b.z; }
inline float length(XrVector3f v) { return std::sqrt(dot(v, v)); }
inline XrVector3f normalized(XrVector3f v) {
  const float n = length(v);
  return n > 1e-6f ? v * (1 / n) : XrVector3f{0, 0, -1};
}

inline XrQuaternionf multiply(XrQuaternionf a, XrQuaternionf b) {
  return {a.w * b.x + a.x * b.w + a.y * b.z - a.z * b.y, a.w * b.y - a.x * b.z + a.y * b.w + a.z * b.x,
          a.w * b.z + a.x * b.y - a.y * b.x + a.z * b.w, a.w * b.w - a.x * b.x - a.y * b.y - a.z * b.z};
}
inline XrQuaternionf inverse(XrQuaternionf q) { return {-q.x, -q.y, -q.z, q.w}; }
inline XrQuaternionf normalized(XrQuaternionf q) {
  const float n = std::sqrt(q.x * q.x + q.y * q.y + q.z * q.z + q.w * q.w);
  return n > 1e-6f ? XrQuaternionf{q.x / n, q.y / n, q.z / n, q.w / n} : XrQuaternionf{0, 0, 0, 1};
}
inline XrVector3f rotate(XrQuaternionf q, XrVector3f v) {
  const auto r = multiply(multiply(q, {v.x, v.y, v.z, 0}), inverse(q));
  return {r.x, r.y, r.z};
}
inline XrQuaternionf about_x(float angle) { return {std::sin(angle / 2), 0, 0, std::cos(angle / 2)}; }
inline XrQuaternionf about_y(float angle) { return {0, std::sin(angle / 2), 0, std::cos(angle / 2)}; }

inline XrPosef compose(const XrPosef& a, const XrPosef& b) {
  return {normalized(multiply(a.orientation, b.orientation)), a.position + rotate(a.orientation, b.position)};
}
inline XrPosef inverse(const XrPosef& p) {
  const auto q = inverse(p.orientation);
  return {q, rotate(q, p.position * -1)};
}
// The upright rotation that turns -Z to `direction`.
inline XrQuaternionf facing(XrVector3f direction) {
  const auto d = normalized(direction);
  return multiply(about_y(std::atan2(-d.x, -d.z)), about_x(std::asin(std::clamp(d.y, -1.f, 1.f))));
}
}  // namespace venture::phone
