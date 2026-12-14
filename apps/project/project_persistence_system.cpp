#include "profiling/profiler.hpp"
#include "animation_assets.hpp"
#include "components/animation.hpp"
#include "components/pathfinder.hpp"
#include "components/hud.hpp"
#include "project_migration_manager.hpp"
#include <os/resource_files.hpp>
#include "project_persistence_system.hpp"
#include "project_file_transaction.hpp"
#include "loaders/material_asset.hpp"

#include "components/camera.hpp"
#include "components/code.hpp"
#include "components/directional_light.hpp"
#include "components/physics.hpp"
#include "components/renderer.hpp"
#include "components/sound_listener.hpp"
#include "components/sound_player.hpp"
#include "components/spot_light.hpp"
#include "components/terrain.hpp"
#include "components/transform.hpp"
#include "entities/entity.hpp"
#include "util/pbr_material.hpp"

#include <rapidjson/document.h>

#include <fstream>
#include <filesystem>
#include <iterator>
#include <limits>
#include <memory>
#include <optional>
#include <algorithm>
#include <cctype>
#include <cstring>
#include <string>
#include <string_view>
#include <unordered_map>
#include <utility>

namespace editor::ui {
namespace {

using component_mask = commons::component::mask;

std::string saved_state_key(const std::string& path) {
    std::error_code error;
    const auto absolute = std::filesystem::absolute(path, error);
    return (error ? std::filesystem::path(path) : absolute).lexically_normal().string();
}

bool is_number(const rapidjson::Value& value) {
    return value.IsNumber();
}

bool is_vector3(const rapidjson::Value& value) {
    if (!value.IsArray() || value.Size() != 3)
        return false;
    for (const auto& item : value.GetArray())
        if (!is_number(item))
            return false;
    return true;
}

bool is_color4(const rapidjson::Value& value) {
    if (!value.IsArray() || value.Size() != 4)
        return false;
    for (const auto& channel : value.GetArray())
        if (!is_number(channel))
            return false;
    return true;
}

bool is_scene_path(const std::filesystem::path& path) {
    auto extension = path.extension().string();
    std::transform(
        extension.begin(),
        extension.end(),
        extension.begin(),
        [](const unsigned char character) {
            return static_cast<char>(std::tolower(character));
        }
    );
    return extension == ".scene" || extension == ".world";
}

commons::color material_albedo(const commons::material& material) {
    const auto albedo = material.getUniforme("material.albedo");
    if (albedo.m_type == commons::uniform::type::Cor)
        return albedo.valor.color_value;
    if (albedo.m_type == commons::uniform::type::Cor_ptr &&
        albedo.ponteiro.color_ptr)
        return *albedo.ponteiro.color_ptr;
    return {};
}

bool validate_component(const std::string& name, const rapidjson::Value& value) {
    if (!value.IsObject())
        return false;

    if (name == "pathfinder") { commons::pathfinder path; return path.analyze(value); }
    if (name == "animation") { commons::animation clip; return clip.analyze(value); }
    if (name == "terrain") { commons::terrain terrain; return terrain.analyze(value); }

    if (name == "transform") {
        return value.HasMember("position") && is_vector3(value["position"]) &&
               value.HasMember("rotation") && is_vector3(value["rotation"]) &&
               value.HasMember("scale") && is_vector3(value["scale"]);
    }

    if (name == "renderer") {
        commons::renderer instance_validator;
        if (!instance_validator.analyze_instances(value)) return false;
        if (value.HasMember("model") && !value["model"].IsString())
            return false;
        for (const auto* key : {"cast_shadows", "receive_shadows"})
            if (value.HasMember(key) && !value[key].IsBool()) return false;
        if (value.HasMember("visible") && !value["visible"].IsBool())
            return false;
        if (!value.HasMember("model") && !value.HasMember("visible"))
            return false;
        if (!value.HasMember("materials"))
            return true;
        if (!value["materials"].IsArray())
            return false;
        for (const auto& material : value["materials"].GetArray()) {
            if (material.IsObject() && material.HasMember("file") &&
                (!material["file"].IsString() || material["file"].GetStringLength()==0 ||
                 material["file"].GetStringLength()!=std::strlen(material["file"].GetString()))) return false;
            if (!material.IsObject() || !material.HasMember("albedo") ||
                !is_color4(material["albedo"]))
                return false;
            for (const auto& factor : commons::pbr_factors) {
                if (material.HasMember(factor.name) &&
                    (!material[factor.name].IsNumber() ||
                     !(material[factor.name].GetDouble() >= 0.0 &&
                       material[factor.name].GetDouble() <= 1.0)))
                    return false;
            }
            if (material.HasMember("world_texture") && !material["world_texture"].IsBool())
                return false;
            for (const auto& factor : commons::texture_factors)
                if (material.HasMember(factor.name) && !is_number(material[factor.name]))
                    return false;
            if (material.HasMember("maps")) {
                if (!material["maps"].IsObject())
                    return false;
                for (const auto& map : commons::pbr_maps)
                    if (material["maps"].HasMember(map.name) &&
                        !material["maps"][map.name].IsString())
                        return false;
            }
        }
        return true;
    }

    if (name == "code")
        return value.HasMember("directory") && value["directory"].IsString();

    if (name == "physics") {
        if (!value.HasMember("shape") || !value["shape"].IsString())
            return false;
        const std::string shape(value["shape"].GetString());
        if (shape != "box" && shape != "capsule" && shape != "sphere" &&
            shape != "cylinder" && shape != "cone" && shape != "plane" &&
            shape != "mesh")
            return false;
        if ((value.HasMember("static") && !value["static"].IsBool()) ||
            (value.HasMember("mass") &&
                (!is_number(value["mass"]) || value["mass"].GetFloat() < 0.f)) ||
            (value.HasMember("friction") && !is_number(value["friction"])) ||
            (value.HasMember("restitution") &&
                !is_number(value["restitution"])))
            return false;
        if (value.HasMember("model_collider") &&
            (!value["model_collider"].IsString() ||
                (std::string(value["model_collider"].GetString()) != "convex" &&
                 std::string(value["model_collider"].GetString()) != "concave")))
            return false;
        return true;
    }

    if (name == "camera") {
        commons::camera camera;
        return camera.analyze(value);
    }

    if (name == "directional_light") {
        return value.HasMember("direction") && is_vector3(value["direction"]) &&
               value.HasMember("ambient") && is_vector3(value["ambient"]) &&
               value.HasMember("color") && is_vector3(value["color"]) &&
               value.HasMember("intensity") && is_number(value["intensity"]);
    }

    if (name == "spot_light") {
        commons::spot_light light;
        return light.analyze(value);
    }

    if (name == "sound_listener") {
        commons::sound_listener listener;
        return listener.analyze(value);
    }

    if (name == "hud") { commons::hud h; return h.analyze(value); }

    if (name == "sound_player") {
        commons::sound_player player;
        return player.analyze(value);
    }

    return false;
}

std::string component_name(const component_mask mask) {
    switch (mask) {
    case commons::component::COMPONENTE_PATHFINDER: return "pathfinder";
    case commons::component::COMPONENTE_ANIMATION: return "animation";
    case commons::component::COMPONENTE_TRANSFORMACAO:
        return "transform";
    case commons::component::COMPONENTE_RENDER:
        return "renderer";
    case commons::component::COMPONENTE_TERRENO:
        return "terrain";
    case commons::component::COMPONENTE_CAM:
        return "camera";
    case commons::component::COMPONENTE_CODIGO:
        return "code";
    case commons::component::COMPONENTE_FISICA:
        return "physics";
    case commons::component::COMPONENTE_LUZ_DIRECIONAL:
        return "directional_light";
    case commons::component::COMPONENTE_LUZ_HOLOFOTE:
        return "spot_light";
    case commons::component::COMPONENTE_SOUND_LISTENER:
        return "sound_listener";
    case commons::component::COMPONENTE_HUD: return "hud";
    case commons::component::COMPONENTE_SOUND_PLAYER:
        return "sound_player";
    default:
        return {};
    }
}

bool serialize_component(
    const std::shared_ptr<commons::component>& component,
    const component_mask mask,
    rapidjson::Value& destination,
    rapidjson::Document::AllocatorType& allocator
) {
    if (!component)
        return false;

    switch (mask) {
    case commons::component::COMPONENTE_PATHFINDER:
    case commons::component::COMPONENTE_ANIMATION: return component->serialize(destination, allocator);
    case commons::component::COMPONENTE_TRANSFORMACAO:
        return std::static_pointer_cast<commons::transform>(component)->serialize(destination, allocator);
    case commons::component::COMPONENTE_RENDER:
        return std::static_pointer_cast<commons::renderer>(component)->serialize(destination, allocator);
    case commons::component::COMPONENTE_TERRENO:
        return std::static_pointer_cast<commons::terrain>(component)->serialize(destination, allocator);
    case commons::component::COMPONENTE_CAM:
        return std::static_pointer_cast<commons::camera>(component)->serialize(destination, allocator);
    case commons::component::COMPONENTE_CODIGO:
        return std::static_pointer_cast<commons::code>(component)->serialize(destination, allocator);
    case commons::component::COMPONENTE_FISICA:
        return std::static_pointer_cast<commons::physics>(component)->serialize(destination, allocator);
    case commons::component::COMPONENTE_LUZ_DIRECIONAL:
        return std::static_pointer_cast<commons::directional_light>(component)->serialize(destination, allocator);
    case commons::component::COMPONENTE_LUZ_HOLOFOTE:
        return std::static_pointer_cast<commons::spot_light>(component)->serialize(destination, allocator);
    case commons::component::COMPONENTE_SOUND_LISTENER:
        return std::static_pointer_cast<commons::sound_listener>(component)->serialize(destination, allocator);
    case commons::component::COMPONENTE_HUD: return std::static_pointer_cast<commons::hud>(component)->serialize(destination, allocator);
    case commons::component::COMPONENTE_SOUND_PLAYER:
        return std::static_pointer_cast<commons::sound_player>(component)->serialize(destination, allocator);
    default:
        return false;
    }
}

bool parse_component(
    const std::string& name,
    const rapidjson::Value& data,
    commons::ecs& registry,
    commons::entity& entity,
    const std::filesystem::path& project_directory,
    const project_persistence_system::asset_loading_hooks* hooks = nullptr,
    const std::filesystem::path& script_asset_root = {}
) {
    if (name == "pathfinder") { registry.add<commons::pathfinder>(entity); return registry.get<commons::pathfinder>(entity.id)->analyze(data); }
    if (name == "animation") {
        registry.add<commons::animation>(entity);
        auto player = registry.get<commons::animation>(entity.id);
        std::string error;
        return player->analyze(data) && commons::resolve_animation_clip(registry, *player, project_directory, error);
    }

    if (name == "transform") {
        return registry.get<commons::transform>(entity.id)->analyze(data);
    }

    if (name == "terrain") {
        registry.add<commons::terrain>(entity);
        return registry.get<commons::terrain>(entity.id)->analyze(data);
    }

    if (name == "renderer") {
        if (data.HasMember("model") && data["model"].IsString() &&
            std::string(data["model"].GetString()) != "") {
            std::filesystem::path model_path(data["model"].GetString());
            if (!model_path.is_absolute())
                model_path = project_directory / model_path;
            model_path = model_path.lexically_normal();
            const auto model_path_string = model_path.string();
            try {
                if (hooks && hooks->instantiate) {
                    auto prepared = hooks->instantiate(model_path_string);
                    if (!prepared) return false;
                    registry.add<commons::renderer>(entity);
                    registry.get<commons::renderer>(entity.id)->m_modelo = prepared.release();
                } else registry.add<commons::renderer>(entity, model_path_string.c_str());
            }
            catch (const std::exception&) { return false; }
        } else {
            registry.add<commons::renderer>(entity, new commons::model());
        }

        auto renderer = registry.get<commons::renderer>(entity.id);
        if (!renderer || !renderer->analyze_instances(data))
            return false;

        if (renderer->m_modelo && data.HasMember("materials") &&
            data.HasMember("model") && data["model"].GetStringLength() != 0) {
            const auto& materials = data["materials"];
            if (materials.Size() != renderer->m_modelo->meshes.size())
                return false;
            for (rapidjson::SizeType index = 0;
                 index < materials.Size();
                 ++index) {
                if (materials[index].HasMember("file")) {
                    const std::filesystem::path reference(materials[index]["file"].GetString());
                    commons::material loaded; std::string error;
                    const auto resolved = reference.is_absolute() ? reference : project_directory / reference;
                    try {
                        if (hooks && hooks->material) loaded = hooks->material(resolved);
                        else if (!commons::load_material_asset(resolved, loaded, error)) return false;
                    } catch (const std::exception&) { return false; }
                    renderer->m_modelo->meshes[index].setMaterial(loaded);
                    continue;
                }
                const auto& albedo = materials[index]["albedo"];
                auto material =
                    renderer->m_modelo->meshes[index].getMaterial();
                material.set_uniform(
                    "material.albedo",
                    commons::color{
                        albedo[0].GetFloat(),
                        albedo[1].GetFloat(),
                        albedo[2].GetFloat(),
                        albedo[3].GetFloat()
                    }
                );
                const auto& saved = materials[index];
                for (const auto& factor : commons::pbr_factors)
                    if (saved.HasMember(factor.name))
                        material.set_uniform(std::string("material.") + factor.name,
                            saved[factor.name].GetFloat());
                material.set_uniform("uvMundo", saved.HasMember("world_texture") && saved["world_texture"].GetBool());
                for (const auto& factor : commons::texture_factors)
                    material.set_uniform(std::string("material.") + factor.name,
                        saved.HasMember(factor.name) ? saved[factor.name].GetFloat() : factor.fallback);
                if (saved.HasMember("maps")) {
                    for (const auto& map : commons::pbr_maps) {
                        if (!saved["maps"].HasMember(map.name))
                            continue;
                        std::filesystem::path texture_path(saved["maps"][map.name].GetString());
                        const bool enabled = !texture_path.empty();
                        if (enabled) {
                            if (!texture_path.is_absolute())
                                texture_path = project_directory / texture_path;
                            texture_path = texture_path.lexically_normal();
                            const auto imported_texture = material.getTextura(map.name);
                            if (!imported_texture.embedded ||
                                imported_texture.path != texture_path.string()) {
                                material.set_texture(map.name,
                                    commons::texture{0, texture_path.string()});
                            }
                        } else {
                            material.textures.erase(map.name);
                        }
                        material.set_uniform(std::string("use_") + map.name, enabled);
                    }
                }
                renderer->m_modelo->meshes[index].setMaterial(material);
            }
        }
        if (data.HasMember("cast_shadows")) renderer->cast_shadows = data["cast_shadows"].GetBool();
        if (data.HasMember("receive_shadows")) renderer->receive_shadows = data["receive_shadows"].GetBool();
        if (data.HasMember("visible"))
            renderer->visible = data["visible"].GetBool();
        return true;
    }

    if (name == "code") {
        if (!registry.get<commons::code>(entity.id))
            registry.add<commons::code>(entity, "");
        auto script = registry.get<commons::code>(entity.id);
        if (!script->analyze(data))
            return false;
        const auto& asset_root = script_asset_root.empty() ? project_directory : script_asset_root;
        script->asset_root = asset_root.string();
        const std::filesystem::path script_path(script->file);
        script->arquivoCompleto = (
            script_path.is_absolute()
                ? script_path
                : project_directory / script_path
        ).lexically_normal().string();
        for (auto& entry : script->scripts) {
            entry->asset_root = asset_root.string();
            const std::filesystem::path path(entry->file);
            entry->arquivoCompleto = (path.is_absolute() ? path : project_directory / path).lexically_normal().string();
        }
        // Discover defaults without running user code. Missing/invalid scripts remain
        // loadable; the Inspector and runtime report their errors when used.
        std::string property_error;
        script->load_properties(property_error);
        for (auto& entry : script->scripts) entry->load_properties(property_error);
        return true;
    }

    if (name == "physics") {
        const std::string shape_name(data["shape"].GetString());
        auto shape = commons::physics::shapes::box_shape;
        if (shape_name == "capsule")
            shape = commons::physics::shapes::forma_capsula;
        else if (shape_name == "sphere")
            shape = commons::physics::shapes::forma_esfera;
        else if (shape_name == "cylinder")
            shape = commons::physics::shapes::forma_cilindro;
        else if (shape_name == "cone")
            shape = commons::physics::shapes::forma_cone;
        else if (shape_name == "plane")
            shape = commons::physics::shapes::forma_plano;
        else if (shape_name == "mesh")
            shape = commons::physics::shapes::mesh_shape;
        const bool static_body =
            data.HasMember("static") && data["static"].GetBool();
        registry.add<commons::physics>(entity, static_body, shape);
        auto physics = registry.get<commons::physics>(entity.id);
        if (!physics->analyze(data))
            return false;
        if (static_body)
            physics->setMass(0.f);
        return true;
    }

    if (name == "camera") {
        registry.add<commons::camera>(entity);
        auto camera = registry.get<commons::camera>(entity.id);
        camera->skybox_asset_root = project_directory.string();
        return camera->analyze(data);
    }

    if (name == "directional_light") {
        registry.add<commons::directional_light>(entity);
        return registry.get<commons::directional_light>(entity.id)->analyze(data);
    }

    if (name == "spot_light") {
        registry.add<commons::spot_light>(entity);
        return registry.get<commons::spot_light>(entity.id)->analyze(data);
    }

    if (name == "sound_listener") {
        registry.add<commons::sound_listener>(entity);
        return registry.get<commons::sound_listener>(entity.id)->analyze(data);
    }

    if (name == "hud") {
        registry.add<commons::hud>(entity);
        auto h = registry.get<commons::hud>(entity.id);
        h->asset_root = project_directory.string();
        return h->analyze(data);
    }
    if (name == "sound_player") {
        registry.add<commons::sound_player>(entity);
        return registry.get<commons::sound_player>(entity.id)->analyze(data);
    }

    return false;
}

bool validate_entities(const rapidjson::Value& entities, std::string& error) {
    if (!entities.IsArray()) {
        error = "The scene does not contain a valid entity list.";
        return false;
    }
    std::unordered_map<std::uint32_t, bool> entity_ids;
    std::unordered_map<std::uint32_t, std::uint32_t> parents;
    for (const auto& entity : entities.GetArray()) {
        if (!entity.IsObject() ||
            !entity.HasMember("id") ||
            !entity["id"].IsUint() ||
            entity["id"].GetUint() == 0 ||
            (entity.HasMember("name") && !entity["name"].IsString()) ||
            (entity.HasMember("locked") && !entity["locked"].IsBool()) ||
            (entity.HasMember("parent") && !entity["parent"].IsUint()) ||
            !entity.HasMember("components") ||
            !entity["components"].IsObject() ||
            !entity["components"].HasMember("transform")) {
            error = "The project contains an invalid entity record.";
            return false;
        }

        const auto id = entity["id"].GetUint();
        if (!entity_ids.emplace(id, true).second) {
            error = "The project contains duplicate entity IDs.";
            return false;
        }
        const auto parent = entity.HasMember("parent")
            ? entity["parent"].GetUint()
            : 0u;
        if (parent == id) {
            error = "An entity cannot be its own parent.";
            return false;
        }
        parents.emplace(id, parent);

        const auto& components = entity["components"];
        for (auto component = components.MemberBegin(); component != components.MemberEnd(); ++component) {
            const std::string name(component->name.GetString(), component->name.GetStringLength());
            if (!validate_component(name, component->value)) {
                error = "The project contains an unsupported or invalid component '" + name + "'.";
                return false;
            }
        }

    }

    for (const auto& [id, parent] : parents) {
        if (parent && !entity_ids.contains(parent)) {
            error = "Entity " + std::to_string(id) +
                " references a parent that does not exist.";
            return false;
        }
        std::unordered_set<std::uint32_t> visited;
        auto ancestor = id;
        while (ancestor) {
            if (!visited.insert(ancestor).second) {
                error = "The scene hierarchy contains a parent cycle.";
                return false;
            }
            const auto found = parents.find(ancestor);
            ancestor = found == parents.end() ? 0u : found->second;
        }
    }

    return true;
}

bool remap_scene_ids_for_persistent_entities(
    rapidjson::Document& scene,
    const project_persistence_system::entity_state_set& retained,
    const std::uint32_t editor_camera_id,
    std::string& error
) {
    std::unordered_set<std::uint32_t> used;
    for (const auto& entity : scene["entities"].GetArray())
        used.insert(entity["id"].GetUint());
    for (const auto id : retained)
        if (id != editor_camera_id)
            used.insert(id);

    std::unordered_map<std::uint32_t, std::uint32_t> remapped;
    std::uint32_t candidate = 1;
    for (const auto& entity : scene["entities"].GetArray()) {
        const auto id = entity["id"].GetUint();
        if (id == editor_camera_id || !retained.contains(id))
            continue;
        if (candidate == 0) {
            error = "Could not remap scene entity IDs for persistent objects.";
            return false;
        }
        while (used.contains(candidate)) {
            if (candidate == std::numeric_limits<std::uint32_t>::max()) {
                error = "Could not remap scene entity IDs for persistent objects.";
                return false;
            }
            ++candidate;
        }
        remapped.emplace(id, candidate);
        used.insert(candidate);
        candidate = candidate == std::numeric_limits<std::uint32_t>::max()
            ? 0
            : candidate + 1;
    }

    if (remapped.empty())
        return true;

    auto& entities = scene["entities"];
    const auto remap_properties = [&remapped](rapidjson::Value& properties) {
        if (!properties.IsArray())
            return;
        for (auto& property : properties.GetArray()) {
            if (!property.IsObject() || !property.HasMember("type") ||
                !property["type"].IsString() ||
                std::string_view(property["type"].GetString(), property["type"].GetStringLength()) != "entity" ||
                !property.HasMember("value") || !property["value"].IsUint())
                continue;
            const auto found = remapped.find(property["value"].GetUint());
            if (found != remapped.end())
                property["value"].SetUint(found->second);
        }
    };
    for (auto& entity : entities.GetArray()) {
        const auto original_id = entity["id"].GetUint();
        if (const auto found = remapped.find(original_id); found != remapped.end())
            entity["id"].SetUint(found->second);
        if (entity.HasMember("parent") && entity["parent"].IsUint()) {
            const auto found = remapped.find(entity["parent"].GetUint());
            if (found != remapped.end())
                entity["parent"].SetUint(found->second);
        }
        auto& components = entity["components"];
        if (!components.HasMember("code"))
            continue;
        auto& code = components["code"];
        if (code.HasMember("properties"))
            remap_properties(code["properties"]);
        if (code.HasMember("script_properties") && code["script_properties"].IsArray())
            for (auto& properties : code["script_properties"].GetArray())
                remap_properties(properties);
    }
    return true;
}

bool validate_project(const rapidjson::Document& document, std::string& error) {
    if (!document.IsObject() ||
        !document.HasMember("format") ||
        !document["format"].IsString() ||
        std::string(document["format"].GetString()) != "bubble-engine-project" ||
        !document.HasMember("version") ||
        !document["version"].IsUint() ||
        document["version"].GetUint() != project_migration_manager::current_format ||
        (!document.HasMember("scene") && !document.HasMember("entities"))) {
        error = "The file is not a supported Bubble Engine project.";
        return false;
    }

    if (!project_migration_manager::compatible(document, error)) return false;

    if (document.HasMember("settings") &&
        (!document["settings"].IsObject() ||
         (document["settings"].HasMember("gravity") &&
          !is_vector3(document["settings"]["gravity"])) ||
         (document["settings"].HasMember("game_name") &&
          !document["settings"]["game_name"].IsString()) ||
         (document["settings"].HasMember("window_title") &&
          !document["settings"]["window_title"].IsString()) ||
         (document["settings"].HasMember("window_icon") &&
          !document["settings"]["window_icon"].IsString()) ||
         (document["settings"].HasMember("start_fullscreen") &&
          !document["settings"]["start_fullscreen"].IsBool()) ||
         (document["settings"].HasMember("startup_width") &&
          (!document["settings"]["startup_width"].IsInt() ||
           document["settings"]["startup_width"].GetInt() < 320 ||
           document["settings"]["startup_width"].GetInt() > 7680)) ||
         (document["settings"].HasMember("startup_height") &&
          (!document["settings"]["startup_height"].IsInt() ||
           document["settings"]["startup_height"].GetInt() < 200 ||
           document["settings"]["startup_height"].GetInt() > 4320)) ||
         (document["settings"].HasMember("show_default_loading") &&
          !document["settings"]["show_default_loading"].IsBool()) ||
         (document["settings"].HasMember("show_made_with_bubble") &&
          !document["settings"]["show_made_with_bubble"].IsBool()) ||
         (document["settings"].HasMember("editor_camera") &&
          !validate_component("camera", document["settings"]["editor_camera"])) ||
         (document["settings"].HasMember("editor_camera_transform") &&
          !validate_component("transform", document["settings"]["editor_camera_transform"])))) {
        error = "The project contains invalid global settings.";
        return false;
    }

    if (document.HasMember("scene") && !document["scene"].IsString()) {
        error = "The project contains an invalid main-scene path.";
        return false;
    }
    if (document.HasMember("entities") &&
        !validate_entities(document["entities"], error))
        return false;
    return true;
}

bool validate_scene(const rapidjson::Document& document, std::string& error) {
    if (!document.IsObject() ||
        !document.HasMember("format") ||
        !document["format"].IsString() ||
        std::string(document["format"].GetString()) != "bubble-engine-scene" ||
        !document.HasMember("version") ||
        !document["version"].IsUint() ||
        document["version"].GetUint() != 1 ||
        !document.HasMember("entities")) {
        error = "The file is not a supported Bubble Engine scene.";
        return false;
    }
    return validate_entities(document["entities"], error);
}


}

bool validate_scene_entities(const rapidjson::Value& entities, std::string& error) {
    return validate_entities(entities, error);
}

project_persistence_system::project_persistence_system(
    std::shared_ptr<commons::ecs> registry,
    const std::uint32_t editor_camera_id,
    entity_name_map* entity_names,
    entity_state_set* hidden_entities,
    entity_state_set* locked_entities,
    std::unordered_map<std::uint32_t, std::filesystem::path>* prefab_instances
)
    : m_registry(std::move(registry)),
      m_editor_camera_id(editor_camera_id),
      m_entity_names(entity_names),
      m_hidden_entities(hidden_entities),
      m_locked_entities(locked_entities),
      m_prefab_instances(prefab_instances) {}

void project_persistence_system::set_entity_names(entity_name_map* entity_names) {
    m_entity_names = entity_names;
}

const std::array<float, 3>& project_persistence_system::global_gravity() const noexcept {
    return m_global_gravity;
}

void project_persistence_system::set_global_gravity(
    const std::array<float, 3>& gravity
) noexcept {
    m_global_gravity = gravity;
}


std::optional<project_persistence_system::saved_state::file_revision>
project_persistence_system::read_revision(const std::filesystem::path& path) {
    std::error_code error;
    const auto modified = std::filesystem::last_write_time(path, error);
    if (error) return std::nullopt;
    const auto size = std::filesystem::file_size(path, error);
    if (error) return std::nullopt;
    return saved_state::file_revision{modified, size};
}

void project_persistence_system::remember_saved_state(const std::string& path, std::string snapshot) const {
    auto key = saved_state_key(path);
    const auto manifest_revision = read_revision(key);
    const auto scene_revision = read_revision(m_scene_path);
    m_saved_states[std::move(key)] = {std::move(snapshot), m_scene_path, manifest_revision, scene_revision};
}

bool project_persistence_system::save_before_scene_switch(const std::string& path, std::string& error) const {
    const auto key = saved_state_key(path);
    const auto saved = m_saved_states.find(key);
    if (saved == m_saved_states.end() || !saved->second.manifest_revision || !saved->second.scene_revision ||
        saved->second.manifest_revision != read_revision(key) ||
        saved->second.scene_revision != read_revision(saved->second.scene_path)) {
        error = "O projeto ou a cena mudou no disco. Resolva o conflito antes de trocar de cena.";
        return false;
    }
    return save(path, error);
}

bool project_persistence_system::save(
    const std::string& path,
    std::string& error
) const {
    if (bgui::resource_files::embedded()) { error = "Embedded game resources are read-only."; return false; }
    std::string snapshot;
    if (!serialize_project(path, error, true, snapshot))
        return false;
    remember_saved_state(path, std::move(snapshot));
    return true;
}

bool project_persistence_system::save_snapshot(const std::string& path, std::string& error) const {
    if (bgui::resource_files::embedded()) {
        error = "Embedded game resources are read-only.";
        return false;
    }
    std::string snapshot;
    return serialize_project(path, error, true, snapshot, false);
}

bool project_persistence_system::has_unsaved_changes(const std::string& path) const {
    if (m_animation_assets_provider) {
        try { for (const auto& asset : m_animation_assets_provider()) if (asset && asset->dirty()) return true; }
        catch (...) { return true; }
    }
    const auto saved = m_saved_states.find(saved_state_key(path));
    if (saved == m_saved_states.end())
        return true;
    std::string snapshot, error;
    if (!serialize_project(path, error, false, snapshot))
        return true;
    rapidjson::Document current, previous;
    current.Parse(snapshot.c_str());
    previous.Parse(saved->second.snapshot.c_str());
    return current.HasParseError() || previous.HasParseError() || current != previous;
}

bool project_persistence_system::save_prefab(const std::string& path, std::uint32_t root, std::string& error) const {
    if (std::filesystem::path(path).extension() != ".bobject" || !m_registry ||
        root == m_editor_camera_id || !m_registry->is_alive(root)) {
        error = "Selecione uma entidade e um destino .bobject.";
        return false;
    }
    std::string snapshot;
    return serialize_project(path, error, true, snapshot, false, root);
}

bool project_persistence_system::serialize_project(
    const std::string& path, std::string& error,
    bool write_files, std::string& snapshot, bool update_paths, std::optional<std::uint32_t> prefab_root
) const {
    error.clear();
    snapshot = "[";
    std::vector<project_files::document> pending_documents;
    std::vector<animation_asset_save> animation_assets;
    const auto flush_animation_assets = [&]() {
        std::unordered_set<commons::animation_clip*> saved;
        for (auto& item : animation_assets)
            if (item.asset && saved.insert(item.asset.get()).second && !save_animation_asset(*item.asset, error)) return false;
        if (m_animation_assets_provider) {
            for (const auto& asset : m_animation_assets_provider())
                if (asset && asset->dirty() && saved.insert(asset.get()).second && !save_animation_asset(*asset,error)) return false;
        }
        return true;
    };
    const auto finish_animation_assets = [&]() {
        for (const auto& item : animation_assets) item.finish();
    };
    const auto emit = [&](const std::filesystem::path& target,
                          const rapidjson::Document& document) {
        rapidjson::Document canonical;
        canonical.CopyFrom(document, canonical.GetAllocator());
        if (canonical.HasMember("entities")) {
            auto& entities = canonical["entities"];
            std::sort(entities.Begin(), entities.End(), [](const auto& a, const auto& b) {
                return a["id"].GetUint() < b["id"].GetUint();
            });
        }
        auto encoded = project_files::encode(canonical);
        if (snapshot.size() > 1)
            snapshot += ',';
        snapshot += encoded;
        if (write_files)
            pending_documents.push_back({target, std::move(encoded)});
    };
    if (!m_registry) {
        error = "Cannot save a project without an ECS registry.";
        return false;
    }
    if (!m_registry->get<commons::camera>(m_editor_camera_id) ||
        !m_registry->get<commons::transform>(m_editor_camera_id)) {
        error = "The editor camera entity is not available.";
        return false;
    }

    std::error_code path_error;
    const auto absolute_target = std::filesystem::absolute(
        std::filesystem::path(path),
        path_error
    ).lexically_normal();
    if (path_error) {
        error = "Could not resolve project path: " + path_error.message();
        return false;
    }

    const bool writing_scene = (prefab_root.has_value() || is_scene_path(absolute_target)) && absolute_target != m_project_path;
    auto scene_target = absolute_target;
    if (!writing_scene) {
        const auto saved = m_saved_states.find(absolute_target.string());
        if (saved != m_saved_states.end()) {
            scene_target = saved->second.scene_path;
        } else if (m_project_path == absolute_target && !m_scene_path.empty()) {
            scene_target = m_scene_path;
        } else if (!m_asset_root.empty() &&
                   absolute_target.parent_path() == m_asset_root) {
            scene_target = m_asset_root / "main.scene";
        } else {
            scene_target = absolute_target.parent_path() /
                (absolute_target.stem().string() + ".scene");
        }
        if (!bgui::resource_files::embedded() && absolute_target == m_project_path &&
            !std::filesystem::exists(scene_target, path_error) && !path_error) {
            // The asset browser updates the manifest when moving a scene.
            try {
                const auto contents = project_files::read(absolute_target);
                rapidjson::Document project;
                project.Parse(contents.data(), contents.size());
                if (project.IsObject() && project.HasMember("scene") && project["scene"].IsString()) {
                    const auto moved = (absolute_target.parent_path() /
                        project["scene"].GetString()).lexically_normal();
                    std::ifstream marker(m_asset_root / ".bengine-main-scene");
                    std::string marker_path;
                    if (std::getline(marker, marker_path) &&
                        (m_asset_root / marker_path).lexically_normal() == moved &&
                        std::filesystem::is_regular_file(moved, path_error))
                        scene_target = moved;
                }
            } catch (const std::runtime_error&) {
                // A normal save can still restore the missing scene.
            }
        }
    }

    rapidjson::Document scene_document;
    scene_document.SetObject();
    auto& allocator = scene_document.GetAllocator();
    rapidjson::Value scene_format;
    scene_format.SetString("bubble-engine-scene", allocator);
    scene_document.AddMember("format", scene_format, allocator);
    scene_document.AddMember("version", 1, allocator);
    rapidjson::Value entities(rapidjson::kArrayType);
    std::unordered_set<std::uint32_t> included;
    if (prefab_root) {
        included.insert(*prefab_root);
        bool changed = true;
        while (changed) {
            changed = false;
            for (const auto& [id, components] : m_registry->entities) {
                auto transform = m_registry->get<commons::transform>(id);
                if (id != m_editor_camera_id && transform && transform->parent_id &&
                    included.contains(transform->parent_id) && included.insert(id).second) changed = true;
            }
        }
        scene_document.AddMember("prefab_root", *prefab_root, allocator);
    }

    for (const auto& [id, components] : m_registry->entities) {
        if (prefab_root && !included.contains(id)) continue;
        if (id == m_editor_camera_id)
            continue;

        rapidjson::Value entity(rapidjson::kObjectType);
        entity.AddMember("id", id, allocator);
        entity.AddMember(
            "locked",
            m_locked_entities && m_locked_entities->contains(id),
            allocator
        );
        const auto transform = m_registry->get<commons::transform>(id);
        if (transform && transform->parent_id && (!prefab_root || id != *prefab_root))
            entity.AddMember("parent", transform->parent_id, allocator);

        {
            const auto& names = m_entity_names ? *m_entity_names : m_registry->entity_names;
            const auto name_it = names.find(id);
            if (name_it != names.end() && !name_it->second.empty()) {
                rapidjson::Value name_value;
                name_value.SetString(name_it->second.c_str(), static_cast<rapidjson::SizeType>(name_it->second.size()), allocator);
                entity.AddMember("name", name_value, allocator);
            }
        }

        rapidjson::Value serialized_components(rapidjson::kObjectType);
        for (const auto& [mask, component] : components) {
            const auto name = component_name(mask);
            if (name.empty()) {
                error = "Cannot save entity " + std::to_string(id) +
                    ": component mask " + std::to_string(static_cast<std::uint32_t>(mask)) +
                    " does not support project serialization.";
                return false;
            }

            rapidjson::Value component_data(rapidjson::kObjectType);
            if (!serialize_component(component, mask, component_data, allocator)) {
                error = "Could not serialize component '" + name +
                    "' on entity " + std::to_string(id) + ".";
                return false;
            }

            if (mask == commons::animation::mask) {
                try {
                    const auto root = m_asset_root.empty() ? absolute_target.parent_path() : m_asset_root;
                    auto item = prepare_animation_asset(std::static_pointer_cast<commons::animation>(component), *m_registry, root, id);
                    auto reference = item.reference;
                    if (!reference.empty() && absolute_target.parent_path() != root)
                        reference = commons::animation_clip_path(root, reference).string();
                    component_data.SetObject();
                    component_data.AddMember("clip", rapidjson::Value(reference.c_str(), allocator), allocator);
                    component_data.AddMember("autoplay", item.player->autoplay, allocator);
                    component_data.AddMember("speed", item.player->speed, allocator);
                    if (item.asset) {
                        if (snapshot.size() > 1) snapshot += ',';
                        snapshot += item.asset->encode();
                    }
                    animation_assets.push_back(std::move(item));
                } catch (const std::exception& failure) { error = failure.what(); return false; }
            }

            const auto& target_root = absolute_target.parent_path();
            const auto& asset_root = m_asset_root.empty() ? target_root : m_asset_root;
            const bool saving_in_project = target_root == asset_root;
            if (mask == commons::hud::mask && !m_asset_root.empty() && !saving_in_project) {
                for(auto& item : component_data["elements"].GetArray()) for(const auto key : {"font","image","shader"}) {
                    const std::filesystem::path path(item[key].GetString());
                    if(!path.empty() && path.is_relative()) {
                        const auto absolute=(m_asset_root/path).lexically_normal().string();
                        item[key].SetString(absolute.c_str(),allocator);
                    }
                }
            }
            if (mask == commons::component::COMPONENTE_CODIGO &&
                !m_asset_root.empty() && !saving_in_project) {
                const auto script =
                    std::static_pointer_cast<commons::code>(component);
                const std::filesystem::path script_path(script->file);
                const auto resolved_script_path = (
                    script_path.is_absolute()
                        ? script_path
                        : m_asset_root / script_path
                ).lexically_normal().string();
                component_data["directory"].SetString(
                    resolved_script_path.c_str(),
                    static_cast<rapidjson::SizeType>(resolved_script_path.size()),
                    allocator
                );
                const auto resolve_images = [&](rapidjson::Value& properties) {
                    for (auto& property : properties.GetArray()) {
                        if (std::string_view(property["type"].GetString()) != "image") continue;
                        auto& value = property["value"];
                        if (!value.GetStringLength()) continue;
                        const auto path = (m_asset_root / value.GetString()).lexically_normal().string();
                        value.SetString(path.c_str(), static_cast<rapidjson::SizeType>(path.size()), allocator);
                    }
                };
                if (component_data.HasMember("properties")) resolve_images(component_data["properties"]);
                if (component_data.HasMember("script_properties"))
                    for (auto& properties : component_data["script_properties"].GetArray()) resolve_images(properties);
                if (component_data.HasMember("scripts")) {
                    for (auto& entry : component_data["scripts"].GetArray()) {
                        const std::filesystem::path path(entry.GetString());
                        const auto resolved = (path.is_absolute() ? path : m_asset_root / path).lexically_normal().string();
                        entry.SetString(resolved.c_str(), static_cast<rapidjson::SizeType>(resolved.size()), allocator);
                    }
                }
            } else if (mask == commons::component::COMPONENTE_SOUND_PLAYER &&
                       !m_asset_root.empty() && !saving_in_project) {
                auto& value = component_data["clip"];
                const std::filesystem::path path(value.GetString());
                if (!path.empty() && !path.is_absolute()) {
                    const auto resolved = (m_asset_root / path).lexically_normal().string();
                    value.SetString(resolved.c_str(), static_cast<rapidjson::SizeType>(resolved.size()), allocator);
                }
            } else if (mask == commons::component::COMPONENTE_CAM &&
                       !m_asset_root.empty() && !saving_in_project) {
                const auto resolve_image = [&](rapidjson::Value& value) {
                    if (!value.GetStringLength()) return;
                    const std::filesystem::path path(value.GetString());
                    const auto absolute = (path.is_absolute() ? path : m_asset_root / path).lexically_normal().string();
                    value.SetString(absolute.c_str(), static_cast<rapidjson::SizeType>(absolute.size()), allocator);
                };
                resolve_image(component_data["skybox_image"]);
                resolve_image(component_data["post_processing"]["fragment_shader"]);
                for (auto& pass : component_data["post_processing"]["fragment_shaders"].GetArray()) resolve_image(pass);
                for (auto& face : component_data["skybox_faces"].GetArray()) resolve_image(face);
            } else if (mask == commons::component::COMPONENTE_RENDER) {
                const auto renderer =
                    std::static_pointer_cast<commons::renderer>(component);
                if (!renderer->m_modelo) {
                    error = "Could not serialize the model on entity " +
                        std::to_string(id) + ".";
                    return false;
                }
                const std::filesystem::path model_path(
                    renderer->m_modelo->get_source_path()
                );
                if (!model_path.empty()) {
                    std::filesystem::path saved_model_path = model_path;
                    if (saving_in_project) {
                        const auto relative_model_path = model_path.lexically_relative(asset_root);
                        if (!relative_model_path.empty() &&
                            *relative_model_path.begin() != "..") {
                            saved_model_path = relative_model_path;
                        }
                    }
                    const auto saved_model = saved_model_path.generic_string();
                    component_data["model"].SetString(
                        saved_model.c_str(),
                        static_cast<rapidjson::SizeType>(saved_model.size()),
                        allocator
                    );
                }
            }

            if (mask == commons::component::COMPONENTE_RENDER) {
                const auto renderer =
                    std::static_pointer_cast<commons::renderer>(component);
                if (!renderer->m_modelo) {
                    error = "Could not serialize the model on entity " +
                        std::to_string(id) + ".";
                    return false;
                }
                rapidjson::Value materials(rapidjson::kArrayType);
                for (const auto& mesh : renderer->m_modelo->meshes) {
                    const auto source_material = mesh.getMaterial();
                    const auto albedo = material_albedo(source_material);
                    rapidjson::Value material(rapidjson::kObjectType);
                    rapidjson::Value color(rapidjson::kArrayType);
                    color.PushBack(albedo.r, allocator);
                    color.PushBack(albedo.g, allocator);
                    color.PushBack(albedo.b, allocator);
                    color.PushBack(albedo.a, allocator);
                    material.AddMember("albedo", color, allocator);
                    for (const auto& factor : commons::pbr_factors) {
                        rapidjson::Value key(factor.name, allocator);
                        material.AddMember(key, commons::pbr_value(source_material, factor), allocator);
                    }
                    material.AddMember("world_texture", commons::world_texture(source_material), allocator);
                    for (const auto& factor : commons::texture_factors) {
                        rapidjson::Value key(factor.name, allocator);
                        material.AddMember(key, commons::pbr_value(source_material, factor), allocator);
                    }
                    rapidjson::Value maps(rapidjson::kObjectType);
                    for (const auto& map : commons::pbr_maps) {
                        const auto texture = source_material.getTextura(map.name);
                        std::filesystem::path texture_path(texture.embedded ? std::string{} : texture.path);
                        if (!texture_path.empty() && saving_in_project) {
                            const auto relative = texture_path.lexically_relative(asset_root);
                            if (!relative.empty() && *relative.begin() != "..")
                                texture_path = relative;
                        }
                        rapidjson::Value key(map.name, allocator);
                        rapidjson::Value value(texture_path.generic_string().c_str(), allocator);
                        maps.AddMember(key, value, allocator);
                    }
                    material.AddMember("maps", maps, allocator);
                    try {
                        const auto directory=absolute_target.parent_path()/(absolute_target.stem().string()+".materials");
                        std::filesystem::path file;
                        if (write_files) {
                            if (m_material_save_hook) file = m_material_save_hook(source_material, directory);
                            else if (!commons::store_material_asset(directory,source_material,file,error)) return false;
                        } else {
                            const auto contents=commons::encode_material_asset(source_material,directory);
                            file=commons::material_asset_path(directory,contents);
                        }
                        const auto reference = saving_in_project ? file.lexically_relative(asset_root) : file;
                        material.AddMember("file",rapidjson::Value(reference.generic_string().c_str(),allocator),allocator);
                    } catch (const std::exception& e) { error=e.what();return false; }
                    materials.PushBack(material, allocator);
                }
                component_data.AddMember("materials", materials, allocator);
                component_data.AddMember("visible", renderer->visible, allocator);
            }

            rapidjson::Value component_key;
            component_key.SetString(name.c_str(), static_cast<rapidjson::SizeType>(name.size()), allocator);
            serialized_components.AddMember(component_key, component_data, allocator);
        }
        entity.AddMember("components", serialized_components, allocator);
        entities.PushBack(entity, allocator);
    }

    scene_document.AddMember("entities", entities, allocator);
    if (!prefab_root && m_prefab_instances) {
        rapidjson::Value prefab_instances(rapidjson::kArrayType);
        const auto project_directory = m_project_path.empty()
            ? absolute_target.parent_path()
            : std::filesystem::absolute(m_project_path).parent_path();
        for (const auto& [root, source] : *m_prefab_instances) {
            if (!m_registry->is_alive(root) || source.empty()) continue;
            const auto absolute_source = std::filesystem::absolute(source).lexically_normal();
            const auto relative_source = absolute_source.lexically_relative(project_directory);
            rapidjson::Value item(rapidjson::kObjectType);
            item.AddMember("root", root, allocator);
            rapidjson::Value path_value;
            path_value.SetString(relative_source.generic_string().c_str(), allocator);
            item.AddMember("path", path_value, allocator);
            prefab_instances.PushBack(item, allocator);
        }
        scene_document.AddMember("prefab_instances", prefab_instances, allocator);
    }
    emit(scene_target, scene_document);

    if (writing_scene) {
        snapshot += ']';
        if (write_files) {
            if (!flush_animation_assets() || !project_files::save(absolute_target, pending_documents, error))
                return false;
            finish_animation_assets();
            if (update_paths) m_scene_path = absolute_target;
        }
        return true;
    }

    rapidjson::Document project_document;
    project_document.SetObject();
    auto& project_allocator = project_document.GetAllocator();
    rapidjson::Value project_format;
    project_format.SetString("bubble-engine-project", project_allocator);
    project_document.AddMember("format", project_format, project_allocator);
    project_document.AddMember("version", project_migration_manager::current_format, project_allocator);
    project_migration_manager::add_manifest(project_document, m_project_version);

    rapidjson::Value settings(rapidjson::kObjectType);
    rapidjson::Value gravity(rapidjson::kArrayType);
    for (const auto axis : m_global_gravity)
        gravity.PushBack(axis, project_allocator);
    settings.AddMember("gravity", gravity, project_allocator);
    settings.AddMember("game_name",
        rapidjson::Value(m_game_name.c_str(), project_allocator),
        project_allocator);
    settings.AddMember("window_title",
        rapidjson::Value(m_window_title.c_str(), project_allocator),
        project_allocator);
    settings.AddMember("window_icon",
        rapidjson::Value(m_window_icon.c_str(), project_allocator),
        project_allocator);
    settings.AddMember("start_fullscreen", m_start_fullscreen, project_allocator);
    settings.AddMember("startup_width", m_startup_width, project_allocator);
    settings.AddMember("startup_height", m_startup_height, project_allocator);
    settings.AddMember("show_default_loading", m_show_default_loading, project_allocator);
    settings.AddMember("show_made_with_bubble", m_show_made_with_bubble, project_allocator);
    rapidjson::Value editor_camera_transform(rapidjson::kObjectType);
    m_registry->get<commons::transform>(m_editor_camera_id)->serialize(
        editor_camera_transform, project_allocator
    );
    settings.AddMember("editor_camera_transform", editor_camera_transform, project_allocator);
    rapidjson::Value editor_camera(rapidjson::kObjectType);
    if (!m_registry->get<commons::camera>(m_editor_camera_id)->serialize(editor_camera, project_allocator)) {
        error = "The editor camera settings are invalid.";
        return false;
    }
    settings.AddMember("editor_camera", editor_camera, project_allocator);
    project_document.AddMember("settings", settings, project_allocator);

    auto scene_reference = scene_target.lexically_relative(
        absolute_target.parent_path()
    );
    const auto scene_reference_string = scene_reference.generic_string();
    rapidjson::Value scene_path_value;
    scene_path_value.SetString(
        scene_reference_string.c_str(),
        static_cast<rapidjson::SizeType>(scene_reference_string.size()),
        project_allocator
    );
    project_document.AddMember("scene", scene_path_value, project_allocator);

    if (!update_paths && !m_project_path.empty()) {
        const auto source = m_project_path.generic_string();
        const auto active = m_scene_path.generic_string();
        project_document.AddMember("runtime_source_project", rapidjson::Value(source.c_str(), project_allocator), project_allocator);
        project_document.AddMember("runtime_source_scene", rapidjson::Value(active.c_str(), project_allocator), project_allocator);
    }
    emit(absolute_target, project_document);

    snapshot += ']';
    if (write_files) {
        if (!flush_animation_assets() || !project_files::save(absolute_target, pending_documents, error))
            return false;
        finish_animation_assets();
        if (update_paths) {
            m_project_path = absolute_target;
            m_scene_path = scene_target;
        }
    }
    return true;
}

bool project_persistence_system::load(
    const std::string& path,
    std::string& error
) const {
    return load_impl(path, {}, error);
}

bool project_persistence_system::switch_scene(
    const std::string& project, const std::filesystem::path& scene, std::string& error
) const {
    if (scene.empty() || !is_scene_path(scene) || bgui::resource_files::embedded()) {
        error = "Choose a writable project scene.";
        return false;
    }
    if (has_unsaved_changes(project)) {
        error = "Save the current project before switching scenes.";
        return false;
    }
    return load_impl(project, scene, error);
}

bool project_persistence_system::live_documents(const std::string& path,
    rapidjson::Document& manifest, rapidjson::Document& scene, std::string& error) const {
    if (m_project_path.empty() || m_scene_path.empty()) {
        error = "Open a saved project before connecting to its live scene.";
        return false;
    }
    std::string snapshot;
    if (!serialize_project(path, error, false, snapshot)) return false;
    rapidjson::Document documents;
    documents.Parse<rapidjson::kParseIterativeFlag>(snapshot.data(), snapshot.size());
    if (!documents.IsArray() || documents.Size() < 2) {
        error = "Could not serialize the active project.";
        return false;
    }
    scene.CopyFrom(documents[documents.Size() - 2], scene.GetAllocator());
    manifest.CopyFrom(documents[documents.Size() - 1], manifest.GetAllocator());
    return true;
}

bool project_persistence_system::apply_live_scene(const std::string& path,
    const rapidjson::Document& scene, const rapidjson::Value& before, std::string& error) const {
    if (m_project_path.empty() || !validate_scene(scene, error)) return false;
    return load_impl(path, {}, error, false, &scene, &before);
}

bool project_persistence_system::load_impl(
    const std::string& path, const std::filesystem::path& scene, std::string& error, bool runtime,
    const rapidjson::Document* live_scene, const rapidjson::Value* live_before
) const {
    BUBBLE_PROFILE("Project and scene load", "Editor");
    error.clear();
    if (!m_registry) {
        error = "Cannot load a project without an ECS registry.";
        return false;
    }

    if (!runtime && !bgui::resource_files::embedded() && !project_files::recover(path, error))
        return false;
    if (!bgui::resource_files::exists(path)) { error = "Could not open project file: " + path; return false; }
    auto input = bgui::resource_files::stream(path);
    if (!input) {
        error = "Could not open project file '" + path + "'.";
        return false;
    }

    const std::string contents{
        std::istreambuf_iterator<char>(input),
        std::istreambuf_iterator<char>()
    };
    if (input.bad()) {
        error = "Could not read project file '" + path + "'.";
        return false;
    }
    rapidjson::Document document;
    document.Parse(contents.data(), contents.size());
    if (document.HasParseError()) {
        error = "Project file has invalid JSON at byte " +
            std::to_string(document.GetErrorOffset()) + ".";
        return false;
    }

    std::error_code path_error;
    const auto absolute_project_path = std::filesystem::absolute(
        std::filesystem::path(path),
        path_error
    ).lexically_normal();
    if (path_error) {
        error = "Could not resolve project path: " + path_error.message();
        return false;
    }
    const auto project_directory = absolute_project_path.parent_path();
    auto script_asset_root = project_directory;
    if (document.IsObject() && document.HasMember("runtime_source_project") &&
        document["runtime_source_project"].IsString() &&
        document["runtime_source_project"].GetStringLength() > 0) {
        std::filesystem::path source_project(document["runtime_source_project"].GetString());
        if (source_project.is_relative())
            source_project = project_directory / source_project;
        std::error_code source_path_error;
        source_project = std::filesystem::absolute(source_project, source_path_error).lexically_normal();
        if (source_path_error) {
            error = "Could not resolve runtime source project path: " + source_path_error.message();
            return false;
        }
        if (!source_project.filename().empty())
            script_asset_root = source_project.parent_path();
    }

    rapidjson::Document scene_document;
    const rapidjson::Value* scene_data = &document;
    auto staged_scene_path = absolute_project_path;
    const bool is_project_document =
        document.IsObject() &&
        document.HasMember("format") &&
        document["format"].IsString() &&
        std::string(document["format"].GetString()) == "bubble-engine-project";
    std::filesystem::path requested_scene;
    if (!scene.empty()) {
        if (!is_project_document || (!runtime && absolute_project_path != m_project_path)) {
            error = "Scene switching requires the loaded project manifest.";
            return false;
        }
        try {
            requested_scene = std::filesystem::absolute(scene).lexically_normal();
            const auto target = bgui::resource_files::embedded() ? requested_scene : std::filesystem::canonical(requested_scene);
            const auto relative = target.lexically_relative(bgui::resource_files::embedded() ? project_directory : std::filesystem::canonical(project_directory));
            const auto lexical = requested_scene.lexically_relative(project_directory);
            if (relative.empty() || *relative.begin() == ".." ||
                lexical.empty() || *lexical.begin() == ".." ||
                (!bgui::resource_files::embedded() && std::filesystem::is_symlink(requested_scene)) || !bgui::resource_files::exists(target)) {
                error = "Choose a scene file inside the project.";
                return false;
            }
        } catch (const std::filesystem::filesystem_error& failure) {
            error = failure.what();
            return false;
        }
    }
    bool migration_required = false;
    if (is_project_document) {
        if (!project_migration_manager::convert(document, migration_required, error)) return false;
        if (!validate_project(document, error))
            return false;
        if (!scene.empty() && !document.HasMember("scene")) {
            error = "Save this project to extract its original scene before switching.";
            return false;
        }

        if (live_scene) {
            scene_data = live_scene;
            staged_scene_path = m_scene_path;
        } else if (!scene.empty() || document.HasMember("scene")) {
            const auto referenced_scene = scene.empty()
                ? std::filesystem::path(document["scene"].GetString())
                : requested_scene;
            staged_scene_path = (
                referenced_scene.is_absolute()
                    ? referenced_scene
                    : project_directory / referenced_scene
            ).lexically_normal();
            if (!bgui::resource_files::exists(staged_scene_path)) { error = "Could not open scene file: " + staged_scene_path.string(); return false; }
            auto scene_input = bgui::resource_files::stream(staged_scene_path);
            if (!scene_input) {
                error = "Could not open scene file '" +
                    staged_scene_path.string() + "'.";
                return false;
            }
            const std::string scene_contents{
                std::istreambuf_iterator<char>(scene_input),
                std::istreambuf_iterator<char>()
            };
            if (scene_input.bad()) {
                error = "Could not read scene file '" +
                    staged_scene_path.string() + "'.";
                return false;
            }
            scene_document.Parse(scene_contents.data(), scene_contents.size());
            if (scene_document.HasParseError()) {
                error = "Scene file has invalid JSON at byte " +
                    std::to_string(scene_document.GetErrorOffset()) + ".";
                return false;
            }
            if (!validate_scene(scene_document, error))
                return false;
            scene_data = &scene_document;
        } else {
            staged_scene_path = project_directory /
                (absolute_project_path.stem().string() + ".scene");
        }
    } else if (!validate_scene(document, error)) {
        return false;
    }

    std::unordered_map<std::uint32_t, std::filesystem::path> staged_prefab_instances;
    if (!live_scene && scene_data->IsObject() && scene_data->HasMember("prefab_instances") &&
        (*scene_data)["prefab_instances"].IsArray()) {
        for (const auto& item : (*scene_data)["prefab_instances"].GetArray()) {
            if (!item.IsObject() || !item.HasMember("root") || !item["root"].IsUint() ||
                !item.HasMember("path") || !item["path"].IsString())
                continue;
            std::filesystem::path source(item["path"].GetString());
            if (source.is_relative()) source = project_directory / source;
            staged_prefab_instances[item["root"].GetUint()] = source.lexically_normal();
        }
    }

    std::array<float, 3> staged_gravity{0.f, -9.8f, 0.f};
    auto staged_game_name = is_project_document ? std::string{} : m_game_name;
    auto staged_window_title = is_project_document
        ? std::string{"Bubble Engine - Runtime"}
        : m_window_title;
    auto staged_start_fullscreen = is_project_document ? false : m_start_fullscreen;
    auto staged_startup_width = is_project_document ? 1200 : m_startup_width;
    auto staged_startup_height = is_project_document ? 600 : m_startup_height;
    if (is_project_document && document.HasMember("settings")) {
        const auto& settings = document["settings"];
        if (settings.HasMember("game_name"))
            staged_game_name = settings["game_name"].GetString();
        if (settings.HasMember("window_title"))
            staged_window_title = settings["window_title"].GetString();
        if (settings.HasMember("start_fullscreen"))
            staged_start_fullscreen = settings["start_fullscreen"].GetBool();
        if (settings.HasMember("startup_width"))
            staged_startup_width = settings["startup_width"].GetInt();
        if (settings.HasMember("startup_height"))
            staged_startup_height = settings["startup_height"].GetInt();
    }
    std::optional<rapidjson::Value> staged_editor_camera_transform;
    if (document.HasMember("settings") &&
        document["settings"].HasMember("gravity")) {
        const auto& gravity = document["settings"]["gravity"];
        for (rapidjson::SizeType axis = 0; axis < gravity.Size(); ++axis)
            staged_gravity[axis] = gravity[axis].GetFloat();
    }
    if (is_project_document && document.HasMember("settings") &&
        document["settings"].HasMember("editor_camera_transform")) {
        staged_editor_camera_transform.emplace(
            document["settings"]["editor_camera_transform"],
            document.GetAllocator()
        );
    }

    auto active_camera = m_registry->get<commons::camera>(m_editor_camera_id);
    auto active_transform = m_registry->get<commons::transform>(m_editor_camera_id);
    if (!active_camera || !active_transform) {
        error = "The editor camera entity is not available.";
        return false;
    }

    entity_state_set retained_entities;
    std::vector<std::uint32_t> pending_retained;
    for (const auto id : m_registry->persistent_entities) {
        if (m_registry->is_alive(id) && retained_entities.insert(id).second)
            pending_retained.push_back(id);
    }
    for (std::size_t next = 0; next < pending_retained.size(); ++next) {
        const auto transform = m_registry->get<commons::transform>(pending_retained[next]);
        if (!transform || !transform->parent_id || transform->parent_id == m_editor_camera_id ||
            !m_registry->is_alive(transform->parent_id))
            continue;
        if (retained_entities.insert(transform->parent_id).second)
            pending_retained.push_back(transform->parent_id);
    }
    if (runtime && scene_data == &scene_document) {
        if (!remap_scene_ids_for_persistent_entities(
                scene_document, retained_entities, m_editor_camera_id, error) ||
            !validate_scene(scene_document, error))
            return false;
    }

    for (const auto& entity : (*scene_data)["entities"].GetArray()) {
        if (entity["id"].GetUint() != m_editor_camera_id)
            continue;

        if (!entity["components"].HasMember("camera")) {
            error = "The project contains an entity that conflicts with the editor camera ID.";
            return false;
        }
        break;
    }

    entity_state_set unchanged;
    auto loading_hooks = m_asset_hooks;
    std::unordered_map<std::filesystem::path, commons::material> live_materials;
    if (live_before) {
        std::unordered_map<std::uint32_t, const rapidjson::Value*> previous;
        for (const auto& entity : (*live_before)["entities"].GetArray()) {
            const auto id = entity["id"].GetUint();
            previous.emplace(id, &entity);
            const auto live_renderer = m_registry->get<commons::renderer>(id);
            const auto& components = entity["components"];
            if (!live_renderer || !live_renderer->m_modelo || !components.HasMember("renderer")) continue;
            const auto& data = components["renderer"];
            if (!data.HasMember("materials")) continue;
            const auto& meshes = live_renderer->m_modelo->meshes;
            for (rapidjson::SizeType i = 0; i < data["materials"].Size() && i < meshes.size(); ++i) {
                const auto& material = data["materials"][i];
                if (material.HasMember("file"))
                    live_materials.try_emplace((project_directory / material["file"].GetString()).lexically_normal(),
                        meshes[i].getMaterial());
            }
        }
        for (const auto& entity : (*scene_data)["entities"].GetArray()) {
            const auto id = entity["id"].GetUint();
            const auto previous_entity = previous.find(id);
            if (previous_entity != previous.end() && entity == *previous_entity->second) unchanged.insert(id);
        }
        loading_hooks.material = [&](const std::filesystem::path& file) {
            const auto live = live_materials.find(file.lexically_normal());
            if (live != live_materials.end()) return live->second;
            if (m_asset_hooks.material) return m_asset_hooks.material(file);
            commons::material material;
            std::string failure;
            if (!commons::load_material_asset(file, material, failure)) throw std::runtime_error(failure);
            return material;
        };
    }

    if (m_asset_hooks.prepare) {
        std::vector<std::string> paths;
        for (const auto& item : (*scene_data)["entities"].GetArray()) {
            if (item["id"].GetUint() == m_editor_camera_id || unchanged.contains(item["id"].GetUint())) continue;
            const auto& components = item["components"];
            if (!components.HasMember("renderer")) continue;
            const auto& renderer = components["renderer"];
            if (!renderer.HasMember("model") || !renderer["model"].IsString() || !renderer["model"].GetStringLength()) continue;
            paths.push_back((project_directory / renderer["model"].GetString()).lexically_normal().string());
        }
        try { m_asset_hooks.prepare(paths); }
        catch (const std::exception& failure) { error = failure.what(); return false; }
    }

    auto staged_registry = std::make_shared<commons::ecs>();
    entity_name_map staged_entity_names;
    entity_state_set staged_hidden_entities;
    entity_state_set staged_locked_entities;
    std::unordered_map<std::uint32_t, commons::entity> staged_entities;
    for (const auto& entity_data : (*scene_data)["entities"].GetArray()) {
        const auto id = entity_data["id"].GetUint();
        if (id == m_editor_camera_id)
            continue;

        if (entity_data.HasMember("parent") &&
            entity_data["parent"].GetUint() == m_editor_camera_id) {
            error = "Scene entities cannot use the editor camera as a parent.";
            return false;
        }

        if (entity_data.HasMember("name") && entity_data["name"].IsString())
            staged_entity_names.emplace(id, entity_data["name"].GetString());
        if (entity_data.HasMember("locked") &&
            entity_data["locked"].GetBool()) {
            staged_locked_entities.insert(id);
        }
        staged_entities.emplace(id, staged_registry->create(id));
    }

    staged_registry->entity_names = staged_entity_names;

    // Build every local transform and parent link before loading scripts. Script
    // setup callbacks can then safely read their own and their parent's pose.
    for (const auto& entity_data : (*scene_data)["entities"].GetArray()) {
        const auto id = entity_data["id"].GetUint();
        if (id == m_editor_camera_id)
            continue;
        const auto& components = entity_data["components"];
        const auto transform_member = components.FindMember("transform");
        auto& entity = staged_entities.at(id);
        if (transform_member == components.MemberEnd() ||
            !parse_component(
                "transform",
                transform_member->value,
                *staged_registry,
                entity,
                project_directory
            )) {
            error = "Could not load transform on entity " + std::to_string(id) + ".";
            return false;
        }
        if (entity_data.HasMember("parent"))
            staged_registry->get<commons::transform>(id)->parent_id =
                entity_data["parent"].GetUint();
    }

    for (const auto& entity_data : (*scene_data)["entities"].GetArray()) {
        const auto id = entity_data["id"].GetUint();
        if (id == m_editor_camera_id || unchanged.contains(id))
            continue;
        const auto& components = entity_data["components"];
        auto& entity = staged_entities.at(id);
        for (auto component = components.MemberBegin(); component != components.MemberEnd(); ++component) {
            const std::string name(component->name.GetString(), component->name.GetStringLength());
            if (name == "transform" || name == "code")
                continue;
            if (!parse_component(
                    name,
                    component->value,
                    *staged_registry,
                    entity,
                    project_directory,
                    &loading_hooks
                )) {
                error = "Could not load component '" + name +
                    "' on entity " + std::to_string(id) + ".";
                return false;
            }
        }
    }

    // Legacy spotlights applied AO per cone. Use the first enabled setting by entity ID
    // for cameras that do not already declare their own post-processing.
    std::optional<commons::camera_post_processing> legacy_occlusion;
    std::uint32_t legacy_light_id = 0;
    for (const auto& item : (*scene_data)["entities"].GetArray()) {
        const auto id = item["id"].GetUint();
        const auto& components = item["components"];
        if (id == m_editor_camera_id || live_scene || !components.HasMember("spot_light") ||
            (legacy_occlusion && id >= legacy_light_id))
            continue;
        const auto& light = components["spot_light"];
        if (!light.HasMember("ssao_enabled") && !light.HasMember("ssao_radius") &&
            !light.HasMember("ssao_strength"))
            continue;
        if (light.HasMember("ssao_enabled") &&
            (!light["ssao_enabled"].IsBool() || !light["ssao_enabled"].GetBool()))
            continue;
        commons::camera_post_processing settings;
        settings.occlusion = commons::ambient_occlusion_mode::ssao;
        if (light.HasMember("ssao_radius"))
            settings.radius = is_number(light["ssao_radius"]) ? light["ssao_radius"].GetFloat() : 0.f;
        if (light.HasMember("ssao_strength"))
            settings.strength = is_number(light["ssao_strength"]) ? light["ssao_strength"].GetFloat() : -1.f;
        if (!settings.valid() || settings.strength == 0.f ||
            staged_registry->get<commons::spot_light>(id)->intensity == 0.f)
            continue;
        legacy_occlusion = settings;
        legacy_light_id = id;
    }
    if (legacy_occlusion) {
        for (const auto& item : (*scene_data)["entities"].GetArray()) {
            const auto id = item["id"].GetUint();
            const auto& components = item["components"];
            if (id != m_editor_camera_id && components.HasMember("camera") &&
                !components["camera"].HasMember("post_processing"))
                staged_registry->get<commons::camera>(id)->config.post_processing = *legacy_occlusion;
        }
    }

    if (m_asset_hooks.finish) {
        try { m_asset_hooks.finish(staged_registry); }
        catch (const std::exception& failure) { error = failure.what(); return false; }
    }

    for (const auto& entity_data : (*scene_data)["entities"].GetArray()) {
        const auto id = entity_data["id"].GetUint();
        if (id == m_editor_camera_id || unchanged.contains(id))
            continue;
        const auto& components = entity_data["components"];
        const auto code_member = components.FindMember("code");
        if (code_member != components.MemberEnd()) {
            auto& entity = staged_entities.at(id);
            if (!parse_component(
                    "code",
                    code_member->value,
                    *staged_registry,
                    entity,
                    project_directory,
                    nullptr,
                    script_asset_root
                )) {
                error = "Could not load code on entity " + std::to_string(id) + ".";
                return false;
            }
        }
        const auto renderer = staged_registry->get<commons::renderer>(id);
        if (renderer && !renderer->visible)
            staged_hidden_entities.insert(id);
    }

    for (const auto id : unchanged) {
        staged_registry->entities.at(id) = m_registry->entities.at(id);
        staged_registry->mascaras.at(id) = m_registry->mascaras.at(id);
        if (m_hidden_entities && m_hidden_entities->contains(id)) staged_hidden_entities.insert(id);
    }

    auto editor_camera_entity = staged_registry->create(m_editor_camera_id);
    staged_registry->add<commons::camera>(editor_camera_entity);
    for (const auto id : retained_entities) {
        if (!m_registry->is_alive(id))
            continue;
        staged_registry->persistent_entities.insert(id);
        if (id == m_editor_camera_id)
            continue;
        if (staged_registry->is_alive(id)) {
            error = "Could not preserve a runtime object because its ID is already in use.";
            return false;
        }
        staged_registry->live_entities.insert(id);
        staged_registry->entities[id] = m_registry->entities.at(id);
        staged_registry->mascaras[id] = m_registry->mascaras.at(id);
        if (const auto name = m_registry->entity_names.find(id);
            name != m_registry->entity_names.end())
            staged_registry->entity_names[id] = name->second;
        if (m_hidden_entities && m_hidden_entities->contains(id))
            staged_hidden_entities.insert(id);
    }
    auto staged_scene_entity_names = staged_registry->entity_names;
    const auto staged_asset_root = project_directory.lexically_normal();
    const auto staged_global_gravity = staged_gravity;
    const auto staged_project_path = is_project_document
        ? absolute_project_path
        : std::filesystem::path{};

    if (!scene.empty() && !runtime) {
        // Commit the new startup reference only after the scene and its assets were staged.
        const auto reference = staged_scene_path.lexically_relative(project_directory).generic_string();
        document["scene"].SetString(reference.c_str(), document.GetAllocator());
        if (migration_required) {
            if (!m_migration_writes_enabled) {
                error = "Reopen the project with migration enabled before switching scenes.";
                return false;
            }
            if (!project_migration_manager::commit(absolute_project_path, document, error, &contents))
                return false;
        } else {
            try {
                if (project_files::read(absolute_project_path) != contents) {
                    error = "The project file changed while loading. Reopen it before switching scenes.";
                    return false;
                }
            } catch (const std::runtime_error& failure) {
                error = failure.what();
                return false;
            }
            if (!project_files::save(absolute_project_path,
                    {{absolute_project_path, project_files::encode(document)}}, error))
                return false;
        }
    } else if (!live_scene && !runtime && migration_required && m_migration_writes_enabled && !bgui::resource_files::embedded() &&
        !project_migration_manager::commit(absolute_project_path, document, error, &contents)) return false;
    if (!live_scene) m_project_version = is_project_document ? document["project_version"].GetString() : "0.1.0";

    auto& editor_components = staged_registry->entities[m_editor_camera_id];
    editor_components[commons::transform::mask] = active_transform;
    editor_components[commons::camera::mask] = active_camera;

    m_registry->entities = std::move(staged_registry->entities);
    m_registry->mascaras = std::move(staged_registry->mascaras);
    m_registry->live_entities = std::move(staged_registry->live_entities);
    m_registry->entity_names = std::move(staged_registry->entity_names);
    m_registry->persistent_entities = std::move(staged_registry->persistent_entities);
    if (!live_scene && is_project_document && document.HasMember("settings") &&
        document["settings"].HasMember("editor_camera")) {
        const auto& editor_camera = document["settings"]["editor_camera"];
        active_camera->analyze(editor_camera);
        if (legacy_occlusion && !editor_camera.HasMember("post_processing"))
            active_camera->config.post_processing = *legacy_occlusion;
    }
    active_camera->skybox_asset_root = project_directory.string();
    if (!live_scene && staged_editor_camera_transform)
        active_transform->analyze(*staged_editor_camera_transform);
    active_transform->parent_id = 0;
    for (auto& [id, components] : m_registry->entities) {
        for (auto& [mask, component] : components) {
            (void)mask;
            component->reg = m_registry;
            component->my_object = id;
        }
    }

    if (m_entity_names)
        *m_entity_names = std::move(staged_scene_entity_names);
    if (m_hidden_entities)
        *m_hidden_entities = std::move(staged_hidden_entities);
    if (m_locked_entities)
        *m_locked_entities = std::move(staged_locked_entities);
    if (!live_scene && m_prefab_instances)
        *m_prefab_instances = std::move(staged_prefab_instances);
    m_asset_root = staged_asset_root;
    m_project_path = staged_project_path;
    m_scene_path = staged_scene_path;
    if (live_scene) return true;
    m_global_gravity = staged_global_gravity;
    m_game_name = std::move(staged_game_name);
    m_window_title = std::move(staged_window_title);
    m_start_fullscreen = staged_start_fullscreen;
    m_startup_width = staged_startup_width;
    m_startup_height = staged_startup_height;

    std::string snapshot, snapshot_error;
    m_saved_states.erase(saved_state_key(path));
    if (serialize_project(path, snapshot_error, false, snapshot))
        remember_saved_state(path, std::move(snapshot));

    return true;
}

}
