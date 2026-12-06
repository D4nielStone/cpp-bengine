#include "profiling/profiler.hpp"
#include "systems/ui_system.hpp"

#include <glad.h>
#include <bgui.hpp>
#include <bgui_backend_freetype.hpp>
#include <bgui_backend_gl3.hpp>
#include <bgui_backend_glfw.hpp>
#include <os/resource_files.hpp>

#include "debugging/debug.hpp"

#include <filesystem>

using namespace COMMONS_NS;

void ui_system::setup(const std::shared_ptr<ecs>&)
{
    if (m_initialized)
        return;

    bgui::set_up_gl3();
    bgui::set_font_antialiasing(true);
    bgui::set_up_freetype();
    constexpr const char* code_font = "3270NerdFont";
    constexpr const char* interface_font = "BubbleUI";
    const auto code_font_file = "fonts/3270NerdFont-Regular.ttf";
    auto code_font_path = std::filesystem::path("assets") / code_font_file;
    if (!bgui::resource_files::exists(code_font_path))
        code_font_path = std::filesystem::path(COMMONS_ASSET_DIR) / code_font_file;
    const auto interface_font_file = "fonts/3270NerdFont-Regular.ttf";
    auto interface_font_path = std::filesystem::path("assets") / interface_font_file;
    if (!bgui::resource_files::exists(interface_font_path))
        interface_font_path = std::filesystem::path(COMMONS_ASSET_DIR) / interface_font_file;
    bgui::ft_load_font(
        code_font,
        code_font_path.string(),
        bgui::font_manager::m_default_resolution
    );
    bgui::ft_load_font(
        interface_font,
        interface_font_path.string(),
        bgui::font_manager::m_default_resolution
    );
    bgui::font_manager::get_instance().set_default_font(interface_font);
    bgui::load_font_queue();
    m_initialized = true;
    debugging::emit(debug, "ui", "cpp-bgui inicializado");

    bgui::get_context().m_refresh_func = [this]() {
        bubble::profile_context_scope ui_context("UI","UI update/layout");
        bgui::glfw_update(bgui::get_context());
        bgui::load_font_queue();

        glBindFramebuffer(GL_FRAMEBUFFER, 0);
        { BUBBLE_PROFILE("BGUI update and layout", "Editor"); bgui::on_update(); }

        const GLboolean framebuffer_srgb_enabled = glIsEnabled(GL_FRAMEBUFFER_SRGB);
        glDisable(GL_FRAMEBUFFER_SRGB);
        {
            bubble::profile_context_scope submission(nullptr,"BGUI submission");
            bubble::gpu_scope gpu(m_profile_gpu);
            BUBBLE_PROFILE("BGUI render submission", "Editor");
            bgui::gl3_clear();
            bgui::gl3_render(bgui::get_draw_data());
        }
        if (framebuffer_srgb_enabled)
            glEnable(GL_FRAMEBUFFER_SRGB);
    };
}

void ui_system::update(const std::shared_ptr<ecs>&)
{
}

ui_system::~ui_system()
{
    if (!m_initialized)
        return;

    bgui::shutdown_gl3();
    bgui::shutdown_freetype();
}
