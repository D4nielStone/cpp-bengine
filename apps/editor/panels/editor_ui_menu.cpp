#define GLFW_INCLUDE_NONE
#include <glad.h>

#include "editor_ui.hpp"
#include "files_view.hpp"
#include "../core/localization.hpp"
#include "material_unification.hpp"
#include "ui_scale_system.hpp"
#include "prefab_asset.hpp"
#include <elem/button.hpp>
#include <elem/icon.hpp>
#include <elem/menu_bar.hpp>
#include <elem/modal.hpp>
#include <elem/text.hpp>
#include <elem/window.hpp>
#include <lay/linear.hpp>
#include <algorithm>
#include <iostream>
#include <filesystem>
#include <stdexcept>
#include <iostream>

namespace editor::ui {
namespace {
void report_result(const char* action, bool success, const std::string& error) {
    if (success) std::clog << "[editor] " << action << " completed.\n";
    else std::cerr << "[editor] " << action << " failed: " << error << '\n';
}

bgui::window* find_panel_window(bgui::layout& layout, const std::string& title) {
    for (auto& [layer, children] : layout.get_elements()) {
        (void)layer;
        for (auto& child : children) {
            if (auto* window = dynamic_cast<bgui::window*>(child.get())) {
                const auto& current = window->get_title().get_buffer();
                if (current == title || current == tr(title) ||
                    (title == "Profiler" && current == tr("Editor Diagnostics")))
                    return window;
            }
            if (auto* nested = child->as_layout())
                if (auto* window = find_panel_window(*nested, title))
                    return window;
        }
    }
    return nullptr;
}
}
void editor_ui::setup_menu(bgui::menu_bar& menu_bar, ui_persistence_system& ui_persistence) {
    auto& file_menu_button = menu_bar.add_menu(
        tr("File"),
        0.3f,
        [this](bgui::context_menu& menu) {
            menu.add_button(tr("New Project..."), [this]() {
                create_new_project_modal();
                m_project_dialog.new_project_modal->set_enable(true);
            });
            menu.add_button(tr("Save Project"), [this]() {
                if (m_project_load_pending) return;
                std::string error;
                if (!stop_runtime_for_edit(error)) { report_result("Stopping runtime", false, error); return; }
                const bool success = m_project_persistence.save(m_project_path, error);
                report_result("Saving project", success, error);
            });
            menu.add_button(tr("Game Settings"), [this]() {
                if (m_project_load_pending) return;
                std::string error;
                if (!stop_runtime_for_edit(error)) {
                    report_result("Opening game settings", false, error);
                    return;
                }
                open_game_settings_modal();
            });
            menu.add_button(tr("Project Manager"), [this]() {
                std::string error;
                // First save the project
                if (m_project_load_pending) return;
                if (!stop_runtime_for_edit(error)) { report_result("Stopping runtime", false, error); return; }
                const bool success = m_project_persistence.save(m_project_path, error);

                if (!prepare_project_transition(error)) { report_result("Project Manager", false, error); return; }
                if (m_project_manager_callback) m_project_manager_callback();
                else { if (!m_project_dialog.project_modal) create_project_modal(m_project_path, ""); m_project_dialog.project_modal->set_enable(true); }
            });
            menu.add_button("Salvar seleção como prefab...", [this] {
                if (!m_context || !m_context->selected_entity || m_context->is_playing) return;
                auto& modal = bgui::get_layout().add<bgui::modal, bgui::layer::overlay>();
                auto& input = modal.content().add<bgui::inputbox>("object.bobject", "Nome do prefab", .30f);
                auto& status = modal.content().add<bgui::text>("", .30f);
                const auto selected = *m_context->selected_entity;
                modal.content().add<bgui::button>("Salvar", .30f, [this, selected, &input, &status, &modal] {
                    try {
                        const std::filesystem::path name(input.get_buffer());
                        if (name.has_parent_path() || name.extension() != ".bobject")
                            throw std::runtime_error("Use um nome de arquivo com extensão .bobject.");
                        const auto directory = project_root() / "assets" / "prefabs";
                        std::filesystem::create_directories(directory);
                        const auto path = directory / name;
                        const auto save_prefab = [this, path, selected, &modal]() {
                            std::string error;
                            if (!m_project_persistence.save_prefab(path.string(), selected, error))
                                throw std::runtime_error(error);
                            if (m_files) m_files->refresh_files();
                            modal.set_enable(false);
                        };
                        if (std::filesystem::exists(path)) {
                            auto& confirm = bgui::get_layout().add<bgui::modal, bgui::layer::overlay>();
                            confirm.content().add<bgui::text>(
                                "Já existe um prefab com este nome. Deseja sobrescrevê-lo?",
                                .30f
                            );
                            confirm.set_confirmation_text("Cancelar");
                            confirm.set_on_confirm([]() {});
                            confirm.content().add<bgui::button>("Sobrescrever", .30f,
                                [save_prefab = std::move(save_prefab), &confirm, &status]() mutable {
                                    try {
                                        save_prefab();
                                        confirm.set_enable(false);
                                    } catch (const std::exception& error) {
                                        status.set_buffer(error.what());
                                    }
                                });
                        } else {
                            save_prefab();
                        }
                    } catch (const std::exception& error) { status.set_buffer(error.what()); }
                });
                modal.set_confirmation_text("Cancelar");
            });
            menu.add_button("Editar prefab da seleção...", [this] {
                if (!m_context || !m_context->selected_entity || m_context->is_playing) return;
                const auto selected = *m_context->selected_entity;
                std::optional<std::uint32_t> instance_root;
                for (const auto& [root, source] : m_context->prefab_instances) {
                    (void)source;
                    std::uint32_t current = selected;
                    while (m_context->registry && m_context->registry->is_alive(current)) {
                        if (current == root) { instance_root = root; break; }
                        const auto transform = m_context->registry->get<commons::transform>(current);
                        if (!transform || !transform->parent_id) break;
                        current = transform->parent_id;
                    }
                    if (instance_root) break;
                }
                if (!instance_root) {
                    report_result("Edição de prefab", false, "Esta entidade não está vinculada a um prefab.");
                    return;
                }
                const auto found = m_context->prefab_instances.find(*instance_root);
                if (found == m_context->prefab_instances.end() || !std::filesystem::is_regular_file(found->second)) {
                    report_result("Edição de prefab", false, "O arquivo do prefab não está disponível.");
                    return;
                }
                if (m_files) m_files->open_text_document(found->second);
                report_result("Edição de prefab", true, {});
            });
            menu.add_button("Atualizar instância de prefab", [this] {
                if (!m_context || !m_context->selected_entity || m_context->is_playing) return;
                const auto selected = *m_context->selected_entity;
                std::optional<std::uint32_t> instance_root;
                for (const auto& [root, source] : m_context->prefab_instances) {
                    (void)source;
                    std::uint32_t current = selected;
                    while (m_context->registry && m_context->registry->is_alive(current)) {
                        if (current == root) { instance_root = root; break; }
                        const auto transform = m_context->registry->get<commons::transform>(current);
                        if (!transform || !transform->parent_id) break;
                        current = transform->parent_id;
                    }
                    if (instance_root) break;
                }
                if (!instance_root) {
                    report_result("Atualização de prefab", false, "Esta entidade não está vinculada a um prefab.");
                    return;
                }
                const auto found = m_context->prefab_instances.find(*instance_root);
                std::string error;
                if (!editor::ui::refresh_prefab_instance(m_context, *instance_root, found->second, error))
                    report_result("Atualização de prefab", false, error);
                else
                    report_result("Atualização de prefab", true, {});
            });
            menu.add_button(tr("Animação"), [this] { if (m_animation_callback) m_animation_callback(); });
            menu.add_button(tr("Gerenciar cenas"), [this]() {
                set_workspace_mode(editor_workspace_mode::scene_management);
            });
            if (m_visual_scripting_enabled) menu.add_button(tr("Scripting visual"),[this]{set_workspace_mode(editor_workspace_mode::visual_scripting);});
            menu.add_separator();
            menu.add_button(tr("Exit"), [this]() { confirm_exit(); });
        }
    );
    file_menu_button.style.layout.margin = bgui::vec4i{8, 0, 0, 0};
    menu_bar.add_menu(
        tr("Build"),
        0.3f,
        [this](bgui::context_menu& menu) {
            menu.add_button(
                tr("Export Game"),
                    [this]() { open_build_modal(); }
            );
        }
    );
    menu_bar.add_menu(
        tr("Edit"),
        0.3f,
        [this](bgui::context_menu& menu) {
            menu.add_button(tr("Undo"), [this]() {
                if (m_commands)
                    m_commands->execute(editor_command::undo);
                else if (m_undo_callback)
                    m_undo_callback();
            });
            menu.add_button(tr("Redo"), [this]() {
                if (m_commands)
                    m_commands->execute(editor_command::redo);
                else if (m_redo_callback)
                    m_redo_callback();
            });
            menu.add_separator();
            menu.add_button(tr("Unify Identical Materials"), [this]() {
                if (!m_registry || m_runtime_controls.is_playing) return;
                const auto unified = editor::unify_scene_materials(*m_registry);
                auto& result = bgui::get_layout().add<bgui::modal, bgui::layer::overlay>();
                result.add<bgui::text>(unified == 0 ? "No duplicate materials found."
                    : "Duplicate material assignments unified: " + std::to_string(unified), .30f);
                result.set_confirmation_text("OK");
            });
        }
    );
    menu_bar.add_menu(
        tr("View"), 0.3f,
        [this, ui_persistence_ptr = &ui_persistence](bgui::context_menu& menu) {
            menu.add_button(tr("Asset Browser"), [this] {
                focus_panel("Arquivos");
            });
            menu.add_separator();
            menu.add_button("Buscar comandos...    Ctrl Shift P", [this] { open_command_palette(); });
            menu.add_button("Wrap Lines", [this]() {
                if (m_files) {
                    m_files->set_line_wrap(!m_files->line_wrap_enabled());
                }
                });
            menu.add_button(tr("Editor Camera..."), [this]() { open_editor_camera_modal(); });
            menu.add_button(tr("Show/Hide Colliders    F3"), [this]() {
                if (m_commands)
                    m_commands->execute(editor_command::toggle_colliders);
                else if (m_context)
                    m_context->show_colliders = !m_context->show_colliders;
            });
            menu.add_separator();
            menu.add_button(tr("Zoom In     Ctrl +"), []() { change_ui_scale(1); });
            menu.add_button(tr("Zoom Out    Ctrl -"), []() { change_ui_scale(-1); });
            menu.add_button(tr("Actual Size (100%)    Ctrl 0"), []() { reset_ui_scale(); });
            menu.add_separator();
            menu.add_button(tr("Layout: Standard"), [this]() { apply_layout(false); });
            menu.add_button(tr("Layout: Wide Scene"), [this]() { apply_layout(true); });
            menu.add_button(tr("Reset UI"), [this]() {
                reset_ui();
            });
            menu.add_button(tr("Save Layout"), [this, ui_persistence_ptr]() {
                std::string error;
                const bool success = ui_persistence_ptr->save((std::filesystem::absolute(m_project_path).parent_path() / ".editor-ui.cfg").string(), error);
                report_result("Saving UI", success, error);
            });
            menu.add_button(tr("Load Layout"), [this, ui_persistence_ptr]() {
                std::string error;
                const bool success = ui_persistence_ptr->load((std::filesystem::absolute(m_project_path).parent_path() / ".editor-ui.cfg").string(), error);
                report_result("Loading UI", success, error);
            });
        }
    );
    menu_bar.add_menu(
        tr("Settings"),
        0.3f,
        [this](bgui::context_menu& menu) {
            menu.add_button(tr("Editor Preferences..."), [this]() { open_preferences_modal(); });
            menu.add_button(
                tr("Global Lighting"),
                [this]() { open_global_lighting_modal(); }
            );
            menu.add_button(
                tr("Global Physics"),
                [this]() { open_global_physics_modal(); }
            );
        }
    );
}

void editor_ui::add_panel_action(std::string title, std::function<void()> action) {
    if (title.empty() || !action)
        throw std::invalid_argument("Panel action requires a title and callback.");
    if (std::any_of(m_panel_actions.begin(), m_panel_actions.end(),
        [&title](const auto& current) { return current.first == title; }))
        throw std::logic_error("A panel action with this title is already registered.");
    m_panel_actions.emplace_back(std::move(title), std::move(action));
}

bool editor_ui::focus_panel(const std::string& title) {
    auto* match = find_panel_window(m_dock, title);
    if (!match)
        return false;
    match->set_enable(true);
    m_dock.focus_window(match);
    m_ui_persistence.set_panel_hidden(title, false);
    return true;
}

void editor_ui::ensure_panel_actions() {
    for (const auto& [title, action] : m_panel_actions) {
        if (!find_panel_window(m_dock, title))
            action();
        if (auto* window = find_panel_window(m_dock, title)) {
            window->set_enable(false);
            m_ui_persistence.set_panel_hidden(title, true);
        }
    }
}
}
