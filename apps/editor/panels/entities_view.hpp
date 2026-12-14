#pragma once
#include "../core/localization.hpp"

#include <bgui.hpp>

#include "../presenters/entities_presenter.hpp"
#include "context_action_button.hpp"
#include "panel.hpp"
#include "primitive_catalog.hpp"
#include "viewport_input_state.hpp"

#include <chrono>
#include <cstdint>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>

namespace editor::ui {
namespace detail {

class entities_refreshing_layout final : public bgui::linear {
public:
  entities_refreshing_layout();

  std::function<void()> before_update;
  std::shared_ptr<bool> alive;
  ~entities_refreshing_layout() override;

  void on_update() override;
};

} // namespace detail

class entities_view final : public panel {
public:
  using entity_id = std::uint32_t;
  using name_provider = entities_presenter::name_provider;

private:
  using entry = entities_presenter::entry;

  struct row_state {
    bool selected;
    bool hidden;
    bool locked;
    bool hovered;

    bool operator==(const row_state &) const = default;
  };

  struct row {
    entity_id id{};
    bgui::element *target{nullptr};
    bgui::button *selection{nullptr};
    bgui::button *expand{nullptr};
    bgui::linear *children{nullptr};
    bgui::icon *visibility{nullptr};
    bgui::icon *lock{nullptr};
    bgui::tree *node{nullptr};
    std::optional<row_state> applied_state{};
    bgui::button *eye_button{};
    bgui::button *lock_button{};
    std::optional<editor_entity_kind> kind;
    std::size_t binding_version{};
  };

  static constexpr const char *selected_class = "editor-entity-row-selected";
  static constexpr const char *selected_class_legacy = "entity-row-selected";
  static constexpr const char *hierarchy_selected_class =
      "editor-hierarchy-row-selected";
  static constexpr const char *hierarchy_even_class =
      "editor-hierarchy-row-even";
  static constexpr const char *hierarchy_odd_class = "editor-hierarchy-row-odd";

  static std::string compact_label(const std::string &value);

  entities_presenter m_presenter;

  detail::entities_refreshing_layout *m_root{nullptr};
  std::shared_ptr<bool> m_surface_alive = std::make_shared<bool>(false);
  bgui::linear *m_toolbar{nullptr};
  bgui::inputbox *m_filter{nullptr};
  bgui::linear *m_list{nullptr};
  bgui::tree *m_scene_tree{nullptr};
  bgui::button *m_delete_button{nullptr};
  bool m_delete_was_down{false};
  bool m_select_all_was_down{false};
  std::optional<entity_id> m_selection_anchor;
  std::unordered_map<entity_id, bool> m_expanded_entities;

  std::vector<row> m_rows;
  std::vector<entry> m_last_entries;
  std::string m_last_filter;
  static constexpr int row_height = 26;
  static constexpr std::size_t virtualization_threshold = 128;
  struct visible_entry {
    std::size_t index, depth;
    bool branch, expanded;
  };
  std::vector<visible_entry> m_visible;
  bgui::linear *m_pool{};
  bgui::element *m_before{};
  bgui::element *m_after{};
  bgui::text *m_empty{};
  std::size_t m_binding_version{}, m_applied_version{}, m_first{}, m_end{};
  float m_pool_scale{};
  std::uint64_t m_scene_revision{}, m_properties_revision{};
  std::chrono::steady_clock::time_point m_snapshot_due{};
  bool m_structure_dirty{}, m_filtered{};
  std::unordered_set<entity_id> m_folded_matches;

  void drop_entity(const entity_id dragged_id, const bgui::vec2i &position);

  static void configure_icon_button(bgui::button &button, const int size);

  static bgui::icon &add_button_icon(bgui::button &button,
                                     const std::string_view name,
                                     const float scale);

  void update_row_styles();

  void select(const entity_id id);

  std::vector<entity_id> visible_hierarchy_order();

  void select_range(const entity_id id, const bool additive);

  row &create_row(bgui::linear &parent);

  void bind_row(row &slot, const entry &item, bool branch, bool expanded,
                const std::size_t depth, const std::size_t row_index);

  void build_entity_node(
      const entry &item, bgui::linear &parent,
      const std::unordered_map<entity_id, std::vector<entity_id>>
          &children_by_parent,
      const std::unordered_map<entity_id, const entry *> &entries_by_id,
      std::unordered_set<entity_id> &recursion_path, const std::size_t depth,
      std::size_t &row_index);

  void flatten();

  void update_pool();

  static void clear_tree(bgui::tree &tree);

public:
  explicit entities_view(std::shared_ptr<editor_context> context,
                         name_provider get_name = {});

  entities_view(const entities_view &) = delete;
  entities_view &operator=(const entities_view &) = delete;

  void build(bgui::dock &parent) override;

  void update() override;

  void refresh();

  std::optional<entity_id> selected() const;

  std::optional<entity_id> entity_at(const bgui::vec2i &position) const;

  bgui::linear *root() const noexcept;

private:
  void refresh(const std::vector<entry> &entries);
};

} // namespace editor::ui
