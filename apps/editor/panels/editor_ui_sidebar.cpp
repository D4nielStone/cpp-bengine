#define GLFW_INCLUDE_NONE
#include <glad.h>

#include "editor_ui.hpp"
#include "../core/localization.hpp"
#include "editor_features.hpp"
#include <elem/button.hpp>
#include <elem/icon.hpp>
#include <lay/linear.hpp>

namespace editor::ui {
void editor_ui::setup_sidebar(bgui::linear& side_bar) {
    side_bar.style.visual.background.normal =
        bgui::color{0.055f, 0.055f, 0.055f, 1.f};
    side_bar.style.visual.visible = true;
    side_bar.style.visual.border_radius = 9.f;
    side_bar.style.layout.padding = bgui::vec4i{0, 0, 0, 0};
    side_bar.style.layout.require_width(bgui::mode::pixel, 36.f);
    side_bar.style.layout.align = bgui::vec<2, bgui::alignment>{
        bgui::alignment::start, bgui::alignment::center
    };

    auto add_vertical_spacer = [&side_bar]() {
        auto& spacer = side_bar.add<bgui::linear>();
        spacer.style.layout.require_mode(
            bgui::mode::match_parent,
            bgui::mode::stretch
        );
    };
    add_vertical_spacer();

    const auto add_workspace_button = [this, &side_bar](
        const char* icon_name,
        const editor_workspace_mode mode,
        const std::size_t index
    ) {
        auto& button = side_bar.add<bgui::button>(
            "",
            .30f,
            [this, mode]() { set_workspace_mode(mode); }
        );
        button.style.layout.require_mode(
            bgui::mode::pixel,
            bgui::mode::pixel
        );
        button.style.layout.require_size(26.f, 26.f);
        button.style.layout.padding = bgui::vec4i{0};
        button.style.layout.align = bgui::vec<2, bgui::alignment>{
            bgui::alignment::center,
            bgui::alignment::center
        };
        button.style.layout.margin = bgui::vec4i{0, 2, 0, 2};
        button.style.visual.background.normal =
            bgui::color{0.f, 0.f, 0.f, 0.f};
        button.style.visual.background.hover =
            bgui::color{0.f, 0.f, 0.f, 0.f};
        button.style.visual.background.pressed =
            bgui::color{0.f, 0.f, 0.f, 0.f};
        // BGUI needs an opaque border color to clip rounded corners, even at zero width.
        button.style.visual.border.normal =
            bgui::color{0.f, 0.f, 0.f, 1.f};
        button.style.visual.border_size = 0.f;
        button.id="workspace-mode-"+std::to_string(index);
        button.get_label().set_enable(false);
        auto& icon = button.add<bgui::icon>(icon_name, 0.3f);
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
        m_workspace_navigation.icons[index] = &icon;
        m_workspace_navigation.buttons[index] = &button;
        const bool selected = index == 0;
        icon.style.visual.text.normal = selected
            ? bgui::color{1.f, 1.f, 1.f, 1.f}
            : bgui::color{0.65f, 0.65f, 0.65f, 1.f};
        button.style.visual.background.normal = selected
            ? bgui::color{.22f, .22f, .22f, 1.f}
            : bgui::color{0.f, 0.f, 0.f, 0.f};
        button.style.visual.background.hover = bgui::color{.26f, .26f, .26f, 1.f};
        button.style.visual.border_radius = 8.f;
    };
    add_workspace_button("home", editor_workspace_mode::editor, 0);
    add_workspace_button(
        "cube",
        editor_workspace_mode::model_editing,
        1
    );
    add_workspace_button(
        "directory",
        editor_workspace_mode::scene_management,
        2
    );

    add_workspace_button("code",editor_workspace_mode::visual_scripting,3);
    add_vertical_spacer();
}
}
