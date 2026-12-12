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
    side_bar.add_class("editor-ui-sidebar");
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
        button.add_class("workspace-mode-button");
        button.id = "workspace-mode-" + std::to_string(index);
        const char* title = mode == editor_workspace_mode::editor
            ? "Editor"
            : mode == editor_workspace_mode::model_editing
                ? "Edição de modelo"
                : mode == editor_workspace_mode::scene_management
                    ? "Gerenciar cenas"
                    : "Scripting visual";
        button.set_tooltip(tr(title));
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
        icon.add_class(selected
            ? "workspace-mode-icon-selected"
            : "workspace-mode-icon");
        if (selected)
            button.add_class("workspace-mode-button-selected");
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
