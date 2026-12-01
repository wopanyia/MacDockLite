#pragma once

#include <algorithm>
#include <cmath>

namespace mathx {

constexpr float kPi = 3.14159265358979323846f;

template <typename T>
constexpr T Clamp(T v, T lo, T hi) {
    return v < lo ? lo : (v > hi ? hi : v);
}

constexpr float Lerp(float a, float b, float t) {
    return a + (b - a) * t;
}

}  // namespace mathx
