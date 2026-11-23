#pragma once
#include <glad.h>
#include <bgui.hpp>
#include <bgui_backend_gl3.hpp>
#include <bgui_backend_glfw.hpp>
#include <os/asset_manager.hpp>
#include <algorithm>
#include <chrono>
#include <thread>

namespace editor::ui {
class loading_screen {
    bgui::material image;
public:
    explicit loading_screen(const std::string& path) {
        const auto& texture = bgui::asset_manager::get_instance().load_texture(path);
        image.m_shader_tag = "ui::image";
        image.m_use_tex = true;
        GLint binding;
        glGetIntegerv(GL_TEXTURE_BINDING_2D, &binding);
        image.m_texture.m_id = bgui::gl3_get_texture(texture);
        glBindTexture(GL_TEXTURE_2D, binding);
        image.set("bordered", false);
        image.m_texture.m_external = true;
        image.m_texture.m_size = texture.m_size;
        if (!image.m_texture.m_id || texture.m_size.x <= 0 || texture.m_size.y <= 0)
            throw std::runtime_error("Invalid loading image: " + path);
    }

    void draw(float progress, bool logo = false, float opacity = 1.f) {
        bgui::vec2i size;
        glfwGetFramebufferSize(glfwGetCurrentContext(), &size.x, &size.y);
        if (size.x <= 0 || size.y <= 0) return;
        const float w = size.x, h = size.y;
        bgui::draw_data data;
        data.m_clip_rect = {0, 0, size.x, size.y};
        auto& shapes = data.m_draw_list;
        auto background = logo ? bgui::vec4{0.f, 0.f, 0.f, 1.f}
                               : bgui::vec4{.04f, .045f, .055f, 1.f};
        shapes.set_color(background);
        shapes.add_rect_filled({0,0}, {w,h});
        const auto natural = image.m_texture.m_size;
        const float side = std::min(w,h) * .15f;
        const float scale = logo ? side / std::max(natural.x,natural.y)
                                 : std::min(w/natural.x,h/natural.y);
        const float iw = natural.x*scale, ih = natural.y*scale;
        data.enqueue({image,6,{(w-iw)/2,(h-ih)/2,iw,ih}});
        const float width = std::min(w*.40f,h*.40f);
        const float radius = std::min(3.f,width/4);
        const float x = (w-width)/2, y = logo ? h*.69f : h*.91f;
        const auto pill = [&](float length, bgui::vec4 color) {
            if (length <= 0) return;
            const float r = std::min(radius,length/2);
            shapes.set_color(color);
            shapes.add_circle_filled({x+r,y},r);
            shapes.add_rect_filled({x+r,y-r},{x+length-r,y+r});
            shapes.add_circle_filled({x+length-r,y},r);
        };
        pill(width,{.27f,.28f,.30f,1});
        pill(width*std::clamp(progress,0.f,1.f),{.9f,.91f,.92f,1});
        background.w = 1.f - opacity;
        shapes.set_color(background);
        shapes.add_rect_filled({0,0},{w,h});
        data.m_widget_vertex_end = shapes.get_vertices().size();

        GLint target, viewport[4];
        glGetIntegerv(GL_DRAW_FRAMEBUFFER_BINDING,&target);
        glGetIntegerv(GL_VIEWPORT,viewport);
        const auto srgb = glIsEnabled(GL_FRAMEBUFFER_SRGB);
        glBindFramebuffer(GL_DRAW_FRAMEBUFFER,0);
        glViewport(0,0,size.x,size.y);
        glDisable(GL_FRAMEBUFFER_SRGB);
        auto& context = bgui::get_context();
        const auto logical_size = context.m_size;
        context.m_size = size;
        bgui::gl3_render(&data);
        context.m_size = logical_size;
        if (srgb) glEnable(GL_FRAMEBUFFER_SRGB);
        glViewport(viewport[0],viewport[1],viewport[2],viewport[3]);
        glBindFramebuffer(GL_DRAW_FRAMEBUFFER,target);
        bgui::swap_glfw();
    }

    void fade(bool entering, float progress) {
        using clock = std::chrono::steady_clock;
        const auto start = clock::now();
        while (!bgui::should_close_glfw()) {
            glfwPollEvents();
            const float t = std::min(1.f,std::chrono::duration<float>(clock::now()-start).count()/.22f);
            draw(progress,true,entering ? t : 1.f-t);
            if (t >= 1.f) break;
            std::this_thread::sleep_for(std::chrono::milliseconds(8));
        }
    }
};
}
