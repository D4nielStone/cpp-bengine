#pragma once
#include "entity_clipboard.hpp"
#include "project_persistence_system.hpp"
#include "project_file_transaction.hpp"
#include <limits>
#include <set>

namespace editor::ui {
inline bool instantiate_prefab(const std::shared_ptr<editor_context>& context,
    const std::filesystem::path& path, std::string& error) {
    if (!context || context->is_playing) { error = "Pare a execução antes de adicionar objetos."; return false; }
    try {
        rapidjson::Document document;
        document.Parse(project_files::read(path).c_str());
        if (!document.IsObject() || !document.HasMember("prefab_root") || !document["prefab_root"].IsUint())
            throw std::runtime_error("Arquivo .bobject sem entidade raiz válida.");
        auto source = std::make_shared<editor_context>(std::make_shared<commons::ecs>());
        source->project_root = context->project_root;
        const auto camera_id = std::numeric_limits<std::uint32_t>::max();
        auto camera = source->registry->create(camera_id);
        source->registry->add<commons::camera>(camera);
        source->editor_camera_entity = camera.id;
        project_persistence_system loader(source->registry, camera.id, &source->entity_names,
            &source->hidden_entities, &source->locked_entities);
        loader.set_migration_writes_enabled(false);
        if (!loader.load(path.string(), error)) return false;
        source->selected_entity = document["prefab_root"].GetUint();
        if (!source->registry->is_alive(*source->selected_entity))
            throw std::runtime_error("Entidade raiz do prefab ausente.");
        auto root_transform = source->registry->get<commons::transform>(*source->selected_entity);
        if (!root_transform || root_transform->parent_id)
            throw std::runtime_error("A raiz do prefab não pode ter um pai externo.");
        std::set<std::uint32_t> descendants{*source->selected_entity};
        bool changed = true;
        while (changed) {
            changed = false;
            for (const auto id : source->registry->live_entities) {
                if (id == camera.id) continue;
                auto transform = source->registry->get<commons::transform>(id);
                if (transform && descendants.contains(transform->parent_id) && descendants.insert(id).second) changed = true;
            }
        }
        if (descendants.size() + 1 != source->registry->live_entities.size())
            throw std::runtime_error("O prefab contém entidades fora da sua hierarquia raiz.");
        entity_clipboard clipboard;
        const auto source_path = std::filesystem::absolute(path).lexically_normal();
        return clipboard.copy(source, error) && clipboard.paste(context, error, &source_path);
    } catch (const std::exception& failure) { error = failure.what(); return false; }
}

    inline bool refresh_prefab_instance(const std::shared_ptr<editor_context>& context,
        std::uint32_t root, const std::filesystem::path& path, std::string& error) {
        if (!context || context->is_playing) {
            error = "Pare a execução antes de atualizar prefabs.";
            return false;
        }
        if (!context->registry || !context->registry->is_alive(root)) {
            error = "Selecione uma instância de prefab válida.";
            return false;
        }
        try {
            std::set<std::uint32_t> descendants{root};
            bool changed = true;
            while (changed) {
                changed = false;
                for (const auto id : context->registry->live_entities) {
                    auto transform = context->registry->get<commons::transform>(id);
                    if (transform && descendants.contains(transform->parent_id) && descendants.insert(id).second)
                        changed = true;
                }
            }

            auto old_transform = context->registry->get<commons::transform>(root);
            if (!old_transform) throw std::runtime_error("A instância não possui transformação.");
            const auto old_parent = old_transform->parent_id;
            const auto old_world = old_transform->get_world_model_matrix();
            const auto old_name = context->entity_names.contains(root) ? context->entity_names.at(root) : std::string{"Entity"};
            const bool root_was_hidden = context->hidden_entities.contains(root);
            const bool root_was_locked = context->locked_entities.contains(root);

            std::unordered_map<std::uint32_t, std::unordered_map<commons::component::mask, std::shared_ptr<commons::component>>> old_entities;
            std::unordered_map<std::uint32_t, commons::component::mask> old_masks;
            std::unordered_map<std::uint32_t, std::string> old_names;
            std::unordered_set<std::uint32_t> previously_hidden, previously_locked;
            for (const auto id : descendants) {
                old_entities[id] = context->registry->entities.at(id);
                old_masks[id] = context->registry->mascaras.at(id);
                if (context->entity_names.contains(id)) old_names[id] = context->entity_names.at(id);
                if (context->hidden_entities.contains(id)) previously_hidden.insert(id);
                if (context->locked_entities.contains(id)) previously_locked.insert(id);
                context->registry->remove(id);
                context->entity_names.erase(id);
                context->hidden_entities.erase(id);
                context->locked_entities.erase(id);
                context->prefab_instances.erase(id);
            }
            context->selected_entity.reset();

            if (!instantiate_prefab(context, path, error)) {
                for (const auto& [id, components] : old_entities) {
                    context->registry->entities[id] = components;
                    context->registry->mascaras[id] = old_masks.at(id);
                    context->registry->live_entities.insert(id);
                }
                context->entity_names.insert(old_names.begin(), old_names.end());
                context->hidden_entities.insert(previously_hidden.begin(), previously_hidden.end());
                context->locked_entities.insert(previously_locked.begin(), previously_locked.end());
                context->prefab_instances[root] = std::filesystem::absolute(path).lexically_normal();
                context->selected_entity = root;
                return false;
            }
            if (!context->selected_entity) throw std::runtime_error("A instância atualizada perdeu sua raiz.");
            if (!context->undo_stack.empty()) context->undo_stack.pop_back();

            const auto new_root = *context->selected_entity;
            auto new_transform = context->registry->get<commons::transform>(new_root);
            if (!new_transform) throw std::runtime_error("O prefab atualizado não possui transformação.");
            if (old_parent && context->registry->is_alive(old_parent))
                new_transform->set_parent(old_parent, false);
            glm::vec3 scale, position, skew;
            glm::vec4 perspective;
            glm::quat rotation;
            if (glm::decompose(old_world, scale, rotation, position, skew, perspective)) {
                const auto euler = glm::degrees(glm::eulerAngles(rotation));
                new_transform->set_position({position.x, position.y, position.z});
                new_transform->set_rotation({euler.x, euler.y, euler.z});
                new_transform->set_scale({scale.x, scale.y, scale.z});
            }
            context->entity_names[new_root] = old_name;
            context->registry->entity_names[new_root] = old_name;
            if (root_was_hidden) context->hidden_entities.insert(new_root);
            if (root_was_locked) context->locked_entities.insert(new_root);
            context->prefab_instances[new_root] = std::filesystem::absolute(path).lexically_normal();

            std::unordered_map<std::uint32_t, std::unordered_map<commons::component::mask, std::shared_ptr<commons::component>>> new_entities;
            std::unordered_map<std::uint32_t, commons::component::mask> new_masks;
            std::unordered_map<std::uint32_t, std::string> new_names;
            std::unordered_set<std::uint32_t> new_hidden, new_locked;
            // Capture the new prefab subtree explicitly.
            std::set<std::uint32_t> new_descendants{new_root};
            bool new_changed = true;
            while (new_changed) {
                new_changed = false;
                for (const auto id : context->registry->live_entities) {
                    auto transform = context->registry->get<commons::transform>(id);
                    if (transform && new_descendants.contains(transform->parent_id) && new_descendants.insert(id).second)
                        new_changed = true;
                }
            }
            for (const auto id : new_descendants) {
                new_entities[id] = context->registry->entities.at(id);
                new_masks[id] = context->registry->mascaras.at(id);
                if (context->entity_names.contains(id)) new_names[id] = context->entity_names.at(id);
                if (context->hidden_entities.contains(id)) new_hidden.insert(id);
                if (context->locked_entities.contains(id)) new_locked.insert(id);
            }

            std::weak_ptr<editor_context> weak = context;
            const auto source = std::filesystem::absolute(path).lexically_normal();
            context->record_action([weak, old_entities, old_masks, old_names, previously_hidden, previously_locked,
                                    old_root = root, new_descendants, source]() {
                if (auto context = weak.lock()) {
                    for (const auto id : new_descendants) {
                        context->registry->remove(id);
                        context->entity_names.erase(id);
                        context->hidden_entities.erase(id);
                        context->locked_entities.erase(id);
                        context->prefab_instances.erase(id);
                    }
                    for (const auto& [id, components] : old_entities) {
                        context->registry->entities[id] = components;
                        context->registry->mascaras[id] = old_masks.at(id);
                        context->registry->live_entities.insert(id);
                    }
                    context->entity_names.insert(old_names.begin(), old_names.end());
                    context->hidden_entities.insert(previously_hidden.begin(), previously_hidden.end());
                    context->locked_entities.insert(previously_locked.begin(), previously_locked.end());
                    context->prefab_instances[old_root] = source;
                    context->selected_entity = old_root;
                }
            }, [weak, old_entities, old_masks, new_entities, new_masks, new_names, new_hidden, new_locked,
                old_descendants = descendants, new_descendants, new_root, source]() {
                if (auto context = weak.lock()) {
                    for (const auto id : old_descendants) {
                        context->registry->remove(id);
                        context->entity_names.erase(id);
                        context->hidden_entities.erase(id);
                        context->locked_entities.erase(id);
                        context->prefab_instances.erase(id);
                    }
                    for (const auto& [id, components] : new_entities) {
                        context->registry->entities[id] = components;
                        context->registry->mascaras[id] = new_masks.at(id);
                        context->registry->live_entities.insert(id);
                    }
                    context->entity_names.insert(new_names.begin(), new_names.end());
                    context->hidden_entities.insert(new_hidden.begin(), new_hidden.end());
                    context->locked_entities.insert(new_locked.begin(), new_locked.end());
                    context->prefab_instances[new_root] = source;
                    context->selected_entity = new_root;
                }
            });
            ++context->history_revision;
            return true;
        } catch (const std::exception& failure) {
            error = failure.what();
            return false;
        }
    }
}
