#include "profiling/profiler.hpp"
#include "systems/rig_entities.hpp"
#include <filesystem>
#include "systems/render_system.hpp"

#include <chrono>
#include <array>
#include <algorithm>
#include <cmath>
#include <limits>
#include <optional>
#include <glm/gtc/matrix_transform.hpp>
#include <glm/gtc/type_ptr.hpp>

#include "components/camera.hpp"
#include "components/directional_light.hpp"
#include "components/point_light.hpp"
#include "components/spot_light.hpp"
#include "components/renderer.hpp"
#include "components/terrain.hpp"
#include "components/physics.hpp"
#include "components/transform.hpp"
#include "debugging/debug.hpp"
#include "glad.h"

#include <memory>
#include <unordered_map>
#include <utility>
#include <vector>

using namespace COMMONS_NS;

namespace {
bool batchable_material(const material& material) {
    // Units 14 and 15 belong to the shadow passes.
    return material.textures.size() <= 14 &&
        std::all_of(material.textures.begin(), material.textures.end(), [](const auto& entry) {
            return entry.first.starts_with("tex_");
        }) &&
        std::all_of(material.uniforms.begin(), material.uniforms.end(), [](const auto& entry) {
            const auto& name = entry.first;
            return name == "uvMundo" || name.starts_with("material.") || name.starts_with("use_tex_");
        });
}

float finite_clamp(float value, float fallback, float low, float high) {
    return std::isfinite(value) ? std::clamp(value, low, high) : fallback;
}

std::array<glm::vec4,6> extract_frustum_planes(const glm::mat4& clip) {
    const auto rows=glm::transpose(clip);
    std::array<glm::vec4,6> planes{rows[3]+rows[0],rows[3]-rows[0],rows[3]+rows[1],
        rows[3]-rows[1],rows[3]+rows[2],rows[3]-rows[2]};
    for(auto& p:planes) p/=glm::length(glm::vec3(p));
    return planes;
}

bool sphere_in_frustum(const glm::vec3& center,float radius,const std::array<glm::vec4,6>& planes) {
    return std::none_of(planes.begin(),planes.end(),[&](glm::vec4 p) {
        return glm::dot(glm::vec3(p),center)+p.w < -radius;
    });
}

std::pair<glm::vec3, float> model_bounds_in_world_space(const renderer& renderer_component, const transform& transform_component) {
    bool instanced = false;
    if (renderer_component.m_modelo)
        for (const auto& mesh : renderer_component.m_modelo->meshes) instanced |= !mesh.instances().empty();
    if (instanced) {
        glm::vec3 low{std::numeric_limits<float>::infinity()}, high{-std::numeric_limits<float>::infinity()};
        const auto parent = transform_component.get_world_model_matrix();
        for (const auto& mesh : renderer_component.m_modelo->meshes) {
            if (mesh.vertices().empty()) continue;
            const auto& midpoint = mesh.local_bounds().center;
            const auto& half = mesh.local_bounds().half_extent;
            const auto extend = [&](const glm::mat4& matrix) {
                const auto center = glm::vec3(matrix * glm::vec4(midpoint, 1.f));
                const auto extent = glm::abs(glm::vec3(matrix[0])) * half.x +
                    glm::abs(glm::vec3(matrix[1])) * half.y + glm::abs(glm::vec3(matrix[2])) * half.z;
                low = glm::min(low, center - extent);
                high = glm::max(high, center + extent);
            };
            if (mesh.instances().empty()) extend(parent);
            else for (const auto& instance : mesh.instances()) {
                const auto pose = instance.get_world_model_matrix();
                extend(renderer_component.local_instances ? parent * pose : pose);
            }
        }
        if (std::isfinite(low.x)) return {(low+high)*.5f,glm::length(high-low)*.5f};
    }
    glm::vec3 minimum{std::numeric_limits<float>::infinity()};
    glm::vec3 maximum{-std::numeric_limits<float>::infinity()};
    bool has_vertices = false;

    if (renderer_component.m_modelo) {
        for (const auto& mesh : renderer_component.m_modelo->meshes) {
            BUBBLE_COUNTER("cull_vertices_visited",mesh.vertices().size());
            for (const auto& vertex : mesh.vertices()) {
                const glm::vec3 position{vertex.position.x, vertex.position.y, vertex.position.z};
                minimum = glm::min(minimum, position);
                maximum = glm::max(maximum, position);
                has_vertices = true;
            }
        }
    }

    if (!has_vertices) {
        const auto position = transform_component.get_world_position();
        const glm::vec3 world_center{position.x, position.y, position.z};
        return {world_center, 0.f};
    }

    const glm::vec3 local_center = (minimum + maximum) * 0.5f;
    const auto world = transform_component.get_world_model_matrix();
    const glm::vec4 world_center = world * glm::vec4(local_center, 1.f);

    float radius = 0.f;
    for (const auto& mesh : renderer_component.m_modelo->meshes) {
        BUBBLE_COUNTER("cull_vertices_visited",mesh.vertices().size());
        for (const auto& vertex : mesh.vertices()) {
            const glm::vec3 position{vertex.position.x, vertex.position.y, vertex.position.z};
            const float distance = glm::length(glm::mat3(world) * (position - local_center));
            radius = std::max(radius, distance);
        }
    }

    return {glm::vec3(world_center), radius};
}
}

render_system::~render_system() {
    // Systems may outlive the window during application shutdown.
    if (glad_glGetString && glGetString(GL_VERSION)) {
        for (const auto& buffers : m_camera_buffers) {
            const GLuint textures[] = {buffers.depth, buffers.mask, buffers.color};
            glDeleteTextures(3, textures);
            if (buffers.mask_fbo) glDeleteFramebuffers(1, &buffers.mask_fbo);
        }
        if (m_fullscreen_vao) glDeleteVertexArrays(1, &m_fullscreen_vao);
        for (auto* map : {&m_directional_shadow, &m_spot_shadow}) {
            if (map->texture) glDeleteTextures(1, &map->texture);
            if (map->fbo) glDeleteFramebuffers(1, &map->fbo);
        }
    }
}

bool render_system::prepare_depth_map(depth_map& map, int width, int height) {
    if (map.fbo && map.width == width && map.height == height) return true;
    GLint max_texture_size;
    glGetIntegerv(GL_MAX_TEXTURE_SIZE, &max_texture_size);
    if (width <= 0 || height <= 0 || width > max_texture_size || height > max_texture_size)
        return false;
    GLint framebuffer, read_framebuffer, texture;
    glGetIntegerv(GL_DRAW_FRAMEBUFFER_BINDING, &framebuffer);
    glGetIntegerv(GL_READ_FRAMEBUFFER_BINDING, &read_framebuffer);
    glGetIntegerv(GL_TEXTURE_BINDING_2D, &texture);
    if (!map.fbo) glGenFramebuffers(1, &map.fbo);
    if (!map.texture) glGenTextures(1, &map.texture);
    glBindTexture(GL_TEXTURE_2D, map.texture);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_DEPTH_COMPONENT24, width, height,
        0, GL_DEPTH_COMPONENT, GL_FLOAT, nullptr);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_BORDER);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_BORDER);
    const float border[] = {1, 1, 1, 1};
    glTexParameterfv(GL_TEXTURE_2D, GL_TEXTURE_BORDER_COLOR, border);
    glBindFramebuffer(GL_FRAMEBUFFER, map.fbo);
    glFramebufferTexture2D(GL_DRAW_FRAMEBUFFER, GL_DEPTH_ATTACHMENT, GL_TEXTURE_2D, map.texture, 0);
    glDrawBuffer(GL_NONE);
    glReadBuffer(GL_NONE);
    const bool complete = glCheckFramebufferStatus(GL_DRAW_FRAMEBUFFER) == GL_FRAMEBUFFER_COMPLETE;
    glBindFramebuffer(GL_DRAW_FRAMEBUFFER, framebuffer);
    glBindFramebuffer(GL_READ_FRAMEBUFFER, read_framebuffer);
    glBindTexture(GL_TEXTURE_2D, texture);
    if (!complete) {
        glDeleteTextures(1, &map.texture);
        glDeleteFramebuffers(1, &map.fbo);
        map.texture = map.fbo = 0;
    }
    map.width = complete ? width : 0;
    map.height = complete ? height : 0;
    return complete;
}

render_system::camera_buffers& render_system::buffers_for_view(int width, int height) {
    auto found = std::ranges::find_if(m_camera_buffers, [&](const auto& buffers) {
        return buffers.width == width && buffers.height == height;
    });
    if (found == m_camera_buffers.end()) {
        found = std::ranges::min_element(m_camera_buffers, {}, &camera_buffers::last_use);
        found->width = width;
        found->height = height;
    }
    found->last_use = ++m_camera_buffer_use;
    return *found;
}

void render_system::apply_camera_shader(const camera& view, const glm::mat4& world_to_view,
    const directional_light& light, const glm::mat4& light_space, bool shadows, bool has_depth,
    camera_buffers& buffers) {
    if (!view.config.post_processing.valid()) return;
    const auto apply_pass = [&](const std::string& fragment) {
        if (fragment.empty()) return;
        const auto path = (std::filesystem::path(view.skybox_asset_root) / fragment).string();
        shader program("ambient_occlusion.vert", path.c_str());
        if (!program.ID) return;
        GLint viewport[4], previous_program, vao, active, texture, read_fb, draw_fb, unpack;
        glGetIntegerv(GL_VIEWPORT, viewport);
        if (viewport[2] <= 0 || viewport[3] <= 0) return;
        glGetIntegerv(GL_CURRENT_PROGRAM, &previous_program);
        glGetIntegerv(GL_VERTEX_ARRAY_BINDING, &vao);
        glGetIntegerv(GL_ACTIVE_TEXTURE, &active);
        glGetIntegerv(GL_READ_FRAMEBUFFER_BINDING, &read_fb);
        glGetIntegerv(GL_DRAW_FRAMEBUFFER_BINDING, &draw_fb);
        glGetIntegerv(GL_PIXEL_UNPACK_BUFFER_BINDING, &unpack);
        glActiveTexture(GL_TEXTURE0); glGetIntegerv(GL_TEXTURE_BINDING_2D, &texture);
        if (!buffers.color) glGenTextures(1, &buffers.color);
        glBindTexture(GL_TEXTURE_2D, buffers.color);
        if (buffers.color_width != viewport[2] || buffers.color_height != viewport[3]) {
            glBindBuffer(GL_PIXEL_UNPACK_BUFFER, 0);
            glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, viewport[2], viewport[3], 0, GL_RGBA, GL_UNSIGNED_BYTE, nullptr);
            glBindBuffer(GL_PIXEL_UNPACK_BUFFER, unpack);
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
            buffers.color_width = viewport[2]; buffers.color_height = viewport[3];
        }
        glBindFramebuffer(GL_READ_FRAMEBUFFER, draw_fb);
        glCopyTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, viewport[0], viewport[1], viewport[2], viewport[3]);
        glBindFramebuffer(GL_READ_FRAMEBUFFER, read_fb);
        const GLenum states[]{GL_DEPTH_TEST, GL_CULL_FACE, GL_STENCIL_TEST, GL_BLEND};
        bool enabled[4];
        for (int i = 0; i < 4; ++i) { enabled[i] = glIsEnabled(states[i]); glDisable(states[i]); }
        if (!m_fullscreen_vao) glGenVertexArrays(1, &m_fullscreen_vao);
        glBindVertexArray(m_fullscreen_vao);
        program.reset_uniforms();
        view.config.post_processing.parameters.apply_uniforms(program);
        program.setFloat("engineTime",std::chrono::duration<float>(std::chrono::steady_clock::now()-m_shader_time_start).count());
        glActiveTexture(GL_TEXTURE1);
        GLint depth_binding;
        glGetIntegerv(GL_TEXTURE_BINDING_2D, &depth_binding);
        glBindTexture(GL_TEXTURE_2D, has_depth ? buffers.depth : 0);
        program.setInt("sceneColor", 0);
        program.setInt("sceneDepth", 1);
        program.setInt("directionalShadowMap", 15);
        program.setBool("hasSceneDepth", has_depth);
        program.setBool("hasDirectionalShadow", shadows);
        const auto current_view_projection = view.projMatriz * world_to_view;
        program.setMat4("inverseViewProjection", glm::value_ptr(glm::inverse(current_view_projection)));
        program.setMat4("viewProjection", glm::value_ptr(current_view_projection));
        program.setMat4("previousViewProjection", glm::value_ptr(view.m_has_previous_view_projection
            ? view.m_previous_view_projection : current_view_projection));
        program.setMat4("directionalLightSpace", glm::value_ptr(light_space));
        program.setVec3("sunDirection", light.direction);
        program.setVec3("sunColor", light.color);
        program.setFloat("sunIntensity", light.intensity);
        program.setVec2("viewportSize", float(viewport[2]), float(viewport[3]));
        glDrawArrays(GL_TRIANGLES, 0, 3);
        for (int i = 0; i < 4; ++i) if (enabled[i]) glEnable(states[i]);
        glUseProgram(previous_program); glBindVertexArray(vao);
        glBindTexture(GL_TEXTURE_2D, depth_binding); glActiveTexture(GL_TEXTURE0);
        glBindTexture(GL_TEXTURE_2D, texture); glActiveTexture(active);
    };
    apply_pass(view.config.post_processing.fragment_shader);
    for (const auto& fragment : view.config.post_processing.fragment_shaders) apply_pass(fragment);
}

bool render_system::capture_camera_depth(camera_buffers& buffers) {
    GLint viewport[4], draw_fb, read_fb, depth_bits = 0, maximum, active, texture, unpack;
    glGetIntegerv(GL_VIEWPORT, viewport);
    glGetIntegerv(GL_DRAW_FRAMEBUFFER_BINDING, &draw_fb);
    glGetIntegerv(GL_READ_FRAMEBUFFER_BINDING, &read_fb);
    glGetIntegerv(GL_MAX_TEXTURE_SIZE, &maximum);
    glGetFramebufferAttachmentParameteriv(GL_DRAW_FRAMEBUFFER, draw_fb ? GL_DEPTH_ATTACHMENT : GL_DEPTH,
        GL_FRAMEBUFFER_ATTACHMENT_DEPTH_SIZE, &depth_bits);
    const int width = viewport[2], height = viewport[3];
    if (depth_bits == 0 || width <= 0 || height <= 0 || width > maximum || height > maximum)
        return false;

    glGetIntegerv(GL_ACTIVE_TEXTURE, &active);
    glActiveTexture(GL_TEXTURE0);
    glGetIntegerv(GL_TEXTURE_BINDING_2D, &texture);
    glGetIntegerv(GL_PIXEL_UNPACK_BUFFER_BINDING, &unpack);
    if (!buffers.depth) glGenTextures(1, &buffers.depth);
    glBindTexture(GL_TEXTURE_2D, buffers.depth);
    if (width != buffers.depth_width || height != buffers.depth_height) {
        glBindBuffer(GL_PIXEL_UNPACK_BUFFER, 0);
        glTexImage2D(GL_TEXTURE_2D, 0, GL_DEPTH_COMPONENT24, width, height, 0,
            GL_DEPTH_COMPONENT, GL_UNSIGNED_INT, nullptr);
        glBindBuffer(GL_PIXEL_UNPACK_BUFFER, unpack);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
        glGetTexLevelParameteriv(GL_TEXTURE_2D, 0, GL_TEXTURE_WIDTH, &buffers.depth_width);
        glGetTexLevelParameteriv(GL_TEXTURE_2D, 0, GL_TEXTURE_HEIGHT, &buffers.depth_height);
    }
    const bool allocated = width == buffers.depth_width && height == buffers.depth_height;
    if (allocated) {
        glBindFramebuffer(GL_READ_FRAMEBUFFER, draw_fb);
        glCopyTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, viewport[0], viewport[1], width, height);
        glBindFramebuffer(GL_READ_FRAMEBUFFER, read_fb);
    }
    glBindTexture(GL_TEXTURE_2D, texture);
    glActiveTexture(active);
    return allocated;
}

void render_system::apply_camera_occlusion(const camera& view, camera_buffers& buffers) {
    const auto& settings = view.config.post_processing;
    if (!settings.valid() || settings.occlusion == ambient_occlusion_mode::off || settings.strength == 0.f)
        return;
    shader program("ambient_occlusion.vert", "ambient_occlusion.frag");
    shader composite("ambient_occlusion.vert", "ambient_occlusion_composite.frag");
    if (!program.ID || !composite.ID) return;

    GLint viewport[4], draw_fb, previous_program, vao, active_texture, texture, mask_binding, unpack;
    glGetIntegerv(GL_VIEWPORT, viewport);
    glGetIntegerv(GL_DRAW_FRAMEBUFFER_BINDING, &draw_fb);
    glGetIntegerv(GL_CURRENT_PROGRAM, &previous_program);
    glGetIntegerv(GL_VERTEX_ARRAY_BINDING, &vao);
    glGetIntegerv(GL_ACTIVE_TEXTURE, &active_texture);
    glActiveTexture(GL_TEXTURE1);
    glGetIntegerv(GL_TEXTURE_BINDING_2D, &mask_binding);
    if (!buffers.mask) glGenTextures(1, &buffers.mask);
    glBindTexture(GL_TEXTURE_2D, buffers.mask);
    const int width = viewport[2], height = viewport[3];
    if (width != buffers.mask_width || height != buffers.mask_height) {
        glGetIntegerv(GL_PIXEL_UNPACK_BUFFER_BINDING, &unpack);
        glBindBuffer(GL_PIXEL_UNPACK_BUFFER, 0);
        glTexImage2D(GL_TEXTURE_2D, 0, GL_R16F, width, height, 0, GL_RED, GL_FLOAT, nullptr);
        glBindBuffer(GL_PIXEL_UNPACK_BUFFER, unpack);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
        glGetTexLevelParameteriv(GL_TEXTURE_2D, 0, GL_TEXTURE_WIDTH, &buffers.mask_width);
        glGetTexLevelParameteriv(GL_TEXTURE_2D, 0, GL_TEXTURE_HEIGHT, &buffers.mask_height);
    }
    if (!buffers.mask_fbo) glGenFramebuffers(1, &buffers.mask_fbo);
    glBindFramebuffer(GL_DRAW_FRAMEBUFFER, buffers.mask_fbo);
    glFramebufferTexture2D(GL_DRAW_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, buffers.mask, 0);
    if (buffers.mask_width != width || buffers.mask_height != height ||
        glCheckFramebufferStatus(GL_DRAW_FRAMEBUFFER) != GL_FRAMEBUFFER_COMPLETE) {
        glBindFramebuffer(GL_DRAW_FRAMEBUFFER, draw_fb);
        glBindTexture(GL_TEXTURE_2D, mask_binding);
        glActiveTexture(active_texture);
        return;
    }
    glBindTexture(GL_TEXTURE_2D, 0);
    glActiveTexture(GL_TEXTURE0);
    glGetIntegerv(GL_TEXTURE_BINDING_2D, &texture);
    glBindTexture(GL_TEXTURE_2D, buffers.depth);
    const bool depth = glIsEnabled(GL_DEPTH_TEST);
    const bool cull = glIsEnabled(GL_CULL_FACE);
    const bool stencil = glIsEnabled(GL_STENCIL_TEST);
    const bool blend = glIsEnabled(GL_BLEND);
    GLint src_rgb, dst_rgb, src_alpha, dst_alpha, equation_rgb, equation_alpha;
    glGetIntegerv(GL_BLEND_SRC_RGB, &src_rgb);
    glGetIntegerv(GL_BLEND_DST_RGB, &dst_rgb);
    glGetIntegerv(GL_BLEND_SRC_ALPHA, &src_alpha);
    glGetIntegerv(GL_BLEND_DST_ALPHA, &dst_alpha);
    glGetIntegerv(GL_BLEND_EQUATION_RGB, &equation_rgb);
    glGetIntegerv(GL_BLEND_EQUATION_ALPHA, &equation_alpha);
    glDisable(GL_DEPTH_TEST);
    glDisable(GL_CULL_FACE);
    glDisable(GL_STENCIL_TEST);
    const bool scissor = glIsEnabled(GL_SCISSOR_TEST);
    glDisable(GL_SCISSOR_TEST);
    glDisable(GL_BLEND);
    glViewport(0, 0, width, height);

    if (!m_fullscreen_vao) glGenVertexArrays(1, &m_fullscreen_vao);
    glBindVertexArray(m_fullscreen_vao);
    program.use();
    program.setInt("sceneDepth", 0);
    program.setVec2("viewportSize", static_cast<float>(width), static_cast<float>(height));
    program.setInt("mode", static_cast<int>(settings.occlusion));
    program.setFloat("radius", settings.radius);
    program.setMat4("projection", glm::value_ptr(view.projMatriz));
    const auto inverse = glm::inverse(view.projMatriz);
    program.setMat4("inverseProjection", glm::value_ptr(inverse));
    glDrawArrays(GL_TRIANGLES, 0, 3);

    glBindFramebuffer(GL_DRAW_FRAMEBUFFER, draw_fb);
    glViewport(viewport[0], viewport[1], width, height);
    if (scissor) glEnable(GL_SCISSOR_TEST);
    glActiveTexture(GL_TEXTURE1);
    glBindTexture(GL_TEXTURE_2D, buffers.mask);
    glEnable(GL_BLEND);
    glBlendEquation(GL_FUNC_ADD);
    glBlendFuncSeparate(GL_ZERO, GL_SRC_COLOR, GL_ZERO, GL_ONE);
    composite.use();
    composite.setInt("sceneDepth", 0);
    composite.setInt("occlusionMask", 1);
    composite.setFloat("radius", settings.radius);
    composite.setFloat("strength", settings.strength);
    composite.setMat4("inverseProjection", glm::value_ptr(inverse));
    glDrawArrays(GL_TRIANGLES, 0, 3);

    glBlendEquationSeparate(equation_rgb, equation_alpha);
    glBlendFuncSeparate(src_rgb, dst_rgb, src_alpha, dst_alpha);
    if (!blend) glDisable(GL_BLEND);
    if (depth) glEnable(GL_DEPTH_TEST);
    if (cull) glEnable(GL_CULL_FACE);
    if (stencil) glEnable(GL_STENCIL_TEST);
    glUseProgram(previous_program);
    glBindVertexArray(vao);
    glBindTexture(GL_TEXTURE_2D, mask_binding);
    glActiveTexture(GL_TEXTURE0);
    glBindTexture(GL_TEXTURE_2D, texture);
    glActiveTexture(active_texture);
}

void render_system::setup(const std::shared_ptr<ecs>&) {
}

void render_system::update(const std::shared_ptr<ecs>& reg) { render(reg,nullptr,0,{}); }

void render_system::render_view(const std::shared_ptr<ecs>& reg, camera& view,
    std::uint32_t replacement_entity, std::shared_ptr<renderer> replacement) {
    render_view(reg, view, replacement_entity, std::move(replacement), {});
}

void render_system::render_view(const std::shared_ptr<ecs>& reg, camera& view,
    std::uint32_t replacement_entity, std::shared_ptr<renderer> replacement,
    const std::shared_ptr<transform>& replacement_transform) {
    struct state_guard {
        GLint draw_fb,read_fb,renderbuffer,viewport[4],program,vao,array_buffer,active,depth_func,scissor[4];
        std::array<GLint,16> textures{},cubemaps{};
        GLboolean depth,blend,cull,scissor_test,srgb,depth_mask,color_mask[4];
        GLfloat clear_color[4];
        state_guard() {
            glGetIntegerv(GL_DRAW_FRAMEBUFFER_BINDING,&draw_fb);glGetIntegerv(GL_READ_FRAMEBUFFER_BINDING,&read_fb);
            glGetIntegerv(GL_RENDERBUFFER_BINDING, &renderbuffer);
            glGetIntegerv(GL_VIEWPORT,viewport);glGetIntegerv(GL_CURRENT_PROGRAM,&program);glGetIntegerv(GL_VERTEX_ARRAY_BINDING,&vao);
            glGetIntegerv(GL_ARRAY_BUFFER_BINDING,&array_buffer);glGetIntegerv(GL_ACTIVE_TEXTURE,&active);glGetIntegerv(GL_DEPTH_FUNC,&depth_func);
            glGetIntegerv(GL_SCISSOR_BOX,scissor);glGetFloatv(GL_COLOR_CLEAR_VALUE,clear_color);
            glGetBooleanv(GL_DEPTH_WRITEMASK,&depth_mask);glGetBooleanv(GL_COLOR_WRITEMASK,color_mask);
            depth=glIsEnabled(GL_DEPTH_TEST);blend=glIsEnabled(GL_BLEND);cull=glIsEnabled(GL_CULL_FACE);
            scissor_test=glIsEnabled(GL_SCISSOR_TEST);srgb=glIsEnabled(GL_FRAMEBUFFER_SRGB);
            for(unsigned i=0;i<16;++i) { glActiveTexture(GL_TEXTURE0+i);glGetIntegerv(GL_TEXTURE_BINDING_2D,&textures[i]);glGetIntegerv(GL_TEXTURE_BINDING_CUBE_MAP,&cubemaps[i]); }
            glActiveTexture(active);
        }
        ~state_guard() {
            glBindFramebuffer(GL_DRAW_FRAMEBUFFER,draw_fb);glBindFramebuffer(GL_READ_FRAMEBUFFER,read_fb);glViewport(viewport[0],viewport[1],viewport[2],viewport[3]);
            glBindRenderbuffer(GL_RENDERBUFFER, renderbuffer);
            glUseProgram(program);glBindVertexArray(vao);glBindBuffer(GL_ARRAY_BUFFER,array_buffer);glDepthFunc(depth_func);glDepthMask(depth_mask);
            glColorMask(color_mask[0],color_mask[1],color_mask[2],color_mask[3]);glClearColor(clear_color[0],clear_color[1],clear_color[2],clear_color[3]);
            glScissor(scissor[0],scissor[1],scissor[2],scissor[3]);
            const auto restore=[](GLenum cap,bool enabled){ if(enabled)glEnable(cap);else glDisable(cap); };
            restore(GL_DEPTH_TEST,depth);restore(GL_BLEND,blend);restore(GL_CULL_FACE,cull);restore(GL_SCISSOR_TEST,scissor_test);restore(GL_FRAMEBUFFER_SRGB,srgb);
            for(unsigned i=0;i<16;++i) { glActiveTexture(GL_TEXTURE0+i);glBindTexture(GL_TEXTURE_2D,textures[i]);glBindTexture(GL_TEXTURE_CUBE_MAP,cubemaps[i]); }
            glActiveTexture(active);
        }
    } guard;
    glDisable(GL_SCISSOR_TEST);glDisable(GL_BLEND);glColorMask(GL_TRUE,GL_TRUE,GL_TRUE,GL_TRUE);
    render(reg, &view, replacement_entity, replacement, replacement_transform);
}

void render_system::render(const std::shared_ptr<ecs>& reg, camera* explicit_view,
    std::uint32_t replacement_entity, const std::shared_ptr<renderer>& replacement,
    const std::shared_ptr<transform>& replacement_transform) {
    bubble::profile_context_scope render_context(m_profile_view.c_str(),"Render");
    BUBBLE_PROFILE("Render", "Render");
    bubble::gpu_scope gpu_profile(m_profile_gpu);
    const auto start_time = std::chrono::steady_clock::now();
    m_last_camera_count = 0;
    m_last_rendered_entity_count = 0;

    if (!reg) {
        m_last_render_time_ms = 0.0;
        return;
    }

    { BUBBLE_PROFILE("Render rig synchronization", "Render"); synchronize_rig_entities(*reg); }

    directional_light global_direction_light{
        {-0.2f, -1.0f, -0.3f},
        bgui::vec3(0.15f),
        bgui::vec3(1.0f),
        1.0f
    };
    global_direction_light.shadows = false; // No shadow pass for the implicit fallback light.
    reg->cada<directional_light>([&](const uint32_t light_entity) {
        if (reg->has<camera>(light_entity))
            return;
        if (auto light = reg->get<directional_light>(light_entity)) {
            global_direction_light = *light;
            global_direction_light.direction = light->get_world_direction();
        }
    });

    std::vector<point_light> point_lights;
    reg->cada<point_light>([&](const uint32_t light_entity) {
        if (auto light = reg->get<point_light>(light_entity))
            point_lights.push_back(*light);
    });

    std::vector<spot_light> spot_lights;
    reg->cada<spot_light>([&](const uint32_t light_entity) {
        if (auto light = reg->get<spot_light>(light_entity)) {
            auto world_light = *light;
            world_light.position = light->get_world_position();
            world_light.direction = light->get_world_direction();
            spot_lights.push_back(std::move(world_light));
        }
    });

    using renderable = std::pair<std::shared_ptr<renderer>, std::shared_ptr<transform>>;
    std::vector<renderable> renderables;
    std::unordered_map<const model*, bool> available_models;
    {
        bubble::profile_context_scope phase(nullptr,"Preparation");
        BUBBLE_PROFILE("Render preparation", "Render");
        reg->cada<renderer, transform>([&](const uint32_t render_entity) {
            const bool replace = render_entity == replacement_entity;
            renderables.emplace_back(
                replace && replacement ? replacement : reg->get<renderer>(render_entity),
                replace && replacement_transform ? replacement_transform : reg->get<transform>(render_entity)
            );
        });

        for (const auto& [render_component, transform_component] : renderables) {
            (void)transform_component;
            if (render_component && render_component->m_modelo &&
                !available_models.contains(render_component->m_modelo))
            {
                BUBBLE_COUNTER("source_checks",1);
                available_models.emplace(render_component->m_modelo, render_component->m_modelo->source_available());
            }
        }

    }

    for (const auto& [visual, pose] : renderables) {
        if (!visual || !visual->foliage || !pose || !visual->visible) continue;
        std::optional<glm::vec3> player;
        const auto id=visual->foliage->settings().player;
        if (id) if (const auto target=reg->get<transform>(id)) {
            const auto p=target->get_world_position();
            const auto inverse=glm::inverse(pose->get_world_model_matrix());
            const auto local=inverse*glm::vec4(p.x,p.y,p.z,1);
            if (std::isfinite(local.x) && std::isfinite(local.y) && std::isfinite(local.z)) player=glm::vec3(local);
        }
        visual->foliage->prepare(std::chrono::duration<double>(start_time-m_shader_time_start).count(), player);
    }

    glm::vec3 foliage_shadow_eye{};
    const auto draw_depth = [&](const depth_map& map, const glm::mat4& matrix, int x, int y,
                                int width, int height, const std::vector<renderable>& geometry, const char* detail) {
        bubble::profile_context_scope shadow_context(nullptr,detail);
        BUBBLE_PROFILE("Shadows", "Render");
        bubble::gpu_scope gpu_shadows(m_profile_shadows);
        GLint framebuffer, viewport[4], depth_function, scissor_box[4], vertex_array, array_buffer, program;
        GLboolean depth_mask;
        const bool depth_test = glIsEnabled(GL_DEPTH_TEST);
        const bool scissor = glIsEnabled(GL_SCISSOR_TEST);
        const bool cull = glIsEnabled(GL_CULL_FACE);
        glGetIntegerv(GL_SCISSOR_BOX, scissor_box);
        glGetIntegerv(GL_VERTEX_ARRAY_BINDING, &vertex_array);
        glGetIntegerv(GL_CURRENT_PROGRAM, &program);
        glGetIntegerv(GL_ARRAY_BUFFER_BINDING, &array_buffer);
        glGetIntegerv(GL_DRAW_FRAMEBUFFER_BINDING, &framebuffer);
        glGetIntegerv(GL_VIEWPORT, viewport);
        glGetIntegerv(GL_DEPTH_FUNC, &depth_function);
        glGetBooleanv(GL_DEPTH_WRITEMASK, &depth_mask);
        glBindFramebuffer(GL_DRAW_FRAMEBUFFER, map.fbo);
        glViewport(x, y, width, height);
        glEnable(GL_DEPTH_TEST);
        glDepthMask(GL_TRUE);
        glDepthFunc(GL_LESS);
        glDisable(GL_CULL_FACE); // Thin and double-sided surfaces can cast shadows.
        glEnable(GL_SCISSOR_TEST);
        glScissor(x, y, width, height);
        glClear(GL_DEPTH_BUFFER_BIT);
        glDisable(GL_SCISSOR_TEST);
        shader depth_shader("shadow.vert", "shadow.frag");
        depth_shader.use();
        depth_shader.setMat4("lightSpaceMatrix", glm::value_ptr(matrix));
        const auto shadow_frustum=extract_frustum_planes(matrix);
        BUBBLE_COUNTER("shadow_casters",0);
        for (const auto& [renderer, transform] : geometry) {
            if (!renderer || !transform || !renderer->visible || !renderer->m_modelo ||
                !available_models.at(renderer->m_modelo) || !renderer->cast_shadows || renderer->particle_layer) continue;
            BUBBLE_COUNTER("shadow_casters",1);
            const auto model_matrix = transform->get_model_matrix();
            const auto* instance_parent = renderer->local_instances ? &model_matrix : nullptr;
            if (renderer->foliage) {
                shader foliage_shader("foliage.vert", "foliage_shadow.frag");
                foliage_shader.use();
                const glm::mat4 identity{1};
                foliage_shader.setMat4("view",glm::value_ptr(identity));
                foliage_shader.setMat4("projection",glm::value_ptr(matrix));
                foliage_shader.setFloat("engineTime",std::chrono::duration<float>(start_time-m_shader_time_start).count());
                const glm::vec3 eye=foliage_shadow_eye;
                for (std::size_t i=0;i<renderer->m_modelo->meshes.size();++i) {
                    material_binding material(renderer->m_modelo->meshes[i].material_configuration(),foliage_shader);
                    renderer->foliage->draw(renderer->m_modelo->meshes[i],i,foliage_shader,
                        transform->get_world_model_matrix(),matrix,eye,true);
                }
                continue;
            }

            for (auto& mesh : renderer->m_modelo->meshes) {
                if (mesh.isOverlayed()) continue;
                if (!mesh.isLoaded()) mesh.load();
                const auto& material = mesh.material_configuration();
                if (std::filesystem::path(material.vertex_shader).filename() == "vegetation_wind.vert") {
                    shader wind(material.vertex_shader.c_str(), "shadow.frag");
                    if (wind.ID) {
                        wind.reset_uniforms();
                        const glm::mat4 identity{1.f};
                        wind.setMat4("view", glm::value_ptr(identity));
                        wind.setMat4("projection", glm::value_ptr(matrix));
                        wind.setMat4("model", glm::value_ptr(transform->get_model_matrix()));
                        wind.setFloat("engineTime", std::chrono::duration<float>(start_time - m_shader_time_start).count());
                        material.apply_uniforms(wind);
                        mesh.draw_instances(wind, instance_parent,&shadow_frustum,renderer->bounds_padding);
                        continue;
                    }
                }
                depth_shader.use();
                depth_shader.setMat4("model", glm::value_ptr(transform->get_model_matrix()));
                mesh.draw_instances(depth_shader, instance_parent,&shadow_frustum,renderer->bounds_padding);
            }
        }
        glBindVertexArray(vertex_array);
        glBindBuffer(GL_ARRAY_BUFFER, array_buffer);
        glUseProgram(program);
        glBindFramebuffer(GL_DRAW_FRAMEBUFFER, framebuffer);
        glViewport(viewport[0], viewport[1], viewport[2], viewport[3]);
        glDepthFunc(depth_function);
        glDepthMask(depth_mask);
        if (!depth_test) glDisable(GL_DEPTH_TEST);
        glScissor(scissor_box[0], scissor_box[1], scissor_box[2], scissor_box[3]);
        if (scissor) glEnable(GL_SCISSOR_TEST);
        if (cull) glEnable(GL_CULL_FACE);
    };

    const auto shadow_size_for = [](int resolution) {
        GLint max_texture_size;
        glGetIntegerv(GL_MAX_TEXTURE_SIZE, &max_texture_size);
        return std::min(std::clamp(resolution, 128, 8192), max_texture_size);
    };

    // A 4x4 atlas keeps all 16 spotlight shadows in one texture unit.
    std::array<glm::mat4, 16> spot_spaces;
    std::array<bool, 16> spot_shadows{};
    bool has_spot_shadows = false;
    bool spot_shadows_prepared = false;
    const auto prepare_spot_shadows = [&]() {
        const bool needs_atlas = std::any_of(spot_lights.begin(), spot_lights.end(),
            [](const auto& light) { return light.shadows && light.intensity > 0.f; });
        const int atlas_size = needs_atlas ? shadow_size_for(4096) / 4 * 4 : 0;
        has_spot_shadows = needs_atlas && prepare_depth_map(m_spot_shadow, atlas_size, atlas_size);
        if (has_spot_shadows) {
            const int tile_size = m_spot_shadow.width / 4;
            for (size_t index = 0; index < spot_lights.size(); ++index) {
                const auto& light = spot_lights[index];
                if (!light.shadows || !(light.intensity > 0.f)) continue;
                const glm::vec3 position{light.position.x, light.position.y, light.position.z};
                const auto ray = glm::normalize(glm::vec3{light.direction.x, light.direction.y, light.direction.z});
                const auto up = std::abs(ray.y) > 0.99f ? glm::vec3{0, 0, 1} : glm::vec3{0, 1, 0};
                const float inner = finite_clamp(light.inner_cutoff, 12.5f, 0.f, 89.f);
                const float outer = finite_clamp(light.outer_cutoff, 17.5f, inner + 0.1f, 89.9f);
                spot_spaces[index] = glm::perspective(glm::radians(outer * 2.f), 1.f, 0.1f,
                    finite_clamp(light.shadow_distance, 50.f, 1.f, 10000.f)) *
                    glm::lookAt(position, position + ray, up);
                const auto shadow_label = "Spot shadow " + std::to_string(index);
                draw_depth(m_spot_shadow, spot_spaces[index], static_cast<int>(index % 4) * tile_size,
                    static_cast<int>(index / 4) * tile_size, tile_size, tile_size, renderables, shadow_label.c_str());
                spot_shadows[index] = true;
            }
        }
        spot_shadows_prepared = true;
    };

    const bool foliage_scene=std::any_of(renderables.begin(),renderables.end(),[](const auto& item) {return item.first && item.first->foliage;});
    const auto draw_camera = [&](camera* camera_component) {
        if (!camera_component) return;
        if (foliage_scene) spot_shadows_prepared=false;
        bubble::profile_context_scope camera_context(m_profile_view.c_str(),"Render",camera_component->my_object,
            camera_component->viewportFBO.x,camera_component->viewportFBO.y);
        BUBBLE_COUNTER("view_renders",1);
        ++m_last_camera_count;
        camera_component->drawFB();

        const auto view = camera_component->getViewMatrix();
        const auto projection = camera_component->obtProjectionMatrix();
        auto instance_clip = projection * view;
        glm::vec3 instance_eye{camera_component->position.x, camera_component->position.y, camera_component->position.z};
        const auto frustum = extract_frustum_planes(instance_clip);
        auto instance_frustum = frustum;
        if (m_instance_culling_camera) {
            if (auto source = m_instance_culling_camera(camera_component->my_object)) {
                if (const auto clip = source->view_projection()) {
                    instance_clip = *clip;
                    instance_frustum = extract_frustum_planes(instance_clip);
                    instance_eye = {source->position.x, source->position.y, source->position.z};
                }
            }
        }
        foliage_shadow_eye = instance_eye;
        if (!spot_shadows_prepared) prepare_spot_shadows();
        if (!camera_component->m_skybox) camera_component->m_skybox = new skybox();
        camera_component->m_skybox->draw_background(view, projection,
            camera_component->skybox_faces, camera_component->skybox_asset_root,
            camera_component->config.use_skybox,
            {camera_component->config.sky_solid_color.r, camera_component->config.sky_solid_color.g,
                camera_component->config.sky_solid_color.b},
            camera_component->config.atmosphere_zenith, camera_component->config.skybox_image);

        auto direction_light = global_direction_light;
        if (auto camera_light = (!explicit_view || camera_component->reg.lock() == reg) ?
            reg->get<directional_light>(camera_component->my_object) : nullptr) {
            direction_light = *camera_light;
            direction_light.direction = camera_light->get_world_direction();
        }

        glm::mat4 light_space{1.f};
        const glm::vec3 direction{direction_light.direction.x, direction_light.direction.y, direction_light.direction.z};
        const bool valid_direction = std::isfinite(glm::dot(direction, direction)) && glm::dot(direction, direction) > 1e-8f;
        const bool needs_shadow = direction_light.shadows && valid_direction;
        const int shadow_size = needs_shadow ? shadow_size_for(direction_light.shadow_resolution) : 0;
        const bool shadows = needs_shadow && prepare_depth_map(m_directional_shadow, shadow_size, shadow_size);
        GLint shadow_binding = 0, active_texture = GL_TEXTURE0;
        if (shadows) {
            const float distance = finite_clamp(direction_light.shadow_distance, 50.f, 1.f, 10000.f);
            const glm::vec3 center{camera_component->position.x, camera_component->position.y, camera_component->position.z};
            const auto ray = glm::normalize(direction);
            const auto up = std::abs(ray.y) > 0.99f ? glm::vec3{0, 0, 1} : glm::vec3{0, 1, 0};
            light_space = glm::ortho(-distance, distance, -distance, distance, 0.1f, distance * 4.f) *
                glm::lookAt(center - ray * (distance * 2.f), center, up);
            draw_depth(m_directional_shadow, light_space, 0, 0, shadow_size, shadow_size, renderables,"Directional shadow");
            glGetIntegerv(GL_ACTIVE_TEXTURE, &active_texture);
            glActiveTexture(GL_TEXTURE15);
            glGetIntegerv(GL_TEXTURE_BINDING_2D, &shadow_binding);
            glBindTexture(GL_TEXTURE_2D, m_directional_shadow.texture);
            glActiveTexture(active_texture);
        }

        GLint spot_binding = 0, spot_active_texture = GL_TEXTURE0;
        if (has_spot_shadows) {
            glGetIntegerv(GL_ACTIVE_TEXTURE, &spot_active_texture);
            glActiveTexture(GL_TEXTURE14);
            glGetIntegerv(GL_TEXTURE_BINDING_2D, &spot_binding);
            glBindTexture(GL_TEXTURE_2D, m_spot_shadow.texture);
            glActiveTexture(spot_active_texture);
        }

        std::vector<renderable> visible_geometry;
        visible_geometry.reserve(renderables.size());
        {
        bubble::profile_context_scope cull_context(nullptr,"Cull");
        BUBBLE_PROFILE("Cull", "Render");
        BUBBLE_COUNTER("cull_candidates",renderables.size());
        BUBBLE_COUNTER("cull_vertices_visited",0);
        for (const auto& [render_component, transform_component] : renderables) {
            if (!render_component || !transform_component || !render_component->m_modelo) {
                debugging::emit(debug, "render", "Renderizador ou transformação inválida");
                continue;
            }
            if (!render_component->visible || !available_models.at(render_component->m_modelo))
                continue;

            if (render_component->foliage) {
                visible_geometry.emplace_back(render_component,transform_component);
                continue;
            }
            const auto [world_center, world_radius] = model_bounds_in_world_space(*render_component, *transform_component);
            if (!sphere_in_frustum(world_center, world_radius + render_component->bounds_padding, frustum))
                continue;

            visible_geometry.emplace_back(render_component, transform_component);
        }

        BUBBLE_COUNTER("cull_visible",visible_geometry.size());
        }

        const auto set_camera_uniforms = [&](shader& shader, bool receive_shadows) {
            shader.use();
            shader.setBool("foliageEnabled",false);
            shader.setBool("shadowEnabled", shadows && receive_shadows);
            shader.setInt("shadowMap", 15);
            shader.setInt("spotShadowMap", 14);
            shader.setMat4("lightSpaceMatrix", glm::value_ptr(light_space));
            shader.setFloat("shadowBias", finite_clamp(direction_light.shadow_bias, 0.001f, 0.f, 0.1f));
            shader.setFloat("shadowStrength", finite_clamp(direction_light.shadow_strength, 1.f, 0.f, 1.f));
            shader.setMat4("view", glm::value_ptr(view));
            shader.setMat4("projection", glm::value_ptr(projection));
            shader.setVec3("viewPos", camera_component->position);
            shader.setFloat("engineTime",std::chrono::duration<float>(start_time-m_shader_time_start).count());
            shader.setBool("fogEnabled", camera_component->config.fog_enabled);
            shader.setVec3("fogColor", {camera_component->config.fog_color.r,
                camera_component->config.fog_color.g, camera_component->config.fog_color.b});
            shader.setFloat("fogDensity", camera_component->config.fog_density);
            shader.setFloat("fogMinDistance", camera_component->config.fog_min_distance);
            shader.setFloat("fogMaxDistance", camera_component->config.fog_max_distance);
            shader.setVec3("dirLight.direction", direction_light.direction);
            shader.setVec3("dirLight.ambient", direction_light.ambient);
            shader.setVec3("dirLight.color", direction_light.color);
            shader.setFloat("dirLight.intensity", direction_light.intensity);
            shader.setInt("pointLightCount", static_cast<int>(point_lights.size()));

            for (size_t index = 0; index < point_lights.size(); ++index) {
                const auto prefix = "pointLights[" + std::to_string(index) + "].";
                shader.setVec3(prefix + "position", point_lights[index].position);
                shader.setVec3(prefix + "color", point_lights[index].color);
                shader.setFloat(prefix + "intensity", point_lights[index].intensity);
                shader.setFloat(prefix + "constant", point_lights[index].constant);
                shader.setFloat(prefix + "linear", point_lights[index].linear);
                shader.setFloat(prefix + "quadratic", point_lights[index].quadratic);
            }
            shader.setInt("spotLightCount", static_cast<int>(spot_lights.size()));

            for (size_t index = 0; index < spot_lights.size(); ++index) {
                const auto prefix = "spotLights[" + std::to_string(index) + "].";
                const auto& light = spot_lights[index];
                shader.setBool(prefix + "shadowEnabled", spot_shadows[index] && receive_shadows);
                if (spot_shadows[index])
                    shader.setMat4(prefix + "shadowMatrix", glm::value_ptr(spot_spaces[index]));
                shader.setFloat(prefix + "shadowBias", finite_clamp(light.shadow_bias, 0.001f, 0.f, 0.1f));
                shader.setFloat(prefix + "shadowStrength", finite_clamp(light.shadow_strength, 1.f, 0.f, 1.f));
                shader.setVec3(prefix + "position", light.position);
                shader.setVec3(prefix + "direction", light.direction);
                shader.setVec3(prefix + "color", light.color);
                shader.setFloat(prefix + "intensity", light.intensity);
                shader.setFloat(prefix + "constant", light.constant);
                shader.setFloat(prefix + "linear", light.linear);
                shader.setFloat(prefix + "quadratic", light.quadratic);
                const float inner = finite_clamp(light.inner_cutoff, 12.5f, 0.f, 89.f);
                const float outer = finite_clamp(light.outer_cutoff, 17.5f, inner + 0.1f, 89.9f);
                shader.setFloat(prefix + "innerCutoff", std::cos(glm::radians(inner)));
                shader.setFloat(prefix + "outerCutoff", std::cos(glm::radians(outer)));
            }

        };

        const auto draw_geometry = [&](bool particles, bool has_depth) {
            bubble::profile_context_scope geometry_context(nullptr, particles ? "Particles" : "Geometry and lighting");
            BUBBLE_PROFILE("Geometry and lighting", "Render");
            bubble::gpu_scope gpu_geometry(m_profile_geometry);
            std::optional<material_binding> binding;
            const material* bound_material = nullptr;
            GLuint bound_program = 0;
            bool bound_receives_shadows = false;
            for (const auto& [render_component, transform_component] : visible_geometry) {
                if (render_component->particle_layer != particles) continue;
                const auto model_matrix = transform_component->get_model_matrix();
                const auto* instance_parent = render_component->local_instances ? &model_matrix : nullptr;
                auto& model = *render_component->m_modelo;
                if (render_component->foliage) {
                    binding.reset(); bound_material=nullptr;
                    commons::shader foliage_shader("foliage.vert","pbr.frag");
                    set_camera_uniforms(foliage_shader,render_component->receive_shadows);
                    for (std::size_t i=0;i<model.meshes.size();++i) {
                        material_binding material(model.meshes[i].material_configuration(),foliage_shader);
                        foliage_shader.setBool("foliageEnabled",true);
                        render_component->foliage->draw(model.meshes[i],i,foliage_shader,
                            transform_component->get_world_model_matrix(),instance_clip,instance_eye,false);
                    }
                    ++m_last_rendered_entity_count;
                    continue;
                }
                auto& shader = model.getShader();
                const bool receive_shadows = render_component->receive_shadows;
                if (!bound_material || bound_program != shader.ID || bound_receives_shadows != receive_shadows)
                    set_camera_uniforms(shader, receive_shadows);
                bound_receives_shadows = receive_shadows;
                shader.setMat4("model", glm::value_ptr(transform_component->get_model_matrix()));
                { BUBBLE_PROFILE("Skeleton update", "Animation"); model.advance_animation(); }
                const bool standard_shader = shader.vert == "pbr.vert" && shader.frag == "pbr.frag";
                for (auto& mesh : model.meshes) {
                    if (!mesh.isLoaded()) mesh.load();
                    const auto& material = mesh.material_configuration();
                    if (!material.fragment_shader.empty()) {
                        binding.reset(); bound_material = nullptr;
                        commons::shader custom(material.vertex_shader.empty() ? "pbr.vert" : material.vertex_shader.c_str(), material.fragment_shader.c_str());
                        if (custom.ID) {
                            custom.reset_uniforms();
                            set_camera_uniforms(custom, receive_shadows);
                            custom.setMat4("model", glm::value_ptr(transform_component->get_model_matrix()));
                            if (particles) {
                                GLint viewport[4];
                                glGetIntegerv(GL_VIEWPORT, viewport);
                                custom.setInt("sceneDepth", 13);
                                custom.setBool("hasSceneDepth", has_depth);
                                custom.setVec2("viewportOrigin", viewport[0], viewport[1]);
                                custom.setMat4("inverseProjection", glm::value_ptr(glm::inverse(projection)));
                            }
                            mesh.draw(custom, instance_parent,&instance_frustum,render_component->bounds_padding);
                            continue;
                        }
                        set_camera_uniforms(shader, receive_shadows);
                        shader.setMat4("model", glm::value_ptr(transform_component->get_model_matrix()));
                    }

                    const bool can_batch = standard_shader && !mesh.isOverlayed() && mesh.instances().empty();
                    if (can_batch && bound_material && bound_program == shader.ID &&
                        material.same_configuration(*bound_material)) {
                        mesh.draw_geometry();
                        continue;
                    }

                    binding.reset();
                    bound_material = nullptr;
                    // Only reuse material uniforms that cannot override camera or object state.
                    if (can_batch && batchable_material(material)) {
                        binding.emplace(material, shader);
                        shader.setBool("instance", false);
                        bound_material = &material;
                        bound_program = shader.ID;
                        mesh.draw_geometry();
                    } else {
                        mesh.draw(shader, instance_parent,&instance_frustum,render_component->bounds_padding);
                    }
                }
                ++m_last_rendered_entity_count;
            }
        };
        draw_geometry(false, false);
        const bool has_particles = std::ranges::any_of(visible_geometry, [](const auto& item) {
            return item.first->particle_layer;
        });

        const auto& post = camera_component->config.post_processing;
        const bool has_post_shader = !post.fragment_shader.empty() || !post.fragment_shaders.empty();
        const bool has_occlusion = post.occlusion != ambient_occlusion_mode::off && post.strength > 0.f;
        camera_buffers* buffers = nullptr;
        if (has_particles || has_occlusion || has_post_shader) {
            GLint viewport[4];
            glGetIntegerv(GL_VIEWPORT, viewport);
            buffers = &buffers_for_view(viewport[2], viewport[3]);
        }
        const bool has_depth = buffers && capture_camera_depth(*buffers);
        if (has_depth && has_occlusion) {
            bubble::profile_context_scope ao_context(nullptr,"SSAO/HBAO");
            BUBBLE_PROFILE("SSAO/HBAO", "Render");
            bubble::gpu_scope gpu_ao(m_profile_ao);
            apply_camera_occlusion(*camera_component, *buffers);
        }
        if (has_particles) {
            GLint active, texture, src_rgb, dst_rgb, src_alpha, dst_alpha, equation_rgb, equation_alpha;
            GLboolean depth_mask;
            const bool blend = glIsEnabled(GL_BLEND);
            glGetBooleanv(GL_DEPTH_WRITEMASK, &depth_mask);
            glGetIntegerv(GL_ACTIVE_TEXTURE, &active);
            glGetIntegerv(GL_BLEND_SRC_RGB, &src_rgb);
            glGetIntegerv(GL_BLEND_DST_RGB, &dst_rgb);
            glGetIntegerv(GL_BLEND_SRC_ALPHA, &src_alpha);
            glGetIntegerv(GL_BLEND_DST_ALPHA, &dst_alpha);
            glGetIntegerv(GL_BLEND_EQUATION_RGB, &equation_rgb);
            glGetIntegerv(GL_BLEND_EQUATION_ALPHA, &equation_alpha);
            glActiveTexture(GL_TEXTURE13);
            glGetIntegerv(GL_TEXTURE_BINDING_2D, &texture);
            glBindTexture(GL_TEXTURE_2D, has_depth ? buffers->depth : 0);
            glActiveTexture(active);
            glDepthMask(GL_FALSE);
            glEnable(GL_BLEND);
            glBlendEquation(GL_FUNC_ADD);
            glBlendFuncSeparate(GL_SRC_ALPHA, GL_ONE, GL_ZERO, GL_ONE);
            draw_geometry(true, has_depth);
            glDepthMask(depth_mask);
            glBlendEquationSeparate(equation_rgb, equation_alpha);
            glBlendFuncSeparate(src_rgb, dst_rgb, src_alpha, dst_alpha);
            if (!blend) glDisable(GL_BLEND);
            glActiveTexture(GL_TEXTURE13);
            glBindTexture(GL_TEXTURE_2D, texture);
            glActiveTexture(active);
        }
        if (has_post_shader)
        {
            bubble::profile_context_scope post_context(nullptr,"Post processing");
            BUBBLE_PROFILE("Post processing", "Render");
            bubble::gpu_scope gpu_post(m_profile_post);
            apply_camera_shader(*camera_component, view, direction_light, light_space, shadows, has_depth, *buffers);
        }

        if (has_spot_shadows) {
            glActiveTexture(GL_TEXTURE14);
            glBindTexture(GL_TEXTURE_2D, spot_binding);
            glActiveTexture(spot_active_texture);
        }
        if (shadows) {
            glActiveTexture(GL_TEXTURE15);
            glBindTexture(GL_TEXTURE_2D, shadow_binding);
            glActiveTexture(active_texture);
        }
        camera_component->m_previous_view_projection = projection * view;
        camera_component->m_has_previous_view_projection = true;
    };
    if (explicit_view) draw_camera(explicit_view);
    else reg->cada<camera>([&](const std::uint32_t entity) {
        if (m_camera_filter && !m_camera_filter(entity)) return;
        auto camera_component=reg->get<camera>(entity);
        draw_camera(camera_component.get());
    });

    m_last_render_time_ms = std::chrono::duration<double, std::milli>(
        std::chrono::steady_clock::now() - start_time
    ).count();
}
