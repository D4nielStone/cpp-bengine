#pragma once

#include <bgui_backend_glfw.hpp>
#include <elem/button.hpp>
#include <elem/icon.hpp>
#include <elem/text.hpp>
#include <lay/linear.hpp>
#include <os/window.hpp>

namespace editor::ui {

class window_chrome final : public bgui::linear {
public:
  window_chrome(commons::window &window, const std::string &title)
      : bgui::linear(bgui::orientation::horizontal) {
    style.layout.require_mode(bgui::mode::match_parent, bgui::mode::wrap_content);
    style.layout.require_height(bgui::mode::pixel, 34);
    style.layout.padding = bgui::vec4i{0, 0, 0, 0};
    add_class("window-chrome");
    receives_input(true);

    add<bgui::traffic_light>(bgui::traffic_light_type::minimize, [&window] { window.minimize(); });
    add<bgui::traffic_light>(bgui::traffic_light_type::maximize, [&window] { window.toggle_maximize(); });
    add<bgui::traffic_light>(bgui::traffic_light_type::close, [&window] { window.close(); });
    auto &caption = add<bgui::text>(title, .30f);
    caption.add_class("window-chrome-title");
    caption.style.layout.set_margin(1, 1);
    auto &spacer = add<bgui::text>("", .28f);
    spacer.style.layout.require_mode(bgui::mode::stretch, bgui::mode::pixel);
  }

  void set_drag(const bgui::vec2i &delta) override {
    bgui::add_glfw_window_position(delta.x, delta.y);
  }
};

} // namespace editor::ui
