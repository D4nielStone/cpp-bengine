#pragma once

#include <vector>
#include <array>
#include <glm/gtc/quaternion.hpp>

#include <utils/vec.hpp>
#include <utils/draw.hpp>

#include "commons_namespace.hpp"

namespace COMMONS_NS {
    class camera;
    class transform;
} // namespace COMMONS_NS

namespace editor {
    class transform_gizmo {
      public:
        void set_local(bool local) noexcept {
            if (!m_dragging)
                m_local = local;
        }
        [[nodiscard]] bool is_local() const noexcept { return m_local; }
        [[nodiscard]] bool is_dragging() const noexcept { return m_dragging; }
        bool update(const COMMONS_NS::camera& camera, COMMONS_NS::transform* target,
                    const bgui::vec4i& viewport, const std::vector<bgui::vec4i>& visible_regions,
                    const bgui::vec2i& mouse_position, const bgui::vec2i& mouse_delta, bool mouse_over_view,
                    bool left_just_pressed, bool left_down);

      private:
        enum class mode { translate, rotate, scale };

        struct projection_state {
            glm::mat4 view{1.f}, projection{1.f};
            bgui::vec3 position{};
            std::array<bgui::vec3, 3> axes{};
            bgui::vec4i viewport{};
            bool operator==(const projection_state&) const = default;
        };
        struct draw_state {
            projection_state projection;
            mode operation{mode::translate};
            int hovered{-1};
            bgui::vec4i clip{};
            bool clipped{};
            bool operator==(const draw_state&) const = default;
        };
        projection_state m_ring_projection;
        draw_state m_cached_draw_state;
        bool m_ring_projection_valid{false}, m_draw_cache_valid{false};
        std::array<float, 3> m_ring_radii{};
        std::vector<bgui::vec4i> m_draw_regions;
        std::vector<bgui::draw_vertex> m_cached_vertices;
        bool m_local{false};
        bool m_orientation_key_down{false};
        bgui::vec3 m_translation{};
        bgui::vec3 m_start_position{};
        bgui::vec3 m_start_scales{};
        float m_scale_amount{};
        glm::mat4 m_start_world{1.f};
        glm::mat4 m_parent_inverse{1.f};
        std::array<bgui::vec3, 3> m_axes{};
        std::array<std::vector<bgui::vec2>, 3> m_rings;
        std::array<std::vector<bgui::vec2>, 3> m_planes;
        std::vector<bgui::vec2> m_center_marker;
        std::vector<bgui::draw_vertex> m_line_vertices;
        mode m_mode{mode::translate};
        int m_active_axis{-1};
        bool m_dragging{false};
        float m_last_mouse_angle{0.f};
        float m_rotation_start_angle{0.f};
        float m_rotation_angle{0.f};
        float m_applied_rotation_angle{0.f};
        float m_rotation_radius{1.f};
        bool m_rotation_plane_valid{false};
        glm::quat m_rotation_start{1.f, 0.f, 0.f, 0.f};
        glm::quat m_rotation_parent{1.f, 0.f, 0.f, 0.f};
        bgui::vec2 m_free_motion{};
        bgui::vec2 m_center{};
        bgui::vec2 m_drag_axis_screen{};
        bgui::vec2 m_drag_start_mouse{};
        float m_drag_pixels_per_unit{0.f};
    };
} // namespace editor