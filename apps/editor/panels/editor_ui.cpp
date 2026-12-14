#include "command_search.hpp"
#include "rig_entity_edit.hpp"
#include "editor_features.hpp"
#include "../core/localization.hpp"
#include "scene_loading_modal.hpp"
#define GLFW_INCLUDE_NONE
#include <glad.h>

#include "panel.hpp"
#include "recent_projects.hpp"
#include "../core/distribution_paths.hpp"
#include "project_context_menu.hpp"
#include "editor_ui.hpp"
#include "files_view.hpp"
#include "../systems/scene_asset_paths.hpp"
#include "scenes_view.hpp"
#include "entities_view.hpp"
#include "components_view.hpp"
#include "scene_workflow.hpp"
#include "native_file_dialog.hpp"
#include "material_unification.hpp"
#include "project_creation_system.hpp"
#include "ui_scale_system.hpp"

#include <elem/checkbox.hpp>
#include <elem/combo_box.hpp>

#include <components/camera.hpp>
#include <components/directional_light.hpp>

#include <elem/button.hpp>
#include <elem/field.hpp>
#include <elem/icon.hpp>
#include <elem/inputbox.hpp>
#include <elem/menu_bar.hpp>
#include <elem/modal.hpp>
#include <elem/progress_bar.hpp>
#include <elem/text.hpp>
#include <elem/vector_field.hpp>
#include <elem/window.hpp>
#include <lay/linear.hpp>

#include <algorithm>
#include <cctype>
#include <charconv>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <string>
#include <utility>

namespace editor::ui {
namespace {

template<class Dock>
bgui::window* shortcut_window(Dock& dock) {
    if constexpr (requires { dock.focused_window(); }) return dock.focused_window();
    for (auto* item = bgui::get_keyboard_focus(); item; item = item->get_parent())
        if (auto* window = dynamic_cast<bgui::window*>(item); window && window->get_parent() == &dock)
            return window;
    return nullptr;
}

void cycle_workspace_windows(bgui::dock& dock, bool reverse) {
    std::vector<bgui::window*> windows;
    for (auto& [layer, children] : dock.get_elements())
        for (auto& child : children)
            if (auto* window = dynamic_cast<bgui::window*>(child.get()))
                windows.push_back(window);
    if (windows.empty()) return;
    if (reverse) std::reverse(windows.begin(), windows.end());
    const auto current = std::find(windows.begin(), windows.end(), shortcut_window(dock));
    const auto next = current == windows.end() || std::next(current) == windows.end()
        ? windows.begin() : std::next(current);
    dock.focus_window(*next);
    bgui::focus_keyboard(**next);
}

std::filesystem::path recent_projects_path() {
    return editor::distribution::user_path("editor-recent-projects.cfg");
}

void remember_project(const std::string& path) {
    std::string error;
    if (!recent_projects(recent_projects_path()).remember(path, error))
        std::cerr << "[editor] " << error << '\n';
}

// Glifos do ícone (Font Awesome: play / stop / pause)
constexpr const char* icon_play = "\xef\x81\x8b";
constexpr const char* icon_stop = "\xef\x81\x8d";
constexpr const char* icon_pause = "\xef\x81\x8c";

void apply_play_visual(
    bgui::button& button,
    bgui::icon& icon,
    const bool playing
) {
    button.remove_class("runtime-control-playing");
    if (playing)
        button.add_class("runtime-control-playing");
    icon.remove_class("runtime-control-icon-active");
    if (playing)
        icon.add_class("runtime-control-icon-active");
    icon.set_buffer(playing ? icon_stop : icon_play);
}

void apply_pause_visual(
    bgui::button& button,
    bgui::icon& icon,
    const bool paused
) {
    button.remove_class("runtime-control-playing");
    if (paused)
        button.add_class("runtime-control-playing");
    icon.remove_class("runtime-control-icon-active");
    if (paused)
        icon.add_class("runtime-control-icon-active");
    icon.set_buffer(icon_pause);
}

class dialog_content final : public bgui::linear {
public:
    dialog_content() : bgui::linear(bgui::orientation::vertical) {
        set_scrollable(true);
    }

    void on_update() override {
        const auto viewport = bgui::get_context_size();
        const float scale = bgui::get_global_scale();
        const bgui::vec2 size{
            std::clamp(viewport.x / scale - 64.f, 160.f, 420.f),
            std::clamp(viewport.y / scale - 120.f, 80.f, 380.f)
        };
        if (size.x != m_size.x || size.y != m_size.y) {
            style.layout.require_size(size.x, size.y);
            mark_style_dirty();
            m_size = size;
        }
        bgui::linear::on_update();
    }

private:
    bgui::vec2 m_size{0.f, 0.f};
};

void report_result(
    const char* action,
    const bool success,
    const std::string& error
) {
    if (success)
        std::clog << "[editor] " << action << " completed.\n";
    else
        std::cerr << "[editor] " << action << " failed: " << error << '\n';
}

std::string format_number(const float value) {
    char buffer[64];
    const auto result = std::to_chars(
        buffer,
        buffer + sizeof(buffer),
        value,
        std::chars_format::general,
        6
    );
    if (result.ec == std::errc{})
        return {buffer, result.ptr};
    return std::to_string(value);
}

bool parse_number(const std::string& buffer, float& value) {
    const auto result = std::from_chars(
        buffer.data(),
        buffer.data() + buffer.size(),
        value,
        std::chars_format::general
    );
    return result.ec == std::errc{} &&
        result.ptr == buffer.data() + buffer.size() &&
        std::isfinite(value);
}

std::shared_ptr<commons::directional_light> global_directional_light(
    const std::shared_ptr<commons::ecs>& registry
) {
    if (!registry)
        return nullptr;

    std::shared_ptr<commons::directional_light> result;
    registry->cada<commons::directional_light>(
        [&registry, &result](const std::uint32_t entity) {
            if ((registry->get_components(entity) & commons::component::COMPONENTE_CAM) != commons::component::COMPONENTE_NONE)
                return;
            result = registry->get<commons::directional_light>(entity);
        }
    );
    return result;
}

}

editor_ui::editor_ui(
    bgui::dock& editor_dock,
    bgui::dock& model_dock,
    bgui::dock& management_dock,
    bgui::menu_bar& menu_bar,
    bgui::linear& side_bar,
    ui_persistence_system& ui_persistence,
    project_persistence_system& project_persistence,
    std::shared_ptr<commons::ecs> registry,
    std::string project_path,
    std::filesystem::path build_directory
)
    : m_dock(editor_dock),
      m_model_dock(model_dock),
      m_management_dock(management_dock),
    m_menu_bar(&menu_bar),
      m_scripting_dock((management_dock.get_parent()?*management_dock.get_parent():bgui::get_layout()).add<bgui::dock>()),
      m_panel_manager(editor_dock),
      m_model_panel_manager(model_dock),
      m_management_panel_manager(management_dock),
      m_scripting_panel_manager(m_scripting_dock),
      m_ui_persistence(ui_persistence),
      m_project_persistence(project_persistence),
      m_registry(std::move(registry)),
      m_project_path(std::move(project_path)),
      m_build_directory(std::move(build_directory) / "exports"),
      m_repository_root(editor::distribution::path("source", BENGINE_REPOSITORY_ROOT)),
      m_build_process(std::make_unique<build_process>()) {
    m_scripting_dock.id="visual-scripting-workspace";
    m_scripting_dock.style.layout.require_mode(bgui::mode::match_parent,bgui::mode::match_parent);
    auto scripting_layout=m_scripting_dock.get_configuration();
    scripting_layout.left_ratio=.16f;scripting_layout.right_ratio=.10f;
    m_scripting_dock.apply_configuration(scripting_layout);
    create_project_modal(m_project_path, "");

    setup_menu(menu_bar, ui_persistence);
    setup_sidebar(side_bar);
}

void editor_ui::refresh_feature_settings() {
    m_visual_scripting_enabled = visual_scripting_enabled();
    if (m_workspace_navigation.buttons[3]) m_workspace_navigation.buttons[3]->set_enable(m_visual_scripting_enabled);
    if (!m_visual_scripting_enabled && m_context && m_context->workspace_mode == 3)
        set_workspace_mode(editor_workspace_mode::editor);
}

void editor_ui::set_workspace_mode(editor_workspace_mode mode) {
    if (mode == editor_workspace_mode::visual_scripting && !m_visual_scripting_enabled)
        mode = editor_workspace_mode::editor;
    const auto selected_mode =
        mode == editor_workspace_mode::model_editing ||
                mode == editor_workspace_mode::scene_management || mode==editor_workspace_mode::visual_scripting
            ? mode
            : editor_workspace_mode::editor;
    if (m_context) m_context->workspace_mode = static_cast<int>(selected_mode);
    if (m_scenes && selected_mode == editor_workspace_mode::scene_management) {
        m_scenes->show();
        m_scenes->refresh();
        if (m_show_scene_workflow) m_show_scene_workflow();
    }
    if(selected_mode==editor_workspace_mode::visual_scripting && m_show_scripting) m_show_scripting();
    m_scripting_dock.set_enable(selected_mode==editor_workspace_mode::visual_scripting);
    m_dock.set_enable(selected_mode == editor_workspace_mode::editor);
    m_model_dock.set_enable(
        selected_mode == editor_workspace_mode::model_editing
    );
    m_management_dock.set_enable(
        selected_mode == editor_workspace_mode::scene_management
    );

    const bgui::color icon_color{0.65f, 0.65f, 0.65f, 1.f};
    const bgui::color selected_icon_color{1.f, 1.f, 1.f, 1.f};

    const std::array modes{
        editor_workspace_mode::editor,
        editor_workspace_mode::model_editing,
        editor_workspace_mode::scene_management,
        editor_workspace_mode::visual_scripting
    };
    for (std::size_t index = 0; index < modes.size(); ++index) {
        const bool selected = selected_mode == modes[index];
        auto* icon = m_workspace_navigation.icons[index];
        auto* button = m_workspace_navigation.buttons[index];
        icon->remove_class("workspace-mode-icon");
        icon->remove_class("workspace-mode-icon-selected");
        icon->add_class(selected
            ? "workspace-mode-icon-selected"
            : "workspace-mode-icon");
        button->remove_class("workspace-mode-button-selected");
        if (selected)
            button->add_class("workspace-mode-button-selected");
    }
}

void editor_ui::create_build_modal() {
    if (m_build_dialog.modal) {
        m_build_dialog.modal->set_enable(true);
        return;
    }

    m_build_dialog.modal = &bgui::get_layout().add<
        bgui::modal,
        bgui::layer::overlay
    >();
    m_build_dialog.modal->content().add<bgui::text>(
        "Choose a target platform and export format.",
        .30f
    );
    const auto add_target = [this](const char* icon_name,
                                   const char* label,
                                   const char* requirements,
                                   const char* id,
                                   const build_target target) {
        auto& card = m_build_dialog.modal->content().add<bgui::button>(
            "",
            .30f,
            [this, target]() { select_build_target(target); }
        );
        card.id = id;
        card.get_label().set_enable(false);
        card.style.layout.require_mode(
            bgui::mode::match_parent,
            bgui::mode::wrap_content
        );
        card.style.layout.padding = bgui::vec4i{8};
        card.add_class("export-target-card");

        auto& icon = card.add<bgui::icon>(icon_name, .30f);
        icon.receives_input(false);
        icon.style.layout.require_mode(bgui::mode::pixel, bgui::mode::pixel);
        icon.style.layout.require_size(28.f, 28.f);

        auto& details = card.add<bgui::linear>(bgui::orientation::vertical);
        details.style.layout.require_mode(
            bgui::mode::match_parent,
            bgui::mode::wrap_content
        );
        auto& title = details.add<bgui::text>(label, .30f);
        title.receives_input(false);
        auto& description = details.add<bgui::text>(requirements, .24f);
        description.receives_input(false);

        if (target == build_target::linux)
            m_build_dialog.linux_target_button = &card;
        else
            m_build_dialog.windows_target_button = &card;
    };
    add_target(
        "linux",
        "Linux x64",
        "Native on Linux; Windows hosts use WSL2.",
        "export-target-linux",
        build_target::linux
    );
    add_target(
        "windows",
        "Windows x64",
        "Native on Windows; Linux hosts can cross-build.",
        "export-target-windows",
        build_target::windows
    );
    select_build_target(m_selected_build_target);

    m_build_dialog.modal->content().add<bgui::text>(
        tr("Game export directory"),
        .30f
    );
    m_build_dialog.directory_input = &panel::add_input(m_build_dialog.modal->content(),
        m_build_directory.string(),
        "Choose an export directory...",
        .30f
    );
    m_build_dialog.directory_input->m_enter_func = [this](const std::string& buffer) {
        m_build_directory = buffer;
    };
    auto& directory_actions = m_build_dialog.modal->content().add<bgui::linear>(
        bgui::orientation::horizontal
    );
    directory_actions.style.layout.require_mode(
        bgui::mode::match_parent,
        bgui::mode::wrap_content
    );
    m_build_dialog.directory_browse_button = &directory_actions.add<bgui::button>(
        tr("Browse"),
        .30f,
        [this]() {
            create_build_directory_modal();
        }
    );
    m_build_dialog.modal->content().add<bgui::text>(
        "Game files are exported to <directory>/<target>. Build files stay in the cache.",
        .30f
    );
    auto& compact = panel::add_checkbox(m_build_dialog.modal->content(),
        "Single executable (compressed assets, read directly without extraction)",
        .30f,
        m_build_dialog.single_executable
    );
    m_build_dialog.single_executable_checkbox = &compact;
    compact.set_on_change([this](bool value) { if (!m_build_running) m_build_dialog.single_executable = value; });
    m_build_dialog.modal->content().add<bgui::text>(
        "Precompiled runtime template (optional; empty uses the bundled template first)",
        .25f
    );
    auto& runtime_template = panel::add_input(
        m_build_dialog.modal->content(),
        m_runtime_template.string(),
        "Template folder...",
        .30f
    );
    m_build_dialog.runtime_template_input = &runtime_template;
    runtime_template.m_enter_func = [this](const std::string& value) { if (!m_build_running) m_runtime_template = value; };
    m_build_dialog.export_button = &m_build_dialog.modal->content().add<bgui::button>(
        "Export",
        .30f,
        [this]() { start_platform_build(m_selected_build_target); }
    );
    m_build_dialog.export_button->add_class("primary");
    m_build_dialog.status = &m_build_dialog.modal->content().add<bgui::text>(
        tr("No build started."),
        .30f
    );
    m_build_dialog.progress = &m_build_dialog.modal->content().add<bgui::progress_bar>(
        0.f,
        100.f,
        0.f
    );
    m_build_dialog.progress->style.layout.require_mode(
        bgui::mode::match_parent,
        bgui::mode::pixel
    );
    m_build_dialog.progress->style.layout.require_height(bgui::mode::pixel, 12.f);
    m_build_dialog.modal->set_confirmation_text(tr("Close"));
    m_build_dialog.modal->set_on_confirm([this]() {
        m_build_dialog.modal = nullptr;
        m_build_dialog.runtime_template_input = nullptr;
        m_build_dialog.single_executable_checkbox = nullptr;
        m_build_dialog.status = nullptr;
        m_build_dialog.progress = nullptr;
        m_build_dialog.directory_input = nullptr;
        m_build_dialog.directory_browse_button = nullptr;
        m_build_dialog.linux_target_button = nullptr;
        m_build_dialog.windows_target_button = nullptr;
        m_build_dialog.export_button = nullptr;
    });
    set_build_controls_enabled(!m_build_running);
}

void editor_ui::open_game_settings_modal() {
    auto& modal = bgui::get_layout().add<bgui::modal, bgui::layer::overlay>();
    auto& content = modal.content();
    content.add<bgui::text>("Configure the exported game's identity and startup display.", .30f);
    auto game_name_value = m_project_persistence.game_name();
    if (game_name_value.empty())
        game_name_value = std::filesystem::path(m_project_path).stem().string();
    auto& game_name = content.add<bgui::inputbox>(
        game_name_value, "Game name", .30f
    );
    auto& window_title = content.add<bgui::inputbox>(
        m_project_persistence.window_title(), "Window title", .30f
    );
    auto& fullscreen = panel::add_checkbox(
        content, "Start in fullscreen", .30f,
        m_project_persistence.start_fullscreen()
    );
    auto& resolution = content.add<bgui::linear>(bgui::orientation::horizontal);
    resolution.style.layout.require_mode(
        bgui::mode::match_parent, bgui::mode::wrap_content
    );
    resolution.add<bgui::text>("Windowed resolution", .28f);
    auto& width = resolution.add<bgui::inputbox>(
        std::to_string(m_project_persistence.startup_width()),
        "Width", .30f, nullptr, bgui::input_mode::number
    );
    auto& height = resolution.add<bgui::inputbox>(
        std::to_string(m_project_persistence.startup_height()),
        "Height", .30f, nullptr, bgui::input_mode::number
    );
    auto& status = content.add<bgui::text>("", .28f);
    content.add<bgui::button>("Save settings", .30f,
        [this, &modal, &game_name, &window_title, &fullscreen,
         &width, &height, &status] {
            const auto parse_dimension = [](const std::string& value, int minimum,
                                            int maximum, int& result) {
                const auto parsed = std::from_chars(
                    value.data(), value.data() + value.size(), result
                );
                return parsed.ec == std::errc{} &&
                    parsed.ptr == value.data() + value.size() &&
                    result >= minimum && result <= maximum;
            };
            const auto name = game_name.get_buffer();
            const auto title = window_title.get_buffer();
            int startup_width{}, startup_height{};
            if (name.empty() || title.empty()) {
                status.set_buffer("Game name and window title cannot be empty.");
                return;
            }
            if (!parse_dimension(width.get_buffer(), 320, 7680, startup_width) ||
                !parse_dimension(height.get_buffer(), 200, 4320, startup_height)) {
                status.set_buffer(
                    "Resolution must be between 320x200 and 7680x4320."
                );
                return;
            }

            const auto previous_name = m_project_persistence.game_name();
            const auto previous_title = m_project_persistence.window_title();
            const auto previous_fullscreen = m_project_persistence.start_fullscreen();
            const auto previous_width = m_project_persistence.startup_width();
            const auto previous_height = m_project_persistence.startup_height();
            m_project_persistence.set_game_name(name);
            m_project_persistence.set_window_title(title);
            m_project_persistence.set_start_fullscreen(fullscreen.checked());
            m_project_persistence.set_startup_resolution(startup_width, startup_height);
            std::string error;
            if (!m_project_persistence.save(m_project_path, error)) {
                m_project_persistence.set_game_name(previous_name);
                m_project_persistence.set_window_title(previous_title);
                m_project_persistence.set_start_fullscreen(previous_fullscreen);
                m_project_persistence.set_startup_resolution(
                    previous_width, previous_height
                );
                status.set_buffer("Could not save game settings: " + error);
                return;
            }
            modal.set_enable(false);
        });
    modal.set_confirmation_text("Cancel");
}

void editor_ui::open_build_modal() {
    create_build_modal();
}

void editor_ui::select_build_target(const build_target target) {
    if (m_build_running && target != m_selected_build_target)
        return;
    m_selected_build_target = target;
    const auto update_selection = [target](bgui::button* button, const build_target button_target) {
        if (!button)
            return;
        button->remove_class("export-target-card-selected");
        if (target == button_target)
            button->add_class("export-target-card-selected");
    };
    update_selection(m_build_dialog.linux_target_button, build_target::linux);
    update_selection(m_build_dialog.windows_target_button, build_target::windows);
}

void editor_ui::set_build_controls_enabled(const bool enabled) {
    if (m_build_dialog.directory_input) m_build_dialog.directory_input->set_enable(enabled);
    if (m_build_dialog.directory_browse_button) m_build_dialog.directory_browse_button->set_enable(enabled);
    if (m_build_dialog.runtime_template_input) m_build_dialog.runtime_template_input->set_enable(enabled);
    if (m_build_dialog.single_executable_checkbox) m_build_dialog.single_executable_checkbox->set_enable(enabled);
    if (m_build_dialog.linux_target_button) m_build_dialog.linux_target_button->set_enable(enabled);
    if (m_build_dialog.windows_target_button) m_build_dialog.windows_target_button->set_enable(enabled);
    if (m_build_dialog.export_button) m_build_dialog.export_button->set_enable(enabled);
}

void editor_ui::start_platform_build(const build_target target) {
    create_build_modal();
    if (m_build_running) {
        if (m_build_dialog.status)
            m_build_dialog.status->set_buffer("A platform build is already running.");
        return;
    }
    if (m_runtime_controls.is_playing) {
        if (m_build_dialog.status)
            m_build_dialog.status->set_buffer("Stop Play mode before building.");
        return;
    }

    std::string error;
    if (m_build_dialog.runtime_template_input) m_runtime_template = m_build_dialog.runtime_template_input->get_buffer();
    if (!m_build_dialog.directory_input ||
        m_build_dialog.directory_input->get_buffer().empty()) {
        error = "Choose a build output directory.";
    } else {
        std::error_code path_error;
        auto selected_directory = std::filesystem::absolute(
            m_build_dialog.directory_input->get_buffer(),
            path_error
        ).lexically_normal();
        if (path_error) {
            error = "Could not resolve build directory: " +
                path_error.message();
        } else {
            const bool path_exists = std::filesystem::exists(
                selected_directory,
                path_error
            );
            if (path_error) {
                error = "Could not inspect build directory: " +
                    path_error.message();
            } else if (path_exists &&
                       !std::filesystem::is_directory(
                           selected_directory,
                           path_error
                       ) &&
                       !path_error) {
                error = "The selected build path is not a directory.";
            } else if (path_error) {
                error = "Could not inspect build directory: " +
                    path_error.message();
            } else {
                m_build_directory = selected_directory;
                m_build_dialog.directory_input->set_buffer(
                    m_build_directory.string()
                );
            }
        }
    }
    if (error.empty() &&
        (m_build_directory.empty() || m_repository_root.empty())) {
        error = "Could not locate the source or build directory.";
    }
    if (error.empty() && !m_project_persistence.save(m_project_path, error)) {
        error = "Could not save the game before export: " + error;
    }
    if (!error.empty() ||
        !m_build_process->start(
            m_repository_root,
            m_build_directory,
            target,
            std::filesystem::absolute(m_project_path),
            game_export_options{m_build_dialog.single_executable, m_runtime_template},
            error
        )) {
        if (error.empty())
            error = "Could not locate the source or build directory.";
        if (m_build_dialog.status)
            m_build_dialog.status->set_buffer("Build could not start: " + error);
        report_result("Building platform target", false, error);
        return;
    }

    m_build_running = true;
    set_build_controls_enabled(false);
    if (m_build_dialog.status)
        m_build_dialog.status->set_buffer(
            std::string("Preparing ") +
            (target == build_target::windows ? "Windows" : "Linux") +
            " x64 export..."
        );
    if (m_build_dialog.progress)
        m_build_dialog.progress->set_value(0.f);
    std::clog << "[editor] Platform build started; output: "
              << m_build_process->log_path().string() << '\n';
}

void editor_ui::create_build_directory_modal() {
    std::string error;
    const auto selected = editor::browse_native(
        m_build_dialog.directory_input->get_buffer(), true, error);
    if (!selected.empty()) {
        m_build_directory = selected;
        m_build_dialog.directory_input->set_buffer(selected.string());
    }
    if (!error.empty() && m_build_dialog.status)
        m_build_dialog.status->set_buffer(error);
}

void editor_ui::update_build_process() {
    if (!m_build_running)
        return;

    std::string error;
    if (m_build_process->running(error)) {
        if (!error.empty()) {
            m_build_running = false;
            set_build_controls_enabled(true);
            if (m_build_dialog.status)
                m_build_dialog.status->set_buffer("Build status unavailable: " + error);
            report_result("Checking build", false, error);
        }
        std::string status;
        const float progress = m_build_process->progress(status);
        if (m_build_dialog.status && !status.empty())
            m_build_dialog.status->set_buffer(status);
        if (m_build_dialog.progress)
            m_build_dialog.progress->set_value(progress);
        return;
    }

    m_build_running = false;
    set_build_controls_enabled(true);
    const auto exit_code = m_build_process->exit_code();
    const bool succeeded = exit_code == 0;
    std::string final_status;
    const float final_progress = m_build_process->progress(final_status);
    if (succeeded && m_build_dialog.progress)
        m_build_dialog.progress->set_value(final_progress);
    const auto failure = (exit_code == 6 || !editor::distribution::root().empty()) &&
        final_progress == 0.f && !final_status.empty() && final_status != "Starting platform build..."
        ? final_status
        : "Build failed (exit code " + std::to_string(exit_code) + ")";
    if (m_build_dialog.status)
        m_build_dialog.status->set_buffer(
            succeeded ? final_status : failure
        );
    report_result(
        "Building platform target",
        succeeded,
        succeeded
            ? std::string{}
            : failure + "\nBuild output: " + m_build_process->log_path().string()
    );
}

void editor_ui::set_history_callbacks(
    std::function<void()> undo_callback,
    std::function<void()> redo_callback
) {
    m_undo_callback = std::move(undo_callback);
    m_redo_callback = std::move(redo_callback);
}

void editor_ui::set_editor_commands(
    std::shared_ptr<editor_commands> commands
) {
    m_commands = std::move(commands);
}

void editor_ui::create_global_lighting_modal() {
    m_environment_dialog.global_lighting_modal = &bgui::get_layout().add<
        bgui::modal,
        bgui::layer::overlay
    >();
    m_environment_dialog.global_lighting_modal->content().add<bgui::text>(
        tr("Configure the scene's global directional light."),
        .30f
    );

    auto add_vector = [this](
        const std::string& label,
        std::array<bgui::inputbox*, 3>& inputs
    ) {
        auto& field = m_environment_dialog.global_lighting_modal->content().add<bgui::vector_field>(
            label,
            std::vector<std::string>{"X", "Y", "Z"},
            0.28f
        );
        for (std::size_t axis = 0; axis < inputs.size(); ++axis) {
            inputs[axis] = &field.get_component(axis);
            inputs[axis]->add_class("editor-input");
        }
    };
    add_vector("Ray direction", m_environment_dialog.light_direction_inputs);
    add_vector("Ambient", m_environment_dialog.light_ambient_inputs);
    add_vector("Color", m_environment_dialog.light_color_inputs);

    auto& intensity = m_environment_dialog.global_lighting_modal->content().add<bgui::vector_field>(
        "Intensity",
        std::vector<std::string>{"Value"},
        0.28f
    );
    m_environment_dialog.light_intensity_input = &intensity.get_component(0);
    m_environment_dialog.light_intensity_input->add_class("editor-input");
    m_environment_dialog.global_lighting_modal->set_confirmation_text(tr("Apply"));
    m_environment_dialog.global_lighting_modal->set_on_confirm([this]() {
        auto light = global_directional_light(m_registry);
        std::array<float, 3> direction{};
        std::array<float, 3> ambient{};
        std::array<float, 3> color{};
        float intensity_value{};
        const auto read_vector = [](const auto& inputs, auto& values) {
            for (std::size_t axis = 0; axis < inputs.size(); ++axis)
                if (!inputs[axis] ||
                    !parse_number(inputs[axis]->get_buffer(), values[axis]))
                    return false;
            return true;
        };
        if (!read_vector(m_environment_dialog.light_direction_inputs, direction) ||
            !read_vector(m_environment_dialog.light_ambient_inputs, ambient) ||
            !read_vector(m_environment_dialog.light_color_inputs, color) ||
            !m_environment_dialog.light_intensity_input ||
            !parse_number(
                m_environment_dialog.light_intensity_input->get_buffer(),
                intensity_value
            )) {
            report_result(
                "Applying global lighting settings",
                false,
                "Enter a valid finite number in every field."
            );
        } else if (!m_registry) {
            report_result(
                "Applying global lighting settings",
                false,
                "The scene registry is unavailable."
            );
        } else {
            if (!light) {
                auto entity = m_registry->create();
                m_registry->add<commons::directional_light>(
                    entity,
                    bgui::vec3{-0.2f, -1.f, -0.3f},
                    bgui::vec3{0.15f, 0.15f, 0.15f, 0.15f},
                    bgui::vec3{1.f, 1.f, 1.f},
                    1.f
                );
                light = m_registry->get<commons::directional_light>(entity.id);
            }
            light->direction = {direction[0], direction[1], direction[2]};
            light->ambient = {ambient[0], ambient[1], ambient[2]};
            light->color = {color[0], color[1], color[2]};
            light->intensity = intensity_value;
            report_result("Applying global lighting settings", true, {});
        }

        m_environment_dialog.global_lighting_modal = nullptr;
        m_environment_dialog.light_direction_inputs = {};
        m_environment_dialog.light_ambient_inputs = {};
        m_environment_dialog.light_color_inputs = {};
        m_environment_dialog.light_intensity_input = nullptr;
    });
}

void editor_ui::open_global_lighting_modal() {
    create_global_lighting_modal();

    const auto light = global_directional_light(m_registry);
    const commons::directional_light defaults{
        {-0.2f, -1.f, -0.3f},
        bgui::vec3{0.15f, 0.15f, 0.15f},
        bgui::vec3{1.f, 1.f, 1.f},
        1.f
    };
    const auto& values = light ? *light : defaults;
    const auto set_vector = [](const auto& inputs, const bgui::vec3& vector) {
        for (std::size_t axis = 0; axis < inputs.size(); ++axis)
            inputs[axis]->set_buffer(format_number(vector[axis]));
    };
    set_vector(m_environment_dialog.light_direction_inputs, values.direction);
    set_vector(m_environment_dialog.light_ambient_inputs, values.ambient);
    set_vector(m_environment_dialog.light_color_inputs, values.color);
    m_environment_dialog.light_intensity_input->set_buffer(format_number(values.intensity));
    m_environment_dialog.global_lighting_modal->set_enable(true);
}

void editor_ui::create_global_physics_modal() {
    m_environment_dialog.global_physics_modal = &bgui::get_layout().add<
        bgui::modal,
        bgui::layer::overlay
    >();
    m_environment_dialog.global_physics_modal->content().add<bgui::text>(
        tr("Configure global gravity for this project."),
        .30f
    );
    auto& gravity = m_environment_dialog.global_physics_modal->content().add<bgui::vector_field>(
        "Gravity",
        std::vector<std::string>{"X", "Y", "Z"},
        0.28f
    );
    for (std::size_t axis = 0; axis < m_environment_dialog.gravity_inputs.size(); ++axis) {
        m_environment_dialog.gravity_inputs[axis] = &gravity.get_component(axis);
        m_environment_dialog.gravity_inputs[axis]->add_class("editor-input");
    }
    m_environment_dialog.global_physics_modal->set_confirmation_text(tr("Apply"));
    m_environment_dialog.global_physics_modal->set_on_confirm([this]() {
        std::array<float, 3> gravity_value{};
        bool valid = true;
        for (std::size_t axis = 0; axis < m_environment_dialog.gravity_inputs.size(); ++axis)
            valid = valid && m_environment_dialog.gravity_inputs[axis] &&
                parse_number(
                    m_environment_dialog.gravity_inputs[axis]->get_buffer(),
                    gravity_value[axis]
                );

        if (!valid) {
            report_result(
                "Applying global physics settings",
                false,
                "Enter a valid finite number in every gravity field."
            );
        } else {
            m_project_persistence.set_global_gravity(gravity_value);
            report_result("Applying global physics settings", true, {});
        }
        m_environment_dialog.global_physics_modal = nullptr;
        m_environment_dialog.gravity_inputs = {};
    });
}

void editor_ui::open_global_physics_modal() {
    create_global_physics_modal();
    const auto& gravity = m_project_persistence.global_gravity();
    for (std::size_t axis = 0; axis < m_environment_dialog.gravity_inputs.size(); ++axis)
        m_environment_dialog.gravity_inputs[axis]->set_buffer(format_number(gravity[axis]));
    m_environment_dialog.global_physics_modal->set_enable(true);
}

void editor_ui::open_editor_camera_modal() {
    if (!m_context || !m_context->registry || !m_context->editor_camera_entity ||
        !m_context->registry->is_alive(*m_context->editor_camera_entity))
        return;

    const auto camera_id = *m_context->editor_camera_entity;
    const auto camera = m_context->registry->get<commons::camera>(camera_id);
    if (!camera)
        return;

    m_context->selected_entity = camera_id;
    for (auto& [layer, elements] : m_dock.get_elements()) {
        (void)layer;
        for (const auto& element : elements) {
            auto* window = dynamic_cast<bgui::window*>(element.get());
            if (window && window->get_title().get_buffer() == tr("Inspector")) {
                m_dock.focus_window(window);
                break;
            }
        }
    }

    if (m_environment_dialog.editor_camera_modal) {
        m_environment_dialog.editor_camera_modal->set_enable(true);
        return;
    }

    auto& modal = bgui::get_layout().add<bgui::modal, bgui::layer::overlay>();
    m_environment_dialog.editor_camera_modal = &modal;
    modal.add<bgui::text>(tr("Editor Camera Settings"), 0.4f);
    modal.add<bgui::text>(tr("Configure the editor camera projection."), .30f);

    const std::array labels{"Field of View", "Near Clip", "Far Clip", "Orthographic Scale"};
    std::array<bgui::inputbox*, labels.size()> inputs{};
    const std::array values{camera->config.fov, camera->config.corte_curto,
        camera->config.corte_longo, camera->config.scale};
    for (std::size_t i = 0; i < inputs.size(); ++i) {
        auto& field = panel::add_field(modal.content(), labels[i], format_number(values[i]), .30f);
        inputs[i] = &field.get_inputbox();
        inputs[i]->add_class("editor-input");
    }
    auto& orthographic = panel::add_checkbox(
        modal.content(), "Orthographic", .30f, camera->config.flag_orth
    );
    auto& status = modal.add<bgui::text>("", .30f);
    modal.set_confirmation_text(tr("Cancel"));
    modal.set_on_confirm([this]() { m_environment_dialog.editor_camera_modal = nullptr; });

    modal.add<bgui::button>(tr("Apply"), .30f,
        [this, camera, camera_id, inputs, orthographic = &orthographic,
         status = &status, surface = &modal]() {
            if (!m_context || !m_context->registry ||
                !m_context->registry->is_alive(camera_id) ||
                m_context->registry->get<commons::camera>(camera_id) != camera) {
                status->set_buffer("The editor camera is no longer available.");
                return;
            }

            std::array<float, 4> next{};
            for (std::size_t i = 0; i < inputs.size(); ++i) {
                if (!inputs[i] || !parse_number(inputs[i]->get_buffer(), next[i])) {
                    status->set_buffer("Enter a valid finite number in every field.");
                    return;
                }
            }
            if (next[0] < 1.f || next[0] > 179.f ||
                next[1] <= 0.f || next[2] <= next[1] || next[3] <= 0.f) {
                status->set_buffer("Use FOV 1-179, near > 0 and below far, far > near, and scale > 0.");
                return;
            }

            const std::array previous{
                camera->config.fov, camera->config.corte_curto,
                camera->config.corte_longo, camera->config.scale
            };
            const bool previous_orthographic = camera->config.flag_orth;
            const bool next_orthographic = orthographic->checked();
            camera->config.fov = next[0];
            camera->config.corte_curto = next[1];
            camera->config.corte_longo = next[2];
            camera->config.scale = next[3];
            camera->config.flag_orth = next_orthographic;
            if (previous != next || previous_orthographic != next_orthographic) {
                m_context->record_action(
                    [camera, previous, previous_orthographic]() {
                        camera->config.fov = previous[0];
                        camera->config.corte_curto = previous[1];
                        camera->config.corte_longo = previous[2];
                        camera->config.scale = previous[3];
                        camera->config.flag_orth = previous_orthographic;
                    },
                    [camera, next, next_orthographic]() {
                        camera->config.fov = next[0];
                        camera->config.corte_curto = next[1];
                        camera->config.corte_longo = next[2];
                        camera->config.scale = next[3];
                        camera->config.flag_orth = next_orthographic;
                    }
                );
            }

            m_environment_dialog.editor_camera_modal = nullptr;
            surface->set_enable(false);
            bgui::add_function([parent = surface->get_parent(), surface]() {
                if (parent)
                    parent->remove(surface);
            });
        });
}

void editor_ui::refresh_project_picker(const std::string& initial) {
    std::string error;
    const auto selected = editor::browse_native(initial, false, error);
    if (!selected.empty() && m_project_dialog.project_directory_input)
        m_project_dialog.project_directory_input->set_buffer(selected.string());
    if (!error.empty() && m_project_dialog.picker_status)
        m_project_dialog.picker_status->set_buffer(error);
}

bool editor_ui::load_project_selection() {
    if (!m_project_dialog.project_directory_input || !m_project_dialog.project_modal)
        return false;

    std::filesystem::path selected_path(
        m_project_dialog.project_directory_input->get_buffer()
    );
    if (selected_path.empty()) {
        m_project_dialog.picker_status->set_buffer("Select a project folder or file.");
        return false;
    }

    std::error_code error;
    if (!std::filesystem::is_directory(selected_path, error)) {
        if (error) {
            m_project_dialog.picker_status->set_buffer(
                "Could not inspect selected path: " + error.message()
            );
            return false;
        }
    } else {
        const auto root = selected_path;
        std::filesystem::path main_scene;
        std::ifstream marker(root / ".bengine-main-scene");
        if (marker) {
            std::string marker_contents;
            std::getline(marker, marker_contents);
            if (!marker_contents.empty())
                main_scene = root / marker_contents;
        }
        if (marker.bad()) {
            m_project_dialog.picker_status->set_buffer(
                "Could not read the project's main-scene marker."
            );
            return false;
        }

        const std::vector<std::filesystem::path> candidates{
            root / "project.bengine",
            main_scene,
            root / "game.world",
            root / "main.scene"
        };
        selected_path.clear();
        for (const auto& candidate : candidates) {
            if (candidate.empty())
                continue;
            error.clear();
            if (std::filesystem::is_regular_file(candidate, error) && !error) {
                selected_path = candidate;
                break;
            }
        }
        if (selected_path.empty()) {
            m_project_dialog.picker_status->set_buffer(
                "No project file found. Select a .bengine, .world, or .scene file."
            );
            return false;
        }
    }

    selected_path = std::filesystem::absolute(selected_path, error).lexically_normal();
    if (error) {
        m_project_dialog.picker_status->set_buffer(
            "Could not resolve selected project: " + error.message()
        );
        return false;
    }

    std::string load_error;
    if (!prepare_project_transition(load_error)) {
        m_project_dialog.picker_status->set_buffer(load_error);
        return false;
    }
    m_project_dialog.project_modal->set_enable(false);
    return dispatch_load(selected_path.string(), [this, selected_path](bool success, const std::string& load_error) {
        if (!success) {
            report_result("Loading project", false, load_error);
            m_project_dialog.picker_status->set_buffer(load_error);
            m_project_dialog.project_modal->set_enable(true);
            return;
        }
        m_project_path = selected_path.string();
        remember_project(m_project_path);
        report_result("Loading project", true, {});
        if (m_project_loaded_callback) m_project_loaded_callback(m_project_path);
        m_project_dialog.project_modal->set_enable(false);
    });
}

bool editor_ui::prepare_project_transition(std::string& error) {
    if (m_project_load_pending) {
        error = "A project is already loading.";
        return false;
    }
    if (!stop_runtime_for_edit(error))
        return false;
    if (!m_project_path.empty() && m_project_persistence.has_unsaved_changes(m_project_path)) {
        error = "Save the current project before switching projects or scenes.";
        return false;
    }
    return !m_project_unloading_callback || m_project_unloading_callback(error);
}

bool editor_ui::dispatch_load(const std::string& path, std::function<void(bool, const std::string&)> complete,
    const std::filesystem::path& scene) {
    if (!m_load_dispatcher) {
        std::string error;
        const bool result = scene.empty() ? m_project_persistence.load(path, error)
            : m_project_persistence.switch_scene(path, scene, error);
        complete(result, error);
        return result;
    }
    m_project_load_pending = true;
    m_load_dispatcher([this, path, scene, complete = std::move(complete)] {
        std::string error;
        const bool result = run_project_with_modal(m_project_persistence, path, error, false, scene);
        m_project_load_pending = false;
        complete(result, error);
    });
    return true;
}

void editor_ui::create_project_modal(
    const std::string& selected_path,
    const std::string& status
) {
    m_project_dialog.project_modal = &bgui::get_layout().add<
        bgui::modal,
        bgui::layer::overlay
    >();
    m_project_dialog.project_modal->set_enable(false);
    m_project_dialog.project_modal->content().add<bgui::text>(tr("Project Manager"), 0.46f);
    m_project_dialog.project_modal->content().add<bgui::text>(tr("Recent projects"), .30f);
    std::ifstream recent_input(recent_projects_path());
    std::size_t recent_count = 0;
    for (std::string recent; std::getline(recent_input, recent);) {
        std::error_code recent_error;
        if (recent.empty() ||
            !std::filesystem::is_regular_file(recent, recent_error) || recent_error)
            continue;
        const auto recent_path = std::filesystem::path(recent);
        auto& recent_button = m_project_dialog.project_modal->content().add<context_action_button>(
            recent_path.parent_path().filename().string() + "  —  " + recent,
            0.28f,
            [this, recent]() {
                if (m_project_dialog.project_directory_input)
                    m_project_dialog.project_directory_input->set_buffer(recent);
                load_project_selection();
            }
        );
        configure_project_context_menu(recent_button, recent,
            [this]() { return std::filesystem::path(m_project_path); },
            [this, recent]() { m_project_dialog.project_directory_input->set_buffer(recent); load_project_selection(); },
            [row = &recent_button]() { row->set_enable(false); },
            [this](const auto& error) { m_project_dialog.picker_status->set_buffer(error); });
        recent_button.style.layout.require_mode(
            bgui::mode::match_parent,
            bgui::mode::wrap_content
        );
        ++recent_count;
        if (recent_count == 6)
            break;
    }
    if (recent_count == 0)
        m_project_dialog.project_modal->content().add<bgui::text>(tr("No recent projects"), .30f);
    m_project_dialog.project_modal->content().add<bgui::text>(
        tr("Open an existing project"),
        .30f
    );
    m_project_dialog.project_directory_input = &panel::add_input(m_project_dialog.project_modal->content(),
        selected_path,
        "Project directory or file...",
        .30f
    );
    auto& path_actions = m_project_dialog.project_modal->content().add<bgui::linear>(
        bgui::orientation::horizontal
    );
    path_actions.style.layout.require_mode(
        bgui::mode::match_parent,
        bgui::mode::wrap_content
    );
    path_actions.add<bgui::button>(
        tr("Browse"),
        .30f,
        [this]() {
            if (m_project_dialog.project_directory_input)
                refresh_project_picker(m_project_dialog.project_directory_input->get_buffer());
        }
    );
    path_actions.add<bgui::button>(tr("New Project..."), .30f, [this]() {
        create_new_project_modal();
        if (m_project_dialog.new_project_modal)
            m_project_dialog.new_project_modal->set_enable(true);
    });
    m_project_dialog.picker_status = &m_project_dialog.project_modal->content().add<bgui::text>(
        status,
        .30f
    );
    path_actions.add<bgui::button>(tr("Open"), .30f, [this]() { load_project_selection(); });
    m_project_dialog.project_modal->set_confirmation_text(tr("Cancel"));
    m_project_dialog.project_modal->set_on_confirm([this]() {
        m_project_dialog.project_modal = nullptr;
        m_project_dialog.project_directory_input = nullptr;
        m_project_dialog.picker_status = nullptr;
    });
}

void editor_ui::create_new_project_modal() {
    if (m_project_dialog.new_project_modal)
        return;
    m_project_dialog.new_project_modal = &bgui::get_layout().add<
        bgui::modal,
        bgui::layer::overlay
    >();
    m_project_dialog.new_project_modal->set_enable(false);
    auto& content = m_project_dialog.new_project_modal->content();
    content.add<bgui::text>(tr("Create a project"), 0.4f);
    content.add<bgui::text>(
        tr("A project folder with the starter scene and asset folders will be created."),
        .30f
    );
    content.add<bgui::text>(tr("Project name"), .30f);
    m_project_dialog.new_project_name_input = &panel::add_input(content,
        "New Project", "Project name", .30f
    );
    content.add<bgui::text>(tr("Location"), .30f);
    const auto default_location = std::filesystem::path(m_project_path).parent_path();
    m_project_dialog.new_project_location_input = &panel::add_input(content,
        default_location.empty()
            ? std::filesystem::current_path().string()
            : default_location.string(),
        "Parent folder", .30f
    );
    content.add<bgui::text>("Template", .30f);
    auto& project_template_choice = content.add<bgui::combo_box>(
        std::vector<std::string>{"Projeto vazio", "FPP · Circuito de obstáculos"}, .30f);
    project_template_choice.style.layout.require_width(bgui::mode::match_parent);
    auto& status = content.add<bgui::text>("", .30f);
    auto& actions = content.add<bgui::linear>(bgui::orientation::horizontal);
    actions.style.layout.require_mode(
        bgui::mode::match_parent,
        bgui::mode::wrap_content
    );
    actions.add<bgui::button>(tr("Browse..."), .30f, [this, &status]() {
        std::string error;
        const auto selected = editor::browse_native(
            m_project_dialog.new_project_location_input->get_buffer(), true, error);
        if (!selected.empty())
            m_project_dialog.new_project_location_input->set_buffer(selected.string());
        if (!error.empty())
            status.set_buffer(error);
    });
    m_project_dialog.new_project_modal->set_confirmation_text(tr("Cancel"));
    m_project_dialog.new_project_modal->set_on_confirm([this]() {
        m_project_dialog.new_project_modal = nullptr;
        m_project_dialog.new_project_name_input = nullptr;
        m_project_dialog.new_project_location_input = nullptr;
    });
    actions.add<bgui::button>(tr("Create Project"), .30f, [this, &status, &project_template_choice]() {
        const auto name = m_project_dialog.new_project_name_input->get_buffer();
        const auto first = name.find_first_not_of(" \t\r\n");
        const std::filesystem::path name_path(name);
        if (first == std::string::npos || name_path.has_parent_path() ||
            name == "." || name == "..") {
            status.set_buffer("Enter a project name without folder separators.");
            return;
        }
        if (m_project_dialog.new_project_location_input->get_buffer().empty()) {
            status.set_buffer("Choose a parent folder for the new project.");
            return;
        }
        const auto folder = std::filesystem::path(
            m_project_dialog.new_project_location_input->get_buffer()
        ) / name;
        std::string error;
        const auto preset = project_template_choice.get_selected_index() == 1
            ? project_template::fpp : project_template::empty;
        if (!prepare_project_transition(error) || !create_project_files(folder, error, preset)) {
            status.set_buffer(error);
            return;
        }
        const auto project_file = project_file_path(folder).string();
        m_project_dialog.new_project_modal->set_enable(false);
        const bool manager_was_open = m_project_dialog.project_modal && m_project_dialog.project_modal->is_enabled();
        if (manager_was_open)
            m_project_dialog.project_modal->set_enable(false);
        dispatch_load(project_file, [this, project_file, manager_was_open, status_ptr = &status](bool success, const std::string& error) {
            if (!success) {
                status_ptr->set_buffer(error);
                m_project_dialog.new_project_modal->set_enable(true);
                if (manager_was_open)
                    m_project_dialog.project_modal->set_enable(true);
                return;
            }
            m_project_path = project_file;
            remember_project(m_project_path);
            if (m_project_loaded_callback) m_project_loaded_callback(m_project_path);
            m_project_dialog.new_project_modal->set_enable(false);
            if (m_project_dialog.project_modal) m_project_dialog.project_modal->set_enable(false);
            report_result("Creating project", true, {});
        });
    });
}

void editor_ui::create_exit_modal() {
    m_project_dialog.exit_modal = &bgui::get_layout().add<
        bgui::modal,
        bgui::layer::overlay
    >();
    m_project_dialog.exit_modal->content().add<bgui::text>(
        tr("Save changes before closing the editor?"),
        .30f
    );
    m_project_dialog.exit_modal->set_confirmation_text(tr("Save and Exit"));
    m_project_dialog.exit_modal->set_on_confirm([this]() {
        std::string error;
        if (!m_project_persistence.save(m_project_path, error)) {
            report_result("Saving project before exit", false, error);
            m_project_dialog.exit_modal = nullptr;
            create_exit_modal();
            return;
        }

        report_result("Saving project before exit", true, {});
        m_project_dialog.exit_modal = nullptr;
        if (m_exit_callback)
            m_exit_callback();
    });
    auto& exit_actions = m_project_dialog.exit_modal->content().add<bgui::linear>(
        bgui::orientation::horizontal
    );
    exit_actions.style.layout.require_mode(
        bgui::mode::match_parent,
        bgui::mode::wrap_content
    );
    exit_actions.add<bgui::button>(tr("Discard and Exit"), .30f, [this]() {
        if (m_project_dialog.exit_modal)
            m_project_dialog.exit_modal->set_enable(false);
        if (m_exit_callback)
            m_exit_callback();
    });
    exit_actions.add<bgui::button>(tr("Cancel"), .30f, [this]() {
        if (m_project_dialog.exit_modal)
            m_project_dialog.exit_modal->set_enable(false);
    });
}

void editor_ui::set_loaded_project_path(const std::string& path) {
    m_project_path = path;
    remember_project(path);
    if (m_project_loaded_callback) m_project_loaded_callback(path);
}

void editor_ui::open_project(const std::string& path) {
    std::string error;
    if (!prepare_project_transition(error)) { report_result("Loading project", false, error); return; }
    dispatch_load(path, [this, path](bool success, const std::string& error) {
        if (success) set_loaded_project_path(path);
        else report_result("Loading project", false, error);
    });
}

void editor_ui::set_project_loaded_callback(
    std::function<void(const std::string&)> callback
) {
    m_project_loaded_callback = std::move(callback);
}

void editor_ui::set_play_state_callback(
    std::function<bool(bool, std::string&)> callback
) {
    m_play_state_callback = std::move(callback);
}

void editor_ui::set_runtime_controls_parent(bgui::linear& parent) {
    if (m_runtime_controls.play_button)
        throw std::logic_error("Runtime controls have already been attached.");
    setup_runtime_controls(parent);
}

void editor_ui::set_runtime_running_callback(
    std::function<bool(std::string&)> callback
) {
    m_runtime_running_callback = std::move(callback);
}

void editor_ui::set_runtime_pause_callback(
    std::function<bool(bool, std::string&)> callback
) {
    m_runtime_pause_callback = std::move(callback);
}

void editor_ui::set_editor_context(std::shared_ptr<editor_context> context) {
    m_context = std::move(context);
    refresh_feature_settings();
    if (m_context) {
        const auto requested_mode = m_context->workspace_mode >= 0 && m_context->workspace_mode <= 3
            ? static_cast<editor_workspace_mode>(m_context->workspace_mode)
            : editor_workspace_mode::editor;
        set_workspace_mode(requested_mode);
    }
}

void editor_ui::reset_ui() {
    reset_ui_scale();
    apply_layout(false);
}

void editor_ui::apply_layout(bool wide) {
    auto configuration = m_dock.get_configuration();
    configuration.splits.clear();
    configuration.tab_groups.clear();
    configuration.top_ratio = .24f;
    configuration.left_ratio = wide ? .20f : .22f;
    configuration.right_ratio = wide ? .34f : .31f;
    configuration.bottom_ratio = wide ? .26f : .30f;
    std::vector<std::string> documents;
    for (auto& window : configuration.windows) {
        window.floating = false;
        window.weight = 1.f;
        if (window.title == tr("Scene") || window.title == tr("Game"))
            window.area = bgui::dock_area::center;
        else if (window.title == tr("Hierarchy"))
            window.area = bgui::dock_area::left;
        else if (window.title == tr("Arquivos") || window.title == tr("Debug") || window.title == tr("Animação"))
            window.area = bgui::dock_area::bottom;
        else if (window.title == tr("Inspector") || window.title == tr("Profiler"))
            window.area = bgui::dock_area::right;
        else {
            window.area = bgui::dock_area::center;
            documents.push_back(window.title);
        }
    }
    configuration.tab_groups.push_back({tr("Arquivos"), tr("Arquivos"), {tr("Arquivos"), tr("Debug"), tr("Animação")}});
    configuration.tab_groups.push_back({tr("Scene"), tr("Scene"), {tr("Scene"), tr("Game")}});
    configuration.tab_groups.push_back({tr("Inspector"), tr("Inspector"), {tr("Inspector"), tr("Profiler")}});
    if (documents.size() > 1)
        configuration.tab_groups.push_back({documents.front(), documents.front(), documents});
    m_dock.apply_configuration(configuration);
    for (auto* dock : {&m_model_dock, &m_management_dock}) {
        auto layout = dock->get_configuration();
        layout.splits.clear(); layout.tab_groups.clear();
        layout.left_ratio = .20f; layout.right_ratio = .28f; layout.bottom_ratio = .25f;
        std::vector<std::string> left, right, bottom;
        for (auto& window : layout.windows) {
            window.floating = false; window.weight = 1.f;
            if (window.title == tr("Hierarchy") || window.title == tr("Cenas") || window.title == "Source Control") {
                window.area = bgui::dock_area::left; left.push_back(window.title);
            } else if (window.title == tr("Edição do modelo") || window.title == "Conexões entre cenas") {
                window.area = bgui::dock_area::center;
            } else if (window.title == tr("Animações do modelo") || window.title == tr("Animação") || window.title == "Diff") {
                window.area = bgui::dock_area::bottom; bottom.push_back(window.title);
            } else { window.area = bgui::dock_area::right; right.push_back(window.title); }
        }
        for (auto* tabs : {&left, &right, &bottom})
            if (tabs->size() > 1) layout.tab_groups.push_back({tabs->front(), tabs->front(), *tabs});
        dock->apply_configuration(layout);
    }
}

void editor_ui::open_command_palette() {
    auto& modal = bgui::get_layout().add<bgui::modal, bgui::layer::overlay>();
    modal.add<bgui::text>("Buscar comandos", .4f);
    modal.set_confirmation_text(tr("Cancel"));
    auto& query = modal.add<command_search>();
    query.add_class("command-search");
    auto& results = modal.add<dialog_content>();
    const auto commands = m_commands ? m_commands : std::make_shared<editor_commands>(m_context);
    context_actions actions{
        {"Desfazer / Undo", [commands] { commands->execute(editor_command::undo); }},
        {"Refazer / Redo", [commands] { commands->execute(editor_command::redo); }},
        {"Viewport: alternar vista orbital", [commands] { commands->execute(editor_command::toggle_orbital); }},
        {"Viewport: mostrar / ocultar colisores", [commands] { commands->execute(editor_command::toggle_colliders); }},
        {"Layout: Standard", [this] { apply_layout(false); }},
        {"Layout: Wide Scene", [this] { apply_layout(true); }},
        {"Preferências do editor", [this] { open_preferences_modal(); }},
        {"Configurar câmera do editor", [this] { open_editor_camera_modal(); }},
        {"Iluminação global", [this] { open_global_lighting_modal(); }},
        {"Física global", [this] { open_global_physics_modal(); }},
        {"Exportar jogo", [this] { open_build_modal(); }},
        {"Animação", [this] { if (m_animation_callback) m_animation_callback(); }},
        {"Workspace: Editor", [this] { set_workspace_mode(editor_workspace_mode::editor); }},
        {"Workspace: Modelos", [this] { set_workspace_mode(editor_workspace_mode::model_editing); }},
        {"Workspace: Cenas", [this] { set_workspace_mode(editor_workspace_mode::scene_management); }}
    };
    if (m_visual_scripting_enabled)
        actions.emplace_back("Workspace: Scripting visual", [this] { set_workspace_mode(editor_workspace_mode::visual_scripting); });
    for (const auto& [label, action] : actions) {
        auto& button = results.add<bgui::button>(label, .30f, [surface = &modal, action] {
            surface->set_enable(false);
            bgui::add_function([surface, action] {
                bgui::get_layout().remove(surface);
                action();
            });
        });
        button.style.layout.require_mode(bgui::mode::match_parent, bgui::mode::wrap_content);
        query.add_command(button);
    }
    query.set_focused(true);
}

void editor_ui::open_preferences_modal() {
    if (!m_context)
        return;
    auto& modal = bgui::get_layout().add<bgui::modal, bgui::layer::overlay>();
    auto& content = modal.content().add<dialog_content>();
    content.add<bgui::text>(tr("Editor Preferences"), .4f);
    const auto features = read_editor_features();
    auto& startup = panel::add_checkbox(content, tr("Show startup screen"), .30f, features.startup_screen);
    auto& loading = panel::add_checkbox(content, tr("Show asynchronous loading message"), .30f, features.loading_message);
    content.add<bgui::text>(tr("Default language (restart editor)"), .30f);
    const auto languages = available_languages();
    const auto saved_language = localization::read_preference(language_preference_path());
    const auto selected = std::find(languages.begin(), languages.end(), saved_language);
    auto& language = content.add<bgui::combo_box>(languages, .30f,
        selected == languages.end() ? 0 : static_cast<std::size_t>(selected - languages.begin()));
    auto& grid = panel::add_checkbox(content,
        "Show scene grid", .30f, m_context->preferences.show_grid);
    const std::array labels{
        tr("Movement speed (0.1 - 100)"), tr("Sprint multiplier (1 - 10)"),
        tr("Mouse sensitivity (0.01 - 2)"), tr("Zoom sensitivity (0.01 - 10)"),
        tr("Camera smoothing (0.1 - 100)")
    };
    const auto values = [](const editor_preferences& preferences) {
        return std::array{preferences.movement_speed, preferences.sprint_multiplier,
            preferences.mouse_sensitivity, preferences.zoom_sensitivity,
            preferences.smoothing_speed};
    };
    std::array<bgui::inputbox*, 5> inputs{};
    const auto current = values(m_context->preferences);
    for (std::size_t i = 0; i < inputs.size(); ++i) {
        content.add<bgui::text>(labels[i], .30f);
        inputs[i] = &panel::add_input(content, format_number(current[i]), "", .30f);
    }
    auto& status = content.add<bgui::text>("", .30f);
    content.add<bgui::button>(tr("Reset Navigation"), .30f, [inputs, values]() {
        const auto defaults = values(editor_preferences{});
        for (std::size_t i = 0; i < inputs.size(); ++i)
            inputs[i]->set_buffer(format_number(defaults[i]));
    });
    content.add<bgui::button>(tr("Apply"), .30f,
        [context = m_context, inputs, &language, &grid, &startup, &loading, &status, &modal]() {
            editor_preferences candidate;
            candidate.show_grid = grid.checked();
            const std::array fields{&candidate.movement_speed, &candidate.sprint_multiplier,
                &candidate.mouse_sensitivity, &candidate.zoom_sensitivity,
                &candidate.smoothing_speed};
            for (std::size_t i = 0; i < inputs.size(); ++i) {
                if (!parse_number(inputs[i]->get_buffer(), *fields[i])) {
                    status.set_buffer(tr("Enter a finite number in every field."));
                    return;
                }
            }
            if (!candidate.valid()) {
                status.set_buffer(tr("Use the range shown beside each setting."));
                return;
            }
            std::string error;
            if (!localization::save_preference(language_preference_path(),
                    language.get_selected_option(), error)) {
                status.set_buffer(error);
                return;
            }
            try {
                auto features = read_editor_features();
                features.startup_screen = startup.checked();
                features.loading_message = loading.checked();
                save_editor_features(features);
            } catch (const std::exception& failure) {
                status.set_buffer(failure.what());
                return;
            }
            context->preferences = candidate;
            modal.set_enable(false);
            bgui::add_function([parent = modal.get_parent(), pointer = &modal]() {
                if (parent)
                    parent->remove(pointer);
            });
        });
    modal.set_confirmation_text(tr("Cancel"));
}

void editor_ui::set_exit_callback(std::function<void()> callback) {
    m_exit_callback = std::move(callback);
}

bool editor_ui::stop_runtime_for_edit(std::string& error) {
    if (!m_runtime_controls.is_playing) return true;
    if (m_play_state_callback && !m_play_state_callback(false, error)) return false;
    m_runtime_controls.is_playing = false;
    m_runtime_controls.is_paused = false;
    if (m_runtime_controls.pause_button) m_runtime_controls.pause_button->set_enable(false);
    if (m_runtime_controls.play_button && m_runtime_controls.play_icon) apply_play_visual(*m_runtime_controls.play_button, *m_runtime_controls.play_icon, false);
    if (m_runtime_controls.pause_button && m_runtime_controls.pause_icon) apply_pause_visual(*m_runtime_controls.pause_button, *m_runtime_controls.pause_icon, false);
    return true;
}

void editor_ui::confirm_exit() {
    std::string error;
    if (!stop_runtime_for_edit(error)) { report_result("Stopping runtime", false, error); return; }
    if (!m_project_persistence.has_unsaved_changes(m_project_path)) {
        if (m_exit_callback)
            m_exit_callback();
        return;
    }
    if (!m_project_dialog.exit_modal)
        create_exit_modal();
    else
        m_project_dialog.exit_modal->set_enable(true);
}

std::filesystem::path editor_ui::project_root() const {
    return std::filesystem::absolute(m_project_path).lexically_normal().parent_path();
}

/**
    @brief Sets up scene management for the editor.
    @param files The files view to manage scenes.
    @param scene_loaded The callback to invoke when a scene is loaded.
*/
void editor_ui::setup_scene_management(files_view& files, std::function<void()> scene_loaded) {
    m_files = &files;
    m_scene_loaded = std::move(scene_loaded);
    files.set_scene_open_action([this](const auto& path) { open_managed_scene(path); });
    files.set_file_moved_callback([context = m_context](const auto& source, const auto& target) {
        relocate_scene_asset(context, source, target);
    });
    files.set_file_removed_callback([context = m_context](const auto& source) {
        remove_scene_asset(context, source);
    });
    files.set_scene_delete_guard([this](const auto& path) {
        if (m_project_load_pending)
            throw std::runtime_error("Aguarde o carregamento da cena.");
        if (m_files->has_document_edits(path))
            throw std::runtime_error("Salve o documento da cena antes de excluí-la.");
        scene_files::check_deletion(project_root(), path, m_project_persistence.active_scene());
        if (m_scenes) m_scenes->refresh();
    });
    m_scenes = &m_management_panel_manager.add<scenes_view>(
        [this](const auto& path) { open_managed_scene(path); },
        [this](const auto& source, const auto& name) {
            try {
                if (m_project_load_pending || m_runtime_controls.is_playing)
                    throw std::runtime_error("Aguarde o carregamento ou pare a execução para criar cenas.");
                if (!source.empty() &&
                    (m_files->has_document_edits(source) ||
                     (source == m_project_persistence.active_scene() &&
                      m_project_persistence.has_unsaved_changes(m_project_path))))
                    throw std::runtime_error("Salve as alterações da cena antes de duplicá-la.");
                scene_files::create(project_root(), name, source);
                m_scenes->refresh();
                m_files->refresh_files();
                m_scenes->status(source.empty() ? "Cena criada." : "Cena duplicada.");
            } catch (const std::exception& error) {
                m_scenes->status(error.what());
            }
        },
        [this](const auto& path) {
            try {
                m_files->delete_file(path);
                m_scenes->status("Cena excluída.");
            } catch (const std::exception& error) {
                m_scenes->status(error.what());
            }
        },
        [this](scenes_view& view) {
            view.set_project(m_project_path, m_project_persistence.active_scene(),
                m_project_persistence.has_project_manifest());
        });
    auto workflow=install_scene_workflow(m_management_panel_manager,m_scripting_panel_manager,files,
        [this]{return m_project_path.empty()?std::filesystem::path{}:project_root();},
        [this](const auto& path){open_managed_scene(path);},
        [this]{return !m_runtime_controls.is_playing && !m_project_load_pending;},
        [this]{set_workspace_mode(editor_workspace_mode::visual_scripting);}, m_context);
    m_show_scene_workflow=std::move(workflow.scenes);m_show_scripting=std::move(workflow.scripting);
    m_scenes->set_visual_action(m_show_scene_workflow);
    m_managed_entities = &m_management_panel_manager.add<entities_view>(m_context);
    m_managed_components = &m_management_panel_manager.add<components_view>(m_context);
}

void editor_ui::open_managed_scene(const std::filesystem::path& path) {
    const auto status = [this](const std::string& message) {
        m_scenes->status(message);
        m_files->set_asset_status(message);
    };
    if (path == m_project_persistence.active_scene()) {
        status("Esta cena já está ativa.");
        return;
    }
    const auto project = std::filesystem::absolute(m_project_path).lexically_normal();
    try {
        (void)scene_files::checked_scene(project_root(), path);
        if (m_files->has_document_edits(project) || m_files->has_document_edits(path) ||
            m_files->has_document_edits(m_project_persistence.active_scene()))
            throw std::runtime_error("Salve os documentos da cena e do projeto antes de trocar de cena.");
        if (!m_project_persistence.has_project_manifest() && path.parent_path() != project_root())
            throw std::runtime_error("Abra um projeto .bengine para gerenciar cenas em subpastas.");
    } catch (const std::exception& error) {
        status(error.what());
        return;
    }
    std::string error;
    const bool manifest = m_project_persistence.has_project_manifest();
    if (m_project_load_pending) {
        status("Aguarde o carregamento da cena atual.");
        return;
    }
    if (!stop_runtime_for_edit(error)) {
        status(error);
        return;
    }
    if (!manifest && m_project_unloading_callback && !m_project_unloading_callback(error)) {
        status(error);
        return;
    }
    const bool dirty = m_project_persistence.has_unsaved_changes(m_project_path);
    if (dirty && !m_project_persistence.save_before_scene_switch(m_project_path, error)) {
        status(error);
        return;
    }
    if (dirty) {
        try {
            m_files->reload_clean_document(m_project_persistence.active_scene());
        } catch (const std::exception& failure) {
            status(failure.what());
            return;
        }
    }

    status("Carregando cena...");
    dispatch_load(manifest ? project.string() : path.string(),
        [this, manifest, project, path, status](bool success, const std::string& message) {
            if (!success) {
                status(message);
                return;
            }
            if (manifest) {
                if (m_scene_loaded) m_scene_loaded();
                try {
                    m_files->reload_clean_document(project);
                } catch (const std::exception& error) {
                    status(error.what());
                    return;
                }
            } else {
                m_project_path = path.string();
                remember_project(m_project_path);
                if (m_project_loaded_callback) m_project_loaded_callback(m_project_path);
            }
            m_scenes->set_project(m_project_path, m_project_persistence.active_scene(), manifest);
            status("Cena aberta.");
        }, manifest ? path : std::filesystem::path{});
}

std::optional<std::uint32_t> editor_ui::managed_entity_at(bgui::vec2i position) const {
    return m_management_dock.is_enabled() && m_managed_entities ? m_managed_entities->entity_at(position) : std::nullopt;
}

bool editor_ui::drop_managed_asset(const std::filesystem::path& path, bgui::vec2i position) {
    return m_management_dock.is_enabled() && m_managed_components && m_managed_components->drop_asset(path, position);
}

void editor_ui::update() {
    using bgui::input_key;
    const bool control = bgui::get_pressed(input_key::left_control) || bgui::get_pressed(input_key::right_control);
    const bool palette = control && (bgui::get_pressed(input_key::left_shift) || bgui::get_pressed(input_key::right_shift)) && bgui::get_pressed(input_key::p);
    if (palette && !m_palette_shortcut_down && !m_runtime_controls.is_playing && !viewport_input_blocked_by_modal())
        open_command_palette();
    m_palette_shortcut_down = palette;
    const bool tab = control && bgui::get_pressed(input_key::tab);
    const bool close = control && bgui::get_pressed(input_key::w);
    if (!m_runtime_controls.is_playing && !viewport_input_blocked_by_modal()) {
        if (tab && !m_tab_shortcut_down) {
            const bool reverse = bgui::get_pressed(input_key::left_shift) || bgui::get_pressed(input_key::right_shift);
            for (auto* dock : {&m_dock, &m_model_dock, &m_management_dock, &m_scripting_dock})
                if (dock->is_enabled()) cycle_workspace_windows(*dock, reverse);
        }
        if (close && !m_close_tab_shortcut_down && m_dock.is_enabled() && m_files)
            m_files->close_document_tab(shortcut_window(m_dock));
    }
    m_tab_shortcut_down = tab;
    m_close_tab_shortcut_down = close;
    if (!m_context->is_playing) {
        std::vector<uint32_t> pending;
        m_context->registry->cada<commons::renderer>([&](uint32_t id) {
            const auto renderer = m_context->registry->get<commons::renderer>(id);
            if (!renderer->m_modelo || !renderer->m_modelo->has_skeleton()) return;
            auto& seen = m_rig_models[id];
            if (seen.first.lock() == renderer && seen.second == renderer->m_modelo) return;
            seen = {renderer, renderer->m_modelo};
            pending.push_back(id);
        });
        for (auto id : pending) expose_rig_entities(m_context, id);
        commons::synchronize_rig_entities(*m_context->registry);
    }
    m_panel_manager.update();
    m_model_panel_manager.update();
    if (m_management_dock.is_enabled()) m_management_panel_manager.update();
    if(m_scripting_dock.is_enabled()) m_scripting_panel_manager.update();
}

}
