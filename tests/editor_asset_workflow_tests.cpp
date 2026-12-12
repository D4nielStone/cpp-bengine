#include <glad.h>
#define GLFW_INCLUDE_NONE
#include <gtest/gtest.h>
#include "files_view.hpp"
#include "command_search.hpp"
#include "scene_asset_drop.hpp"
#include "scene_asset_paths.hpp"
#include "asset_drop_overlay.hpp"
#include "entities_view.hpp"
#include "entity_picking_system.hpp"
#include "undo_redo_shortcuts_system.hpp"
#include "project_catalog.hpp"
#include "project_context_menu.hpp"
#include "entity_clipboard.hpp"
#include "primitive_entities.hpp"
#include "prefab_drag_preview.hpp"

namespace {
template<class T, class Predicate>
T* find(bgui::element& element, Predicate predicate) {
    if (auto* value = dynamic_cast<T*>(&element); value && predicate(*value)) return value;
    if (auto* layout = element.as_layout())
        for (auto& [layer, children] : layout->get_elements())
            for (auto& child : children)
                if (auto* value = find<T>(*child, predicate)) return value;
    return nullptr;
}
class EditorAssetWorkflowTest : public testing::Test {
protected:
    bgui::scoped_interface ui_scope;
    std::filesystem::path folder = std::filesystem::weakly_canonical(std::filesystem::temp_directory_path()) /
        ("bengine-workflow-" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
    void SetUp() override {
        std::filesystem::create_directory(folder);
        auto& io = bgui::get_context();
        io.m_input_map.clear(); io.m_char_buffer.clear();
        io.m_size = {1000, 700};
        editor::ui::asset_drag_active = false;
    }
    void TearDown() override {
        editor::ui::asset_drag_active = false;
        std::error_code ignored;
        std::filesystem::remove_all(folder, ignored);
    }
};
}

TEST_F(EditorAssetWorkflowTest, CreatesScriptAndUpdatesDirtyAndSaveThroughTheUiLoop) {
    auto& dock = bgui::get_layout().add<bgui::dock>();
    editor::ui::files_view files(folder);
    files.build(dock);
    EXPECT_EQ(find<bgui::button>(dock, [](auto& value) {
        return value.has_class("new-script-button");
    }), nullptr);
    auto* actions = find<editor::ui::context_action_surface>(dock, [](auto&) { return true; });
    ASSERT_NE(actions, nullptr);
    actions->open_context();
    bgui::on_update();
    bgui::on_update();
    auto* create = find<bgui::button>(bgui::get_layout(), [](auto& value) {
        return value.get_label().get_buffer() == "Novo script Lua...";
    });
    ASSERT_NE(create, nullptr);
    create->on_released();
    bgui::on_update();
    bgui::on_update();
    auto* name = find<bgui::inputbox>(bgui::get_layout(), [](auto& value) {
        return value.has_class("new-script-name");
    });
    ASSERT_NE(name, nullptr);
    name->set_buffer("Movement");
    auto* preset = find<bgui::combo_box>(bgui::get_layout(), [](auto& value) {
        return value.has_class("new-script-template");
    });
    ASSERT_NE(preset, nullptr);
    preset->set_selected_index(static_cast<std::size_t>(editor::ui::lua_script_preset::fpp_controller));
    auto* confirm = find<bgui::button>(bgui::get_layout(), [](auto& value) {
        return value.has_class("modal-confirm");
    });
    ASSERT_NE(confirm, nullptr);
    confirm->on_released();
    bgui::on_update();
    ASSERT_TRUE(std::filesystem::exists(folder / "Movement.lua"));
    {
        std::ifstream script(folder / "Movement.lua");
        const std::string contents{std::istreambuf_iterator<char>(script), {}};
        EXPECT_NE(contents.find("Input.GetAxis"), std::string::npos);
    }
    auto* window = find<bgui::window>(dock, [](auto& value) {
        return value.get_title().get_buffer() == "Movement.lua";
    });
    ASSERT_NE(window, nullptr);
    auto* input = find<bgui::inputbox>(*window, [](auto&) { return true; });
    ASSERT_NE(input, nullptr);
    const std::string content = "function update()\n    -- edited\nend\n";
    input->set_buffer(content);
    input->set_focused(true);
    bgui::on_update();
    EXPECT_EQ(window->get_title().get_buffer(), "Movement.lua*");
    auto& io = bgui::get_context();
    io.m_input_map[bgui::input_key::left_control] = bgui::input_action::press;
    io.m_input_map[bgui::input_key::s] = bgui::input_action::press;
    bgui::on_update();
    io.m_input_map.clear();
    EXPECT_EQ(window->get_title().get_buffer(), "Movement.lua");
    std::ifstream saved(folder / "Movement.lua");
    EXPECT_EQ(std::string(std::istreambuf_iterator<char>(saved), {}), content);
}

TEST_F(EditorAssetWorkflowTest, FilesViewActionsAreAvailableFromItsContextMenu) {
    auto& dock = bgui::get_layout().add<bgui::dock>();
    editor::ui::files_view files(folder);
    files.build(dock);

    auto open_actions = [&]() {
        auto* menu = find<editor::ui::context_action_surface>(dock, [](auto&) { return true; });
        ASSERT_NE(menu, nullptr);
        menu->open_context();
        bgui::on_update();
        bgui::on_update();
    };

    open_actions();
    auto* toggle = find<bgui::button>(bgui::get_layout(), [](auto& value) {
        return value.get_label().get_buffer() == "Importar outra cópia: desativado";
    });
    ASSERT_NE(toggle, nullptr);
    toggle->on_released();
    bgui::on_update();
    bgui::on_update();

    open_actions();
    EXPECT_NE(find<bgui::button>(bgui::get_layout(), [](auto& value) {
        return value.get_label().get_buffer() == "Importar outra cópia: ativado";
    }), nullptr);
}

TEST_F(EditorAssetWorkflowTest, FileBrowserBuildsFolderTreeOnlyForExpandedDirectories) {
    std::filesystem::create_directories(folder / "Assets" / "Models" / "Nested");
    auto& dock = bgui::get_layout().add<bgui::dock>();
    editor::ui::files_view files(folder);
    files.build(dock);

    auto find_folder = [&](const std::string& name) {
        return find<bgui::tree>(dock, [&](auto& node) {
            return node.label().get_buffer() == name;
        });
    };

    auto* assets = find_folder("Assets");
    ASSERT_NE(assets, nullptr);
    EXPECT_EQ(find_folder("Models"), nullptr);

    assets->disclosure().on_released();
    bgui::on_update();
    files.update();
    auto* models = find_folder("Models");
    ASSERT_NE(models, nullptr);
    EXPECT_EQ(find_folder("Nested"), nullptr);

    models->disclosure().on_released();
    bgui::on_update();
    files.update();
    EXPECT_NE(find_folder("Nested"), nullptr);

    assets = find_folder("Assets");
    ASSERT_NE(assets, nullptr);
    assets->disclosure().on_released();
    bgui::on_update();
    files.update();
    EXPECT_EQ(find_folder("Models"), nullptr);
}

TEST_F(EditorAssetWorkflowTest, NewPostProcessingShaderIncludesEngineUniforms) {
    auto& dock = bgui::get_layout().add<bgui::dock>();
    editor::ui::files_view files(folder);
    files.build(dock);

    auto* actions = find<editor::ui::context_action_surface>(dock, [](auto&) { return true; });
    ASSERT_NE(actions, nullptr);
    actions->open_context();
    bgui::on_update();
    bgui::on_update();
    auto* create = find<bgui::button>(bgui::get_layout(), [](auto& value) {
        return value.get_label().get_buffer() == "Novo shader GLSL...";
    });
    ASSERT_NE(create, nullptr);
    create->on_released();
    bgui::on_update();
    bgui::on_update();

    auto* name = find<bgui::inputbox>(bgui::get_layout(), [](auto& value) {
        return value.get_buffer() == "effect.frag";
    });
    ASSERT_NE(name, nullptr);
    name->set_buffer("post.frag");
    auto* preset = find<bgui::combo_box>(bgui::get_layout(), [](auto&) { return true; });
    ASSERT_NE(preset, nullptr);
    preset->set_selected_index(1);
    auto* confirm = find<bgui::button>(bgui::get_layout(), [](auto& value) {
        return value.has_class("modal-confirm");
    });
    ASSERT_NE(confirm, nullptr);
    confirm->on_released();
    bgui::on_update();

    std::ifstream shader(folder / "post.frag");
    const std::string source{std::istreambuf_iterator<char>(shader), {}};
    ASSERT_FALSE(source.empty());
    for (const auto* uniform : {
             "sceneColor", "sceneDepth", "hasSceneDepth", "directionalShadowMap",
             "hasDirectionalShadow", "inverseViewProjection", "viewProjection",
             "previousViewProjection", "directionalLightSpace", "sunDirection", "sunColor", "sunIntensity",
             "viewportSize", "engineTime"}) {
        EXPECT_NE(source.find(uniform), std::string::npos) << uniform;
    }
}

TEST_F(EditorAssetWorkflowTest, ModelBrowserFiltersFilesAndReportsSelection) {
    std::ofstream(folder / "cube.obj") << "model";
    std::ofstream(folder / "edited.bmodel") << "native model";
    std::ofstream(folder / "notes.txt") << "not a model";
    auto& dock = bgui::get_layout().add<bgui::dock>();
    std::filesystem::path selected;
    editor::ui::files_view files(
        folder,
        editor::ui::files_view::drop_callback{},
        editor::ui::files_view_filter::models_only,
        [&](const auto& path) { selected = path; }
    );
    files.build(dock);
    bgui::on_update();

    EXPECT_NE(find<bgui::text>(dock, [](auto& value) {
        return value.get_buffer() == "cube.obj";
    }), nullptr);
    EXPECT_NE(find<bgui::text>(dock, [](auto& value) {
        return value.get_buffer() == "edited.bmodel";
    }), nullptr);
    EXPECT_EQ(find<bgui::text>(dock, [](auto& value) {
        return value.get_buffer() == "notes.txt";
    }), nullptr);
    EXPECT_EQ(find<editor::ui::context_action_button>(dock, [](auto& value) {
        return value.has_class("files-actions-menu-button");
    }), nullptr);

    auto* model_file = find<bgui::button>(dock, [](auto& value) {
        return find<bgui::text>(value, [](auto& label) {
            return label.get_buffer() == "cube.obj";
        }) != nullptr;
    });
    ASSERT_NE(model_file, nullptr);
    model_file->on_released();
    bgui::on_update();
    EXPECT_EQ(selected, folder / "cube.obj");
}

TEST_F(EditorAssetWorkflowTest, LuaFilesDeliverTheirPathWhenDragged) {
    std::ofstream(folder / "Movement.lua") << "function update() end";
    auto& dock = bgui::get_layout().add<bgui::dock>();
    std::filesystem::path dropped;
    editor::ui::files_view files(folder, [&](const auto& path, const auto&) { dropped = path; });
    files.build(dock);
    auto* file = find<bgui::button>(dock, [](auto& value) {
        return find<bgui::text>(value, [](auto& text) { return text.get_buffer() == "Movement.lua"; });
    });
    ASSERT_NE(file, nullptr);
    file->on_pressed();
    file->set_drag({8, 2});
    EXPECT_TRUE(editor::ui::asset_drag_active);
    file->on_released();
    EXPECT_FALSE(editor::ui::asset_drag_active);
    EXPECT_EQ(dropped, folder / "Movement.lua");
}

TEST_F(EditorAssetWorkflowTest, SceneDropFindsTheVisibleEntityWithoutChangingSelection) {
    auto registry = std::make_shared<commons::ecs>();
    auto context = std::make_shared<editor::ui::editor_context>(registry);
    auto camera_entity = registry->create();
    registry->add<commons::camera>(camera_entity);
    auto camera = registry->get<commons::camera>(camera_entity.id);
    camera->viewport({200, 200});
    auto entity = registry->create();
    registry->add<commons::renderer>(entity, new commons::model());
    auto model = registry->get<commons::renderer>(entity.id)->m_modelo;
    model->meshes.emplace_back(std::vector<commons::vertex>{
        {{5, -2, -2}, {1, 0, 0}, {0, 0}},
        {{5, 2, -2}, {1, 0, 0}, {1, 0}},
        {{5, 0, 2}, {1, 0, 0}, {0, 1}}
    }, std::vector<unsigned>{0, 1, 2}, commons::material{});
    auto& image = bgui::get_layout().add<bgui::image>();
    image.set_final_rect(50, 40, 200, 200);
    editor::ui::entity_picking_system picker(camera, image, context, {});
    EXPECT_EQ(picker.pick_at({150, 140}), entity.id);
    EXPECT_FALSE(context->selected_entity);
    // Drops still hit the cursor when a framebuffer resize is pending.
    camera->viewport({800, 800});
    EXPECT_EQ(picker.pick_at({150, 140}), entity.id);
    context->locked_entities.insert(entity.id);
    EXPECT_FALSE(picker.pick_at({150, 140}));
    context->locked_entities.clear();
    context->hidden_entities.insert(entity.id);
    EXPECT_FALSE(picker.pick_at({150, 140}));
    EXPECT_FALSE(picker.pick_at({1, 1}));
    EXPECT_TRUE(editor::ui::viewport_contains_drop(&image, {150, 140}));
    image.set_enable(false);
    EXPECT_FALSE(editor::ui::viewport_contains_drop(&image, {150, 140}));
}

TEST_F(EditorAssetWorkflowTest, TextUndoDoesNotConsumeSceneHistory) {
    auto context = std::make_shared<editor::ui::editor_context>(std::make_shared<commons::ecs>());
    bool undone = false;
    context->record_action([&]() { undone = true; }, [&]() { undone = false; });
    auto& input = bgui::get_layout().add<bgui::inputbox>("text");
    bgui::focus_keyboard(input);
    auto& io = bgui::get_context();
    io.m_input_map[bgui::input_key::left_control] = bgui::input_action::press;
    io.m_input_map[bgui::input_key::z] = bgui::input_action::press;
    editor::ui::undo_redo_shortcuts_system shortcuts(context);
    shortcuts.on_update();
    EXPECT_FALSE(undone);
    EXPECT_EQ(context->undo_stack.size(), 1u);
}

TEST_F(EditorAssetWorkflowTest, ExternalFilesAreCopiedWithoutOverwritingAndAppearInBrowser) {
    const auto source = folder / "external";
    const auto project = folder / "project";
    std::filesystem::create_directories(source);
    std::filesystem::create_directories(project);
    std::ofstream(source / "Move.lua") << "external script";
    std::filesystem::create_directories(project / "assets");
    std::ofstream(project / "assets/Move.lua") << "existing script";
    editor::ui::files_view files(project);
    const auto imported = files.import_file(source / "Move.lua");
    EXPECT_EQ(imported, project / "assets/Move_1.lua");
    std::ifstream original(project / "assets/Move.lua");
    EXPECT_EQ(std::string(std::istreambuf_iterator<char>(original), {}), "existing script");
    std::ifstream copied(imported);
    EXPECT_EQ(std::string(std::istreambuf_iterator<char>(copied), {}), "external script");
    EXPECT_EQ(files.import_file(imported), imported);
    auto& dock = bgui::get_layout().add<bgui::dock>();
    files.build(dock);
    EXPECT_NE(find<bgui::text>(dock, [](auto& text) { return text.get_buffer() == "Move_1.lua"; }), nullptr);
    EXPECT_THROW(files.import_file(source / "missing.lua"), std::filesystem::filesystem_error);
}

namespace {
void write_test_png(const std::filesystem::path& path) {
    const unsigned char bytes[]{137,80,78,71,13,10,26,10,0,0,0,13,73,72,68,82,0,0,0,1,0,0,0,1,8,6,0,0,0,31,21,196,137,0,0,0,11,73,68,65,84,120,156,99,248,15,4,0,9,251,3,253,251,94,107,43,0,0,0,0,73,69,78,68,174,66,96,130};
    std::ofstream out(path, std::ios::binary);
    out.write(reinterpret_cast<const char*>(bytes), sizeof(bytes));
}
}

TEST_F(EditorAssetWorkflowTest, ImageGridShowsRoundedThumbnailsAndKeepsFileSelection) {
    const auto image = folder / "color.png";
    write_test_png(image);
    std::ofstream(folder / "broken.png") << "invalid image";
    std::ofstream(folder / "script.lua") << "return {}";
    std::filesystem::path selected;
    auto& dock = bgui::get_layout().add<bgui::dock>();
    editor::ui::files_view files(folder);
    files.set_file_selection_callback([&](const auto& path) { selected = path; });
    files.build(dock);

    auto* grid = find<bgui::grid>(dock, [](auto& item) { return item.has_class("file-image-grid"); });
    ASSERT_NE(grid, nullptr);
    auto* thumbnail = find<bgui::image>(*grid, [](auto& item) {
        return item.has_class("file-image-thumbnail");
    });
    ASSERT_NE(thumbnail, nullptr);
    EXPECT_FALSE(thumbnail->get_texture().m_buffer.empty());
    EXPECT_GT(thumbnail->style.visual.border_radius.value_or(0.f), 0.f);
    EXPECT_NE(find<bgui::text>(*grid, [](auto& item) { return item.get_buffer() == "broken.png"; }), nullptr);
    EXPECT_EQ(find<bgui::text>(*grid, [](auto& item) { return item.get_buffer() == "script.lua"; }), nullptr);

    auto* tile = dynamic_cast<bgui::button*>(thumbnail->get_parent());
    ASSERT_NE(tile, nullptr);
    tile->on_released();
    bgui::on_update();
    EXPECT_EQ(selected, image);
}

TEST_F(EditorAssetWorkflowTest, ModelImportKeepsMaterialsAndRelativeTexturesAfterSourceIsRemoved) {
    const auto source = folder / "source";
    const auto project = folder / "project";
    std::filesystem::create_directories(source / "textures");
    std::filesystem::create_directory(project);
    std::ofstream(source / "model.obj") << "mtllib model.mtl\nv 0 0 0\nv 1 0 0\nv 0 1 0\nusemtl test\nf 1 2 3\n";
    std::ofstream(source / "model.mtl") << "newmtl test\nmap_Kd textures/color.png\n";
    write_test_png(source / "textures/color.png");
    editor::ui::files_view files(project);
    const auto imported = files.import_file(source / "model.obj");
    EXPECT_EQ(imported.extension(), ".bmodel");
    EXPECT_TRUE(std::filesystem::exists(imported.parent_path() / "textures/color.png"));
    EXPECT_EQ(imported, files.import_file(source / "model.obj"));
    commons::model_import_options options;
    options.scale = 2;
    const auto scaled = editor::ui::import_native_model(source / "model.obj", project, {}, false, &options);
    EXPECT_NE(scaled, imported);
    EXPECT_EQ(scaled, editor::ui::import_native_model(source / "model.obj", project, {}, false, &options));
    const auto scaled_model = commons::model::prepare(scaled.string());
    ASSERT_EQ(scaled_model->meshes.size(), 1u);
    EXPECT_FLOAT_EQ(scaled_model->meshes.front().vertices()[1].position.x, 2.f);

    std::filesystem::remove_all(source);
    std::filesystem::remove(imported.parent_path() / "model.obj");
    std::filesystem::remove(imported.parent_path() / "model.mtl");

    const auto model = commons::model::prepare(imported.string());
    ASSERT_EQ(model->meshes.size(), 1u);
    EXPECT_EQ(model->get_source_path(), imported.string());
    const auto texture_path = std::filesystem::path(
        model->meshes.front().getMaterial().getTextura("tex_albedo").path);
    EXPECT_TRUE(std::filesystem::is_regular_file(texture_path));
    EXPECT_TRUE(editor::ui::path_inside(std::filesystem::canonical(texture_path), std::filesystem::canonical(project)));
}

TEST_F(EditorAssetWorkflowTest, InvalidModelsDoNotLeavePartialImports) {
    std::filesystem::create_directory(folder / "project");
    std::ofstream(folder / "bad.obj") << "not a model";
    editor::ui::files_view files(folder / "project");
    EXPECT_THROW(files.import_file(folder / "bad.obj"), std::runtime_error);
    EXPECT_TRUE(std::filesystem::is_empty(folder / "project"));
}

TEST_F(EditorAssetWorkflowTest, ScenePlacementProjectsTheDropInsteadOfUsingTheOrigin) {
    auto registry = std::make_shared<commons::ecs>();
    auto entity = registry->create();
    registry->add<commons::camera>(entity);
    auto camera = registry->get<commons::camera>(entity.id);
    registry->get<commons::transform>(entity.id)->set_position({0, 5, 0});
    registry->get<commons::transform>(entity.id)->set_rotation({-30, 0, 0});
    camera->viewport({800, 600});
    camera->viewport_ptr = &camera->viewportFBO;
    auto& viewport = bgui::get_layout().add<bgui::image>();
    viewport.set_final_rect(100, 50, 400, 300);
    const auto center = editor::ui::scene_drop_position(*camera, viewport, {300, 200});
    const auto side = editor::ui::scene_drop_position(*camera, viewport, {400, 200});
    ASSERT_TRUE(center); ASSERT_TRUE(side);
    EXPECT_NEAR(center->y, 0.f, .001f);
    EXPECT_NEAR(side->y, 0.f, .001f);
    EXPECT_GT(std::abs(center->x), 1.f);
    EXPECT_GT(std::abs(center->z - side->z), 1.f);
    const auto projected = camera->worldParaTela(*side);
    EXPECT_NEAR(projected.x, 600, 2);
    EXPECT_NEAR(projected.y, 300, 2);
    EXPECT_FALSE(editor::ui::scene_drop_position(*camera, viewport, {99, 200}));
    EXPECT_FALSE(editor::ui::scene_drop_position(*camera, viewport, {500, 200}));
    const auto parallel = editor::ui::drop_position_on_ground({{1, 2, 3}, {1, 0, 0}});
    EXPECT_FLOAT_EQ(parallel.x, 6.f);
    EXPECT_FLOAT_EQ(parallel.y, 2.f);
    const auto upward = editor::ui::drop_position_on_ground({{1, 2, 3}, {0, 1, 0}});
    EXPECT_FLOAT_EQ(upward.y, 7.f);
}

TEST_F(EditorAssetWorkflowTest, DroppedImageChangesOnlyTargetMaterialsAndSupportsUndo) {
    auto registry = std::make_shared<commons::ecs>();
    auto context = std::make_shared<editor::ui::editor_context>(registry);
    const auto target = registry->create();
    const auto selected = registry->create();
    context->selected_entity = selected.id;
    for (auto entity : {target, selected}) {
        registry->add<commons::renderer>(entity, new commons::model());
        auto* model = registry->get<commons::renderer>(entity.id)->m_modelo;
        model->meshes.emplace_back(std::vector<commons::vertex>{}, std::vector<unsigned>{}, commons::material{});
        model->meshes.emplace_back(std::vector<commons::vertex>{}, std::vector<unsigned>{}, commons::material{});
    }
    const auto image = folder / "color.png";
    write_test_png(image);
    std::string error;
    ASSERT_TRUE(editor::ui::apply_dropped_albedo(context, target.id, image, error)) << error;
    const auto renderer = registry->get<commons::renderer>(target.id);
    for (const auto& mesh : renderer->m_modelo->meshes) {
        EXPECT_EQ(mesh.getMaterial().getTextura("tex_albedo").path, image.string());
        EXPECT_TRUE(mesh.getMaterial().getUniforme("use_tex_albedo").valor.b);
    }
    EXPECT_TRUE(registry->get<commons::renderer>(selected.id)->m_modelo->meshes[0].getMaterial().textures.empty());
    ASSERT_TRUE(context->undo());
    EXPECT_TRUE(renderer->m_modelo->meshes[0].getMaterial().textures.empty());
    ASSERT_TRUE(context->redo());
    EXPECT_EQ(renderer->m_modelo->meshes[0].getMaterial().getTextura("tex_albedo").path, image.string());
    const auto actions = context->undo_stack.size();
    EXPECT_FALSE(editor::ui::apply_dropped_albedo(context, 0, image, error));
    context->locked_entities.insert(target.id);
    EXPECT_FALSE(editor::ui::apply_dropped_albedo(context, target.id, image, error));
    context->locked_entities.clear();
    EXPECT_FALSE(editor::ui::apply_dropped_albedo(context, target.id, folder / "missing.png", error));
    context->is_playing = true;
    EXPECT_FALSE(editor::ui::apply_dropped_albedo(context, target.id, image, error));
    EXPECT_EQ(context->undo_stack.size(), actions);
}

TEST_F(EditorAssetWorkflowTest, DropHintIsTranslucentDoesNotCaptureInputAndClearsAfterLeaving) {
    auto context = std::make_shared<editor::ui::editor_context>(std::make_shared<commons::ecs>());
    bool native_hover = false;
    bgui::get_context().m_mouse_position = {10, 10};
    auto& overlay = bgui::get_layout().add<editor::ui::asset_drop_overlay, bgui::layer::overlay>(
        [&]() { return native_hover; }, context);
    overlay.on_update();
    EXPECT_FALSE(*overlay.style.visual.visible);
    overlay.compute_style();
    bgui::draw_data hidden;
    overlay.get_requires(&hidden);
    EXPECT_TRUE(hidden.m_quad_requires.empty());
    native_hover = true;
    overlay.on_update();
    EXPECT_TRUE(*overlay.style.visual.visible);
    bgui::draw_data shown;
    overlay.get_requires(&shown);
    EXPECT_FALSE(shown.m_quad_requires.empty());
    EXPECT_FALSE(overlay.receives_input());
    EXPECT_EQ(overlay.processed_rect(), (bgui::vec4i{0, 0, 1000, 700}));
    const auto alpha = overlay.style.visual.background.normal->a;
    EXPECT_GT(alpha, 0.f); EXPECT_LT(alpha, 1.f);
    EXPECT_NE(find<bgui::text>(overlay, [](auto& text) { return text.get_buffer() == editor::ui::tr("Arraste aqui"); }), nullptr);
    native_hover = false;
    overlay.on_update();
    EXPECT_FALSE(*overlay.style.visual.visible);
    bgui::get_context().m_input_map[bgui::input_key::mouse_left] = bgui::input_action::press;
    editor::ui::asset_drag_active = true;
    overlay.on_update();
    EXPECT_TRUE(*overlay.style.visual.visible);
    context->is_playing = true;
    overlay.on_update();
    EXPECT_FALSE(*overlay.style.visual.visible);
}

TEST_F(EditorAssetWorkflowTest, ImportedScriptAttachesToTargetAndKeepsAProjectRelativePath) {
    std::filesystem::create_directory(folder / "project");
    const auto source = folder / "Movement.lua";
    std::ofstream(source) << "error('must not execute when dropped')\nfunction update() end\n";
    editor::ui::files_view files(folder / "project");
    const auto imported = files.import_file(source);
    auto registry = std::make_shared<commons::ecs>();
    auto context = std::make_shared<editor::ui::editor_context>(registry);
    context->project_root = folder / "project";
    const auto target = registry->create();
    const auto selected = registry->create();
    context->selected_entity = selected.id;
    std::string error;
    ASSERT_TRUE(editor::ui::attach_lua_script(context, target.id, imported, error)) << error;
    ASSERT_NE(registry->get<commons::code>(target.id), nullptr);
    EXPECT_EQ(registry->get<commons::code>(target.id)->file, "assets/Movement.lua");
    EXPECT_FALSE(registry->get<commons::code>(selected.id));
    EXPECT_TRUE(context->undo());
    EXPECT_FALSE(registry->get<commons::code>(target.id));
    EXPECT_TRUE(context->redo());
    EXPECT_TRUE(registry->get<commons::code>(target.id));
}

TEST_F(EditorAssetWorkflowTest, AnyFileCanBeMovedByDroppingItOnAFolder) {
    std::filesystem::create_directory(folder / "destination");
    std::ofstream(folder / "notes.txt") << "notes";
    auto& dock = bgui::get_layout().add<bgui::dock>();
    editor::ui::files_view files(folder);
    files.build(dock);
    bgui::on_update();
    auto* destination = find<bgui::tree>(dock, [](auto& tree) { return tree.label().get_buffer() == "destination"; });
    auto* source = find<bgui::button>(dock, [](auto& button) {
        return find<bgui::text>(button, [](auto& text) { return text.get_buffer() == "notes.txt"; });
    });
    ASSERT_NE(destination, nullptr); ASSERT_NE(source, nullptr);
    const auto rect = destination->header().processed_rect();
    bgui::get_context().m_mouse_position = {rect.x + rect.z / 2, rect.y + rect.w / 2};
    source->on_pressed();
    source->set_drag({8, 1});
    source->on_released();
    bgui::on_update();
    EXPECT_FALSE(std::filesystem::exists(folder / "notes.txt"));
    EXPECT_TRUE(std::filesystem::exists(folder / "destination/notes.txt"));
}

TEST_F(EditorAssetWorkflowTest, DeletingAFileRequiresAnExplicitConfirmationAndSupportsCancel) {
    const auto file = folder / "notes.txt";
    std::ofstream(file) << "preserve until confirmed";
    auto& dock = bgui::get_layout().add<bgui::dock>();
    editor::ui::files_view files(folder);
    files.build(dock);
    auto select = [&]() {
        auto* item = find<bgui::button>(dock, [](auto& button) {
            return find<bgui::text>(button, [](auto& text) { return text.get_buffer() == "notes.txt"; });
        });
        ASSERT_NE(item, nullptr);
        item->on_released();
        bgui::on_update();
    };
    auto open_delete_action = [&]() {
        auto* actions = find<editor::ui::context_action_surface>(dock, [](auto&) { return true; });
        EXPECT_NE(actions, nullptr);
        if (!actions) return static_cast<bgui::button*>(nullptr);
        actions->open_context();
        bgui::on_update();
        bgui::on_update();
        return find<bgui::button>(bgui::get_layout(), [](auto& button) {
            return button.get_label().get_buffer() == "Excluir arquivo...";
        });
    };
    select();
    auto* remove = open_delete_action();
    ASSERT_NE(remove, nullptr);
    remove->on_released();
    bgui::on_update();
    bgui::on_update();
    EXPECT_TRUE(std::filesystem::exists(file));
    auto* cancel = find<bgui::button>(bgui::get_layout(), [](auto& button) { return button.has_class("cancel-file-delete"); });
    ASSERT_NE(cancel, nullptr);
    cancel->on_released();
    bgui::on_update();
    EXPECT_TRUE(std::filesystem::exists(file));
    remove = open_delete_action();
    ASSERT_NE(remove, nullptr);
    remove->on_released();
    bgui::on_update();
    auto* confirm = find<bgui::button>(bgui::get_layout(), [](auto& button) { return button.has_class("modal-confirm"); });
    ASSERT_NE(confirm, nullptr);
    confirm->on_released();
    bgui::on_update();
    EXPECT_FALSE(std::filesystem::exists(file));
    EXPECT_EQ(find<bgui::window>(dock, [](auto& window) { return window.get_title().get_buffer() == "notes.txt"; }), nullptr);
}

TEST_F(EditorAssetWorkflowTest, MovingAnOpenDirtyDocumentPreservesItsBufferAndSavesToTheNewPath) {
    std::filesystem::create_directory(folder / "scripts");
    std::ofstream(folder / "notes.txt") << "original";
    auto& dock = bgui::get_layout().add<bgui::dock>();
    editor::ui::files_view files(folder);
    files.build(dock);
    auto* item = find<bgui::button>(dock, [](auto& button) {
        return find<bgui::text>(button, [](auto& text) { return text.get_buffer() == "notes.txt"; });
    });
    ASSERT_NE(item, nullptr);
    item->on_released();
    bgui::on_update();
    auto* window = find<bgui::window>(dock, [](auto& window) { return window.get_title().get_buffer() == "notes.txt"; });
    ASSERT_NE(window, nullptr);
    auto* input = find<bgui::inputbox>(*window, [](auto&) { return true; });
    ASSERT_NE(input, nullptr);
    input->set_buffer("unsaved changes");
    const auto moved = files.move_file(folder / "notes.txt", folder / "scripts");
    EXPECT_EQ(moved, folder / "scripts/notes.txt");
    EXPECT_EQ(input->get_buffer(), "unsaved changes");
    EXPECT_EQ(window->get_title().get_buffer(), "notes.txt*");
    input->set_focused(true);
    auto& io = bgui::get_context();
    io.m_input_map[bgui::input_key::left_control] = bgui::input_action::press;
    io.m_input_map[bgui::input_key::s] = bgui::input_action::press;
    files.update();
    io.m_input_map.clear();
    EXPECT_EQ(editor::ui::project_files::read(moved), "unsaved changes");
    EXPECT_FALSE(std::filesystem::exists(folder / "notes.txt"));
}

TEST_F(EditorAssetWorkflowTest, FileMovesRejectCollisionsOutsideFoldersAndPlayMode) {
    std::filesystem::create_directory(folder / "destination");
    std::ofstream(folder / "notes.txt") << "source";
    std::ofstream(folder / "destination/notes.txt") << "destination";
    editor::ui::files_view files(folder);
    EXPECT_THROW(files.move_file(folder / "notes.txt", folder / "destination"), std::runtime_error);
    EXPECT_EQ(editor::ui::project_files::read(folder / "notes.txt"), "source");
    EXPECT_EQ(editor::ui::project_files::read(folder / "destination/notes.txt"), "destination");
    EXPECT_THROW(files.move_file(folder / "notes.txt", folder.parent_path()), std::runtime_error);
    EXPECT_EQ(files.move_file(folder / "notes.txt", folder), folder / "notes.txt");
    files.set_file_operation_guard([]() { return false; });
    EXPECT_THROW(files.move_file(folder / "notes.txt", folder / "destination"), std::runtime_error);
    std::ofstream(folder / "project.bengine") << "{}";
    EXPECT_THROW(editor::ui::asset_files::erase(folder / "project.bengine", folder), std::runtime_error);
    EXPECT_TRUE(std::filesystem::exists(folder / "project.bengine"));
}

TEST_F(EditorAssetWorkflowTest, MovingScriptAndTextureUpdatesLiveAndSavedScenePaths) {
    std::filesystem::create_directory(folder / "destination");
    std::ofstream(folder / "Move.lua") << "function update() end";
    write_test_png(folder / "color.png");
    std::ofstream(folder / "main.scene") << R"({"name":"Move.lua","components":{"code":{"directory":"Move.lua","scripts":["Move.lua"]},"renderer":{"materials":[{"maps":{"tex_albedo":"color.png"}}]}}})";
    auto registry = std::make_shared<commons::ecs>();
    auto context = std::make_shared<editor::ui::editor_context>(registry);
    context->project_root = folder;
    auto entity = registry->create();
    std::string error;
    ASSERT_TRUE(editor::ui::attach_lua_script(context, entity.id, folder / "Move.lua", error));
    registry->add<commons::renderer>(entity, new commons::model());
    auto* model = registry->get<commons::renderer>(entity.id)->m_modelo;
    commons::material material;
    material.set_texture("tex_albedo", commons::texture{0, (folder / "color.png").string()});
    model->meshes.emplace_back(std::vector<commons::vertex>{}, std::vector<unsigned>{}, material);
    editor::ui::files_view files(folder);
    files.set_file_moved_callback([context](const auto& from, const auto& to) { editor::ui::relocate_scene_asset(context, from, to); });
    const auto script = files.move_file(folder / "Move.lua", folder / "destination");
    EXPECT_EQ(registry->get<commons::code>(entity.id)->arquivoCompleto, script.string());
    EXPECT_EQ(registry->get<commons::code>(entity.id)->file, "destination/Move.lua");
    const auto image = files.move_file(folder / "color.png", folder / "destination");
    EXPECT_EQ(model->meshes[0].getMaterial().getTextura("tex_albedo").path, image.string());
    rapidjson::Document scene;
    scene.Parse(editor::ui::project_files::read(folder / "main.scene").c_str());
    ASSERT_FALSE(scene.HasParseError());
    EXPECT_STREQ(scene["name"].GetString(), "Move.lua");
    EXPECT_STREQ(scene["components"]["code"]["directory"].GetString(), "destination/Move.lua");
    EXPECT_STREQ(scene["components"]["code"]["scripts"][0].GetString(), "destination/Move.lua");
    EXPECT_STREQ(scene["components"]["renderer"]["materials"][0]["maps"]["tex_albedo"].GetString(), "destination/color.png");
}

TEST_F(EditorAssetWorkflowTest, MovingAndRenamingAudioAndAnimationAssetsUpdatesAllSavedReferences) {
    std::filesystem::create_directories(folder / "assets");
    std::filesystem::create_directory(folder / "destination");
    std::ofstream(folder / "assets/voice.wav") << "audio";
    std::ofstream(folder / "assets/walk.banim") << "animation";
    std::ofstream(folder / "main.scene") << R"({
        "entities":[{"id":1,"components":{
            "sound_player":{"clip":"assets/voice.wav"},
            "animation":{"clip":"assets/walk.banim"}
        }}]
    })";
    std::ofstream(folder / "timeline.bcutscene") << R"({
        "audio_tracks":[{"clip":"assets/voice.wav"}]
    })";
    editor::ui::files_view files(folder);

    const auto voice = files.move_file(folder / "assets/voice.wav", folder / "destination");
    EXPECT_EQ(voice, folder / "destination/voice.wav");
    const auto renamed = files.rename_file(voice, "dialogue.wav");
    EXPECT_EQ(renamed, folder / "destination/dialogue.wav");
    files.move_file(folder / "assets/walk.banim", folder / "destination");

    rapidjson::Document scene;
    const auto scene_contents = editor::ui::project_files::read(folder / "main.scene");
    scene.Parse(scene_contents.c_str());
    ASSERT_FALSE(scene.HasParseError());
    EXPECT_STREQ(scene["entities"][0]["components"]["sound_player"]["clip"].GetString(),
        "destination/dialogue.wav");
    EXPECT_STREQ(scene["entities"][0]["components"]["animation"]["clip"].GetString(),
        "destination/walk.banim");
    rapidjson::Document cutscene;
    const auto cutscene_contents = editor::ui::project_files::read(folder / "timeline.bcutscene");
    cutscene.Parse(cutscene_contents.c_str());
    ASSERT_FALSE(cutscene.HasParseError());
    EXPECT_STREQ(cutscene["audio_tracks"][0]["clip"].GetString(), "destination/dialogue.wav");
}

TEST_F(EditorAssetWorkflowTest, DeletingReferencedAudioAndAnimationAssetsCleansSavedReferences) {
    std::filesystem::create_directories(folder / "assets");
    std::ofstream(folder / "assets/voice.wav") << "audio";
    std::ofstream(folder / "assets/walk.banim") << "animation";
    std::ofstream(folder / "main.scene") << R"({
        "entities":[{"id":1,"components":{
            "sound_player":{"clip":"assets/voice.wav"},
            "animation":{"clip":"assets/walk.banim"}
        }}]
    })";
    std::ofstream(folder / "timeline.bcutscene") << R"({
        "audio_tracks":[{"clip":"assets/voice.wav","start":0,"duration":1}]
    })";

    editor::ui::asset_files::erase(folder / "assets/voice.wav", folder);
    editor::ui::asset_files::erase(folder / "assets/walk.banim", folder);

    rapidjson::Document scene;
    const auto scene_contents = editor::ui::project_files::read(folder / "main.scene");
    scene.Parse(scene_contents.c_str());
    ASSERT_FALSE(scene.HasParseError());
    const auto& components = scene["entities"][0]["components"];
    EXPECT_TRUE(components["sound_player"]["clip"].GetStringLength() == 0);
    EXPECT_FALSE(components.HasMember("animation"));
    rapidjson::Document cutscene;
    const auto cutscene_contents = editor::ui::project_files::read(folder / "timeline.bcutscene");
    cutscene.Parse(cutscene_contents.c_str());
    ASSERT_FALSE(cutscene.HasParseError());
    EXPECT_TRUE(cutscene["audio_tracks"].Empty());
}

TEST_F(EditorAssetWorkflowTest, DeletingAssetsClearsLiveComponentReferences) {
    const auto audio = folder / "voice.wav";
    const auto animation_path = folder / "walk.banim";
    auto registry = std::make_shared<commons::ecs>();
    auto context = std::make_shared<editor::ui::editor_context>(registry);
    context->project_root = folder;
    auto entity = registry->create();
    registry->add<commons::sound_player>(entity);
    registry->get<commons::sound_player>(entity.id)->clip = audio.string();
    registry->add<commons::animation>(entity);
    registry->get<commons::animation>(entity.id)->clip = animation_path.string();
    const auto model_path = folder / "mesh.obj";
    auto model_entity = registry->create();
    registry->add<commons::renderer>(model_entity, new commons::model());
    registry->get<commons::renderer>(model_entity.id)->m_modelo->relocate_source_path(model_path);

    editor::ui::remove_scene_asset(context, audio);
    editor::ui::remove_scene_asset(context, animation_path);
    editor::ui::remove_scene_asset(context, model_path);

    EXPECT_TRUE(registry->get<commons::sound_player>(entity.id)->clip.empty());
    EXPECT_FALSE(registry->get<commons::animation>(entity.id));
    EXPECT_FALSE(registry->get<commons::renderer>(model_entity.id));
}

TEST_F(EditorAssetWorkflowTest, MovingObjMaterialAndTextureUpdatesSidecarReferences) {
    std::filesystem::create_directories(folder / "models");
    std::filesystem::create_directory(folder / "destination");
    std::ofstream(folder / "models/model.obj") << "mtllib model.mtl\n";
    std::ofstream(folder / "models/model.mtl") << "newmtl test\nmap_Kd -s 1 1 1 color.png\n";
    std::ofstream(folder / "models/color.png") << "image";
    editor::ui::files_view files(folder);

    const auto material = files.rename_file(folder / "models/model.mtl", "renamed.mtl");
    EXPECT_EQ(material, folder / "models/renamed.mtl");
    files.move_file(folder / "models/color.png", folder / "destination");

    EXPECT_EQ(editor::ui::project_files::read(folder / "models/model.obj"), "mtllib renamed.mtl\n");
    EXPECT_EQ(editor::ui::project_files::read(material),
        "newmtl test\nmap_Kd -s 1 1 1 ../destination/color.png\n");
}

TEST_F(EditorAssetWorkflowTest, MovingAModelCarriesItsDependenciesAndCanMoveBack) {
    std::filesystem::create_directories(folder / "source/textures");
    std::filesystem::create_directory(folder / "destination");
    const auto source = folder / "source/model.obj";
    std::ofstream(source) << "mtllib model.mtl\nv 0 0 0\nv 1 0 0\nv 0 1 0\nusemtl test\nf 1 2 3\n";
    std::ofstream(folder / "source/model.mtl") << "newmtl test\nmap_Kd textures/color.png\n";
    write_test_png(folder / "source/textures/color.png");
    auto registry = std::make_shared<commons::ecs>();
    auto context = std::make_shared<editor::ui::editor_context>(registry);
    context->project_root = folder;
    auto entity = registry->create();
    registry->add<commons::renderer>(entity, new commons::model());
    auto* model = registry->get<commons::renderer>(entity.id)->m_modelo;
    model->relocate_source_path(source);
    commons::material material;
    material.set_texture("tex_albedo", commons::texture{0, (folder / "source/textures/color.png").string()});
    model->meshes.emplace_back(std::vector<commons::vertex>{}, std::vector<unsigned>{}, material);
    editor::ui::files_view files(folder);
    files.set_file_moved_callback([context](const auto& from, const auto& to) { editor::ui::relocate_scene_asset(context, from, to); });
    const auto moved = files.move_file(source, folder / "destination");
    EXPECT_FALSE(std::filesystem::exists(source));
    EXPECT_TRUE(std::filesystem::exists(folder / "destination/model.mtl"));
    EXPECT_TRUE(std::filesystem::exists(folder / "destination/textures/color.png"));
    EXPECT_EQ(model->get_source_path(), moved.string());
    EXPECT_EQ(model->meshes[0].getMaterial().getTextura("tex_albedo").path, (folder / "destination/textures/color.png").lexically_normal().string());
    EXPECT_EQ(files.move_file(moved, folder / "source"), source);
    EXPECT_TRUE(std::filesystem::exists(source));
}

TEST_F(EditorAssetWorkflowTest, MovingTheMainSceneUpdatesProjectAndMarker) {
    std::filesystem::create_directory(folder / "scenes");
    std::ofstream(folder / "main.scene") << "{\"entities\":[]}";
    std::ofstream(folder / "project.bengine") << "{\"scene\":\"main.scene\"}";
    editor::ui::files_view files(folder);
    files.move_file(folder / "main.scene", folder / "scenes");
    rapidjson::Document project;
    project.Parse(editor::ui::project_files::read(folder / "project.bengine").c_str());
    ASSERT_FALSE(project.HasParseError());
    EXPECT_STREQ(project["scene"].GetString(), "scenes/main.scene");
    EXPECT_EQ(editor::ui::project_files::read(folder / ".bengine-main-scene"), "scenes/main.scene\n");
}

TEST_F(EditorAssetWorkflowTest, FailedReferenceStagingLeavesTheFileAndBlockingDirectoryUntouched) {
    std::filesystem::create_directory(folder / "destination");
    std::ofstream(folder / "Move.lua") << "function update() end";
    std::ofstream(folder / "main.scene") << "{\"directory\":\"Move.lua\"}";
    std::filesystem::create_directory(folder / "main.scene.tmp");
    editor::ui::files_view files(folder);
    EXPECT_THROW(files.move_file(folder / "Move.lua", folder / "destination"), std::runtime_error);
    EXPECT_TRUE(std::filesystem::exists(folder / "Move.lua"));
    EXPECT_FALSE(std::filesystem::exists(folder / "destination/Move.lua"));
    EXPECT_TRUE(std::filesystem::is_directory(folder / "main.scene.tmp"));
    EXPECT_EQ(editor::ui::project_files::read(folder / "main.scene"), "{\"directory\":\"Move.lua\"}");
}

TEST_F(EditorAssetWorkflowTest, ExternalFilesCanBeCopiedDirectlyIntoAProjectFolder) {
    std::filesystem::create_directories(folder / "project/destination");
    std::ofstream(folder / "notes.txt") << "source";
    editor::ui::files_view files(folder / "project");
    const auto imported = files.import_file(folder / "notes.txt", folder / "project/destination");
    EXPECT_EQ(imported, folder / "project/destination/notes.txt");
    EXPECT_EQ(editor::ui::project_files::read(imported), "source");
    EXPECT_TRUE(std::filesystem::exists(folder / "notes.txt"));
    EXPECT_THROW(files.import_file(folder / "notes.txt", folder), std::runtime_error);
}

TEST_F(EditorAssetWorkflowTest, JpegImportsPreviewsAndAppliesToTheTargetObject) {
    const auto fixture = std::filesystem::path(__FILE__).parent_path().parent_path() /
        "external/cpp-bgui/tests/assets/rgb.jpg";
    std::filesystem::path dropped;
    editor::ui::files_view files(folder, [&](const auto& path, const auto&) { dropped = path; });
    const auto imported = files.import_file(fixture);
    EXPECT_TRUE(std::filesystem::is_regular_file(imported));
    EXPECT_NE(imported, fixture);
    EXPECT_TRUE(files.supports_image("Preview.JPG"));
    EXPECT_TRUE(files.supports_image("Preview.JPEG"));
    auto& dock = bgui::get_layout().add<bgui::dock>();
    files.build(dock);
    auto* button = find<bgui::button>(dock, [](auto& value) {
        return find<bgui::text>(value, [](auto& text) { return text.get_buffer() == "rgb.jpg"; });
    });
    ASSERT_NE(button, nullptr);
    button->on_pressed();
    button->set_drag({8, 2});
    button->on_released();
    EXPECT_EQ(dropped, imported);
    button->on_pressed();
    button->on_released();
    bgui::on_update();
    auto* preview = find<bgui::window>(dock, [](auto& value) { return value.get_title().get_buffer() == "rgb.jpg"; });
    ASSERT_NE(preview, nullptr);
    EXPECT_NE(find<bgui::image>(*preview, [](auto& value) { return typeid(value) == typeid(bgui::image); }), nullptr);
    auto registry = std::make_shared<commons::ecs>();
    auto context = std::make_shared<editor::ui::editor_context>(registry);
    auto target = registry->create();
    registry->add<commons::renderer>(target, new commons::model());
    auto* model = registry->get<commons::renderer>(target.id)->m_modelo;
    model->meshes.emplace_back(std::vector<commons::vertex>{}, std::vector<unsigned>{}, commons::material{});
    std::string error;
    ASSERT_TRUE(editor::ui::apply_dropped_albedo(context, target.id, imported, error)) << error;
    EXPECT_EQ(model->meshes[0].getMaterial().getTextura("tex_albedo").path, imported.string());
    EXPECT_FALSE(editor::ui::apply_dropped_albedo(context, 0, imported, error));
}

TEST_F(EditorAssetWorkflowTest, IdenticalImagesAreReusedAcrossNamesAndFolders) {
    namespace fs = std::filesystem;
    fs::create_directory(folder / "project");
    fs::create_directory(folder / "project" / "other");
    std::ofstream(folder / "image.png") << "same pixels";
    std::ofstream(folder / "renamed.png") << "same pixels";
    const auto first = editor::ui::import_asset(folder / "image.png", folder / "project", false);
    EXPECT_EQ(editor::ui::import_asset(folder / "renamed.png", folder / "project", false,
        folder / "project" / "other"), first);
    EXPECT_TRUE(fs::is_empty(folder / "project" / "other"));
    const auto copy = editor::ui::import_asset(folder / "image.png", folder / "project", false, {}, true);
    EXPECT_NE(copy, first);
    EXPECT_TRUE(editor::ui::same_asset_bytes(copy, first));
    std::ofstream(folder / "image.png") << "new pixels";
    EXPECT_NE(editor::ui::import_asset(folder / "image.png", folder / "project", false), first);
}

TEST_F(EditorAssetWorkflowTest, IdenticalModelsRequireMatchingDependenciesAndImportOptions) {
    namespace fs = std::filesystem;
    fs::create_directory(folder / "project");
    std::ofstream(folder / "mesh.obj") << "mtllib mesh.mtl\no triangle\nv 0 0 0\nv 1 0 0\nv 0 1 0\nusemtl surface\nf 1 2 3\n";
    std::ofstream(folder / "mesh.mtl") << "newmtl surface\nKd 1 0 0\n";
    const auto first = editor::ui::import_asset(folder / "mesh.obj", folder / "project", true);
    EXPECT_EQ(editor::ui::import_asset(folder / "mesh.obj", folder / "project", true), first);
    auto options = commons::model_import_options{};
    options.scale = 2;
    const auto changed_options = editor::ui::import_asset(folder / "mesh.obj", folder / "project", true, {}, false, &options);
    EXPECT_NE(changed_options, first);
    std::ofstream(commons::model_import_settings_path(changed_options)) << commons::serialize_model_import_options(options);
    EXPECT_EQ(editor::ui::import_asset(folder / "mesh.obj", folder / "project", true, {}, false, &options), changed_options);
    std::ofstream(folder / "mesh.mtl") << "newmtl surface\nKd 0 1 0\n";
    EXPECT_NE(editor::ui::import_asset(folder / "mesh.obj", folder / "project", true), first);
}

TEST_F(EditorAssetWorkflowTest, RightClickFileOffersEditingAndConfirmedDeletion) {
    std::ofstream(folder / "Context.lua") << "-- keep until confirmed";
    auto& dock = bgui::get_layout().add<bgui::dock>();
    editor::ui::files_view files(folder);
    files.build(dock);
    bgui::on_update();
    auto* row = find<bgui::button>(dock, [](auto& value) {
        return find<bgui::text>(value, [](auto& text) { return text.get_buffer() == "Context.lua"; });
    });
    ASSERT_NE(row, nullptr);
    auto& io = bgui::get_context();
    io.m_mouse_position = {row->processed_x() + 8, row->processed_y() + 8};
    io.m_input_map[bgui::input_key::mouse_right] = bgui::input_action::press;
    bgui::on_update(); bgui::on_update();
    auto* popup = find<bgui::linear>(bgui::get_layout(), [](auto& value) { return value.has_class("editor-context-actions") && value.is_enabled(); });
    ASSERT_NE(popup, nullptr);
    EXPECT_NE(find<bgui::button>(*popup, [](auto& value) { return value.get_label().get_buffer() == "Abrir / Editar"; }), nullptr);
    EXPECT_NE(find<bgui::button>(*popup, [](auto& value) { return value.get_label().get_buffer() == "Renomear arquivo..."; }), nullptr);
    auto* remove = find<bgui::button>(*popup, [](auto& value) { return value.get_label().get_buffer() == "Excluir arquivo..."; });
    ASSERT_NE(remove, nullptr);
    remove->on_released();
    io.m_input_map.clear();
    bgui::on_update();
    EXPECT_TRUE(std::filesystem::exists(folder / "Context.lua"));
    auto* modal = find<bgui::modal>(bgui::get_layout(), [](auto& value) { return value.is_enabled(); });
    ASSERT_NE(modal, nullptr);
    auto* confirm = find<bgui::button>(*modal, [](auto& value) { return value.get_label().get_buffer() == editor::ui::tr("Excluir definitivamente"); });
    ASSERT_NE(confirm, nullptr);
    confirm->on_released(); bgui::on_update();
    EXPECT_FALSE(std::filesystem::exists(folder / "Context.lua"));
}

TEST_F(EditorAssetWorkflowTest, ClipboardCopiesAnIndependentHierarchyAndUndoesAsOneAction) {
    auto registry = std::make_shared<commons::ecs>();
    auto context = std::make_shared<editor::ui::editor_context>(registry);
    auto parent = registry->create(500);
    auto root = registry->create(300);
    auto child = registry->create(100);
    auto grandchild = registry->create(200);
    registry->get<commons::transform>(root.id)->parent_id = parent.id;
    registry->get<commons::transform>(child.id)->parent_id = root.id;
    registry->get<commons::transform>(grandchild.id)->parent_id = child.id;
    registry->get<commons::transform>(child.id)->set_position({1, 2, 3});
    registry->add<commons::renderer>(child, new commons::model());
    auto renderer = registry->get<commons::renderer>(child.id);
    commons::material material;
    float roughness = .3f;
    material.set_uniform("material.roughness", &roughness);
    renderer->m_modelo->meshes.emplace_back(std::vector<commons::vertex>{{{1, 2, 3}, {0, 1, 0}, {0, 0}}}, std::vector<unsigned>{0}, material);
    registry->add<commons::physics>(child);
    registry->add<commons::camera>(root);
    registry->add<commons::code>(root, "Control.lua");
    registry->get<commons::code>(root.id)->properties.push_back({"player", "entity", child.id});
    context->entity_names[root.id] = "Root";
    context->entity_names[child.id] = "Child";
    context->entity_names[grandchild.id] = "Grandchild";
    context->hidden_entities.insert(child.id);
    context->selected_entity = root.id;
    editor::ui::entity_clipboard clipboard;
    std::string error;
    ASSERT_TRUE(clipboard.copy(context, error)) << error;
    // Copy captures state at Ctrl+C, independently of subsequent source edits.
    roughness = .9f;
    registry->get<commons::transform>(child.id)->set_position({9, 9, 9});
    ASSERT_TRUE(clipboard.paste(context, error)) << error;
    const auto pasted_root = *context->selected_entity;
    EXPECT_NE(pasted_root, root.id);
    EXPECT_EQ(registry->entities.size(), 7u);
    EXPECT_EQ(context->undo_stack.size(), 1u);
    uint32_t pasted_child = 0, pasted_grandchild = 0;
    for (const auto& [id, name] : context->entity_names) {
        if (name == "Child (cópia)") pasted_child = id;
        if (name == "Grandchild (cópia)") pasted_grandchild = id;
    }
    ASSERT_NE(pasted_child, 0u); ASSERT_NE(pasted_grandchild, 0u);
    const auto copied_script = registry->get<commons::code>(pasted_root);
    ASSERT_NE(copied_script, nullptr);
    EXPECT_EQ(std::get<std::uint32_t>(copied_script->properties.front().value), pasted_child);
    EXPECT_EQ(registry->get<commons::transform>(pasted_root)->parent_id, parent.id);
    EXPECT_EQ(registry->get<commons::transform>(pasted_child)->parent_id, pasted_root);
    EXPECT_EQ(registry->get<commons::transform>(pasted_grandchild)->parent_id, pasted_child);
    EXPECT_EQ(registry->get<commons::transform>(pasted_child)->get_position(), (bgui::vec3{1, 2, 3}));
    auto copied_renderer = registry->get<commons::renderer>(pasted_child);
    ASSERT_NE(copied_renderer->m_modelo, renderer->m_modelo);
    EXPECT_FLOAT_EQ(copied_renderer->m_modelo->meshes.front().getMaterial().getUniforme("material.roughness").valor.f, .3f);
    EXPECT_NE(registry->get<commons::physics>(pasted_child)->m_rigid_body, registry->get<commons::physics>(child.id)->m_rigid_body);
    EXPECT_EQ(registry->get<commons::camera>(pasted_root)->m_transform, registry->get<commons::transform>(pasted_root).get());
    EXPECT_TRUE(context->hidden_entities.contains(pasted_child));
    ASSERT_TRUE(context->undo());
    EXPECT_EQ(registry->entities.size(), 4u);
    EXPECT_EQ(context->selected_entity, root.id);
    ASSERT_TRUE(context->redo());
    EXPECT_EQ(registry->entities.size(), 7u);
    EXPECT_EQ(context->selected_entity, pasted_root);
    ASSERT_TRUE(clipboard.paste(context, error));
    EXPECT_EQ(registry->entities.size(), 10u);
}

TEST_F(EditorAssetWorkflowTest, CtrlCCtrlVCopiesObjectsAndRespectsTextModalAndPlayMode) {
    auto registry = std::make_shared<commons::ecs>();
    auto context = std::make_shared<editor::ui::editor_context>(registry);
    auto root = registry->create();
    context->selected_entity = root.id;
    editor::ui::undo_redo_shortcuts_system shortcuts(context);
    auto& io = bgui::get_context();
    io.m_input_map[bgui::input_key::left_control] = bgui::input_action::press;
    io.m_input_map[bgui::input_key::c] = bgui::input_action::press;
    shortcuts.on_update();
    io.m_input_map.erase(bgui::input_key::c);
    shortcuts.on_update();
    io.m_input_map[bgui::input_key::v] = bgui::input_action::press;
    shortcuts.on_update(); shortcuts.on_update();
    EXPECT_EQ(registry->entities.size(), 2u); // Held key cannot paste every frame.
    auto& input = bgui::get_layout().add<bgui::inputbox>("Text", "", .3f);
    bgui::focus_keyboard(input);
    io.m_input_map.erase(bgui::input_key::v); shortcuts.on_update();
    io.m_input_map[bgui::input_key::v] = bgui::input_action::press; shortcuts.on_update();
    EXPECT_EQ(registry->entities.size(), 2u);
    bgui::clear_keyboard_focus();
    auto& modal = bgui::get_layout().add<bgui::modal, bgui::layer::overlay>();
    io.m_input_map.erase(bgui::input_key::v); shortcuts.on_update();
    io.m_input_map[bgui::input_key::v] = bgui::input_action::press; shortcuts.on_update();
    EXPECT_EQ(registry->entities.size(), 2u);
    modal.set_enable(false); context->is_playing = true;
    io.m_input_map.erase(bgui::input_key::v); shortcuts.on_update();
    io.m_input_map[bgui::input_key::v] = bgui::input_action::press; shortcuts.on_update();
    EXPECT_EQ(registry->entities.size(), 2u);
}

TEST_F(EditorAssetWorkflowTest, ProjectRemovalSeparatesRecentListFromDiskAndProtectsActiveProject) {
    namespace fs = std::filesystem;
    fs::create_directories(folder / "project/assets");
    const auto project = folder / "project/project.bengine";
    std::ofstream(project) << R"({"format":"bubble-engine-project","version":1})";
    std::ofstream(folder / "project/assets/keep.txt") << "asset";
    const auto catalog = folder / "recent.cfg";
    const auto other = folder / "other/project.bengine";
    std::ofstream(catalog) << project.string() << '\n' << other.string() << '\n';
    editor::ui::forget_project(catalog, project);
    EXPECT_TRUE(fs::exists(project));
    EXPECT_TRUE(fs::exists(folder / "project/assets/keep.txt"));
    EXPECT_EQ(editor::ui::project_files::read(catalog), other.string() + "\n");
    EXPECT_THROW(editor::ui::erase_project(project, project), std::runtime_error);
    EXPECT_TRUE(fs::exists(project));
    editor::ui::erase_project(project, other);
    EXPECT_FALSE(fs::exists(folder / "project"));
}

TEST_F(EditorAssetWorkflowTest, PrimitivesHaveValidGeometryAndCreationSupportsUndoAndPlayGuard) {
    auto registry = std::make_shared<commons::ecs>();
    auto context = std::make_shared<editor::ui::editor_context>(registry);
    context->project_root = folder;
    ASSERT_EQ(editor::ui::primitive_entities.size(), 5u);
    EXPECT_STREQ(editor::ui::primitive_entities.back().name, "Cápsula");
    for (size_t i = 0; i < editor::ui::primitive_entities.size(); ++i) {
        const auto path = std::filesystem::path(COMMONS_MODEL_ASSET_DIR) / editor::ui::primitive_entities[i].asset;
        std::ifstream source(path, std::ios::binary);
        const std::string original{std::istreambuf_iterator<char>(source), {}};
        EXPECT_EQ(path.extension(), ".bmodel");
        const auto id = editor::ui::create_primitive_entity(context, i,
            [](const auto& asset) { return commons::model::prepare(asset.string()); });
        ASSERT_TRUE(id.has_value());
        EXPECT_EQ(context->selected_entity, id);
        EXPECT_EQ(context->entity_names.at(*id), editor::ui::primitive_entities[i].name);
        const auto renderer = registry->get<commons::renderer>(*id);
        ASSERT_NE(renderer, nullptr);
        EXPECT_FALSE(renderer->m_modelo->meshes.front().getVertices().empty());
        const auto instance_path = std::filesystem::path(renderer->m_modelo->get_source_path());
        EXPECT_NE(instance_path.lexically_normal(), path.lexically_normal());
        EXPECT_EQ(instance_path.parent_path(), (folder / "assets" / "models").lexically_normal());
        EXPECT_TRUE(std::filesystem::is_regular_file(instance_path));
        const auto source_materials = path.parent_path() / (path.stem().string() + ".materials");
        if (std::filesystem::is_directory(source_materials))
            EXPECT_TRUE(std::filesystem::is_directory(
                instance_path.parent_path() / (instance_path.stem().string() + ".materials")));
        std::ifstream after(path, std::ios::binary);
        const std::string unchanged{std::istreambuf_iterator<char>(after), {}};
        EXPECT_EQ(unchanged, original);
        EXPECT_FALSE(renderer->m_modelo->meshes.front().getIndices().empty());
        ASSERT_TRUE(context->undo()); EXPECT_FALSE(registry->is_alive(*id));
        ASSERT_TRUE(context->redo()); EXPECT_TRUE(registry->is_alive(*id));
    }
    const auto first = editor::ui::create_primitive_entity(context, 0,
        [](const auto& asset) { return commons::model::prepare(asset.string()); });
    const auto second = editor::ui::create_primitive_entity(context, 0,
        [](const auto& asset) { return commons::model::prepare(asset.string()); });
    ASSERT_TRUE(first);
    ASSERT_TRUE(second);
    EXPECT_NE(*first, *second);
    const auto first_path = std::filesystem::path(
        registry->get<commons::renderer>(*first)->m_modelo->get_source_path());
    const auto second_path = std::filesystem::path(
        registry->get<commons::renderer>(*second)->m_modelo->get_source_path());
    EXPECT_NE(first_path, second_path);
    const auto count = registry->entities.size();
    context->is_playing = true;
    EXPECT_FALSE(editor::ui::create_primitive_entity(context, 0));
    EXPECT_EQ(registry->entities.size(), count);
}

TEST_F(EditorAssetWorkflowTest, AddEntityMenuOpensOnLeftClick) {
    auto registry = std::make_shared<commons::ecs>();
    auto context = std::make_shared<editor::ui::editor_context>(registry);
    auto& dock = bgui::get_layout().add<bgui::dock>();
    editor::ui::entities_view entities(context);
    entities.build(dock);
    auto* button = find<bgui::button>(dock, [](auto& value) { return value.has_class("entities-add-button"); });
    ASSERT_NE(button, nullptr);
    button->on_released(); bgui::on_update();
    auto* popup = find<bgui::linear>(bgui::get_layout(), [](auto& value) { return value.has_class("editor-context-actions") && value.is_enabled(); });
    ASSERT_NE(popup, nullptr);
    EXPECT_NE(find<bgui::button>(*popup, [](auto& value) { return value.get_label().get_buffer() == "Entidade"; }), nullptr);
    for (const auto& primitive : editor::ui::primitive_entities)
        EXPECT_NE(find<bgui::button>(*popup, [&](auto& value) { return value.get_label().get_buffer() == primitive.name; }), nullptr);
}

TEST_F(EditorAssetWorkflowTest, ClipboardSurvivesSourceRemovalAndPreservesScriptsAndInstances) {
    auto registry = std::make_shared<commons::ecs>();
    auto context = std::make_shared<editor::ui::editor_context>(registry);
    context->project_root = folder;
    auto root = registry->create();
    registry->add<commons::code>(root, "Movement.lua");
    auto code = registry->get<commons::code>(root.id);
    code->asset_root = folder.string();
    code->properties.push_back({"speed", "number", 3.0});
    registry->add<commons::renderer>(root, new commons::model());
    auto original_renderer = registry->get<commons::renderer>(root.id);
    auto geometry = original_renderer->m_modelo;
    geometry->meshes.emplace_back(std::vector<commons::vertex>{}, std::vector<unsigned>{}, commons::material{});
    std::vector<commons::transform> instances(2);
    instances[0].set_position({2, 3, 4});
    geometry->meshes[0].setInstances(std::move(instances));
    context->selected_entity = root.id;
    editor::ui::entity_clipboard clipboard;
    std::string error;
    ASSERT_TRUE(clipboard.copy(context, error)) << error;
    registry->remove(root.id);
    ASSERT_TRUE(clipboard.paste(context, error)) << error;
    const auto copied = *context->selected_entity;
    auto copied_code = registry->get<commons::code>(copied);
    ASSERT_NE(copied_code, nullptr);
    EXPECT_NE(copied_code.get(), code.get());
    EXPECT_EQ(copied_code->file, "Movement.lua");
    EXPECT_EQ(copied_code->arquivoCompleto, (folder / "Movement.lua").string());
    EXPECT_EQ(copied_code->properties, code->properties);
    EXPECT_EQ(copied_code->my_object, copied);
    const auto& copied_instances = registry->get<commons::renderer>(copied)->m_modelo->meshes[0].instances();
    ASSERT_EQ(copied_instances.size(), 2u);
    EXPECT_EQ(copied_instances[0].get_position(), (bgui::vec3{2, 3, 4}));
    EXPECT_NE(copied_instances[0].target, geometry->meshes[0].instances()[0].target);
}

TEST_F(EditorAssetWorkflowTest, PastingAfterParentDeletionDoesNotReparentToAReusedId) {
    auto registry = std::make_shared<commons::ecs>();
    auto context = std::make_shared<editor::ui::editor_context>(registry);
    auto parent = registry->create(1);
    auto root = registry->create(2);
    registry->get<commons::transform>(parent.id)->set_position({10, 0, 0});
    registry->get<commons::transform>(root.id)->set_position({2, 0, 0});
    registry->get<commons::transform>(root.id)->parent_id = parent.id;
    context->selected_entity = root.id;
    editor::ui::entity_clipboard clipboard;
    std::string error;
    ASSERT_TRUE(clipboard.copy(context, error));
    registry->remove(parent.id); registry->remove(root.id);
    ASSERT_TRUE(clipboard.paste(context, error)) << error;
    const auto transform = registry->get<commons::transform>(*context->selected_entity);
    EXPECT_EQ(transform->parent_id, 0u);
    EXPECT_EQ(transform->get_world_position(), (bgui::vec3{12, 0, 0}));
}

TEST_F(EditorAssetWorkflowTest, ProjectDeletionConfirmationRetiresWhenItsManagerIsDestroyed) {
    auto& root = bgui::get_layout();
    auto& manager = root.add<bgui::linear>(bgui::orientation::vertical);
    auto& button = manager.add<editor::ui::context_action_button>("Project", .3f, []() {});
    editor::ui::configure_project_context_menu(button, folder / "project.bengine",
        []() { return std::filesystem::path{}; }, []() {}, []() {}, [](const auto&) {});
    button.open_context(); bgui::on_update();
    auto* popup = find<bgui::linear>(root, [](auto& value) { return value.has_class("editor-context-actions") && value.is_enabled(); });
    ASSERT_NE(popup, nullptr);
    auto* erase = find<bgui::button>(*popup, [](auto& value) { return value.get_label().get_buffer() == "Apagar pasta do disco..."; });
    ASSERT_NE(erase, nullptr);
    erase->on_released(); bgui::on_update();
    ASSERT_NE(find<editor::ui::project_delete_confirmation>(root, [](auto&) { return true; }), nullptr);
    root.remove(&manager);
    bgui::on_update(); bgui::on_update();
    EXPECT_EQ(find<editor::ui::project_delete_confirmation>(root, [](auto&) { return true; }), nullptr);
}

TEST_F(EditorAssetWorkflowTest, ContextMenuOpensWhenRightClickTargetsAChildOfTheProjectCard) {
    auto& root = bgui::get_layout();
    auto& card = root.add<editor::ui::context_action_button>("", .3f, []() {});
    card.get_label().set_enable(false);
    card.style.layout.require_mode(bgui::mode::pixel, bgui::mode::pixel);
    card.style.layout.require_size(320, 88);
    auto& details = card.add<bgui::linear>(bgui::orientation::vertical);
    auto& title = details.add<bgui::button>("Project title", .3f, []() {});
    card.context_options = []() { return editor::ui::context_actions{{"Project action", []() {}}}; };
    bgui::on_update();
    bgui::get_context().m_mouse_position = {title.processed_x() + 5, title.processed_y() + 5};
    bgui::get_context().m_input_map[bgui::input_key::mouse_right] = bgui::input_action::press;
    bgui::on_update(); bgui::on_update();
    EXPECT_NE(find<bgui::button>(root, [](auto& value) { return value.get_label().get_buffer() == "Project action"; }), nullptr);
}

TEST_F(EditorAssetWorkflowTest, FilesAndFoldersShareResponsiveGrid) {
    std::filesystem::create_directory(folder / "assets");
    std::ofstream(folder / "Movement.lua") << "function update() end";
    auto& dock = bgui::get_layout().add<bgui::dock>();
    editor::ui::files_view files(folder);
    files.build(dock);
    bgui::on_update();
    auto* entries = find<bgui::grid>(dock, [](auto& value) { return value.has_class("file-grid"); });
    ASSERT_NE(entries, nullptr);
    auto& children = entries->get_elements()[bgui::layer::base];
    ASSERT_EQ(children.size(), 2u);
    EXPECT_TRUE(children[0]->has_class("file-folder-target"));
    EXPECT_EQ(children[0]->processed_y(), children[1]->processed_y());
    EXPECT_GT(children[1]->processed_x(), children[0]->processed_x());
    EXPECT_EQ(files.folder_at(children[0]->processed_position()), folder / "assets");
}

TEST_F(EditorAssetWorkflowTest, FolderHierarchyRowsFillWidthAndAlternateThemeClasses) {
    std::filesystem::create_directories(folder / "assets" / "nested");
    auto& dock = bgui::get_layout().add<bgui::dock>();
    editor::ui::files_view files(folder);
    files.build(dock);
    bgui::on_update();

    auto* project = find<bgui::tree>(dock, [](auto& item) {
        return item.label().get_buffer() == "Projeto";
    });
    auto* assets = find<bgui::tree>(dock, [](auto& item) {
        return item.label().get_buffer() == "assets";
    });
    auto* nested = find<bgui::tree>(dock, [](auto& item) {
        return item.label().get_buffer() == "nested";
    });
    ASSERT_NE(project, nullptr);
    ASSERT_NE(assets, nullptr);
    EXPECT_EQ(nested, nullptr);
    EXPECT_TRUE(project->header().has_class("editor-hierarchy-row-even"));
    EXPECT_TRUE(assets->header().has_class("editor-hierarchy-row-odd"));

    assets->disclosure().on_released();
    bgui::on_update();
    files.update();
    bgui::on_update();

    project = find<bgui::tree>(dock, [](auto& item) {
        return item.label().get_buffer() == "Projeto";
    });
    assets = find<bgui::tree>(dock, [](auto& item) {
        return item.label().get_buffer() == "assets";
    });
    nested = find<bgui::tree>(dock, [](auto& item) {
        return item.label().get_buffer() == "nested";
    });
    ASSERT_NE(project, nullptr);
    ASSERT_NE(assets, nullptr);
    ASSERT_NE(nested, nullptr);
    EXPECT_EQ(project->header().processed_width(), assets->header().processed_width());
    EXPECT_EQ(assets->header().processed_width(), nested->header().processed_width());
    EXPECT_TRUE(nested->header().has_class("editor-hierarchy-row-even"));
    EXPECT_TRUE(project->header().has_class("editor-hierarchy-row-selected"));
}

#include "loaders/material_asset.hpp"
#include "loaders/editable_model.hpp"

TEST_F(EditorAssetWorkflowTest, ImportsNativeModelAndMaterialWithPortableTextureDependencies) {
    const auto source=folder/"source",project=folder/"project";
    std::filesystem::create_directories(source/"textures");
    std::filesystem::create_directory(project);
    write_test_png(source/"textures/color.png");
    commons::material material;
    material.set_uniform("material.roughness",.23f);
    material.set_texture("tex_albedo",commons::texture{0,(source/"textures/color.png").string()});
    std::filesystem::path material_path;std::string error;
    ASSERT_TRUE(commons::store_material_asset(source/"materials",material,material_path,error)) << error;
    commons::editable_model_data data;
    commons::editable_mesh_data mesh;
    mesh.vertices={{{0,0,0},{0,0,1},{}},{{1,0,0},{0,0,1},{}},{{0,1,0},{0,0,1},{}}};
    mesh.faces={{0,1,2}};
    mesh.material_path=material_path.lexically_relative(source).generic_string();
    data.meshes.push_back(mesh);
    ASSERT_TRUE(commons::save_editable_model(source/"mesh.bmodel",data,error)) << error;
    editor::ui::files_view files(project);
    const auto imported=files.import_file(source/"mesh.bmodel");
    EXPECT_EQ(files.import_file(source/"mesh.bmodel"),imported);
    const auto standalone=files.import_file(material_path);
    EXPECT_EQ(standalone.extension(),".bmat");
    std::filesystem::remove_all(source);
    commons::model loaded(imported.string());
    ASSERT_EQ(loaded.meshes.size(),1u);
    const auto result=loaded.meshes[0].getMaterial();
    EXPECT_FLOAT_EQ(result.getUniforme("material.roughness").valor.f,.23f);
    EXPECT_TRUE(std::filesystem::exists(result.getTextura("tex_albedo").path));
    commons::material standalone_result;
    ASSERT_TRUE(commons::load_material_asset(standalone,standalone_result,error)) << error;
    EXPECT_TRUE(std::filesystem::exists(standalone_result.getTextura("tex_albedo").path));
}

TEST_F(EditorAssetWorkflowTest, CreatesMaterialAndRoutesSelectionWithoutOpeningJson) {
    auto& dock = bgui::get_layout().add<bgui::dock>();
    editor::ui::files_view files(folder);
    std::filesystem::path selected;
    files.set_file_selection_callback([&](const auto& path) { selected = path; });
    files.build(dock);
    auto* actions = find<editor::ui::context_action_surface>(dock, [](auto&) { return true; });
    ASSERT_NE(actions, nullptr);
    actions->open_context();
    bgui::on_update();
    bgui::on_update();
    auto* create = find<bgui::button>(bgui::get_layout(), [](auto& value) {
        return value.get_label().get_buffer() == "Novo material...";
    });
    ASSERT_NE(create, nullptr);
    create->on_released();
    bgui::on_update();
    bgui::on_update();
    auto* name = find<bgui::inputbox>(bgui::get_layout(), [](auto& value) {
        return value.has_class("new-material-name");
    });
    ASSERT_NE(name, nullptr);
    name->set_buffer("Stone");
    auto* confirm = find<bgui::button>(bgui::get_layout(), [](auto& value) {
        return value.has_class("modal-confirm");
    });
    ASSERT_NE(confirm, nullptr);
    confirm->on_released();
    bgui::on_update();

    EXPECT_EQ(selected, folder / "Stone.bmat");
    commons::material material;
    std::string error;
    ASSERT_TRUE(commons::load_material_asset(selected, material, error)) << error;
    EXPECT_FLOAT_EQ(material.getUniforme("material.roughness").valor.f, .5f);
    EXPECT_EQ(find<bgui::window>(dock, [](auto& value) {
        return value.get_title().get_buffer() == "Stone.bmat";
    }), nullptr);
    EXPECT_THROW(editor::ui::create_material_file(folder, folder, "Stone"), std::runtime_error);
    EXPECT_THROW(editor::ui::create_material_file(folder, folder, "../Stone"), std::runtime_error);
}

TEST_F(EditorAssetWorkflowTest, MaterialEditPreservesInlineTextureAndRejectsStaleSave) {
    using namespace editor::ui;
    const auto path = folder / "Paint.bmat";
    const std::string original = R"({
        "format":"bengine-material","version":1,"uniforms":{},
        "textures":{"tex_albedo":{"path":"","filtering":2,"width":1,"height":1,"rgba":"ff0000ff"}}
    })";
    std::ofstream(path) << original;
    commons::material material;
    std::string error;
    ASSERT_TRUE(commons::load_material_asset(path, material, error)) << error;
    material.set_uniform("material.roughness", .27f);
    save_material_file(path, folder, original, encode_material_edit(material, folder, original));

    commons::material saved;
    ASSERT_TRUE(commons::load_material_asset(path, saved, error)) << error;
    EXPECT_FLOAT_EQ(saved.getUniforme("material.roughness").valor.f, .27f);
    const auto texture = saved.getTextura("tex_albedo");
    ASSERT_TRUE(texture.embedded);
    EXPECT_EQ(texture.embedded->m_buffer, (std::vector<unsigned char>{255, 0, 0, 255}));
    EXPECT_EQ(texture.filtering, material.getTextura("tex_albedo").filtering);
    const auto current = project_files::read(path);
    EXPECT_THROW(save_material_file(path, folder, original, original), std::runtime_error);
    EXPECT_EQ(project_files::read(path), current);
}

TEST_F(EditorAssetWorkflowTest, KeepsUnsavedMaterialDraftFromAnOlderTextEditorSession) {
    const auto material = folder / "Old.bmat";
    const auto session = folder / "session.cfg";
    const std::string draft = "{\n  \"unsaved\": true\n}";
    const auto entry = material.string();
    std::ostringstream encoded;
    encoded << std::quoted(entry) << " 1 " << std::quoted(draft) << '\n';
    std::ofstream(material) << "{}";
    std::ofstream(session) << "bengine-session-1\n1\n" << std::quoted(folder.string())
        << '\n' << std::quoted(entry) << '\n' << encoded.str();
    auto& dock = bgui::get_layout().add<bgui::dock>();
    editor::ui::files_view files(folder);
    files.build(dock);
    files.restore_session(session);
    EXPECT_EQ(find<bgui::window>(dock, [](auto& window) {
        return window.get_title().get_buffer().starts_with("Old.bmat");
    }), nullptr);
    ASSERT_TRUE(files.save_session(session));
    EXPECT_NE(editor::ui::project_files::read(session).find(encoded.str()), std::string::npos);
    EXPECT_EQ(editor::ui::project_files::read(material), "{}");
}

TEST_F(EditorAssetWorkflowTest, BlockEditorShortcutsNeverConsumeSceneHistoryOrEntityClipboard) {
    auto context=std::make_shared<editor::ui::editor_context>(std::make_shared<commons::ecs>());
    bool undone=false;context->record_action([&]{undone=true;},[&]{undone=false;});
    auto& blocks=bgui::get_layout().add<bgui::linear>();blocks.type="visual-script-tree";
    bgui::focus_keyboard(blocks);
    editor::ui::undo_redo_shortcuts_system shortcuts(context);
    auto& io=bgui::get_context();std::string clipboard="script clipboard";
    io.m_get_clipboard=[&]{return clipboard;};io.m_set_clipboard=[&](const auto& s){clipboard=s;};
    for(auto key:{bgui::input_key::z,bgui::input_key::c,bgui::input_key::v}) {
        io.m_input_map.clear();shortcuts.on_update();
        io.m_input_map[bgui::input_key::left_control]=bgui::input_action::press;
        io.m_input_map[key]=bgui::input_action::press;shortcuts.on_update();
    }
    EXPECT_FALSE(undone);EXPECT_EQ(context->undo_stack.size(),1u);EXPECT_EQ(clipboard,"script clipboard");
}

TEST(MaterialShaders, ShaderPathsRoundTripThroughMaterialAsset) {
    const auto root = std::filesystem::temp_directory_path() / ("bengine-shader-material-" +
        std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
    commons::material source;
    source.vertex_shader = (root / "shader.vert").string();
    source.fragment_shader = (root / "shader.frag").string();
    std::filesystem::path saved;
    std::string error;
    ASSERT_TRUE(commons::store_material_asset(root / "materials", source, saved, error)) << error;
    commons::material restored;
    ASSERT_TRUE(commons::load_material_asset(saved, restored, error)) << error;
    EXPECT_EQ(restored.vertex_shader, source.vertex_shader);
    EXPECT_EQ(restored.fragment_shader, source.fragment_shader);
    EXPECT_TRUE(source.same_configuration(restored));
    restored.fragment_shader.clear();
    EXPECT_FALSE(source.same_configuration(restored));
    std::filesystem::remove_all(root);
}

TEST(MaterialShaders, EditingExistingMaterialPreservesShaderReferences) {
    commons::material source;
    const auto directory = std::filesystem::temp_directory_path();
    const auto previous = commons::encode_material_asset(source, directory);
    source.fragment_shader = (directory / "effect.frag").string();
    const auto updated = editor::ui::encode_material_edit(source, directory, previous);
    rapidjson::Document data; data.Parse(updated.c_str());
    ASSERT_TRUE(data.HasMember("fragment_shader"));
    EXPECT_STREQ(data["fragment_shader"].GetString(), "effect.frag");
}

TEST_F(EditorAssetWorkflowTest, PrefabPreviewUsesChildGeometryWithoutChangingTheSceneOrHistory) {
    auto registry = std::make_shared<commons::ecs>();
    auto camera = registry->create(); registry->add<commons::camera>(camera);
    auto root = registry->create();
    auto child = registry->create();
    registry->get<commons::transform>(root.id)->set_position({7.f, 0.f, 0.f});
    registry->get<commons::transform>(child.id)->set_parent(root.id, false);
    registry->get<commons::transform>(child.id)->set_position({2.f, 0.f, 0.f});
    registry->add<commons::renderer>(child, new commons::model((std::filesystem::path(COMMONS_MODEL_ASSET_DIR) / "primitive-cube.bmodel").string()));
    auto context = std::make_shared<editor::ui::editor_context>(registry);
    context->project_root = folder;
    context->select_entity(root.id);
    editor::ui::project_persistence_system persistence(registry, camera.id);
    std::string error;
    const auto path = folder / "preview.bobject";
    ASSERT_TRUE(persistence.save_prefab(path.string(), root.id, error)) << error;
    const auto alive = registry->live_entities;
    editor::ui::prefab_drag_preview preview;
    ASSERT_TRUE(preview.load(path, folder, error)) << error;
    ASSERT_FALSE(preview.triangles().empty());
    float low = std::numeric_limits<float>::max(), high = -low;
    for (const auto& face : preview.triangles())
        for (const auto& vertex : face) { low = std::min(low, vertex.x); high = std::max(high, vertex.x); }
    EXPECT_NEAR((low + high) * .5f, 2.f, .001f);
    EXPECT_EQ(registry->live_entities, alive);
    EXPECT_EQ(context->selected_entity, root.id);
    EXPECT_TRUE(context->undo_stack.empty());
    preview.clear();
    EXPECT_TRUE(preview.triangles().empty());
    EXPECT_FALSE(preview.load(folder / "missing.bobject", folder, error));
    EXPECT_TRUE(preview.triangles().empty());
}

TEST_F(EditorAssetWorkflowTest, MovingHudAssetsUpdatesLiveAndSavedReferences) {
    std::filesystem::create_directory(folder/"destination");
    std::ofstream(folder/"game.ttf")<<"font placeholder";
    std::ofstream(folder/"pulse.frag")<<"shader placeholder";
    write_test_png(folder/"icon.png");
    std::ofstream(folder/"hud.scene")<<R"({"image":"icon.png","components":{"hud":{"elements":[{"kind":"image","parent":-1,"font":"game.ttf","image":"icon.png","shader":"pulse.frag"}]}}})";
    auto registry=std::make_shared<commons::ecs>();
    auto context=std::make_shared<editor::ui::editor_context>(registry);
    context->project_root=folder;
    auto entity=registry->create(); registry->add<commons::hud>(entity);
    auto e=registry->get<commons::hud>(entity.id)->add("image","");
    e->font="game.ttf"; e->image="icon.png"; e->shader="pulse.frag";
    editor::ui::files_view files(folder);
    files.set_file_moved_callback([context](const auto& from,const auto& to){editor::ui::relocate_scene_asset(context,from,to);});
    for(const auto name:{"game.ttf","icon.png","pulse.frag"}) files.move_file(folder/name,folder/"destination");
    EXPECT_EQ(e->font,"destination/game.ttf"); EXPECT_EQ(e->image,"destination/icon.png"); EXPECT_EQ(e->shader,"destination/pulse.frag");
    rapidjson::Document scene; scene.Parse(editor::ui::project_files::read(folder/"hud.scene").c_str());
    ASSERT_FALSE(scene.HasParseError());
    const auto& saved=scene["components"]["hud"]["elements"][0];
    EXPECT_STREQ(saved["font"].GetString(),"destination/game.ttf");
    EXPECT_STREQ(saved["image"].GetString(),"destination/icon.png");
    EXPECT_STREQ(saved["shader"].GetString(),"destination/pulse.frag");
    EXPECT_STREQ(scene["image"].GetString(),"icon.png");
}

TEST_F(EditorAssetWorkflowTest, ListModeKeepsFilesAndCanReturnToThumbnailGrid) {
    write_test_png(folder / "color.png");
    std::ofstream(folder / "script.lua") << "return {}";
    auto& dock = bgui::get_layout().add<bgui::dock>();
    editor::ui::files_view files(folder);
    std::filesystem::path selected;
    files.set_file_selection_callback([&](const auto& file) { selected = file; });
    files.build(dock);
    auto* tile = find<bgui::button>(dock, [](auto& item) { return item.get_tooltip() == "color.png"; });
    ASSERT_NE(tile, nullptr);
    tile->on_released();
    bgui::on_update();
    files.update();
    EXPECT_EQ(selected, folder / "color.png");
    auto toggle = [&] {
        auto* button = find<bgui::button>(dock, [](auto& item) { return item.has_class("file-view-toggle"); });
        ASSERT_NE(button, nullptr);
        button->on_released();
        bgui::on_update();
        files.update();
    };
    toggle();
    EXPECT_EQ(selected, folder / "color.png");
    auto* selected_row = find<bgui::button>(dock, [](auto& item) { return item.get_tooltip() == "color.png"; });
    ASSERT_NE(selected_row, nullptr);
    ASSERT_TRUE(selected_row->style.visual.background.normal.has_value());
    EXPECT_FLOAT_EQ(selected_row->style.visual.background.normal->b, .42f);
    EXPECT_EQ(find<bgui::grid>(dock, [](auto& item) { return item.has_class("file-image-grid"); }), nullptr);
    EXPECT_NE(find<bgui::text>(dock, [](auto& item) { return item.get_buffer() == "color.png"; }), nullptr);
    EXPECT_NE(find<bgui::text>(dock, [](auto& item) { return item.get_buffer() == "script.lua"; }), nullptr);
    toggle();
    EXPECT_NE(find<bgui::grid>(dock, [](auto& item) { return item.has_class("file-image-grid"); }), nullptr);
}

TEST_F(EditorAssetWorkflowTest, CommandSearchFiltersAndExecutesFirstMatchingAction) {
    auto& modal = bgui::get_layout().add<bgui::modal>();
    auto& search = modal.add<editor::ui::command_search>();
    int executed = 0;
    auto& undo = modal.add<bgui::button>("Undo", .30f, [&] { executed = 1; });
    auto& layout = modal.add<bgui::button>("Layout: Standard", .30f, [&] { executed = 2; });
    search.add_command(undo);
    search.add_command(layout);
    search.set_buffer("LAYOUT");
    search.on_update();
    EXPECT_FALSE(undo.is_enabled());
    EXPECT_TRUE(layout.is_enabled());
    search.m_enter_func(search.get_buffer());
    bgui::on_update();
    EXPECT_EQ(executed, 2);
    search.set_buffer("missing");
    search.m_enter_func(search.get_buffer());
    bgui::on_update();
    EXPECT_EQ(executed, 2);
    search.set_buffer("");
    search.on_update();
    EXPECT_TRUE(undo.is_enabled());
}
