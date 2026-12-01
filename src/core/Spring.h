#pragma once

#include <algorithm>
#include <cmath>

#include "core/MathUtil.h"

// 弹簧参数（单位质量）。
struct SpringParams {
    float stiffness = 300.0f;
    float damping = 30.0f;

    // response：无阻尼振荡周期（秒），越小越"跟手"；
    // dampingRatio：阻尼比，1 = 临界阻尼（无回弹），< 1 带轻微回弹。
    // 与 SwiftUI 的 spring(response:dampingFraction:) 语义一致。
    static SpringParams FromResponse(float response, float dampingRatio) {
        const float omega = 2.0f * mathx::kPi / std::max(response, 0.01f);
        return {omega * omega, 2.0f * dampingRatio * omega};
    }
};

// 基于 Delta Time 的弹簧：固定最大子步长的半隐式欧拉积分，
// 因此在 60Hz / 144Hz / 240Hz 下得到完全一致的运动轨迹。
struct Spring {
    float value = 0.0f;
    float velocity = 0.0f;
    float target = 0.0f;

    void Snap(float v) {
        value = target = v;
        velocity = 0.0f;
    }

    bool IsSettled(float epsilon) const {
        return std::fabs(value - target) <= epsilon && std::fabs(velocity) <= epsilon * 10.0f;
    }

    // 返回 true 表示仍在运动。
    bool Step(float dt, const SpringParams& p, float epsilon) {
        if (IsSettled(epsilon)) {
            value = target;
            velocity = 0.0f;
            return false;
        }
        constexpr float kMaxSubStep = 1.0f / 480.0f;
        const int steps = std::max(1, static_cast<int>(std::ceil(dt / kMaxSubStep)));
        const float h = dt / static_cast<float>(steps);
        for (int i = 0; i < steps; ++i) {
            const float accel = -p.stiffness * (value - target) - p.damping * velocity;
            velocity += accel * h;
            value += velocity * h;
        }
        if (IsSettled(epsilon)) {
            value = target;
            velocity = 0.0f;
            return false;
        }
        return true;
    }
};
