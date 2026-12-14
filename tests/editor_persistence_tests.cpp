#include "prefab_asset.hpp"
#include "project_file_transaction.hpp"
#include "scene_files.hpp"
#include "project_persistence_system.hpp"
#include "project_creation_system.hpp"
#include "project_preview.hpp"

#include "components/camera.hpp"
#include "components/code.hpp"
#include "components/directional_light.hpp"
#include "components/physics.hpp"
#include "components/point_light.hpp"
#include "components/spot_light.hpp"
#include "components/sound_listener.hpp"
#include "components/sound_player.hpp"
#include "components/renderer.hpp"
#include "components/terrain.hpp"
#include "components/transform.hpp"
#include "debugging/script_log.hpp"
#include "systems/code_system.hpp"

#include <gtest/gtest.h>
#include <rapidjson/document.h>
#include <rapidjson/stringbuffer.h>
#include <rapidjson/writer.h>

#include <chrono>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <memory>
#include <string>
#include <unordered_map>
#include <vector>

namespace {

std::filesystem::path temporary_project_path() {
    const auto timestamp = std::chrono::high_resolution_clock::now()
        .time_since_epoch()
        .count();
    return std::filesystem::temp_directory_path() /
        ("cpp-bengine-project-" + std::to_string(timestamp) + ".bengine");
}

std::string read_file(const std::filesystem::path& path) {
    std::ifstream file(path, std::ios::binary);
    return {
        std::istreambuf_iterator<char>(file),
        std::istreambuf_iterator<char>()
    };
}

std::filesystem::path scene_file_for_project(
    const std::filesystem::path& project_path
) {
    rapidjson::Document project;
    const auto contents = read_file(project_path);
    project.Parse(contents.data(), contents.size());
    if (project.IsObject() && project.HasMember("scene") &&
        project["scene"].IsString()) {
        const std::filesystem::path scene_path(project["scene"].GetString());
        return scene_path.is_absolute()
            ? scene_path
            : project_path.parent_path() / scene_path;
    }
    return project_path.parent_path() /
        (project_path.stem().string() + ".scene");
}

void remove_project_files(const std::filesystem::path& project_path) {
    std::error_code ignored;
    std::filesystem::remove(scene_file_for_project(project_path), ignored);
    std::filesystem::remove(project_path, ignored);
}

TEST(ProjectPersistenceTest, ReloadsSceneInstancesAndRendererFlags) {
    const auto folder = temporary_project_path().replace_extension();
    std::filesystem::create_directory(folder);
    struct cleanup {
        std::filesystem::path folder;
        ~cleanup() { std::filesystem::remove_all(folder); }
    } remove{folder};
    const auto model = folder / "triangle.bmodel";
    std::ofstream(model) << R"({"format":"bengine-model","version":1,"meshes":[
        {"vertices":[[0,0,0,0,0],[1,0,0,1,0],[0,1,0,0,1]],"faces":[[0,1,2]]}]})";
    auto registry = std::make_shared<commons::ecs>();
    auto editor_camera = registry->create();
    registry->add<commons::camera>(editor_camera);
    auto entity = registry->create();
    registry->add<commons::renderer>(entity, model.string().c_str());
    auto source = registry->get<commons::renderer>(entity.id);
    ASSERT_EQ(source->m_modelo->meshes.size(), 1u);
    source->local_instances = true;
    source->particle_layer = true;
    source->bounds_padding = 1.25f;
    bubble::foliage_settings foliage_settings;
    foliage_settings.width=4; foliage_settings.depth=4; foliage_settings.density=2; foliage_settings.seed=77;
    source->foliage=std::make_shared<bubble::foliage>();
    ASSERT_TRUE(source->foliage->configure(foliage_settings));
    std::vector<commons::transform> instances(2);
    instances[1].set_position({1, 2, 3});
    source->m_modelo->meshes[0].setInstances(std::move(instances));

    editor::ui::project_persistence_system persistence(registry, editor_camera.id);
    const auto project = (folder / "project.bengine").string();
    std::string error;
    ASSERT_TRUE(persistence.save(project, error)) << error;
    ASSERT_TRUE(persistence.load(project, error)) << error;
    const auto restored = registry->get<commons::renderer>(entity.id);
    ASSERT_TRUE(restored);
    EXPECT_TRUE(restored->local_instances);
    EXPECT_TRUE(restored->particle_layer);
    EXPECT_FLOAT_EQ(restored->bounds_padding, 1.25f);
    ASSERT_TRUE(restored->foliage);
    EXPECT_NE(restored->foliage,source->foliage);
    EXPECT_EQ(restored->foliage->settings(),foliage_settings);
    EXPECT_EQ(restored->foliage->instances().size(),32u);
    ASSERT_EQ(restored->m_modelo->meshes[0].instances().size(), 2u);
    EXPECT_EQ(restored->m_modelo->meshes[0].instances()[1].get_position(), (bgui::vec3{1, 2, 3}));
}

TEST(ProjectPersistenceTest, RoundTripsGameStartupSettings) {
    const auto path = temporary_project_path();
    const auto folder = path.parent_path() / path.stem();
    std::filesystem::create_directories(folder);
    const auto project = folder / path.filename();
    struct cleanup {
        std::filesystem::path folder;
        ~cleanup() { std::filesystem::remove_all(folder); }
    } remove{folder};

    auto registry = std::make_shared<commons::ecs>();
    auto editor_camera = registry->create();
    registry->add<commons::camera>(editor_camera);
    editor::ui::project_persistence_system persistence(registry, editor_camera.id);
    persistence.set_game_name("A Game");
    persistence.set_window_title("A Game Window");
    persistence.set_start_fullscreen(true);
    persistence.set_startup_resolution(1600, 900);
    std::string error;

    ASSERT_TRUE(persistence.save(project.string(), error)) << error;
    const auto saved = read_file(project);
    rapidjson::Document document;
    document.Parse(saved.data(), saved.size());
    ASSERT_FALSE(document.HasParseError());
    EXPECT_STREQ(document["settings"]["game_name"].GetString(), "A Game");
    EXPECT_EQ(document["settings"]["startup_width"].GetInt(), 1600);

    persistence.set_game_name("Changed");
    persistence.set_window_title("Changed");
    persistence.set_start_fullscreen(false);
    persistence.set_startup_resolution(800, 600);
    ASSERT_TRUE(persistence.load(project.string(), error)) << error;
    EXPECT_EQ(persistence.game_name(), "A Game");
    EXPECT_EQ(persistence.window_title(), "A Game Window");
    EXPECT_TRUE(persistence.start_fullscreen());
    EXPECT_EQ(persistence.startup_width(), 1600);
    EXPECT_EQ(persistence.startup_height(), 900);

    auto legacy_path = folder / "legacy.bengine";
    document["settings"].RemoveMember("game_name");
    document["settings"].RemoveMember("window_title");
    document["settings"].RemoveMember("start_fullscreen");
    document["settings"].RemoveMember("startup_width");
    document["settings"].RemoveMember("startup_height");
    rapidjson::StringBuffer legacy_buffer;
    rapidjson::Writer<rapidjson::StringBuffer> legacy_writer(legacy_buffer);
    document.Accept(legacy_writer);
    std::ofstream(legacy_path) << legacy_buffer.GetString();
    ASSERT_TRUE(persistence.load(legacy_path.string(), error)) << error;
    EXPECT_TRUE(persistence.game_name().empty());
    EXPECT_EQ(persistence.window_title(), "Bubble Engine - Runtime");
    EXPECT_FALSE(persistence.start_fullscreen());
    EXPECT_EQ(persistence.startup_width(), 1200);
    EXPECT_EQ(persistence.startup_height(), 600);

    const auto current = read_file(project);
    rapidjson::Document invalid_document;
    invalid_document.Parse(current.data(), current.size());
    ASSERT_FALSE(invalid_document.HasParseError());
    invalid_document["settings"]["startup_width"].SetInt(100);
    rapidjson::StringBuffer buffer;
    rapidjson::Writer<rapidjson::StringBuffer> writer(buffer);
    invalid_document.Accept(writer);
    std::ofstream(project) << buffer.GetString();
    EXPECT_FALSE(persistence.load(project.string(), error));
}

TEST(ProjectPersistenceTest, KeepsEditorCameraOutOfSceneAndRoundTripsSceneCameras) {
    auto registry = std::make_shared<commons::ecs>();
    auto editor_camera_entity = registry->create(17);
    registry->add<commons::camera>(editor_camera_entity);
    auto scene_camera_entity = registry->create(23);
    registry->add<commons::camera>(scene_camera_entity);

    const auto editor_camera = registry->get<commons::camera>(editor_camera_entity.id);
    const auto scene_camera = registry->get<commons::camera>(scene_camera_entity.id);
    editor_camera->config.post_processing = {commons::ambient_occlusion_mode::gtao, 1.25f, 0.4f};
    scene_camera->config.post_processing = {commons::ambient_occlusion_mode::hbao, 2.f, 0.75f};
    editor_camera->config.skybox_image = "assets/editor-cross.png";
    editor_camera->config.use_skybox = true;
    editor_camera->config.atmosphere_zenith = {0.2f, 0.3f, 0.4f};
    editor_camera->config.fog_enabled = true;
    editor_camera->config.fog_color = {0.2f, 0.4f, 0.6f, 1.f};
    editor_camera->config.fog_density = 0.035f;
    editor_camera->config.fog_min_distance = 18.f;
    editor_camera->config.fog_max_distance = 240.f;
    editor_camera->config.fov = 63.f;
    editor_camera->config.corte_curto = 0.25f;
    registry->get<commons::transform>(editor_camera_entity.id)->set_position(
        {2.f, 3.f, 4.f}
    );
    registry->get<commons::transform>(editor_camera_entity.id)->set_rotation(
        {11.f, 22.f, 33.f}
    );
    registry->get<commons::transform>(scene_camera_entity.id)->set_position(
        {5.f, 6.f, 7.f}
    );

    editor::ui::project_persistence_system persistence(
        registry,
        editor_camera_entity.id
    );
    const auto path = temporary_project_path();
    const auto path_string = path.string();
    std::string error;

    ASSERT_TRUE(persistence.save(path_string, error)) << error;
    const auto saved_project_contents = read_file(path);
    rapidjson::Document saved_project;
    saved_project.Parse(saved_project_contents.data(), saved_project_contents.size());
    ASSERT_FALSE(saved_project.HasParseError());
    EXPECT_FALSE(saved_project.HasMember("entities"));
    EXPECT_TRUE(saved_project.HasMember("scene"));
    const auto scene_path = scene_file_for_project(path);
    const auto saved_scene_contents = read_file(scene_path);
    rapidjson::Document saved_scene;
    saved_scene.Parse(saved_scene_contents.data(), saved_scene_contents.size());
    ASSERT_FALSE(saved_scene.HasParseError());
    EXPECT_STREQ(saved_scene["format"].GetString(), "bubble-engine-scene");
    ASSERT_EQ(saved_scene["entities"].Size(), 1U);
    EXPECT_EQ(
        saved_scene["entities"][0]["id"].GetUint(),
        scene_camera_entity.id
    );

    registry->get<commons::transform>(editor_camera_entity.id)->set_position(
        {-1.f, -1.f, -1.f}
    );
    registry->get<commons::transform>(scene_camera_entity.id)->set_position(
        {-2.f, -2.f, -2.f}
    );

    editor_camera->config.skybox_image.clear();
    editor_camera->config.use_skybox = false;
    editor_camera->config.fog_enabled = false;
    editor_camera->config.fog_density = 0.f;
    editor_camera->config.fov = 90.f;
    editor_camera->config.corte_curto = 0.1f;
    ASSERT_TRUE(persistence.load(path_string, error)) << error;
    EXPECT_EQ(editor_camera->config.post_processing.occlusion, commons::ambient_occlusion_mode::gtao);
    EXPECT_FLOAT_EQ(editor_camera->config.post_processing.radius, 1.25f);
    EXPECT_FLOAT_EQ(editor_camera->config.post_processing.strength, 0.4f);
    const auto loaded_scene_camera = registry->get<commons::camera>(scene_camera_entity.id);
    ASSERT_NE(loaded_scene_camera, nullptr);
    EXPECT_EQ(loaded_scene_camera->config.post_processing.occlusion, commons::ambient_occlusion_mode::hbao);
    EXPECT_FLOAT_EQ(loaded_scene_camera->config.post_processing.radius, 2.f);
    EXPECT_FLOAT_EQ(loaded_scene_camera->config.post_processing.strength, 0.75f);
    EXPECT_EQ(editor_camera->config.skybox_image, "assets/editor-cross.png");
    EXPECT_TRUE(editor_camera->config.use_skybox);
    EXPECT_TRUE(editor_camera->config.fog_enabled);
    EXPECT_FLOAT_EQ(editor_camera->config.fog_density, 0.035f);
    EXPECT_FLOAT_EQ(editor_camera->config.fog_min_distance, 18.f);
    EXPECT_FLOAT_EQ(editor_camera->config.fog_max_distance, 240.f);
    EXPECT_FLOAT_EQ(editor_camera->config.fog_color.g, 0.4f);
    EXPECT_FLOAT_EQ(editor_camera->config.fov, 63.f);
    EXPECT_FLOAT_EQ(editor_camera->config.corte_curto, 0.25f);
    EXPECT_FLOAT_EQ(editor_camera->config.atmosphere_zenith.x, 0.2f);
    EXPECT_EQ(editor_camera->skybox_asset_root, path.parent_path().string());
    EXPECT_EQ(registry->get<commons::camera>(editor_camera_entity.id), editor_camera);
    EXPECT_NE(registry->get<commons::camera>(scene_camera_entity.id), scene_camera);

    const auto editor_position =
        registry->get<commons::transform>(editor_camera_entity.id)->get_position();
    EXPECT_FLOAT_EQ(editor_position.x, 2.f);
    EXPECT_FLOAT_EQ(editor_position.y, 3.f);
    EXPECT_FLOAT_EQ(editor_position.z, 4.f);
    const auto editor_rotation =
        registry->get<commons::transform>(editor_camera_entity.id)->get_rotation();
    EXPECT_FLOAT_EQ(editor_rotation.x, 11.f);
    EXPECT_FLOAT_EQ(editor_rotation.y, 22.f);
    EXPECT_FLOAT_EQ(editor_rotation.z, 33.f);
    const auto scene_position =
        registry->get<commons::transform>(scene_camera_entity.id)->get_position();
    EXPECT_FLOAT_EQ(scene_position.x, 5.f);
    EXPECT_FLOAT_EQ(scene_position.y, 6.f);
    EXPECT_FLOAT_EQ(scene_position.z, 7.f);

    remove_project_files(path);
}

TEST(ProjectPersistenceTest, TracksSavedStateAcrossEditsUndoLoadsAndTemporaryExports) {
    auto registry = std::make_shared<commons::ecs>();
    auto camera = registry->create();
    registry->add<commons::camera>(camera);
    auto entity = registry->create();
    registry->add<commons::transform>(entity);
    editor::ui::project_persistence_system::entity_name_map names{{entity.id, "Original"}};
    editor::ui::project_persistence_system::entity_state_set locked;
    editor::ui::project_persistence_system persistence(registry, camera.id, &names, nullptr, &locked);
    const auto path = temporary_project_path();
    const auto exported = temporary_project_path();
    std::string error;
    EXPECT_TRUE(persistence.has_unsaved_changes(path.string()));
    ASSERT_TRUE(persistence.save(path.string(), error)) << error;
    EXPECT_FALSE(persistence.has_unsaved_changes(path.string()));
    const auto saved_contents = read_file(path);
    editor::ui::project_persistence_system reloaded(registry, camera.id, &names, nullptr, &locked);
    ASSERT_TRUE(reloaded.load(path.string(), error)) << error;
    EXPECT_FALSE(reloaded.has_unsaved_changes(path.string()));
    names[entity.id] = "Changed";
    EXPECT_TRUE(persistence.has_unsaved_changes(path.string()));
    names[entity.id] = "Original";
    EXPECT_FALSE(persistence.has_unsaved_changes(path.string()));
    locked.insert(entity.id);
    EXPECT_TRUE(persistence.has_unsaved_changes(path.string()));
    locked.clear();
    EXPECT_FALSE(persistence.has_unsaved_changes(path.string()));
    persistence.set_global_gravity({1.f, 2.f, 3.f});
    EXPECT_TRUE(persistence.has_unsaved_changes(path.string()));
    persistence.set_global_gravity({0.f, -9.8f, 0.f});
    EXPECT_FALSE(persistence.has_unsaved_changes(path.string()));
    registry->get<commons::transform>(entity.id)->set_position({1.f, 2.f, 3.f});
    EXPECT_TRUE(persistence.has_unsaved_changes(path.string()));
    ASSERT_TRUE(persistence.save(exported.string(), error)) << error;
    EXPECT_TRUE(persistence.has_unsaved_changes(path.string()));
    EXPECT_FALSE(persistence.save((path / "missing.bengine").string(), error));
    EXPECT_TRUE(persistence.has_unsaved_changes(path.string()));
    EXPECT_EQ(read_file(path), saved_contents);
    ASSERT_TRUE(persistence.load(path.string(), error)) << error;
    EXPECT_FALSE(persistence.has_unsaved_changes(path.string()));
    auto added = registry->create();
    registry->add<commons::transform>(added);
    EXPECT_TRUE(persistence.has_unsaved_changes(path.string()));
    registry->remove(added.id);
    EXPECT_FALSE(persistence.has_unsaved_changes(path.string()));
    remove_project_files(path);
    remove_project_files(exported);
}

TEST(ProjectPersistenceTest, TemporaryExportPreservesCustomSceneSavedState) {
    auto registry = std::make_shared<commons::ecs>();
    auto camera = registry->create();
    registry->add<commons::camera>(camera);
    editor::ui::project_persistence_system persistence(registry, camera.id);
    const auto path = temporary_project_path();
    const auto export_directory = temporary_project_path();
    std::filesystem::create_directory(export_directory);
    const auto exported = export_directory / "runtime.bengine";
    std::string error;
    ASSERT_TRUE(persistence.save(path.string(), error)) << error;
    const auto original_scene = scene_file_for_project(path);
    auto custom_scene = original_scene;
    custom_scene.replace_filename(original_scene.stem().string() + "-custom.scene");
    std::filesystem::rename(original_scene, custom_scene);
    auto contents = read_file(path);
    const auto position = contents.find(original_scene.filename().string());
    ASSERT_NE(position, std::string::npos);
    contents.replace(position, original_scene.filename().string().size(), custom_scene.filename().string());
    { std::ofstream output(path); output << contents; }
    ASSERT_TRUE(persistence.load(path.string(), error)) << error;
    EXPECT_FALSE(persistence.has_unsaved_changes(path.string()));
    ASSERT_TRUE(persistence.save(exported.string(), error)) << error;
    EXPECT_FALSE(persistence.has_unsaved_changes(path.string()));
    ASSERT_TRUE(persistence.save(path.string(), error)) << error;
    EXPECT_EQ(scene_file_for_project(path), custom_scene);
    EXPECT_FALSE(persistence.has_unsaved_changes(path.string()));
    remove_project_files(path);
    remove_project_files(exported);
    std::filesystem::remove_all(export_directory);
}

TEST(ProjectPreviewTest, UsesAProjectSpecificPreviewFilePath) {
    const auto project = std::filesystem::path("projects/sample.bengine");
    EXPECT_EQ(
        editor::ui::project_preview_path(project.string()),
        std::filesystem::path("projects/sample.bengine.preview.png")
    );
}

TEST(ProjectCreationTest, CreatesAnEmptyProjectWithStandardFolders) {
    const auto unique_path = temporary_project_path();
    const auto project_folder = unique_path.parent_path() / unique_path.stem();
    std::string error;

    ASSERT_TRUE(editor::ui::create_project_files(project_folder, error)) << error;
    const auto project_file = editor::ui::project_file_path(project_folder);
    EXPECT_TRUE(std::filesystem::is_regular_file(project_file));
    EXPECT_TRUE(std::filesystem::is_regular_file(project_folder / "project.scene"));
    EXPECT_TRUE(std::filesystem::is_directory(project_folder / "assets" / "models"));
    EXPECT_TRUE(std::filesystem::is_directory(project_folder / "assets" / "textures"));
    EXPECT_TRUE(std::filesystem::is_directory(project_folder / "scripts"));

    auto loaded_registry = std::make_shared<commons::ecs>();
    auto editor_camera = loaded_registry->create();
    loaded_registry->add<commons::camera>(editor_camera);
    editor::ui::project_persistence_system persistence(
        loaded_registry,
        editor_camera.id
    );
    ASSERT_TRUE(persistence.load(project_file.string(), error)) << error;
    EXPECT_TRUE(loaded_registry->entities.empty() == false);
    EXPECT_EQ(loaded_registry->entities.size(), 1U);

    std::error_code ignored;
    std::filesystem::remove_all(project_folder, ignored);
}

TEST(ProjectCreationTest, CreatesAnFppProjectTemplateWithAPlayableScene) {
    const auto unique_path = temporary_project_path();
    const auto project_folder = unique_path.parent_path() / unique_path.stem();
    struct cleanup {
        std::filesystem::path path;
        ~cleanup() {
            std::error_code ignored;
            std::filesystem::remove_all(path, ignored);
        }
    } cleanup{project_folder};
    std::string error;

    ASSERT_TRUE(editor::ui::create_project_files(
        project_folder,
        error,
        editor::ui::project_template::fpp
    )) << error;
    EXPECT_TRUE(std::filesystem::is_regular_file(
        project_folder / "scripts" / "fpp_controller.lua"
    ));
    EXPECT_FALSE(std::filesystem::exists(
        project_folder / "scripts" / "fpp_camera.lua"
    ));

    auto loaded_registry = std::make_shared<commons::ecs>();
    auto editor_camera = loaded_registry->create();
    loaded_registry->add<commons::camera>(editor_camera);
    editor::ui::project_persistence_system persistence(
        loaded_registry,
        editor_camera.id
    );
    ASSERT_TRUE(persistence.load(
        editor::ui::project_file_path(project_folder).string(),
        error
    )) << error;

    const auto player = loaded_registry->find_by_name("Player");
    const auto player_camera = loaded_registry->find_by_name("Player Camera");
    const auto ground = loaded_registry->find_by_name("Ground");
    ASSERT_TRUE(player);
    ASSERT_TRUE(player_camera);
    ASSERT_TRUE(ground);
    EXPECT_EQ(
        loaded_registry->get<commons::transform>(*player_camera)->parent_id,
        *player
    );
    ASSERT_NE(loaded_registry->get<commons::physics>(*player), nullptr);
    EXPECT_EQ(
        loaded_registry->get<commons::physics>(*player)->type,
        commons::physics::body_type::character
    );
    EXPECT_TRUE(loaded_registry->get<commons::physics>(*ground)->type ==
        commons::physics::body_type::static_body);
    EXPECT_EQ(
        loaded_registry->get<commons::code>(*player)->file,
        "scripts/fpp_controller.lua"
    );
    EXPECT_FALSE(loaded_registry->has<commons::code>(*player_camera));
    const auto controller=loaded_registry->get<commons::code>(*player);
    const auto reference=[&](const std::string& name) {
        for(const auto& property:controller->properties)
            if(property.name==name && std::holds_alternative<std::uint32_t>(property.value))
                return std::get<std::uint32_t>(property.value);
        return std::uint32_t{};
    };
    EXPECT_EQ(reference("player"), *player);
    EXPECT_EQ(reference("camera"), *player_camera);
}

TEST(ProjectPersistenceTest, KeepsLoadedEntityIdsInTheLiveRegistry) {
    auto source_registry = std::make_shared<commons::ecs>();
    auto source_camera = source_registry->create(17);
    source_registry->add<commons::camera>(source_camera);
    const auto scene_entity = source_registry->create(23);

    editor::ui::project_persistence_system source_persistence(
        source_registry,
        source_camera.id
    );
    const auto path = temporary_project_path();
    std::string error;
    ASSERT_TRUE(source_persistence.save(path.string(), error)) << error;

    auto destination_registry = std::make_shared<commons::ecs>();
    auto destination_camera = destination_registry->create(17);
    destination_registry->add<commons::camera>(destination_camera);
    destination_registry->create(99);
    editor::ui::project_persistence_system destination_persistence(
        destination_registry,
        destination_camera.id
    );

    ASSERT_TRUE(destination_persistence.load(path.string(), error)) << error;
    EXPECT_TRUE(destination_registry->is_alive(scene_entity.id));
    EXPECT_NE(
        destination_registry->get<commons::transform>(scene_entity.id),
        nullptr
    );
    EXPECT_TRUE(destination_registry->validate_invariants());

    remove_project_files(path);
}

TEST(ProjectPersistenceTest, LoadsStandaloneSceneFiles) {
    auto source_registry = std::make_shared<commons::ecs>();
    auto source_camera = source_registry->create(17);
    source_registry->add<commons::camera>(source_camera);
    const auto scene_entity = source_registry->create(23);
    source_registry->get<commons::transform>(scene_entity.id)->set_position(
        {3.f, 4.f, 5.f}
    );

    const auto scene_path = temporary_project_path().replace_extension(".scene");
    editor::ui::project_persistence_system source_persistence(
        source_registry,
        source_camera.id
    );
    std::string error;
    ASSERT_TRUE(source_persistence.save(scene_path.string(), error)) << error;

    auto destination_registry = std::make_shared<commons::ecs>();
    auto destination_camera = destination_registry->create(17);
    destination_registry->add<commons::camera>(destination_camera);
    editor::ui::project_persistence_system destination_persistence(
        destination_registry,
        destination_camera.id
    );
    ASSERT_TRUE(destination_persistence.load(scene_path.string(), error)) << error;
    const auto transform =
        destination_registry->get<commons::transform>(scene_entity.id);
    ASSERT_NE(transform, nullptr);
    EXPECT_FLOAT_EQ(transform->get_position().x, 3.f);
    EXPECT_FLOAT_EQ(transform->get_position().y, 4.f);
    EXPECT_FLOAT_EQ(transform->get_position().z, 5.f);

    std::filesystem::remove(scene_path);
}

TEST(ProjectPersistenceTest, LoadsLegacyCombinedProjectFiles) {
    const auto path = temporary_project_path();
    {
        std::ofstream legacy_project(path, std::ios::binary);
        legacy_project << R"({
            "format": "bubble-engine-project",
            "version": 1,
            "settings": {"gravity": [1.0, -4.0, 2.0]},
            "entities": [{
                "id": 23,
                "components": {
                    "transform": {
                        "position": [3.0, 4.0, 5.0],
                        "rotation": [0.0, 0.0, 0.0],
                        "scale": [1.0, 1.0, 1.0]
                    }
                }
            }]
        })";
    }

    auto registry = std::make_shared<commons::ecs>();
    auto editor_camera = registry->create(17);
    registry->add<commons::camera>(editor_camera);
    editor::ui::project_persistence_system persistence(registry, editor_camera.id);
    std::string error;

    ASSERT_TRUE(persistence.load(path.string(), error)) << error;
    const auto transform = registry->get<commons::transform>(23);
    ASSERT_NE(transform, nullptr);
    EXPECT_FLOAT_EQ(transform->get_position().x, 3.f);
    EXPECT_FLOAT_EQ(persistence.global_gravity()[1], -4.f);

    remove_project_files(path);
}

TEST(ProjectPersistenceTest, SavesAndLoadsEntityNames) {
    auto registry = std::make_shared<commons::ecs>();
    auto editor_camera = registry->create(17);
    registry->add<commons::camera>(editor_camera);
    registry->get<commons::transform>(editor_camera.id)->set_position({0.f, 0.f, 0.f});

    auto entity = registry->create(23);
    registry->add<commons::transform>(entity);
    std::unordered_map<std::uint32_t, std::string> entity_names{{entity.id, "Coin"}};

    editor::ui::project_persistence_system persistence(registry, 17, &entity_names);
    std::string error;
    const auto path = temporary_project_path();

    ASSERT_TRUE(persistence.save(path.string(), error)) << error;

    const auto saved_contents = read_file(scene_file_for_project(path));
    rapidjson::Document saved_project;
    saved_project.Parse(saved_contents.data(), saved_contents.size());
    ASSERT_FALSE(saved_project.HasParseError());
    EXPECT_EQ(saved_project["entities"][0]["name"].GetString(), std::string("Coin"));

    entity_names.clear();
    ASSERT_TRUE(persistence.load(path.string(), error)) << error;
    EXPECT_EQ(entity_names.at(entity.id), std::string("Coin"));

    remove_project_files(path);
}

TEST(ProjectPersistenceTest, SavesRendererMaterialVisibilityAndLockState) {
    auto registry = std::make_shared<commons::ecs>();
    auto editor_camera = registry->create(17);
    registry->add<commons::camera>(editor_camera);
    auto entity = registry->create(23);
    registry->add<commons::renderer>(entity);
    auto renderer = registry->get<commons::renderer>(entity.id);
    ASSERT_NE(renderer, nullptr);
    renderer->m_modelo = new commons::model();
    renderer->visible = false;
    renderer->m_modelo->meshes.emplace_back(
        std::vector<commons::vertex>{},
        std::vector<unsigned int>{},
        commons::material{}
    );
    auto material = renderer->m_modelo->meshes.front().getMaterial();
    material.set_uniform(
        "material.albedo",
        commons::color{0.2f, 0.4f, 0.6f, 0.8f}
    );
    material.set_uniform("material.metallic", 0.7f);
    material.set_uniform("material.roughness", 0.4f);
    material.set_uniform("material.ao", 0.9f);
    material.set_uniform("uvMundo", true);
    material.set_uniform("material.uvOffsetX", -0.25f);
    material.set_uniform("material.uvRepeatY", 4.f);
    material.set_texture("tex_normal", commons::texture{0, "/textures/normal.png"});
    renderer->m_modelo->meshes.front().setMaterial(material);

    editor::ui::project_persistence_system::entity_state_set locked_entities{
        entity.id
    };
    editor::ui::project_persistence_system persistence(
        registry,
        editor_camera.id,
        nullptr,
        nullptr,
        &locked_entities
    );
    const auto path = temporary_project_path();
    std::string error;

    ASSERT_TRUE(persistence.save(path.string(), error)) << error;

    const auto contents = read_file(scene_file_for_project(path));
    rapidjson::Document saved_scene;
    saved_scene.Parse(contents.data(), contents.size());
    ASSERT_FALSE(saved_scene.HasParseError());
    const auto& saved_entity = saved_scene["entities"][0];
    EXPECT_TRUE(saved_entity["locked"].GetBool());
    const auto& saved_renderer =
        saved_entity["components"]["renderer"];
    EXPECT_FALSE(saved_renderer["visible"].GetBool());
    ASSERT_GE(saved_renderer["materials"].Size(), 1U);
    const auto& albedo = saved_renderer["materials"][0]["albedo"];
    const auto& pbr = saved_renderer["materials"][0];
    ASSERT_TRUE(pbr.HasMember("metallic"));
    EXPECT_FLOAT_EQ(pbr["metallic"].GetFloat(), 0.7f);
    EXPECT_FLOAT_EQ(pbr["roughness"].GetFloat(), 0.4f);
    EXPECT_FLOAT_EQ(pbr["ao"].GetFloat(), 0.9f);
    EXPECT_TRUE(pbr["world_texture"].GetBool());
    EXPECT_FLOAT_EQ(pbr["uvOffsetX"].GetFloat(), -0.25f);
    EXPECT_FLOAT_EQ(pbr["uvOffsetY"].GetFloat(), 0.f);
    EXPECT_FLOAT_EQ(pbr["uvRepeatX"].GetFloat(), 1.f);
    EXPECT_FLOAT_EQ(pbr["uvRepeatY"].GetFloat(), 4.f);
    ASSERT_TRUE(pbr.HasMember("maps"));
    EXPECT_STREQ(pbr["maps"]["tex_normal"].GetString(), "/textures/normal.png");
    ASSERT_EQ(albedo.Size(), 4U);
    EXPECT_GE(albedo[0].GetFloat(), 0.f);
    EXPECT_GE(albedo[1].GetFloat(), 0.f);
    EXPECT_GE(albedo[2].GetFloat(), 0.f);
    EXPECT_GE(albedo[3].GetFloat(), 0.f);

    remove_project_files(path);
}

TEST(ProjectPersistenceTest, LoadsRendererVisibilityAndLockState) {
    auto registry = std::make_shared<commons::ecs>();
    auto editor_camera = registry->create(17);
    registry->add<commons::camera>(editor_camera);
    auto entity = registry->create(23);
    registry->add<commons::renderer>(entity);
    auto renderer = registry->get<commons::renderer>(entity.id);
    ASSERT_NE(renderer, nullptr);
    renderer->m_modelo = new commons::model();
    renderer->visible = false;
    renderer->m_modelo->meshes.emplace_back(
        std::vector<commons::vertex>{},
        std::vector<unsigned int>{},
        commons::material{}
    );

    editor::ui::project_persistence_system::entity_state_set hidden_entities{
        entity.id
    };
    editor::ui::project_persistence_system::entity_state_set locked_entities{
        entity.id
    };
    editor::ui::project_persistence_system persistence(
        registry,
        editor_camera.id,
        nullptr,
        &hidden_entities,
        &locked_entities
    );
    const auto path = temporary_project_path();
    std::string error;

    ASSERT_TRUE(persistence.save(path.string(), error)) << error;
    renderer->visible = true;
    hidden_entities.clear();
    locked_entities.clear();

    ASSERT_TRUE(persistence.load(path.string(), error)) << error;

    const auto loaded_renderer =
        registry->get<commons::renderer>(entity.id);
    ASSERT_NE(loaded_renderer, nullptr);
    EXPECT_FALSE(loaded_renderer->visible);
    EXPECT_TRUE(hidden_entities.contains(entity.id));
    EXPECT_TRUE(locked_entities.contains(entity.id));

    remove_project_files(path);
}

TEST(ProjectPersistenceTest, SavesAndLoadsPhysicsBodies) {
    auto registry = std::make_shared<commons::ecs>();
    auto editor_camera = registry->create(17);
    registry->add<commons::camera>(editor_camera);
    auto body_entity = registry->create(23);
    registry->add<commons::physics>(
        body_entity,
        false,
        commons::physics::shapes::forma_esfera
    );
    registry->get<commons::physics>(body_entity.id)->setMass(2.5f);

    editor::ui::project_persistence_system persistence(registry, 17);
    const auto path = temporary_project_path();
    std::string error;

    ASSERT_TRUE(persistence.save(path.string(), error)) << error;
    ASSERT_TRUE(persistence.load(path.string(), error)) << error;

    const auto loaded_physics =
        registry->get<commons::physics>(body_entity.id);
    ASSERT_NE(loaded_physics, nullptr);
    EXPECT_EQ(
        loaded_physics->e_forma,
        commons::physics::shapes::forma_esfera
    );
    EXPECT_FLOAT_EQ(loaded_physics->m_massa, 2.5f);

    remove_project_files(path);
}

TEST(ProjectPersistenceTest, SavesAndLoadsModelPhysicsShape) {
    auto registry = std::make_shared<commons::ecs>();
    auto editor_camera = registry->create(17);
    registry->add<commons::camera>(editor_camera);
    auto body_entity = registry->create(23);
    registry->add<commons::physics>(
        body_entity,
        true,
        commons::physics::shapes::mesh_shape
    );
    auto physics = registry->get<commons::physics>(body_entity.id);
    physics->set_model_collider_type(
        commons::physics::model_collider_type::concave
    );

    editor::ui::project_persistence_system persistence(registry, 17);
    const auto path = temporary_project_path();
    std::string error;
    ASSERT_TRUE(persistence.save(path.string(), error)) << error;
    ASSERT_TRUE(persistence.load(path.string(), error)) << error;

    const auto loaded = registry->get<commons::physics>(body_entity.id);
    ASSERT_NE(loaded, nullptr);
    EXPECT_EQ(loaded->e_forma, commons::physics::shapes::mesh_shape);
    EXPECT_EQ(
        loaded->model_collider,
        commons::physics::model_collider_type::concave
    );
    remove_project_files(path);
}

TEST(ProjectPersistenceTest, SavesAndLoadsGlobalGravitySettings) {
    auto registry = std::make_shared<commons::ecs>();
    auto editor_camera = registry->create(17);
    registry->add<commons::camera>(editor_camera);
    editor::ui::project_persistence_system persistence(registry, 17);
    persistence.set_global_gravity({1.5f, -4.f, 2.25f});
    const auto path = temporary_project_path();
    std::string error;

    ASSERT_TRUE(persistence.save(path.string(), error)) << error;
    persistence.set_global_gravity({0.f, -9.8f, 0.f});
    ASSERT_TRUE(persistence.load(path.string(), error)) << error;
    const auto& gravity = persistence.global_gravity();
    EXPECT_FLOAT_EQ(gravity[0], 1.5f);
    EXPECT_FLOAT_EQ(gravity[1], -4.f);
    EXPECT_FLOAT_EQ(gravity[2], 2.25f);

    remove_project_files(path);
}

TEST(ProjectPersistenceTest, ResolvesLuaScriptsFromProjectDirectory) {
    const auto directory = temporary_project_path().parent_path() /
        temporary_project_path().stem();
    std::filesystem::create_directories(directory / "scripts");
    {
        std::ofstream script(directory / "scripts" / "logic.lua");
        script << "function setup() end\nfunction update() end\n";
    }

    auto registry = std::make_shared<commons::ecs>();
    auto editor_camera = registry->create(17);
    registry->add<commons::camera>(editor_camera);
    auto scripted_entity = registry->create(23);
    registry->add<commons::code>(
        scripted_entity,
        "scripts/logic.lua"
    );

    editor::ui::project_persistence_system persistence(registry, 17);
    const auto project_file = directory / "project.bengine";
    std::string error;

    ASSERT_TRUE(persistence.save(project_file.string(), error)) << error;
    ASSERT_TRUE(persistence.load(project_file.string(), error)) << error;

    const auto loaded_code = registry->get<commons::code>(scripted_entity.id);
    ASSERT_NE(loaded_code, nullptr);
    EXPECT_EQ(loaded_code->file, "scripts/logic.lua");
    EXPECT_EQ(
        loaded_code->arquivoCompleto,
        std::filesystem::absolute(directory / "scripts" / "logic.lua").string()
    );

    const auto runtime_file = temporary_project_path();
    ASSERT_TRUE(persistence.save(runtime_file.string(), error)) << error;
    const auto saved_contents = read_file(scene_file_for_project(runtime_file));
    rapidjson::Document saved_project;
    saved_project.Parse(saved_contents.data(), saved_contents.size());
    ASSERT_FALSE(saved_project.HasParseError());
    EXPECT_EQ(
        saved_project["entities"][0]["components"]["code"]["directory"]
            .GetString(),
        loaded_code->arquivoCompleto
    );

    remove_project_files(runtime_file);
    std::filesystem::remove_all(directory);
}

TEST(ProjectPersistenceTest, RejectsComponentsWithoutSerializationSupport) {
    auto registry = std::make_shared<commons::ecs>();
    auto editor_camera = registry->create(17);
    registry->add<commons::camera>(editor_camera);
    auto entity = registry->create(23);
    registry->add<commons::point_light>(entity);

    editor::ui::project_persistence_system persistence(registry, 17);
    std::string error;

    EXPECT_FALSE(persistence.save(temporary_project_path().string(), error));
    EXPECT_NE(error.find("does not support project serialization"), std::string::npos);
}

TEST(ProjectPersistenceTest, RoundTripsSpotLightSettings) {
    auto registry = std::make_shared<commons::ecs>();
    auto editor_camera = registry->create(17);
    registry->add<commons::camera>(editor_camera);
    auto entity = registry->create(23);
    registry->add<commons::spot_light>(entity);
    auto light = registry->get<commons::spot_light>(entity.id);
    light->position = {2.f, 3.f, 4.f};
    light->direction = {0.f, 0.f, -1.f};
    light->color = {0.4f, 0.5f, 0.6f};
    light->intensity = 7.f;
    light->inner_cutoff = 9.f;
    light->outer_cutoff = 24.f;
    light->shadows = false;
    light->shadow_distance = 75.f;
    light->shadow_bias = 0.003f;
    light->shadow_strength = 0.6f;

    editor::ui::project_persistence_system persistence(registry, editor_camera.id);
    const auto path = temporary_project_path();
    std::string error;
    ASSERT_TRUE(persistence.save(path.string(), error)) << error;
    ASSERT_TRUE(persistence.load(path.string(), error)) << error;

    light = registry->get<commons::spot_light>(entity.id);
    ASSERT_NE(light, nullptr);
    EXPECT_FLOAT_EQ(light->position.z, 4.f);
    EXPECT_FLOAT_EQ(light->direction.z, -1.f);
    EXPECT_FLOAT_EQ(light->color.y, 0.5f);
    EXPECT_FLOAT_EQ(light->intensity, 7.f);
    EXPECT_FLOAT_EQ(light->inner_cutoff, 9.f);
    EXPECT_FLOAT_EQ(light->outer_cutoff, 24.f);
    EXPECT_FALSE(light->shadows);
    EXPECT_FLOAT_EQ(light->shadow_distance, 75.f);
    EXPECT_FLOAT_EQ(light->shadow_bias, 0.003f);
    EXPECT_FLOAT_EQ(light->shadow_strength, 0.6f);
    remove_project_files(path);
}

TEST(ProjectPersistenceTest, MigratesLegacySpotOcclusionOnlyForCamerasWithoutSettings) {
    using mode = commons::ambient_occlusion_mode;
    auto registry = std::make_shared<commons::ecs>();
    auto editor_camera = registry->create(17);
    registry->add<commons::camera>(editor_camera);
    auto legacy_camera = registry->create(23);
    registry->add<commons::camera>(legacy_camera);
    auto configured_camera = registry->create(24);
    registry->add<commons::camera>(configured_camera);
    auto light = registry->create(25);
    registry->add<commons::spot_light>(light);

    editor::ui::project_persistence_system persistence(registry, editor_camera.id);
    const auto path = temporary_project_path();
    std::string error;
    ASSERT_TRUE(persistence.save(path.string(), error)) << error;
    const auto scene_path = scene_file_for_project(path);
    rapidjson::Document scene;
    scene.Parse(read_file(scene_path).c_str());
    ASSERT_FALSE(scene.HasParseError());
    for (auto& item : scene["entities"].GetArray()) {
        const auto id = item["id"].GetUint();
        auto& components = item["components"];
        if (id == legacy_camera.id)
            ASSERT_TRUE(components["camera"].RemoveMember("post_processing"));
        if (id == light.id) {
            auto& spot = components["spot_light"];
            EXPECT_FALSE(spot.HasMember("ssao_enabled"));
            spot.AddMember("ssao_enabled", true, scene.GetAllocator());
            spot.AddMember("ssao_radius", 1.25f, scene.GetAllocator());
            spot.AddMember("ssao_strength", 0.4f, scene.GetAllocator());
        }
    }
    { std::ofstream output(scene_path); output << editor::ui::project_files::encode(scene); }
    ASSERT_TRUE(persistence.load(path.string(), error)) << error;
    const auto& migrated = registry->get<commons::camera>(legacy_camera.id)->config.post_processing;
    EXPECT_EQ(migrated.occlusion, mode::ssao);
    EXPECT_FLOAT_EQ(migrated.radius, 1.25f);
    EXPECT_FLOAT_EQ(migrated.strength, 0.4f);
    EXPECT_EQ(registry->get<commons::camera>(configured_camera.id)->config.post_processing.occlusion, mode::off);
    ASSERT_TRUE(persistence.save(path.string(), error)) << error;
    EXPECT_EQ(read_file(scene_path).find("ssao_radius"), std::string::npos);
    remove_project_files(path);
}

TEST(ProjectPersistenceTest, RejectsInvalidCameraPostProcessing) {
    commons::camera camera;
    rapidjson::Document data(rapidjson::kObjectType);
    ASSERT_TRUE(camera.serialize(data, data.GetAllocator()));
    auto& post = data["post_processing"];
    post["occlusion"].SetInt(4);
    EXPECT_FALSE(camera.analyze(data));
    post["occlusion"].SetUint(1);
    post["radius"].SetFloat(0.f);
    EXPECT_FALSE(camera.analyze(data));
    post["radius"].SetFloat(1.f);
    post["strength"].SetFloat(1.5f);
    EXPECT_FALSE(camera.analyze(data));
    EXPECT_EQ(camera.config.post_processing.occlusion, commons::ambient_occlusion_mode::off);
}

TEST(ProjectPersistenceTest, RoundTripsSoundComponents) {
    auto registry = std::make_shared<commons::ecs>();
    auto editor_camera = registry->create(17);
    registry->add<commons::camera>(editor_camera);
    auto entity = registry->create(23);
    registry->add<commons::sound_listener>(entity);
    registry->get<commons::sound_listener>(entity.id)->enabled = false;
    registry->add<commons::sound_player>(entity);
    auto player = registry->get<commons::sound_player>(entity.id);
    player->clip = "audio/ambience.ogg";
    player->volume = 0.6f;
    player->pitch = 1.25f;
    player->radius = 18.f;
    player->looping = true;
    player->play_on_awake = true;
    player->pan_curve[1].left = .35f;
    player->mirror_pan = false;
    const auto pan_curve = player->pan_curve;

    editor::ui::project_persistence_system persistence(registry, editor_camera.id);
    const auto path = temporary_project_path();
    std::string error;
    ASSERT_TRUE(persistence.save(path.string(), error)) << error;
    ASSERT_TRUE(persistence.load(path.string(), error)) << error;

    const auto listener = registry->get<commons::sound_listener>(entity.id);
    player = registry->get<commons::sound_player>(entity.id);
    ASSERT_NE(listener, nullptr);
    ASSERT_NE(player, nullptr);
    EXPECT_FALSE(listener->enabled);
    EXPECT_EQ(player->clip, "audio/ambience.ogg");
    EXPECT_FLOAT_EQ(player->volume, 0.6f);
    EXPECT_FLOAT_EQ(player->pitch, 1.25f);
    EXPECT_FLOAT_EQ(player->radius, 18.f);
    EXPECT_TRUE(player->looping);
    EXPECT_TRUE(player->play_on_awake);
    EXPECT_EQ(player->pan_curve, pan_curve);
    EXPECT_FALSE(player->mirror_pan);
    const auto snapshot_directory = temporary_project_path();
    std::filesystem::create_directory(snapshot_directory);
    const auto snapshot = snapshot_directory / "runtime.bengine";
    ASSERT_TRUE(persistence.save(snapshot.string(), error)) << error;
    EXPECT_EQ(player->clip, "audio/ambience.ogg");
    ASSERT_TRUE(persistence.load(snapshot.string(), error)) << error;
    player = registry->get<commons::sound_player>(entity.id);
    ASSERT_NE(player, nullptr);
    EXPECT_EQ(player->pan_curve, pan_curve);
    EXPECT_FALSE(player->mirror_pan);
    EXPECT_EQ(std::filesystem::path(player->clip), path.parent_path() / "audio/ambience.ogg");
    std::filesystem::remove_all(snapshot_directory);
    remove_project_files(path);
}

}


TEST(ProjectPersistenceTest, RoundTripsCharacterAndColliderSettings) {
    auto registry = std::make_shared<commons::ecs>();
    auto editor_camera = registry->create(17);
    registry->add<commons::camera>(editor_camera);
    auto player = registry->create(106);
    registry->add<commons::physics>(player, false, commons::physics::shapes::forma_capsula);
    auto body = registry->get<commons::physics>(player.id);
    body->set_body_type(commons::physics::body_type::character);
    body->setMass(80);
    body->collision_rotation = {5,15,25};
    body->configure_collision(body->e_forma, {0.7f,0.6f,0.7f}, {0,0.9f,0}, false, true);
    editor::ui::project_persistence_system persistence(registry, editor_camera.id);
    const auto path = temporary_project_path(); std::string error;
    ASSERT_TRUE(persistence.save(path.string(), error)) << error;
    ASSERT_TRUE(persistence.load(path.string(), error)) << error;
    auto restored = registry->get<commons::physics>(106);
    ASSERT_NE(restored, nullptr);
    EXPECT_EQ(restored->type, commons::physics::body_type::character);
    EXPECT_EQ(restored->e_forma, commons::physics::shapes::forma_capsula);
    EXPECT_TRUE(restored->fit_to_model);
    EXPECT_FLOAT_EQ(restored->collision_rotation.y, 15);
    EXPECT_FLOAT_EQ(restored->m_massa, 80);
    EXPECT_FLOAT_EQ(restored->collision_offset.y, 0.9f);
    EXPECT_FLOAT_EQ(restored->collision_size.y, 0.6f);
    EXPECT_FALSE(restored->collision_enabled); EXPECT_TRUE(restored->trigger);
    remove_project_files(path);
    registry->remove(106); registry->remove(17);
}

TEST(ProjectPersistenceTest, LuaPropertyValuesAreSavedPerEntityAndPerScript) {
    const auto path = temporary_project_path();
    struct cleanup { std::filesystem::path path; ~cleanup() { remove_project_files(path); } } guard{path};
    auto registry = std::make_shared<commons::ecs>();
    auto camera = registry->create();
    registry->add<commons::camera>(camera);
    auto first = registry->create(), second = registry->create();
    registry->add<commons::code>(first, "Properties.lua");
    registry->add<commons::code>(second, "Properties.lua");
    auto script = registry->get<commons::code>(first.id);
    script->properties = {{"speed", "number", 12.5}, {"icon", "image", std::string("assets/icon.png")}};
    auto child = std::make_shared<commons::code>("Second.lua");
    child->properties = {{"speed", "number", 42.0}};
    script->scripts.push_back(child);
    registry->get<commons::code>(second.id)->properties = {{"speed", "number", 5.0}};
    editor::ui::project_persistence_system persistence(registry, camera.id);
    std::string error;
    ASSERT_TRUE(persistence.save(path.string(), error)) << error;
    script->properties[0].value = 99.0;
    EXPECT_TRUE(persistence.has_unsaved_changes(path.string()));
    ASSERT_TRUE(persistence.load(path.string(), error)) << error;
    script = registry->get<commons::code>(first.id);
    ASSERT_NE(script, nullptr);
    ASSERT_EQ(script->properties.size(), 2u);
    EXPECT_DOUBLE_EQ(std::get<double>(script->properties[0].value), 12.5);
    EXPECT_EQ(std::get<std::string>(script->properties[1].value), "assets/icon.png");
    EXPECT_EQ(script->asset_root, path.parent_path().string());
    ASSERT_EQ(script->scripts.size(), 1u);
    EXPECT_DOUBLE_EQ(std::get<double>(script->scripts[0]->properties[0].value), 42.0);
    EXPECT_EQ(script->scripts[0]->asset_root, script->asset_root);
    EXPECT_DOUBLE_EQ(std::get<double>(registry->get<commons::code>(second.id)->properties[0].value), 5.0);
    // Play snapshots/exported scenes can live outside the project directory.
    const auto export_folder = path.parent_path() / (path.stem().string() + "-snapshot");
    std::filesystem::create_directory(export_folder);
    struct cleanup_folder { std::filesystem::path path; ~cleanup_folder() {
        std::error_code ec; std::filesystem::remove_all(path, ec);
    } } export_guard{export_folder};
    script->scripts[0]->properties.push_back({"icon", "image", std::string("assets/child.png")});
    const auto snapshot = export_folder / "snapshot.scene";
    ASSERT_TRUE(persistence.save(snapshot.string(), error)) << error;
    ASSERT_TRUE(persistence.load(snapshot.string(), error)) << error;
    script = registry->get<commons::code>(first.id);
    ASSERT_NE(script, nullptr);
    EXPECT_EQ(std::get<std::string>(script->properties[1].value), (path.parent_path() / "assets/icon.png").lexically_normal().string());
    EXPECT_EQ(std::get<std::string>(script->scripts[0]->properties[1].value), (path.parent_path() / "assets/child.png").lexically_normal().string());
}

TEST(ProjectPersistenceTest, RuntimeSnapshotLoadsProjectFunctionsFromTheSourceProject) {
    const auto folder = temporary_project_path().replace_extension();
    const auto source_root = folder / "source";
    const auto snapshot_root = folder / "runtime";
    std::filesystem::create_directories(source_root / "funcs");
    std::filesystem::create_directories(source_root / "scripts");
    std::filesystem::create_directories(snapshot_root);
    struct cleanup {
        std::filesystem::path path;
        ~cleanup() { std::error_code ignored; std::filesystem::remove_all(path, ignored); }
    } remove{folder};

    std::ofstream(source_root / "funcs" / "math.bfunc")
        << "function sum(a, b) return a + b end";
    std::ofstream(source_root / "scripts" / "owner.lua") << "function update() end";
    std::ofstream(source_root / "scripts" / "game_init.lua")
        << "function update() result = sum(1, 1) end";

    auto source_registry = std::make_shared<commons::ecs>();
    auto source_camera = source_registry->create();
    source_registry->add<commons::camera>(source_camera);
    auto entity = source_registry->create();
    source_registry->add<commons::code>(entity, "scripts/owner.lua");
    auto owner = source_registry->get<commons::code>(entity.id);
    owner->scripts.push_back(std::make_shared<commons::code>("scripts/game_init.lua"));
    editor::ui::project_persistence_system source_project(source_registry, source_camera.id);
    const auto manifest = source_root / "project.bengine";
    std::string error;
    ASSERT_TRUE(source_project.save(manifest.string(), error)) << error;
    ASSERT_TRUE(source_project.load(manifest.string(), error)) << error;

    const auto snapshot = snapshot_root / "runtime.bengine";
    ASSERT_TRUE(source_project.save_snapshot(snapshot.string(), error)) << error;
    auto runtime_registry = std::make_shared<commons::ecs>();
    auto runtime_camera = runtime_registry->create();
    runtime_registry->add<commons::camera>(runtime_camera);
    editor::ui::project_persistence_system runtime_project(runtime_registry, runtime_camera.id);
    ASSERT_TRUE(runtime_project.load(snapshot.string(), error)) << error;
    auto runtime_script = runtime_registry->get<commons::code>(entity.id);
    ASSERT_NE(runtime_script, nullptr);
    EXPECT_EQ(runtime_script->asset_root, source_root.string());
    ASSERT_EQ(runtime_script->scripts.size(), 1u);
    EXPECT_EQ(runtime_script->scripts.front()->asset_root, source_root.string());

    commons::script_log::instance().clear();
    commons::code_system scripts;
    scripts.setup(runtime_registry);
    scripts.update(runtime_registry);
    EXPECT_EQ(runtime_script->scripts.front()->estado_lua["result"].get<int>(), 2);
    EXPECT_TRUE(commons::script_log::instance().lines().empty());
    commons::script_log::instance().clear();
}

TEST(ProjectPersistenceTest, InvalidLegacySceneDoesNotMigrateOrChangeRegistry) {
    const auto path = temporary_project_path();
    const std::string original = R"({"format":"bubble-engine-project","version":1,"entities":[{"id":23,"components":{"transform":{"position":"invalid"}}}]})";
    { std::ofstream output(path); output << original; }
    auto registry = std::make_shared<commons::ecs>();
    auto camera = registry->create(17);
    registry->add<commons::camera>(camera);
    editor::ui::project_persistence_system persistence(registry, camera.id);
    std::string error;
    EXPECT_FALSE(persistence.load(path.string(), error));
    EXPECT_EQ(read_file(path), original);
    EXPECT_FALSE(std::filesystem::exists(path.string() + ".migration-backup-0"));
    EXPECT_EQ(registry->live_entities.size(), 1u);
    std::filesystem::remove(path);
}

TEST(ProjectPersistenceTest, FutureEngineCannotOpenProjectOrChangeRegistry) {
    const auto path = temporary_project_path();
    const std::string original = R"({"format":"bubble-engine-project","version":2,"engine_version":"99.0.0","minimum_engine_version":"99.0.0","project_version":"1.0.0","entities":[]})";
    { std::ofstream output(path); output << original; }
    auto registry = std::make_shared<commons::ecs>();
    auto camera = registry->create(17);
    registry->add<commons::camera>(camera);
    editor::ui::project_persistence_system persistence(registry, camera.id);
    std::string error;
    EXPECT_FALSE(persistence.load(path.string(), error));
    EXPECT_EQ(read_file(path), original);
    EXPECT_EQ(registry->live_entities.size(), 1u);
    std::filesystem::remove(path);
}

TEST(ProjectPersistenceTest, PreservesIndependentProjectVersionAcrossSave) {
    const auto path = temporary_project_path();
    auto registry = std::make_shared<commons::ecs>();
    auto camera = registry->create(17);
    registry->add<commons::camera>(camera);
    editor::ui::project_persistence_system persistence(registry, camera.id);
    std::string error;
    ASSERT_TRUE(persistence.save(path.string(), error)) << error;
    auto content = read_file(path);
    rapidjson::Document doc;
    doc.Parse(content.c_str());
    doc["project_version"].SetString("3.4.5", doc.GetAllocator());
    { std::ofstream output(path); output << editor::ui::project_files::encode(doc); }
    ASSERT_TRUE(persistence.load(path.string(), error)) << error;
    ASSERT_TRUE(persistence.save(path.string(), error)) << error;
    content = read_file(path);
    doc.Parse(content.c_str());
    EXPECT_STREQ(doc["project_version"].GetString(), "3.4.5");
    remove_project_files(path);
}

TEST(ProjectPersistenceTest, RuntimeCanLoadLegacyProjectWithoutModifyingItsFiles) {
    const auto path = temporary_project_path();
    const std::string original = R"({"format":"bubble-engine-project","version":1,"entities":[]})";
    { std::ofstream output(path); output << original; }
    auto registry = std::make_shared<commons::ecs>();
    auto camera = registry->create(17);
    registry->add<commons::camera>(camera);
    editor::ui::project_persistence_system persistence(registry, camera.id);
    persistence.set_migration_writes_enabled(false);
    std::string error;
    ASSERT_TRUE(persistence.load(path.string(), error)) << error;
    EXPECT_EQ(read_file(path), original);
    EXPECT_FALSE(std::filesystem::exists(path.string() + ".migration-backup-0"));
    std::filesystem::remove(path);
}

TEST(ProjectPersistenceTest, CubemapCrossPathSurvivesTemporaryRuntimeSnapshot) {
    const auto directory = temporary_project_path();
    std::filesystem::create_directory(directory);
    auto registry = std::make_shared<commons::ecs>();
    auto editor_camera = registry->create(999); registry->add<commons::camera>(editor_camera);
    auto scene_camera = registry->create(100); registry->add<commons::camera>(scene_camera);
    auto camera = registry->get<commons::camera>(scene_camera.id);
    camera->config.use_skybox = true; camera->config.skybox_image = "assets/cross.png";
    editor::ui::project_persistence_system persistence(registry, editor_camera.id);
    std::string error;
    const auto project = directory / "project.bengine";
    ASSERT_TRUE(persistence.save(project.string(), error)) << error;
    ASSERT_TRUE(persistence.load(project.string(), error)) << error;
    std::filesystem::create_directory(directory / "temporary runtime");
    const auto snapshot = directory / "temporary runtime/snapshot.bengine";
    ASSERT_TRUE(persistence.save(snapshot.string(), error)) << error;
    ASSERT_TRUE(persistence.load(snapshot.string(), error)) << error;
    camera = registry->get<commons::camera>(scene_camera.id);
    ASSERT_NE(camera, nullptr);
    EXPECT_EQ(std::filesystem::path(camera->config.skybox_image), (directory / "assets/cross.png").lexically_normal());
    registry->entities.clear();
    std::filesystem::remove_all(directory);
}

#include "runtime_scene_preview.hpp"

TEST(RuntimeScenePreview, MirrorsTransformsAndRestoresWithoutMovingEditorCamera) {
    auto registry = std::make_shared<commons::ecs>();
    const auto object = registry->create();
    const auto editor_entity = registry->create();
    auto transform = registry->get<commons::transform>(object.id);
    auto editor_transform = registry->get<commons::transform>(editor_entity.id);
    transform->set_position({1.f, 2.f, 3.f});
    const auto before = editor::ui::capture_runtime_preview(registry, editor_entity.id);
    transform->set_position({9.f, 8.f, 7.f});
    editor_transform->set_position({5.f, 4.f, 3.f});
    const auto during = editor::ui::capture_runtime_preview(registry, editor_entity.id);
    ASSERT_TRUE(editor::ui::apply_runtime_preview(before, registry, editor_entity.id));
    EXPECT_EQ(transform->get_position(), (bgui::vec3{1.f, 2.f, 3.f}));
    ASSERT_TRUE(editor::ui::apply_runtime_preview(during, registry, editor_entity.id));
    EXPECT_EQ(transform->get_position(), (bgui::vec3{9.f, 8.f, 7.f}));
    EXPECT_EQ(editor_transform->get_position(), (bgui::vec3{5.f, 4.f, 3.f}));
    EXPECT_FALSE(editor::ui::apply_runtime_preview("[{\"id\":0,\"transform\":{\"position\":[]}}]", registry));
    EXPECT_EQ(transform->get_position(), (bgui::vec3{9.f, 8.f, 7.f}));
    registry->remove(object.id);
    EXPECT_TRUE(editor::ui::apply_runtime_preview(during, registry, editor_entity.id));
}

#include "components/hud.hpp"
TEST(ProjectPersistenceTest, RoundTripsHudWithMigratedWorldLabel) {
    auto registry = std::make_shared<commons::ecs>();
    auto editor_camera = registry->create(17);
    registry->add<commons::camera>(editor_camera);
    auto owner = registry->create(106);
    registry->add<commons::hud>(owner);
    auto h = registry->get<commons::hud>(owner.id);
    rapidjson::Document legacy;
    legacy.Parse(R"({"enabled":true,"elements":[
        {"kind":"column","text":"","parent":-1,"visible":true,"width":0,"height":0,"scale":0.35,"position":[0,0,0]},
        {"kind":"button","text":"Continue","parent":0,"visible":true,"width":120,"height":0,"scale":0.35,"position":[0,0,0]},
        {"kind":"text3d","text":"Target","id":"target","parent":-1,"visible":true,"absolute":true,
         "width":160,"height":40,"scale":0.35,"position":[1,2,3],"rotation":[20,30,40],
         "world_scale":[2,3,4],"depth":0.25}
    ]})");
    ASSERT_TRUE(h->analyze(legacy));
    ASSERT_EQ(h->elements.size(), 3u);
    EXPECT_EQ(h->elements[2]->kind, "text");
    EXPECT_FALSE(h->elements[2]->absolute);
    ASSERT_TRUE(h->elements[2]->set_screen_position({45, 60, 0}));
    const auto layout_position = h->elements[2]->position;
    h->elements[2]->font="assets/game.ttf";
    h->elements[2]->shader="assets/pulse.frag";
    h->elements[2]->opacity=.6f;
    auto image=h->add("image","",2); image->image="assets/icon.png";
    image->absolute=true; image->position={5,7,0};
    editor::ui::project_persistence_system persistence(registry, editor_camera.id);
    const auto path = temporary_project_path(); std::string error;
    ASSERT_TRUE(persistence.save(path.string(), error)) << error;
    ASSERT_TRUE(persistence.load(path.string(), error)) << error;
    auto restored = registry->get<commons::hud>(106);
    ASSERT_NE(restored,nullptr);
    ASSERT_EQ(restored->elements.size(),4u);
    EXPECT_EQ(restored->asset_root,path.parent_path().string());
    EXPECT_EQ(restored->elements[2]->font,"assets/game.ttf");
    EXPECT_EQ(restored->elements[2]->shader,"assets/pulse.frag");
    EXPECT_FLOAT_EQ(restored->elements[2]->opacity,.6f);
    EXPECT_EQ(restored->elements[3]->parent,2);
    EXPECT_TRUE(restored->elements[3]->relative);
    EXPECT_EQ(restored->elements[3]->image,"assets/icon.png");
    EXPECT_EQ(restored->elements[1]->text,"Continue");
    EXPECT_EQ(restored->elements[1]->parent,0);
    const auto& label = restored->elements[2];
    EXPECT_EQ(label->kind, "text");
    EXPECT_EQ(label->id, "target");
    EXPECT_EQ(label->text, "Target");
    EXPECT_EQ(label->position, layout_position);
    ASSERT_TRUE(label->legacy_text);
    EXPECT_EQ(label->legacy_text->position, (bgui::vec3{1, 2, 3}));
    EXPECT_EQ(label->legacy_text->rotation, (bgui::vec3{20, 30, 40}));
    EXPECT_EQ(label->legacy_text->scale, (bgui::vec3{2, 3, 4}));
    EXPECT_FLOAT_EQ(label->legacy_text->depth, .25f);
    remove_project_files(path);
}

TEST(ProjectPersistenceTest, ManagesSceneFilesAndSwitchesWithoutLosingProjectSettings) {
    namespace fs = std::filesystem;
    namespace scenes = editor::ui::scene_files;
    const auto folder = temporary_project_path().replace_extension();
    fs::create_directories(folder / "levels");
    struct cleanup_folder {
        fs::path path;
        ~cleanup_folder() { std::error_code ignored; fs::remove_all(path, ignored); }
    } cleanup{folder};
    const auto project = folder / "project.bengine";

    auto registry = std::make_shared<commons::ecs>();
    auto editor_camera = registry->create(1);
    registry->add<commons::camera>(editor_camera);
    registry->create(42);
    editor::ui::project_persistence_system persistence(registry, editor_camera.id);
    const std::array<float, 3> gravity{1.f, -3.f, 0.f};
    persistence.set_global_gravity(gravity);
    std::string error;
    ASSERT_TRUE(persistence.save(project.string(), error)) << error;
    const auto original_scene = persistence.active_scene();
    const auto original_contents = read_file(original_scene);

    scenes::create(folder, "Copia", original_scene);
    EXPECT_EQ(read_file(folder / "Copia.scene"), original_contents);
    EXPECT_THROW(scenes::create(folder, "Copia"), std::runtime_error);
    EXPECT_THROW(scenes::create(folder, "../outside"), std::runtime_error);
    scenes::create(folder / "levels", "Segunda");
    const auto next = folder / "levels" / "Segunda.scene";
    EXPECT_EQ(scenes::list(folder, false).size(), 2U);
    EXPECT_EQ(scenes::list(folder, true).size(), 3U);
    EXPECT_THROW(scenes::check_deletion(folder, original_scene, original_scene), std::runtime_error);
    EXPECT_THROW(scenes::check_deletion(folder, original_scene, next), std::runtime_error);

    const auto broken = folder / "broken.scene";
    std::ofstream(broken) << "{";
    const auto manifest_before = read_file(project);
    EXPECT_FALSE(persistence.switch_scene(project.string(), broken, error));
    EXPECT_EQ(read_file(project), manifest_before);
    EXPECT_EQ(persistence.active_scene(), original_scene);
    EXPECT_TRUE(registry->is_alive(42));

    registry->create(51);
    EXPECT_FALSE(persistence.switch_scene(project.string(), next, error));
    EXPECT_TRUE(registry->is_alive(51));
    EXPECT_EQ(read_file(project), manifest_before);
    ASSERT_TRUE(persistence.save(project.string(), error)) << error;
    const auto saved_original = read_file(original_scene);

    ASSERT_TRUE(persistence.save_snapshot((folder / "levels" / "preview.bengine").string(), error)) << error;
    EXPECT_EQ(persistence.active_scene(), original_scene);

    // A blocked project write must leave the current ECS and manifest intact.
    const auto blocked = editor::ui::project_files::temporary_path(project);
    fs::create_directory(blocked);
    const auto saved_manifest = read_file(project);
    EXPECT_FALSE(persistence.switch_scene(project.string(), next, error));
    EXPECT_EQ(read_file(project), saved_manifest);
    EXPECT_TRUE(registry->is_alive(51));
    fs::remove(blocked);

    std::ofstream(folder / ".bengine-main-scene") << original_scene.filename().string();
    ASSERT_TRUE(persistence.switch_scene(project.string(), next, error)) << error;
    EXPECT_FALSE(registry->is_alive(42));
    EXPECT_FALSE(registry->is_alive(51));
    EXPECT_EQ(persistence.active_scene(), next);
    EXPECT_EQ(persistence.global_gravity(), gravity);
    EXPECT_FALSE(persistence.has_unsaved_changes(project.string()));
    EXPECT_EQ(scene_file_for_project(project), next);
    EXPECT_NO_THROW(scenes::check_deletion(folder, original_scene, next));

    registry->create(72);
    ASSERT_TRUE(persistence.save(project.string(), error)) << error;
    EXPECT_EQ(read_file(original_scene), saved_original);
    EXPECT_EQ(scene_file_for_project(project), next);
    ASSERT_TRUE(persistence.load(project.string(), error)) << error;
    EXPECT_TRUE(registry->is_alive(72));
}

TEST(ProjectCreationTest, SurvivalTemplateCreatesPortableProceduralWorld) {
    const auto unique = temporary_project_path();
    const auto folder = unique.parent_path() / unique.stem();
    const auto moved = folder.string() + "-moved";
    struct cleanup {
        std::filesystem::path original, moved;
        ~cleanup() { std::error_code ec; std::filesystem::remove_all(original, ec); std::filesystem::remove_all(moved, ec); }
    } cleanup{folder, moved};
    std::string error;
    ASSERT_TRUE(editor::ui::create_project_files(folder, error,
        editor::ui::project_template::survival)) << error;
    EXPECT_TRUE(std::filesystem::is_regular_file(folder / "scripts/survival_controller.lua"));
    EXPECT_TRUE(std::filesystem::is_regular_file(folder / "scripts/survival_terrain.lua"));
    EXPECT_TRUE(std::filesystem::is_regular_file(folder / "assets/models/procedural-terrain.bmodel"));
    EXPECT_FALSE(std::filesystem::exists(folder / "assets/models/survival-block.bmodel"));
    std::filesystem::rename(folder, moved);
    auto registry = std::make_shared<commons::ecs>();
    auto entity = registry->create();
    registry->add<commons::camera>(entity);
    editor::ui::project_persistence_system persistence(registry, entity.id);
    ASSERT_TRUE(persistence.load(editor::ui::project_file_path(moved).string(), error)) << error;
    int models = 0, cameras = 0, suns = 0, players = 0, terrains = 0, terrain_colliders = 0;
    registry->cada<commons::renderer>([&](std::uint32_t id) {
        ++models;
        EXPECT_EQ(registry->entity_names[id], "Procedural Terrain");
    });
    registry->cada<commons::camera>([&](std::uint32_t id) {
        if (id != entity.id) ++cameras;
    });
    registry->cada<commons::directional_light>([&](std::uint32_t id) { ++suns; });
    registry->cada<commons::physics>([&](std::uint32_t id) {
        if (registry->entity_names[id] == "Survivor") ++players;
        if (registry->entity_names[id] == "Procedural Terrain") {
            ++terrain_colliders;
            const auto body = registry->get<commons::physics>(id);
            EXPECT_EQ(body->type, commons::physics::body_type::static_body);
            EXPECT_EQ(body->e_forma, commons::physics::shapes::mesh_shape);
            EXPECT_EQ(body->model_collider, commons::physics::model_collider_type::concave);
        }
    });
    registry->cada<commons::terrain>([&](std::uint32_t id) {
        ++terrains;
        EXPECT_TRUE(registry->get<commons::terrain>(id)->streaming_enabled);
    });
    EXPECT_EQ(models, 1);
    EXPECT_EQ(cameras, 1);
    EXPECT_EQ(suns, 1);
    EXPECT_EQ(players, 1);
    EXPECT_EQ(terrains, 1);
    EXPECT_EQ(terrain_colliders, 1);
}

TEST(ProjectCreationTest, FppCourseHasPortableGeometryLightingAndPhysics) {
    for (auto type : {editor::ui::project_template::empty, editor::ui::project_template::fpp}) {
        const auto unique = temporary_project_path();
        const auto folder = unique.parent_path() / unique.stem();
        const auto moved = folder.string() + "-moved";
        struct cleanup {
            std::filesystem::path original, moved;
            ~cleanup() { std::error_code ec; std::filesystem::remove_all(original, ec); std::filesystem::remove_all(moved, ec); }
        } cleanup{folder, moved};
        std::string error;
        ASSERT_TRUE(editor::ui::create_project_files(folder, error, type)) << error;
        std::filesystem::rename(folder, moved);
        auto registry = std::make_shared<commons::ecs>();
        auto entity = registry->create(); registry->add<commons::camera>(entity);
        editor::ui::project_persistence_system persistence(registry, entity.id);
        ASSERT_TRUE(persistence.load(editor::ui::project_file_path(moved).string(), error)) << error;
        const auto editor_camera = registry->get<commons::camera>(entity.id);
        EXPECT_EQ(editor_camera->config.atmosphere_zenith, (bgui::vec3{.16f,.16f,.16f}));
        int models = 0, obstacles = 0, gameplay_cameras = 0, suns = 0;
        registry->cada<commons::renderer>([&](std::uint32_t id) {
            ++models;
            const auto model = registry->get<commons::renderer>(id)->m_modelo;
            ASSERT_NE(model, nullptr);
            EXPECT_FALSE(model->meshes.empty());
            EXPECT_EQ(std::filesystem::path(model->get_source_path()).parent_path(),
                std::filesystem::path(moved) / "assets" / "models");
            if (registry->entity_names[id].starts_with("Slalom wall")) {
                ++obstacles;
                EXPECT_NE(registry->get<commons::physics>(id), nullptr);
            }
        });
        registry->cada<commons::camera>([&](std::uint32_t id) {
            if (id == entity.id) return;
            ++gameplay_cameras;
            const auto& config = registry->get<commons::camera>(id)->config;
            EXPECT_TRUE(config.fog_enabled);
            EXPECT_EQ(config.post_processing.occlusion, commons::ambient_occlusion_mode::ssao);
        });
        registry->cada<commons::directional_light>([&](std::uint32_t id) {
            ++suns;
            EXPECT_TRUE(registry->get<commons::directional_light>(id)->shadows);
        });
        if (type == editor::ui::project_template::fpp) {
            EXPECT_GE(models, 15);
            EXPECT_EQ(obstacles, 5);
            EXPECT_EQ(gameplay_cameras, 1);
            EXPECT_EQ(suns, 1);
        } else {
            EXPECT_EQ(models, 0);
            EXPECT_EQ(gameplay_cameras, 0);
            EXPECT_EQ(suns, 0);
        }
    }
}

TEST(PrefabPersistence, ExportsOnlySubtreeAndInstantiatesWithUndo) {
    auto registry = std::make_shared<commons::ecs>();
    auto camera = registry->create(); registry->add<commons::camera>(camera);
    auto root = registry->create(); auto child = registry->create(); auto unrelated = registry->create();
    registry->get<commons::transform>(child.id)->set_parent(root.id, false);
    auto context = std::make_shared<editor::ui::editor_context>(registry);
    context->editor_camera_entity = camera.id;
    context->project_root = std::filesystem::temp_directory_path();
    context->entity_names[root.id] = "Prefab";
    auto path = temporary_project_path(); path.replace_extension(".bobject");
    editor::ui::project_persistence_system persistence(registry, camera.id, &context->entity_names);
    std::string error;
    ASSERT_TRUE(persistence.save_prefab(path.string(), root.id, error)) << error;
    rapidjson::Document data; data.Parse(read_file(path).c_str());
    ASSERT_EQ(data["entities"].Size(), 2u);
    EXPECT_EQ(data["prefab_root"].GetUint(), root.id);
    ASSERT_TRUE(editor::ui::instantiate_prefab(context, path, error)) << error;
    ASSERT_TRUE(context->selected_entity);
    EXPECT_NE(*context->selected_entity, root.id);
    EXPECT_EQ(registry->live_entities.size(), 6u);
    EXPECT_EQ(context->prefab_instances.at(*context->selected_entity), std::filesystem::absolute(path).lexically_normal());
    ASSERT_TRUE(persistence.save_prefab(path.string(), root.id, error)) << error;
    ASSERT_FALSE(context->undo_stack.empty());
    context->undo_stack.back().undo();
    EXPECT_EQ(registry->live_entities.size(), 4u);
    context->undo_stack.back().redo();
    EXPECT_EQ(registry->live_entities.size(), 6u);
    data["prefab_root"].SetUint(child.id);
    editor::ui::project_files::stage({path, editor::ui::project_files::encode(data)});
    editor::ui::project_files::replace(path);
    EXPECT_FALSE(editor::ui::instantiate_prefab(context, path, error));
    EXPECT_EQ(registry->live_entities.size(), 6u);
    std::filesystem::remove(path);
}

TEST(ProjectPersistenceSceneSwitch, AutosaveKeepsExternalEditsAndTheLiveSceneOnConflict) {
    const auto unique = temporary_project_path();
    const auto folder = unique.parent_path() / unique.stem();
    std::filesystem::create_directory(folder);
    struct cleanup {
        std::filesystem::path path;
        ~cleanup() { std::error_code ignored; std::filesystem::remove_all(path, ignored); }
    } cleanup{folder};
    auto registry = std::make_shared<commons::ecs>();
    auto editor_camera = registry->create();
    registry->add<commons::camera>(editor_camera);
    editor::ui::project_persistence_system persistence(registry, editor_camera.id);
    const auto project = (folder / "project.bengine").string();
    std::string error;
    ASSERT_TRUE(persistence.save(project, error)) << error;
    const auto scene = persistence.active_scene();
    registry->create(42);
    std::ofstream(scene, std::ios::app) << "\n ";
    const auto external = read_file(scene);
    EXPECT_FALSE(persistence.save_before_scene_switch(project, error));
    EXPECT_FALSE(error.empty());
    EXPECT_EQ(read_file(scene), external);
    EXPECT_TRUE(registry->is_alive(42));
}
