#include <gtest/gtest.h>
#include "script_tools.hpp"
#include "components/physics.hpp"
#include "components/camera.hpp"
#include "components/transform.hpp"
#include "systems/code_system.hpp"
#include "project_persistence_system.hpp"
#include "debugging/script_log.hpp"
#include <chrono>
#include <cmath>
#include <limits>

namespace {
class EditorScriptTest : public testing::Test {
protected:
    std::filesystem::path folder = std::filesystem::temp_directory_path() /
        ("bengine-scripts-" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
    std::shared_ptr<editor::ui::editor_context> context =
        std::make_shared<editor::ui::editor_context>(std::make_shared<commons::ecs>());
    void SetUp() override {
        std::filesystem::create_directory(folder);
        context->project_root = folder;
    }
    void TearDown() override {
        std::error_code ignored;
        std::filesystem::remove_all(folder, ignored);
    }
};
}

TEST_F(EditorScriptTest, CreatesTemplateWithoutOverwritingOrEscapingFolder) {
    std::filesystem::path path;
    std::string error;
    ASSERT_TRUE(editor::ui::create_lua_script(folder, "Movement", path, error)) << error;
    EXPECT_EQ(path, folder / "Movement.lua");
    std::ifstream input(path);
    const std::string original{std::istreambuf_iterator<char>(input), {}};
    EXPECT_NE(original.find("function onCreate()"), std::string::npos);
    EXPECT_NE(original.find("function onUpdate()"), std::string::npos);
    EXPECT_FALSE(editor::ui::create_lua_script(folder, "Movement.lua", path, error));
    EXPECT_FALSE(editor::ui::create_lua_script(folder, "../escape", path, error));
    EXPECT_FALSE(editor::ui::create_lua_script(folder, "file.cpp", path, error));
    std::ifstream preserved(folder / "Movement.lua");
    EXPECT_EQ(std::string(std::istreambuf_iterator<char>(preserved), {}), original);
}

TEST_F(EditorScriptTest, OffersBlankAndGeneralFppTemplatesWithMatchingPresets) {
    ASSERT_EQ(editor::ui::lua_script_templates.size(), 2u);
    EXPECT_EQ(editor::ui::script_template(editor::ui::lua_script_preset::blank).name, "Arquivo em branco");
    const auto& fpp = editor::ui::script_template(editor::ui::lua_script_preset::fpp_controller);
    EXPECT_EQ(fpp.name, "Controle FPP (jogador e câmera)");
    EXPECT_NE(fpp.source.find("properties.player"), std::string_view::npos);
    const auto blank = editor::ui::script_template(editor::ui::lua_script_preset::blank).source;
    EXPECT_EQ(blank.find("properties.player"), std::string_view::npos);
    EXPECT_NE(blank.find("function onCreate()"), std::string_view::npos);
    EXPECT_NE(blank.find("function onCollide(other)"), std::string_view::npos);
    EXPECT_NE(blank.find("function onUpdate()"), std::string_view::npos);
}

TEST_F(EditorScriptTest, FppControllerUsesSelectedCameraYawAndMovesTheSelectedPlayer) {
    std::filesystem::path path;
    std::string error;
    ASSERT_TRUE(editor::ui::create_lua_script(folder, "Fpp", path, error,
        editor::ui::lua_script_preset::fpp_controller)) << error;

    const auto registry = context->registry;
    auto host = registry->create();
    auto player = registry->create();
    auto camera = registry->create();
    registry->add<commons::camera>(camera);
    registry->add<commons::physics>(player);
    const auto player_pose = registry->get<commons::transform>(player.id);
    const auto camera_pose = registry->get<commons::transform>(camera.id);
    player_pose->set_rotation({0.f, 35.f, 0.f});
    camera_pose->set_position({0.f, 1.5f, 0.f});
    ASSERT_TRUE(camera_pose->set_parent(player.id, false));
    const auto body = registry->get<commons::physics>(player.id);
    body->setVelocidade({0.f, -3.f, 0.f});
    ASSERT_TRUE(editor::ui::attach_lua_script(context, host.id, path, error)) << error;
    const auto script = registry->get<commons::code>(host.id);
    ASSERT_TRUE(script->set_property("player", player.id));
    ASSERT_TRUE(script->set_property("camera", camera.id));

    rapidjson::Document document;
    document.SetObject();
    ASSERT_TRUE(script->serialize(document, document.GetAllocator()));
    commons::code restored;
    ASSERT_TRUE(restored.analyze(document));
    EXPECT_EQ(restored.properties, script->properties);

    const auto run = [&](float mouse_x, float mouse_y) {
        sol::table input = script->estado_lua["Input"];
        input.set_function("GetAxis", [](const std::string& axis) {
            return axis == "Vertical" ? 1.f : 0.f;
        });
        input.set_function("GetMouseDelta", [mouse_x, mouse_y] {
            return std::tuple<float, float>{mouse_x, mouse_y};
        });
        script->estado_lua["Time"]["deltaTime"] = .1f;
        const auto moved = sol::protected_function(script->f_update)();
        ASSERT_TRUE(moved.valid()) << moved.get<sol::error>().what();
    };

    script->setup();
    run(250.f, -1000.f);
    EXPECT_FLOAT_EQ(camera_pose->get_rotation().y, 30.f);
    EXPECT_FLOAT_EQ(camera_pose->get_rotation().x, 89.f);
    EXPECT_FLOAT_EQ(player_pose->get_rotation().y, 35.f);
    const auto view = registry->get<commons::camera>(camera.id);
    view->getViewMatrix();
    const auto horizontal = std::hypot(view->forward.x, view->forward.z);
    EXPECT_NEAR(body->getVelocidade().x, view->forward.x / horizontal * 5.f, .0001f);
    EXPECT_NEAR(body->getVelocidade().z, view->forward.z / horizontal * 5.f, .0001f);
    EXPECT_FLOAT_EQ(body->getVelocidade().y, -3.f);

    registry->remove<commons::physics>(player.id);
    ASSERT_TRUE(camera_pose->set_parent(0, false));
    const auto offset = camera_pose->get_world_position() - player_pose->get_world_position();
    script->setup();
    run(0.f, 0.f);
    EXPECT_NEAR(player_pose->get_world_position().length(), .5f, .0001f);
    EXPECT_EQ(camera_pose->get_world_position() - player_pose->get_world_position(), offset);
    registry->remove(camera.id);
    const auto before = player_pose->get_position();
    run(0.f, 0.f);
    EXPECT_EQ(player_pose->get_position(), before);
}

TEST_F(EditorScriptTest, InspectorEntityPropertiesReachLuaAfterRuntimeSnapshotLoad) {
    const auto path = folder / "SelectedEntities.lua";
    std::ofstream(path) << R"(--@property {"name":"player","type":"entity","default":null}
--@property {"name":"camera","type":"entity","default":null}
--@property {"name":"move_speed","type":"number","default":5}
function setup()
    assert(GameObject.Find(properties.player).id == properties.player)
    assert(GameObject.Find(properties.camera).id == properties.camera)
end
)";
    auto editor_camera = context->registry->create();
    context->registry->add<commons::camera>(editor_camera);
    auto owner = context->registry->create();
    auto player = context->registry->create();
    auto camera = context->registry->create();
    context->registry->add<commons::camera>(camera);
    context->registry->add<commons::code>(owner, path.string());
    const auto selected = context->registry->get<commons::code>(owner.id);
    std::string error;
    ASSERT_TRUE(selected->load_properties(error)) << error;
    ASSERT_TRUE(selected->set_property("player", player.id));
    ASSERT_TRUE(selected->set_property("camera", camera.id));
    ASSERT_TRUE(selected->set_property("move_speed", 7.5));

    const auto snapshot = folder / "runtime.scene";
    editor::ui::project_persistence_system editor_persistence(context->registry, editor_camera.id);
    ASSERT_TRUE(editor_persistence.save_snapshot(snapshot.string(), error)) << error;
    auto runtime_registry = std::make_shared<commons::ecs>();
    auto runtime_editor_camera = runtime_registry->create(editor_camera.id);
    runtime_registry->add<commons::camera>(runtime_editor_camera);
    editor::ui::project_persistence_system runtime_persistence(runtime_registry, runtime_editor_camera.id);
    ASSERT_TRUE(runtime_persistence.load(snapshot.string(), error)) << error;
    commons::code_system scripts;
    scripts.setup(runtime_registry);

    const auto runtime_script = runtime_registry->get<commons::code>(owner.id);
    ASSERT_NE(runtime_script, nullptr);
    const sol::table properties = runtime_script->estado_lua["properties"];
    EXPECT_EQ(properties["player"].get<std::uint32_t>(), player.id);
    EXPECT_EQ(properties["camera"].get<std::uint32_t>(), camera.id);
    EXPECT_DOUBLE_EQ(properties["move_speed"].get<double>(), 7.5);
}

TEST_F(EditorScriptTest, AttachIsRelativeUndoableAndDoesNotExecuteUserCode) {
    const auto path = folder / "Movement.lua";
    std::ofstream(path) << "error('must not run while editing')\nfunction update() end\n";
    auto entity = context->registry->create();
    std::string error;
    ASSERT_TRUE(editor::ui::attach_lua_script(context, entity.id, path, error)) << error;
    auto component = context->registry->get<commons::code>(entity.id);
    ASSERT_NE(component, nullptr);
    EXPECT_EQ(component->file, "Movement.lua");
    EXPECT_EQ(component->arquivoCompleto, path.string());
    ASSERT_TRUE(context->undo());
    EXPECT_FALSE(context->registry->has<commons::code>(entity.id));
    ASSERT_TRUE(context->redo());
    EXPECT_EQ(context->registry->get<commons::code>(entity.id), component);
    EXPECT_TRUE(context->registry->validate_invariants());
}

TEST_F(EditorScriptTest, CreatesProjectFunctionFilesInFuncsFolder) {
    std::filesystem::path created;
    std::string error;
    ASSERT_TRUE(editor::ui::create_project_function_file(folder, "Fade", created, error)) << error;
    EXPECT_EQ(created, folder / "funcs" / "Fade.bfunc");
    std::ifstream input(created);
    EXPECT_NE(std::string(std::istreambuf_iterator<char>(input), {}).find("Project-wide Lua functions"),
        std::string::npos);
    EXPECT_FALSE(editor::ui::create_project_function_file(folder, "../outside", created, error));
    EXPECT_NE(error.find("file name"), std::string::npos);
    EXPECT_FALSE(editor::ui::create_project_function_file(folder, "Invalid.lua", created, error));
    EXPECT_NE(error.find(".bfunc"), std::string::npos);
    EXPECT_FALSE(editor::ui::create_project_function_file(folder, "Fade.bfunc", created, error));
    EXPECT_NE(error.find("already exists"), std::string::npos);
}

TEST_F(EditorScriptTest, InvalidOrLockedDropPreservesExistingScriptAndHistory) {
    auto entity = context->registry->create();
    const auto valid = folder / "valid.lua";
    const auto invalid = folder / "invalid.lua";
    std::ofstream(valid) << "function update() end";
    std::ofstream(invalid) << "function !!!!";
    std::string error;
    ASSERT_TRUE(editor::ui::attach_lua_script(context, entity.id, valid, error));
    auto previous = context->registry->get<commons::code>(entity.id);
    EXPECT_FALSE(editor::ui::attach_lua_script(context, entity.id, invalid, error));
    EXPECT_FALSE(error.empty());
    context->locked_entities.insert(entity.id);
    EXPECT_FALSE(editor::ui::attach_lua_script(context, entity.id, valid, error));
    EXPECT_EQ(context->registry->get<commons::code>(entity.id), previous);
    EXPECT_EQ(context->undo_stack.size(), 1u);
}

TEST_F(EditorScriptTest, AttachingSecondScriptPreservesFirstAndUndoRestoresList) {
    auto entity = context->registry->create();
    std::ofstream(folder / "first.lua") << "function update() end";
    std::ofstream(folder / "second.lua") << "function update() end";
    std::string error;
    ASSERT_TRUE(editor::ui::attach_lua_script(context, entity.id, "first.lua", error));
    ASSERT_TRUE(editor::ui::attach_lua_script(context, entity.id, "second.lua", error));
    EXPECT_EQ(context->registry->get<commons::code>(entity.id)->file, "first.lua");
}

TEST_F(EditorScriptTest, ExplicitPropertiesAreReadWithoutExecutingLuaAndArePerEntity) {
    const auto path = folder / "Properties.lua";
    std::ofstream(path) << R"(--@property {"name":"speed","type":"number","default":5}
--@property {"name":"enabled","type":"boolean","default":true}
--@property {"name":"title","type":"text","default":"Player"}
--@property {"name":"tint","type":"color","default":[1,0.5,0,1]}
--@property {"name":"icon","type":"image","default":"assets/icon.png"}
error('must not run in the editor')
)";
    const auto a = context->registry->create(), b = context->registry->create();
    std::string error;
    ASSERT_TRUE(editor::ui::attach_lua_script(context, a.id, path, error)) << error;
    ASSERT_TRUE(editor::ui::attach_lua_script(context, b.id, path, error)) << error;
    const auto first = context->registry->get<commons::code>(a.id);
    const auto second = context->registry->get<commons::code>(b.id);
    ASSERT_EQ(first->properties.size(), 5u);
    EXPECT_TRUE(first->set_property("speed", 12.5));
    EXPECT_DOUBLE_EQ(std::get<double>(second->properties[0].value), 5);
    EXPECT_FALSE(first->set_property("speed", std::string("wrong type")));
    EXPECT_FALSE(first->set_property("speed", std::numeric_limits<double>::infinity()));
    EXPECT_FALSE(first->set_property("tint", std::array<float, 4>{1, 2, 0, 1}));
    EXPECT_TRUE(first->load_properties(error));
    EXPECT_DOUBLE_EQ(std::get<double>(first->properties[0].value), 12.5);
}

TEST_F(EditorScriptTest, PropertyErrorsPreserveExistingValuesAndRejectAttachment) {
    const auto path = folder / "Bad.lua";
    auto entity = context->registry->create();
    for (const auto* metadata : {
        R"({"name":"speed","type":"number","default":"wrong"})",
        R"({"name":"player","type":"entity","default":-1})",
        R"({"name":"tint","type":"color","default":[2,0,0,1]})",
        R"({"name":"bad name","type":"text","default":""})",
        R"({"name":"x","type":"unknown","default":0})", "{}", "not json"}) {
        std::ofstream(path) << "--@property " << metadata << '\n';
        std::string error;
        EXPECT_FALSE(editor::ui::attach_lua_script(context, entity.id, path, error));
        EXPECT_NE(error.find(":1"), std::string::npos) << error;
        EXPECT_FALSE(context->registry->has<commons::code>(entity.id));
    }
    std::ofstream(path) << "--@property {\"name\":\"x\",\"type\":\"number\",\"default\":1}\n";
    commons::code script(path.string());
    std::string error;
    ASSERT_TRUE(script.load_properties(error));
    const auto before = script.properties;
    std::ofstream(path, std::ios::app) << "--@property {\"name\":\"x\",\"type\":\"number\",\"default\":2}\n";
    EXPECT_FALSE(script.load_properties(error));
    EXPECT_EQ(script.properties, before);
}

TEST_F(EditorScriptTest, PropertiesRoundTripForEveryScriptAndReachLuaBeforeTopLevelAndSetup) {
    const auto path = folder / "Runtime.lua";
    std::ofstream(path) << R"(--@property {"name":"speed","type":"number","default":5}
--@property {"name":"enabled","type":"boolean","default":true}
--@property {"name":"title","type":"text","default":"Player"}
--@property {"name":"tint","type":"color","default":[1,0.5,0,1]}
--@property {"name":"icon","type":"image","default":"assets/icon.png"}
top_level = properties.speed
function setup()
    observed = properties.speed
    assert(properties.enabled and properties.title == "Player")
    assert(type(properties.tint) == "userdata")
    assert(properties.tint.r == 1 and properties.tint.g == 0.5 and properties.tint.a == 1)
end
function update() observed = observed + properties.speed end
)";
    commons::code original(path.string());
    std::string error;
    ASSERT_TRUE(original.load_properties(error));
    ASSERT_TRUE(original.set_property("speed", 12.5));
    auto child = std::make_shared<commons::code>(path.string());
    ASSERT_TRUE(child->load_properties(error));
    ASSERT_TRUE(child->set_property("speed", 42.0));
    original.scripts.push_back(child);
    rapidjson::Document document;
    document.SetObject();
    ASSERT_TRUE(original.serialize(document, document.GetAllocator()));
    commons::code restored;
    ASSERT_TRUE(restored.analyze(document));
    EXPECT_EQ(restored.properties, original.properties);
    ASSERT_EQ(restored.scripts.size(), 1u);
    EXPECT_EQ(restored.scripts[0]->properties, child->properties);
    restored.asset_root = folder.string();
    restored.setup();
    EXPECT_DOUBLE_EQ(restored.estado_lua["top_level"].get<double>(), 12.5);
    EXPECT_DOUBLE_EQ(restored.estado_lua["observed"].get<double>(), 12.5);
    const sol::table properties = restored.estado_lua["properties"];
    EXPECT_EQ(properties["icon"].get<std::string>(), (folder / "assets/icon.png").lexically_normal().string());
    restored.update();
    EXPECT_DOUBLE_EQ(restored.estado_lua["observed"].get<double>(), 25);
    restored.scripts[0]->setup();
    EXPECT_DOUBLE_EQ(restored.scripts[0]->estado_lua["observed"].get<double>(), 42);
    // Invalid persisted values must not partially replace an existing component.
    document["script_properties"][0][0]["value"].SetBool(false);
    EXPECT_FALSE(restored.analyze(document));
    EXPECT_EQ(restored.properties, original.properties);
    EXPECT_EQ(restored.scripts[0]->properties, child->properties);
}

TEST_F(EditorScriptTest, LegacyScenesStillLoadAndChangedDeclarationTypesUseNewDefaults) {
    rapidjson::Document legacy;
    legacy.Parse(R"({"directory":"Old.lua","scripts":["Second.lua"]})");
    commons::code script;
    ASSERT_TRUE(script.analyze(legacy));
    EXPECT_TRUE(script.properties.empty());
    ASSERT_EQ(script.scripts.size(), 1u);
    const auto path = folder / "Changed.lua";
    script.arquivoCompleto = path.string();
    script.properties = {{"x", "number", 42.0}, {"removed", "text", std::string("old")}};
    std::ofstream(path) << "--@property {\"name\":\"x\",\"type\":\"text\",\"default\":\"new\"}\n";
    std::string error;
    ASSERT_TRUE(script.load_properties(error));
    ASSERT_EQ(script.properties.size(), 1u);
    EXPECT_EQ(std::get<std::string>(script.properties[0].value), "new");
}

TEST_F(EditorScriptTest, InvalidPropertyMetadataDisablesOnlyTheAffectedRuntimeScript) {
    const auto path = folder / "BadMetadata.lua";
    std::ofstream(path) << "--@property invalid json\nfunction setup() error('must not execute') end\n";
    auto entity = context->registry->create();
    context->registry->add<commons::code>(entity, path.string());
    auto& log = commons::script_log::instance();
    log.clear();
    commons::code_system system;
    EXPECT_NO_THROW(system.setup(context->registry));
    ASSERT_FALSE(log.lines().empty());
    EXPECT_NE(log.lines().back().find("Invalid Lua property"), std::string::npos);
    EXPECT_NO_THROW(system.update(context->registry));
    EXPECT_EQ(log.lines().size(), 1u);
    log.clear();
}

TEST_F(EditorScriptTest, RemovesIndividualScriptsWithUndoAndPreservesOtherAssociations) {
    std::filesystem::path first, second;
    std::string error;
    ASSERT_TRUE(editor::ui::create_lua_script(folder,"First",first,error));
    ASSERT_TRUE(editor::ui::create_lua_script(folder,"Second",second,error));
    const auto entity=context->registry->create();
    ASSERT_TRUE(editor::ui::attach_lua_script(context,entity.id,first,error));
    ASSERT_TRUE(editor::ui::attach_lua_script(context,entity.id,second,error));
    auto original=context->registry->get<commons::code>(entity.id);
    ASSERT_EQ(original->scripts.size(),1u);
    ASSERT_TRUE(editor::ui::remove_lua_script(context,entity.id,0,error));
    EXPECT_EQ(context->registry->get<commons::code>(entity.id)->file,"Second.lua");
    EXPECT_TRUE(context->undo()); EXPECT_EQ(context->registry->get<commons::code>(entity.id),original);
    ASSERT_TRUE(editor::ui::remove_lua_script(context,entity.id,1,error));
    EXPECT_TRUE(original->scripts.empty()); EXPECT_TRUE(context->undo()); EXPECT_EQ(original->scripts.size(),1u);
    context->locked_entities.insert(entity.id);
    EXPECT_FALSE(editor::ui::remove_lua_script(context,entity.id,0,error));
    context->locked_entities.clear(); context->is_playing=true;
    EXPECT_FALSE(editor::ui::remove_lua_script(context,entity.id,0,error));
    context->is_playing=false;
    EXPECT_FALSE(editor::ui::remove_lua_script(context,entity.id,99,error));
    ASSERT_TRUE(editor::ui::remove_lua_script(context,entity.id,1,error));
    ASSERT_TRUE(editor::ui::remove_lua_script(context,entity.id,0,error));
    context->registry->remove(entity.id);
    const auto replacement=context->registry->create(entity.id);
    EXPECT_TRUE(context->undo());
    EXPECT_FALSE(context->registry->has<commons::code>(replacement.id));
    EXPECT_TRUE(std::filesystem::exists(first)); EXPECT_TRUE(std::filesystem::exists(second));
}
