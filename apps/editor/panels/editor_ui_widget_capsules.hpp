#pragma once

#include <array>
#include <bgui.hpp>

namespace editor::ui {

// Feature-local handles and state for widget groups built by editor_ui capsules.
struct runtime_controls_capsule {
    bgui::button* play_button{};
    bgui::icon* play_icon{};
    bgui::button* pause_button{};
    bgui::icon* pause_icon{};
    bool is_playing{};
    bool is_paused{};
};

struct workspace_navigation_capsule {
    std::array<bgui::icon*, 4> icons{};
    std::array<bgui::button*, 4> buttons{};
};

struct build_dialog_capsule {
    bgui::text* status{};
    bgui::progress_bar* progress{};
    bgui::modal* modal{};
    bgui::inputbox* directory_input{};
    bgui::button* directory_browse_button{};
    bgui::inputbox* runtime_template_input{};
    bgui::checkbox* single_executable_checkbox{};
    bgui::button* linux_target_button{};
    bgui::button* windows_target_button{};
    bgui::button* export_button{};
    bool single_executable{};
};

struct project_dialog_capsule {
    bgui::modal* project_modal{};
    bgui::modal* new_project_modal{};
    bgui::modal* exit_modal{};
    bgui::inputbox* project_directory_input{};
    bgui::inputbox* new_project_name_input{};
    bgui::inputbox* new_project_location_input{};
    bgui::text* picker_status{};
};

struct environment_dialog_capsule {
    bgui::modal* editor_camera_modal{};
    bgui::modal* global_lighting_modal{};
    bgui::modal* global_physics_modal{};
    std::array<bgui::inputbox*, 3> light_direction_inputs{};
    std::array<bgui::inputbox*, 3> light_ambient_inputs{};
    std::array<bgui::inputbox*, 3> light_color_inputs{};
    bgui::inputbox* light_intensity_input{};
    std::array<bgui::inputbox*, 3> gravity_inputs{};
};

} // namespace editor::ui
