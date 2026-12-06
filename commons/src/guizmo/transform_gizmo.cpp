#include "guizmo/transform_gizmo.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <vector>
#include <span>

#include "components/camera.hpp"
#include "components/transform.hpp"
#include <glm/gtx/euler_angles.hpp>
#include "core/ecs.hpp"

#include <bgui.hpp>

namespace {
    constexpr float pi = 3.14159265358979323846f;
    const std::array<bgui::vec4, 3> axis_colors{
        {{0.95f, 0.22f, 0.20f, 1.f}, {0.34f, 0.84f, 0.36f, 1.f}, {0.25f, 0.55f, 1.f, 1.f}}};
    const std::array<bgui::vec3, 3> axes{{{1.f, 0.f, 0.f}, {0.f, 1.f, 0.f}, {0.f, 0.f, 1.f}}};
    constexpr std::array<std::array<int, 2>, 3> rotation_planes{{{1, 2}, {2, 0}, {0, 1}}};

    float dot(const bgui::vec2& first, const bgui::vec2& second) {
        return first.x * second.x + first.y * second.y;
    }

    float length(const bgui::vec2& value) { return std::sqrt(dot(value, value)); }

    std::array<bgui::vec3, 3> oriented_axes(const bgui::vec3& rotation) {
        auto matrix = glm::mat4(1.f);
        matrix = glm::rotate(matrix, glm::radians(rotation.x), glm::vec3(1.f, 0.f, 0.f));
        matrix = glm::rotate(matrix, glm::radians(rotation.y), glm::vec3(0.f, 1.f, 0.f));
        matrix = glm::rotate(matrix, glm::radians(rotation.z), glm::vec3(0.f, 0.f, 1.f));

        std::array<bgui::vec3, 3> result{};
        for (std::size_t index = 0; index < axes.size(); ++index) {
            const auto transformed =
                glm::mat3(matrix) * glm::vec3(axes[index].x, axes[index].y, axes[index].z);
            result[index] = {transformed.x, transformed.y, transformed.z};
        }
        return result;
    }

    bool clip_segment(const bgui::vec4i& bounds, bgui::vec2& start, bgui::vec2& end) {
        const float left = static_cast<float>(bounds.x);
        const float top = static_cast<float>(bounds.y);
        const float right = static_cast<float>(bounds.x + bounds.z);
        const float bottom = static_cast<float>(bounds.y + bounds.w);
        const float delta_x = end.x - start.x;
        const float delta_y = end.y - start.y;
        float first = 0.f;
        float last = 1.f;
        const auto clip_edge = [&first, &last](const float p, const float q) {
            if (std::abs(p) < 0.0001f)
                return q >= 0.f;
            const float amount = q / p;
            if (p < 0.f) {
                if (amount > last)
                    return false;
                first = std::max(first, amount);
            } else {
                if (amount < first)
                    return false;
                last = std::min(last, amount);
            }
            return true;
        };

        if (!clip_edge(-delta_x, start.x - left) || !clip_edge(delta_x, right - start.x) ||
            !clip_edge(-delta_y, start.y - top) || !clip_edge(delta_y, bottom - start.y))
            return false;

        const auto original_start = start;
        start = original_start + bgui::vec2{delta_x, delta_y} * first;
        end = original_start + bgui::vec2{delta_x, delta_y} * last;
        return true;
    }

    void add_clipped_line(bgui::draw_list& draw_list, const std::vector<bgui::vec4i>& visible_regions,
                          std::vector<bgui::draw_vertex>& fringe_vertices, bgui::vec2 start, bgui::vec2 end,
                          const float thickness) {
        const int inset = static_cast<int>(std::ceil(thickness * 0.5f + 1.f));
        for (const auto& region : visible_regions) {
            const auto clip =
                draw_list.has_clip_rect() ? bgui::intersect_rect(region, draw_list.get_clip_rect()) : region;
            if (clip.z <= inset * 2 || clip.w <= inset * 2)
                continue;
            const bgui::vec4i bounds{clip.x + inset, clip.y + inset, clip.z - inset * 2, clip.w - inset * 2};
            auto clipped_start = start;
            auto clipped_end = end;
            if (clip_segment(bounds, clipped_start, clipped_end)) {
                const auto color = draw_list.get_color();
                const auto delta = clipped_end - clipped_start;
                const float size = length(delta);
                if (size < 1e-6f)
                    continue;
                const bgui::vec2 normal{-delta.y / size, delta.x / size};
                auto transparent = color;
                transparent.w = 0.f;
                fringe_vertices.clear();
                fringe_vertices.reserve(12);
                for (const float side : {-1.f, 1.f}) {
                    const auto inner = normal * (side * thickness * .5f);
                    const auto outer = normal * (side * (thickness * .5f + 1.f));
                    const bgui::draw_vertex a{clipped_start + inner, color}, b{clipped_end + inner, color};
                    const bgui::draw_vertex c{clipped_end + outer, transparent},
                        d{clipped_start + outer, transparent};
                    fringe_vertices.insert(fringe_vertices.end(), {a, b, c, a, c, d});
                }
                draw_list.append_vertices(fringe_vertices);
                draw_list.add_line(clipped_start, clipped_end, thickness);
            }
        }
    }

    void add_clipped_polygon(bgui::draw_list& draw_list, const std::vector<bgui::vec4i>& visible_regions,
                             std::span<const bgui::vec2> polygon) {
        // The largest gizmo polygon has sixteen vertices, plus clip intersections.
        for (const auto& region : visible_regions) {
            std::array<bgui::vec2, 32> input{}, output{};
            std::size_t count = polygon.size();
            if (count < 3 || count > input.size() - 4)
                continue;
            std::copy(polygon.begin(), polygon.end(), input.begin());
            const std::array<float, 4> limits{float(region.x), float(region.x + region.z), float(region.y),
                                              float(region.y + region.w)};
            for (int edge = 0; edge < 4 && count; ++edge) {
                const int coordinate = edge / 2;
                const auto inside = [&](bgui::vec2 point) {
                    return edge % 2 ? point[coordinate] <= limits[edge] : point[coordinate] >= limits[edge];
                };
                std::size_t next_count = 0;
                auto previous = input[count - 1];
                bool previous_inside = inside(previous);
                for (std::size_t i = 0; i < count; ++i) {
                    const auto current = input[i];
                    const bool current_inside = inside(current);
                    if (current_inside != previous_inside) {
                        const float amount = (limits[edge] - previous[coordinate]) /
                                             (current[coordinate] - previous[coordinate]);
                        output[next_count++] = previous + (current - previous) * amount;
                    }
                    if (current_inside)
                        output[next_count++] = current;
                    previous = current;
                    previous_inside = current_inside;
                }
                count = next_count;
                input.swap(output);
            }
            for (std::size_t i = 1; i + 1 < count; ++i)
                draw_list.add_triangle(input[0], input[i], input[i + 1]);
        }
    }

    void add_clipped_polygon(bgui::draw_list& draw_list, const std::vector<bgui::vec4i>& visible_regions,
                             std::initializer_list<bgui::vec2> polygon) {
        add_clipped_polygon(draw_list, visible_regions,
                            std::span<const bgui::vec2>(polygon.begin(), polygon.size()));
    }

    float distance_to_segment(const bgui::vec2& point, const bgui::vec2& start, const bgui::vec2& end) {
        const auto segment = end - start;
        const float segment_length_squared = dot(segment, segment);
        if (segment_length_squared <= 0.0001f)
            return length(point - start);
        const float amount = std::clamp(dot(point - start, segment) / segment_length_squared, 0.f, 1.f);
        return length(point - (start + segment * amount));
    }
    bool project(const commons::camera& camera, const bgui::vec4i& viewport, const bgui::vec3& world,
                 bgui::vec2& screen) {
        if (viewport.z <= 0 || viewport.w <= 0)
            return false;

        const auto clip = camera.projMatriz * camera.viewMatrix * glm::vec4(world.x, world.y, world.z, 1.f);

        if (!std::isfinite(clip.x) || !std::isfinite(clip.y) || !std::isfinite(clip.w) || clip.w <= 0.0001f)
            return false;

        const float ndc_x = clip.x / clip.w;
        const float ndc_y = clip.y / clip.w;
        if (!std::isfinite(ndc_x) || !std::isfinite(ndc_y))
            return false;

        screen = {viewport.x + (ndc_x * 0.5f + 0.5f) * viewport.z,
                  viewport.y + (0.5f - ndc_y * 0.5f) * viewport.w};

        return std::isfinite(screen.x) && std::isfinite(screen.y);
    }

    glm::quat orientation(const glm::mat4& matrix) {
        glm::vec3 scale, translation, skew;
        glm::vec4 perspective;
        glm::quat rotation(1.f, 0.f, 0.f, 0.f);
        glm::decompose(matrix, scale, rotation, translation, skew, perspective);
        return glm::normalize(rotation);
    }

    bool plane_point(const commons::camera& camera, const bgui::vec4i& viewport, bgui::vec2 mouse,
                     bgui::vec3 center, glm::vec3 normal, glm::vec3& point) {
        const auto inverse = glm::inverse(camera.projMatriz * camera.viewMatrix);
        const float x = 2.f * (mouse.x - viewport.x) / viewport.z - 1.f;
        const float y = 1.f - 2.f * (mouse.y - viewport.y) / viewport.w;
        const auto near = inverse * glm::vec4(x, y, -1.f, 1.f);
        const auto far = inverse * glm::vec4(x, y, 1.f, 1.f);
        if (std::abs(near.w) < 1e-8f || std::abs(far.w) < 1e-8f)
            return false;
        const auto origin = glm::vec3(near) / near.w;
        const auto ray = glm::vec3(far) / far.w - origin;
        const float denominator = glm::dot(ray, normal);
        if (std::abs(denominator) < 1e-5f * glm::length(ray))
            return false;
        point =
            origin + ray * (glm::dot(glm::vec3(center.x, center.y, center.z) - origin, normal) / denominator);
        return std::isfinite(point.x) && std::isfinite(point.y) && std::isfinite(point.z);
    }

    // Intersect the mouse ray with the selected world rotation plane. Screen
    // polar angles do not describe angles on an oblique projected circle.
    bool rotation_angle(const commons::camera& camera, const bgui::vec4i& viewport, const bgui::vec2& mouse,
                        const bgui::vec3& center, const std::array<bgui::vec3, 3>& basis, int axis,
                        float& angle) {
        const auto inverse = glm::inverse(camera.projMatriz * camera.viewMatrix);
        const float x = 2.f * (mouse.x - viewport.x) / viewport.z - 1.f;
        const float y = 1.f - 2.f * (mouse.y - viewport.y) / viewport.w;
        auto near_point = inverse * glm::vec4(x, y, -1.f, 1.f);
        auto far_point = inverse * glm::vec4(x, y, 1.f, 1.f);
        if (std::abs(near_point.w) < 0.00001f || std::abs(far_point.w) < 0.00001f)
            return false;
        const auto origin = glm::vec3(near_point) / near_point.w;
        const auto direction = glm::vec3(far_point) / far_point.w - origin;
        const glm::vec3 normal(basis[axis].x, basis[axis].y, basis[axis].z);
        const float denominator = glm::dot(direction, normal);
        if (std::abs(denominator) < 0.0001f * glm::length(direction))
            return false;
        const auto offset =
            origin +
            direction * (glm::dot(glm::vec3(center.x, center.y, center.z) - origin, normal) / denominator) -
            glm::vec3(center.x, center.y, center.z);
        const auto plane = rotation_planes[axis];
        if (glm::length(offset) < 0.0001f)
            return false;
        const auto& a = basis[plane[0]];
        const auto& b = basis[plane[1]];
        angle = std::atan2(glm::dot(offset, glm::vec3(b.x, b.y, b.z)),
                           glm::dot(offset, glm::vec3(a.x, a.y, a.z)));
        return std::isfinite(angle);
    }

    bool key_pressed(const bgui::input_key key) {
        const auto& inputs = bgui::get_context().m_input_map;
        const auto found = inputs.find(key);
        return found != inputs.end() && found->second == bgui::input_action::press;
    }
} // namespace

bool editor::transform_gizmo::update(const COMMONS_NS::camera& camera, COMMONS_NS::transform* target,
                                     const bgui::vec4i& viewport,
                                     const std::vector<bgui::vec4i>& visible_regions,
                                     const bgui::vec2i& mouse_position, const bgui::vec2i& mouse_delta,
                                     const bool mouse_over_view, const bool left_just_pressed,
                                     const bool left_down) {
    if (!target || viewport.z <= 0 || viewport.w <= 0) {
        m_dragging = false;
        m_active_axis = -1;
        return false;
    }

    const bool orientation_key = bgui::get_pressed(bgui::input_key::l);
    if (mouse_over_view && !m_dragging) {
        if (orientation_key && !m_orientation_key_down)
            m_local = !m_local;
        if (key_pressed(bgui::input_key::g))
            m_mode = mode::translate;
        if (key_pressed(bgui::input_key::r))
            m_mode = mode::rotate;
        if (key_pressed(bgui::input_key::s) && !bgui::get_pressed(bgui::input_key::left_control) &&
            !bgui::get_pressed(bgui::input_key::right_control))
            m_mode = mode::scale;
    }
    m_orientation_key_down = orientation_key;
    if (m_dragging && !left_down) {
        m_dragging = false;
        m_active_axis = -1;
    }

    const auto position = target->get_world_position();
    if (!project(camera, viewport, position, m_center)) {
        m_dragging = false;
        m_active_axis = -1;
        m_draw_cache_valid = false;
        m_ring_projection_valid = false;
        return false;
    }
    if (!m_dragging && (m_center.x < viewport.x || m_center.x > viewport.x + viewport.z ||
                        m_center.y < viewport.y || m_center.y > viewport.y + viewport.w))
        return false;

    auto basis = axes;
    if (m_local) {
        const auto rotation = orientation(target->get_world_model_matrix());
        for (int i = 0; i < 3; ++i) {
            const auto axis = rotation * glm::vec3(axes[i].x, axes[i].y, axes[i].z);
            basis[i] = {axis.x, axis.y, axis.z};
        }
    }
    const auto axis_vectors = m_dragging ? m_axes : basis;
    std::array<bgui::vec2, 3> axis_ends{};
    std::array<bgui::vec2, 3> axis_directions{};
    std::array<float, 3> pixels_per_unit{};
    auto& rings = m_rings;
    auto& ring_radii = m_ring_radii;
    int hovered_axis = -1;
    float hovered_distance = 10.f;
    const bgui::vec2 mouse{static_cast<float>(mouse_position.x), static_cast<float>(mouse_position.y)};

    static const auto circle = [] {
        std::array<bgui::vec2, 96> result{};
        for (std::size_t i = 0; i < result.size(); ++i) {
            const float angle = 2.f * pi * i / result.size();
            result[i] = {std::cos(angle), std::sin(angle)};
        }
        return result;
    }();
    const bool pickable =
        mouse_over_view && std::any_of(visible_regions.begin(), visible_regions.end(), [&](const auto& r) {
            return mouse.x >= r.x && mouse.y >= r.y && mouse.x < r.x + r.z && mouse.y < r.y + r.w;
        });
    const projection_state projection{camera.viewMatrix, camera.projMatriz, position, axis_vectors, viewport};
    const bool rings_changed = !m_ring_projection_valid || projection != m_ring_projection;
    const auto view_projection = camera.projMatriz * camera.viewMatrix;
    const auto center_clip = view_projection * glm::vec4(position.x, position.y, position.z, 1.f);
    if (!std::isfinite(center_clip.w) || center_clip.w <= 0.0001f) {
        m_dragging = false;
        m_active_axis = -1;
        m_draw_cache_valid = false;
        m_ring_projection_valid = false;
        return false;
    }
    for (int axis_index = 0; axis_index < 3; ++axis_index) {
        const auto& axis = axis_vectors[axis_index];
        const auto direction = view_projection * glm::vec4(axis.x, axis.y, axis.z, 0.f);
        const float divisor = center_clip.w * center_clip.w;
        const bgui::vec2 unit_screen_direction{
            (direction.x * center_clip.w - center_clip.x * direction.w) / divisor * viewport.z * .5f,
            -(direction.y * center_clip.w - center_clip.y * direction.w) / divisor * viewport.w * .5f};
        pixels_per_unit[axis_index] = length(unit_screen_direction);
        if (!std::isfinite(pixels_per_unit[axis_index]) || pixels_per_unit[axis_index] < 1e-8f)
            continue;
        axis_directions[axis_index] = unit_screen_direction / pixels_per_unit[axis_index];
    }

    const float pixels_per_world =
        viewport.w * std::abs(camera.projMatriz[1][1]) / (2.f * center_clip.w);
    const float ring_radius = std::isfinite(pixels_per_world) && pixels_per_world > 1e-8f
                                  ? 74.f / pixels_per_world
                                  : 0.f;

    for (int axis_index = 0; axis_index < 3; ++axis_index) {
        if (m_mode == mode::rotate) {
            const auto plane = rotation_planes[axis_index];
            auto& ring = rings[axis_index];
            if (rings_changed) {
                float world_radius = ring_radius;
                for (int adjustment = 0; adjustment < 8; ++adjustment) {
                    ring_radii[axis_index] = world_radius;
                    ring.clear();
                    float maximum_screen_radius = 0.f;
                    ring.reserve(circle.size());
                    for (int step = 0; step < static_cast<int>(circle.size()); ++step) {
                        const auto point = position +
                                           axis_vectors[plane[0]] * (circle[step].x * world_radius) +
                                           axis_vectors[plane[1]] * (circle[step].y * world_radius);
                        bgui::vec2 projected{};
                        if (!project(camera, viewport, point, projected)) {
                            ring.clear();
                            break;
                        }
                        maximum_screen_radius = std::max(maximum_screen_radius, length(projected - m_center));
                        ring.push_back(projected);
                    }
                    if (ring.size() != circle.size() || maximum_screen_radius < 0.01f ||
                        std::abs(maximum_screen_radius - 74.f) < .01f)
                        break;
                    world_radius = world_radius * (74.f / maximum_screen_radius);
                }
            }
            if (pickable)
                for (std::size_t point_index = 0; point_index < ring.size(); ++point_index) {
                    const auto& start = ring[point_index];
                    const auto& end = ring[(point_index + 1) % ring.size()];
                    const float distance = distance_to_segment(mouse, start, end);
                    if (pickable && distance < hovered_distance) {
                        hovered_distance = distance;
                        hovered_axis = axis_index;
                    }
                }
        } else {
            if (pixels_per_unit[axis_index] < 1e-8f)
                continue;
            axis_ends[axis_index] = m_center + axis_directions[axis_index] * 82.f;
            const float distance = distance_to_segment(mouse, m_center, axis_ends[axis_index]);
            if (pickable && distance < hovered_distance) {
                hovered_distance = distance;
                hovered_axis = axis_index;
            }
        }
    }

    if (m_mode == mode::rotate && rings_changed) {
        m_ring_projection = projection;
        m_ring_projection_valid = true;
    }

    // Plane handles occupy the inner quadrant; the center is a screen-plane handle.
    auto& planes = m_planes;
    for (auto& plane : planes)
        plane.clear();
    if (m_mode == mode::translate) {
        for (int i = 0; i < 3; ++i) {
            const auto pair = rotation_planes[i];
            const auto a = axis_directions[pair[0]], b = axis_directions[pair[1]];
            if (std::abs(a.x * b.y - a.y * b.x) < .2f)
                continue;
            planes[i] = {m_center + a * 22.f + b * 22.f, m_center + a * 38.f + b * 22.f,
                         m_center + a * 38.f + b * 38.f, m_center + a * 22.f + b * 38.f};
            const auto d = mouse - m_center;
            const float det = a.x * b.y - a.y * b.x;
            const float u = (d.x * b.y - d.y * b.x) / det, v = (a.x * d.y - a.y * d.x) / det;
            if (pickable && u >= 19.f && u <= 41.f && v >= 19.f && v <= 41.f)
                hovered_axis = i + 3;
        }
    }
    if (pickable && length(mouse - m_center) < 10.f)
        hovered_axis = 6;

    if (left_just_pressed && hovered_axis >= 0) {
        m_active_axis = hovered_axis;
        m_dragging = true;
        m_drag_start_mouse = mouse;
        m_axes = axis_vectors;
        m_translation = {};
        m_scale_amount = 0.f;
        m_start_position = position;
        m_start_scales = target->get_scale();
        m_start_world = target->get_world_model_matrix();
        commons::transform local(target->get_position(), target->get_rotation(), m_start_scales);
        local.rig_joint_id = target->rig_joint_id;
        const auto local_matrix = local.get_world_model_matrix();
        if (m_mode != mode::translate && std::abs(glm::determinant(local_matrix)) < 1e-8f) {
            m_dragging = false;
            m_active_axis = -1;
            return false;
        }
        const auto parent = std::abs(glm::determinant(local_matrix)) > 1e-8f
                                ? m_start_world * glm::inverse(local_matrix)
                                : glm::mat4(1.f);
        if (m_mode != mode::translate && std::abs(glm::determinant(parent)) < 1e-8f) {
            m_dragging = false;
            m_active_axis = -1;
            return false;
        }
        m_parent_inverse = std::abs(glm::determinant(parent)) > 1e-8f ? glm::inverse(parent) : glm::mat4(1.f);
        if ((m_mode == mode::translate || m_mode == mode::scale) && m_active_axis < 3) {
            m_drag_axis_screen = axis_directions[m_active_axis];
            m_drag_pixels_per_unit = pixels_per_unit[m_active_axis];
        }
        if (m_mode == mode::rotate) {
            m_free_motion = {};
            m_rotation_angle = m_applied_rotation_angle = 0.f;
            m_rotation_radius = m_active_axis < 3 ? ring_radii[m_active_axis] : ring_radius;
            m_rotation_plane_valid =
                rotation_angle(camera, viewport, mouse, position, axis_vectors,
                               m_active_axis < 3 ? m_active_axis : 2, m_last_mouse_angle) &&
                m_active_axis < 3;
            if (!m_rotation_plane_valid) {
                // Edge-on rings have no unique ray/plane intersection. Use the
                // tangent of the nearest rendered segment as a stable fallback.
                const auto& ring = rings[m_active_axis < 3 ? m_active_axis : 2];
                float nearest = 1e10f;
                for (std::size_t i = 0; i < ring.size(); ++i) {
                    const float distance = length(mouse - ring[i]);
                    if (distance < nearest) {
                        nearest = distance;
                        m_last_mouse_angle = 2.f * pi * i / ring.size();
                        const auto tangent =
                            ring[(i + 1) % ring.size()] - ring[(i + ring.size() - 1) % ring.size()];
                        m_drag_axis_screen = tangent / std::max(length(tangent), 0.01f);
                    }
                }
            }
            m_rotation_start_angle = m_active_axis < 3 ? m_last_mouse_angle : 0.f;
            const auto local_axes = oriented_axes(target->get_rotation());
            glm::mat3 local(1.f);
            for (int i = 0; i < 3; ++i)
                local[i] = glm::vec3(local_axes[i].x, local_axes[i].y, local_axes[i].z);
            m_rotation_start = target->rig_joint_id.empty()
                                   ? glm::quat_cast(local)
                                   : glm::quat(glm::radians(glm::vec3(target->rotation.x, target->rotation.y,
                                                                      target->rotation.z)));
            m_rotation_parent = orientation(glm::inverse(m_parent_inverse));
        }
    }

    if (m_dragging && left_down && m_active_axis >= 0 && !left_just_pressed) {
        const bool fine =
            bgui::get_pressed(bgui::input_key::left_shift) || bgui::get_pressed(bgui::input_key::right_shift);
        const bool snap = bgui::get_pressed(bgui::input_key::left_control) ||
                          bgui::get_pressed(bgui::input_key::right_control);
        const float precision = fine ? .1f : 1.f;
        const auto quantize = [snap](float value, float step) {
            return snap ? std::round(value / step) * step : value;
        };
        const auto movement = left_just_pressed ? bgui::vec2{} : mouse - m_drag_start_mouse;
        if (m_mode == mode::translate) {
            bgui::vec3 delta{};
            if (m_active_axis < 3 && m_drag_pixels_per_unit > 1e-8f) {
                const auto axis = m_axes[m_active_axis];
                const glm::vec3 world_axis(axis.x, axis.y, axis.z);
                const auto view_normal = glm::normalize(glm::vec3(glm::inverse(camera.viewMatrix)[2]));
                const auto normal = view_normal - world_axis * glm::dot(view_normal, world_axis);
                glm::vec3 previous, current;
                if (glm::length(normal) > 1e-5f &&
                    plane_point(camera, viewport, m_drag_start_mouse, m_start_position,
                                glm::normalize(normal), previous) &&
                    plane_point(camera, viewport, mouse, m_start_position, glm::normalize(normal), current)) {
                    delta = axis * glm::dot(current - previous, world_axis);
                } else {
                    delta = axis * (dot(movement, m_drag_axis_screen) / m_drag_pixels_per_unit);
                }
            } else if (m_active_axis >= 3) {
                auto normal = glm::normalize(glm::vec3(glm::inverse(camera.viewMatrix)[2]));
                if (m_active_axis < 6) {
                    const auto n = m_axes[m_active_axis - 3];
                    normal = {n.x, n.y, n.z};
                }
                glm::vec3 a, b;
                if (plane_point(camera, viewport, m_drag_start_mouse, m_start_position, normal, a) &&
                    plane_point(camera, viewport, mouse, m_start_position, normal, b)) {
                    const auto difference = b - a;
                    delta = {difference.x, difference.y, difference.z};
                }
            }
            m_translation += delta * precision;
            bgui::vec3 result{};
            for (int i = 0; i < 3; ++i) {
                const auto a = m_axes[i];
                const float value = m_translation.x * a.x + m_translation.y * a.y + m_translation.z * a.z;
                result += a * quantize(value, .5f);
            }
            target->set_world_position(m_start_position + result);
            m_drag_start_mouse = mouse;
        } else if (m_mode == mode::scale) {
            m_scale_amount +=
                (m_active_axis < 3 ? dot(movement, m_drag_axis_screen) : movement.x - movement.y) *
                precision / 82.f;
            auto scale = m_start_scales;
            const float factor = std::max(.001f, 1.f + quantize(m_scale_amount, .1f));
            if (m_active_axis < 3)
                scale[m_active_axis] *= factor;
            else
                scale = scale * factor;
            if (!m_local && m_active_axis < 3) {
                glm::vec3 factors(1.f);
                factors[m_active_axis] = factor;
                const glm::vec3 pivot(m_start_position.x, m_start_position.y, m_start_position.z);
                const auto result = m_parent_inverse * glm::translate(glm::mat4(1.f), pivot) *
                                    glm::scale(glm::mat4(1.f), factors) *
                                    glm::translate(glm::mat4(1.f), -pivot) * m_start_world;
                glm::vec3 position, scaling, skew;
                glm::vec4 perspective;
                glm::quat rotation;
                if (glm::decompose(result, scaling, rotation, position, skew, perspective)) {
                    float x, y, z;
                    glm::extractEulerAngleXYZ(glm::mat4_cast(glm::normalize(rotation)), x, y, z);
                    target->set_position({position.x, position.y, position.z});
                    const auto euler =
                        target->rig_joint_id.empty() ? glm::vec3(x, y, z) : glm::eulerAngles(rotation);
                    target->set_rotation(
                        {glm::degrees(euler.x), glm::degrees(euler.y), glm::degrees(euler.z)});
                    target->set_scale({scaling.x, scaling.y, scaling.z});
                }
            } else
                target->set_scale(scale);
            m_drag_start_mouse = mouse;
        } else if (m_mode == mode::rotate && !left_just_pressed) {
            float angle = m_last_mouse_angle;
            float delta = 0.f;
            if (m_rotation_plane_valid) {
                if (rotation_angle(camera, viewport, mouse, position, m_axes,
                                   m_active_axis < 3 ? m_active_axis : 2, angle)) {
                    delta = angle - m_last_mouse_angle;
                    if (delta > pi)
                        delta -= 2.f * pi;
                    if (delta < -pi)
                        delta += 2.f * pi;
                    m_last_mouse_angle = angle;
                }
            } else if (!left_just_pressed) {
                delta = dot(mouse - m_drag_start_mouse, m_drag_axis_screen) / 74.f;
            }
            m_drag_start_mouse = mouse;
            m_rotation_angle += delta * precision;
            auto axis = m_active_axis < 3 ? m_axes[m_active_axis] : bgui::vec3{};
            if (m_active_axis == 6) {
                const auto view_axis = glm::normalize(glm::vec3(glm::inverse(camera.viewMatrix)[2]));
                axis = {view_axis.x, view_axis.y, view_axis.z};
            }
            m_applied_rotation_angle = quantize(m_rotation_angle, pi / 12.f);
            auto world_delta = glm::angleAxis(m_applied_rotation_angle, glm::vec3(axis.x, axis.y, axis.z));
            if (m_active_axis == 6) {
                const auto view = glm::inverse(camera.viewMatrix);
                m_free_motion = m_free_motion + movement * precision;
                const auto tangent =
                    glm::vec3(view[1]) * m_free_motion.x + glm::vec3(view[0]) * m_free_motion.y;
                if (glm::length(tangent) > 1e-6f) {
                    const float amount = quantize(length(m_free_motion) / 74.f, pi / 12.f);
                    m_applied_rotation_angle = amount;
                    world_delta = glm::angleAxis(amount, glm::normalize(tangent));
                }
            }
            const auto local = glm::normalize(glm::inverse(m_rotation_parent) * world_delta *
                                              m_rotation_parent * m_rotation_start);
            // Transform stores Rx * Ry * Rz; glm::eulerAngles uses a different order.
            float x, y, z;
            glm::extractEulerAngleXYZ(glm::mat4_cast(local), x, y, z);
            const auto euler = target->rig_joint_id.empty() ? glm::vec3(x, y, z) : glm::eulerAngles(local);
            target->set_rotation({glm::degrees(euler.x), glm::degrees(euler.y), glm::degrees(euler.z)});
        }
    }

    auto& draw_list = bgui::get_draw_list();
    const draw_state drawing{projection, m_mode, hovered_axis, draw_list.get_clip_rect(),
                             draw_list.has_clip_rect()};
    if (!m_dragging && m_draw_cache_valid && drawing == m_cached_draw_state &&
        visible_regions == m_draw_regions) {
        draw_list.append_vertices(m_cached_vertices);
        return false;
    }
    m_draw_cache_valid = false;
    const auto vertices_begin = draw_list.get_vertices().size();
    const auto previous_color = draw_list.get_color();
    if (m_mode == mode::translate)
        for (int i = 0; i < 3; ++i) {
            auto color = axis_colors[i];
            color.w = .3f;
            if (hovered_axis == i + 3 || (m_dragging && m_active_axis == i + 3))
                color = {1.f, .86f, .28f, .5f};
            draw_list.set_color(color);
            if (!planes[i].empty())
                add_clipped_polygon(draw_list, visible_regions, planes[i]);
        }
    for (int axis_index = 0; axis_index < 3; ++axis_index) {
        const bool highlighted = axis_index == hovered_axis || (m_dragging && axis_index == m_active_axis);
        auto color = axis_colors[axis_index];
        if (highlighted)
            color = {1.f, 0.86f, 0.28f, 1.f};
        draw_list.set_color(color);

        if (m_mode == mode::rotate) {
            const auto& ring = rings[axis_index];
            const auto pair = rotation_planes[axis_index];
            for (std::size_t i = 0; i < ring.size(); ++i) {
                const auto offset = axis_vectors[pair[0]] * circle[i].x + axis_vectors[pair[1]] * circle[i].y;
                const auto depth = camera.viewMatrix * glm::vec4(offset.x, offset.y, offset.z, 0.f);
                auto segment_color = color;
                if (depth.z < 0.f && !highlighted)
                    segment_color.w = .18f;
                draw_list.set_color(segment_color);
                add_clipped_line(draw_list, visible_regions, m_line_vertices, ring[i],
                                 ring[(i + 1) % ring.size()], highlighted ? 4.f : 2.5f);
            }
            continue;
        }

        if (pixels_per_unit[axis_index] < 1e-8f)
            continue;
        const auto end = axis_ends[axis_index];
        const auto cone_base = end - axis_directions[axis_index] * 14.f;
        add_clipped_line(draw_list, visible_regions, m_line_vertices, m_center,
                         m_mode == mode::translate ? cone_base : end,
                         highlighted ? 5.f : 3.5f);
        const auto projected_axis = [&](int i) {
            return axis_directions[i] *
                   std::min(pixels_per_unit[i] / std::max(pixels_per_world, 1e-8f), 1.5f);
        };
        const auto plane = rotation_planes[axis_index];
        if (m_mode == mode::translate) {
            const auto base = cone_base;
            const auto u = projected_axis(plane[0]) * 5.f;
            const auto v = projected_axis(plane[1]) * 5.f;
            for (int i = 0; i < 12; ++i) {
                const auto a = circle[i * 8], b = circle[((i + 1) * 8) % circle.size()];
                add_clipped_polygon(draw_list, visible_regions,
                                    {end, base + u * a.x + v * a.y, base + u * b.x + v * b.y});
            }
        } else {
            std::array<bgui::vec2, 8> corners{};
            for (int i = 0; i < 8; ++i) {
                corners[i] = end;
                for (int j = 0; j < 3; ++j)
                    corners[i] = corners[i] + projected_axis(j) * ((i & (1 << j)) ? 5.f : -5.f);
            }
            for (int i = 0; i < 3; ++i) {
                const auto a = axis_vectors[i];
                const auto depth = camera.viewMatrix * glm::vec4(a.x, a.y, a.z, 0.f);
                const int side = depth.z >= 0.f ? 1 << i : 0;
                const auto pair = rotation_planes[i];
                const int u = 1 << pair[0], v = 1 << pair[1];
                draw_list.set_color(color);
                add_clipped_polygon(
                    draw_list, visible_regions,
                    {corners[side], corners[side | u], corners[side | u | v], corners[side | v]});
            }
        }
    }
    if (m_dragging && m_mode == mode::rotate && m_active_axis >= 0) {
        bgui::vec3 first_axis, second_axis;
        if (m_active_axis < 3) {
            const auto plane = rotation_planes[m_active_axis];
            first_axis = m_axes[plane[0]];
            second_axis = m_axes[plane[1]];
        } else {
            const auto inverse_view = glm::inverse(camera.viewMatrix);
            first_axis = {inverse_view[0].x, inverse_view[0].y, inverse_view[0].z};
            second_axis = {inverse_view[1].x, inverse_view[1].y, inverse_view[1].z};
        }
        const auto clock_point = [&](float angle, bgui::vec2& projected) {
            return project(camera, viewport,
                           position + first_axis * (std::cos(angle) * m_rotation_radius) +
                               second_axis * (std::sin(angle) * m_rotation_radius),
                           projected);
        };
        // Triangle fan keeps each filled primitive convex, including angles >180°.
        const float sweep = std::clamp(m_applied_rotation_angle, -2.f * pi, 2.f * pi);
        const int steps = std::max(1, static_cast<int>(std::ceil(std::abs(sweep) * 24.f / pi)));
        bgui::vec2 previous;
        if (clock_point(m_rotation_start_angle, previous)) {
            const auto first = previous;
            for (int i = 1; i <= steps; ++i) {
                bgui::vec2 next;
                if (!clock_point(m_rotation_start_angle + sweep * i / steps, next))
                    break;
                draw_list.set_color({1.f, 0.86f, 0.28f, 0.22f});
                add_clipped_polygon(draw_list, visible_regions, {m_center, previous, next});
                draw_list.set_color({1.f, 0.86f, 0.28f, 1.f});
                add_clipped_line(draw_list, visible_regions, m_line_vertices, previous, next, 3.f);
                previous = next;
            }
            draw_list.set_color({1.f, 0.86f, 0.28f, 1.f});
            add_clipped_line(draw_list, visible_regions, m_line_vertices, m_center, first, 2.f);
            bgui::vec2 hand;
            if (clock_point(m_rotation_start_angle + m_applied_rotation_angle, hand))
                add_clipped_line(draw_list, visible_regions, m_line_vertices, m_center, hand, 3.f);
        }
    }
    draw_list.set_color(hovered_axis == 6 || (m_dragging && m_active_axis == 6)
                            ? bgui::vec4{1.f, .86f, .28f, 1.f}
                            : bgui::vec4{1.f, 1.f, 1.f, 1.f});
    auto& center_marker = m_center_marker;
    center_marker.clear();
    const int center_segments = m_mode == mode::scale ? 4 : 16;
    center_marker.reserve(16);
    for (int index = 0; index < center_segments; ++index) {
        const float angle = 2.f * pi * static_cast<float>(index) / center_segments +
                            (m_mode == mode::scale ? pi * .25f : 0.f);
        center_marker.push_back({m_center.x + std::cos(angle) * 4.f, m_center.y + std::sin(angle) * 4.f});
    }
    add_clipped_polygon(draw_list, visible_regions, center_marker);
    draw_list.set_color(previous_color);
    if (!m_dragging) {
        const auto& vertices = draw_list.get_vertices();
        m_cached_vertices.assign(vertices.begin() + vertices_begin, vertices.end());
        m_cached_draw_state = drawing;
        m_draw_regions = visible_regions;
        m_draw_cache_valid = true;
    }
    (void)mouse_delta;
    return m_dragging && left_down;
}
