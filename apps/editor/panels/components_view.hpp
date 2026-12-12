#include "../core/localization.hpp"
#include "animation_editor.hpp"
#include "components/pathfinder.hpp"
#pragma once

#include <charconv>
#include <map>
#include <tuple>
#include "shader_uniform_editor.hpp"

#include "editor_api.hpp"
#include "../systems/editable_model_import.hpp"

#include "editor_context.hpp"
#include "panel.hpp"
#include "project_file_transaction.hpp"

#include "components/camera.hpp"
#include "components/directional_light.hpp"
#include "components/renderer.hpp"
#include "components/transform.hpp"
#include "components/physics.hpp"
#include "components/spot_light.hpp"
#include "components/sound_listener.hpp"
#include "components/sound_player.hpp"
#include "stereo_pan_editor.hpp"
#include "components/hud.hpp"
#include "../systems/system_fonts.hpp"
#include "../systems/asset_import.hpp"
#include "util/pbr_material.hpp"
#include "util/texture.hpp"
#include "script_tools.hpp"

#include <bgui.hpp>
#include <elem/checkbox.hpp>
#include <elem/combo_box.hpp>
#include <elem/color_picker.hpp>
#include "mesh_material_editor.hpp"
#include "../systems/material_file.hpp"
#include <elem/field.hpp>
#include <elem/icon.hpp>
#include <elem/image.hpp>
#include <elem/inputbox.hpp>
#include <elem/tree.hpp>
#include <elem/window.hpp>
#include <lay/dock.hpp>
#include <lay/linear.hpp>

#include <charconv>
#include <algorithm>
#include <cctype>
#include <filesystem>
#include <cmath>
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
    explicit refreshing_layout(const bgui::orientation& orientation)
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

}

class components_view final : public panel {
public:
    explicit components_view(std::shared_ptr<editor_context> context)
        : m_context(std::move(context)) {}

    components_view(const components_view&) = delete;
    components_view& operator=(const components_view&) = delete;

    void set_animation_editor_callback(std::function<void()> callback) { m_open_animation = std::move(callback); }

    void build(bgui::dock& parent) override {
        if (m_window)
            return;

        m_window = &parent.add_window(
            tr("Inspector"),
            bgui::dock_area::right,
            0.34f
        );
        m_root = &bgui::panel_content(*m_window).add<detail::refreshing_layout>(
            bgui::orientation::vertical
        );
        m_root->style.layout.require_mode(
            bgui::mode::match_parent,
            bgui::mode::match_parent
        );
        m_root->style.layout.align = bgui::vec<2, bgui::alignment>{
            bgui::alignment::start,
            bgui::alignment::start
        };
        m_root->set_scrollable(true);
        m_root->add_class("editor-panel");
        m_root->add_class("components-view");
        m_root->before_update = [this]() { update_inspector(); };
        m_root->alive = m_surface_alive;

        m_toolbar = &m_root->add<bgui::linear>(
            bgui::orientation::vertical
        );
        m_toolbar->add_class("entities-toolbar");
        m_toolbar->style.layout.require_mode(
            bgui::mode::match_parent,
            bgui::mode::wrap_content
        );
        m_toolbar->style.layout.padding = bgui::vec4i{4, 3, 4, 3};

        m_refresh_requested = true;
    }

    void capture_session() { if (m_root) remember_section_expansion(); }
    void restore_session() {
        if (m_root) for (auto& [layer, elements] : m_root->get_elements())
            for (auto& element : elements)
                if (auto* section = dynamic_cast<bgui::tree*>(element.get())) {
                    const auto it = m_context->inspector_sections.find(section->label().get_buffer());
                    section->set_expanded(it == m_context->inspector_sections.end() || it->second);
                }
        refresh();
    }

    void update() override {
        update_inspector();
    }

    void refresh() {
        m_refresh_requested = true;
    }

    void set_model_import_error_callback(std::function<void(const std::filesystem::path&, const std::string&)> callback) {
        m_model_import_error = std::move(callback);
    }

    void set_material_saved_callback(std::function<void(const std::filesystem::path&)> callback) {
        m_material_saved = std::move(callback);
    }

    // Returns true if the asset was dropped on a valid target in the components view.
    bool drop_asset(const std::filesystem::path& path, const bgui::vec2i& position) {
        if (!*m_surface_alive)
            return false;
        for (const auto& target : m_asset_targets) {
            bool enabled = true;
            for (auto* element = target.bounds; element; element = element->get_parent())
                enabled = enabled && element->is_enabled();
            if (!enabled)
                continue;
            const auto rect = target.bounds->processed_rect();
            if (position.x >= rect.x && position.x < rect.x + rect.z &&
                position.y >= rect.y && position.y < rect.y + rect.w) {
                target.apply(path);
                return true;
            }
        }
        return false;
    }

private:
    void record_edit(std::function<void()> undo, std::function<void()> redo) override {
        editor_api(m_context).record_property_edit(std::move(undo), std::move(redo));
    }

    using entity_id = editor_context::entity_id;
    std::function<void(const std::filesystem::path&, const std::string&)> m_model_import_error;

    std::shared_ptr<editor_context> m_context;
    bgui::window* m_window{nullptr};
    detail::refreshing_layout* m_root{nullptr};
    bgui::linear* m_toolbar{nullptr};
    bgui::tree* m_entity_tree{nullptr};
    std::optional<entity_id> m_rendered_selection;
    std::filesystem::path m_rendered_image;
    std::filesystem::path m_rendered_material;
    std::function<void(const std::filesystem::path&)> m_material_saved;
    bool m_refresh_requested{false};
    std::function<void()> m_open_animation;
    commons::component::mask m_rendered_mask{commons::component::COMPONENTE_NONE};
    std::size_t m_history_revision{0};
    std::uint64_t m_asset_revision{0};
    struct property_input {
        bgui::inputbox* input;
        std::function<std::string()> read_value;
    };
    std::vector<property_input> m_property_inputs;
    bgui::text* m_edit_status{nullptr};
    struct asset_target {
        bgui::element* bounds;
        std::function<void(const std::filesystem::path&)> apply;
    };
    std::vector<asset_target> m_asset_targets;
    std::shared_ptr<bool> m_surface_alive = std::make_shared<bool>(true);
    bgui::inputbox* m_component_filter{};
    bgui::combo_box* m_component_picker{};
    bgui::linear* m_component_tools{};
    std::string m_component_query;
    std::vector<std::pair<std::string, std::function<void()>>> m_component_options;

    void track_property_input(
        bgui::inputbox& input,
        std::function<std::string()> read_value
    ) override {
        m_property_inputs.push_back({&input, std::move(read_value)});
    }

    std::weak_ptr<commons::hud_element> m_rendered_hud;

    void update_inspector() {
        refresh_if_needed();
        if (m_component_filter &&
            m_component_filter->get_buffer() != m_component_query) {
            m_component_query = m_component_filter->get_buffer();
            rebuild_component_picker();
        }
        for (const auto& binding : m_property_inputs) {
            if (binding.input->is_focused())
                continue;
            const auto value = binding.read_value();
            if (binding.input->get_buffer() != value)
                binding.input->set_buffer(value);
        }
    }

    void remember_section_expansion() {
        for (auto& [layer, elements] : m_root->get_elements()) {
            (void)layer;
            for (const auto& element : elements) {
                auto* section = dynamic_cast<bgui::tree*>(element.get());
                if (!section)
                    continue;
                m_context->inspector_sections[section->label().get_buffer()] =
                    section->is_expanded();
            }
        }
    }

    void clear_content() {
        m_property_inputs.clear();
        m_asset_targets.clear();
        m_entity_tree = nullptr;
        m_component_filter = nullptr;
        m_component_picker = nullptr;
        m_component_tools = nullptr;
        m_component_options.clear();
        for (auto& [layer, elements] : m_root->get_elements()) {
            (void)layer;
            while (elements.size() > 1)
                m_root->remove(elements.back().get());
        }
    }

    void build_material_file(const std::filesystem::path& requested) {
        auto& content = add_section(requested.filename().string(), false, {}).children();
        auto& status = content.add<bgui::text>(tr("Alterações são salvas no arquivo."), .30f);
        struct file_binding {
            std::shared_ptr<editor_context> context;
            std::filesystem::path selected;
            std::shared_ptr<std::pair<commons::material, std::string>> state;
            std::function<bool(const commons::material&)> save;
            bool current() const { return context->selected_material == selected && !context->is_playing; }
            const commons::material& read() const { return state->first; }
            bool commit(const commons::material& next) const { return current() && save(next); }
            void write(const commons::material& next) const { commit(next); }
        };

        try {
            const auto path = asset_files::editable_file(requested, m_context->project_root);
            auto state = std::make_shared<std::pair<commons::material, std::string>>();
            state->second = project_files::read(path);
            std::string error;
            if (!commons::load_material_asset(path, state->first, error)) throw std::runtime_error(error);
            if (project_files::read(path) != state->second)
                throw std::runtime_error("O arquivo mudou durante a leitura. Selecione-o novamente.");
            const auto report = [&status](std::string message) { status.set_buffer(message); };
            const auto save = [this, path, state, report](const commons::material& next) {
                try {
                    auto contents = encode_material_edit(next, path.parent_path(), state->second);
                    save_material_file(path, m_context->project_root, state->second, contents);
                    *state = {next, std::move(contents)};
                    report("Material salvo.");
                    if (m_material_saved) m_material_saved(path);
                    return true;
                } catch (const std::exception& error) {
                    report(error.what());
                    return false;
                }
            };
            build_material_properties(*this, content, m_context,
                file_binding{m_context, requested, state, save},
                [this](auto* element, auto assign) { m_asset_targets.push_back({element, std::move(assign)}); },
                report, false);
        } catch (const std::exception& error) {
            status.set_buffer(error.what());
        }
    }

    void refresh_if_needed() {
        if (!m_root || !*m_surface_alive)
            return;

        auto selected = m_context
            ? m_context->selected_entity
            : std::optional<entity_id>{};

        if (selected && (!m_context->registry ||
            m_context->registry->entities.find(*selected) ==
                m_context->registry->entities.end())) {
            m_context->selected_entity.reset();
            selected.reset();
        }

        const auto mask = selected ? m_context->registry->get_components(*selected)
            : commons::component::COMPONENTE_NONE;
        const auto widget = m_context->selected_hud_widget.lock();
        if (widget != m_rendered_hud.lock()) { m_refresh_requested=true; m_rendered_hud=widget; }
        const auto history_revision = m_context ? m_context->history_revision : 0;
        if (selected || widget) {
            m_context->selected_image.clear();
            m_context->selected_material.clear();
        }
        const editor_api api(m_context);
        const auto image = api.selected_asset(editor_asset_kind::image);
        const auto material = api.selected_asset(editor_asset_kind::material);
        const auto asset_revision = api.events().revision(editor_event::assets);
        if (!m_refresh_requested && selected == m_rendered_selection &&
            image == m_rendered_image && material == m_rendered_material &&
            mask == m_rendered_mask && history_revision == m_history_revision &&
            asset_revision == m_asset_revision)
            return;

        m_refresh_requested = false;
        remember_section_expansion();
        m_rendered_selection = selected;
        m_rendered_image = image;
        m_rendered_material = material;
        m_rendered_mask = mask;
        m_history_revision = history_revision;
        m_asset_revision = asset_revision;
        clear_content();
        clear_toolbar();

        if (!material.empty()) {
            build_material_file(material);
            return;
        }

        if (!image.empty()) {
            auto& content = add_section(image.filename().string(), false, {}).children();
            auto& status = content.add<bgui::text>(tr("Reopen the scene to apply texture changes."), .30f);
            int percent = commons::default_texture_resolution_percent;
            try {
                percent = commons::texture_resolution_percent(image);
            } catch (const std::exception& error) {
                status.set_buffer(error.what());
            }
            content.add<bgui::field>(tr("Texture Resolution (%)"), std::to_string(percent), .30f,
                [image, &status](const std::string& input) {
                    int value{};
                    const auto parsed = std::from_chars(input.data(), input.data() + input.size(), value);
                    if (parsed.ec != std::errc{} || parsed.ptr != input.data() + input.size() ||
                        value < 1 || value > 100) {
                        status.set_buffer("Enter a whole percentage from 1 to 100.");
                        return;
                    }
                    try {
                        const auto path = commons::texture_resolution_path(image);
                        project_files::stage({path, std::to_string(value)});
                        project_files::replace(path);
                        status.set_buffer("Saved. Reopen the scene to apply.");
                    } catch (const std::exception& error) {
                        status.set_buffer(error.what());
                    }
                });
            return;
        }

        if (!selected && m_context->editor_camera_entity) {
            auto camera = m_context->registry->get<commons::camera>(*m_context->editor_camera_entity);
            if (camera) build_entity(*m_context->editor_camera_entity);
            return;
        }
        if (!selected) {
            auto& message = m_root->add<bgui::text>(
                tr("Select an entity to inspect its components."),
                .30f
            );
            message.style.layout.require_mode(
                bgui::mode::match_parent,
                bgui::mode::wrap_content
            );
            return;
        }

        build_entity(*selected);
    }

    void build_entity(const entity_id id) {
        const auto registry = m_context->registry;
        if (m_context->editor_camera_entity == id) {
            m_toolbar->add<bgui::text>(tr("Editor Camera"), .30f);
            if (auto camera = registry->get<commons::camera>(id))
                add_camera(id, camera);
            return;
        }
        build_toolbar(id);
        if (auto transform = registry->get<commons::transform>(id))
            add_transform(transform);

        if (auto renderer = registry->get<commons::renderer>(id))
            add_renderer(id, renderer);

        if (auto camera = registry->get<commons::camera>(id))
            add_camera(id, camera);

        if (auto light = registry->get<commons::directional_light>(id))
            add_directional_light(id, light);

        if (auto light = registry->get<commons::spot_light>(id))
            add_spot_light(id, light);

        if (auto listener = registry->get<commons::sound_listener>(id))
            add_sound_listener(id, listener);

        if (auto path = registry->get<commons::pathfinder>(id)) {
            auto& content = add_section("Pathfinder", true, [this,id] { remove_component<commons::pathfinder>(id); }).children();
            content.add<bgui::text>("A* XZ | Lua: FindPath / GetPath | F3", .30f);
            add_float(content, "Cell Size", path->cell_size, [path] { return path->cell_size; },
                [path](float n) { if (std::isfinite(n)) path->configure(std::clamp(n,.05f,100.f),path->agent_radius,path->search_radius); });
            add_float(content, "Agent Radius", path->agent_radius, [path] { return path->agent_radius; },
                [path](float n) { if (std::isfinite(n)) path->configure(path->cell_size,std::clamp(n,0.f,100.f),path->search_radius); });
            add_float(content, "Search Radius (cells)", float(path->search_radius), [path] { return float(path->search_radius); },
                [path](float n) { if (std::isfinite(n)) path->configure(path->cell_size,path->agent_radius,int(std::clamp(n,1.f,64.f))); });
        }
        if (auto animation = registry->get<commons::animation>(id))
            add_animation(id, animation);

        if (auto h = registry->get<commons::hud>(id)) {
            h->asset_root=m_context->project_root.string();
            auto& section = add_section("HUD", true,
                [this, id]() { remove_component<commons::hud>(id); });
            add_toggle(section.children(), "Enabled", h, &commons::hud::enabled);
            auto e=m_context->selected_hud_widget.lock();
            std::vector<std::string> widgets{tr("Elements")};
            size_t selected = 0;
            for (const auto& widget : h->elements) {
                widgets.push_back(widget->id + " (" + widget->kind + ")");
                if (widget == e) selected = widgets.size()-1;
            }
            auto& elements = section.children().add<bgui::combo_box>(widgets,.30f,selected);
            elements.set_on_change([this,h](size_t i,const std::string&) {
                m_context->selected_hud_widget = i ? h->elements.at(i-1) : nullptr;
                refresh();
            });
            auto& create = section.children().add<bgui::combo_box>(
                std::vector<std::string>{tr("Add element"),"text","image","button","row","column"},.30f);
            create.set_on_change([this,h,selected](size_t i,const std::string& kind) {
                if (!i || selected>h->elements.size() || h->elements.size() >= 1024) return;
                auto widget = h->add(kind,kind=="text" || kind=="button" ? kind : "",int(selected)-1);
                m_context->selected_hud_widget=widget;
                m_context->record_action([h,widget]{std::erase(h->elements,widget);},
                    [h,widget]{h->elements.push_back(widget);});
                refresh();
            });
            if(e && std::find(h->elements.begin(),h->elements.end(),e)!=h->elements.end()) {
                auto remove = [this,h,e] {
                    const auto original = h->elements;
                    std::vector<int> parents;
                    for (auto& element : original) parents.push_back(element->parent);
                    auto erase = [h,e] {
                        std::vector<int> remap(h->elements.size(),-1);
                        size_t kept = 0;
                        for (size_t i=0;i<h->elements.size();++i) {
                            auto element = h->elements[i];
                            const int parent = element->parent;
                            if (element == e || (parent >= 0 && remap[parent] < 0)) continue;
                            element->parent = parent < 0 ? -1 : remap[parent];
                            remap[i]=int(kept);
                            h->elements[kept++]=element;
                        }
                        h->elements.resize(kept);
                    };
                    erase();
                    m_context->selected_hud_widget.reset();
                    m_context->record_action([h,original,parents] {
                        h->elements=original;
                        for(size_t i=0;i<original.size();++i) original[i]->parent=parents[i];
                    },erase);
                    refresh();
                };
                auto& content=add_section(e->kind + " / " + e->id,true,remove).children();
                auto string_field=[&](const std::string& label, std::string commons::hud_element::* member) {
                    content.add<bgui::text>(label,.30f);
                    auto& input=content.add<bgui::inputbox>(e.get()->*member,"",.30f);
                    configure_property_input(input);
                    track_property_input(input,[e,member]{return e.get()->*member;});
                    input.m_enter_func=[this,h,e,member](const std::string& next) {
                        if(member==&commons::hud_element::id && (next.empty() || std::any_of(h->elements.begin(),h->elements.end(),[&](const auto& other){return other!=e && other->id==next;}))) {
                            if(m_edit_status) m_edit_status->set_buffer("Widget ID must be nonempty and unique in this HUD."); return;
                        }
                        const auto old=e.get()->*member; e.get()->*member=next;
                        m_context->record_action([e,member,old]{e.get()->*member=old;},[e,member,next]{e.get()->*member=next;});
                    };
                    if(member==&commons::hud_element::image || member==&commons::hud_element::font ||
                            member==&commons::hud_element::shader) {
                        m_asset_targets.push_back({&input,[this,apply=input.m_enter_func](const auto& path) {
                            try {
                                const auto& root=m_context->project_root;
                                apply(std::filesystem::relative(import_asset(path,root,false),root).generic_string());
                                refresh();
                            } catch(const std::exception& error) { m_edit_status->set_buffer(error.what()); }
                        }});
                    }
                };
                string_field("Widget ID",&commons::hud_element::id);
                if(e->kind=="text" || e->kind=="button") {
                    content.add<bgui::text>(tr("Title"),.30f);
                    auto& title=content.add<bgui::inputbox>(
                        e->text,"",.30f,nullptr,bgui::input_mode::inputbox);
                    title.style.layout.require_mode(bgui::mode::match_parent,bgui::mode::pixel);
                    title.style.layout.require_height(bgui::mode::pixel,26.f);
                    configure_property_input(title);
                    track_property_input(title,[e]{return e->text;});
                    title.m_enter_func=[this,e](const std::string& next) {
                        const auto old=e->text;
                        e->text=next;
                        m_context->record_action([e,old]{e->text=old;},[e,next]{e->text=next;});
                    };
                }
                if(e->kind=="text" || e->kind=="button") {
                    string_field(tr("Font (.ttf / .otf)"),&commons::hud_element::font);
                    std::vector<std::string> names{tr("Choose system font")};
                    for(const auto& path:editor::system_fonts()) names.push_back(path.filename().string());
                    content.add<bgui::combo_box>(names,.30f).set_on_change([this,e](size_t i,const std::string&) {
                        if(!i) return;
                        try {
                            const auto& root=m_context->project_root;
                            const auto file=import_asset(editor::system_fonts().at(i-1),root,false);
                            const auto old=e->font,next=std::filesystem::relative(file,root).generic_string();
                            e->font=next;
                            m_context->record_action([e,old]{e->font=old;},[e,next]{e->font=next;});
                            refresh();
                        } catch(const std::exception& error) {m_edit_status->set_buffer(error.what());}
                    });
                }
                if(e->kind=="image" || e->kind=="button") string_field(tr("Image"),&commons::hud_element::image);
                string_field(tr("Fragment shader"),&commons::hud_element::shader);
                auto toggle=[&](const std::string& title,bool commons::hud_element::*member) {
                    content.add<bgui::text>(tr(title),.30f);
                    auto& input=content.add<bgui::combo_box>(std::vector<std::string>{tr("No"),tr("Yes")},.30f,size_t(e.get()->*member));
                    input.set_tooltip(title);
                    input.set_on_change([this,e,member](size_t n,const std::string&){const auto old=e.get()->*member;const bool next=n!=0;e.get()->*member=next;m_context->record_action([e,member,old]{e.get()->*member=old;},[e,member,next]{e.get()->*member=next;});});
                };
                toggle("Visible",&commons::hud_element::visible);
                toggle("Free positioning",&commons::hud_element::absolute);
                toggle("Relative to parent",&commons::hud_element::relative);
                add_float(content,"Layer",float(e->layer),
                    [e]{return float(e->layer);},
                    [e](float n){if(std::isfinite(n)) e->layer=int(std::clamp(std::round(n),0.f,10000.f));});
                content.add<bgui::text>(tr("Parent"),.30f);
                std::vector<std::string> parents{tr("Viewport")};
                const auto index=std::find(h->elements.begin(),h->elements.end(),e)-h->elements.begin();
                for(size_t i=0;i<size_t(index);++i) parents.push_back(h->elements[i]->id);
                auto& parent=content.add<bgui::combo_box>(parents,.30f,size_t(e->parent+1));
                parent.set_on_change([this,e](size_t n,const std::string&){const auto old=e->parent;const int next=int(n)-1;e->parent=next;m_context->record_action([e,old]{e->parent=old;},[e,next]{e->parent=next;});});
                if(e->kind=="button") string_field("Lua callback",&commons::hud_element::callback);
                auto number=[&](const std::string& label,float commons::hud_element::* member) {
                    add_float(content,label,e.get()->*member,[e,member]{return e.get()->*member;},[e,member](float n){e.get()->*member=std::clamp(n,0.f,10000.f);});
                };
                number("Font size", &commons::hud_element::scale);
                number("Width", &commons::hud_element::width);
                number("Height", &commons::hud_element::height);
                number("Padding", &commons::hud_element::padding);
                number("Margin", &commons::hud_element::margin);
                add_float(content,"Opacity",e->opacity,[e]{return e->opacity;},[e](float n){e->opacity=std::clamp(n,0.f,1.f);});
                number("Border size", &commons::hud_element::border_size);
                number("Border radius", &commons::hud_element::border_radius);
                for(auto [title,member] : {std::pair{"Background",&commons::hud_element::background},{"Hover color",&commons::hud_element::hover_color},{"Pressed color",&commons::hud_element::pressed_color},{"Border color",&commons::hud_element::border_color}}) {
                    content.add<bgui::text>(tr(title),.30f);
                    auto& picker=panel::add_color(content,e.get()->*member);
                    picker.set_on_change([this,e,member](const bgui::color& n){const auto old=e.get()->*member;e.get()->*member=n;m_context->record_action([e,member,old]{e.get()->*member=old;},[e,member,n]{e.get()->*member=n;});});
                }
                add_vec_field(content,"Position",e->position,[e]{return e->position;},[e](size_t axis,float n){e->position[axis]=n;});
                auto& color=panel::add_color(content,e->color);
                color.set_on_change([this,e](const bgui::color& n){auto old=e->color;e->color=n;m_context->record_action([e,old]{e->color=old;},[e,n]{e->color=n;});});
                for (auto [label, field] : {std::pair{"Horizontal anchor",&commons::hud_element::anchor_x},
                        {"Vertical anchor",&commons::hud_element::anchor_y}}) {
                    content.add<bgui::text>(tr(label),.30f);
                    auto& picker=content.add<bgui::combo_box>(std::vector<std::string>{tr("Start"),tr("Center"),tr("End")},.30f,e.get()->*field);
                    picker.set_on_change([this,e,field](size_t i,const std::string&) {
                        const int old=e.get()->*field;
                        e.get()->*field=int(i);
                        m_context->record_action([e,field,old]{e.get()->*field=old;},[e,field,i]{e.get()->*field=int(i);});
                    });
                }
                content.add<bgui::text>(tr("Content alignment"),.30f);
                auto& align=content.add<bgui::combo_box>(std::vector<std::string>{"Start","Center","End"},.30f,size_t(e->alignment));
                align.set_on_change([this,e](size_t n,const std::string&){auto old=e->alignment;e->alignment=int(n);m_context->record_action([e,old]{e->alignment=old;},[e,n]{e->alignment=int(n);});});
            } else section.children().add<bgui::text>(tr("Select a widget in Game to edit it."),.30f);
        }
        if (auto player = registry->get<commons::sound_player>(id))
            add_sound_player(id, player);

        if (auto physics = registry->get<commons::physics>(id)) {
            auto& section = add_section("Physics", true,
                [this, id]() { remove_component<commons::physics>(id); });
            auto& content = section.children();
            content.add<bgui::text>(tr("Body Type"), .30f);
            auto& types = content.add<bgui::combo_box>(
                std::vector<std::string>{"Rigid Body", "Character Body", "Static Body"},
                .30f, static_cast<std::size_t>(physics->type));
            types.set_on_change([this, physics, &types](std::size_t index, const std::string&) {
                const auto before = physics->type;
                if (before == static_cast<commons::physics::body_type>(index))
                    return;
                const auto after = static_cast<commons::physics::body_type>(index);
                if (physics->e_forma == commons::physics::shapes::mesh_shape &&
                    physics->model_collider == commons::physics::model_collider_type::concave &&
                    after != commons::physics::body_type::static_body) {
                    if (m_edit_status)
                        m_edit_status->set_buffer("Concave model colliders require a Static Body.");
                    types.set_selected_index(static_cast<std::size_t>(before));
                    return;
                }
                const auto mass = physics->m_massa;
                physics->set_body_type(after);
                m_context->record_action([physics, before, mass]() {
                    physics->setMass(mass); physics->set_body_type(before);
                }, [physics, after]() { physics->set_body_type(after); });
            });
            content.add<bgui::text>(tr("Collision Shape"), .30f);
            const auto visual = registry->get<commons::renderer>(id);
            std::vector<std::string> shape_options{
                "Box", "Capsule", "Sphere", "Cylinder", "Cone", "Plane"
            };
            if ((visual && visual->m_modelo) ||
                physics->e_forma == commons::physics::shapes::mesh_shape)
                shape_options.push_back("Model");
            auto& shapes = content.add<bgui::combo_box>(
                std::move(shape_options),
                .30f, static_cast<std::size_t>(physics->e_forma));
            shapes.set_on_change([this, physics, visual](std::size_t index, const std::string&) {
                const auto before = physics->e_forma;
                const auto after = static_cast<commons::physics::shapes>(index);
                auto apply = [physics, visual](auto shape) {
                    if (shape == commons::physics::shapes::mesh_shape &&
                        visual && visual->m_modelo)
                        physics->setModelo(visual->m_modelo);
                    physics->configure_collision(shape,
                        physics->collision_size, physics->collision_offset,
                        physics->collision_enabled, physics->trigger);
                };
                apply(after);
                m_context->record_action([apply, before]() { apply(before); },
                    [apply, after]() { apply(after); });
            });
            if (physics->e_forma == commons::physics::shapes::mesh_shape) {
                content.add<bgui::text>(tr("Model Collider"), .30f);
                auto& model_colliders = content.add<bgui::combo_box>(
                    std::vector<std::string>{"Convex Hull", "Concave Mesh"},
                    .30f,
                    static_cast<std::size_t>(physics->model_collider)
                );
                model_colliders.set_on_change(
                    [this, physics, &model_colliders](
                        std::size_t index, const std::string&
                    ) {
                        const auto before = physics->model_collider;
                        const auto after = static_cast<
                            commons::physics::model_collider_type
                        >(index);
                        if (before == after)
                            return;
                        try {
                            physics->set_model_collider_type(after);
                        } catch (const std::invalid_argument&) {
                            if (m_edit_status)
                                m_edit_status->set_buffer(
                                    "Concave model colliders require a Static Body."
                                );
                            model_colliders.set_selected_index(
                                static_cast<std::size_t>(before)
                            );
                            return;
                        }
                        m_context->record_action(
                            [physics, before]() {
                                physics->set_model_collider_type(before);
                            },
                            [physics, after]() {
                                physics->set_model_collider_type(after);
                            }
                        );
                    }
                );
                if (physics->model_collider ==
                        commons::physics::model_collider_type::concave)
                    content.add<bgui::text>(
                        tr("Concave mesh colliders require a Static Body."), .30f
                    );
            }
            auto toggle = [this, physics, &content](const char* label, bool commons::physics::*field) {
                auto& checkbox = panel::add_checkbox(content, label, .30f, physics.get()->*field);
                checkbox.set_on_change([this, physics, field](bool value) {
                    const bool previous = physics.get()->*field;
                    physics.get()->*field = value;
                    m_context->record_action([physics, field, previous]() { physics.get()->*field = previous; },
                        [physics, field, value]() { physics.get()->*field = value; });
                });
            };
            toggle("Fit to Model", &commons::physics::fit_to_model);
            toggle("Collision Enabled", &commons::physics::collision_enabled);
            toggle("Trigger", &commons::physics::trigger);
            add_vec_field(content, "Rotation Offset", physics->collision_rotation,
                [physics]() { return physics->collision_rotation; },
                [physics](std::size_t axis, float value) { physics->collision_rotation[axis] = value; });
            for (bool offset : {false, true}) {
                auto get = [physics, offset]() { return offset ? physics->collision_offset : physics->collision_size; };
                add_vec_field(content, offset ? "Collider Offset" : "Collider Scale", get(), get,
                    [physics, offset](std::size_t axis, float value) {
                        auto size = physics->collision_size, position = physics->collision_offset;
                        (offset ? position : size)[axis] = offset ? value : std::max(0.001f, value);
                        physics->configure_collision(physics->e_forma, size, position,
                            physics->collision_enabled, physics->trigger);
                    });
            }
            add_float(content, "Friction", physics->friction,
                [physics]() { return physics->friction; },
                [physics](float value) { physics->setFriccao(std::max(0.f, value)); });
            add_float(content, "Restitution", physics->restitution,
                [physics]() { return physics->restitution; },
                [physics](float value) { physics->setRestituicao(std::clamp(value, 0.f, 1.f)); });
            add_float(section.children(), "Mass", physics->m_massa,
                [physics]() { return physics->m_massa; },
                [this, physics](float mass) {
                    if (physics->e_forma == commons::physics::shapes::mesh_shape &&
                        physics->model_collider ==
                            commons::physics::model_collider_type::concave &&
                        mass > 0.f) {
                        if (m_edit_status)
                            m_edit_status->set_buffer(
                                "Concave model colliders require a Static Body."
                            );
                        return;
                    }
                    physics->setMass(std::max(0.f, mass));
                });
        }
        add_script(id, registry->get<commons::code>(id));
        build_add_component(id);
    }

    std::string entity_name(const entity_id id) const {
        const auto name = m_context->entity_names.find(id);
        if (name != m_context->entity_names.end() && !name->second.empty())
            return name->second;
        return "Entity " + std::to_string(id);
    }

    void clear_toolbar() {
        if (!m_toolbar)
            return;
        m_edit_status = nullptr;
        for (auto& [layer, elements] : m_toolbar->get_elements()) {
            (void)layer;
            while (!elements.empty())
                m_toolbar->remove(elements.back().get());
        }
    }

    void build_toolbar(const entity_id id) {
        const auto registry = m_context->registry;
        auto& header = m_toolbar->add<bgui::linear>(
            bgui::orientation::horizontal
        );
        header.add_class("entities-toolbar");
        configure_row(header);

        auto& name_input = panel::add_input(header,
            entity_name(id),
            "Entity name...",
            .30f,
            [this, id](const std::string& name) {
                const auto previous = m_context->entity_names.find(id);
                const std::optional<std::string> old_name =
                    previous == m_context->entity_names.end()
                    ? std::nullopt
                    : std::optional<std::string>{previous->second};
                const std::optional<std::string> new_name = name.empty()
                    ? std::nullopt
                    : std::optional<std::string>{name};
                if (old_name == new_name)
                    return;

                auto* names = &m_context->entity_names;
                auto apply_name = [names, id](const auto& value) {
                    if (value)
                        (*names)[id] = *value;
                    else
                        names->erase(id);
                };
                apply_name(new_name);
                m_context->record_action(
                    [apply_name, old_name]() { apply_name(old_name); },
                    [apply_name, new_name]() { apply_name(new_name); }
                );
                refresh();
            }
        );
        name_input.add_class("editor-input");
        name_input.style.layout.require_mode(
            bgui::mode::stretch,
            bgui::mode::wrap_content
        );

    }

    void add_animation(entity_id id, const std::shared_ptr<commons::animation>& player) {
        auto& content = add_section("Animation", true, [this,id] { remove_component<commons::animation>(id); }).children();
        auto& status = content.add<bgui::text>(tr("Animation Clip (.banim)"), .30f);
        auto& file = content.add<bgui::inputbox>(player->clip, "assets/animations/MyClip.banim", .30f,
            [this,id,&status](const std::string value) {
                std::string error;
                if (!animation_editor(m_context).assign(id,value,error)) status.set_buffer(error);
                else refresh();
            });
        configure_property_input(file);
        std::vector<std::string> clips;
        const auto folder=m_context->project_root / "assets/animations";
        std::error_code scan_error;
        if (std::filesystem::is_directory(folder,scan_error)) {
            for (std::filesystem::recursive_directory_iterator it(folder,scan_error), end;
                !scan_error && it!=end && clips.size()<1024; it.increment(scan_error))
                if (it->is_regular_file(scan_error) && it->path().extension()==".banim")
                    clips.push_back(it->path().lexically_relative(m_context->project_root).generic_string());
        }
        if (!clips.empty()) {
            std::sort(clips.begin(),clips.end());
            clips.insert(clips.begin(),"Escolher clipe do projeto...");
            auto& picker=content.add<bgui::combo_box>(clips,.30f);
            picker.style.layout.require_mode(bgui::mode::match_parent,bgui::mode::pixel);
            picker.style.layout.require_height(bgui::mode::pixel,22.f);
            picker.set_on_change([this,id,&status](std::size_t index,const std::string& path) {
                if (!index) return;
                std::string error;
                if (animation_editor(m_context).assign(id,path,error)) refresh();
                else status.set_buffer(error);
            });
        }
        add_toggle(content, "Play Automatically", player, &commons::animation::autoplay);
        auto& speed = content.add<bgui::field>(tr("Speed"),std::to_string(player->speed),.30f,
            [this,id,&status](const std::string text) {
                double value{};
                const auto parsed=std::from_chars(text.data(),text.data()+text.size(),value);
                auto current=m_context->registry->get<commons::animation>(id);
                if(parsed.ec!=std::errc{} || parsed.ptr!=text.data()+text.size() || !current ||
                    !animation_editor(m_context).settings(id,current->autoplay,value)) status.set_buffer("Speed deve estar entre 0 e 100.");
            });
        configure_property_field(speed);
        content.add<bgui::button>(tr("Editar animação / criar clipe"),.30f,[this] {
            if(m_open_animation) m_open_animation();
        });
    }

    void build_add_component(const entity_id id) {
        const auto registry = m_context->registry;
        m_component_query.clear();
        m_component_options.clear();
        auto option = [&]<typename T>(std::type_identity<T>, const char* label) {
            if (registry->get<T>(id)) return;
            m_component_options.emplace_back(
                tr(label),
                [this,id] { add_component<T>(id); }
            );
        };
        option(std::type_identity<commons::transform>{}, "Transform");
        option(std::type_identity<commons::renderer>{}, "Renderer");
        option(std::type_identity<commons::pathfinder>{}, "Pathfinder");
        option(std::type_identity<commons::animation>{}, "Animation");
        option(std::type_identity<commons::camera>{}, "Camera");
        option(std::type_identity<commons::directional_light>{}, "Directional Light");
        option(std::type_identity<commons::spot_light>{}, "Spot Light");
        option(std::type_identity<commons::sound_listener>{}, "Sound Listener");
        option(std::type_identity<commons::hud>{}, "HUD");
        option(std::type_identity<commons::sound_player>{}, "Sound Player");
        option(std::type_identity<commons::physics>{}, "Physics");
        m_component_tools = &m_root->add<bgui::linear>(bgui::orientation::vertical);
        m_component_tools->add_class("component-tools");
        m_component_tools->style.layout.require_mode(
            bgui::mode::match_parent, bgui::mode::wrap_content
        );
        m_component_filter = &panel::add_input(
            *m_component_tools, "", tr("Buscar componente para adicionar..."), .32f
        );
        m_component_filter->add_class("component-search");
        m_component_filter->style.layout.require_mode(bgui::mode::stretch, bgui::mode::pixel);
        m_component_filter->style.layout.require_height(bgui::mode::pixel, 28.f);
        m_component_filter->set_tooltip(
            tr("Buscar componente"),
            tr("Filtra os componentes disponíveis para a entidade.")
        );
        rebuild_component_picker();
        auto& script_input = panel::add_input(*m_root,
            "", "Add Lua script: drop a file or enter its path", .30f);
        configure_property_input(script_input);
        script_input.style.layout.require_width(bgui::mode::match_parent);
        auto append_script = [this, id](const std::filesystem::path& path) {
            std::string error;
            if (attach_lua_script(m_context, id, path, error)) refresh();
            else m_edit_status->set_buffer(error);
        };
        script_input.m_enter_func = [append_script](const std::string& path) { append_script(path); };
        m_asset_targets.push_back({&script_input, append_script});
        m_edit_status = &m_root->add<bgui::text>("", .30f);
    }

    void rebuild_component_picker() {
        if (!m_root)
            return;
        if (m_component_picker)
            m_component_tools->remove(m_component_picker);

        std::string query = m_component_query;
        std::transform(query.begin(), query.end(), query.begin(),
            [](const unsigned char character) {
                return static_cast<char>(std::tolower(character));
            });
        std::vector<std::string> labels{tr("Add Component")};
        std::vector<std::function<void()>> actions;
        for (const auto& [label, action] : m_component_options) {
            std::string normalized_label = label;
            std::transform(normalized_label.begin(), normalized_label.end(),
                normalized_label.begin(), [](const unsigned char character) {
                    return static_cast<char>(std::tolower(character));
                });
            if (!query.empty() && normalized_label.find(query) == std::string::npos)
                continue;
            labels.push_back(label);
            actions.push_back(action);
        }
        if (actions.empty() && !query.empty())
            labels.front() = tr("No matching components");

        auto& picker = m_component_tools->add<bgui::combo_box>(labels, .34f);
        m_component_picker = &picker;
        picker.add_class("component-picker");
        picker.add_class("component-picker-prominent");
        picker.style.layout.require_mode(bgui::mode::stretch, bgui::mode::pixel);
        picker.style.layout.require_height(bgui::mode::pixel, 30.f);
        picker.set_tooltip(tr("Adicionar componente"),
            tr("Escolha um componente; use o campo acima para filtrar."));
        picker.set_on_change([actions=std::move(actions)](
            const std::size_t index, const std::string&
        ) {
            if (index && index <= actions.size())
                actions[index - 1]();
        });
    }

    void add_rgb_picker(bgui::linear& content, const std::string& label,
        std::function<bgui::vec3()> read, std::function<void(bgui::vec3)> write) {
        content.add<bgui::text>(label, .30f);
        const auto value = read();
        auto& picker = panel::add_color(content, {value.x, value.y, value.z, 1.f});
        if (label == "Fog") picker.add_class("inspector-fog-color");
        picker.set_on_change([this, read, write](const bgui::color& c) {
            const auto before = read();
            const bgui::vec3 after{c.x,c.y,c.z};
            if (before == after) return;
            write(after);
            m_context->record_action([write,before] { write(before); }, [write,after] { write(after); });
        });
        content.style.layout.align = bgui::vec<2, bgui::alignment>{
            bgui::alignment::center,
            bgui::alignment::start
        };
        content.style.layout.require_mode(bgui::mode::match_parent, bgui::mode::wrap_content);
    }

    bgui::tree& add_section(
        const std::string& name,
        const bool removable,
        const std::function<void()>& remove_component
    ) {
        const auto expansion = m_context->inspector_sections.find(name);
        const bool expanded = expansion == m_context->inspector_sections.end()
            ? true
            : expansion->second;
        auto& section = m_root->add<bgui::tree>(name, .30f, expanded);
        section.add_class("editor-section");
        section.header().style.layout.padding = bgui::vec4i{6, 4, 6, 4};
        section.header().set_tooltip(name, "Clique para expandir ou recolher as propriedades deste componente.");
        section.set_icon(name == "Transform" ? "directory_open" :
            name == "Renderer" ? "cube" : name == "Camera" ? "camera" :
            name == "Directional Light" || name == "Spot Light" ? "lightbulb" :
            name == "Sound Listener" || name == "Sound Player" ? "circle" :
            name == "Physics" ? "circle" : "code", 0.24f);
        section.children().add_class("editor-surface");
        section.children().style.layout.padding = bgui::vec4i{6, 2, 6, 2};
        section.children().style.layout.align = bgui::vec<2, bgui::alignment>{
            bgui::alignment::start,
            bgui::alignment::start
        };

        if (removable) {
            auto& remove_button = section.header().add<bgui::button>(
                "",
                .30f,
                remove_component
            );
            remove_button.add_class("editor-icon-button");
            remove_button.add_class("component-remove-button");
            remove_button.set_tooltip("Remover " + name, "Remove o componente. Use Desfazer para restaurá-lo.");
            remove_button.style.layout.require_size(18.f, 18.f);
            remove_button.get_label().set_enable(false);
            remove_button.add<bgui::icon>("trash_alt", 0.25f).receives_input(false);
        }

        return section;
    }

    template<typename Component>
    void remove_component(const entity_id id) {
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
            [registry, id]() { registry->remove<Component>(id); }
        );
        refresh();
    }

    void add_transform(const std::shared_ptr<commons::transform>& transform) {
        auto& section = add_section("Transform", false, {});
        auto& content = section.children();

        add_vec_field(
            content,
            "Position",
            transform->get_position(),
            [transform]() { return transform->get_position(); },
            [transform](std::size_t axis, float value) {
                auto position = transform->get_position();
                position[axis] = value;
                transform->set_position(position);
            }
        );
        add_vec_field(
            content,
            "Rotation",
            transform->get_rotation(),
            [transform]() { return transform->get_rotation(); },
            [transform](std::size_t axis, float value) {
                auto rotation = transform->get_rotation();
                rotation[axis] = value;
                transform->set_rotation(rotation);
            }
        );
        add_vec_field(
            content,
            "Scale",
            transform->get_scale(),
            [transform]() { return transform->get_scale(); },
            [transform](std::size_t axis, float value) {
                auto scale = transform->get_scale();
                scale[axis] = value;
                transform->set_scale(scale);
            }
        );
    }

    void add_renderer(
        const entity_id id,
        const std::shared_ptr<commons::renderer>& renderer
    ) {
        auto& section = add_section(
            "Renderer",
            true,
            [this, id]() { remove_component<commons::renderer>(id); }
        );
        add_toggle(section.children(), "Cast Shadows", renderer, &commons::renderer::cast_shadows);
        add_toggle(section.children(), "Receive Shadows", renderer, &commons::renderer::receive_shadows);
        add_toggle(section.children(), tr("Local Instances"), renderer, &commons::renderer::local_instances);
        add_toggle(section.children(), tr("Additive Particles"), renderer, &commons::renderer::particle_layer);
        add_float(section.children(), "Shader Bounds Padding", renderer->bounds_padding,
            [renderer]{return renderer->bounds_padding;},
            [renderer](float value){if(std::isfinite(value)) renderer->bounds_padding=std::clamp(value,0.f,10000.f);});
        auto& foliage_toggle=panel::add_checkbox(section.children(),"Foliage Field",.30f,bool(renderer->foliage));
        foliage_toggle.set_on_change([this,renderer](bool enabled) {
            const auto previous=renderer->foliage;
            std::shared_ptr<bubble::foliage> next;
            if(enabled) {
                if(!renderer->m_modelo || renderer->m_modelo->meshes.empty()) { refresh(); return; }
                next=std::make_shared<bubble::foliage>(); next->configure({});
            }
            renderer->foliage=next;
            record_edit([renderer,previous]{renderer->foliage=previous;},[renderer,next]{renderer->foliage=next;});
            refresh();
        });
        if (renderer->foliage) {
            for (const auto& [label,member] : {std::pair{"Foliage Seed",&bubble::foliage_settings::seed},{"Player Entity ID (0 = none)",&bubble::foliage_settings::player}}) {
                auto& field=panel::add_field(section.children(),label,std::to_string(renderer->foliage->settings().*member),.30f);
                configure_property_field(field);
                field.get_inputbox().m_enter_func=[this,renderer,member](const std::string& text) {
                    std::uint32_t value; const auto [end,error]=std::from_chars(text.data(),text.data()+text.size(),value);
                    if(error!=std::errc{} || end!=text.data()+text.size() || !renderer->foliage) return;
                    const auto previous=renderer->foliage->settings(); auto next=previous; next.*member=value;
                    if(!renderer->foliage->configure(next)) return;
                    record_edit([renderer,previous]{if(renderer->foliage) renderer->foliage->configure(previous);},
                        [renderer,next]{if(renderer->foliage) renderer->foliage->configure(next);});
                };
                track_property_input(field.get_inputbox(),[renderer,member]{return renderer->foliage?std::to_string(renderer->foliage->settings().*member):"0";});
            }
            for (const auto& [label,member] : {std::pair{"Species Meshes (zero based)",&bubble::foliage_settings::species},
                {"LOD 1 Meshes",&bubble::foliage_settings::lod1},{"LOD 2 Meshes",&bubble::foliage_settings::lod2}}) {
                const auto read=[renderer,member] {
                    std::string text="[";
                    if(renderer->foliage) for(auto index:renderer->foliage->settings().*member) {if(text.size()>1) text+=",";text+=std::to_string(index);}
                    return text+"]";
                };
                auto& field=panel::add_field(section.children(),label,read(),.30f);configure_property_field(field);
                field.get_inputbox().m_enter_func=[this,renderer,member](const std::string& text) {
                    rapidjson::Document list;list.Parse(text.c_str(),text.size());
                    if(list.HasParseError() || !list.IsArray() || list.Size()>32 || !renderer->foliage || !renderer->m_modelo) return;
                    const auto previous=renderer->foliage->settings();auto next=previous;auto& indices=next.*member;indices.clear();
                    for(const auto& index:list.GetArray()) {if(!index.IsUint() || index.GetUint()>=renderer->m_modelo->meshes.size()) return;indices.push_back(index.GetUint());}
                    if(!renderer->foliage->configure(next)) return;
                    record_edit([renderer,previous]{if(renderer->foliage) renderer->foliage->configure(previous);},
                        [renderer,next]{if(renderer->foliage) renderer->foliage->configure(next);});
                };
                track_property_input(field.get_inputbox(),read);
            }
        }
        if (renderer->foliage) {
            for (const auto& [label,member] : {std::pair{"Foliage Width",&bubble::foliage_settings::width},
                {"Foliage Depth",&bubble::foliage_settings::depth},{"Chunk Size",&bubble::foliage_settings::chunk_size},
                {"Plants / m2",&bubble::foliage_settings::density},{"Near LOD",&bubble::foliage_settings::near_distance},
                {"Middle LOD",&bubble::foliage_settings::middle_distance},{"Far LOD",&bubble::foliage_settings::far_distance},
                {"LOD Transition",&bubble::foliage_settings::transition},{"Foliage Shadow Distance",&bubble::foliage_settings::shadow_distance},
                {"Foliage Wind",&bubble::foliage_settings::wind},{"Recovery Seconds",&bubble::foliage_settings::recovery},
                {"Player Radius",&bubble::foliage_settings::radius},{"Minimum Scale",&bubble::foliage_settings::min_scale},
                {"Maximum Scale",&bubble::foliage_settings::max_scale}}) {
                add_float(section.children(),label,renderer->foliage->settings().*member,
                    [renderer,member]{return renderer->foliage ? renderer->foliage->settings().*member : 0.f;},
                    [renderer,member](float x){if(renderer->foliage) {auto s=renderer->foliage->settings();s.*member=x;renderer->foliage->configure(s);}});
            }
        }
        auto& model_field = panel::add_field(section.children(),
            "Model", renderer->m_modelo ? renderer->m_modelo->get_source_path() : "", .30f);
        configure_property_field(model_field);
        auto* model_input = &model_field.get_inputbox();
        auto assign_model = [this, id, renderer](const std::filesystem::path& requested) {
            auto path = requested.is_absolute() ? requested : m_context->project_root / requested;
            try {
                if (commons::supports_model_import(path) && std::filesystem::is_regular_file(path))
                    path = import_native_model(path, m_context->project_root);
                auto model = std::make_unique<commons::model>(path.string());
                if (model->meshes.empty()) {
                    m_edit_status->set_buffer("Could not load model: " + requested.string());
                    if (m_model_import_error) m_model_import_error(path, "Não foi possível carregar o modelo.");
                    return;
                }
                if (renderer->foliage) {
                    const auto& config=renderer->foliage->settings();
                    for (const auto* indices : {&config.species,&config.lod1,&config.lod2})
                        for(auto index:*indices) if(index>=model->meshes.size())
                            throw std::runtime_error("Model does not contain all foliage species/LOD meshes.");
                }
                auto registry = m_context->registry;
                auto next = std::make_shared<commons::renderer>(model.release());
                next->my_object = id;
                next->reg = registry;
                next->visible = renderer->visible;
                next->cast_shadows = renderer->cast_shadows;
                next->receive_shadows = renderer->receive_shadows;
                next->bounds_padding = renderer->bounds_padding;
                next->local_instances = renderer->local_instances;
                next->particle_layer = renderer->particle_layer;
                next->foliage = renderer->foliage;
                auto apply = [registry, id](const auto& component) {
                    registry->entities[id][commons::renderer::mask] = component;
                };
                apply(next);
                m_context->record_action(
                    [apply, renderer]() { apply(renderer); },
                    [apply, next]() { apply(next); });
                refresh();
            } catch (const std::exception& error) {
                m_edit_status->set_buffer(error.what());
                if (m_model_import_error) m_model_import_error(path, error.what());
            }
        };
        model_input->m_enter_func = [assign_model](const std::string& path) { assign_model(path); };
        m_asset_targets.push_back({model_input, assign_model});

        if (!renderer->m_modelo)
            return;
        for (std::size_t index = 0; index < renderer->m_modelo->meshes.size(); ++index) {
            auto& group = section.children().add<bgui::tree>("Malha " + std::to_string(index + 1), .30f, true);
            add_mesh_instances(group.children(), id, renderer, index);
            build_mesh_material_editor(*this, group.children(), m_context, renderer, index,
                [this](auto* element, auto assign) { m_asset_targets.push_back({element, std::move(assign)}); },
                [this](std::string message) { if (m_edit_status) m_edit_status->set_buffer(std::move(message)); });
        }
    }

    std::map<std::pair<entity_id, std::size_t>, std::size_t> m_instance_selection;

    void add_mesh_instances(bgui::linear& content, entity_id id,
        const std::shared_ptr<commons::renderer>& renderer, std::size_t mesh_index) {
        const auto model = renderer->m_modelo;
        auto& mesh = model->meshes[mesh_index];
        const auto count = mesh.instances().size();
        const auto key = std::pair{id, mesh_index};
        const auto selected = m_instance_selection.find(key);
        const bool editing = selected != m_instance_selection.end();
        const auto index = count && editing ? std::min(selected->second, count - 1) : 0;
        auto& group = content.add<bgui::tree>(
            tr("Instances") + " (" + std::to_string(count) + ")", .30f, editing).children();
        const std::weak_ptr<editor_context> context = m_context;
        const auto current = [context, renderer, id, model, mesh_index]() -> commons::mesh* {
            const auto live = context.lock();
            if (!live || live->is_playing || live->locked_entities.contains(id) ||
                live->registry->get<commons::renderer>(id) != renderer || renderer->m_modelo != model ||
                mesh_index >= model->meshes.size()) return nullptr;
            return &model->meshes[mesh_index];
        };
        const auto replace = [this, current](auto change) {
            auto* target = current();
            if (!target) return;
            auto before = target->getInstances();
            auto after = target->getInstances();
            if (!change(after)) return;
            target->setInstances(after);
            m_context->record_action(
                [current, before = std::move(before)] { if (auto* live = current()) live->setInstances(before); },
                [current, after = std::move(after)] { if (auto* live = current()) live->setInstances(after); });
            m_refresh_requested = true;
        };
        const auto select = [this, key](std::size_t next) {
            m_instance_selection[key] = next;
            m_refresh_requested = true;
        };
        const auto button = [mesh_index](bgui::linear& row, const char* label, const char* action, auto callback) {
            auto& item = row.add<bgui::button>(tr(label), .30f, callback);
            item.id = std::string("instance-") + action + "-" + std::to_string(mesh_index);
            item.add_class("editor-input");
            item.style.layout.require_mode(bgui::mode::wrap_content, bgui::mode::pixel);
            item.style.layout.require_height(bgui::mode::pixel, 22.f);
        };
        const auto insert_pose = [](std::vector<commons::transform>& poses, std::size_t index) -> commons::transform& {
            // Transform owns its target. Assign into constructed values before swapping vector storage.
            std::vector<commons::transform> resized(poses.size() + 1);
            for (std::size_t i = 0; i < poses.size(); ++i) {
                auto& destination = resized[i < index ? i : i + 1];
                destination = poses[i];
                destination.reg = poses[i].reg;
                destination.my_object = poses[i].my_object;
                destination.m_usar_target = poses[i].m_usar_target;
            }
            poses.swap(resized);
            return poses[index];
        };
        const auto has_capacity = [this, model] {
            std::size_t total{};
            for (const auto& item : model->meshes) total += item.instances().size();
            if (total < commons::renderer::instance_limit) return true;
            if (m_edit_status) m_edit_status->set_buffer(tr("Instance limit reached"));
            return false;
        };
        if (count) {
            auto& navigation = group.add<bgui::linear>(bgui::orientation::horizontal);
            configure_property_row(navigation);
            if (count > 1) button(navigation, "Previous", "previous", [select, index, count] {
                select(index == 0 ? count - 1 : index - 1);
            });
            auto& field = panel::add_field(navigation, tr("Instance") + " / " + std::to_string(count),
                std::to_string(index + 1), .30f);
            configure_property_field(field);
            field.style.layout.require_width(bgui::mode::stretch);
            auto& input = field.get_inputbox();
            input.id = "instance-index-" + std::to_string(mesh_index);
            input.m_enter_func = [this, select, count](const std::string& text) {
                std::size_t number{};
                const auto [end, error] = std::from_chars(text.data(), text.data() + text.size(), number);
                if (error == std::errc{} && end == text.data() + text.size() && number > 0 && number <= count)
                    select(number - 1);
                else if (m_edit_status) m_edit_status->set_buffer(tr("Invalid instance number"));
            };
            if (count > 1) button(navigation, "Next", "next", [select, index, count] {
                select((index + 1) % count);
            });
        }
        auto& actions = group.add<bgui::linear>(bgui::orientation::horizontal);
        configure_property_row(actions);
        button(actions, "Add Instance", "add", [this, select, replace, insert_pose, has_capacity, renderer, id] {
            replace([&](auto& instances) {
                if (!has_capacity()) return false;
                auto& pose = insert_pose(instances, instances.size());
                if (!renderer->local_instances) {
                    const auto origin = m_context->registry->get<commons::transform>(id);
                    if (origin) {
                        pose.set_position(origin->get_world_position());
                        pose.set_rotation(origin->get_world_rotation());
                        const auto world = origin->get_world_model_matrix();
                        glm::vec3 scale, translation, skew;
                        glm::vec4 perspective;
                        glm::quat rotation;
                        if (glm::decompose(world, scale, rotation, translation, skew, perspective))
                            pose.set_scale({scale.x, scale.y, scale.z});
                    }
                }
                select(instances.size() - 1);
                return true;
            });
        });
        if (!count) return;
        button(actions, "Duplicate Instance", "duplicate", [select, replace, insert_pose, has_capacity, index] {
            replace([&](auto& instances) {
                if (index >= instances.size() || !has_capacity()) return false;
                auto& copy = insert_pose(instances, index + 1);
                copy = instances[index];
                select(index + 1);
                return true;
            });
        });
        button(actions, "Remove Instance", "remove", [select, replace, index] {
            replace([&](auto& instances) {
                if (index >= instances.size()) return false;
                instances.erase(instances.begin() + index);
                select(index == instances.size() && index > 0 ? index - 1 : index);
                return true;
            });
        });
        for (const auto& [name, get, set] : {
                std::tuple{"Position", &commons::transform::get_position, &commons::transform::set_position},
                std::tuple{"Rotation", &commons::transform::get_rotation, &commons::transform::set_rotation},
                std::tuple{"Scale", &commons::transform::get_scale, &commons::transform::set_scale}}) {
            const auto read = [current, index, get] {
                const auto* live = current();
                return live && index < live->instances().size() ? (live->instances()[index].*get)() : bgui::vec3{};
            };
            add_vec_field(group, name, (mesh.instances()[index].*get)(), read,
                [current, index, get, set](std::size_t axis, float value) {
                    auto* live = current();
                    if (!live || index >= live->instances().size() || !std::isfinite(value)) return;
                    auto instances = live->getInstances();
                    auto vector = (instances[index].*get)();
                    vector[axis] = value;
                    (instances[index].*set)(vector);
                    live->setInstances(std::move(instances));
                });
        }
    }

    void add_script(entity_id id, const std::shared_ptr<commons::code>& script) {
        if (!script) return;
        auto entries = script->scripts;
        entries.insert(entries.begin(), script);
        for (std::size_t index = 0; index < entries.size(); ++index) {
            auto& section = add_section("Lua Script " + std::to_string(index + 1), true,
                [this, id, script, index, entry=entries[index]]() {
                    const auto current=m_context->registry->get<commons::code>(id);
                    if(current!=script || index>script->scripts.size() ||
                        (index && script->scripts[index-1]!=entry)) {refresh();return;}
                    std::string error;
                    if(!remove_lua_script(m_context,id,index,error)) {
                        if(m_edit_status) m_edit_status->set_buffer(error);
                        return;
                    }
                    refresh();
                });
            auto& input = panel::add_input(section.children(),
                entries[index]->file, "Drop a Lua script or enter its path", .30f);
            configure_property_input(input);
            input.style.layout.require_width(bgui::mode::match_parent);
            auto assign = [this, id, index](const std::filesystem::path& path) {
                std::string error;
                if (attach_lua_script(m_context, id, path, error, index)) refresh();
                else m_edit_status->set_buffer(error);
            };
            input.m_enter_func = [assign](const std::string& path) { assign(path); };
            m_asset_targets.push_back({&input, assign});
            auto entry = entries[index];
            std::string error;
            if (!entry->load_properties(error)) {
                section.children().add<bgui::text>(error, .30f);
                continue;
            }
            for (const auto& property : entry->properties)
                add_script_property(section.children(), id, entry, property);
        }
    }

    static bool is_script_image(const std::filesystem::path& path) {
        auto extension = path.extension().string();
        std::transform(extension.begin(), extension.end(), extension.begin(),
            [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
        return extension == ".png" || extension == ".jpg" || extension == ".jpeg" ||
            extension == ".bmp" || extension == ".tga";
    }

    void add_script_property(bgui::linear& content, entity_id id,
        const std::shared_ptr<commons::code>& script, const commons::script_property& property) {
        using value_type = commons::script_property::value_type;
        auto change = [this, id, script, property](const value_type& next) {
            auto updated = property;
            updated.value = next;
            editor_api(m_context).set_script_property(id, script, updated);
        };
        if (property.type == "entity") {
            const auto registry = m_context->registry;
            const auto current = std::get<std::uint32_t>(property.value);
            std::vector<entity_id> ids{0};
            std::vector<std::string> labels{"Nenhuma"};
            std::size_t selected = 0;
            for (const auto& [candidate, components] : registry->entities) {
                if (m_context->editor_camera_entity == candidate ||
                    !components.contains(commons::transform::mask)) continue;
                if (candidate == current) selected = ids.size();
                ids.push_back(candidate);
                labels.push_back(entity_name(candidate) + " (#" + std::to_string(candidate) + ")");
            }
            if (current && selected == 0) {
                selected = ids.size();
                ids.push_back(current);
                labels.push_back("Entidade ausente (#" + std::to_string(current) + ")");
            }
            content.add<bgui::text>(property.name, .30f);
            auto& picker = content.add<bgui::combo_box>(labels, .30f, selected);
            picker.add_class("lua-property-entity");
            picker.add_class("lua-entity-" + property.name);
            picker.style.layout.require_mode(bgui::mode::match_parent, bgui::mode::pixel);
            picker.style.layout.require_height(bgui::mode::pixel, 24.f);
            picker.set_on_change([this, change, ids = std::move(ids)](std::size_t index, const std::string&) {
                const auto target = ids[index];
                if (target && !m_context->registry->is_alive(target)) return;
                change(target);
            });
        } else if (property.type == "boolean") {
            auto& checkbox = panel::add_checkbox(content, property.name, .30f, std::get<bool>(property.value));
            checkbox.set_on_change([change](bool value) { change(value); });
        } else if (property.type == "color") {
            content.add<bgui::text>(property.name, .30f);
            const auto color = std::get<std::array<float, 4>>(property.value);
            auto& picker = panel::add_color(content, bgui::color{color[0], color[1], color[2], color[3]});
            picker.set_on_change([change](const bgui::color& value) {
                change(std::array<float, 4>{value.x, value.y, value.z, value.w});
            });
            auto& alpha = panel::add_field(content, property.name + " Alpha", std::to_string(color[3]), .30f,
                [this, script, name = property.name, change](const std::string& text) {
                    float value{};
                    const auto parsed = std::from_chars(text.data(), text.data() + text.size(), value);
                    if (parsed.ec != std::errc{} || parsed.ptr != text.data() + text.size() ||
                        !std::isfinite(value) || value < 0 || value > 1) {
                        m_edit_status->set_buffer("Alpha must be between 0 and 1."); return;
                    }
                    for (const auto& current : script->properties) {
                        if (current.name != name || current.type != "color") continue;
                        auto next = std::get<std::array<float, 4>>(current.value);
                        next[3] = value;
                        change(next);
                        break;
                    }
                });
            configure_property_field(alpha);
        } else {
            const auto buffer = property.type == "number" ? std::to_string(std::get<double>(property.value)) :
                std::get<std::string>(property.value);
            auto assign = [this, change, type = property.type](const std::string& text) {
                if (type == "number") {
                    double value{};
                    const auto result = std::from_chars(text.data(), text.data() + text.size(), value);
                    if (result.ec != std::errc{} || result.ptr != text.data() + text.size() || !std::isfinite(value)) {
                        m_edit_status->set_buffer("Invalid number."); return;
                    }
                    change(value);
                } else if (type == "image" && !text.empty()) {
                    const auto path = std::filesystem::absolute(std::filesystem::path(text).is_absolute()
                        ? std::filesystem::path(text) : m_context->project_root / text).lexically_normal();
                    std::error_code error;
                    if (!std::filesystem::is_regular_file(path, error) || !is_script_image(path)) {
                        m_edit_status->set_buffer("Choose an image file."); return;
                    }
                    const auto relative = path.lexically_relative(m_context->project_root);
                    change(!relative.empty() && *relative.begin() != ".." ? relative.generic_string() : path.string());
                } else change(text);
            };
            auto& field = panel::add_field(content, property.name, buffer, .30f, assign);
            configure_property_field(field);
            field.add_class("lua-property-" + property.type);
            if (property.type == "image") m_asset_targets.push_back({&field.get_inputbox(),
                [assign](const std::filesystem::path& path) { assign(path.string()); }});
        }
    }

    void add_camera(
        const entity_id id,
        const std::shared_ptr<commons::camera>& camera
    ) {
        auto& section = add_section(
            "Camera",
            m_context->editor_camera_entity != id,
            [this, id]() { remove_component<commons::camera>(id); }
        );
        auto& content = section.children();

        add_float(
            content,
            "Field of View",
            camera->config.fov,
            [camera]() { return camera->config.fov; },
            [camera](float value) { camera->config.fov = std::clamp(value, 1.f, 179.f); }
        );
        add_float(
            content,
            "Near Clip",
            camera->config.corte_curto,
            [camera]() { return camera->config.corte_curto; },
            [camera](float value) {
                if (value > 0.f && value < camera->config.corte_longo)
                    camera->config.corte_curto = value;
            }
        );
        add_float(
            content,
            "Far Clip",
            camera->config.corte_longo,
            [camera]() { return camera->config.corte_longo; },
            [camera](float value) {
                if (value > camera->config.corte_curto) camera->config.corte_longo = value;
            }
        );
        add_float(
            content,
            "Orthographic Scale",
            camera->config.scale,
            [camera]() { return camera->config.scale; },
            [camera](float value) { if (value > 0.f) camera->config.scale = value; }
        );

        content.add<bgui::text>(tr("With skybox disabled, the atmosphere gradient is used."), .30f);
        auto& skybox_enabled = panel::add_checkbox(content,
            "Enable Skybox", .30f, camera->config.use_skybox);
        skybox_enabled.set_on_change([this, camera](bool enabled) {
            const bool previous = camera->config.use_skybox;
            if (previous == enabled) return;
            camera->config.use_skybox = enabled;
            m_context->record_action(
                [camera, previous]() { camera->config.use_skybox = previous; },
                [camera, enabled]() { camera->config.use_skybox = enabled; });
        });
        auto& row = content.add<bgui::linear>(bgui::orientation::horizontal);
        configure_property_row(row);
        auto& label = row.add<bgui::text>(tr("Cubemap image (4 x 3 cross)"), .30f);
        configure_property_label(label);
        auto& input = panel::add_input(row, camera->config.skybox_image, "Drop a horizontal cross image", .30f);
        configure_property_input(input);
        auto assign = [this, camera](const std::filesystem::path& path) {
            auto before = camera->config.skybox_image;
            auto after = path.generic_string();
            if (path.is_absolute() && !m_context->project_root.empty()) {
                const auto relative = path.lexically_relative(m_context->project_root);
                if (!relative.empty() && *relative.begin() != "..") after = relative.generic_string();
            }
            camera->skybox_asset_root = m_context->project_root.string();
            camera->config.skybox_image = after;
            m_context->record_action(
                [camera, before]() { camera->config.skybox_image = before; },
                [camera, after]() { camera->config.skybox_image = after; });
        };
        input.m_enter_func = [assign](const std::string& path) { assign(path); };
        m_asset_targets.push_back({&input, assign});
        if (camera->config.skybox_image.empty() && std::any_of(camera->skybox_faces.begin(), camera->skybox_faces.end(),
                [](const auto& path) { return !path.empty(); }))
            content.add<bgui::text>("Legacy six-face cubemap loaded; select a cross image to replace it.", 0.25f);
        add_rgb_picker(content, "Atmosphere Zenith", [camera] { return camera->config.atmosphere_zenith; },
            [camera](bgui::vec3 value) { camera->config.atmosphere_zenith = value; });
        add_rgb_picker(content, "Atmosphere Horizon", [camera] {
            auto c = camera->config.sky_solid_color; return bgui::vec3{c.r,c.g,c.b}; },
            [camera](bgui::vec3 v) { camera->config.sky_solid_color = {v.x,v.y,v.z,1.f}; });

        auto& fog_enabled = panel::add_checkbox(content,
            "Enable Fog", .30f, camera->config.fog_enabled);
        fog_enabled.set_on_change([this, camera](bool enabled) {
            const bool previous = camera->config.fog_enabled;
            if (previous == enabled) return;
            camera->config.fog_enabled = enabled;
            m_context->record_action(
                [camera, previous]() { camera->config.fog_enabled = previous; },
                [camera, enabled]() { camera->config.fog_enabled = enabled; });
        });
        add_float(content, "Fog Density", camera->config.fog_density,
            [camera]() { return camera->config.fog_density; },
            [camera](float value) {
                if (std::isfinite(value) && value >= 0.f)
                    camera->config.fog_density = value;
            });
        add_float(content, "Fog Min Distance", camera->config.fog_min_distance,
            [camera]() { return camera->config.fog_min_distance; },
            [camera](float value) {
                if (std::isfinite(value) && value >= 0.f && value < camera->config.fog_max_distance)
                    camera->config.fog_min_distance = value;
            });
        add_float(content, "Fog Max Distance", camera->config.fog_max_distance,
            [camera]() { return camera->config.fog_max_distance; },
            [camera](float value) {
                if (std::isfinite(value) && value > camera->config.fog_min_distance)
                    camera->config.fog_max_distance = value;
            });
        add_rgb_picker(content, "Fog", [camera] {
            auto c = camera->config.fog_color; return bgui::vec3{c.r,c.g,c.b}; },
            [camera](bgui::vec3 v) { camera->config.fog_color = {v.x,v.y,v.z,1.f}; });

        using commons::ambient_occlusion_mode;
        using commons::camera_post_processing;
        auto& post = add_section("Camera Post-processing", false, {}).children();
        post.add<bgui::text>("Pós-processamento GLSL", .30f);
        auto& fragment = post.add<bgui::inputbox>(camera->config.post_processing.fragment_shader,
            "Arquivo .frag relativo ao projeto", .30f,
            [this, camera](const std::string& value) {
                if (m_context->is_playing || !m_context->registry->is_alive(camera->my_object) ||
                    m_context->registry->get<commons::camera>(camera->my_object) != camera) return;
                const auto previous = camera->config.post_processing.fragment_shader;
                camera->config.post_processing.fragment_shader = value;
                camera->skybox_asset_root = m_context->project_root.string();
                m_context->record_action(
                    [camera, previous] { camera->config.post_processing.fragment_shader = previous; },
                    [camera, value] { camera->config.post_processing.fragment_shader = value; });
                refresh();
            });
        fragment.style.layout.require_mode(bgui::mode::match_parent, bgui::mode::wrap_content);
        std::string stack_text;
        for (const auto& pass : camera->config.post_processing.fragment_shaders) {
            if (!stack_text.empty()) stack_text += "; ";
            stack_text += pass;
        }
        post.add<bgui::text>("Passes adicionais em ordem (separados por ;)", .30f);
        auto& stack = post.add<bgui::inputbox>(stack_text, "shaders/ps1.frag; shaders/fade.frag", .30f,
            [this,camera](const std::string& text) {
                if (m_context->is_playing || m_context->registry->get<commons::camera>(camera->my_object)!=camera) return;
                std::vector<std::string> next;
                std::size_t begin=0;
                while (begin<text.size()) {
                    const auto end=text.find(';',begin);
                    auto path=text.substr(begin,end==std::string::npos?end:end-begin);
                    const auto first=path.find_first_not_of(" \t\r\n");
                    if (first!=std::string::npos) next.push_back(path.substr(first,path.find_last_not_of(" \t\r\n")-first+1));
                    if (end==std::string::npos) break;
                    begin=end+1;
                }
                auto candidate=camera->config.post_processing;candidate.fragment_shaders=next;
                if (!candidate.valid()) return;
                const auto previous=camera->config.post_processing.fragment_shaders;
                camera->config.post_processing.fragment_shaders=next;
                camera->skybox_asset_root=m_context->project_root.string();
                m_context->record_action(
                    [camera,previous]{camera->config.post_processing.fragment_shaders=previous;},
                    [camera,next]{camera->config.post_processing.fragment_shaders=next;});
                refresh();
            });
        stack.style.layout.require_mode(bgui::mode::match_parent,bgui::mode::wrap_content);
        auto& uniform_status = post.add<bgui::text>("", .30f);
        uniform_status.set_enable(false);
        const auto uniform_context = std::weak_ptr<editor_context>(m_context);
        const auto live_camera = [uniform_context, camera] {
            const auto context = uniform_context.lock();
            return context && !context->is_playing && context->registry &&
                context->registry->get<commons::camera>(camera->my_object) == camera;
        };
        const auto edit_uniforms = [&](const std::string& fragment_path) {
        build_shader_uniform_editor(post, "ambient_occlusion.vert",
            fragment_path.empty() ? std::string{} : (m_context->project_root / fragment_path).string(),
            [camera] { return camera->config.post_processing.parameters; },
            [uniform_context, camera, live_camera](const commons::material& next) {
                if (!live_camera()) return false;
                const auto previous = camera->config.post_processing.parameters;
                camera->config.post_processing.parameters = next;
                uniform_context.lock()->record_action(
                    [camera, previous, live_camera] { if (live_camera()) camera->config.post_processing.parameters = previous; },
                    [camera, next, live_camera] { if (live_camera()) camera->config.post_processing.parameters = next; });
                return true;
            }, [&uniform_status](std::string message) {
                uniform_status.set_enable(!message.empty());
                uniform_status.set_buffer(std::move(message));
            });
        };
        edit_uniforms(camera->config.post_processing.fragment_shader);
        for (const auto& pass : camera->config.post_processing.fragment_shaders) {
            post.add<bgui::text>(pass,.28f);
            edit_uniforms(pass);
        }
        post.add<bgui::text>(tr("Ambient Occlusion"), .30f);
        auto& mode = post.add<bgui::combo_box>(std::vector<std::string>{"Off", "SSAO", "HBAO", "GTAO"},
            .30f, static_cast<std::size_t>(camera->config.post_processing.occlusion));
        mode.style.layout.require_mode(bgui::mode::match_parent, bgui::mode::pixel);
        mode.style.layout.require_height(bgui::mode::pixel, 24.f);
        mode.set_on_change([this, camera](std::size_t index, const std::string&) {
            const auto previous = camera->config.post_processing.occlusion;
            const auto selected = static_cast<ambient_occlusion_mode>(index);
            if (previous == selected) return;
            camera->config.post_processing.occlusion = selected;
            m_context->record_action(
                [camera, previous]() { camera->config.post_processing.occlusion = previous; },
                [camera, selected]() { camera->config.post_processing.occlusion = selected; });
        });
        add_float(post, "AO Radius", camera->config.post_processing.radius,
            [camera]() { return camera->config.post_processing.radius; },
            [camera](float v) { camera->config.post_processing.radius =
                std::clamp(v, camera_post_processing::min_radius, camera_post_processing::max_radius); });
        add_float(post, "AO Strength", camera->config.post_processing.strength,
            [camera]() { return camera->config.post_processing.strength; },
            [camera](float v) { camera->config.post_processing.strength = std::clamp(v, 0.f, 1.f); });

        auto& orthographic = panel::add_checkbox(content,
            "Orthographic",
            .30f,
            camera->config.flag_orth
        );
        orthographic.set_on_change(
            [this, camera](bool enabled) {
                const bool previous = camera->config.flag_orth;
                if (previous == enabled)
                    return;
                camera->config.flag_orth = enabled;
                m_context->record_action(
                    [camera, previous]() { camera->config.flag_orth = previous; },
                    [camera, enabled]() { camera->config.flag_orth = enabled; }
                );
            }
        );

    }

    template<class Content, class Component>
    void add_toggle(Content& content, const std::string& label,
        std::shared_ptr<Component> component, bool Component::*field) {
        auto& checkbox = panel::add_checkbox(content, label, .30f, component.get()->*field);
        checkbox.set_on_change([this, component, field](bool enabled) {
            const bool previous = component.get()->*field;
            if (previous == enabled) return;
            component.get()->*field = enabled;
            m_context->record_action(
                [component, field, previous]() { component.get()->*field = previous; },
                [component, field, enabled]() { component.get()->*field = enabled; });
        });
    }

    void add_directional_light(
        const entity_id id,
        const std::shared_ptr<commons::directional_light>& light
    ) {
        auto& section = add_section(
            "Directional Light",
            true,
            [this, id]() {
                remove_component<commons::directional_light>(id);
            }
        );
        auto& content = section.children();

        add_toggle(content, "Shadows", light, &commons::directional_light::shadows);
        add_float(content, "Shadow Resolution", static_cast<float>(light->shadow_resolution),
            [light]() { return static_cast<float>(light->shadow_resolution); },
            [light](float v) { light->shadow_resolution = static_cast<int>(std::clamp(v, 128.f, 8192.f)); });
        add_float(content, "Shadow Distance", light->shadow_distance,
            [light]() { return light->shadow_distance; }, [light](float v) { light->shadow_distance = v; });
        add_float(content, "Shadow Bias", light->shadow_bias,
            [light]() { return light->shadow_bias; }, [light](float v) { light->shadow_bias = v; });
        add_float(content, "Shadow Strength", light->shadow_strength,
            [light]() { return light->shadow_strength; }, [light](float v) { light->shadow_strength = v; });
        add_vec_field(
            content,
            "Direction",
            light->direction,
            [light]() { return light->direction; },
            [light](std::size_t axis, float value) {
                light->direction[axis] = value;
            }
        );
        add_rgb_picker(content, "Ambient", [light] { return light->ambient; },
            [light](bgui::vec3 v) { light->ambient = v; });
        add_rgb_picker(content, "Color", [light] { return light->color; },
            [light](bgui::vec3 v) { light->color = v; });
        add_float(
            content,
            "Intensity",
            light->intensity,
            [light]() { return light->intensity; },
            [light](float value) { light->intensity = value; }
        );
    }

    void add_spot_light(
        const entity_id id,
        const std::shared_ptr<commons::spot_light>& light
    ) {
        auto& section = add_section(
            "Spot Light",
            true,
            [this, id]() { remove_component<commons::spot_light>(id); }
        );
        auto& content = section.children();
        add_toggle(content, "Shadows", light, &commons::spot_light::shadows);
        add_float(content, "Shadow Distance", light->shadow_distance,
            [light]() { return light->shadow_distance; },
            [light](float v) { light->shadow_distance = std::clamp(v, 1.f, 10000.f); });
        add_float(content, "Shadow Bias", light->shadow_bias,
            [light]() { return light->shadow_bias; },
            [light](float v) { light->shadow_bias = std::clamp(v, 0.f, 0.1f); });
        add_float(content, "Shadow Strength", light->shadow_strength,
            [light]() { return light->shadow_strength; },
            [light](float v) { light->shadow_strength = std::clamp(v, 0.f, 1.f); });
        add_vec_field(content, "Position", light->position,
            [light]() { return light->position; },
            [light](std::size_t axis, float value) { light->position[axis] = value; });
        add_vec_field(content, "Direction", light->direction,
            [light]() { return light->direction; },
            [light](std::size_t axis, float value) { light->direction[axis] = value; });
        content.add<bgui::text>(tr("Color"), .30f);
        auto& color_picker = panel::add_color(content,
            bgui::color{light->color.x, light->color.y, light->color.z, 1.f});
        color_picker.set_on_change([this, light](const bgui::color& color) {
            const auto previous = light->color;
            const bgui::vec3 next{color.x, color.y, color.z};
            if (previous == next)
                return;
            light->color = next;
            m_context->record_action(
                [light, previous]() { light->color = previous; },
                [light, next]() { light->color = next; });
        });
        add_float(content, "Intensity", light->intensity,
            [light]() { return light->intensity; },
            [light](float value) { light->intensity = value; });
        add_float(content, "Constant Attenuation", light->constant,
            [light]() { return light->constant; },
            [light](float value) { light->constant = value; });
        add_float(content, "Linear Attenuation", light->linear,
            [light]() { return light->linear; },
            [light](float value) { light->linear = value; });
        add_float(content, "Quadratic Attenuation", light->quadratic,
            [light]() { return light->quadratic; },
            [light](float value) { light->quadratic = value; });
        add_float(content, "Inner Cutoff (degrees)", light->inner_cutoff,
            [light]() { return light->inner_cutoff; },
            [light](float value) { light->set_inner_cutoff(value); });
        add_float(content, "Outer Cutoff (degrees)", light->outer_cutoff,
            [light]() { return light->outer_cutoff; },
            [light](float value) { light->set_outer_cutoff(value); });
    }

    void add_sound_listener(
        const entity_id id,
        const std::shared_ptr<commons::sound_listener>& listener
    ) {
        auto& section = add_section(
            "Sound Listener",
            true,
            [this, id]() { remove_component<commons::sound_listener>(id); }
        );
        add_toggle(section.children(), "Enabled", listener, &commons::sound_listener::enabled);
    }

    void add_sound_player(
        const entity_id id,
        const std::shared_ptr<commons::sound_player>& player
    ) {
        auto& section = add_section(
            "Sound Player",
            true,
            [this, id]() { remove_component<commons::sound_player>(id); }
        );
        auto& content = section.children();
        auto& clip_field = panel::add_field(content, "Audio Clip", player->clip, .30f);
        configure_property_field(clip_field);
        auto& clip_input = clip_field.get_inputbox();
        const auto assign_clip = [this, player, input = &clip_input](
            const std::filesystem::path& requested
        ) {
            std::string next = requested.generic_string();
            if (requested.is_absolute() && !m_context->project_root.empty()) {
                const auto relative = requested.lexically_relative(m_context->project_root);
                if (!relative.empty() && *relative.begin() != "..")
                    next = relative.generic_string();
            }
            const auto previous = player->clip;
            if (previous == next)
                return;
            player->clip = next;
            input->set_buffer(next);
            m_context->record_action(
                [player, previous]() { player->clip = previous; },
                [player, next]() { player->clip = next; }
            );
        };
        clip_input.m_enter_func = [assign_clip](const std::string& path) {
            assign_clip(path);
        };
        track_property_input(clip_input, [player]() { return player->clip; });
        m_asset_targets.push_back({&clip_input, assign_clip});

        add_float(content, "Volume", player->volume,
            [player]() { return player->volume; },
            [player](float value) { player->volume = std::clamp(value, 0.f, 1.f); });
        add_float(content, "Pitch", player->pitch,
            [player]() { return player->pitch; },
            [player](float value) { player->pitch = std::clamp(value, 0.1f, 3.f); });
        add_float(content, "Area Radius", player->radius,
            [player]() { return player->radius; },
            [player](float value) { player->radius = std::clamp(value, 0.1f, 10000.f); });
        content.add<bgui::text>("Stereo pan · L blue / R orange", .30f);
        content.add<bgui::text>("Drag points · click graph to preview · -1 left / +1 right", .25f);
        auto& curve = content.add<bubble::stereo_pan_editor>(m_context, player);
        auto& preview = content.add<bgui::text>("L 0.707 / R 0.707", .30f);
        curve.on_preview = [&preview](bubble::stereo_gains gains) {
            const auto text = "L " + std::to_string(gains.left).substr(0,5) + " / R " + std::to_string(gains.right).substr(0,5);
            if (preview.get_buffer() != text) preview.set_buffer(text);
        };
        content.add<bgui::text>("Distance attenuation: linear, controlled by Area Radius", .25f);
        add_toggle(content, "Mirror pan edits", player, &commons::sound_player::mirror_pan);
        content.add<bgui::button>(tr("Reset stereo pan"), .30f, [&curve]() { curve.reset(); });
        add_toggle(content, "Looping", player, &commons::sound_player::looping);
        add_toggle(content, "Play On Awake", player, &commons::sound_player::play_on_awake);
    }

    template<typename Component>
    void add_component(const entity_id id) {
        if (!m_context || !m_context->registry)
            return;
        auto entity = commons::entity{
            id,
            m_context->registry->get_components(id)
        };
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
            }
        );
        refresh();
    }
};

}
