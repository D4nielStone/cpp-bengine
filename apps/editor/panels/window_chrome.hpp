#pragma once

#include "editor_ui.hpp"
#include <bgui_backend_glfw.hpp>
#include <elem/button.hpp>
#include <elem/icon.hpp>
#include <elem/menu_bar.hpp>
#include <elem/text.hpp>
#include <lay/linear.hpp>
#include <os/os.hpp>
#include <os/window.hpp>

#include <cmath>

namespace editor::ui {

namespace detail {
inline bgui::vec2i screen_drag_delta(bgui::vec2 &previous,
                                     const bgui::vec2 &current) {
  const bgui::vec2i delta{
      static_cast<int>(std::lround(current.x - previous.x)),
      static_cast<int>(std::lround(current.y - previous.y))};
  previous = current;
  return delta;
}
} // namespace detail

class window_chrome final : public bgui::linear {
  class drag_region final : public bgui::text {
  public:
    drag_region(window_chrome &chrome, const std::string &text, float scale)
        : bgui::text(text, scale), m_chrome(chrome) {
      receives_input(true);
    }

    void set_drag(const bgui::vec2i &delta) override {
      bgui::text::set_drag(delta);
      m_chrome.drag();
    }

    void on_pressed() override {
      m_chrome.begin_drag();
      bgui::text::on_pressed();
    }

    void on_released() override {
      m_chrome.end_drag();
      bgui::text::on_released();
    }

  private:
    window_chrome &m_chrome;
  };

public:
  window_chrome(commons::window &window, const std::string &title)
      : bgui::linear(bgui::orientation::horizontal), m_window(window) {
    style.layout.require_mode(bgui::mode::match_parent,
                              bgui::mode::wrap_content);
    style.layout.require_height(bgui::mode::pixel, 34);
    style.layout.padding = bgui::vec4i{8, 0, 8, 0};
    style.layout.align = bgui::vec<2, bgui::alignment>{bgui::alignment::start,
                                                       bgui::alignment::center};
    add_class("window-chrome");

    auto &controls = add<bgui::linear>(bgui::orientation::horizontal);
    controls.add_class("window-chrome-controls");
    controls.style.layout.require_mode(bgui::mode::wrap_content,
                                       bgui::mode::match_parent);
    controls.style.layout.padding = bgui::vec4i{4, 0, 4, 0};
    controls.style.layout.align = bgui::vec<2, bgui::alignment>{
        bgui::alignment::start, bgui::alignment::center};

    auto &close = controls.add<bgui::traffic_light>(
        bgui::traffic_light_type::close,
        [&window] { editor::ui::editor_ui::get_instance().confirm_exit(); });
    auto &minimize = controls.add<bgui::traffic_light>(
        bgui::traffic_light_type::minimize, [&window] { window.minimize(); });
    auto &maximize = controls.add<bgui::traffic_light>(
        bgui::traffic_light_type::maximize,
        [&window] { window.toggle_maximize(); });

    m_menu_slot = &add<bgui::linear>(bgui::orientation::horizontal);
    m_menu_slot->add_class("window-chrome-menu-slot");
    m_menu_slot->style.layout.require_mode(bgui::mode::wrap_content,
                                           bgui::mode::match_parent);
    m_menu_slot->style.layout.padding = bgui::vec4i{0};

    auto &left_drag_region = add<drag_region>(*this, "", .28f);
    left_drag_region.style.layout.require_mode(bgui::mode::stretch,
                                               bgui::mode::match_parent);

    auto &caption = add<drag_region>(*this, title, .30f);
    caption.add_class("window-chrome-title");
    caption.style.layout.require_mode(bgui::mode::wrap_content,
                                      bgui::mode::match_parent);
    caption.style.layout.align = bgui::vec<2, bgui::alignment>{
        bgui::alignment::center, bgui::alignment::center};

    auto &right_drag_region = add<drag_region>(*this, "", .28f);
    right_drag_region.style.layout.require_mode(bgui::mode::stretch,
                                                bgui::mode::match_parent);
  }

  bgui::menu_bar &add_menu_bar(bgui::layout &popup_root) {
    auto &menu_bar = m_menu_slot->add<bgui::menu_bar>(popup_root);
    menu_bar.add_class("window-chrome-menu-bar");
    menu_bar.style.layout.require_mode(bgui::mode::wrap_content,
                                       bgui::mode::match_parent);
    menu_bar.style.layout.padding = bgui::vec4i{0};
    return menu_bar;
  }

private:
  void begin_drag() {
    m_drag_started_maximized = m_window.is_maximized();
    m_last_screen_cursor = bgui::get_context().m_draginfo.mouse_screen;
  }

  void drag() {
    const auto screen_cursor = bgui::get_context().m_draginfo.mouse_screen;
    const auto delta =
        detail::screen_drag_delta(m_last_screen_cursor, screen_cursor);

    const auto cursor = bgui::get_mouse_position();
    m_window.drag_by(delta.x, delta.y, cursor.x, cursor.y,
                     m_drag_started_maximized);
    m_drag_started_maximized = false;
  }

  void end_drag() { m_drag_started_maximized = false; }

  commons::window &m_window;
  bgui::linear *m_menu_slot{};
  bool m_drag_started_maximized{false};
  bgui::vec2 m_last_screen_cursor{};
};

} // namespace editor::ui
