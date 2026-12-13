#include "project_creation_system.hpp"
#include "script_templates.hpp"

#include "components/camera.hpp"
#include "components/code.hpp"
#include "components/directional_light.hpp"
#include "components/renderer.hpp"
#include "components/terrain.hpp"
#include "loaders/editable_model.hpp"
#include "components/physics.hpp"
#include "core/ecs.hpp"
#include "project_persistence_system.hpp"

#include <array>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <memory>
#include <string>
#include <string_view>

namespace editor::ui {
namespace {

bool write_template_file(
    const std::filesystem::path& path,
    const std::string_view contents,
    std::string& error
) {
    std::ofstream output(path, std::ios::binary);
    if (!output) {
        error = "Could not create template file '" + path.string() + "'.";
        return false;
    }
    output.write(contents.data(), static_cast<std::streamsize>(contents.size()));
    if (!output) {
        error = "Could not write template file '" + path.string() + "'.";
        return false;
    }
    return true;
}

bool write_fpp_scripts(const std::filesystem::path& project_folder, std::string& error) {
    return write_template_file(project_folder / "scripts" / "fpp_controller.lua",
        script_template(lua_script_preset::fpp_controller).source, error);
}

bool write_survival_scripts(const std::filesystem::path& project_folder, std::string& error) {
    static constexpr std::string_view controller = R"lua(--@property {"name":"player","type":"entity","default":null}
--@property {"name":"camera","type":"entity","default":null}
--@property {"name":"move_speed","type":"number","default":6}
--@property {"name":"mouse_sensitivity","type":"number","default":0.12}

local enabled = false

local function targets()
    if not properties.player or not properties.camera then return end
    local player = GameObject.Find(properties.player)
    local camera = GameObject.Find(properties.camera)
    if not player or not camera then return end
    return player, camera
end

function onCreate()
    local player, camera = targets()
    if not player or not camera or not camera:IsDescendantOf(player) then
        Debug.Log("Survival: assign a valid player and camera.")
        return
    end
    Input.SetMouseCaptured(true)
    enabled = true
end

function onUpdate()
    if not enabled then return end
    local player, camera = targets()
    if not player or not camera then return end
    local mouse_x, mouse_y = Input.GetMouseDelta()
    local camera_pose = camera.transform
    if camera_pose then
        local angles = camera_pose.localEulerAngles
        angles.x = math.max(-89, math.min(89, angles.x - mouse_y * properties.mouse_sensitivity))
        angles.y = (angles.y + mouse_x * properties.mouse_sensitivity) % 360
        camera_pose.localEulerAngles = angles
    end
    local view = camera:GetComponent("Camera")
    local body = player:GetComponent("Rigidbody")
    if not view or not body then return end
    local forward = view.forward
    forward.y = 0
    forward = forward:normalized()
    local right = forward:cross(Vector3(0, 1, 0))
    local direction = forward * Input.GetAxis("Vertical") + right * Input.GetAxis("Horizontal")
    if direction:length() > 1 then direction = direction:normalized() end
    local movement = direction * properties.move_speed
    movement.y = body.velocity.y
    body.velocity = movement
end
)lua";
    static constexpr std::string_view terrain_script = R"lua(--@property {"name":"camera","type":"entity","default":null}
--@property {"name":"seed","type":"number","default":138}
--@property {"name":"chunk_size","type":"number","default":16}
--@property {"name":"load_radius","type":"number","default":3}

local function update_terrain()
    local camera = properties.camera and GameObject.Find(properties.camera)
    local terrain = gameObject:GetComponent("Terrain")
    local renderer = gameObject:GetComponent("Renderer")
    if not camera or not camera.transform or not terrain or not renderer then return end
    local position = camera.transform.position
    terrain:Update(position.x, position.z, renderer)
end

function onCreate()
    update_terrain()
end

function onUpdate()
    update_terrain()
end
)lua";
    return write_template_file(project_folder / "scripts" / "survival_controller.lua", controller, error) &&
        write_template_file(project_folder / "scripts" / "survival_terrain.lua", terrain_script, error);
}

bool add_fpp_scene(const std::shared_ptr<commons::ecs>& registry,
    const std::filesystem::path& folder, std::string& error) {
    const auto block_asset = folder / "assets" / "models" / "course-block.bmodel";
    commons::editable_model_data block;
    const auto source = std::filesystem::path(COMMONS_MODEL_ASSET_DIR) / "primitive-cube.bmodel";
    if (!commons::load_editable_model(source, block, error)) return false;
    for (auto& mesh : block.meshes) {
        mesh.material_path.clear();
        for (auto& vertex : mesh.vertices) vertex.position *= .5f;
    }
    if (!commons::save_editable_model(block_asset, block, error)) return false;

    const auto add_block = [&](const std::string& name, bgui::vec3 position, bgui::vec3 size,
        commons::color color, float roughness, float metallic, bool collider = true, float yaw = 0.f) {
        auto geometry = std::make_unique<commons::model>(block_asset.string());
        if (geometry->meshes.empty()) return false;
        for (auto& mesh : geometry->meshes) {
            auto material = mesh.getMaterial();
            material.set_uniform("material.albedo", color);
            material.set_uniform("material.roughness", roughness);
            material.set_uniform("material.metallic", metallic);
            mesh.setMaterial(material);
        }
        auto entity = registry->create();
        registry->entity_names[entity.id] = name;
        auto pose = registry->get<commons::transform>(entity.id);
        pose->set_position(position);
        pose->set_scale(size);
        pose->set_rotation({0.f, yaw, 0.f});
        registry->add<commons::renderer>(entity, geometry.release());
        if (collider) {
            registry->add<commons::physics>(entity, true);
            registry->get<commons::physics>(entity.id)->configure_collision(
                commons::physics::shapes::box_shape, {1.f, 1.f, 1.f}, {0.f, 0.f, 0.f}, true, false);
        }
        return true;
    };
    const commons::color concrete{.36f, .39f, .42f, 1.f};
    const commons::color steel{.20f, .29f, .34f, 1.f};
    const commons::color orange{.95f, .37f, .08f, 1.f};
    const commons::color asphalt{.19f, .22f, .24f, 1.f};
    const commons::color paint{.88f, .77f, .52f, 1.f};
    if (!add_block("Ground", {0.f, -.5f, -3.f}, {15.f, 1.f, 38.f}, asphalt, .95f, 0.f) ||
        !add_block("Left boundary", {-6.5f, 1.f, -3.f}, {.5f, 2.f, 38.f}, concrete, .85f, 0.f) ||
        !add_block("Right boundary", {6.5f, 1.f, -3.f}, {.5f, 2.f, 38.f}, concrete, .85f, 0.f) ||
        !add_block("Start boundary", {0.f, .7f, 15.f}, {13.f, 1.4f, .5f}, concrete, .85f, 0.f) ||
        !add_block("End boundary", {0.f, .7f, -21.f}, {13.f, 1.4f, .5f}, concrete, .85f, 0.f) ||
        !add_block("Finish beam", {0.f, 3.1f, -17.f}, {5.5f, .45f, .55f}, orange, .48f, .18f) ||
        !add_block("Finish left", {-2.6f, 1.5f, -17.f}, {.45f, 3.f, .55f}, steel, .48f, .35f) ||
        !add_block("Finish right", {2.6f, 1.5f, -17.f}, {.45f, 3.f, .55f}, steel, .48f, .35f)) {
        error = "Could not load the FPP course geometry.";
        return false;
    }
    for (int i = 0; i < 5; ++i) {
        const float x = i % 2 == 0 ? -2.7f : 2.7f;
        const float z = 5.f - 4.3f * i;
        if (!add_block("Slalom wall " + std::to_string(i + 1), {x, .75f, z},
                {7.f, 1.5f, .65f}, steel, .52f, .22f) ||
            !add_block("High visibility stripe " + std::to_string(i + 1), {x, 1.47f, z},
                {7.02f, .08f, .68f}, orange, .58f, .05f, false)) {
            error = "Could not load the FPP course obstacle.";
            return false;
        }
    }
    for (const float side : {-1.f, 1.f}) {
        if (!add_block("Lane edge", {side * 5.9f, .008f, -2.f},
                {.09f, .012f, 32.f}, paint, .78f, 0.f, false)) {
            error = "Could not create the FPP lane markings.";
            return false;
        }
        for (const float z : {10.f, 1.4f, -7.2f, -15.8f}) {
            if (!add_block("Wall pillar", {side * 6.1f, 1.1f, z},
                    {.46f, 2.2f, .53f}, concrete, .88f, 0.f)) {
                error = "Could not create the FPP wall details.";
                return false;
            }
        }
    }
    for (int i = 0; i < 5; ++i) {
        const float side = i % 2 == 0 ? 1.f : -1.f;
        const float z = 7.3f - 4.3f * i;
        const float x = side * 3.25f;
        for (const float wing : {-1.f, 1.f}) {
            if (!add_block("Route chevron", {x + wing * .26f, .009f, z},
                    {.64f, .012f, .14f}, paint, .80f, 0.f, false, wing * -32.f)) {
                error = "Could not create the FPP route markings.";
                return false;
            }
        }
    }
    for (const float z : {11.f, -17.f}) {
        if (!add_block(z > 0.f ? "Start line" : "Finish line", {0.f, .008f, z},
                {5.f, .012f, .23f}, paint, .78f, 0.f, false)) {
            error = "Could not create the FPP start and finish markers.";
            return false;
        }
    }
    auto sun = registry->create();
    registry->entity_names[sun.id] = "Sun";
    registry->add<commons::directional_light>(sun, bgui::vec3{-.55f, -1.f, -.36f},
        bgui::vec3{.23f, .25f, .29f}, bgui::vec3{1.f, .89f, .74f}, 2.5f);

    auto player = registry->create();
    registry->entity_names[player.id] = "Player";
    registry->get<commons::transform>(player.id)->set_position({0.f, 0.1f, 10.f});
    registry->add<commons::physics>(
        player,
        false,
        commons::physics::shapes::forma_capsula
    );
    auto body = registry->get<commons::physics>(player.id);
    body->configure_collision(
        commons::physics::shapes::forma_capsula,
        {0.7f, 0.6f, 0.7f},
        {0.f, 0.9f, 0.f},
        true,
        false
    );
    body->set_body_type(commons::physics::body_type::character);
    body->setFriccao(0.f);

    auto player_camera = registry->create();
    registry->entity_names[player_camera.id] = "Player Camera";
    registry->add<commons::camera>(player_camera);
    auto& config = registry->get<commons::camera>(player_camera.id)->config;
    config.sky_solid_color = {.36f, .47f, .61f, 1.f};
    config.atmosphere_zenith = {.27f, .39f, .57f};
    config.fog_enabled = true;
    config.fog_color = {.46f, .54f, .65f, 1.f};
    config.fog_min_distance = 13.f;
    config.fog_max_distance = 85.f;
    config.post_processing.occlusion = commons::ambient_occlusion_mode::ssao;
    config.post_processing.radius = .65f;
    auto camera_pose = registry->get<commons::transform>(player_camera.id);
    camera_pose->set_position({0.f, 1.45f, 0.f});
    camera_pose->set_rotation({-7.f, -90.f, 0.f});
    registry->get<commons::transform>(player_camera.id)->set_parent(player.id, false);
    registry->add<commons::code>(player, "scripts/fpp_controller.lua");
    const auto controller = registry->get<commons::code>(player.id);
    controller->properties = {
        {"player", "entity", player.id},
        {"camera", "entity", player_camera.id}
    };
    return true;
}

bool add_survival_scene(const std::shared_ptr<commons::ecs>& registry,
    const std::filesystem::path& folder, std::string& error) {
    const auto terrain_asset = folder / "assets" / "models" / "procedural-terrain.bmodel";
    commons::editable_model_data terrain_data;
    commons::editable_mesh_data terrain_mesh;
    terrain_mesh.vertices = {
        {{-1.f, 0.f, -1.f}, {0.f, 1.f, 0.f}, {0.f, 0.f}},
        {{1.f, 0.f, -1.f}, {0.f, 1.f, 0.f}, {1.f, 0.f}},
        {{1.f, 0.f, 1.f}, {0.f, 1.f, 0.f}, {1.f, 1.f}},
        {{-1.f, 0.f, 1.f}, {0.f, 1.f, 0.f}, {0.f, 1.f}}
    };
    terrain_mesh.faces = {{0, 1, 2, 3}};
    terrain_data.meshes.push_back(std::move(terrain_mesh));
    if (!commons::save_editable_model(terrain_asset, terrain_data, error)) return false;

    auto sun = registry->create();
    registry->entity_names[sun.id] = "Sun";
    registry->add<commons::directional_light>(sun, bgui::vec3{-.45f, -1.f, -.35f},
        bgui::vec3{.20f, .24f, .29f}, bgui::vec3{1.f, .86f, .64f}, 2.5f);

    auto terrain = registry->create();
    registry->entity_names[terrain.id] = "Procedural Terrain";
    auto terrain_model = std::make_unique<commons::model>(terrain_asset.string());
    if (terrain_model->meshes.empty()) {
        error = "Could not load the survival terrain geometry.";
        return false;
    }
    for (auto& mesh : terrain_model->meshes) {
        auto material = mesh.getMaterial();
        material.set_uniform("material.albedo", commons::color{.28f, .42f, .20f, 1.f});
        material.set_uniform("material.roughness", .92f);
        material.set_uniform("material.metallic", 0.f);
        mesh.setMaterial(material);
    }
    registry->add<commons::renderer>(terrain, terrain_model.release());
    auto terrain_renderer = registry->get<commons::renderer>(terrain.id);
    registry->add<commons::physics>(terrain, true, commons::physics::shapes::mesh_shape);
    auto terrain_physics = registry->get<commons::physics>(terrain.id);
    terrain_physics->set_model_collider_type(commons::physics::model_collider_type::concave);
    terrain_physics->set_body_type(commons::physics::body_type::static_body);
    terrain_physics->configure_collision(
        commons::physics::shapes::mesh_shape,
        {1.f, 1.f, 1.f},
        {0.f, 0.f, 0.f},
        true,
        false
    );
    terrain_physics->setModelo(terrain_renderer->m_modelo);
    registry->add<commons::terrain>(terrain);
    auto procedural_terrain = registry->get<commons::terrain>(terrain.id);
    procedural_terrain->streaming_enabled = true;
    bubble::procedural_terrain_settings terrain_settings;
    terrain_settings.seed = 138;
    terrain_settings.chunk_size = 16;
    terrain_settings.resolution = 16;
    terrain_settings.load_radius = 3;
    terrain_settings.unload_radius = 4;
    procedural_terrain->streamer.configure(terrain_settings);

    auto player = registry->create();
    registry->entity_names[player.id] = "Survivor";
    registry->get<commons::transform>(player.id)->set_position({0.f, 8.f, 0.f});
    registry->add<commons::physics>(player, false, commons::physics::shapes::forma_capsula);
    auto body = registry->get<commons::physics>(player.id);
    body->configure_collision(
        commons::physics::shapes::forma_capsula,
        {.7f, .6f, .7f},
        {0.f, .9f, 0.f},
        true,
        false
    );
    body->set_body_type(commons::physics::body_type::character);
    body->setFriccao(.2f);

    auto player_camera = registry->create();
    registry->entity_names[player_camera.id] = "Survival Camera";
    registry->add<commons::camera>(player_camera);
    auto& config = registry->get<commons::camera>(player_camera.id)->config;
    config.sky_solid_color = {.34f, .52f, .72f, 1.f};
    config.atmosphere_zenith = {.25f, .42f, .68f};
    config.fog_enabled = true;
    config.fog_color = {.47f, .58f, .68f, 1.f};
    config.fog_min_distance = 30.f;
    config.fog_max_distance = 120.f;
    auto camera_pose = registry->get<commons::transform>(player_camera.id);
    camera_pose->set_position({0.f, 1.55f, 0.f});
    camera_pose->set_rotation({-8.f, 0.f, 0.f});
    registry->get<commons::transform>(player_camera.id)->set_parent(player.id, false);

    registry->add<commons::code>(terrain, "scripts/survival_terrain.lua");
    registry->get<commons::code>(terrain.id)->properties = {
        {"camera", "entity", player_camera.id},
        {"seed", "number", 138.f},
        {"chunk_size", "number", 16.f},
        {"load_radius", "number", 3.f}
    };

    registry->add<commons::code>(player, "scripts/survival_controller.lua");
    registry->get<commons::code>(player.id)->properties = {
        {"player", "entity", player.id},
        {"camera", "entity", player_camera.id},
        {"move_speed", "number", 6.f},
        {"mouse_sensitivity", "number", .12f}
    };
    return true;
}

}

std::filesystem::path project_file_path(
    const std::filesystem::path& project_folder
) {
    return project_folder / "project.bengine";
}

bool create_project_files(
    const std::filesystem::path& project_folder,
    std::string& error,
    const project_template selected_template
) {
    error.clear();
    if (project_folder.empty() || project_folder.filename().empty() ||
        project_folder.filename() == "." || project_folder.filename() == "..") {
        error = "Choose a valid project folder name.";
        return false;
    }

    std::error_code filesystem_error;
    const auto absolute_folder = std::filesystem::absolute(
        project_folder,
        filesystem_error
    ).lexically_normal();
    if (filesystem_error) {
        error = "Could not resolve project location: " +
            filesystem_error.message();
        return false;
    }
    if (std::filesystem::exists(absolute_folder, filesystem_error)) {
        if (filesystem_error) {
            error = "Could not inspect project location: " +
                filesystem_error.message();
            return false;
        }
        error = "A file or folder already exists at '" +
            absolute_folder.string() + "'. Choose a different project name.";
        return false;
    }
    if (filesystem_error) {
        error = "Could not inspect project location: " +
            filesystem_error.message();
        return false;
    }

    std::filesystem::create_directories(
        absolute_folder / "assets" / "models",
        filesystem_error
    );
    if (filesystem_error) {
        error = "Could not create project folders: " +
            filesystem_error.message();
        return false;
    }
    std::filesystem::create_directories(
        absolute_folder / "assets" / "textures",
        filesystem_error
    );
    if (filesystem_error) {
        error = "Could not create project folders: " +
            filesystem_error.message();
        return false;
    }
    std::filesystem::create_directories(
        absolute_folder / "scripts",
        filesystem_error
    );
    if (filesystem_error) {
        error = "Could not create project folders: " +
            filesystem_error.message();
        return false;
    }

    if (selected_template == project_template::fpp &&
        !write_fpp_scripts(absolute_folder, error))
        return false;
    if (selected_template == project_template::survival &&
        !write_survival_scripts(absolute_folder, error))
        return false;

    auto registry = std::make_shared<commons::ecs>();
    auto camera_entity = registry->create();
    registry->add<commons::camera>(camera_entity);
    if (selected_template == project_template::fpp) {
        if (!add_fpp_scene(registry, absolute_folder, error)) return false;
        auto editor_camera = registry->get<commons::transform>(camera_entity.id);
        editor_camera->set_position({12.f, 15.f, 22.f});
        editor_camera->set_rotation({-32.f, -115.f, 0.f});
    } else if (selected_template == project_template::survival) {
        if (!add_survival_scene(registry, absolute_folder, error)) return false;
        auto editor_camera = registry->get<commons::transform>(camera_entity.id);
        editor_camera->set_position({18.f, 20.f, 24.f});
        editor_camera->set_rotation({-28.f, -145.f, 0.f});
    }
    project_persistence_system persistence(registry, camera_entity.id);
    return persistence.save(project_file_path(absolute_folder).string(), error);
}

}
