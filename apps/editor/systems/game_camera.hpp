#pragma once

#include "components/camera.hpp"
#include "editor_context.hpp"

namespace editor::ui {
inline std::shared_ptr<commons::camera> game_camera(const editor_context& context) {
    std::shared_ptr<commons::camera> result;
    context.registry->cada<commons::camera>([&](std::uint32_t id) {
        if (!result && context.editor_camera_entity != id)
            result = context.registry->get<commons::camera>(id);
    });
    return result;
}
}
