#pragma once
// Vector and pose arithmetic on OpenXR's own types.
#include <cmath>
#include <openxr/openxr.h>

inline XrVector3f operator+(XrVector3f a, XrVector3f b) { return {a.x + b.x, a.y + b.y, a.z + b.z}; }
inline XrVector3f operator-(XrVector3f a, XrVector3f b) { return {a.x - b.x, a.y - b.y, a.z - b.z}; }
inline XrVector3f operator*(XrVector3f a, float s) { return {a.x * s, a.y * s, a.z * s}; }
inline float dot(XrVector3f a, XrVector3f b) { return a.x * b.x + a.y * b.y + a.z * b.z; }
inline float length(XrVector3f a) { return std::sqrt(dot(a, a)); }
inline XrVector3f unit(XrVector3f a) { return a * (1.0f / std::fmax(length(a), 1e-9f)); }
inline XrVector3f cross(XrVector3f a, XrVector3f b) {
    return {a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x};
}

inline XrVector3f rotate(XrQuaternionf q, XrVector3f v) {
    const XrVector3f t = cross({q.x, q.y, q.z}, v) * 2.0f;
    return v + t * q.w + cross({q.x, q.y, q.z}, t);
}
inline XrQuaternionf inverse(XrQuaternionf q) { return {-q.x, -q.y, -q.z, q.w}; }
// First b, then a.
inline XrQuaternionf operator*(XrQuaternionf a, XrQuaternionf b) {
    return {a.w * b.x + a.x * b.w + a.y * b.z - a.z * b.y, a.w * b.y - a.x * b.z + a.y * b.w + a.z * b.x,
            a.w * b.z + a.x * b.y - a.y * b.x + a.z * b.w, a.w * b.w - a.x * b.x - a.y * b.y - a.z * b.z};
}

inline XrVector3f transform(const XrPosef &pose, XrVector3f v) { return rotate(pose.orientation, v) + pose.position; }
inline XrVector3f toLocal(const XrPosef &pose, XrVector3f v) {
    return rotate(inverse(pose.orientation), v - pose.position);
}
