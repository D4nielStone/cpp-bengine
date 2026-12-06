#define GLFW_INCLUDE_NONE
#include <glad.h>

#include "editor_ui.hpp"
#include "editor_features.hpp"
#include "../core/localization.hpp"
#include <elem/button.hpp>
#include <elem/icon.hpp>
#include <elem/menu_bar.hpp>
#include <lay/linear.hpp>
#include <iostream>

namespace editor::ui {
namespace {
void report_result(const char* action, bool success, const std::string& error) {
    if (success) std::clog << "[editor] " << action << " completed.\n";
    else std::cerr << "[editor] " << action << " failed: " << error << '\n';
}
constexpr const char* icon_play = "\xef\x81\x8b";
constexpr const char* icon_stop = "\xef\x81\x8d";
constexpr const char* icon_pause = "\xef\x81\x8c";
const bgui::color play_normal{.220f,.220f,.220f,1.f}, play_hover{.310f,.310f,.310f,1.f}, play_pressed{.160f,.160f,.160f,1.f};
const bgui::color playing_normal{.300f,.300f,.300f,1.f}, playing_hover{.360f,.360f,.360f,1.f}, playing_press{.240f,.240f,.240f,1.f};
const bgui::color icon_color{.85f,.85f,.85f,1.f}, icon_color_on{1.f,1.f,1.f,1.f};
void add_flexible_spacer(bgui::menu_bar& menu_bar) { auto& spacer=menu_bar.add<bgui::linear>(); spacer.style.layout.require_mode(bgui::mode::stretch,bgui::mode::match_parent); }
void apply_play_visual(bgui::button& button, bgui::icon& icon, bool playing) { auto& bg=button.style.visual.background; bg.normal=playing?playing_normal:play_normal; bg.hover=playing?playing_hover:play_hover; bg.pressed=playing?playing_press:play_pressed; icon.style.visual.background.normal=playing?icon_color_on:icon_color; icon.set_buffer(playing?icon_stop:icon_play); }
void apply_pause_visual(bgui::button& button, bgui::icon& icon, bool paused) { auto& bg=button.style.visual.background; bg.normal=paused?playing_normal:play_normal; bg.hover=paused?playing_hover:play_hover; bg.pressed=paused?playing_press:play_pressed; icon.style.visual.background.normal=paused?icon_color_on:icon_color; icon.set_buffer(icon_pause); }
class runtime_play_button final : public bgui::button { public: runtime_play_button(const std::function<void()>& click):bgui::button("",.3f,click){} std::function<void()> on_frame; void on_update() override { if(on_frame) on_frame(); bgui::button::on_update(); } };
}
void editor_ui::setup_runtime_controls(bgui::menu_bar& menu_bar) {
    auto& play_container = menu_bar.add<bgui::linear>();
    play_container.style.layout.require_mode(
        bgui::mode::wrap_content,
        bgui::mode::match_parent
    );
    play_container.style.layout.align = bgui::vec<2, bgui::alignment>{
        bgui::alignment::center,
        bgui::alignment::center
    };
    play_container.style.layout.padding = bgui::vec4i{4, 0, 4, 0};
    auto configure_control = [](bgui::button& button, bgui::icon& icon) {
        button.add_class("runtime-control-button");
        button.style.layout.require_mode(
            bgui::mode::pixel,
            bgui::mode::pixel
        );
        button.style.layout.require_width(bgui::mode::pixel, 36.f);
        button.style.layout.require_height(bgui::mode::pixel, 22.f);
        button.style.layout.align = bgui::vec<2, bgui::alignment>{
            bgui::alignment::center,
            bgui::alignment::center
        };
        button.style.visual.border_radius = 3.f;
        button.get_label().set_enable(false);

        icon.receives_input(false);
        icon.style.layout.require_mode(
            bgui::mode::wrap_content,
            bgui::mode::wrap_content
        );
        icon.style.layout.margin = bgui::vec4i{0};
        icon.style.layout.align = bgui::vec<2, bgui::alignment>{
            bgui::alignment::center,
            bgui::alignment::center
        };
    };

    m_runtime_controls.play_button = &play_container.add<runtime_play_button>(
        [this]() {
            if (m_project_load_pending) return;
            m_runtime_controls.play_button->set_enable(false);
            auto action = [this]() {
                const bool should_play = !m_runtime_controls.is_playing;
                std::string error;
                if (m_play_state_callback &&
                    !m_play_state_callback(should_play, error)) {
                    m_runtime_controls.play_button->set_enable(true);
                    report_result(
                        should_play ? "Starting runtime" : "Stopping runtime",
                        false,
                        error
                    );
                    return;
                }

                m_runtime_controls.play_button->set_enable(true);
                m_runtime_controls.is_playing = should_play;
                m_runtime_controls.is_paused = false;
                apply_play_visual(*m_runtime_controls.play_button, *m_runtime_controls.play_icon, m_runtime_controls.is_playing);
                apply_pause_visual(*m_runtime_controls.pause_button, *m_runtime_controls.pause_icon, false);
                m_runtime_controls.pause_button->set_enable(m_runtime_controls.is_playing);
            };
            if (m_load_dispatcher) m_load_dispatcher(std::move(action));
            else action();
        }
    );
    m_runtime_controls.play_icon = &m_runtime_controls.play_button->add<bgui::icon>("play", 0.28f);
    configure_control(*m_runtime_controls.play_button, *m_runtime_controls.play_icon);
    m_runtime_controls.play_button->add_class("runtime-play-button");
    apply_play_visual(*m_runtime_controls.play_button, *m_runtime_controls.play_icon, false);

    m_runtime_controls.pause_button = &play_container.add<bgui::button>(
        "",
        .30f,
        [this]() {
            if (!m_runtime_controls.is_playing || !m_runtime_pause_callback)
                return;

            const bool should_pause = !m_runtime_controls.is_paused;
            std::string error;
            if (!m_runtime_pause_callback(should_pause, error)) {
                report_result(
                    should_pause ? "Pausing runtime" : "Resuming runtime",
                    false,
                    error
                );
                return;
            }

            m_runtime_controls.is_paused = should_pause;
            apply_pause_visual(*m_runtime_controls.pause_button, *m_runtime_controls.pause_icon, m_runtime_controls.is_paused);
        }
    );
    m_runtime_controls.pause_icon = &m_runtime_controls.pause_button->add<bgui::icon>("pause", 0.28f);
    configure_control(*m_runtime_controls.pause_button, *m_runtime_controls.pause_icon);
    m_runtime_controls.pause_button->add_class("runtime-pause-button");
    m_runtime_controls.pause_button->set_enable(false);
    apply_pause_visual(*m_runtime_controls.pause_button, *m_runtime_controls.pause_icon, false);

    static_cast<runtime_play_button*>(m_runtime_controls.play_button)->on_frame = [this]() {
        update_build_process();
        if (!m_runtime_controls.is_playing || !m_runtime_running_callback)
            return;

        std::string error;
        if (m_runtime_running_callback(error)) {
            if (!error.empty())
                report_result("Checking runtime", false, error);
            return;
        }
        if (m_play_state_callback &&
            !m_play_state_callback(false, error)) {
            report_result("Stopping runtime", false, error);
        }
        m_runtime_controls.is_playing = false;
        m_runtime_controls.is_paused = false;
        m_runtime_controls.pause_button->set_enable(false);
        apply_play_visual(*m_runtime_controls.play_button, *m_runtime_controls.play_icon, false);
        apply_pause_visual(*m_runtime_controls.pause_button, *m_runtime_controls.pause_icon, false);
    };

    add_flexible_spacer(menu_bar);


}
}
