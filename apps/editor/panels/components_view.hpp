#include "../core/localization.hpp"
#include "animation_editor.hpp"
#include "components/pathfinder.hpp"
#pragma once

#include "shader_uniform_editor.hpp"
#include <charconv>
#include <map>
#include <tuple>

#include "../systems/editable_model_import.hpp"
#include "editor_api.hpp"

#include "editor_context.hpp"
#include "panel.hpp"
#include "project_file_transaction.hpp"

#include "../systems/asset_import.hpp"
#include "../systems/system_fonts.hpp"
#include "components/camera.hpp"
#include "components/directional_light.hpp"
#include "components/hud.hpp"
#include "components/physics.hpp"
#include "components/renderer.hpp"
#include "components/sound_listener.hpp"
#include "components/sound_player.hpp"
#include "components/spot_light.hpp"
#include "components/transform.hpp"
#include "script_tools.hpp"
#include "stereo_pan_editor.hpp"
#include "util/pbr_material.hpp"
#include "util/texture.hpp"

#include "../systems/material_file.hpp"
#include "mesh_material_editor.hpp"
#include <bgui.hpp>
#include <elem/checkbox.hpp>
#include <elem/color_picker.hpp>
#include <elem/combo_box.hpp>
#include <elem/field.hpp>
#include <elem/icon.hpp>
#include <elem/image.hpp>
#include <elem/inputbox.hpp>
#include <elem/tree.hpp>
#include <elem/window.hpp>
#include <lay/dock.hpp>
#include <lay/linear.hpp>

#include <algorithm>
#include <cctype>
#include <charconv>
#include <cmath>
#include <filesystem>
#include <functional>
#include <iostream>
#include <memory>
#include <optional>
#include <string>
#include <system_error>
#include <unordered_map>
#include <utility>
#include <vector>

namespace editor::ui {
namespace detail {

class refreshing_layout final : public bgui::linear {
public:
  explicit refreshing_layout(const bgui::orientation &orientation)
      : bgui::linear(orientation) {}

  std::function<void()> before_update;
  std::shared_ptr<bool> alive;

  ~refreshing_layout() override {
    if (alive)
      *alive = false;
  }

  void on_update() override {
    if (before_update)
      before_update();
    bgui::linear::on_update();
  }
};

} // namespace detail

class components_view final : public panel {
public:
  explicit components_view(std::shared_ptr<editor_context> context);

  components_view(const components_view &) = delete;
  components_view &operator=(const components_view &) = delete;
  void set_animation_editor_callback(std::function<void()> callback);
  void build(bgui::dock &parent) override;
  void capture_session();
  void restore_session();
  void update() override;
  void refresh();
  void set_model_import_error_callback(
      std::function<void(const std::filesystem::path &, const std::string &)>
          callback);
  void set_material_saved_callback(
      std::function<void(const std::filesystem::path &)> callback);
  bool drop_asset(const std::filesystem::path &path,
                  const bgui::vec2i &position);

private:
  void record_edit(std::function<void()> undo,
                   std::function<void()> redo) override;

  using entity_id = editor_context::entity_id;
  std::function<void(const std::filesystem::path &, const std::string &)>
      m_model_import_error;

  std::shared_ptr<editor_context> m_context;
  bgui::window *m_window{nullptr};
  detail::refreshing_layout *m_root{nullptr};
  bgui::linear *m_toolbar{nullptr};
  bgui::tree *m_entity_tree{nullptr};
  std::optional<entity_id> m_rendered_selection;
  std::filesystem::path m_rendered_image;
  std::filesystem::path m_rendered_material;
  std::function<void(const std::filesystem::path &)> m_material_saved;
  bool m_refresh_requested{false};
  std::function<void()> m_open_animation;
  commons::component::mask m_rendered_mask{commons::component::COMPONENTE_NONE};
  std::size_t m_history_revision{0};
  std::uint64_t m_asset_revision{0};
  struct property_input {
    bgui::inputbox *input;
    std::function<std::string()> read_value;
  };
  std::vector<property_input> m_property_inputs;
  bgui::text *m_edit_status{nullptr};
  struct asset_target {
    bgui::element *bounds;
    std::function<void(const std::filesystem::path &)> apply;
  };
  std::vector<asset_target> m_asset_targets;
  std::shared_ptr<bool> m_surface_alive = std::make_shared<bool>(true);
  bgui::inputbox *m_component_filter{};
  bgui::combo_box *m_component_picker{};
  bgui::linear *m_component_tools{};
  std::string m_component_query;
  std::vector<std::pair<std::string, std::function<void()>>>
      m_component_options;
  void track_property_input(bgui::inputbox &input,
                            std::function<std::string()> read_value) override;

  std::weak_ptr<commons::hud_element> m_rendered_hud;
  void update_inspector();
  void remember_section_expansion();
  void clear_content();
  void build_material_file(const std::filesystem::path &requested);
  void refresh_if_needed();
  void build_entity(const entity_id id);
  std::string entity_tag(const entity_id id) const;
  std::string entity_name(const entity_id id) const;
  void clear_toolbar();
  void build_toolbar(const entity_id id);
  void add_animation(entity_id id,
                     const std::shared_ptr<commons::animation> &player);
  void build_add_component(const entity_id id);
  void rebuild_component_picker();
  void add_rgb_picker(bgui::linear &content, const std::string &label,
                      std::function<bgui::vec3()> read,
                      std::function<void(bgui::vec3)> write);
  bgui::tree &add_section(const std::string &name, const bool removable,
                          const std::function<void()> &remove_component);

  template <typename Component> void remove_component(const entity_id id) {
    if (!m_context || !m_context->registry)
      return;
    auto registry = m_context->registry;
    auto component = registry->get<Component>(id);
    if (!component)
      return;
    registry->remove<Component>(id);
    m_context->record_action(
        [registry, id, component]() {
          registry->entities[id][Component::mask] = component;
          registry->mascaras[id] |= Component::mask;
        },
        [registry, id]() { registry->remove<Component>(id); });
    refresh();
  }
  void add_transform(const std::shared_ptr<commons::transform> &transform);
  void add_renderer(const entity_id id,
                    const std::shared_ptr<commons::renderer> &renderer);

  std::map<std::pair<entity_id, std::size_t>, std::size_t> m_instance_selection;
  void add_mesh_instances(bgui::linear &content, entity_id id,
                          const std::shared_ptr<commons::renderer> &renderer,
                          std::size_t mesh_index);
  void add_script(entity_id id, const std::shared_ptr<commons::code> &script);
  static bool is_script_image(const std::filesystem::path &path);
  void add_script_property(bgui::linear &content, entity_id id,
                           const std::shared_ptr<commons::code> &script,
                           const commons::script_property &property);
  void add_camera(const entity_id id,
                  const std::shared_ptr<commons::camera> &camera);

  template <class Content, class Component>
  void add_toggle(Content &content, const std::string &label,
                  std::shared_ptr<Component> component,
                  bool Component::*field) {
    auto &checkbox =
        panel::add_checkbox(content, label, .30f, component.get()->*field);
    checkbox.set_on_change([this, component, field](bool enabled) {
      const bool previous = component.get()->*field;
      if (previous == enabled)
        return;
      component.get()->*field = enabled;
      m_context->record_action(
          [component, field, previous]() {
            component.get()->*field = previous;
          },
          [component, field, enabled]() { component.get()->*field = enabled; });
    });
  }
  void add_directional_light(
      const entity_id id,
      const std::shared_ptr<commons::directional_light> &light);
  void add_spot_light(const entity_id id,
                      const std::shared_ptr<commons::spot_light> &light);
  void
  add_sound_listener(const entity_id id,
                     const std::shared_ptr<commons::sound_listener> &listener);
  void add_sound_player(const entity_id id,
                        const std::shared_ptr<commons::sound_player> &player);

  template <typename Component> void add_component(const entity_id id) {
    if (!m_context || !m_context->registry)
      return;
    auto entity = commons::entity{id, m_context->registry->get_components(id)};
    if constexpr (std::is_same_v<Component, commons::renderer>)
      m_context->registry->add<Component>(entity, new commons::model());
    else
      m_context->registry->add<Component>(entity);
    auto registry = m_context->registry;
    auto component = registry->get<Component>(id);
    m_context->record_action(
        [registry, id]() { registry->remove<Component>(id); },
        [registry, id, component]() {
          registry->entities[id][Component::mask] = component;
          registry->mascaras[id] |= Component::mask;
        });
    refresh();
  }
};

} // namespace editor::ui
