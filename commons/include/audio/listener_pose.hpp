#pragma once
#include "audio/stereo_pan.hpp"
#include "components/transform.hpp"
#include "core/ecs.hpp"

namespace Bubble {
inline glm::vec3 listener_right(const commons::transform& pose, commons::ecs& registry) {
    const auto r = pose.get_rotation();
    const float yaw = glm::radians(r.y), pitch = glm::radians(r.x);
    const glm::vec3 forward{std::cos(yaw)*std::cos(pitch), std::sin(pitch), std::sin(yaw)*std::cos(pitch)};
    glm::vec3 right{-std::sin(yaw), 0, std::cos(yaw)};
    right = glm::angleAxis(glm::radians(r.z), forward) * right;
    glm::quat inherited{1,0,0,0};
    auto remaining = registry.entities.size();
    auto parent_id = pose.parent_id;
    while (parent_id && parent_id != pose.my_object && remaining > 0) {
        --remaining;
        const auto parent = registry.get<commons::transform>(parent_id);
        if (!parent) break;
        const auto rotation = parent->get_rotation();
        inherited = glm::angleAxis(glm::radians(rotation.x), glm::vec3(1,0,0)) *
            glm::angleAxis(glm::radians(rotation.y), glm::vec3(0,1,0)) *
            glm::angleAxis(glm::radians(rotation.z), glm::vec3(0,0,1)) * inherited;
        parent_id = parent->parent_id;
    }
    right = inherited * right;
    const float length = glm::length(right);
    return std::isfinite(length) && length > 1e-6f ? right/length : glm::vec3{0,0,1};
}
}
