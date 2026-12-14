#include "components/camera.hpp"
#include "components/renderer.hpp"
#include "components/transform.hpp"
#include "editor/core/distribution_paths.hpp"
#include "editor/core/editor_features.hpp"
#include "editor/systems/loading_screen.hpp"
#include "editor/systems/prefab_asset.hpp"
#include "editor/systems/release_indicator.hpp"
#include "editor/systems/runtime_scene_preview.hpp"
#include "editor/systems/scene_loading_modal.hpp"
#include "runtime/game_bootstrap.hpp"

#include "os/window.hpp"

#include "systems/render_system.hpp"
#include "systems/ui_system.hpp"

#include "editor/core/editor_api.hpp"
#include "editor/core/editor_commands.hpp"
#include "editor/core/editor_context.hpp"
#include "editor/core/recent_projects.hpp"
#include "editor/panels/animation_view.hpp"
#include "editor/panels/asset_drop_overlay.hpp"
#include "editor/panels/components_view.hpp"
#include "editor/panels/debug_view.hpp"
#include "editor/panels/editor_ui.hpp"
#include "editor/panels/entities_view.hpp"
#include "editor/panels/files_view.hpp"
#include "editor/panels/game_view.hpp"
#include "editor/panels/model_editor_view.hpp"
#include "editor/panels/project_context_menu.hpp"
#include "editor/panels/runtime_tools_view.hpp"
#include "editor/panels/scene_view.hpp"
#include "editor/services/live_scene.hpp"
#include "editor/systems/editor_workspace.hpp"
#include "editor/systems/game_camera.hpp"
#include "editor/systems/native_file_dialog.hpp"
#include "editor/systems/project_creation_system.hpp"
#include "editor/systems/project_preview.hpp"
#include "editor/systems/render_viewport.hpp"
#include "editor/systems/runtime_process.hpp"
#include "editor/systems/scene_asset_drop.hpp"
#include "editor/systems/scene_asset_paths.hpp"
#include "editor/systems/ui_persistence_system.hpp"
#include "editor/systems/ui_scale_system.hpp"
#include "editor/systems/undo_redo_shortcuts_system.hpp"
#include "mcp/editor_connection.hpp"
#include "project/project_persistence_system.hpp"

#include <elem/button.hpp>
#include <elem/image.hpp>
#include <elem/inputbox.hpp>
#include <elem/menu_bar.hpp>
#include <elem/text.hpp>
#include <lay/dock.hpp>
#include <lay/linear.hpp>
#include <panel_facade.hpp>

#include <algorithm>
#include <chrono>
#include <filesystem>
#include <fstream>
#include <functional>
#include <iostream>
#include <memory>
#include <string>
#include <vector>

namespace {
class live_editor_poll final : public commons::system {
public:
  explicit live_editor_poll(
      const std::shared_ptr<bubble::mcp::editor_connection> &connection)
      : m_connection(connection) {}

  void setup(const std::shared_ptr<commons::ecs> &) override {}
  void update(const std::shared_ptr<commons::ecs> &) override {
    if (auto connection = m_connection.lock())
      connection->poll();
  }

private:
  std::weak_ptr<bubble::mcp::editor_connection> m_connection;
};

void signal_update_ready() {
#ifdef _WIN32
  const auto *marker = _wgetenv(L"BENGINE_UPDATE_READY");
#else
  const auto *marker = std::getenv("BENGINE_UPDATE_READY");
#endif
  if (marker)
    std::ofstream{std::filesystem::path(marker)} << "ready\n";
}

std::filesystem::path
locate_build_directory(const std::filesystem::path &executable) {
  std::error_code error;
  auto directory = std::filesystem::absolute(executable, error).parent_path();
  if (error)
    return {};

  while (!directory.empty()) {
    if (std::filesystem::is_regular_file(directory / "CMakeCache.txt", error))
      return directory;
    if (error)
      return {};

    const auto parent = directory.parent_path();
    if (parent == directory)
      break;
    directory = parent;
  }
  return {};
}

struct project_choice {
  std::string path;
  bool create{false};
  bool resume{false};
};

project_choice
show_project_manager(commons::window &window, bgui::linear *&manager_root,
                     const std::shared_future<std::string> &release_check,
                     bool allow_return = false,
                     const std::filesystem::path &active_project = {},
                     const std::function<void()> &on_ready = {}) {
  project_choice choice;
  const auto resolve_project_path = [](std::filesystem::path selected) {
    std::error_code error;
    if (std::filesystem::is_directory(selected, error) && !error) {
      for (const auto *filename :
           {"project.bengine", "game.world", "main.scene"}) {
        auto candidate = selected / filename;
        error.clear();
        if (std::filesystem::is_regular_file(candidate, error) && !error)
          return candidate;
      }
      return std::filesystem::path{};
    }
    return selected;
  };
  auto &root =
      bgui::get_layout().add<bgui::linear>(bgui::orientation::vertical);
  manager_root = &root;
  root.style.layout.require_mode(bgui::mode::match_parent,
                                 bgui::mode::match_parent);
  root.add_class("project-manager");
  auto &header = root.add<bgui::linear>(bgui::orientation::vertical);
  header.style.layout.require_mode(bgui::mode::match_parent,
                                   bgui::mode::wrap_content);
  header.style.layout.padding = bgui::vec4i{22, 12, 22, 10};
  header.add_class("project-manager-header");
  auto &header_row = header.add<bgui::linear>(bgui::orientation::horizontal);
  header_row.style.layout.require_mode(bgui::mode::match_parent,
                                       bgui::mode::wrap_content);
  auto &brand = header_row.add<bgui::linear>(bgui::orientation::vertical);
  brand.style.layout.require_width(bgui::mode::stretch);
  auto &title = brand.add<bgui::text>("Create a Project", 0.58f);
  title.style.layout.set_margin(0, 2);
  if (!allow_return)
    brand.add<editor::ui::release_indicator>(release_check);
  auto &settings_button = header_row.add<bgui::button>("Settings", .30f, [] {
    auto &modal = bgui::get_layout().add<bgui::modal, bgui::layer::overlay>();
    auto &content = modal.content();
    const auto features = editor::ui::read_editor_features();
    auto &enabled = content.add<bgui::checkbox>(
        "Ativar programação por blocos", .30f, features.visual_scripting);
    auto &startup = content.add<bgui::checkbox>("Exibir tela de início", .30f,
                                                features.startup_screen);
    auto &loading = content.add<bgui::checkbox>(
        "Exibir mensagem de carregamento assíncrono", .30f,
        features.loading_message);
    auto &status = content.add<bgui::text>("", .30f);
    content.add<bgui::button>(
        "Aplicar", .30f, [&enabled, &startup, &loading, &status, &modal] {
          try {
            editor::ui::save_editor_features(
                {enabled.checked(), startup.checked(), loading.checked()});
            modal.set_enable(false);
          } catch (const std::exception &error) {
            status.set_buffer(error.what());
          }
        });
    modal.set_confirmation_text("Fechar");
  });
  settings_button.style.layout.set_margin(6, 4);

  auto &open_project_button =
      header_row.add<bgui::button>("Open Project", .30f, [&] {
        auto &modal =
            bgui::get_layout().add<bgui::modal, bgui::layer::overlay>();
        auto &content = modal.content();
        content.add<bgui::text>("Open an existing project", .42f);
        auto &path_input =
            content.add<bgui::inputbox>("", "Project file or folder", .34f);
        path_input.style.layout.require_width(bgui::mode::match_parent);
        auto &open_status = content.add<bgui::text>("", .28f);
        auto &actions =
            content.add<bgui::linear>(bgui::orientation::horizontal);
        actions.style.layout.require_width(bgui::mode::match_parent);
        auto &browse_button = actions.add<bgui::button>(
            "Browse...", .30f, [&path_input, &open_status] {
              std::string error;
              const auto selected =
                  editor::browse_native(path_input.get_buffer(), false, error);
              if (!selected.empty())
                path_input.set_buffer(selected.string());
              if (!error.empty())
                open_status.set_buffer(error);
            });
        browse_button.style.layout.set_margin(0, 6);
        actions
            .add<bgui::button>(
                "Open Project", .30f,
                [&window, &choice, &resolve_project_path, &path_input,
                 &open_status, &modal] {
                  if (path_input.get_buffer().empty()) {
                    open_status.set_buffer("Choose a project file or folder.");
                    return;
                  }
                  const auto selected =
                      resolve_project_path(path_input.get_buffer());
                  if (selected.empty()) {
                    open_status.set_buffer(
                        "No project file found in the selected folder.");
                    return;
                  }
                  choice = {selected.string(), false};
                  modal.set_enable(false);
                  window.close();
                })
            .add_class("primary");
        modal.set_confirmation_text("Cancel");
      });
  open_project_button.style.layout.set_margin(6, 4);
  open_project_button.add_class("project-manager-secondary-action");

  if (allow_return) {
    auto &back_button =
        header_row.add<bgui::button>("Back to Editor", .30f, [&] {
          choice.resume = true;
          window.close();
        });
    back_button.style.layout.set_margin(6, 4);
  }

  auto &project_dock = root.add<bgui::dock>();
  project_dock.style.layout.require_mode(bgui::mode::match_parent,
                                         bgui::mode::stretch);
  bgui::dock::configuration dock_layout;
  dock_layout.left_ratio = 0.30f;
  dock_layout.right_ratio = 0.32f;
  project_dock.apply_configuration(dock_layout);

  bgui::panel_facade recent_panel(project_dock, "Recent Projects",
                                  bgui::dock_area::left, .30f);
  auto recent = recent_panel.content();
  recent.native().style.layout.padding = bgui::vec4i{14, 12, 14, 14};
  recent.native().add_class("project-manager-sidebar");

  bgui::panel_facade catalog_panel(project_dock, "Templates",
                                   bgui::dock_area::center, .30f);
  auto catalog = catalog_panel.content();
  catalog.native().style.layout.padding = bgui::vec4i{22, 16, 22, 14};
  catalog.native().add_class("project-manager-catalog");
  auto &catalog_title = catalog.add<bgui::text>("Choose a template", .48f);
  catalog_title.style.layout.set_margin(0, 4);
  auto &catalog_hint =
      catalog.add<bgui::text>("Start with a preset or a clean project.", .28f);
  catalog_hint.add_class("project-manager-muted");
  catalog_hint.style.layout.set_margin(0, 10);

  bgui::panel_facade details_panel(project_dock, "Project Settings",
                                   bgui::dock_area::right, .30f);
  auto details = details_panel.content();
  details.native().style.layout.padding = bgui::vec4i{18, 14, 18, 12};
  details.native().add_class("project-manager-details");

  bgui::text *status = nullptr;
  auto selected_template = editor::ui::project_template::empty;
  bgui::text *preview_title = nullptr;
  bgui::text *preview_description = nullptr;
  bgui::text *preview_badge = nullptr;
  bgui::button *preview_panel = nullptr;
  auto &hero = details.add<bgui::button>("", .24f, [] {});
  hero.get_label().set_enable(false);
  hero.style.layout.require_mode(bgui::mode::match_parent, bgui::mode::pixel);
  hero.style.layout.require_height(bgui::mode::pixel, 132.f);
  hero.add_class("project-manager-hero");
  hero.receives_input(false);
  preview_panel = &hero;
  auto &hero_content = hero.add<bgui::linear>(bgui::orientation::vertical);
  hero_content.style.layout.require_mode(bgui::mode::match_parent,
                                         bgui::mode::match_parent);
  hero_content.style.layout.padding = bgui::vec4i{16, 14, 16, 14};
  preview_badge = &hero_content.add<bgui::text>("EMPTY PROJECT", .24f);
  preview_badge->add_class("project-manager-section-title");
  preview_title = &hero_content.add<bgui::text>("A clean start", .42f);
  preview_title->style.layout.set_margin(0, 6);
  preview_description = &hero_content.add<bgui::text>(
      "Build your project from the ground up.", .27f);
  preview_description->add_class("project-manager-muted");
  preview_description->set_wrap(true);

  auto &settings_heading = details.add<bgui::text>("PROJECT SETTINGS", .25f);
  settings_heading.add_class("project-manager-section-title");
  settings_heading.style.layout.set_margin(0, 12);
  auto &name_label = details.add<bgui::text>("Project name", .27f);
  name_label.style.layout.set_margin(0, 10);
  auto &name_input =
      details.add<bgui::inputbox>("New Project", "Project name", .32f);
  name_input.style.layout.require_mode(bgui::mode::match_parent,
                                       bgui::mode::wrap_content);
  auto &location_label = details.add<bgui::text>("Location", .27f);
  location_label.style.layout.set_margin(0, 10);
  std::error_code current_path_error;
  auto default_location = std::filesystem::absolute(
      editor::distribution::user_path("."), current_path_error);
  if (current_path_error)
    default_location = std::filesystem::path(".");
  auto &location_row = details.add<bgui::linear>(bgui::orientation::horizontal);
  location_row.style.layout.require_mode(bgui::mode::match_parent,
                                         bgui::mode::wrap_content);
  auto &location_input = location_row.add<bgui::inputbox>(
      default_location.string(), "Parent folder for new projects", .30f);
  location_input.style.layout.require_width(bgui::mode::stretch);
  location_input.style.layout.require_height(bgui::mode::wrap_content);
  auto &location_browse_button =
      location_row.add<bgui::button>("...", .30f, [&]() {
        std::string error;
        const auto selected =
            editor::browse_native(location_input.get_buffer(), true, error);
        if (!selected.empty())
          location_input.set_buffer(selected.string());
        if (!error.empty())
          status->set_buffer(error);
      });
  location_browse_button.style.layout.require_width(bgui::mode::pixel, 42.f);
  location_browse_button.style.layout.require_height(bgui::mode::wrap_content);

  std::vector<std::string> recent_projects;
  std::ifstream recent_file(
      editor::distribution::user_path("editor-recent-projects.cfg"));
  for (std::string line; std::getline(recent_file, line);) {
    if (!line.empty() && std::filesystem::is_regular_file(line))
      recent_projects.push_back(line);
  }
  if (recent_projects.empty())
    recent.label("No recent projects", .30f)
        .add_class("project-manager-muted");
  for (const auto &path : recent_projects) {
    const std::filesystem::path project_path(path);
    auto project_label = project_path.filename().string();
    const auto folder_name = project_path.parent_path().filename().string();
    if (!folder_name.empty())
      project_label += "  ·  " + folder_name;
    auto &card = recent.add<editor::ui::context_action_button>(
        "", .30f, [&, path]() {
          choice = {path, false};
          window.close();
        });
    card.get_label().set_enable(false);
    card.style.layout.require_mode(bgui::mode::match_parent, bgui::mode::pixel);
    card.style.layout.require_height(bgui::mode::pixel, 112.f);
    card.style.layout.set_padding(10, 8);
    card.style.layout.set_margin(0, 6);
    card.add_class("project-card");
    card.set_transition(std::chrono::milliseconds{180},
                        bgui::transition_easing::ease_out);
    auto &row = card.add<bgui::linear>(bgui::orientation::horizontal);
    row.style.layout.require_mode(bgui::mode::match_parent,
                                  bgui::mode::match_parent);
    row.set_input_passthrough(true);

    const auto preview_path = editor::ui::project_preview_path(path);
    std::error_code preview_error;
    if (std::filesystem::is_regular_file(preview_path, preview_error) &&
        !preview_error) {
      auto &preview = row.add<bgui::image>(preview_path.string());
      preview.set_size(144.f, 81.f);
      preview.add_class("project-preview");
      preview.set_transition(std::chrono::milliseconds{180},
                             bgui::transition_easing::ease_out);
    } else {
      auto &placeholder = row.add<bgui::linear>(bgui::orientation::vertical);
      placeholder.style.layout.require_size(144.f, 81.f);
      placeholder.style.layout.require_mode(bgui::mode::pixel,
                                            bgui::mode::pixel);
      placeholder.add_class("project-preview");
      placeholder.set_transition(std::chrono::milliseconds{180},
                                 bgui::transition_easing::ease_out);
      placeholder.add<bgui::text>("No preview", .24f)
          .add_class("project-preview-label");
    }

    auto &project_details =
        row.add<bgui::linear>(bgui::orientation::vertical);
    project_details.style.layout.require_width(bgui::mode::stretch);
    project_details.style.layout.require_height(bgui::mode::match_parent);
    auto &recent_button = project_details.add<bgui::button>(
        project_label, .34f, [&, path]() {
          choice = {path, false};
          window.close();
        });
    recent_button.add_class("project-card-title");
    recent_button.style.layout.require_mode(bgui::mode::match_parent,
                                            bgui::mode::wrap_content);
    recent_button.style.layout.set_padding(5, 3);
    recent_button.set_transition(std::chrono::milliseconds{180},
                                 bgui::transition_easing::ease_out);
    project_details
        .add<bgui::text>(folder_name.empty() ? path : folder_name, .26f)
        .add_class("project-card-meta");
    editor::ui::configure_project_context_menu(
        card, path, [&active_project]() { return active_project; },
        [&, path]() {
          choice = {path, false};
          window.close();
        },
        [surface = &card]() { surface->set_enable(false); },
        [&status](const auto &error) {
          if (status)
            status->set_buffer(error);
        });
  }

  auto add_template_card =
      [&](const char *name, const char *description,
          const char *badge) -> editor::ui::context_action_button & {
    auto &card =
        catalog.add<editor::ui::context_action_button>("", .30f, [] {});
    card.get_label().set_enable(false);
    card.style.layout.require_mode(bgui::mode::match_parent, bgui::mode::pixel);
    card.style.layout.require_height(bgui::mode::pixel, 78.f);
    card.style.layout.set_padding(10, 8);
    card.style.layout.set_margin(0, 6);
    card.add_class("project-template-card");
    card.set_transition(std::chrono::milliseconds{100},
                        bgui::transition_easing::ease_out);
    auto &row = card.add<bgui::linear>(bgui::orientation::horizontal);
    row.style.layout.require_mode(bgui::mode::match_parent,
                                  bgui::mode::match_parent);
    row.set_input_passthrough(true);
    auto &icon = row.add<bgui::linear>(bgui::orientation::vertical);
    icon.style.layout.require_size(48.f, 48.f);
    icon.style.layout.require_mode(bgui::mode::pixel, bgui::mode::pixel);
    icon.add_class("project-template-icon");
    auto &icon_label = icon.add<bgui::text>(badge, .25f);
    icon_label.add_class("project-template-icon-label");
    auto &copy = row.add<bgui::linear>(bgui::orientation::vertical);
    copy.style.layout.require_width(bgui::mode::stretch);
    copy.style.layout.set_padding(12, 2);
    auto &name_label = copy.add<bgui::text>(name, .34f);
    name_label.add_class("project-template-name");
    auto &description_label = copy.add<bgui::text>(description, .26f);
    description_label.add_class("project-manager-muted");
    description_label.set_wrap(true);
    return card;
  };
  auto &empty_card = add_template_card(
      "Empty Project", "A clean scene with standard asset folders.", "BE");
  auto &fpp_card = add_template_card("FPP · Obstacle Course",
                                     "First-person slalom course.", "FP");
  auto &survival_card =
      add_template_card("Survival · Procedural Terrain",
                        "Procedural world with streamed terrain.", "3D");
  empty_card.add_class("project-template-card-selected");

  auto &footer = root.add<bgui::linear>(bgui::orientation::horizontal);
  footer.style.layout.require_mode(bgui::mode::match_parent,
                                   bgui::mode::wrap_content);
  footer.style.layout.padding = bgui::vec4i{16, 10, 18, 10};
  footer.add_class("project-manager-footer");
  status = &footer.add<bgui::text>("", .27f);
  status->style.layout.require_width(bgui::mode::stretch);
  status->style.layout.set_padding(8, 0);
  auto &cancel_button =
      footer.add<bgui::button>(allow_return ? "Cancel" : "Quit", .30f, [&]() {
        if (allow_return)
          choice.resume = true;
        window.close();
      });
  cancel_button.style.layout.set_margin(0, 4);
  auto &create_button = footer.add<bgui::button>("Create Project", .32f, [&]() {
    const auto project_name = name_input.get_buffer();
    const auto first_non_space = project_name.find_first_not_of(" \t\r\n");
    if (first_non_space == std::string::npos ||
        std::filesystem::path(project_name).has_parent_path() ||
        project_name == "." || project_name == "..") {
      status->set_buffer("Enter a project name without folder separators.");
      return;
    }
    if (location_input.get_buffer().empty()) {
      status->set_buffer("Choose a parent folder for the new project.");
      return;
    }
    const auto project_folder =
        std::filesystem::path(location_input.get_buffer()) / project_name;
    std::string error;
    if (!editor::ui::create_project_files(project_folder, error,
                                          selected_template)) {
      status->set_buffer(error);
      return;
    }
    choice = {project_folder.string(), true};
    window.close();
  });
  create_button.add_class("primary");
  create_button.add_class("project-manager-create-action");

  const auto select_template = [&](editor::ui::project_template chosen) {
    selected_template = chosen;
    const bool fpp = chosen == editor::ui::project_template::fpp;
    const bool survival = chosen == editor::ui::project_template::survival;
    preview_badge->set_buffer(fpp        ? "FPP TEMPLATE"
                              : survival ? "SURVIVAL TEMPLATE"
                                         : "EMPTY TEMPLATE");
    preview_title->set_buffer(fpp        ? "Obstacle Course"
                              : survival ? "Procedural Terrain"
                                         : "A clean start");
    preview_description->set_buffer(
        fpp ? "A first-person project with a ready-made obstacle course."
        : survival
            ? "Explore a reproducible world with streamed terrain chunks."
            : "Build your project from the ground up with standard folders.");
    preview_panel->remove_class("project-manager-hero-empty");
    preview_panel->remove_class("project-manager-hero-fpp");
    preview_panel->remove_class("project-manager-hero-survival");
    preview_panel->add_class(fpp        ? "project-manager-hero-fpp"
                             : survival ? "project-manager-hero-survival"
                                        : "project-manager-hero-empty");
    empty_card.remove_class("project-template-card-selected");
    fpp_card.remove_class("project-template-card-selected");
    survival_card.remove_class("project-template-card-selected");
    if (fpp) {
      fpp_card.add_class("project-template-card-selected");
    } else if (survival) {
      survival_card.add_class("project-template-card-selected");
    } else {
      empty_card.add_class("project-template-card-selected");
    }
    status->set_buffer("");
  };
  empty_card.set_function([select_template] {
    select_template(editor::ui::project_template::empty);
  });
  fpp_card.set_function([select_template] {
    select_template(editor::ui::project_template::fpp);
  });
  survival_card.set_function([select_template] {
    select_template(editor::ui::project_template::survival);
  });
  select_template(selected_template);

  if (on_ready)
    on_ready();
  if (!bgui::should_close_glfw())
    window.loop(signal_update_ready);
  window.reopen();
  bgui::get_layout().remove(manager_root);
  manager_root = nullptr;
  window.resize(1200, 600);
  return choice;
}

} // namespace

namespace bubble {

class editor_application final {
public:
  editor_application(commons::window &window, std::string project_path,
                     std::filesystem::path build_directory,
                     std::filesystem::path executable,
                     std::shared_future<std::string> release_check)
      : m_window(window), m_project_path(std::move(project_path)),
        m_executable(std::move(executable)),
        m_release_check(std::move(release_check)),
        m_registry(window.get_ecs()) {
    auto camera_entity = m_registry->create();
    m_camera_entity = camera_entity.id;
    m_registry->add<commons::camera>(camera_entity);
    m_camera = m_registry->get<commons::camera>(camera_entity.id);
    m_registry->get<commons::transform>(camera_entity.id)
        ->set_position({0.f, 0.f, 5.f});
    m_registry->get<commons::transform>(camera_entity.id)
        ->set_rotation({0.f, -90.f, 0.f});

    m_context = std::make_shared<editor::ui::editor_context>(m_registry);
    m_context->editor_camera_entity = m_camera_entity;
    m_context->project_root =
        std::filesystem::absolute(m_project_path).parent_path();
    m_commands = std::make_shared<editor::ui::editor_commands>(m_context);
    m_project_persistence =
        std::make_unique<editor::ui::project_persistence_system>(
            m_registry, m_camera_entity, &m_context->entity_names,
            &m_context->hidden_entities, &m_context->locked_entities,
            &m_context->prefab_instances);

    m_project_persistence->set_animation_assets_provider(
        [context = m_context] { return context->animation_assets; });
    auto &shell =
        bgui::get_layout().add<bgui::linear>(bgui::orientation::vertical);
    shell.style.layout.require_mode(bgui::mode::match_parent,
                                    bgui::mode::match_parent);
    auto &menu_bar = shell.add<bgui::menu_bar>(shell);
    menu_bar.style.layout.require_mode(bgui::mode::match_parent,
                                       bgui::mode::wrap_content);
    auto &root = shell.add<bgui::linear>(bgui::orientation::horizontal);
    m_root = &root;
    root.style.layout.require_mode(bgui::mode::match_parent,
                                   bgui::mode::stretch);
    m_side_bar = &root.add<bgui::linear>(bgui::orientation::vertical);
    m_center_area = &root.add<bgui::linear>(bgui::orientation::vertical);
    m_menu_bar = &menu_bar;
    m_dock = &m_center_area->add<bgui::dock>();
    m_model_dock = &m_center_area->add<bgui::dock>();
    m_management_dock = &m_center_area->add<bgui::dock>();
    m_center_area->style.layout.require_mode(bgui::mode::match_parent,
                                             bgui::mode::match_parent);
    m_side_bar->style.layout.require_mode(bgui::mode::wrap_content,
                                          bgui::mode::match_parent);
    m_dock->style.layout.require_mode(bgui::mode::match_parent,
                                      bgui::mode::match_parent);
    m_model_dock->style.layout.require_mode(bgui::mode::match_parent,
                                            bgui::mode::match_parent);
    m_management_dock->style.layout.require_mode(bgui::mode::match_parent,
                                                 bgui::mode::match_parent);

    m_editor = std::make_unique<editor::ui::editor_ui>(
        *m_dock, *m_model_dock, *m_management_dock, *m_menu_bar, *m_side_bar,
        m_ui_persistence, *m_project_persistence, m_registry, m_project_path,
        std::move(build_directory));
    m_editor->set_load_dispatcher(
        [this](auto task) { m_window.defer(std::move(task)); });
    m_editor->set_editor_context(m_context);
    m_editor->set_editor_commands(m_commands);
    m_editor->set_exit_callback([this]() { m_window.close(); });
    m_editor->set_project_manager_callback([this] {
      m_show_manager = true;
      m_window.close();
    });
    m_window.set_close_request_callback([this]() { m_editor->confirm_exit(); });
  }

  bool load_project(std::string &error, const std::string &path = {},
                    const std::function<void(float)> &present = {}) {
    if (!path.empty())
      m_project_path = path;
    if (!editor::ui::run_project_with_modal(
            *m_project_persistence, m_project_path, error, false, {}, present))
      return false;
    m_context->project_root =
        std::filesystem::absolute(m_project_path).parent_path();
    m_editor->set_loaded_project_path(m_project_path);
    return true;
  }

  project_choice select_recovery_project() {
    m_root->set_enable(false);
    m_menu_bar->set_enable(false);
    m_window.set_close_request_callback({});
    bgui::linear *manager_root = nullptr;
    const auto choice =
        show_project_manager(m_window, manager_root, m_release_check);
    m_root->set_enable(true);
    m_menu_bar->set_enable(true);
    m_window.set_close_request_callback([this] { m_editor->confirm_exit(); });
    return choice;
  }

  void register_default_panels() {
    m_scene = &m_editor->add_panel<editor::ui::scene_view>(m_window, m_camera,
                                                           m_context);
    m_editor->set_runtime_controls_parent(m_scene->runtime_controls());
    m_entities = &m_editor->add_panel<editor::ui::entities_view>(
        m_context,
        [](std::uint32_t id) { return "Entity " + std::to_string(id); });
    m_components = &m_editor->add_panel<editor::ui::components_view>(m_context);

    auto drop_asset = [this](const std::filesystem::path &asset,
                             const bgui::vec2i &mouse_position) {
      if (m_context->is_playing ||
          editor::ui::viewport_input_blocked_by_modal())
        return;
      try {
        auto hierarchy_target = m_editor->managed_entity_at(mouse_position);
        if (!hierarchy_target)
          hierarchy_target = m_entities->entity_at(mouse_position);
        const bool over_scene =
            m_scene->is_open() && editor::ui::viewport_contains_drop(
                                      &m_scene->image(), mouse_position);
        if (asset.extension() == ".bobject") {
          if (!over_scene && !hierarchy_target)
            return;
          if (hierarchy_target &&
              m_context->locked_entities.contains(*hierarchy_target))
            throw std::runtime_error("A entidade de destino está bloqueada.");
          const auto position =
              over_scene ? editor::ui::scene_drop_position(
                               *m_camera, m_scene->image(), mouse_position)
                         : std::nullopt;
          std::string error;
          if (!editor::ui::instantiate_prefab(m_context, asset, error))
            throw std::runtime_error(error);
          if (m_context->selected_entity) {
            auto transform = m_context->registry->get<commons::transform>(
                *m_context->selected_entity);
            if (position)
              transform->set_position(*position);
            else if (hierarchy_target)
              transform->set_parent(*hierarchy_target, false);
          }
          m_entities->refresh();
          m_components->refresh();
          return;
        }
        if (editor::ui::is_lua_script(asset)) {
          auto target = m_editor->managed_entity_at(mouse_position);
          if (!target)
            target = m_entities->entity_at(mouse_position);
          if (!target && m_scene->is_open() &&
              editor::ui::viewport_contains_drop(&m_scene->image(),
                                                 mouse_position))
            target = m_scene->entity_at(mouse_position);
          if (target) {
            std::string error;
            if (editor::ui::attach_lua_script(m_context, *target, asset,
                                              error)) {
              m_context->selected_entity = target;
              m_components->refresh();
              if (m_files)
                m_files->set_asset_status("Script associado à entidade.");
            } else if (m_files) {
              m_files->set_asset_status(error);
            }
          } else if (!m_components->drop_asset(asset, mouse_position) &&
                     !m_editor->drop_managed_asset(asset, mouse_position) &&
                     m_files) {
            m_files->set_asset_status("Solte o script sobre um objeto na cena "
                                      "ou na lista de entidades.");
          }
          return;
        }
        if (editor::ui::files_view::supports_image(asset) &&
            m_scene->is_open() &&
            editor::ui::viewport_contains_drop(&m_scene->image(),
                                               mouse_position)) {
          const auto target = m_scene->entity_at(mouse_position);
          std::string error;
          if (target && editor::ui::apply_dropped_albedo(m_context, *target,
                                                         asset, error)) {
            m_context->selected_entity = target;
            m_components->refresh();
            if (m_files)
              m_files->set_asset_status("Textura aplicada ao objeto.");
          } else if (m_files) {
            m_files->set_asset_status(
                error.empty() ? "Solte a imagem sobre um objeto." : error);
          }
          return;
        }
        if ((m_model_editor &&
             m_model_editor->drop_asset(asset, mouse_position)) ||
            m_components->drop_asset(asset, mouse_position) ||
            m_editor->drop_managed_asset(asset, mouse_position) ||
            !editor::ui::files_view::supports_model(asset) ||
            (!over_scene && !hierarchy_target))
          return;

        if (hierarchy_target &&
            m_context->locked_entities.contains(*hierarchy_target))
          throw std::runtime_error("A entidade de destino está bloqueada.");
        const auto position =
            over_scene ? editor::ui::scene_drop_position(
                             *m_camera, m_scene->image(), mouse_position)
                       : std::optional<bgui::vec3>{{0, 0, 0}};
        if (!position)
          return;
        const auto native = editor::ui::is_native_model(asset)
                                ? asset
                                : editor::ui::import_native_model(
                                      asset, m_context->project_root);
        auto model = std::make_unique<commons::model>(native.string());
        if (model->meshes.empty()) {
          if (m_files)
            m_files->show_model_importer(
                asset, {}, "O carregador não conseguiu importar este modelo.");
          return;
        }
        auto entity = m_context->registry->create();
        m_context->registry->add<commons::renderer>(entity, model.release());
        m_context->registry->get<commons::transform>(entity.id)->set_position(
            *position);
        if (!over_scene && hierarchy_target)
          m_context->registry->get<commons::transform>(entity.id)->set_parent(
              *hierarchy_target, false);
        m_context->entity_names[entity.id] = asset.stem().string();
        m_context->record_entity_creation(entity.id);
        m_context->selected_entity = entity.id;
        m_entities->refresh();
        m_components->refresh();
        if (m_files)
          m_files->set_asset_status("Modelo adicionado à cena.");
      } catch (const std::exception &error) {
        if (m_files) {
          m_files->set_asset_status(error.what());
          if (editor::ui::files_view::supports_model(asset))
            m_files->show_model_importer(asset, {}, error.what());
        }
      }
    };

    m_files = &m_editor->add_panel<editor::ui::files_view>(m_project_path,
                                                           drop_asset);
    m_files->set_file_selection_callback(
        [this](const std::filesystem::path &file) {
          using editor::ui::editor_asset_kind;
          auto kind = editor_asset_kind::none;
          if (editor::ui::is_material_file(file))
            kind = editor_asset_kind::material;
          else if (editor::ui::files_view::supports_image(file))
            kind = editor_asset_kind::image;
          editor::ui::editor_api(m_context).select_asset(kind, file);
        });
    m_editor->setup_scene_management(*m_files, [this] {
      m_context->selected_entity.reset();
      m_context->selected_entities.clear();
      m_context->clear_history();
      m_entities->refresh();
      m_components->refresh();
    });
    m_components->set_material_saved_callback(
        [this](const auto &path) { m_files->material_file_changed(path); });
    m_model_editor =
        &m_editor->add_model_panel<editor::ui::model_editor_view>(m_context);
    m_model_editor->set_extract_callback(
        [this](const auto &message) { m_files->set_asset_status(message); });
    m_components->set_model_import_error_callback(
        [this](const auto &path, const auto &error) {
          bgui::add_function([this, path, error]() {
            m_files->show_model_importer(path, {}, error);
          });
        });
    m_files->set_model_imported_callback([this](const auto &source,
                                                const auto &native) {
      const auto original = std::filesystem::canonical(source);
      if (original != native) {
        m_context->registry->cada<commons::renderer>([this, &original,
                                                      &native](auto id) {
          auto renderer = m_context->registry->get<commons::renderer>(id);
          if (renderer->m_modelo &&
              std::filesystem::path(renderer->m_modelo->get_source_path()) ==
                  original)
            renderer->m_modelo->load_model(native.string());
        });
      }
      m_components->refresh();
    });
    m_files->set_file_operation_guard(
        [this]() { return !m_context->is_playing; });
    m_files->set_file_moved_callback([this](const auto &from, const auto &to) {
      editor::ui::relocate_scene_asset(m_context, from, to);
      if (m_context->selected_material == from)
        m_context->selected_material = to;
      m_components->refresh();
    });
    m_window.set_file_drop_callback(
        [this, drop_asset](const auto &paths, int x, int y) {
          if (m_context->is_playing ||
              editor::ui::viewport_input_blocked_by_modal())
            return;
          const auto directory = m_files->folder_at({x, y});
          for (const auto &path : paths) {
            try {
              const auto imported = m_files->import_file(
                  path, directory.value_or(std::filesystem::path{}));
              m_files->set_asset_status("Arquivo importado: " +
                                        imported.filename().string());
              drop_asset(imported, {x, y});
            } catch (const std::exception &error) {
              m_files->set_asset_status(error.what());
              if (editor::ui::files_view::supports_model(path))
                m_files->show_model_importer(
                    path, directory.value_or(std::filesystem::path{}),
                    error.what(), [drop_asset, x, y](const auto &imported) {
                      drop_asset(imported, {x, y});
                    });
            }
          }
        });
    bgui::get_layout()
        .add<editor::ui::asset_drop_overlay, bgui::layer::overlay>(
            [this]() { return m_window.file_drag_hovered(); }, m_context);
    m_animation = &m_editor->add_panel<editor::ui::animation_view>(m_context);
    m_animation->set_import_browser([this](std::string &error) {
      return editor::browse_native(m_context->project_root, false, error);
    });
    const auto show_animation = [this] {
      m_editor->set_workspace_mode(editor::ui::editor_workspace_mode::editor);
      m_animation->show();
    };
    m_editor->set_animation_callback(show_animation);
    m_components->set_animation_editor_callback(show_animation);
    m_model_editor->set_animation_callback(show_animation);
    m_editor->add_model_panel<editor::ui::entities_view>(
        m_context,
        [](std::uint32_t id) { return "Entity " + std::to_string(id); });
    auto &model_inspector =
        m_editor->add_model_panel<editor::ui::components_view>(m_context);
    model_inspector.set_animation_editor_callback(show_animation);
    m_model_editor->set_import_callback([this] {
      bgui::add_function([this] {
        std::string error;
        const auto source =
            editor::browse_native(m_context->project_root, false, error);
        if (!source.empty())
          m_files->show_model_importer(
              source, {}, {}, [this](const auto &imported) {
                auto model =
                    std::make_unique<commons::model>(imported.string());
                if (model->meshes.empty())
                  return;
                auto entity = m_context->registry->create();
                m_context->registry->add<commons::renderer>(entity,
                                                            model.release());
                m_context->entity_names[entity.id] = imported.stem().string();
                m_context->record_entity_creation(entity.id);
                m_context->select_entity(entity.id);
                m_entities->refresh();
                m_components->refresh();
              });
      });
    });

    m_render_system = m_window.add<commons::render_system>();
    m_render_system->set_profile_view("Scene");
    m_render_system->set_camera_filter([this](std::uint32_t entity) {
      return m_scene->needs_camera_render(entity);
    });
    m_render_system->set_instance_culling_camera([this](std::uint32_t view) {
      return m_context->editor_camera_entity == view
                 ? editor::ui::game_camera(*m_context)
                 : nullptr;
    });
    m_editor->add_panel_action("Game", [this] {
      if (!m_editor->focus_panel("Game"))
        m_editor->add_panel<editor::ui::game_view>(m_context);
      m_editor->focus_panel("Game");
    });
    m_editor->add_panel_action("Debug", [this] {
      if (!m_editor->focus_panel("Debug"))
        m_editor->add_panel<editor::ui::debug_view>();
      m_editor->focus_panel("Debug");
    });
    m_editor->add_panel_action("Profiler", [this] {
      if (!m_editor->focus_panel("Profiler"))
        m_runtime_tools = &m_editor->add_panel<editor::ui::runtime_tools_view>(
            m_window, m_context, m_render_system);
      m_editor->focus_panel("Profiler");
    });
    register_runtime_commands();
    using editor::ui::model_shortcut;
    bgui::get_layout().add<editor::ui::undo_redo_shortcuts_system>(
        m_commands,
        [this](bool redo) {
          return m_model_editor &&
                 m_model_editor->handle_history_shortcut(redo);
        },
        [this](model_shortcut action) {
          if (!m_model_editor ||
              m_context->workspace_mode !=
                  static_cast<int>(
                      editor::ui::editor_workspace_mode::model_editing))
            return false;
          switch (action) {
          case model_shortcut::copy:
            m_model_editor->copy_selection();
            break;
          case model_shortcut::paste:
            m_model_editor->paste_selection();
            break;
          case model_shortcut::save:
            m_model_editor->save();
            break;
          case model_shortcut::extract:
            m_model_editor->request_extract();
            break;
          }
          return true;
        });
  }

  bool load_workspace(std::string &error) {
    m_workspace = std::make_unique<editor::ui::editor_workspace>(
        m_ui_persistence, m_context);
    m_workspace->set_project_file(m_project_path);
    m_editor->set_project_unloading_callback([this](std::string &error) {
      m_components->capture_session();
      return m_workspace->save_workspace(*m_files, error);
    });
    m_editor->set_project_loaded_callback([this](const std::string &path) {
      m_context->animation_assets.clear();
      m_context->clear_history();
      m_context->selected_image.clear();
      m_context->selected_material.clear();
      m_context->selected_entity.reset();
      m_context->project_root = std::filesystem::absolute(path).parent_path();
      m_entities->refresh();
      m_components->refresh();
      std::string error;
      m_files->set_project_file(path);
      m_context->workspace_mode = 0;
      m_context->model_selection = 0;
      m_context->model_view_mode = 0;
      m_context->extrude_distance = "0.25";
      m_context->show_colliders = false;
      m_context->orbital_view = false;
      m_context->model_orbital_view = false;
      m_context->inspector_sections.clear();
      m_editor->reset_ui();
      m_editor->ensure_panel_actions();
      m_project_path = path;
      m_workspace->set_project_file(path);
      if (!m_workspace->load_workspace(*m_files, error))
        std::cerr << "[editor] " << error << '\n';
      m_editor->set_workspace_mode(
          static_cast<editor::ui::editor_workspace_mode>(
              m_context->workspace_mode));
      m_components->restore_session();
    });
    m_editor->reset_ui();
    m_editor->ensure_panel_actions();
    const bool loaded = m_workspace->load_workspace(*m_files, error);
    m_editor->set_workspace_mode(static_cast<editor::ui::editor_workspace_mode>(
        m_context->workspace_mode));
    m_components->restore_session();
    return loaded;
  }

  int run() {
    std::shared_ptr<mcp::editor_connection> live;
    if (const auto *port = std::getenv("BENGINE_EDITOR_MCP_PORT")) {
      try {
        const auto token = mcp::editor_token();
        live = std::make_shared<
            mcp::editor_connection>(mcp::editor_port(port), [this, token](
                                                                std::string_view
                                                                    request) {
          if (!m_root->is_enabled())
            return std::string(R"({"error":"The project manager is open."})");
          const editor::ui::live_document_hooks documents{
              [this](const auto &path) {
                return m_files->has_document_edits(path);
              },
              [this](const auto &path) {
                m_files->reload_clean_document(path);
              },
              [this](std::string_view view, rapidjson::Document &response) {
                const auto camera = view == "game"
                                        ? editor::ui::game_camera(*m_context)
                                        : m_camera;
                if (!camera)
                  throw std::runtime_error(
                      "The scene has no game camera. Request the editor view.");
                commons::camera preview_camera;
                preview_camera.reg = m_context->registry;
                preview_camera.my_object = camera->my_object;
                preview_camera.config = camera->config;
                preview_camera.skybox_faces = camera->skybox_faces;
                preview_camera.skybox_asset_root = camera->skybox_asset_root;
                commons::render_system renderer;
                editor::ui::render_viewport(renderer, m_context->registry,
                                            preview_camera, 960, 540);
                const auto preview =
                    editor::ui::capture_camera_preview(preview_camera);
                const auto encoded = mcp::encode_png_base64(preview.png);
                auto &a = response.GetAllocator();
                response.AddMember(
                    "view", rapidjson::Value(view.data(), view.size(), a), a);
                response.AddMember("width", preview.width, a);
                response.AddMember("height", preview.height, a);
                response.AddMember("cameraEntity", camera->my_object, a);
                response.AddMember("includesHud", false, a);
                response.AddMember(
                    "imageData",
                    rapidjson::Value(encoded.data(), encoded.size(), a), a);
              }};
          return editor::ui::dispatch_live_scene(
              request, token, m_project_path, *m_context,
              *m_project_persistence, documents);
        });
        m_window.add<live_editor_poll>(live);
      } catch (const std::exception &error) {
        std::cerr << "[editor] " << error.what() << '\n';
      }
    }
    for (;;) {
      m_window.loop(signal_update_ready);
      if (!m_show_manager)
        break;
      m_show_manager = false;
      m_root->set_enable(false);
      m_menu_bar->set_enable(false);
      m_window.set_close_request_callback({});
      m_window.reopen();
      bgui::linear *manager = nullptr;
      const auto choice = show_project_manager(
          m_window, manager, m_release_check, true, m_project_path);
      m_root->set_enable(true);
      m_menu_bar->set_enable(true);
      m_editor->refresh_feature_settings();
      m_window.set_close_request_callback([this] { m_editor->confirm_exit(); });
      if (choice.path.empty() && !choice.resume)
        break;
      if (!choice.path.empty())
        m_editor->open_project(
            choice.create ? editor::ui::project_file_path(choice.path).string()
                          : choice.path);
    }
    m_window.set_file_drop_callback({});

    std::string error;
    m_components->capture_session();
    if (!m_workspace->save_workspace(*m_files, error))
      std::cerr << "[editor] " << error << '\n';
    std::string preview_error;
    if (!editor::ui::save_project_preview(m_project_path, m_camera,
                                          preview_error))
      std::cerr << "[editor] Could not save project preview: " << preview_error
                << '\n';
    return 0;
  }

private:
  void register_runtime_commands() {
    m_runtime_process = std::make_shared<editor::ui::runtime_process>();
    const auto runtime_executable = m_executable.parent_path() /
#ifdef _WIN32
                                    "runtime_app.exe";
#else
                                    "runtime_app";
#endif
    m_editor->set_play_state_callback(
        [this, runtime_executable](const bool playing, std::string &error) {
          if (!playing) {
            if (!m_runtime_process->stop(error))
              return false;
            if (!m_runtime_preview_before.empty()) {
              editor::ui::apply_runtime_preview(
                  m_runtime_preview_before, m_context->registry,
                  m_context->editor_camera_entity);
              m_runtime_preview_before.clear();
            }
            m_context->is_playing = false;
            return true;
          }
          std::error_code filesystem_error;
          const auto project_file = m_runtime_process->snapshot_path(error);
          if (project_file.empty())
            return false;
          if (!editor::ui::save_project_with_modal(
                  *m_project_persistence, project_file.string(), error)) {
            std::filesystem::remove(project_file, filesystem_error);
            return false;
          }
          m_runtime_preview_before = editor::ui::capture_runtime_preview(
              m_context->registry, m_context->editor_camera_entity);
          m_runtime_preview_path = project_file.string() + ".preview";
          m_runtime_preview_last_write = {};
          const bool started =
              m_runtime_process->start(runtime_executable, project_file, error);
          if (started)
            m_context->is_playing = true;
          return started;
        });
    m_editor->set_runtime_running_callback([this](std::string &error) {
      const bool running = m_runtime_process->running(error);
      std::error_code preview_error;
      const auto modified = std::filesystem::last_write_time(
          m_runtime_preview_path, preview_error);
      if (running && !preview_error &&
          modified != m_runtime_preview_last_write) {
        std::ifstream input(m_runtime_preview_path);
        if (input) {
          const std::string text{std::istreambuf_iterator<char>(input), {}};
          if (editor::ui::apply_runtime_preview(
                  text, m_context->registry, m_context->editor_camera_entity))
            m_runtime_preview_last_write = modified;
        }
      }
      return running;
    });
    m_editor->set_runtime_pause_callback(
        [this](const bool paused, std::string &error) {
          return m_runtime_process->set_paused(paused, error);
        });
  }

  commons::window &m_window;
  std::string m_project_path;
  std::filesystem::path m_executable;
  std::shared_future<std::string> m_release_check;
  std::shared_ptr<commons::ecs> m_registry;
  std::uint32_t m_camera_entity{0};
  std::shared_ptr<commons::camera> m_camera;
  std::shared_ptr<editor::ui::editor_context> m_context;
  std::shared_ptr<editor::ui::editor_commands> m_commands;
  editor::ui::ui_persistence_system m_ui_persistence;
  std::unique_ptr<editor::ui::project_persistence_system> m_project_persistence;
  std::unique_ptr<editor::ui::editor_workspace> m_workspace;
  bgui::menu_bar *m_menu_bar{nullptr};
  bgui::dock *m_dock{nullptr};
  bgui::dock *m_model_dock{nullptr};
  bgui::dock *m_management_dock{nullptr};
  bgui::linear *m_side_bar, *m_center_area;
  std::unique_ptr<editor::ui::editor_ui> m_editor;
  editor::ui::scene_view *m_scene{nullptr};
  editor::ui::model_editor_view *m_model_editor{nullptr};
  editor::ui::entities_view *m_entities{nullptr};
  editor::ui::components_view *m_components{nullptr};
  editor::ui::files_view *m_files{nullptr};
  editor::ui::runtime_tools_view *m_runtime_tools{nullptr};
  std::shared_ptr<commons::render_system> m_render_system;
  std::shared_ptr<editor::ui::runtime_process> m_runtime_process;
  std::filesystem::path m_runtime_preview_path;
  std::filesystem::file_time_type m_runtime_preview_last_write{};
  std::string m_runtime_preview_before;
  bgui::linear *m_root{};
  bool m_show_manager{false};
  editor::ui::animation_view *m_animation{};
};

} // namespace bubble

// ====================== MAIN ========================== //

int main(int argc, char **argv) {
  std::string project_path = "project.bengine";
  if (argc == 3 && std::string(argv[1]) == "--project") {
    project_path = argv[2];
  } else if (argc != 1) {
    std::cerr << "Usage: editor_app [--project <scene-file>]\n";
    return 2;
  }

  if (const auto result = editor::ui::launch_managed_editor(argc, argv))
    return *result;

  std::shared_future<std::string> release_check;
  if (!std::getenv("BENGINE_MANAGED_UPDATE"))
    release_check =
        std::async(std::launch::async, editor::ui::check_latest_release)
            .share();
  commons::window window("Bubble Engine " BUBBLE_VERSION_COMPLETA_STR
                         " - Editor",
                         1200, 600);
  window.add<commons::ui_system>();
  std::optional<editor::ui::loading_screen> splash;
  if (editor::ui::read_editor_features().startup_screen) {
    try {
      splash.emplace(editor::distribution::path("assets/bubble-engine.png",
                                                COMMONS_ASSET_DIR
                                                "/bubble-engine.png")
                         .string());
      splash->fade(true, 0.f);
    } catch (const std::exception &failure) {
      splash.reset();
      std::cerr << "[editor] " << failure.what() << '\n';
    }
  }
  const auto finish_splash = [&] {
    if (splash)
      splash->fade(false, 1.f);
    splash.reset();
  };
  if (bgui::should_close_glfw())
    return 0;
  bgui::get_layout().add<editor::ui::ui_scale_system>();
  const auto last_project =
      editor::ui::recent_projects(
          editor::distribution::user_path("editor-recent-projects.cfg"))
          .last();
  if (argc == 1 && last_project)
    project_path = *last_project;
  if (splash)
    splash->draw(.15f, true);
  if (argc == 1 && !last_project) {
    bgui::linear *manager_root = nullptr;
    const auto choice = show_project_manager(
        window, manager_root, release_check, false, {}, finish_splash);
    if (choice.path.empty())
      return 0;
    project_path = choice.path;
    if (choice.create)
      project_path = editor::ui::project_file_path(project_path).string();
  }

  const auto executable = game_bootstrap::executable_path(argv[0]);
  bubble::editor_application application(window, project_path,
                                         locate_build_directory(executable),
                                         executable, release_check);
  std::string error;
  std::function<void(float)> startup_progress;
  if (splash)
    startup_progress = [&](float progress) {
      splash->draw(.3f + .5f * progress, true);
    };
  if (!application.load_project(error, {}, startup_progress)) {
    finish_splash();
    if (bgui::should_close_glfw())
      return 0;
    std::cerr << "[editor] Could not load project: " << error << '\n';
    // A stale or malformed recent project must not prevent recovery through the
    // manager.
    for (;;) {
      const auto choice = application.select_recovery_project();
      if (choice.path.empty())
        return 1;
      if (application.load_project(
              error, choice.create
                         ? editor::ui::project_file_path(choice.path).string()
                         : choice.path))
        break;
      std::cerr << "[editor] " << error << '\n';
    }
  }
  application.register_default_panels();
  if (splash)
    splash->draw(.9f, true);
  if (!application.load_workspace(error))
    std::cerr << "[editor] " << error << '\n';
  finish_splash();
  if (bgui::should_close_glfw())
    return 0;
  return application.run();
}
