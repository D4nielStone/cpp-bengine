#pragma once
#include "../core/editor_context.hpp"
#include "asset_import.hpp"
#include "components/code.hpp"
#include "components/renderer.hpp"
#include "components/camera.hpp"
#include "components/hud.hpp"
#include "components/animation.hpp"
#include "components/sound_player.hpp"
#include <vector>

namespace editor::ui {
inline void relocate_scene_asset(const std::shared_ptr<editor_context>& context,
    const std::filesystem::path& requested_from, const std::filesystem::path& requested_to) {
    const auto root = std::filesystem::weakly_canonical(context->project_root);
    const auto from = std::filesystem::weakly_canonical(requested_from);
    const auto to = std::filesystem::weakly_canonical(requested_to);
    const auto absolute = [&](const std::string& text) {
        const std::filesystem::path path(text);
        return text.empty() ? path : std::filesystem::weakly_canonical(path.is_absolute() ? path : root / path);
    };
    std::function<void(const std::shared_ptr<commons::code>&)> update_script;
    update_script = [&](const auto& script) {
        if (!script) return;
        if (absolute(script->arquivoCompleto) == from || absolute(script->file) == from) {
            script->arquivoCompleto = to.string();
            script->file = std::filesystem::path(script->file).is_absolute() ? to.string() :
                to.lexically_relative(root).generic_string();
        }
        for (auto& property : script->properties) {
            if (property.type != "image") continue;
            auto& value = std::get<std::string>(property.value);
            if (absolute(value) == from)
                value = std::filesystem::path(value).is_absolute() ? to.string() :
                    to.lexically_relative(root).generic_string();
        }
        for (const auto& child : script->scripts) update_script(child);
    };
    context->registry->cada<commons::code>([&](auto id) { update_script(context->registry->get<commons::code>(id)); });
    context->registry->cada<commons::camera>([&](auto id) {
        const auto camera = context->registry->get<commons::camera>(id);
        const auto relocate = [&](std::string& value) {
            if (!value.empty() && absolute(value) == from)
                value = std::filesystem::path(value).is_absolute() ? to.string() : to.lexically_relative(root).generic_string();
        };
        relocate(camera->config.skybox_image);
        relocate(camera->config.post_processing.fragment_shader);
        for (auto& pass : camera->config.post_processing.fragment_shaders) relocate(pass);
        for (auto& face : camera->skybox_faces) relocate(face);
    });
    context->registry->cada<commons::hud>([&](auto id) {
        const auto h=context->registry->get<commons::hud>(id);
        for(const auto& e:h->elements) for(auto* value:{&e->font,&e->image,&e->shader}) {
            if(!value->empty() && absolute(*value)==from)
                *value=std::filesystem::path(*value).is_absolute() ? to.string() : to.lexically_relative(root).generic_string();
        }
    });
    context->registry->cada<commons::renderer>([&](auto id) {
        const auto renderer = context->registry->get<commons::renderer>(id);
        auto* model = renderer->m_modelo;
        if (!model) return;
        const bool moving_model = absolute(model->get_source_path()) == from;
        if (moving_model) model->relocate_source_path(to);
        for (auto& mesh : model->meshes) {
            auto material = mesh.getMaterial();
            if (!material.vertex_shader.empty() && absolute(material.vertex_shader) == from) material.vertex_shader = to.string();
            if (!material.fragment_shader.empty() && absolute(material.fragment_shader) == from) material.fragment_shader = to.string();
            for (auto& [name, texture] : material.textures) {
                const auto path = absolute(texture.path);
                if (path == from) texture.path = to.string();
                else if (moving_model && path_inside(path, from.parent_path())) {
                    const auto relocated = to.parent_path() / path.lexically_relative(from.parent_path());
                    if (std::filesystem::is_regular_file(relocated)) texture.path = relocated.string();
                }
            }
            mesh.setMaterial(material);
        }
    });
    context->registry->cada<commons::sound_player>([&](auto id) {
        const auto sound = context->registry->get<commons::sound_player>(id);
        if (absolute(sound->clip) == from)
            sound->clip = std::filesystem::path(sound->clip).is_absolute() ? to.string() :
                to.lexically_relative(root).generic_string();
    });
    context->registry->cada<commons::animation>([&](auto id) {
        const auto animation = context->registry->get<commons::animation>(id);
        if (absolute(animation->clip) == from)
            animation->clip = std::filesystem::path(animation->clip).is_absolute() ? to.string() :
                to.lexically_relative(root).generic_string();
    });
}

inline void remove_scene_asset(const std::shared_ptr<editor_context>& context,
    const std::filesystem::path& requested_asset) {
    if (!context || !context->registry) return;
    const auto root = std::filesystem::weakly_canonical(context->project_root);
    const auto asset = std::filesystem::weakly_canonical(requested_asset);
    const auto absolute = [&](const std::string& text) {
        const std::filesystem::path path(text);
        return text.empty() ? path : std::filesystem::weakly_canonical(path.is_absolute() ? path : root / path);
    };

    std::vector<std::uint32_t> remove_renderers, remove_scripts, remove_animations;
    context->registry->cada<commons::renderer>([&](auto id) {
        const auto renderer = context->registry->get<commons::renderer>(id);
        auto* model = renderer->m_modelo;
        if (model && absolute(model->get_source_path()) == asset) {
            remove_renderers.push_back(id);
            return;
        }
        if (!model) return;
        for (auto& mesh : model->meshes) {
            auto material = mesh.getMaterial();
            if (absolute(material.vertex_shader) == asset) material.vertex_shader.clear();
            if (absolute(material.fragment_shader) == asset) material.fragment_shader.clear();
            std::erase_if(material.textures, [&](const auto& entry) {
                return absolute(entry.second.path) == asset;
            });
            mesh.setMaterial(material);
        }
    });
    std::function<bool(const std::shared_ptr<commons::code>&)> remove_script_asset;
    remove_script_asset = [&](const auto& script) {
        if (!script) return false;
        if (absolute(script->arquivoCompleto) == asset || absolute(script->file) == asset)
            return true;
        for (auto& property : script->properties) {
            if (property.type != "image") continue;
            auto& value = std::get<std::string>(property.value);
            if (absolute(value) == asset) value.clear();
        }
        std::erase_if(script->scripts, [&](const auto& child) { return remove_script_asset(child); });
        return false;
    };
    context->registry->cada<commons::code>([&](auto id) {
        const auto script = context->registry->get<commons::code>(id);
        if (remove_script_asset(script)) {
            remove_scripts.push_back(id);
        }
    });
    context->registry->cada<commons::camera>([&](auto id) {
        const auto camera = context->registry->get<commons::camera>(id);
        const auto clear = [&](std::string& value) {
            if (!value.empty() && absolute(value) == asset) value.clear();
        };
        clear(camera->config.skybox_image);
        clear(camera->config.post_processing.fragment_shader);
        for (auto& pass : camera->config.post_processing.fragment_shaders) clear(pass);
        for (auto& face : camera->skybox_faces) clear(face);
    });
    context->registry->cada<commons::hud>([&](auto id) {
        const auto hud = context->registry->get<commons::hud>(id);
        for (const auto& element : hud->elements)
            for (auto* value : {&element->font, &element->image, &element->shader})
                if (!value->empty() && absolute(*value) == asset) value->clear();
    });
    context->registry->cada<commons::sound_player>([&](auto id) {
        const auto sound = context->registry->get<commons::sound_player>(id);
        if (absolute(sound->clip) == asset) {
            sound->clip.clear();
            sound->stop();
        }
    });
    context->registry->cada<commons::animation>([&](auto id) {
        const auto animation = context->registry->get<commons::animation>(id);
        if (absolute(animation->clip) == asset ||
            (animation->data && animation->data->source_path == asset))
            remove_animations.push_back(id);
    });
    for (const auto id : remove_renderers) context->registry->remove<commons::renderer>(id);
    for (const auto id : remove_scripts) context->registry->remove<commons::code>(id);
    for (const auto id : remove_animations) context->registry->remove<commons::animation>(id);
}
}
