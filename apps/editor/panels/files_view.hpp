#pragma once
#include "../core/localization.hpp"

#include "panel.hpp"
#include "../systems/asset_import.hpp"
#include "../systems/asset_file_operations.hpp"
#include "../systems/scene_files.hpp"
#include "../systems/viewport_input_state.hpp"
#include "../systems/asset_drag_state.hpp"
#include "../systems/script_tools.hpp"
#include <elem/combo_box.hpp>
#include "project_file_transaction.hpp"
#include "lua_inputbox.hpp"
#include "../services/terrain_generation.hpp"
#include "../systems/desktop_link.hpp"
#include "markdown.hpp"
#include "model_import_dialog.hpp"
#include "context_action_button.hpp"
#include "../systems/material_file.hpp"
#include "material_thumbnail.hpp"
#include "util/texture.hpp"

#include <bgui.hpp>
#include <elem/button.hpp>
#include <elem/image.hpp>
#include <elem/modal.hpp>
#include <elem/inputbox.hpp>
#include <elem/text.hpp>
#include <elem/tree.hpp>
#include <elem/window.hpp>
#include <os/asset_manager.hpp>
#include <lay/dock.hpp>
#include <lay/linear.hpp>
#include <lay/grid.hpp>
#include <os/os.hpp>

#include <algorithm>
#include <chrono>
#include <cctype>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <functional>
#include <iostream>
#include <iomanip>
#include <memory>
#include <map>
#include <regex>
#include <sstream>
#include <stdexcept>
#include <string>
#include <string_view>
#include <system_error>
#include <unordered_set>
#include <utility>
#include <vector>

namespace editor::ui {

enum class files_view_filter {
    all_files,
    models_only
};

enum class asset_type_filter : std::size_t {
    all,
    images,
    models,
    materials,
    scenes,
    scripts,
    shaders,
    audio,
    other
};

class files_view final : public panel {
public:
    bool line_wrap_enabled() const { return m_line_wrap; }
    void set_line_wrap(bool enabled) {
        m_line_wrap = enabled;
        for (auto& [path, doc] : m_documents)
            if (doc.editor) doc.editor->set_wrap(enabled);
    }

    using drop_callback =
        std::function<void(const std::filesystem::path&, const bgui::vec2i&)>;

    static bool supports_model(const std::filesystem::path& path) {
        return is_model_file(path);
    }

    static bool supports_image(const std::filesystem::path& path) {
        return is_image_file(path);
    }

    std::filesystem::path import_file(const std::filesystem::path& source,
        const std::filesystem::path& directory = {}) {
        const auto imported = supports_model(source)
            ? import_native_model(source, m_project_root, directory, m_import_another_copy)
            : import_asset(source, m_project_root, false, directory, m_import_another_copy);
        m_current_directory = imported.parent_path();
        m_expanded_directories.insert(m_current_directory);
        m_selected_file = imported;
        request_refresh();
        return imported;
    }

    void show_model_importer(const std::filesystem::path& source,
        const std::filesystem::path& destination = {}, const std::string& diagnostic = {},
        std::function<void(const std::filesystem::path&)> complete = {}) {
        if (m_can_modify_files && !m_can_modify_files()) { set_asset_status("Pare a execução antes de importar."); return; }
        auto extension=source.extension().string();
        std::transform(extension.begin(),extension.end(),extension.begin(),[](unsigned char c){ return static_cast<char>(std::tolower(c)); });
        if (extension==".bmodel") {
            try {
                const auto imported=import_file(source,destination);
                if (m_on_model_imported) m_on_model_imported(source, imported);
                if (complete) complete(imported);
                set_asset_status("Modelo nativo importado: "+imported.filename().string());
            } catch (const std::exception& error) { set_asset_status(error.what()); }
            return;
        }
        m_model_importer.show(source, m_project_root, destination, diagnostic,
            [this, source, complete](const auto& imported) {
                m_current_directory = imported.parent_path(); m_selected_file = imported;
                set_asset_status("Modelo importado: " + imported.filename().string());
                request_refresh();
                try { if (m_on_model_imported) m_on_model_imported(source, imported); if (complete) complete(imported); }
                catch (const std::exception& e) { set_asset_status(e.what()); }
            });
    }

    void set_model_imported_callback(std::function<void(const std::filesystem::path&, const std::filesystem::path&)> callback) {
        m_on_model_imported = std::move(callback);
    }
    using file_moved_callback = std::function<void(const std::filesystem::path&, const std::filesystem::path&)>;
    void set_file_moved_callback(file_moved_callback callback) { m_on_file_moved = std::move(callback); }
    using file_removed_callback = std::function<void(const std::filesystem::path&)>;
    void set_file_removed_callback(file_removed_callback callback) { m_on_file_removed = std::move(callback); }
    void set_file_operation_guard(std::function<bool()> guard) { m_can_modify_files = std::move(guard); }

    void set_scene_open_action(std::function<void(const std::filesystem::path&)> action) {
        m_open_scene = std::move(action);
    }

    void set_scene_delete_guard(std::function<void(const std::filesystem::path&)> guard) {
        m_check_scene_delete = std::move(guard);
    }

    void open_text_document(const std::filesystem::path& path) { open_document(path); }

    bool close_document_tab(bgui::window* window) {
        if (!m_dock) return false;
        update_document_editor();
        if (!window && m_active_document && m_active_document->window && m_active_document->window->is_enabled())
            window = m_active_document->window;
        if (!window) return false;
        for (const auto& [path, doc] : m_documents) {
            if (doc.window != window) continue;
            bgui::clear_keyboard_focus();
            m_dock->remove_window(window);
            update_document_editor();
            return true;
        }
        return false;
    }

    std::string document_contents(const std::filesystem::path& path) {
        update_document_editor();
        if(const auto found=m_documents.find(path);found!=m_documents.end()) return found->second.buffer;
        return project_files::read(path);
    }
    const std::string& text_source(const std::filesystem::path& requested) {
        const auto path=asset_files::editable_file(requested,m_project_root);
        if(is_image_file(path) || is_markdown_file(path) || is_model_file(path) || is_material_file(path))
            throw std::runtime_error("Escolha um documento de texto editável.");
        update_document_editor();
        if(!m_documents.contains(path)) open_document(path);
        const auto found=m_documents.find(path);
        if(found==m_documents.end()) throw std::runtime_error("Não foi possível abrir o documento.");
        found->second.visual=true;
        return found->second.buffer;
    }
    // Shared source for the textual and visual Lua editors. Drafts use the
    // existing document session and never bypass its recovery mechanism.
    std::string script_source(const std::filesystem::path& requested) {
        const auto path=asset_files::editable_file(requested,m_project_root);
        if (!is_lua_script(path)) throw std::runtime_error("Escolha um script Lua.");
        return text_source(path);
    }
    void discard_script_draft_and_reload(const std::filesystem::path& requested) {
        const auto path=asset_files::editable_file(requested,m_project_root);
        (void)script_source(path);
        auto& doc=m_documents.at(path);
        const auto source=project_files::read(path);
        if(source.find('\0')!=std::string::npos) throw std::runtime_error("O arquivo contém dados binários.");
        doc.original=source; doc.buffer=source;
        if(doc.editor) doc.editor->set_buffer(source);
        if(doc.window) doc.window->set_title(path.filename().string());
    }
    void edit_script_source(const std::filesystem::path& requested, const std::string& expected, const std::string& source) {
        (void)script_source(requested);
        edit_text_source(requested,expected,source);
    }
    void edit_text_source(const std::filesystem::path& requested, const std::string& expected, const std::string& source) {
        const auto path=asset_files::editable_file(requested,m_project_root);
        if(m_can_modify_files && !m_can_modify_files()) throw std::runtime_error("Pare a execução para editar documentos.");
        if(text_source(path)!=expected) throw std::runtime_error("O documento mudou. Reabra a visualização antes de editar.");
        auto& doc=m_documents.at(path); doc.buffer=source;
        if(doc.editor) doc.editor->set_buffer(source);
        if(doc.window) doc.window->set_title(path.filename().string()+(source!=doc.original?"*":""));
    }
    void save_script_source(const std::filesystem::path& requested, const std::string& expected) {
        (void)script_source(requested);
        save_text_source(requested,expected);
    }
    void save_text_source(const std::filesystem::path& requested, const std::string& expected) {
        const auto path=asset_files::editable_file(requested,m_project_root);
        if(m_can_modify_files && !m_can_modify_files()) throw std::runtime_error("Pare a execução para salvar documentos.");
        if(text_source(path)!=expected) throw std::runtime_error("O documento mudou. Atualize a visualização antes de salvar.");
        auto& doc=m_documents.at(path);
        if(project_files::read(path)!=doc.original) throw std::runtime_error("O documento mudou no disco. O rascunho foi mantido; resolva o conflito antes de salvar.");
        auto* previous=m_active_document;
        auto* previous_window=m_document_window;
        auto* previous_body=m_document_body;
        auto* previous_status=m_document_status;
        m_active_document=&doc; m_document_window=doc.window; m_document_body=doc.body; m_document_status=doc.status;
        save_active_document();
        const bool saved=doc.original==doc.buffer;
        m_active_document=previous; m_document_window=previous_window; m_document_body=previous_body; m_document_status=previous_status;
        if(!saved) throw std::runtime_error("Não foi possível salvar. Alterações mantidas no documento.");
    }

    bool has_document_edits(const std::filesystem::path& path) {
        update_document_editor();
        const auto found = m_documents.find(path);
        return found != m_documents.end() && found->second.buffer != found->second.original;
    }

    void request_new_script(const std::filesystem::path& directory,
        std::function<void(const std::filesystem::path&)> created = {}) {
        if (m_can_modify_files && !m_can_modify_files())
            throw std::runtime_error("Pare a execução para criar scripts.");
        const auto folder=std::filesystem::canonical(directory);
        if(!std::filesystem::is_directory(folder) || !path_inside(folder,std::filesystem::canonical(m_project_root)))
            throw std::runtime_error("Escolha uma pasta dentro do projeto.");
        show_new_script_dialog(folder,std::move(created));
    }
    void request_delete_script(const std::filesystem::path& requested,
        std::function<void()> removed = {}) {
        const auto path=asset_files::editable_file(requested,m_project_root);
        if(!is_lua_script(path)) throw std::runtime_error("Escolha um script Lua.");
        confirm_file_delete(path,std::move(removed));
    }

    void refresh_files() { m_refresh_requested = true; }

    void reload_clean_document(const std::filesystem::path& path) {
        const auto found = m_documents.find(path);
        if (found == m_documents.end() || has_document_edits(path)) return;
        auto& doc = found->second;
        doc.original = project_files::read(path);
        doc.buffer = doc.original;
        if (doc.editor) doc.editor->set_buffer(doc.buffer);
    }

    void delete_file(const std::filesystem::path& file) {
        if (m_can_modify_files && !m_can_modify_files())
            throw std::runtime_error("Pare a execução antes de excluir arquivos.");
        if (is_scene_file(file) && m_check_scene_delete)
            m_check_scene_delete(file);
        update_document_editor();
        const auto source = asset_files::editable_file(file, m_project_root);
        for (const auto& [path, doc] : m_documents) {
            if (path == source || !asset_files::reference_document(path)) continue;
            (void)asset_files::rewrite_reference_document(doc.buffer, path, m_project_root, source, {});
        }
        asset_files::erase(file, m_project_root);
        for (auto& [path, doc] : m_documents) {
            if (path == source || !asset_files::reference_document(path)) continue;
            doc.original = asset_files::rewrite_reference_document(doc.original, path,
                m_project_root, source, {});
            doc.buffer = asset_files::rewrite_reference_document(doc.buffer, path,
                m_project_root, source, {});
            if (doc.editor) doc.editor->set_buffer(doc.buffer);
        }
        if (m_on_file_removed) m_on_file_removed(source);
        if (auto found = m_documents.find(file); found != m_documents.end()) {
            auto& doc = found->second;
            if (m_active_document == &doc) m_active_document = nullptr;
            if (m_document_window == doc.window) {
                m_document_window = nullptr;
                m_document_body = nullptr;
                m_document_status = nullptr;
            }
            if (doc.window && m_dock) m_dock->remove_window(doc.window);
            m_documents.erase(found);
            m_active_content.clear();
        }
        if (m_main_scene == file) m_main_scene.clear();
        if (is_material_file(file) && m_on_file_selected) m_on_file_selected({});
        if (m_selected_file == file) m_selected_file.clear();
        refresh_files();
    }

    std::filesystem::path move_file(const std::filesystem::path& requested, const std::filesystem::path& directory) {
        if (m_can_modify_files && !m_can_modify_files())
            throw std::runtime_error("Pare a execução antes de mover arquivos.");
        update_document_editor();
        const auto source = asset_files::editable_file(requested, m_project_root);
        const auto target = std::filesystem::canonical(directory) / source.filename();
        return relocate_file(source, target, "movido");
    }

    std::filesystem::path rename_file(const std::filesystem::path& requested, const std::string& filename) {
        if (m_can_modify_files && !m_can_modify_files())
            throw std::runtime_error("Pare a execução antes de renomear arquivos.");
        update_document_editor();
        const auto source = asset_files::editable_file(requested, m_project_root);
        const std::filesystem::path name(filename);
        if (filename.empty() || name.has_parent_path() || name.filename() != name ||
            filename == "." || filename == ".." || filename.find_first_of("/\\") != std::string::npos)
            throw std::runtime_error("Informe apenas um nome de arquivo válido.");
        const auto target = source.parent_path() / filename;
        return relocate_file(source, target, "renomeado");
    }

private:
    std::filesystem::path relocate_file(const std::filesystem::path& source,
        const std::filesystem::path& target, const char* action) {
        if (source == target) return source;
        if (m_documents.contains(target))
            throw std::runtime_error("Feche o documento aberto no caminho de destino antes de mover o arquivo.");
        // Validate dirty scene documents before touching the filesystem.
        for (const auto& [path, doc] : m_documents) {
            if (!asset_files::reference_document(path)) continue;
            (void)asset_files::rewrite_reference_document(doc.original, path,
                m_project_root, source, target);
            (void)asset_files::rewrite_reference_document(doc.buffer, path,
                m_project_root, source, target);
        }
        const auto moved = asset_files::move_to(source, target, m_project_root, supports_model(source));
        for (auto& [path, doc] : m_documents) {
            if (!asset_files::reference_document(path)) continue;
            doc.original = asset_files::rewrite_reference_document(doc.original, path,
                m_project_root, source, moved);
            doc.buffer = asset_files::rewrite_reference_document(doc.buffer, path,
                m_project_root, source, moved);
            if (doc.editor) doc.editor->set_buffer(doc.buffer);
        }
        if (auto node = m_documents.extract(source); !node.empty()) {
            auto* document = &node.mapped();
            document->path = moved;
            node.key() = moved;
            m_documents.insert(std::move(node));
        }
        if (m_main_scene == source) m_main_scene = moved;
        if (m_on_file_moved) m_on_file_moved(source, moved);
        m_current_directory = moved.parent_path();
        m_expanded_directories.insert(m_current_directory);
        m_selected_file = moved;
        m_asset_status = "Arquivo " + std::string(action) + ": " +
            moved.lexically_relative(m_project_root).generic_string();
        update_document_editor();
        request_refresh();
        return moved;
    }

public:
    std::optional<std::filesystem::path> folder_at(const bgui::vec2i& position) const {
        if (viewport_input_blocked_by_modal()) return std::nullopt;
        for (const auto& [bounds, directory] : m_folder_targets) {
            bool visible = true;
            for (auto* element = bounds; element; element = element->get_parent()) {
                if (!element->is_enabled()) { visible = false; break; }
                if (auto* layout = element->as_layout(); layout && layout->clips_children()) {
                    const auto clip = layout->get_children_clip_rect();
                    if (position.x < clip.x || position.x >= clip.x + clip.z ||
                        position.y < clip.y || position.y >= clip.y + clip.w) { visible = false; break; }
                }
            }
            const auto rect = bounds->processed_rect();
            if (visible && position.x >= rect.x && position.x < rect.x + rect.z &&
                position.y >= rect.y && position.y < rect.y + rect.w) return directory;
        }
        return std::nullopt;
    }

    explicit files_view(
        std::filesystem::path project_file,
        drop_callback on_drop = {},
        const files_view_filter filter = files_view_filter::all_files,
        std::function<void(const std::filesystem::path&)> on_model_selected = {}
    )
        : m_project_root(resolve_project_root(std::move(project_file))),
          m_on_drop(std::move(on_drop)),
          m_filter(filter),
          m_on_model_selected(std::move(on_model_selected)),
          m_current_directory(m_project_root) {
        m_expanded_directories.insert(m_project_root);
        load_main_scene();
    }

    ~files_view() override {
        if (m_delete_modal) bgui::get_layout().remove(m_delete_modal);
        if (m_new_asset_modal) bgui::get_layout().remove(m_new_asset_modal);
    }

    files_view(const files_view&) = delete;
    files_view& operator=(const files_view&) = delete;

    void build(bgui::dock& parent) override {
        if (m_root)
            return;

        auto& window = parent.add_window(
            m_filter == files_view_filter::models_only
                ? tr("Arquivos 3D")
                : tr("Arquivos"),
            bgui::dock_area::bottom,
            0.3f
        );
        auto& browser = bgui::panel_content(window).add<frame_layout>(bgui::orientation::horizontal);
        browser.after_update = [this]() { update(); };
        m_root = &browser;
        m_root->style.layout.require_mode(
            bgui::mode::match_parent,
            bgui::mode::match_parent
        );
        m_root->style.layout.padding = bgui::vec4i{0};
        m_root->add_class("editor-panel");
        m_dock = &parent;

        m_folder_sidebar = &m_root->add<bgui::linear>(
            bgui::orientation::vertical
        );
        m_folder_sidebar->style.layout.require_mode(
            bgui::mode::percent,
            bgui::mode::match_parent
        );
        m_folder_sidebar->style.layout.require_width(
            bgui::mode::percent,
            29.f
        );
        m_folder_sidebar->add_class("entities-list");
        m_folder_sidebar->set_scrollable(true);

        auto& file_surface = m_root->add<context_action_surface>(
            bgui::orientation::vertical
        );
        m_file_area = &file_surface;
        m_file_area->add_class("file-area");
        file_surface.receives_input(true);

        if (m_filter == files_view_filter::all_files)
            file_surface.context_options = [this] { return file_actions(); };
        m_file_area->style.layout.require_mode(
            bgui::mode::stretch,
            bgui::mode::match_parent
        );
        m_file_area->style.layout.padding = bgui::vec4i{8, 6, 8, 6};
        m_file_area->set_scrollable(true);

        m_refresh_requested = true;
        refresh_if_needed();
    }

    void update() override {
        update_document_editor();
        if (m_asset_search_input &&
            m_asset_search_input->get_buffer() != m_asset_search) {
            m_asset_search = m_asset_search_input->get_buffer();
            apply_asset_filters();
        }
        const auto now = std::chrono::steady_clock::now();
        if (!m_material_thumbnails.empty() && now >= m_next_material_check) {
            m_next_material_check = now + std::chrono::milliseconds(500);
            if (std::any_of(m_material_thumbnails.begin(), m_material_thumbnails.end(), [](const auto& entry) {
                return entry.second.modified != material_modified(entry.first);
            })) m_refresh_requested = true;
        }
        refresh_if_needed();
    }

    void material_file_changed(const std::filesystem::path& path) {
        if (m_material_thumbnails.erase(path)) m_refresh_requested = true;
    }

    void set_file_selection_callback(std::function<void(const std::filesystem::path&)> callback) {
        m_on_file_selected = std::move(callback);
    }

    void set_project_file(const std::filesystem::path& project_file) {
        if (m_delete_modal) { bgui::get_layout().remove(m_delete_modal); m_delete_modal = nullptr; }
        if (m_new_asset_modal) { bgui::get_layout().remove(m_new_asset_modal); m_new_asset_modal = nullptr; }
        for (auto& [path, doc] : m_documents)
            if (doc.window && m_dock) m_dock->remove_window(doc.window);
        m_documents.clear();
        m_lua_index.clear();
        m_legacy_material_drafts.clear();
        m_active_document = nullptr;
        m_document_window = nullptr;
        m_document_body = nullptr;
        m_document_status = nullptr;
        m_active_content.clear();
        m_model_importer.close();
        m_thumbnail_directory.clear();
        m_thumbnails.clear();
        m_material_thumbnails.clear();
        m_project_root = resolve_project_root(project_file);
        m_current_directory = m_project_root;
        m_selected_file.clear();
        m_asset_search.clear();
        m_asset_type = asset_type_filter::all;
        m_main_scene.clear();
        m_expanded_directories.clear();
        m_expanded_directories.insert(m_project_root);
        load_main_scene();
        request_refresh();
    }

    // Documents must exist before BGUI restores their docking and active tabs.
    bool save_session(const std::filesystem::path& path) {
        update_document_editor();
        std::ostringstream data;
        data << "bengine-session-1\n" << bgui::get_global_scale() << '\n' << std::quoted(m_current_directory.string()) << '\n'
             << std::quoted(m_active_document ? m_active_document->path.string() : "") << '\n';
        for (const auto& [file, doc] : m_documents) {
            const bool dirty = doc.buffer != doc.original;
            if (!doc.window && !doc.visual && !dirty) continue;
            data << std::quoted(file.string()) << ' ' << dirty << ' '
                 << std::quoted(dirty ? doc.buffer : "") << '\n';
        }
        for (const auto& [file, draft] : m_legacy_material_drafts)
            data << std::quoted(file) << " 1 " << std::quoted(draft) << '\n';
        try {
            project_files::stage({path, data.str()});
            project_files::replace(path);
            return true;
        } catch (const std::exception&) {
            return false;
        }
    }

    void restore_session(const std::filesystem::path& path) {
        std::ifstream input(path, std::ios::binary);
        std::string header, directory, active;
        float scale = 1.f;
        if (!std::getline(input, header) || header != "bengine-session-1" ||
            !(input >> scale >> std::quoted(directory) >> std::quoted(active)) ||
            !std::isfinite(scale) || scale < .5f || scale > 2.f) return;
        struct entry { std::string file; bool dirty; std::string buffer; };
        std::vector<entry> entries;
        while (input >> std::ws && input.peek() != std::char_traits<char>::eof()) {
            entry value;
            if (!(input >> std::quoted(value.file) >> value.dirty >> std::quoted(value.buffer))) return;
            entries.push_back(std::move(value));
        }
        bgui::set_global_scale(scale);
        std::error_code error;
        if (std::filesystem::is_directory(directory, error)) m_current_directory = directory;
        m_legacy_material_drafts.clear();
        for (auto& value : entries) {
            if (is_material_file(value.file)) {
                if (value.dirty) m_legacy_material_drafts.emplace(std::move(value.file), std::move(value.buffer));
                continue;
            }
            if (!std::filesystem::is_regular_file(value.file, error)) continue;
            open_document(value.file);
            auto found = m_documents.find(value.file);
            if (found != m_documents.end() && value.dirty && found->second.editor) {
                found->second.buffer = value.buffer;
                found->second.editor->set_buffer(value.buffer);
                found->second.window->set_title(found->second.path.filename().string() + "*");
            }
        }
        if (!m_legacy_material_drafts.empty())
            m_asset_status = "Rascunhos de materiais do editor de texto foram preservados no arquivo da sessão.";
        if (auto found = m_documents.find(active); found != m_documents.end() && found->second.window)
            activate_document(active);
        request_refresh();
    }

    void set_asset_status(std::string message) {
        m_asset_status = std::move(message);
        request_refresh();
    }

private:
    bool m_line_wrap{false};
    class frame_layout final : public bgui::linear {
    public:
        using bgui::linear::linear;
        std::function<void()> after_update;
        void on_update() override {
            bgui::linear::on_update();
            if (after_update) after_update();
        }
    };

    class file_button final : public context_action_button {
    public:
        file_button(
            const std::string& label,
            std::function<void()> on_click,
            std::function<void(const bgui::vec2i&)> on_drop
        )
            : context_action_button(label, .30f, on_click),
              m_on_drop(std::move(on_drop)) {}

        std::filesystem::path asset_path;

        void stack_contents() { m_orientation = bgui::orientation::vertical; }

        void on_pressed() override {
            asset_drag_active = false;
            asset_drag_path.clear();
            m_dragged = false;
            m_drag_distance = 0;
            bgui::button::on_pressed();
        }

        void set_drag(const bgui::vec2i& delta) override {
            bgui::button::set_drag(delta);
            if (!m_on_drop)
                return;
            m_drag_distance += std::abs(delta.x) + std::abs(delta.y);
            if (m_drag_distance >= 5) {
                m_dragged = true;
                asset_drag_active = true;
                asset_drag_path = asset_path;
            }
        }

        void on_released() override {
            asset_drag_active = false;
            if (!m_dragged) {
                bgui::button::on_released();
                return;
            }

            bgui::element::on_released();
            if (m_on_drop)
                m_on_drop(bgui::get_mouse_position());
        }

    private:
        std::function<void(const bgui::vec2i&)> m_on_drop;
        int m_drag_distance{0};
        bool m_dragged{false};
    };

    std::filesystem::path m_project_root;
    drop_callback m_on_drop;
    files_view_filter m_filter{files_view_filter::all_files};
    std::function<void(const std::filesystem::path&)> m_on_model_selected;
    std::function<void(const std::filesystem::path&)> m_on_file_selected;
    file_moved_callback m_on_file_moved;
    file_removed_callback m_on_file_removed;
    std::function<bool()> m_can_modify_files;
    std::function<void(const std::filesystem::path&)> m_open_scene;
    std::function<void(const std::filesystem::path&)> m_check_scene_delete;
    bgui::modal* m_delete_modal{nullptr};
    bgui::modal* m_new_asset_modal{nullptr};
    bool m_import_another_copy{false};
    model_import_dialog m_model_importer;
    std::function<void(const std::filesystem::path&, const std::filesystem::path&)> m_on_model_imported;
    std::vector<std::pair<bgui::element*, std::filesystem::path>> m_folder_targets;
    std::string m_asset_status;
    std::string m_new_script_name{"NewScript.lua"};
    std::string m_new_function_name{"NewFunction.bfunc"};
    std::filesystem::path m_current_directory;
    std::filesystem::path m_selected_file;
    std::string m_asset_search;
    asset_type_filter m_asset_type{asset_type_filter::all};
    bgui::inputbox* m_asset_search_input{};
    bgui::combo_box* m_asset_type_picker{};
    bgui::grid* m_preview_grid{};
    std::vector<std::pair<file_button*, std::filesystem::path>> m_asset_items;
    std::filesystem::path m_thumbnail_directory;
    std::map<std::filesystem::path, bgui::texture> m_thumbnails;
    struct material_thumbnail {
        std::filesystem::file_time_type modified;
        bgui::texture image;
    };
    std::map<std::filesystem::path, material_thumbnail> m_material_thumbnails;
    std::chrono::steady_clock::time_point m_next_material_check{};
    material_thumbnail_renderer m_material_renderer;
    std::filesystem::path m_main_scene;
    std::unordered_set<std::filesystem::path> m_expanded_directories;
    bgui::linear* m_root{nullptr};
    bgui::linear* m_folder_sidebar{nullptr};
    bgui::linear* m_file_area{nullptr};
    bgui::dock* m_dock{nullptr};
    bgui::window* m_document_window{nullptr};
    bgui::linear* m_document_body{nullptr};
    bgui::text* m_document_status{nullptr};
    struct document {
        std::filesystem::path path;
        std::string original;
        std::string buffer;
        bgui::window* window{nullptr};
        bgui::linear* body{nullptr};
        bgui::text* status{nullptr};
        bool opened{false};
        bool visual{false};
        bgui::inputbox* editor{nullptr};
        bgui::element* rendered{nullptr};
        bool image{false};
    };
    // Older sessions may contain unsaved JSON from before the material inspector.
    std::map<std::string, std::string> m_legacy_material_drafts;
    std::map<std::filesystem::path, document> m_documents;
    document* m_active_document{nullptr};
    std::vector<bgui::element*> m_active_content;
    bool m_refresh_requested{false};
    bool m_save_shortcut_down{false};

    static std::string lower_extension(const std::filesystem::path& path) {
        auto extension = path.extension().string();
        std::transform(extension.begin(), extension.end(), extension.begin(),
            [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
        return extension;
    }

    static bool is_image_file(const std::filesystem::path& path) {
        const auto ext = lower_extension(path);
#ifdef _WIN32
        return ext == ".png" || ext == ".jpg" || ext == ".jpeg" ||
               ext == ".bmp" || ext == ".gif" || ext == ".tif" || ext == ".tiff";
#else
        return ext == ".png" || ext == ".jpg" || ext == ".jpeg";
#endif
    }

    static bool is_markdown_file(const std::filesystem::path& path) {
        const auto ext = lower_extension(path);
        return ext == ".md" || ext == ".markdown";
    }

    void ensure_document_window() {
        if (m_document_window || !m_dock)
            return;
        m_document_window = &m_dock->add_window("Editor", bgui::dock_area::center, 0.3f);
        m_document_window->set_tabbed(true);
        auto& root = bgui::panel_content(*m_document_window).add<frame_layout>(bgui::orientation::vertical);
        root.after_update = [this]() { update_document_editor(); };
        root.style.layout.require_mode(bgui::mode::match_parent, bgui::mode::match_parent);
        root.style.layout.padding = bgui::vec4i{0};
        m_document_window->get_context().style.layout.padding = bgui::vec4i{0};
        m_document_body = &root.add<bgui::linear>(bgui::orientation::vertical);
        m_document_body->style.layout.require_mode(bgui::mode::match_parent, bgui::mode::stretch);
        m_document_body->style.layout.padding = bgui::vec4i{0};
        m_document_body->set_scrollable(true);
        auto& status_row = root.add<bgui::linear>(bgui::orientation::horizontal);
        status_row.style.layout.require_mode(
            bgui::mode::match_parent,
            bgui::mode::wrap_content
        );
        status_row.style.layout.padding = bgui::vec4i{6, 2, 6, 2};
        m_document_status = &status_row.add<bgui::text>("", .30f);
        m_document_status->add_class("document-status-success");
        m_document_status->style.layout.require_mode(
            bgui::mode::stretch,
            bgui::mode::wrap_content
        );
        m_document_status->style.layout.align = bgui::vec<2, bgui::alignment>{
            bgui::alignment::end,
            bgui::alignment::center
        };

    }

    void open_document(const std::filesystem::path& path) {
        if (is_model_file(path) || is_material_file(path)) return;
        if (!m_dock) return;
        auto found = m_documents.find(path);
        if (found == m_documents.end()) {
            document doc;
            doc.path = path;
            doc.image = is_image_file(path);
            if (!doc.image) {
                std::ifstream input(path, std::ios::binary);
                if (!input) return;
                doc.original.assign(std::istreambuf_iterator<char>(input), {});
                if (doc.original.find('\0') != std::string::npos) return;
                doc.buffer = doc.original;
            }
            auto [it, inserted] = m_documents.emplace(path, std::move(doc));
            found = it;
        }
        if (!found->second.window) {
            auto& item = found->second;
            m_document_window = nullptr;
            ensure_document_window();
            item.window = m_document_window;
            item.body = m_document_body;
            item.status = m_document_status;
            item.window->set_title(path.filename().string());
            for (const auto& [key, doc] : m_documents) {
                if (doc.window && doc.window != item.window) {
                    m_dock->merge_window_as_tab(*doc.window, *item.window);
                    break;
                }
            }
        }
        activate_document(path);
    }

    /**
     * @brief Activates a document by its path.
     * @param path The path of the document to activate.
     */
    void activate_document(const std::filesystem::path& path) {
        const auto found = m_documents.find(path);
        if (found == m_documents.end()) return;
        if (m_active_document && m_active_document->editor)
            m_active_document->buffer = m_active_document->editor->get_buffer();
        m_active_document = &found->second;
        auto& doc = *m_active_document;
        m_document_window = doc.window;
        m_document_body = doc.body;
        m_document_status = doc.status;
        m_dock->focus_window(doc.window);
        if (doc.opened) return;
        doc.opened = true;
        set_document_status("", false);
        if (doc.image) {
            try {
                auto& image = m_document_body->add<bgui::image>(
                    bgui::asset_manager::get_instance().load_texture(
                        std::filesystem::absolute(doc.path).string()));
                image.set_size_mode(bgui::mode::match_parent, bgui::mode::match_parent);
                image.add_class("file-document-image");
                image.style.layout.align = bgui::vec<2, bgui::alignment>{bgui::alignment::center, bgui::alignment::center};
                m_active_content.push_back(&image);
            } catch (const std::exception& error) {
                auto& message = m_document_body->add<bgui::text>(
                    "Não foi possível abrir a imagem: " + std::string(error.what()), .30f);
                m_active_content.push_back(&message);
            }
        } else if (is_markdown_file(doc.path)) {
            render_markdown(doc);
        } else {
            if (lower_extension(doc.path) == ".lua" || lower_extension(doc.path) == ".bfunc")
                doc.editor = &m_document_body->add<lua_inputbox>(doc.buffer,
                    [](const std::string& text) { return tr(text); },
                    [this, path = doc.path] { return project_symbols(path); });
            else
                doc.editor = &m_document_body->add<document_inputbox>(
                    doc.buffer, "", .30f, nullptr, bgui::input_mode::multiline);
            doc.editor->style.layout.require_mode(bgui::mode::match_parent, bgui::mode::match_parent);
            doc.editor->style.layout.padding = bgui::vec4i{0};
            doc.editor->get_label().style.layout.margin = bgui::vec4i{0};
            doc.editor->set_wrap(m_line_wrap);
            doc.editor->set_editor_guides_enabled(false);
            doc.editor->set_line_numbers_enabled(true);
            doc.editor->set_scrollable(true);
            auto rules = highlight_rules(doc.path);
            doc.editor->set_delimiter_highlight_enabled(static_cast<bool>(rules));
            doc.editor->set_highlight_rules(std::move(rules));
            m_active_content.push_back(doc.editor);
        }
        m_document_window->set_title(doc.path.filename().string() +
            (doc.buffer != doc.original ? "*" : ""));
    }

    static std::shared_ptr<const std::vector<bgui::syntax_highlight_rule>>
    highlight_rules(const std::filesystem::path& path) {
        using rule = bgui::syntax_highlight_rule;
        const auto ext = lower_extension(path);
        static constexpr std::string_view code_extensions[]{
            ".lua", ".bfunc", ".json", ".py", ".sh", ".ps1", ".yaml", ".yml",
            ".c", ".h", ".cc", ".cpp", ".cxx", ".hh", ".hpp", ".hxx",
            ".glsl", ".vert", ".frag", ".geom", ".comp", ".js", ".ts",
            ".cmake", ".toml"
        };
        if (std::ranges::find(code_extensions, ext) == std::end(code_extensions) &&
            path.filename() != "CMakeLists.txt")
            return {};

        std::vector<rule> rules;
        auto add = [&rules](const std::string& pattern, bgui::vec4 color) {
            rules.push_back({pattern, std::regex(pattern), color});
        };
        add("\\\"([^\\\"\\\\]|\\\\.)*\\\"|'([^'\\\\]|\\\\.)*'", {0.82f, 0.62f, 0.40f, 1.f});
        if (ext == ".json") {
            add("\\b(true|false|null)\\b", {0.72f, 0.53f, 0.88f, 1.f});
            add("-?[0-9]+(\\.[0-9]+)?", {0.55f, 0.72f, 0.91f, 1.f});
            add("//[^\\n]*", {0.38f, 0.68f, 0.42f, 1.f});
        } else if (ext == ".lua" || ext == ".bfunc") {
            add("--[^\\n]*", {0.38f, 0.68f, 0.42f, 1.f});
            add("\\b(and|break|do|else|elseif|end|false|for|function|if|in|local|nil|not|or|repeat|return|then|true|until|while)\\b", {0.58f, 0.68f, 0.95f, 1.f});
        } else if (ext == ".py" || ext == ".sh" || ext == ".ps1" || ext == ".yaml" || ext == ".yml") {
            add("#[^\\n]*", {0.38f, 0.68f, 0.42f, 1.f});
            add("\\b(and|as|assert|async|await|break|class|def|elif|else|except|False|for|from|if|import|in|is|lambda|None|not|or|pass|raise|return|True|try|while|with|yield)\\b", {0.58f, 0.68f, 0.95f, 1.f});
        } else {
            add("//[^\\n]*|/\\*[\\s\\S]*?\\*/", {0.38f, 0.68f, 0.42f, 1.f});
            add("\\b(if|else|for|while|return|class|struct|namespace|const|static|void|int|float|bool|local|function|then|end|require|include)\\b", {0.58f, 0.68f, 0.95f, 1.f});
        }
        return std::make_shared<const std::vector<rule>>(std::move(rules));
    }

    lua_symbols project_symbols(const std::filesystem::path& current) {
        lua_symbols result;
        std::error_code error;
        const auto options = std::filesystem::directory_options::skip_permission_denied;
        for (std::filesystem::recursive_directory_iterator it(m_project_root, options, error), end;
             !error && it != end; it.increment(error)) {
            const auto& path = it->path();
            if (path.filename().string().starts_with(".")) {
                it.disable_recursion_pending();
                continue;
            }
            const auto extension = lower_extension(path);
            if (path == current || (extension != ".lua" && extension != ".bfunc") ||
                !it->is_regular_file(error)) continue;
            const auto doc = m_documents.find(path);
            const auto stamp = it->last_write_time(error);
            if (error) break;
            auto& cached = m_lua_index[path];
            if (doc != m_documents.end()) {
                const auto& buffer = doc->second.editor ? doc->second.editor->get_buffer() : doc->second.buffer;
                if (!cached.from_buffer || cached.buffer != buffer) {
                    cached.buffer = buffer;
                    cached.symbols = global_symbols(buffer);
                    cached.from_buffer = true;
                }
            } else if (!cached.ready || cached.from_buffer || cached.stamp != stamp) {
                std::ifstream input(path);
                const std::string source{std::istreambuf_iterator<char>(input), {}};
                cached.symbols = global_symbols(source);
                cached.from_buffer = false;
            }
            cached.ready = true;
            cached.stamp = stamp;
            result.insert(cached.symbols.begin(), cached.symbols.end());
        }
        return result;
    }

    struct indexed_script {
        bool ready{}, from_buffer{};
        std::filesystem::file_time_type stamp;
        std::string buffer;
        lua_symbols symbols;
    };
    std::map<std::filesystem::path, indexed_script> m_lua_index;

    static lua_symbols global_symbols(const std::string& source) {
        return declared_lua_symbols(source, mask_lua(source, source.size()).code, source.size(), true);
    }

    void render_markdown(document& doc) {
        m_active_content = editor::ui::render_markdown(*m_document_body, doc.buffer,
            {doc.path.parent_path(), [this](const auto& path) {
                std::error_code error;
                if (std::filesystem::is_regular_file(path, error)) open_document(path);
            }});
    }

    void update_document_editor() {
        for (auto& [path, doc] : m_documents) {
            bool attached = false;
            if (m_dock)
                for (const auto& [layer, children] : m_dock->get_elements())
                    for (const auto& child : children)
                        attached |= child.get() == doc.window;
            if (!attached) {
                doc.window = nullptr;
                doc.body = nullptr;
                doc.status = nullptr;
                doc.editor = nullptr;
                doc.opened = false;
                if (m_active_document == &doc) {
                    m_active_document = nullptr;
                    m_document_window = nullptr;
                    m_document_body = nullptr;
                    m_document_status = nullptr;
                }
                continue;
            }
            if (doc.editor) {
                doc.buffer = doc.editor->get_buffer();
                if (doc.editor->is_focused() && doc.window->is_enabled()) {
                    m_active_document = &doc;
                    m_document_window = doc.window;
                    m_document_body = doc.body;
                    m_document_status = doc.status;
                }
            }
            if (doc.window)
                doc.window->set_title(doc.path.filename().string() +
                    (doc.buffer != doc.original ? "*" : ""));
        }
        const bool control_down =
            bgui::get_pressed(bgui::input_key::left_control) ||
            bgui::get_pressed(bgui::input_key::right_control);
        const bool save_down = control_down && bgui::get_pressed(bgui::input_key::s);
        const bool should_save = save_down && !m_save_shortcut_down && m_active_document &&
            m_active_document->editor && m_active_document->editor->is_focused();
        m_save_shortcut_down = save_down;
        if (should_save) save_active_document();

        if (!m_active_document) return;
        if (m_active_document->editor)
            m_active_document->buffer = m_active_document->editor->get_buffer();
        const bool dirty = m_active_document->buffer != m_active_document->original;
        if (m_document_window)
            m_document_window->set_title(m_active_document->path.filename().string() + (dirty ? "*" : ""));
    }

    void save_active_document() {
        if (!m_active_document || m_active_document->image ||
            is_markdown_file(m_active_document->path))
            return;
        if (m_active_document->editor)
            m_active_document->buffer = m_active_document->editor->get_buffer();

        const auto target = m_active_document->path;
        const auto nonce = std::chrono::steady_clock::now().time_since_epoch().count();
        const auto temporary = target.parent_path() /
            (target.filename().string() + ".tmp." + std::to_string(nonce));
        const auto backup = target.parent_path() /
            (target.filename().string() + ".bak." + std::to_string(nonce));
        std::ofstream output(temporary, std::ios::binary | std::ios::trunc);
        if (!output) {
            set_document_status("Falha ao criar arquivo temporário para salvar.", true);
            return;
        }
        output.write(m_active_document->buffer.data(),
            static_cast<std::streamsize>(m_active_document->buffer.size()));
        output.flush();
        if (!output) {
            output.close();
            remove_file(temporary);
            set_document_status("Falha ao gravar o arquivo; alterações mantidas no editor.", true);
            return;
        }
        output.close();
        if (output.fail()) {
            remove_file(temporary);
            set_document_status("Falha ao finalizar o arquivo; alterações mantidas no editor.", true);
            return;
        }

        std::error_code error;
        std::filesystem::rename(temporary, target, error);
        std::error_code exists_error;
        const bool target_exists = std::filesystem::exists(target, exists_error);
        if (error && target_exists && !exists_error) {
            // On platforms where rename cannot replace an existing file, keep a
            // recoverable copy while installing the new version.
            error.clear();
            std::filesystem::rename(target, backup, error);
            if (!error) {
                std::filesystem::rename(temporary, target, error);
                if (error) {
                    std::error_code restore_error;
                    std::filesystem::rename(backup, target, restore_error);
                    remove_file(temporary);
                    set_document_status(
                        restore_error
                            ? "Falha ao salvar e restaurar a cópia anterior: " + restore_error.message()
                            : "Falha ao salvar; a versão anterior foi restaurada.",
                        true
                    );
                    return;
                }
                remove_file(backup);
            }
        }
        if (error) {
            remove_file(temporary);
            set_document_status("Falha ao salvar: " + error.message(), true);
            return;
        }

        m_active_document->original = m_active_document->buffer;
        update_document_editor();
        set_document_status("", false);
    }

    void set_document_status(const std::string& message, bool is_error) {
        if (!m_document_status)
            return;
        m_document_status->get_parent()->set_enable(!message.empty());
        m_document_status->set_buffer(message);
        m_document_status->remove_class(is_error
            ? "document-status-success"
            : "document-status-error");
        m_document_status->add_class(is_error
            ? "document-status-error"
            : "document-status-success");
    }

    static void remove_file(const std::filesystem::path& path) {
        std::error_code ignored;
        std::filesystem::remove(path, ignored);
    }

    void show_rename_dialog(const std::filesystem::path& file) {
        if (m_new_asset_modal) return;
        auto& modal = bgui::get_layout().add<bgui::modal, bgui::layer::overlay>();
        m_new_asset_modal = &modal;
        modal.add<bgui::text>(tr("Novo nome do arquivo"), .30f);
        auto& filename = panel::add_input(modal.content(), file.filename().string(), "Arquivo", .30f);
        filename.add_class("rename-file-name");
        modal.set_confirmation_text(tr("Renomear"));
        modal.set_on_confirm([this, input = &filename, file]() {
            m_new_asset_modal = nullptr;
            try {
                rename_file(file, input->get_buffer());
            } catch (const std::exception& error) {
                set_asset_status(error.what());
            }
        });
        modal.add<bgui::button>(tr("Cancelar"), .30f, [this, surface = &modal]() {
            if (m_new_asset_modal == surface) m_new_asset_modal = nullptr;
            bgui::add_function([surface]() { bgui::get_layout().remove(surface); });
        });
    }

    static std::filesystem::path resolve_project_root(
        std::filesystem::path project_file
    ) {
        std::error_code error;
        auto absolute_path = std::filesystem::absolute(project_file, error);
        if (error) {
            std::cerr << "[editor] Could not resolve project path: "
                      << error.message() << '\n';
            absolute_path = std::filesystem::current_path();
        }

        if (std::filesystem::is_directory(absolute_path, error) && !error)
            return std::filesystem::weakly_canonical(absolute_path);

        const auto parent = absolute_path.parent_path();
        return std::filesystem::weakly_canonical(
            parent.empty() ? std::filesystem::current_path() : parent);
    }

    static bool is_scene_file(const std::filesystem::path& path) {
        return scene_files::is_scene(path);
    }

    static bool is_project_file(const std::filesystem::path& path) {
        auto extension = path.extension().string();
        std::transform(
            extension.begin(),
            extension.end(),
            extension.begin(),
            [](const unsigned char character) {
                return static_cast<char>(std::tolower(character));
            }
        );
        return extension == ".bengine";
    }

    static bool is_lua_file(const std::filesystem::path& path) {
        auto extension = path.extension().string();
        std::transform(
            extension.begin(),
            extension.end(),
            extension.begin(),
            [](const unsigned char character) {
                return static_cast<char>(std::tolower(character));
            }
        );
        return extension == ".lua" || extension == ".bfunc";
    }

    static std::string_view file_icon(const std::filesystem::path& path) {
        if (is_project_file(path))
            return "home";
        if (is_scene_file(path))
            return "cube";
        if (is_lua_file(path))
            return "code";
        return "file";
    }

    static bool is_model_file(const std::filesystem::path& path) {
        return commons::supports_model_import(path);
    }

    static bool matches_asset_type(
        const std::filesystem::path& path,
        const asset_type_filter filter
    ) {
        if (filter == asset_type_filter::all)
            return true;
        if (filter == asset_type_filter::images) return is_image_file(path);
        if (filter == asset_type_filter::models) return is_model_file(path);
        if (filter == asset_type_filter::materials) return is_material_file(path);
        if (filter == asset_type_filter::scenes) return is_scene_file(path);
        if (filter == asset_type_filter::scripts) return is_lua_file(path);

        const auto extension = lower_extension(path);
        const bool shader = extension == ".glsl" || extension == ".vert" ||
            extension == ".frag" || extension == ".geom" || extension == ".comp";
        const bool audio = extension == ".wav" || extension == ".ogg" ||
            extension == ".mp3" || extension == ".flac" || extension == ".opus";
        if (filter == asset_type_filter::shaders) return shader;
        if (filter == asset_type_filter::audio) return audio;
        return !is_image_file(path) && !is_model_file(path) &&
            !is_material_file(path) && !is_scene_file(path) && !is_lua_file(path) &&
            !shader && !audio;
    }

    void apply_asset_filters() {
        std::string query = m_asset_search;
        std::transform(query.begin(), query.end(), query.begin(),
            [](const unsigned char character) {
                return static_cast<char>(std::tolower(character));
            });
        std::size_t visible_previews{};
        for (const auto& [item, path] : m_asset_items) {
            std::string filename = path.filename().string();
            std::transform(filename.begin(), filename.end(), filename.begin(),
                [](const unsigned char character) {
                    return static_cast<char>(std::tolower(character));
                });
            const bool visible = matches_asset_type(path, m_asset_type) &&
                (query.empty() || filename.find(query) != std::string::npos);
            item->set_enable(visible);
            if (visible && (is_image_file(path) || is_material_file(path)))
                ++visible_previews;
        }
        if (m_preview_grid)
            m_preview_grid->set_enable(visible_previews != 0);
        if (m_file_area)
            m_file_area->mark_layout_dirty();
    }

    static void clear_layout(bgui::linear& layout) {
        for (auto& [layer, elements] : layout.get_elements()) {
            (void)layer;
            while (!elements.empty())
                layout.remove(elements.back().get());
        }
    }

    static void configure_label(bgui::text& label) {
        label.style.layout.require_mode(
            bgui::mode::match_parent,
            bgui::mode::wrap_content
        );
        label.style.layout.padding = bgui::vec4i{2, 4, 2, 4};
        label.receives_input(false);
    }

    void load_main_scene() {
        m_main_scene.clear();
        std::ifstream marker(m_project_root / ".bengine-main-scene");
        if (!marker)
            return;

        std::string relative_path;
        if (!std::getline(marker, relative_path))
            return;

        m_main_scene = (m_project_root / relative_path).lexically_normal();
    }

    void refresh_if_needed() {
        if (!m_root || !m_refresh_requested)
            return;

        m_refresh_requested = false;
        m_folder_targets.clear();
        m_asset_items.clear();
        m_asset_search_input = nullptr;
        m_asset_type_picker = nullptr;
        m_preview_grid = nullptr;
        clear_layout(*m_folder_sidebar);
        clear_layout(*m_file_area);
        if (m_filter == files_view_filter::all_files)
            m_folder_sidebar->add<bgui::button>(tr("Documentation"), .30f, [] {
                open_desktop_link("https://github.com/D4nielStone/cpp-bengine/tree/main/docs");
            });
        build_folder_tree(m_project_root, 0);
        build_file_list();
    }

    void request_refresh() {
        m_refresh_requested = true;
        refresh_if_needed();
    }

    std::string directory_label(const std::filesystem::path& directory) const {
        if (directory == m_project_root)
            return "Projeto";
        return directory.filename().string();
    }

    void build_folder_tree(
        const std::filesystem::path& directory,
        const std::size_t depth
    ) {
        std::size_t row_index{};
        build_folder_node(directory, *m_folder_sidebar, depth, row_index);
    }

    void build_folder_node(
        const std::filesystem::path& directory,
        bgui::linear& parent,
        const std::size_t depth,
        std::size_t& row_index
    ) {
        const bool expanded = m_expanded_directories.contains(directory);
        auto& node = parent.add<bgui::tree>(directory_label(directory), .32f, expanded);
        node.set_icon(directory == m_project_root ? "home" : "folder", 0.24f);
        node.children().style.layout.padding = bgui::vec4i{0};
        node.children().mark_style_dirty();
        node.disclosure().style.layout.margin =
            bgui::vec4i{static_cast<int>(depth) * 14, 0, 0, 0};
        node.disclosure().mark_style_dirty();
        node.header().add_class(
            row_index++ % 2 == 0
                ? "editor-hierarchy-row-even"
                : "editor-hierarchy-row-odd"
        );
        if (directory == m_current_directory)
            node.header().add_class("editor-hierarchy-row-selected");
        m_folder_targets.emplace_back(&node.header(), directory);
        node.header().set_function([this, directory]() {
            m_current_directory = directory;
            m_selected_file.clear();
            request_refresh();
        });
        node.disclosure().set_function([this, directory, node = &node]() {
            const bool expanded = !node->is_expanded();
            node->set_expanded(expanded);
            if (expanded) m_expanded_directories.insert(directory);
            else m_expanded_directories.erase(directory);
            m_refresh_requested = true;
        });
        std::error_code error;
        std::vector<std::filesystem::path> directories;
        bool has_directories = false;
        for (std::filesystem::directory_iterator it(directory, error), end;
             !error && it != end; it.increment(error)) {
            const auto filename = it->path().filename().string();
            if (filename.empty() || filename.front() == '.')
                continue;
            std::error_code type_error;
            if (it->is_symlink(type_error) || type_error)
                continue;
            type_error.clear();
            if (it->is_directory(type_error) && !type_error) {
                has_directories = true;
                if (!expanded)
                    break;
                directories.push_back(it->path());
            }
        }

        node.set_leaf(!has_directories);
        if (expanded) {
            std::sort(directories.begin(), directories.end());
            for (const auto& child : directories)
                build_folder_node(child, node.children(), depth + 1, row_index);
        }
    }

    bool m_list_view{false};

    void build_file_list() {
        const auto relative_directory =
            m_current_directory.lexically_relative(m_project_root);
        auto& header = m_file_area->add<bgui::linear>(bgui::orientation::horizontal);
        header.style.layout.require_mode(bgui::mode::match_parent, bgui::mode::wrap_content);
        auto& path_label = header.add<bgui::text>(
            relative_directory.empty() || relative_directory == "."
                ? "Projeto"
                : relative_directory.generic_string(),
            .32f
        );
        configure_label(path_label);
        path_label.add_class("editor-header");
        path_label.style.layout.require_mode(bgui::mode::stretch, bgui::mode::wrap_content);
        auto& view = header.add<bgui::button>(m_list_view ? "Grade" : "Lista", .30f, [this] {
            m_list_view = !m_list_view;
            request_refresh();
        });
        view.add_class("file-view-toggle");
        view.set_tooltip("Lista / Grade", "Alterna a apresentação dos arquivos sem mudar a pasta ou a seleção.");
        if (m_filter == files_view_filter::all_files) {
            auto& filters = m_file_area->add<bgui::linear>(bgui::orientation::horizontal);
            filters.add_class("file-filter-toolbar");
            filters.style.layout.require_mode(
                bgui::mode::match_parent, bgui::mode::wrap_content
            );
            m_asset_search_input = &panel::add_input(
                filters, m_asset_search, tr("Buscar assets..."), .32f
            );
            m_asset_search_input->add_class("file-asset-search");
            m_asset_search_input->style.layout.require_mode(bgui::mode::stretch, bgui::mode::pixel);
            m_asset_search_input->style.layout.require_height(bgui::mode::pixel, 28.f);
            m_asset_search_input->style.layout.padding = bgui::vec4i{5, 2, 5, 2};
            m_asset_search_input->set_tooltip(
                tr("Buscar assets"), tr("Filtra pelo nome dos arquivos nesta pasta.")
            );
            static const std::vector<std::string> type_options{
                "Todos os tipos", "Imagens", "Modelos 3D", "Materiais",
                "Cenas", "Scripts", "Shaders", "Áudio", "Outros"
            };
            m_asset_type_picker = &filters.add<bgui::combo_box>(
                type_options, .34f, static_cast<std::size_t>(m_asset_type)
            );
            m_asset_type_picker->add_class("file-asset-type-filter");
            m_asset_type_picker->style.layout.require_size(150.f, 28.f);
            m_asset_type_picker->style.layout.require_mode(
                bgui::mode::pixel, bgui::mode::pixel
            );
            m_asset_type_picker->set_tooltip(
                tr("Filtrar por tipo"), tr("Mostra apenas assets do tipo selecionado.")
            );
            m_asset_type_picker->set_on_change([this](const std::size_t index, const std::string&) {
                m_asset_type = static_cast<asset_type_filter>(index);
                apply_asset_filters();
            });
        }
        if (!m_asset_status.empty()) add_message(m_asset_status);

        std::error_code error;
        std::vector<std::filesystem::path> files, folders;
        for (std::filesystem::directory_iterator it(m_current_directory, error), end;
             !error && it != end; it.increment(error)) {
            const auto filename = it->path().filename().string();
            if (filename.empty() || filename.front() == '.')
                continue;
            std::error_code type_error;
            if (it->is_symlink(type_error) || type_error)
                continue;
            type_error.clear();
            if (it->is_regular_file(type_error) && !type_error) {
                if (m_filter == files_view_filter::all_files ||
                    is_model_file(it->path()))
                    files.push_back(it->path());
            } else if (!type_error && it->is_directory(type_error) && !type_error) {
                folders.push_back(it->path());
            }
        }

        if (error) {
            add_message("Não foi possível ler esta pasta: " + error.message());
            return;
        }

        bgui::layout& entries = m_list_view
            ? static_cast<bgui::layout&>(m_file_area->add<bgui::linear>(bgui::orientation::vertical))
            : static_cast<bgui::layout&>(m_file_area->add<bgui::grid>(bgui::vec2i{180, 40}, bgui::vec2i{6, 6}));
        entries.add_class("file-grid");
        entries.add_class("file-grid-surface-hidden");
        entries.receives_input(false);
        entries.style.layout.require_mode(bgui::mode::match_parent, bgui::mode::wrap_content);

        std::sort(folders.begin(), folders.end());
        for (const auto& directory : folders) {
            auto& item = entries.add<bgui::button>("", .30f, [this, directory]() {
                m_current_directory = directory;
                m_selected_file.clear();
                request_refresh();
            });
            item.add_class("file-folder-target");
            item.get_label().set_enable(false);
            item.add<bgui::icon>("folder", .27f).receives_input(false);
            auto& label = item.add<bgui::text>(directory.filename().string(), .32f);
            label.receives_input(false);
            label.set_wrap(false);
            label.style.layout.require_mode(bgui::mode::stretch, bgui::mode::wrap_content);
            item.style.layout.require_mode(bgui::mode::match_parent, bgui::mode::match_parent);
            if (m_list_view) item.style.layout.require_height(bgui::mode::pixel, 28.f);
            item.style.layout.padding = bgui::vec4i{5, 3, 5, 3};
            m_folder_targets.emplace_back(&item, directory);
        }
        std::sort(files.begin(), files.end());
        if (files.empty() && folders.empty()) {
            add_message("Esta pasta não contém arquivos.");
            return;
        }
        if (m_thumbnail_directory != m_current_directory) {
            m_thumbnail_directory = m_current_directory;
            m_thumbnails.clear();
            m_material_thumbnails.clear();
        }
        std::erase_if(m_material_thumbnails, [&files](const auto& entry) {
            return std::find(files.begin(), files.end(), entry.first) == files.end();
        });
        const auto has_thumbnail = [](const auto& file) {
            return is_image_file(file) || is_material_file(file);
        };
        bgui::grid* images = nullptr;
        if (!m_list_view && std::any_of(files.begin(), files.end(), has_thumbnail)) {
            images = &m_file_area->add<bgui::grid>(bgui::vec2i{112, 104}, bgui::vec2i{6, 6});
            m_preview_grid = images;
            images->add_class("file-image-grid");
            images->add_class("file-grid-surface-hidden");
            images->receives_input(false);
            images->style.layout.require_mode(bgui::mode::match_parent, bgui::mode::wrap_content);
        }
        for (const auto& file : files) {
            const bool is_material = is_material_file(file);
            const bool preview_tile = !m_list_view && has_thumbnail(file);
            const bool selected = file == m_selected_file;
            auto& item = (preview_tile ? static_cast<bgui::layout&>(*images) : entries).add<file_button>(
                "",
                [this, file]() { select_file(file); },
                [this, file](const bgui::vec2i& position) {
                    if (const auto directory = folder_at(position)) {
                        bgui::add_function([this, file, directory = *directory]() {
                            try { move_file(file, directory); }
                            catch (const std::exception& error) { set_asset_status(error.what()); }
                        });
                    } else if (m_on_drop && (is_model_file(file) || is_image_file(file) || is_lua_script(file) || is_material_file(file) || file.extension() == ".bobject")) {
                        m_on_drop(file, position);
                    }
                }
            );
            item.asset_path = file;
            item.add_class("file-item");
            item.add_class(selected ? "file-item-selected" : "file-item-unselected");
            item.set_tooltip(file.filename().string(), file.lexically_relative(m_project_root).generic_string());
            item.context_options = [this, file]() {
                context_actions actions{
                    {"Abrir / Editar", [this, file]() { select_file(file); }},
                    {"Renomear arquivo...", [this, file]() { show_rename_dialog(file); }},
                    {"Duplicar arquivo", [this, file]() {
                        try {
                            if (m_can_modify_files && !m_can_modify_files()) throw std::runtime_error("Pare a execução antes de duplicar arquivos.");
                            const auto copied = import_asset(file, m_project_root, is_model_file(file), file.parent_path(), true);
                            m_selected_file = copied; request_refresh();
                        } catch (const std::exception& e) { set_asset_status(e.what()); }
                    }},
                    {"Excluir arquivo...", [this, file]() { confirm_file_delete(file); }}
                };
                if (is_model_file(file)) actions.emplace_back("Configurar importação 3D...", [this, file]() { show_model_importer(file); });
                return actions;
            };
            item.get_label().set_enable(false);
            if (preview_tile) item.stack_contents();
            const bool added = preview_tile && (is_material ? add_material_thumbnail(item, file)
                : is_image_file(file) && add_image_thumbnail(item, file));
            if (!added) {
                auto& icon = item.add<bgui::icon>(file_icon(file), 0.27f);
                icon.receives_input(false);
                icon.style.layout.require_mode(bgui::mode::wrap_content, bgui::mode::wrap_content);
                icon.style.layout.padding = bgui::vec4i{2, 0, 6, 0};
            }
            auto& label = item.add<bgui::text>(
                file.filename().string(),
                .32f
            );
            label.receives_input(false);
            label.set_wrap(false);
            label.style.layout.require_mode(
                preview_tile ? bgui::mode::match_parent : bgui::mode::stretch,
                bgui::mode::wrap_content
            );
            label.style.layout.align = bgui::vec<2, bgui::alignment>{
                bgui::alignment::start,
                bgui::alignment::center
            };
            item.style.layout.require_mode(
                bgui::mode::match_parent,
                bgui::mode::match_parent
            );
            if (m_list_view) item.style.layout.require_height(bgui::mode::pixel, 28.f);
            item.style.layout.padding = bgui::vec4i{5, 3, 5, 3};
            if (m_filter == files_view_filter::all_files)
                m_asset_items.emplace_back(&item, file);
        }
        apply_asset_filters();
    }

    void select_file(const std::filesystem::path& file) {
        m_selected_file = file;
        if (m_on_file_selected) m_on_file_selected(file);
        if (!is_material_file(file)) {
            if (m_on_model_selected) m_on_model_selected(file);
            else open_document(file);
        }
        request_refresh();
    }

    static std::filesystem::file_time_type material_modified(const std::filesystem::path& file) {
        std::error_code error;
        return std::filesystem::last_write_time(file, error);
    }

    bool add_material_thumbnail(file_button& item, const std::filesystem::path& file) {
        if (!material_thumbnail_renderer::available()) return false;
        const auto modified = material_modified(file);
        auto found = m_material_thumbnails.find(file);
        if (found == m_material_thumbnails.end() || found->second.modified != modified) {
            material_thumbnail thumbnail{modified, {}};
            try {
                commons::material material;
                std::string error;
                if (commons::load_material_asset(file, material, error))
                    thumbnail.image = m_material_renderer.render(file, material);
            } catch (const std::exception& error) {
                std::cerr << "[material preview] " << error.what() << '\n';
            }
            found = m_material_thumbnails.insert_or_assign(file, std::move(thumbnail)).first;
        }
        const auto& image = found->second.image;
        return !image.m_buffer.empty() && add_thumbnail(item, image, "file-material-thumbnail");
    }

    static bool add_thumbnail(file_button& item, const bgui::texture& texture, const char* widget_class) {
        const float longest = std::max(texture.m_size[0], texture.m_size[1]);
        auto& preview = item.add<bgui::image>(texture);
        preview.add_class(widget_class);
        preview.add_class("file-thumbnail-preview");
        preview.set_size(std::max(1.f, 76.f * texture.m_size[0] / longest),
                     std::max(1.f, 76.f * texture.m_size[1] / longest));
        preview.style.layout.align = {bgui::alignment::center, bgui::alignment::center};
        return true;
    }

    bool add_image_thumbnail(file_button& item, const std::filesystem::path& file) {
        try {
            auto found = m_thumbnails.find(file);
            if (found == m_thumbnails.end()) {
                const auto& source = bgui::asset_manager::get_instance().load_texture(file.string());
                const float longest = std::max(source.m_size[0], source.m_size[1]);
                if (longest <= 0.f) return false;
                const int percent = std::clamp(static_cast<int>(16000.f / longest), 1, 100);
                found = m_thumbnails.emplace(file, commons::resize_texture(source, percent)).first;
            }
            return add_thumbnail(item, found->second, "file-image-thumbnail");
        } catch (const std::exception&) {
            return false;
        }
    }

    context_actions file_actions() {
        context_actions actions{
            {"Gerar terreno procedural...", [this] { show_terrain_generator(); }},
            {"Novo material...", [this]() { show_new_material_dialog(); }},
            {"Novo shader GLSL...", [this]() { show_new_shader_dialog(); }},
            {"Novo script Lua...", [this]() { show_new_script_dialog(); }},
            {"Nova função global...", [this]() { show_new_function_dialog(); }},
            {m_import_another_copy
                ? "Importar outra cópia: ativado"
                : "Importar outra cópia: desativado",
                [this]() {
                    m_import_another_copy = !m_import_another_copy;
                    request_refresh();
                }}
        };
        if (!m_selected_file.empty()) {
            const auto file = m_selected_file;
            actions.emplace_back("Excluir arquivo...", [this, file]() { confirm_file_delete(file); });
            if (is_model_file(file))
                actions.emplace_back("Configurar importação 3D...", [this, file]() { show_model_importer(file); });
            if (is_scene_file(file) && (m_open_scene || file != m_main_scene))
                actions.emplace_back("Tornar cena principal", [this, file]() {
                    if (m_open_scene) m_open_scene(file);
                    else {
                        m_selected_file = file;
                        set_main_scene();
                    }
                });
        }
        return actions;
    }

    void show_new_shader_dialog() {
        if (m_new_asset_modal) return;
        auto& modal = bgui::get_layout().add<bgui::modal, bgui::layer::overlay>();
        m_new_asset_modal = &modal;
        auto& name = modal.content().add<bgui::inputbox>("effect.frag", "Arquivo .frag", .30f);
        auto& preset = modal.content().add<bgui::combo_box>(std::vector<std::string>{"Material", "Pós-processamento", "Texto da HUD"}, .30f);
        const auto root = m_project_root, directory = m_current_directory;
        modal.set_confirmation_text("Criar");
        modal.set_on_confirm([this, root, directory, &name, &preset] {
            m_new_asset_modal = nullptr;
            try {
                if (root != m_project_root || (m_can_modify_files && !m_can_modify_files()))
                    throw std::runtime_error("O projeto mudou ou está em execução.");
                const std::filesystem::path filename(name.get_buffer());
                if (filename.has_parent_path() || filename.extension() != ".frag")
                    throw std::runtime_error("Use um nome de arquivo com extensão .frag.");
                const auto path = directory / filename;
                if (std::filesystem::exists(path)) throw std::runtime_error("O arquivo já existe.");
                const std::string source = preset.get_selected_index() == 2
                    ? "in vec2 TexCoord;\nout vec4 FragColor;\nuniform sampler2D tex;\nuniform float hudTime;\nvoid main() { float coverage = texture(tex, TexCoord).r; float pulse = 0.65 + 0.35 * sin(hudTime * 3.0); FragColor = vec4(text_color.rgb * pulse, text_color.a * coverage); }\n"
                    : preset.get_selected_index() == 0
                    ? "#version 330 core\nout vec4 FragColor;\nvoid main() { FragColor = vec4(0.8, 0.4, 0.2, 1.0); }\n"
                    : R"(#version 330 core
in vec2 uv;
out vec4 FragColor;

uniform sampler2D sceneColor;
uniform sampler2D sceneDepth;
uniform bool hasSceneDepth;
uniform sampler2D directionalShadowMap;
uniform bool hasDirectionalShadow;
uniform mat4 inverseViewProjection;
uniform mat4 viewProjection;
uniform mat4 previousViewProjection;
uniform mat4 directionalLightSpace;
uniform vec3 sunDirection;
uniform vec3 sunColor;
uniform float sunIntensity;
uniform vec2 viewportSize;
uniform float engineTime;

void main() {
    FragColor = texture(sceneColor, uv);
}
)";
                project_files::stage({path, source}); project_files::replace(path);
                open_document(path); request_refresh();
            } catch (const std::exception& error) { m_asset_status = error.what(); }
        });
        modal.add<bgui::button>(tr("Cancelar"), .30f, [this, surface = &modal] {
            if (m_new_asset_modal == surface) m_new_asset_modal = nullptr;
            bgui::add_function([surface] { bgui::get_layout().remove(surface); });
        });
    }

    void show_new_material_dialog() {
        if (m_new_asset_modal) return;
        if (m_can_modify_files && !m_can_modify_files()) {
            set_asset_status("Pare a execução antes de criar materiais.");
            return;
        }
        auto& modal = bgui::get_layout().add<bgui::modal, bgui::layer::overlay>();
        m_new_asset_modal = &modal;
        modal.add<bgui::text>(tr("Nome do novo material"), .30f);
        auto& filename = panel::add_input(modal.content(), "", "Material.bmat", .30f);
        filename.add_class("new-material-name");
        modal.set_confirmation_text(tr("Criar"));
        modal.set_on_confirm([this, input = &filename, directory = m_current_directory]() {
            m_new_asset_modal = nullptr;
            try {
                if (m_can_modify_files && !m_can_modify_files())
                    throw std::runtime_error("Pare a execução antes de criar materiais.");
                const auto created = create_material_file(directory, m_project_root, input->get_buffer());
                m_asset_status = "Material criado.";
                select_file(created);
            } catch (const std::exception& error) { set_asset_status(error.what()); }
        });
        modal.add<bgui::button>(tr("Cancelar"), .30f, [this, surface = &modal]() {
            m_new_asset_modal = nullptr;
            bgui::add_function([surface]() { bgui::get_layout().remove(surface); });
        });
    }

    void show_terrain_generator() {
        if (m_new_asset_modal) return;
        auto& modal = bgui::get_layout().add<bgui::modal,bgui::layer::overlay>();
        m_new_asset_modal = &modal;
        modal.add<bgui::text>("Altura em Lua · coordenadas locais x, z",.32f);
        auto& formula = panel::add_input(modal.content(),"3 * perlin(x / 12, z / 12)","Altura",.30f);
        modal.add<bgui::text>("Largura e profundidade",.30f);
        auto& size = modal.content().add<bgui::combo_box>(std::vector<std::string>{"16","32","64","128"},.30f,1);
        modal.add<bgui::text>("Células por eixo",.30f);
        auto& cells = modal.content().add<bgui::combo_box>(std::vector<std::string>{"8","16","32","48"},.30f,2);
        modal.set_confirmation_text("Gerar");
        modal.set_on_confirm([this,&formula,&size,&cells,directory=m_current_directory,project=m_project_root] {
            m_new_asset_modal=nullptr;
            if(project!=m_project_root || (m_can_modify_files && !m_can_modify_files())) return;
            try {
                if(!path_inside(std::filesystem::canonical(directory),std::filesystem::canonical(project)))
                    throw std::runtime_error("Escolha uma pasta do projeto.");
                auto folder=editor::generate_terrain(directory,formula.get_buffer(),std::stoi(cells.get_selected_option()),
                    std::stof(size.get_selected_option()));
                set_asset_status("Criados terrain.obj e grass.lua em " + folder.filename().string());
                request_refresh();
            } catch(const std::exception& error) { set_asset_status(error.what()); }
        });
        modal.add<bgui::button>(tr("Cancelar"),.30f,[this,surface=&modal] {
            m_new_asset_modal=nullptr;
            bgui::add_function([surface]{bgui::get_layout().remove(surface);});
        });
    }

    void show_new_script_dialog(std::filesystem::path directory = {},
        std::function<void(const std::filesystem::path&)> created_callback = {}) {
        if (m_new_asset_modal) return;
        if(directory.empty()) directory=m_current_directory;
        const auto project=m_project_root;
        auto& modal = bgui::get_layout().add<bgui::modal, bgui::layer::overlay>();
        m_new_asset_modal = &modal;
        modal.add<bgui::text>(tr("Nome do novo script Lua"), .30f);
        auto& filename = panel::add_input(modal.content(), m_new_script_name, "Script.lua", .30f);
        filename.add_class("new-script-name");
        std::vector<std::string> template_names;
        for (const auto& entry : lua_script_templates) template_names.emplace_back(entry.name);
        auto& preset = modal.content().add<bgui::combo_box>(std::move(template_names), .30f);
        preset.add_class("new-script-template");
        preset.style.layout.require_mode(bgui::mode::match_parent, bgui::mode::pixel);
        preset.style.layout.require_height(bgui::mode::pixel, 30.f);
        modal.set_confirmation_text(tr("Criar"));
        modal.set_on_confirm([this, input = &filename, choice = &preset, directory, project, created_callback]() {
            m_new_asset_modal = nullptr;
            m_new_script_name = input->get_buffer();
            std::filesystem::path created;
            std::string error;
            const auto selected = static_cast<lua_script_preset>(choice->get_selected_index());
            if(project!=m_project_root || (m_can_modify_files && !m_can_modify_files())) {
                m_asset_status="O projeto mudou ou está em execução. Criação cancelada."; return;
            }
            if (create_lua_script(directory, m_new_script_name, created, error, selected)) {
                m_selected_file = created;
                m_asset_status = "Script criado. Arraste-o para uma entidade na Scene.";
                open_document(created);
                if(created_callback) created_callback(created);
            } else {
                m_asset_status = error;
            }
            request_refresh();
        });
        modal.add<bgui::button>(tr("Cancelar"), .30f, [this, surface = &modal]() {
            if (m_new_asset_modal == surface) m_new_asset_modal = nullptr;
            bgui::add_function([surface]() { bgui::get_layout().remove(surface); });
        }).add_class("cancel-new-script");
    }

    void show_new_function_dialog() {
        if (m_new_asset_modal || m_project_root.empty()) return;
        const auto project = m_project_root;
        auto& modal = bgui::get_layout().add<bgui::modal, bgui::layer::overlay>();
        m_new_asset_modal = &modal;
        modal.add<bgui::text>(tr("Nome do arquivo de funções do projeto"), .30f);
        auto& filename = panel::add_input(modal.content(), m_new_function_name, "NewFunction.bfunc", .30f);
        filename.add_class("new-project-function-name");
        modal.set_confirmation_text(tr("Criar"));
        modal.set_on_confirm([this, input = &filename, project]() {
            m_new_asset_modal = nullptr;
            m_new_function_name = input->get_buffer();
            if (project != m_project_root || (m_can_modify_files && !m_can_modify_files())) {
                m_asset_status = "O projeto mudou ou está em execução. Criação cancelada.";
                return;
            }
            std::filesystem::path created;
            std::string error;
            if (create_project_function_file(project, m_new_function_name, created, error)) {
                m_selected_file = created;
                m_asset_status = "Arquivo .bfunc criado em funcs/.";
                open_document(created);
            } else {
                m_asset_status = error;
            }
            request_refresh();
        });
        modal.add<bgui::button>(tr("Cancelar"), .30f, [this, surface = &modal]() {
            if (m_new_asset_modal == surface) m_new_asset_modal = nullptr;
            bgui::add_function([surface]() { bgui::get_layout().remove(surface); });
        }).add_class("cancel-new-function");
    }

    void confirm_file_delete(const std::filesystem::path& file, std::function<void()> removed = {}) {
        if (m_delete_modal) return;
        if (m_can_modify_files && !m_can_modify_files()) {
            set_asset_status("Pare a execução antes de excluir arquivos.");
            return;
        }
        auto& modal = bgui::get_layout().add<bgui::modal, bgui::layer::overlay>();
        m_delete_modal = &modal;
        modal.add<bgui::text>("Excluir definitivamente “" + file.lexically_relative(m_project_root).generic_string() + "”?", .30f);
        modal.add<bgui::text>(tr("Esta ação não pode ser desfeita. As referências ao arquivo serão removidas automaticamente; alterações não salvas serão descartadas."), .30f);
        modal.set_confirmation_text(tr("Excluir definitivamente"));
        modal.set_on_confirm([this, file, project=m_project_root, removed]() {
            m_delete_modal = nullptr;
            try {
                if(project!=m_project_root) throw std::runtime_error("O projeto mudou. Exclusão cancelada.");
                delete_file(file);
                if(removed) removed();
                set_asset_status("Arquivo excluído definitivamente.");
            } catch (const std::exception& error) { set_asset_status(error.what()); }
        });
        modal.add<bgui::button>(tr("Cancelar"), .30f, [this, surface = &modal]() {
            m_delete_modal = nullptr;
            bgui::add_function([surface]() { bgui::get_layout().remove(surface); });
        }).add_class("cancel-file-delete");
    }

    void add_message(const std::string& message) {
        auto& label = m_file_area->add<bgui::text>(message, .30f);
        configure_label(label);
    }

    void set_main_scene() {
        if (m_selected_file.empty() || !is_scene_file(m_selected_file))
            return;

        const auto relative_path =
            m_selected_file.lexically_relative(m_project_root);
        std::ofstream marker(
            m_project_root / ".bengine-main-scene",
            std::ios::trunc
        );
        if (!marker) {
            std::cerr << "[editor] Could not save the main scene selection.\n";
            return;
        }

        marker << relative_path.generic_string() << '\n';
        if (!marker) {
            std::cerr << "[editor] Could not write the main scene selection.\n";
            return;
        }

        m_main_scene = m_selected_file;
        request_refresh();
    }
};

}
