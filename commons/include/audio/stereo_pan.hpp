#pragma once

#include <algorithm>
#include <atomic>
#include <cmath>
#include <vector>
#include <glm/glm.hpp>

namespace Bubble {
struct stereo_gains {
    float left{}, right{};
    bool operator==(const stereo_gains&) const = default;
};
struct stereo_pan_point {
    float pan{}, left{}, right{};
    bool operator==(const stereo_pan_point&) const = default;
};
using stereo_pan_curve = std::vector<stereo_pan_point>;

inline stereo_pan_curve default_stereo_pan_curve() {
    return {{-1,1,0}, {-.5f,.92387953f,.38268343f},
        {0,.70710678f,.70710678f}, {.5f,.38268343f,.92387953f}, {1,0,1}};
}
inline bool valid_stereo_pan_curve(const stereo_pan_curve& curve) {
    if (curve.size() < 2 || curve.size() > 32 || curve.front().pan != -1 || curve.back().pan != 1)
        return false;
    float previous = -2;
    for (const auto& p : curve) {
        if (!std::isfinite(p.pan) || !std::isfinite(p.left) || !std::isfinite(p.right) ||
            p.pan <= previous || p.pan > 1 || p.left < 0 || p.left > 1 || p.right < 0 || p.right > 1)
            return false;
        previous = p.pan;
    }
    return true;
}
inline stereo_gains sample_stereo_pan(const stereo_pan_curve& curve, float pan) {
    pan = std::isfinite(pan) ? std::clamp(pan, -1.f, 1.f) : 0.f;
    if (curve.size() < 2) {
        const float angle = (pan + 1) * .7853981633974483f;
        return {std::cos(angle), std::sin(angle)};
    }
    const auto next = std::upper_bound(curve.begin(), curve.end(), pan,
        [](float x, const stereo_pan_point& p) { return x < p.pan; });
    if (next == curve.begin()) return {next->left, next->right};
    if (next == curve.end()) return {curve.back().left, curve.back().right};
    const auto& a = *(next-1);
    const float power = (pan-a.pan)/(next->pan-a.pan);
    return {std::sqrt(std::max(0.f, a.left*a.left*(1-power)+next->left*next->left*power)),
        std::sqrt(std::max(0.f, a.right*a.right*(1-power)+next->right*next->right*power))};
}
inline float relative_stereo_pan(const glm::vec3& offset, const glm::vec3& right) {
    const float length = glm::length(offset);
    return std::isfinite(length) && length > 1e-6f
        ? std::clamp(glm::dot(offset / length, right), -1.f, 1.f) : 0.f;
}
inline float distance_gain(float distance, float radius) {
    return std::isfinite(distance) && std::isfinite(radius) && radius > 0
        ? std::clamp(1-distance/radius, 0.f, 1.f) : 0.f;
}

class stereo_gain_smoother {
    static_assert(std::atomic<float>::is_always_lock_free);
public:
    void set_target(stereo_gains target) {
        target_left.store(target.left, std::memory_order_relaxed);
        target_right.store(target.right, std::memory_order_relaxed);
    }
    void set_sample_rate(unsigned rate) { coefficient = -std::expm1(-1.f/(.02f*std::max(1u,rate))); }
    void process(const float* input, float* output, unsigned frames) {
        const float l = target_left.load(std::memory_order_relaxed);
        const float r = target_right.load(std::memory_order_relaxed);
        for (unsigned i=0; i<frames; ++i) {
            current.left += coefficient*(l-current.left);
            current.right += coefficient*(r-current.right);
            if (std::abs(l-current.left) < 1e-7f) current.left = l;
            if (std::abs(r-current.right) < 1e-7f) current.right = r;
            output[2*i] = input[2*i]*current.left;
            output[2*i+1] = input[2*i+1]*current.right;
        }
    }
private:
    std::atomic<float> target_left{0}, target_right{0};
    stereo_gains current{};
    float coefficient{};
};
}
