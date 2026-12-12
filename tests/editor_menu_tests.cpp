#include "editor_feature_test_support.hpp"
#include <gtest/gtest.h>
#include <glad.h>
#define GLFW_INCLUDE_NONE
#include "editor_ui.hpp"
#include "files_view.hpp"
#include "game_view.hpp"
#include "components_view.hpp"
#include "animation_view.hpp"
#include "undo_redo_shortcuts_system.hpp"
#include <elem/button.hpp>
#include <elem/checkbox.hpp>
#include <elem/field.hpp>
#include <elem/icon.hpp>
#include <elem/inputbox.hpp>
#include <elem/window.hpp>
#include <components/camera.hpp>
#include <components/transform.hpp>
#include <chrono>
#include <cstdlib>
#include <filesystem>
#include <functional>

namespace {
class counting_panel final : public editor::ui::editor_panel {
public:
    void build(bgui::dock&) override { ++build_count; }
    void update() override { ++update_count; }

    int build_count{0};
    int update_count{0};
};

template<class T, class Predicate>
T* find(bgui::element& root, Predicate predicate) {
    if (auto* item = dynamic_cast<T*>(&root); item && predicate(*item))
        return item;
    if (auto* layout = root.as_layout())
        for (auto& [layer, children] : layout->get_elements())
            for (auto& child : children)
                if (auto* result = find<T>(*child, predicate))
                    return result;
    return nullptr;
}

class EditorMenuTest : public testing::Test {
protected:
    scoped_editor_features features{false};
    bgui::scoped_interface ui_scope;
    std::shared_ptr<commons::ecs> registry = std::make_shared<commons::ecs>();
    std::shared_ptr<editor::ui::editor_context> context =
        std::make_shared<editor::ui::editor_context>(registry);
    bgui::linear& root = bgui::get_layout().add<bgui::linear>();
    bgui::menu_bar& menu = root.add<bgui::menu_bar>(root);
    bgui::linear& scene_toolbar = root.add<bgui::linear>(bgui::orientation::horizontal);
    bgui::linear& side_bar = root.add<bgui::linear>(bgui::orientation::vertical);
    bgui::dock& dock = root.add<bgui::dock>();
    bgui::dock& model_dock = root.add<bgui::dock>();
    bgui::dock& management_dock = root.add<bgui::dock>();
    editor::ui::ui_persistence_system ui_persistence;
    editor::ui::project_persistence_system persistence{registry, 0};
    editor::ui::editor_ui editor{
        dock,
        model_dock,
        management_dock,
        menu,
        side_bar,
        ui_persistence,
        persistence,
        registry,
        "project.bengine",
        "/tmp/bengine-build"
    };

    void SetUp() override {
        bgui::get_context().m_input_map.clear();
        bgui::get_context().m_size = {1200, 800};
        bgui::set_global_scale(1.f);
        editor.set_editor_context(context);
        editor.set_runtime_controls_parent(scene_toolbar);
        root.add<editor::ui::undo_redo_shortcuts_system>(context);
    }
    void TearDown() override { bgui::set_global_scale(1.f); }
    void click(const std::string& label) {
        auto* button = find<bgui::button>(bgui::get_layout(), [&](auto& item) {
            return item.get_label().get_buffer() == label;
        });
        ASSERT_NE(button, nullptr) << label;
        button->on_pressed();
        button->on_released();
        bgui::on_update();
    }
};
}

TEST_F(EditorMenuTest, ViewZoomActionsChangeTheGlobalInterfaceScale) {
    click("Zoom In     Ctrl +");
    EXPECT_FLOAT_EQ(bgui::get_global_scale(), 1.1f);
    click("Zoom Out    Ctrl -");
    EXPECT_FLOAT_EQ(bgui::get_global_scale(), 1.f);
    click("Zoom In     Ctrl +");
    click("Actual Size (100%)    Ctrl 0");
    EXPECT_FLOAT_EQ(bgui::get_global_scale(), 1.f);
}

TEST_F(EditorMenuTest, PanelsMenuRunsRegisteredAddAction) {
    editor.add_panel_action("Auxiliary Panel", [this] {
        if (!editor.focus_panel("Auxiliary Panel"))
            dock.add_window("Auxiliary Panel", bgui::dock_area::right);
        editor.focus_panel("Auxiliary Panel");
    });

    click("Panels");
    click("Auxiliary Panel");

    EXPECT_NE(find<bgui::window>(dock, [](auto& window) {
        return window.get_title().get_buffer() == "Auxiliary Panel";
    }), nullptr);
}

TEST_F(EditorMenuTest, RegisteredPanelsStartHiddenAndCanBeReopenedFromMenu) {
    editor.add_panel_action("Auxiliary Panel", [this] {
        if (!editor.focus_panel("Auxiliary Panel"))
            dock.add_window("Auxiliary Panel", bgui::dock_area::right);
        editor.focus_panel("Auxiliary Panel");
    });

    editor.ensure_panel_actions();
    auto* panel = find<bgui::window>(dock, [](auto& window) {
        return window.get_title().get_buffer() == "Auxiliary Panel";
    });
    ASSERT_NE(panel, nullptr);
    EXPECT_FALSE(panel->is_enabled());

    click("Panels");
    click("Auxiliary Panel");
    EXPECT_TRUE(panel->is_enabled());

    ASSERT_TRUE(dock.remove_window(panel));
    click("Panels");
    click("Auxiliary Panel");
    panel = find<bgui::window>(dock, [](auto& window) {
        return window.get_title().get_buffer() == "Auxiliary Panel";
    });
    ASSERT_NE(panel, nullptr);
    EXPECT_TRUE(panel->is_enabled());
}

TEST(UIPersistence, ClosedOptionalPanelsRemainHiddenAfterReload) {
    namespace fs = std::filesystem;
    const auto directory = fs::temp_directory_path() /
        ("bengine-panel-state-" +
            std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
    fs::create_directories(directory);
    struct cleanup {
        fs::path path;
        ~cleanup() {
            std::error_code ignored;
            fs::remove_all(path, ignored);
        }
    } cleanup_directory{directory};
    const auto layout_path = directory / "layout.cfg";

    {
        bgui::scoped_interface scope;
        auto& dock = bgui::get_layout().add<bgui::dock>();
        dock.add_window("Scene");
        auto& game = dock.add_window("Game");
        auto& debug = dock.add_window("Debug");
        auto& profiler = dock.add_window("Profiler");
        ASSERT_TRUE(dock.remove_window(&game));
        ASSERT_TRUE(dock.remove_window(&debug));
        ASSERT_TRUE(dock.remove_window(&profiler));
        editor::ui::ui_persistence_system persistence;
        std::string error;
        ASSERT_TRUE(persistence.save(layout_path.string(), error)) << error;
    }

    {
        bgui::scoped_interface scope;
        auto& dock = bgui::get_layout().add<bgui::dock>();
        auto& scene = dock.add_window("Scene");
        auto& game = dock.add_window("Game");
        auto& debug = dock.add_window("Debug");
        auto& profiler = dock.add_window("Profiler");
        editor::ui::ui_persistence_system persistence;
        std::string error;
        ASSERT_TRUE(persistence.load(layout_path.string(), error)) << error;
        EXPECT_TRUE(scene.is_enabled());
        EXPECT_FALSE(game.is_enabled());
        EXPECT_FALSE(debug.is_enabled());
        EXPECT_FALSE(profiler.is_enabled());
    }
}

TEST_F(EditorMenuTest, WorkspaceModeSelectsItsOwnDock) {
    const auto sidebar_theme = bgui::load_theme(
        (std::filesystem::path(BENGINE_REPOSITORY_ROOT) /
            "commons/assets/themes/editor-visual.cfg").string());
    ASSERT_TRUE(sidebar_theme.classes.contains("workspace-mode-button"));
    ASSERT_TRUE(sidebar_theme.classes.contains("workspace-mode-button-selected"));
    ASSERT_TRUE(sidebar_theme.classes.contains("workspace-mode-icon"));
    ASSERT_TRUE(sidebar_theme.classes.contains("workspace-mode-icon-selected"));
    ASSERT_TRUE(side_bar.style.layout.padding.has_value());
    EXPECT_EQ(side_bar.style.layout.padding->x, 0);
    EXPECT_EQ(side_bar.style.layout.padding->z, 0);
    auto* file_button = find<bgui::button>(menu, [](auto& button) {
        return button.get_label().get_buffer() == "File";
    });
    ASSERT_NE(file_button, nullptr);
    bgui::on_update();
    EXPECT_GE(file_button->processed_x(), 14);
    ASSERT_TRUE(file_button->style.layout.margin.has_value());
    EXPECT_EQ(file_button->style.layout.margin->x, 14);
    EXPECT_EQ(file_button->style.layout.margin->z, 0);
    std::size_t workspace_button_count = 0;
    for (const auto& entry : side_bar.get_elements()) {
        for (const auto& child : entry.second) {
            auto* button = dynamic_cast<bgui::button*>(child.get());
            if (!button)
                continue;

            ++workspace_button_count;
            EXPECT_TRUE(button->get_label().get_buffer().empty());
            EXPECT_FALSE(button->get_label().is_enabled());
            EXPECT_NE(find<bgui::icon>(
                *button,
                [](const auto&) { return true; }
            ), nullptr);
            ASSERT_TRUE(button->style.layout.align.has_value());
            EXPECT_EQ(
                (*button->style.layout.align)[0],
                bgui::alignment::center
            );
            EXPECT_EQ(
                (*button->style.layout.align)[1],
                bgui::alignment::center
            );
            ASSERT_TRUE(button->style.layout.margin.has_value());
            EXPECT_EQ(button->style.layout.margin->x, 0);
            EXPECT_EQ(button->style.layout.margin->z, 0);
            EXPECT_TRUE(button->has_class("workspace-mode-button"));
            EXPECT_EQ(button->has_class("workspace-mode-button-selected"),
                button->id == "workspace-mode-0");
            auto* icon = find<bgui::icon>(*button, [](const auto&) { return true; });
            ASSERT_NE(icon, nullptr);
            EXPECT_EQ(icon->has_class("workspace-mode-icon-selected"),
                button->id == "workspace-mode-0");
        }
    }
    EXPECT_EQ(workspace_button_count, 4u);

    EXPECT_TRUE(dock.is_enabled());
    EXPECT_FALSE(model_dock.is_enabled());
    EXPECT_FALSE(management_dock.is_enabled());

    editor.set_workspace_mode(editor::ui::editor_workspace_mode::model_editing);
    EXPECT_FALSE(dock.is_enabled());
    EXPECT_TRUE(model_dock.is_enabled());
    auto* selected_mode = find<bgui::button>(side_bar, [](auto& button) { return button.id == "workspace-mode-1"; });
    ASSERT_NE(selected_mode, nullptr);
    EXPECT_TRUE(selected_mode->has_class("workspace-mode-button-selected"));
    auto* previously_selected_mode = find<bgui::button>(side_bar, [](auto& button) {
        return button.id == "workspace-mode-0";
    });
    ASSERT_NE(previously_selected_mode, nullptr);
    EXPECT_FALSE(previously_selected_mode->has_class("workspace-mode-button-selected"));
    EXPECT_FALSE(management_dock.is_enabled());

    editor.set_workspace_mode(
        editor::ui::editor_workspace_mode::scene_management
    );
    EXPECT_FALSE(dock.is_enabled());
    EXPECT_FALSE(model_dock.is_enabled());
    EXPECT_TRUE(management_dock.is_enabled());

    editor.set_workspace_mode(editor::ui::editor_workspace_mode::editor);
    EXPECT_TRUE(dock.is_enabled());
    EXPECT_FALSE(model_dock.is_enabled());
    EXPECT_FALSE(management_dock.is_enabled());
}

TEST_F(EditorMenuTest, SavedProjectExitsWithoutOpeningSaveConfirmation) {
    auto camera = registry->create();
    registry->add<commons::camera>(camera);
    editor::ui::project_persistence_system project(registry, camera.id);
    const auto path = std::filesystem::weakly_canonical(std::filesystem::temp_directory_path()) /
        ("bengine-exit-" + std::to_string(std::chrono::steady_clock::now()
            .time_since_epoch().count()) + ".bengine");
    std::string error;
    ASSERT_TRUE(project.save(path.string(), error)) << error;
    editor::ui::editor_ui ui(
        dock,
        model_dock,
        management_dock,
        menu,
        side_bar,
        ui_persistence,
        project,
        registry,
        path.string(),
        "/tmp/bengine-build"
    );
    bool exited = false;
    ui.set_exit_callback([&]() { exited = true; });
    ui.confirm_exit();
    EXPECT_TRUE(exited);
    exited = false;
    registry->get<commons::transform>(camera.id)->set_position({3.f, 0.f, 0.f});
    ui.confirm_exit();
    EXPECT_FALSE(exited);
    auto* confirm = find<bgui::button>(bgui::get_layout(), [](auto& item) {
        return item.get_label().get_buffer() == "Save and Exit" && item.is_enabled();
    });
    ASSERT_NE(confirm, nullptr);
    click("Save and Exit");
    EXPECT_TRUE(exited);
    EXPECT_FALSE(project.has_unsaved_changes(path.string()));
    std::filesystem::remove(path);
    auto scene = path;
    scene.replace_extension(".scene");
    std::filesystem::remove(scene);
}

TEST(EditorCommandsTest, DispatchesHistoryAndColliderCommands) {
    auto context = std::make_shared<editor::ui::editor_context>(
        std::make_shared<commons::ecs>()
    );
    editor::ui::editor_commands commands(context);
    int undo_count = 0;
    int redo_count = 0;
    context->record_action(
        [&]() { ++undo_count; },
        [&]() { ++redo_count; }
    );

    EXPECT_TRUE(commands.execute(editor::ui::editor_command::undo));
    EXPECT_TRUE(commands.execute(editor::ui::editor_command::redo));
    EXPECT_EQ(undo_count, 1);
    EXPECT_EQ(redo_count, 1);
    EXPECT_FALSE(context->show_colliders);
    EXPECT_TRUE(commands.execute(editor::ui::editor_command::toggle_colliders));
    EXPECT_TRUE(context->show_colliders);
}

TEST(PanelManagerTest, OwnsPanelsAndForwardsUpdates) {
    bgui::scoped_interface ui_scope;
    auto& dock = bgui::get_layout().add<bgui::dock>();
    editor::ui::panel_manager panels(dock);

    auto& panel = panels.add<counting_panel>();
    EXPECT_EQ(panel.build_count, 1);
    EXPECT_EQ(panel.update_count, 0);

    panels.update();
    EXPECT_EQ(panel.update_count, 1);
}

TEST(GameViewTest, PreviewsRuntimeCameraWhileTheRuntimeIsRunning) {
    bgui::scoped_interface ui_scope;
    auto registry = std::make_shared<commons::ecs>();
    auto editor_camera = registry->create(1);
    registry->add<commons::camera>(editor_camera);
    auto game_camera = registry->create(2);
    registry->add<commons::camera>(game_camera);
    auto context = std::make_shared<editor::ui::editor_context>(registry);
    context->editor_camera_entity = editor_camera.id;
    auto& dock = bgui::get_layout().add<bgui::dock>();
    editor::ui::game_view panel(context);
    panel.build(dock);

    EXPECT_TRUE(panel.needs_camera_render(game_camera.id));
    EXPECT_FALSE(panel.needs_camera_render(editor_camera.id));
    auto* window = find<bgui::window>(dock, [](auto& value) {
        return value.get_title().get_buffer() == "Game";
    });
    ASSERT_NE(window, nullptr);
    EXPECT_TRUE(window->is_enabled());

    context->is_playing = true;
    panel.update();
    EXPECT_TRUE(window->is_enabled());
    EXPECT_TRUE(panel.needs_camera_render(game_camera.id));

    context->is_playing = false;
    panel.update();
    EXPECT_TRUE(window->is_enabled());
    EXPECT_TRUE(panel.needs_camera_render(game_camera.id));
    window->set_enable(false);
    panel.update();
    EXPECT_FALSE(window->is_enabled());
    EXPECT_FALSE(panel.needs_camera_render(game_camera.id));
}

TEST(GameViewTest, ClosingDockedGamePanelStopsUpdates) {
    bgui::scoped_interface ui_scope;
    auto registry = std::make_shared<commons::ecs>();
    auto camera = registry->create();
    registry->add<commons::camera>(camera);
    auto context = std::make_shared<editor::ui::editor_context>(registry);
    auto& dock = bgui::get_layout().add<bgui::dock>();
    editor::ui::game_view panel(context);
    panel.build(dock);
    auto* window = find<bgui::window>(dock, [](auto& value) {
        return value.get_title().get_buffer() == "Game";
    });
    ASSERT_NE(window, nullptr);
    ASSERT_TRUE(panel.needs_camera_render(camera.id));

    bgui::on_update();
    ASSERT_TRUE(dock.remove_window(window));
    panel.update();
    bgui::on_update();
    EXPECT_FALSE(panel.needs_camera_render(camera.id));
}

TEST_F(EditorMenuTest, UnsavedProjectRequiresConfirmationAndCancelKeepsEditorOpen) {
    bool exited = false;
    editor.set_exit_callback([&]() { exited = true; });
    editor.confirm_exit();
    EXPECT_FALSE(exited);
    click("Cancel");
    EXPECT_FALSE(exited);
    editor.confirm_exit();
    click("Discard and Exit");
    EXPECT_TRUE(exited);
}

TEST_F(EditorMenuTest, LayoutPresetsDockPanelsInTheirExpectedRegions) {
    dock.add_window("Scene", bgui::dock_area::left);
    dock.add_window("Hierarchy", bgui::dock_area::center);
    dock.add_window(editor::ui::tr("Arquivos"), bgui::dock_area::right);
    dock.add_window("Debug", bgui::dock_area::right);
    dock.add_window("Game", bgui::dock_area::bottom);
    dock.add_window("Inspector", bgui::dock_area::right);
    dock.add_window("Profiler", bgui::dock_area::right);
    click("Layout: Wide Scene");
    auto configuration = dock.get_configuration();
    EXPECT_FLOAT_EQ(configuration.left_ratio, .20f);
    EXPECT_FLOAT_EQ(configuration.right_ratio, .34f);
    for (const auto& window : configuration.windows) {
        EXPECT_FALSE(window.floating);
        if (window.title == "Scene") EXPECT_EQ(window.area, bgui::dock_area::center);
        if (window.title == "Hierarchy") EXPECT_EQ(window.area, bgui::dock_area::left);
        if (window.title == editor::ui::tr("Arquivos")) EXPECT_EQ(window.area, bgui::dock_area::bottom);
    }
    ASSERT_EQ(configuration.tab_groups.size(), 3u);
    EXPECT_EQ(configuration.tab_groups[1].windows, (std::vector<std::string>{"Scene", "Game"}));
    EXPECT_EQ(configuration.tab_groups[2].windows, (std::vector<std::string>{"Inspector", "Profiler"}));
    EXPECT_EQ(configuration.tab_groups.front().windows, (std::vector<std::string>{editor::ui::tr("Arquivos"), "Debug"}));
    click("Layout: Standard");
    EXPECT_FLOAT_EQ(dock.get_configuration().left_ratio, .22f);
}

TEST_F(EditorMenuTest, EditorCameraActionOpensSettingsModalAndAppliesProjection) {
    auto entity = registry->create();
    registry->add<commons::camera>(entity);
    auto camera = registry->get<commons::camera>(entity.id);
    context->editor_camera_entity = entity.id;
    auto& components = editor.add_panel<editor::ui::components_view>(context);
    auto* inspector = find<bgui::window>(dock, [](auto& window) {
        return window.get_title().get_buffer() == "Inspector";
    });
    ASSERT_NE(inspector, nullptr);
    auto& other = dock.add_window("Other", bgui::dock_area::right);
    dock.merge_window_as_tab(*inspector, other);

    click("Editor Camera...");

    EXPECT_EQ(context->selected_entity, entity.id);
    const auto configuration = dock.get_configuration();
    ASSERT_EQ(configuration.tab_groups.size(), 1u);
    EXPECT_EQ(configuration.tab_groups.front().active, "Inspector");
    components.update();
    EXPECT_NE(find<bgui::field>(dock, [](auto& field) {
        return field.get_label().get_buffer() == "Field of View";
    }), nullptr);

    auto* camera_modal = find<bgui::modal>(bgui::get_layout(), [](auto& modal) {
        return find<bgui::text>(modal, [](auto& text) {
            return text.get_buffer() == "Editor Camera Settings";
        }) != nullptr;
    });
    ASSERT_NE(camera_modal, nullptr);
    auto* fov = find<bgui::field>(*camera_modal, [](auto& field) {
        return field.get_label().get_buffer() == "Field of View";
    });
    ASSERT_NE(fov, nullptr);
    fov->get_inputbox().set_buffer("200");
    click("Apply");
    EXPECT_FLOAT_EQ(camera->config.fov, 75.f);
    EXPECT_NE(find<bgui::modal>(bgui::get_layout(), [](auto& modal) {
        return find<bgui::text>(modal, [](auto& text) {
            return text.get_buffer() == "Editor Camera Settings";
        }) != nullptr;
    }), nullptr);

    fov->get_inputbox().set_buffer("90");
    const auto set_camera_field = [camera_modal](const std::string& label, const std::string& value) {
        auto* field = find<bgui::field>(*camera_modal, [&](auto& item) {
            return item.get_label().get_buffer() == label;
        });
        ASSERT_NE(field, nullptr) << label;
        field->get_inputbox().set_buffer(value);
    };
    set_camera_field("Near Clip", "0.2");
    set_camera_field("Far Clip", "500");
    set_camera_field("Orthographic Scale", "10");
    auto* orthographic = find<bgui::checkbox>(*camera_modal, [](auto& item) {
        return item.get_label().get_buffer() == "Orthographic";
    });
    ASSERT_NE(orthographic, nullptr);
    orthographic->on_clicked();
    click("Apply");
    EXPECT_FLOAT_EQ(camera->config.fov, 90.f);
    EXPECT_FLOAT_EQ(camera->config.corte_curto, 0.2f);
    EXPECT_FLOAT_EQ(camera->config.corte_longo, 500.f);
    EXPECT_FLOAT_EQ(camera->config.scale, 10.f);
    EXPECT_TRUE(camera->config.flag_orth);
    EXPECT_TRUE(context->undo());
    EXPECT_FLOAT_EQ(camera->config.fov, 75.f);
    EXPECT_FLOAT_EQ(camera->config.corte_curto, 0.1f);
    EXPECT_FLOAT_EQ(camera->config.corte_longo, 300.f);
    EXPECT_FLOAT_EQ(camera->config.scale, 5.f);
    EXPECT_FALSE(camera->config.flag_orth);
}

TEST_F(EditorMenuTest, PreferencesApplyGridAndNavigationValues) {
    click("Editor Preferences...");
    auto* grid = find<bgui::checkbox>(bgui::get_layout(), [](auto&) { return true; });
    ASSERT_NE(grid, nullptr);
    grid->on_clicked();
    auto* speed = find<bgui::inputbox>(bgui::get_layout(), [](auto& item) {
        return item.get_buffer() == "5";
    });
    ASSERT_NE(speed, nullptr);
    speed->set_buffer("18");
    for (const auto& [previous, replacement] : std::array{
            std::pair{"3", "4"}, std::pair{"0.15", "0.3"},
            std::pair{"0.8", "1.5"}, std::pair{"12", "20"}}) {
        auto* input = find<bgui::inputbox>(bgui::get_layout(), [&](auto& item) {
            return item.get_buffer() == previous;
        });
        ASSERT_NE(input, nullptr) << previous;
        input->set_buffer(replacement);
    }
    click("Apply");
    EXPECT_FALSE(context->preferences.show_grid);
    EXPECT_FLOAT_EQ(context->preferences.movement_speed, 18.f);
    EXPECT_FLOAT_EQ(context->preferences.sprint_multiplier, 4.f);
    EXPECT_FLOAT_EQ(context->preferences.mouse_sensitivity, .3f);
    EXPECT_FLOAT_EQ(context->preferences.zoom_sensitivity, 1.5f);
    EXPECT_FLOAT_EQ(context->preferences.smoothing_speed, 20.f);
}

TEST_F(EditorMenuTest, InvalidPreferencesKeepPreviousValuesAndCanBeCorrected) {
    click("Editor Preferences...");
    auto* speed = find<bgui::inputbox>(bgui::get_layout(), [](auto& item) {
        return item.get_buffer() == "5";
    });
    ASSERT_NE(speed, nullptr);
    speed->set_buffer("nan");
    click("Apply");
    EXPECT_FLOAT_EQ(context->preferences.movement_speed, 5.f);
    speed->set_buffer("101");
    click("Apply");
    EXPECT_FLOAT_EQ(context->preferences.movement_speed, 5.f);
    speed->set_buffer("10");
    click("Apply");
    EXPECT_FLOAT_EQ(context->preferences.movement_speed, 10.f);
}

TEST_F(EditorMenuTest, CancelDoesNotApplyAndResetNavigationRestoresDefaults) {
    context->preferences.movement_speed = 25.f;
    click("Editor Preferences...");
    click("Reset Navigation");
    click("Cancel");
    EXPECT_FLOAT_EQ(context->preferences.movement_speed, 25.f);
    click("Editor Preferences...");
    click("Reset Navigation");
    click("Apply");
    EXPECT_FLOAT_EQ(context->preferences.movement_speed, 5.f);
    EXPECT_TRUE(context->preferences.valid());
}

TEST(EditorPreferencesTest, EveryNavigationValueRejectsNonFiniteAndOutOfRangeValues) {
    editor::ui::editor_preferences preferences;
    EXPECT_TRUE(preferences.valid());
    const std::array fields{&preferences.movement_speed, &preferences.sprint_multiplier,
        &preferences.mouse_sensitivity, &preferences.zoom_sensitivity,
        &preferences.smoothing_speed};
    for (auto* field : fields) {
        const float previous = *field;
        for (const float invalid : {-1.f, 0.f, 101.f, INFINITY, NAN}) {
            *field = invalid;
            EXPECT_FALSE(preferences.valid());
        }
        *field = previous;
    }
}

TEST_F(EditorMenuTest, ResetUiRestoresStandardLayoutAndScaleWithoutClosingDocuments) {
    dock.add_window("Scene", bgui::dock_area::left);
    dock.add_window("open.lua", bgui::dock_area::right);
    click("Layout: Wide Scene");
    click("Zoom In     Ctrl +");
    click("Reset UI");
    const auto configuration = dock.get_configuration();
    EXPECT_FLOAT_EQ(bgui::get_global_scale(), 1.f);
    EXPECT_FLOAT_EQ(configuration.left_ratio, .22f);
    EXPECT_FLOAT_EQ(configuration.right_ratio, .31f);
    ASSERT_EQ(configuration.windows.size(), 2u);
    for (const auto& window : configuration.windows) {
        EXPECT_FALSE(window.floating);
        if (window.title == "Scene") EXPECT_EQ(window.area, bgui::dock_area::center);
    }
}


TEST_F(EditorMenuTest, F3AndViewMenuShareColliderVisibilityWithoutRepeatToggling) {
    EXPECT_FALSE(context->show_colliders);
    bgui::get_context().m_input_map[bgui::input_key::f3] = bgui::input_action::press;
    bgui::on_update(); EXPECT_TRUE(context->show_colliders);
    bgui::get_context().m_input_map[bgui::input_key::f3] = bgui::input_action::repeat;
    bgui::on_update(); EXPECT_TRUE(context->show_colliders);
    bgui::get_context().m_input_map[bgui::input_key::f3] = bgui::input_action::release;
    bgui::on_update();
    click("Show/Hide Colliders    F3");
    EXPECT_FALSE(context->show_colliders);
    bgui::get_context().m_input_map[bgui::input_key::f3] = bgui::input_action::press;
    bgui::on_update(); EXPECT_TRUE(context->show_colliders);
}

TEST(EditorExportTest, BuildOutputDirectoryDoesNotReplaceEngineSourceDirectory) {
    bgui::scoped_interface ui_scope;
    const auto temporary = std::filesystem::weakly_canonical(std::filesystem::temp_directory_path()) /
        ("bengine menu export " + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
    std::filesystem::create_directories(temporary);
    const auto output = temporary / "output";
    const auto project = temporary / "project.bengine";
    const char* cache = std::getenv(
#ifdef _WIN32
        "LOCALAPPDATA"
#else
        "XDG_CACHE_HOME"
#endif
    );
    const auto cache_root = cache && *cache ? std::filesystem::path(cache) : std::filesystem::weakly_canonical(std::filesystem::temp_directory_path());
    const auto key = std::string(BENGINE_REPOSITORY_ROOT) + "|" + project.string() + "|" + output.string() + "|windows";
    const auto workspace = cache_root / "cpp-bengine/game-builds" / std::to_string(std::hash<std::string>{}(key));
    std::filesystem::create_directories(workspace / "editor-build-windows.progress");
    auto registry = std::make_shared<commons::ecs>();
    auto camera = registry->create(); registry->add<commons::camera>(camera);
    auto& root = bgui::get_layout().add<bgui::linear>();
    auto& menu = root.add<bgui::menu_bar>(root);
    auto& side_bar = root.add<bgui::linear>(bgui::orientation::vertical);
    auto& dock = root.add<bgui::dock>();
    auto& model_dock = root.add<bgui::dock>();
    auto& management_dock = root.add<bgui::dock>();
    editor::ui::ui_persistence_system ui;
    editor::ui::project_persistence_system persistence(registry, camera.id);
    editor::ui::editor_ui editor(
        dock,
        model_dock,
        management_dock,
        menu,
        side_bar,
        ui,
        persistence,
        registry,
        project.string(),
        temporary / "build"
    );
    const auto click = [&](const std::string& label) {
        auto* button = find<bgui::button>(bgui::get_layout(), [&](auto& item) {
            return item.get_label().get_buffer() == label;
        });
        ASSERT_NE(button, nullptr) << label;
        button->on_pressed(); button->on_released(); bgui::on_update();
    };
    click("Build"); click("Export Game");
    auto* windows_target = find<bgui::button>(bgui::get_layout(), [](auto& item) {
        return item.id == "export-target-windows";
    });
    ASSERT_NE(windows_target, nullptr);
    windows_target->on_pressed(); windows_target->on_released(); bgui::on_update();
    EXPECT_TRUE(windows_target->has_class("export-target-card-selected"));
    auto* linux_target = find<bgui::button>(bgui::get_layout(), [](auto& item) {
        return item.id == "export-target-linux";
    });
    ASSERT_NE(linux_target, nullptr);
    EXPECT_FALSE(linux_target->has_class("export-target-card-selected"));
    auto* input = find<bgui::inputbox>(bgui::get_layout(), [&](auto& item) {
        return item.get_buffer() == (temporary / "build/exports").lexically_normal().string();
    });
    ASSERT_NE(input, nullptr);
    input->set_buffer(output.string()); input->m_enter_func(output.string());
    click("Export");
    auto* status = find<bgui::text>(bgui::get_layout(), [](auto& item) {
        return item.get_buffer().find("Could not create build progress file") != std::string::npos;
    });
    EXPECT_NE(status, nullptr);
    EXPECT_TRUE(std::filesystem::is_regular_file(project)); // Current scene was saved.
    EXPECT_FALSE(std::filesystem::exists(output)); // No logs/build files in the output.
    std::filesystem::remove_all(workspace);
    std::filesystem::remove_all(temporary);
}

TEST_F(EditorMenuTest, ExportModalOffersOptionalSingleExecutableAndRuntimeTemplate) {
    click("Build");click("Export Game");
    auto* linux_target = find<bgui::button>(bgui::get_layout(), [](auto& item) {
        return item.id == "export-target-linux";
    });
    ASSERT_NE(linux_target, nullptr);
    EXPECT_TRUE(linux_target->has_class("export-target-card-selected"));
    auto* windows_target = find<bgui::button>(bgui::get_layout(), [](auto& item) {
        return item.id == "export-target-windows";
    });
    ASSERT_NE(windows_target, nullptr);
    EXPECT_FALSE(windows_target->has_class("export-target-card-selected"));
    auto* compact=find<bgui::checkbox>(bgui::get_layout(),[](auto& item){
        return item.get_label().get_buffer().find("Single executable")!=std::string::npos;
    });
    ASSERT_NE(compact,nullptr);EXPECT_FALSE(compact->checked());
    compact->on_clicked();bgui::on_update();
    EXPECT_TRUE(compact->checked());
    auto* template_input=find<bgui::inputbox>(bgui::get_layout(),[](auto& item){return item.get_buffer().empty();});
    ASSERT_NE(template_input,nullptr);
}

TEST(EditorProjectManager, ContextMenuSeparatesRemovingFromListAndDeletingFolder) {
    bgui::scoped_interface ui_scope;
    namespace fs = std::filesystem;
    const auto folder = fs::temp_directory_path() / ("bengine-project-menu-" +
        std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
    fs::create_directories(folder / "Example");
    struct cleanup {
        fs::path previous, folder;
        ~cleanup() { fs::current_path(previous); std::error_code error; fs::remove_all(folder, error); }
    } cleanup{fs::current_path(), folder};
    fs::current_path(folder);
    const auto project = folder / "Example/project.bengine";
    std::ofstream(project) << R"({"format":"bubble-engine-project","version":1})";
    std::ofstream("editor-recent-projects.cfg") << project.string() << '\n';
    auto registry = std::make_shared<commons::ecs>();
    auto& root = bgui::get_layout();
    auto& menu = root.add<bgui::menu_bar>(root);
    auto& side_bar = root.add<bgui::linear>(bgui::orientation::vertical);
    auto& dock = root.add<bgui::dock>();
    auto& model_dock = root.add<bgui::dock>();
    auto& management_dock = root.add<bgui::dock>();
    editor::ui::ui_persistence_system ui_persistence;
    editor::ui::project_persistence_system persistence(registry, 0);
    editor::ui::editor_ui editor(
        dock,
        model_dock,
        management_dock,
        menu,
        side_bar,
        ui_persistence,
        persistence,
        registry,
        "other.bengine",
        folder
    );
    auto* manager = find<bgui::modal>(root, [](auto& value) {
        return find<bgui::text>(value, [](auto& text) { return text.get_buffer() == "Project Manager"; });
    });
    ASSERT_NE(manager, nullptr);
    manager->set_enable(true);
    auto* row = find<bgui::button>(*manager, [&](auto& value) {
        return value.get_label().get_buffer().find(project.string()) != std::string::npos;
    });
    ASSERT_NE(row, nullptr);
    bgui::get_context().m_size = {1200, 800};
    bgui::on_update();
    bgui::get_context().m_mouse_position = {row->processed_x() + 6, row->processed_y() + 6};
    bgui::get_context().m_input_map[bgui::input_key::mouse_right] = bgui::input_action::press;
    bgui::on_update(); bgui::on_update();
    auto* popup = find<bgui::linear>(root, [](auto& value) { return value.has_class("editor-context-actions") && value.is_enabled(); });
    ASSERT_NE(popup, nullptr);
    auto* remove = find<bgui::button>(*popup, [](auto& value) { return value.get_label().get_buffer() == "Remover da lista"; });
    auto* erase = find<bgui::button>(*popup, [](auto& value) { return value.get_label().get_buffer() == "Apagar pasta do disco..."; });
    ASSERT_NE(remove, nullptr); ASSERT_NE(erase, nullptr);
    remove->on_released(); bgui::get_context().m_input_map.clear(); bgui::on_update();
    EXPECT_TRUE(fs::exists(project));
    std::ifstream input("editor-recent-projects.cfg");
    EXPECT_TRUE(std::string(std::istreambuf_iterator<char>(input), {}).empty());
    EXPECT_FALSE(row->is_enabled());
}

#include "editor_workspace.hpp"

TEST(EditorWorkflow, RestoresSelectionModesCameraAndInspector) {
    bgui::scoped_interface ui_scope;
    const auto root = std::filesystem::temp_directory_path() /
        ("bubble-workflow-" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
    std::filesystem::create_directories(root);
    auto registry = std::make_shared<commons::ecs>();
    auto entity = registry->create();
    registry->add<commons::camera>(entity);
    auto context = std::make_shared<editor::ui::editor_context>(registry);
    context->editor_camera_entity = entity.id;
    context->selected_entity = entity.id;
    context->workspace_mode = 3;
    context->model_selection = 3;
    context->model_view_mode = 2;
    context->orbital_view = true;
    context->model_orbital_view = true;
    context->inspector_sections["Camera"] = false;
    auto camera = registry->get<commons::camera>(entity.id);
    camera->config.atmosphere_zenith = {.2f, .3f, .4f};
    editor::ui::ui_persistence_system persistence;
    editor::ui::editor_workspace workspace(persistence, context);
    workspace.set_project_file(root / "test.bengine");
    editor::ui::files_view files(root / "test.bengine");
    std::string error;
    ASSERT_TRUE(workspace.save_workspace(files, error)) << error;
    context->selected_entity.reset(); context->workspace_mode = 0;
    context->model_selection = 0; context->model_view_mode = 0; context->orbital_view = false; context->model_orbital_view = false;
    context->inspector_sections.clear();
    camera->config.atmosphere_zenith = {};
    ASSERT_TRUE(workspace.load_workspace(files, error)) << error;
    EXPECT_EQ(context->selected_entity, entity.id);
    EXPECT_EQ(context->workspace_mode, 3);
    EXPECT_EQ(context->model_selection, 3);
    EXPECT_EQ(context->model_view_mode, 2);
    EXPECT_TRUE(context->orbital_view);
    EXPECT_TRUE(context->model_orbital_view);
    EXPECT_FALSE(context->inspector_sections.at("Camera"));
    EXPECT_EQ(camera->config.atmosphere_zenith, (bgui::vec3{.2f,.3f,.4f}));
    std::ofstream(root / ".editor-workflow.json") << "{invalid";
    EXPECT_FALSE(workspace.load_workspace(files, error));
    EXPECT_FALSE(error.empty());
    std::filesystem::remove_all(root);
}

#include "model_editor_view.hpp"
#include "model_rig_edit.hpp"

TEST(ModelEditorLayout, PlacesIconToolsOverPreviewAndKeepsPrimitivesInSidebar) {
    bgui::scoped_interface ui_scope;
    bgui::get_context().m_size = {1000, 700};
    auto registry = std::make_shared<commons::ecs>();
    auto context = std::make_shared<editor::ui::editor_context>(registry);
    auto& dock = bgui::get_layout().add<bgui::dock>();
    dock.style.layout.require_mode(bgui::mode::match_parent, bgui::mode::match_parent);
    editor::ui::model_editor_view panel(context);
    panel.build(dock);
    bgui::on_update();
    auto* primitive = find<bgui::button>(dock, [](auto& item) {
        return item.get_label().get_buffer() == editor::ui::tr("Cubo");
    });
    ASSERT_NE(primitive, nullptr);
    auto* extrude = find<bgui::button>(dock, [](auto& button) { return button.get_tooltip() == editor::ui::tr("Extrudar face (E)"); });
    ASSERT_NE(extrude, nullptr);
    auto* image = find<bgui::image>(dock, [](auto& image) { return image.has_class("model-editor-preview"); });
    ASSERT_NE(image, nullptr);
    EXPECT_GE(primitive->processed_x(), image->processed_x() + image->processed_width());
    EXPECT_GE(extrude->processed_x(), image->processed_x());
    EXPECT_GE(extrude->processed_y(), image->processed_y());
    EXPECT_LE(extrude->processed_x() + extrude->processed_width(), image->processed_x() + image->processed_width());
    for (const auto* label : {"Objeto", "Faces", "Vértices", "Arestas", "Sólido", "Material", "Render"}) {
        auto* button = find<bgui::button>(dock, [label](auto& item) {
            return item.get_tooltip() == editor::ui::tr(label);
        });
        ASSERT_NE(button, nullptr) << label;
        EXPECT_GE(button->processed_y(), image->processed_y());
        EXPECT_LE(button->processed_y() + button->processed_height(), image->processed_y() + image->processed_height());
        EXPECT_FALSE(button->get_label().is_enabled());
        EXPECT_NE(find<bgui::icon>(*button, [](auto&) { return true; }), nullptr);
        EXPECT_GE(button->processed_x(), image->processed_x());
        EXPECT_LE(button->processed_x() + button->processed_width(), image->processed_x() + image->processed_width());
    }
    EXPECT_GT(image->processed_height(), 200);
    bgui::get_context().m_mouse_position = {extrude->processed_x() + 10, extrude->processed_y() + 10};
    bgui::on_update();
    EXPECT_EQ(bgui::get_mouse_target(), extrude);
    EXPECT_FALSE(editor::ui::viewport_owns_mouse(image));
    auto* vertices = find<bgui::button>(dock, [](auto& item) { return item.get_tooltip() == editor::ui::tr("Vértices"); });
    ASSERT_NE(vertices, nullptr);
    auto& io = bgui::get_context();
    io.m_mouse_position = {vertices->processed_x() + 10, vertices->processed_y() + 10};
    io.m_input_map[bgui::input_key::mouse_left] = bgui::input_action::press;
    bgui::on_update();
    io.m_input_map[bgui::input_key::mouse_left] = bgui::input_action::release;
    bgui::on_update();
    bgui::on_update();
    EXPECT_EQ(context->model_selection, int(editor::ui::model_selection_mode::vertices));
    for (const float scale : {1.f, 1.5f}) {
        bgui::set_global_scale(scale);
        io.m_size = {900, 700};
        bgui::on_update();
        bgui::on_update();
        for (const auto* label : {"Objeto", "Faces", "Vértices", "Arestas", "Sólido", "Material", "Render"}) {
            auto* button = find<bgui::button>(dock, [label](auto& item) { return item.get_tooltip() == editor::ui::tr(label); });
            ASSERT_NE(button, nullptr);
            EXPECT_GE(button->processed_x(), image->processed_x());
            EXPECT_GE(button->processed_y(), image->processed_y());
            EXPECT_LE(button->processed_x() + button->processed_width(), image->processed_x() + image->processed_width());
            EXPECT_LE(button->processed_y() + button->processed_height(), image->processed_y() + image->processed_height());
        }
    }
}

TEST(FilesContextMenu, OpensOnLeftClickAndRetiresWithSurface) {
    bgui::scoped_interface ui_scope;
    auto& io = bgui::get_context();
    io.m_size = {800, 600};
    io.m_input_map.clear();
    auto& surface = bgui::get_layout().add<editor::ui::context_action_surface>(bgui::orientation::vertical);
    surface.style.layout.require_size(400, 300);
    surface.receives_input(true);
    surface.context_options = [] { return editor::ui::context_actions{{"New file", [] {}}}; };
    bgui::on_update();
    io.m_mouse_position = {surface.processed_x() + 20, surface.processed_y() + 20};
    io.m_input_map[bgui::input_key::mouse_left] = bgui::input_action::press;
    bgui::on_update();
    io.m_input_map[bgui::input_key::mouse_left] = bgui::input_action::release;
    bgui::on_update();
    bgui::on_update();
    auto* popup = find<editor::ui::action_popup>(bgui::get_layout(), [](auto&) { return true; });
    ASSERT_NE(popup, nullptr);
    EXPECT_TRUE(popup->is_enabled());
    bgui::get_layout().remove(&surface);
    bgui::on_update();
    bgui::on_update();
    EXPECT_EQ(find<editor::ui::action_popup>(bgui::get_layout(), [](auto&) { return true; }), nullptr);
}

TEST(ModelEditorSelection, UiFramesFollowLiveGeometryAndClearRemovedComponents) {
    bgui::scoped_interface ui_scope;
    bgui::get_context().m_size = {1000, 700};
    auto registry = std::make_shared<commons::ecs>();
    auto context = std::make_shared<editor::ui::editor_context>(registry);
    context->project_root = std::filesystem::temp_directory_path() /
        ("model-panel-" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
    auto first = registry->create();
    auto ancestor = registry->create();
    auto parent = registry->create();
    auto ancestor_transform = registry->get<commons::transform>(ancestor.id);
    auto parent_transform = registry->get<commons::transform>(parent.id);
    ancestor_transform->set_position({7.f, 4.f, -3.f});
    parent_transform->set_rotation({30.f, 0.f, 0.f});
    parent_transform->set_scale({2.f, 3.f, 1.f});
    ASSERT_TRUE(parent_transform->set_parent(ancestor.id, false));
    auto model_transform = registry->get<commons::transform>(first.id);
    model_transform->set_position({1.f, 2.f, 0.f});
    ASSERT_TRUE(model_transform->set_parent(parent.id, false));
    auto second = registry->create();
    const std::vector<commons::vertex> vertices{
        {{-1.f,-1.f,0.f}, {}, {}}, {{1.f,-1.f,0.f}, {}, {}}, {{0.f,1.f,0.f}, {}, {}}
    };
    auto make_model = [&vertices](int count) {
        auto model = std::make_unique<commons::model>();
        for (int i = 0; i < count; ++i)
            model->meshes.emplace_back(vertices, std::vector<unsigned int>{0,1,2}, commons::material{});
        return model;
    };
    std::filesystem::create_directories(context->project_root);
    const auto native = context->project_root / "triangle.bmodel";
    commons::editable_model_data geometry;
    geometry.meshes.push_back({vertices, {{0, 1, 2}}});
    std::string save_error;
    ASSERT_TRUE(commons::save_editable_model(native, geometry, save_error)) << save_error;
    registry->add<commons::renderer>(first, new commons::model(native.string()));
    registry->add<commons::renderer>(second, make_model(2).release());
    context->entity_names[first.id] = "Triângulo em cena";
    context->entity_names[second.id] = "Outro objeto";
    auto& dock = bgui::get_layout().add<bgui::dock>();
    editor::ui::model_editor_view panel(context);
    panel.build(dock);
    context->selected_entity = first.id;
    bgui::on_update();
    bgui::on_update();
    EXPECT_NE(find<bgui::text>(dock, [](auto& text) { return text.get_buffer() == "Triângulo em cena"; }), nullptr);
    EXPECT_NE(find<bgui::text>(dock, [](auto& text) { return text.get_buffer() == "Malha 1/1"; }), nullptr);
    auto* image = find<bgui::image>(dock, [](auto& image) { return image.has_class("model-editor-preview"); });
    ASSERT_NE(image, nullptr);
    const auto first_preview = image->get_texture().m_buffer;
    EXPECT_FALSE(first_preview.empty());
    const auto before_parent_move = panel.preview_camera().position;
    ancestor_transform->move({3.f, 0.f, 0.f});
    bgui::on_update();
    EXPECT_NEAR(panel.preview_camera().position.x - before_parent_move.x, 3.f, .001f);
    // Drag the existing gizmo's projected X axis, then save the changed mesh.
    const auto matrix = panel.preview_camera().projMatriz * panel.preview_camera().viewMatrix *
        model_transform->get_world_model_matrix();
    const auto screen = [&](bgui::vec3 p) {
        const auto clip = matrix*glm::vec4(p.x,p.y,p.z,1.f);
        return bgui::vec2{image->processed_x()+(clip.x/clip.w*.5f+.5f)*image->processed_width(),
            image->processed_y()+(.5f-clip.y/clip.w*.5f)*image->processed_height()};
    };
    const auto pivot = screen({0.f,-1.f/3.f,0.f});
    const auto unit = screen({1.f,-1.f/3.f,0.f}) - pivot;
    const auto direction = unit / std::sqrt(unit.x * unit.x + unit.y * unit.y);
    auto& io = bgui::get_context();
    io.m_input_map.clear();
    io.m_mouse_position = {int(pivot.x+direction.x*50), int(pivot.y+direction.y*50)};
    bgui::on_update();
    io.m_input_map[bgui::input_key::g] = bgui::input_action::press;
    io.m_input_map[bgui::input_key::mouse_left] = bgui::input_action::press;
    bgui::on_update();
    io.m_mouse_position = {int(pivot.x+direction.x*70), int(pivot.y+direction.y*70)};
    bgui::on_update();
    io.m_input_map.clear();
    bgui::on_update();
    auto* save = find<bgui::button>(dock, [](auto& button) {
        return button.get_label().get_buffer() == editor::ui::tr("Salvar .bmodel");
    });
    ASSERT_NE(save, nullptr);
    editor::ui::undo_redo_shortcuts_system shortcuts(
        std::make_shared<editor::ui::editor_commands>(context),
        [&](bool redo) { return panel.handle_history_shortcut(redo); },
        [&](editor::ui::model_shortcut action) {
            switch (action) {
                case editor::ui::model_shortcut::copy: panel.copy_selection(); break;
                case editor::ui::model_shortcut::paste: panel.paste_selection(); break;
                case editor::ui::model_shortcut::save: panel.save(); break;
                case editor::ui::model_shortcut::extract: panel.request_extract(); break;
            }
            return true;
        });
    const auto shortcut = [&](bgui::input_key key) {
        io.m_input_map[bgui::input_key::right_control] = bgui::input_action::press;
        io.m_input_map[key] = bgui::input_action::press;
        shortcuts.on_update();
        shortcuts.on_update();
        io.m_input_map.clear();
        shortcuts.on_update();
    };
    io.m_input_map[bgui::input_key::left_control] = bgui::input_action::press;
    io.m_input_map[bgui::input_key::z] = bgui::input_action::press;
    shortcuts.on_update();
    io.m_input_map.clear();
    shortcuts.on_update();
    EXPECT_NE(find<bgui::text>(dock, [](auto& text) { return text.get_buffer() == "Malha 1/1"; }), nullptr);
    save->on_released();
    bgui::on_update();
    commons::editable_model_data reverted;
    ASSERT_TRUE(commons::load_editable_model(native, reverted, save_error)) << save_error;
    ASSERT_EQ(reverted.meshes[0].vertices.size(), vertices.size());
    for (std::size_t i = 0; i < vertices.size(); ++i)
        EXPECT_EQ(reverted.meshes[0].vertices[i].position, vertices[i].position);
    io.m_input_map[bgui::input_key::left_control] = bgui::input_action::press;
    io.m_input_map[bgui::input_key::left_shift] = bgui::input_action::press;
    io.m_input_map[bgui::input_key::z] = bgui::input_action::press;
    shortcuts.on_update();
    io.m_input_map.clear();
    save->on_released();
    bgui::on_update();
    bgui::on_update();
    const auto saved_path = registry->get<commons::renderer>(first.id)->m_modelo->get_source_path();
    EXPECT_EQ(std::filesystem::path(saved_path), native);
    commons::editable_model_data saved;
    std::string error;
    ASSERT_TRUE(commons::load_editable_model(saved_path, saved, error)) << error;
    ASSERT_EQ(saved.meshes.size(), 1u);
    EXPECT_GT(saved.meshes[0].vertices[2].position.x, vertices[2].position.x + .01f);
    EXPECT_NEAR(saved.meshes[0].vertices[2].position.y, vertices[2].position.y, .001f);
    EXPECT_EQ(model_transform->get_position(), (bgui::vec3{1.f, 2.f, 0.f}));

    context->model_selection = static_cast<int>(editor::ui::model_selection_mode::edges);
    auto low = screen(saved.meshes[0].vertices.front().position);
    auto high = low;
    for (const auto& vertex : saved.meshes[0].vertices) {
        const auto point = screen(vertex.position);
        low = {std::min(low.x, point.x), std::min(low.y, point.y)};
        high = {std::max(high.x, point.x), std::max(high.y, point.y)};
    }
    const auto over_model = [] {
        const auto* target = bgui::get_mouse_target();
        return target && target->has_class("model-editor-viewport-input");
    };
    io.m_mouse_position = {int(low.x) - 8, int(low.y) - 8};
    bgui::on_update();
    ASSERT_TRUE(over_model());
    io.m_input_map[bgui::input_key::mouse_left] = bgui::input_action::press;
    bgui::on_update();
    io.m_mouse_position = {int(high.x) + 8, int(high.y) + 8};
    bgui::on_update();
    io.m_input_map.clear();
    bgui::on_update();
    ASSERT_NE(find<bgui::text>(dock, [](auto& text) {
        return text.get_buffer() == "Elementos selecionados: 3";
    }), nullptr);
    ASSERT_TRUE(over_model());
    shortcut(bgui::input_key::c);
    shortcut(bgui::input_key::v);
    shortcut(bgui::input_key::e);
    bgui::on_update();
    auto* export_modal = find<bgui::modal>(bgui::get_layout(), [](auto&) { return true; });
    ASSERT_NE(export_modal, nullptr);
    auto* confirm_export = find<bgui::button>(*export_modal, [](auto& button) {
        return button.has_class("modal-confirm");
    });
    ASSERT_NE(confirm_export, nullptr);
    confirm_export->on_released();
    bgui::on_update();
    commons::editable_model_data exported;
    ASSERT_TRUE(commons::load_editable_model(
        context->project_root / "assets/models/triangle_parts/triangle-malha-1.bmodel", exported, error)) << error;
    ASSERT_EQ(exported.meshes.size(), 1u);
    EXPECT_EQ(exported.meshes.front().faces.size(), 2u);
    ASSERT_TRUE(commons::load_editable_model(native, saved, error)) << error;
    EXPECT_EQ(saved.meshes.front().faces.size(), 1u);
    shortcut(bgui::input_key::s);
    ASSERT_TRUE(commons::load_editable_model(native, saved, error)) << error;
    EXPECT_EQ(saved.meshes.front().faces.size(), 2u);
    EXPECT_EQ(saved.meshes.front().vertices.size(), 6u);
    ASSERT_TRUE(panel.handle_history_shortcut(false));
    shortcut(bgui::input_key::s);
    ASSERT_TRUE(commons::load_editable_model(native, saved, error)) << error;
    EXPECT_EQ(saved.meshes.front().faces.size(), 1u);

    // Reselect the original triangle for the deletion check.
    io.m_mouse_position = {int(low.x) - 8, int(low.y) - 8};
    bgui::on_update();
    io.m_input_map[bgui::input_key::mouse_left] = bgui::input_action::press;
    bgui::on_update();
    io.m_mouse_position = {int(high.x) + 8, int(high.y) + 8};
    bgui::on_update();
    io.m_input_map.clear();
    bgui::on_update();
    io.m_input_map[bgui::input_key::delete_key] = bgui::input_action::press;
    bgui::on_update();
    io.m_input_map.clear();
    bgui::on_update();
    save->on_released();
    bgui::on_update();
    ASSERT_TRUE(commons::load_editable_model(native, saved, error)) << error;
    ASSERT_EQ(saved.meshes.size(), 1u);
    EXPECT_TRUE(saved.meshes[0].faces.empty());
    ASSERT_TRUE(panel.handle_history_shortcut(false));
    save->on_released();
    bgui::on_update();
    ASSERT_TRUE(commons::load_editable_model(native, saved, error)) << error;
    EXPECT_EQ(saved.meshes[0].faces.size(), 1u);
    context->selected_entity = second.id;
    bgui::on_update();
    EXPECT_NE(find<bgui::text>(dock, [](auto& text) { return text.get_buffer() == "Outro objeto"; }), nullptr);
    EXPECT_NE(find<bgui::text>(dock, [](auto& text) { return text.get_buffer() == "Malha 1/2"; }), nullptr);
    std::vector<bgui::tree*> groups;
    std::function<void(bgui::element&)> collect = [&](bgui::element& element) {
        if (auto* tree=dynamic_cast<bgui::tree*>(&element); tree && tree->has_class("model-mesh-section")) groups.push_back(tree);
        if (auto* layout=element.as_layout()) for (auto& [layer,children] : layout->get_elements()) for (auto& child : children) collect(*child);
    };
    collect(dock);
    ASSERT_EQ(groups.size(),2u);
    EXPECT_FALSE(groups[0]->is_expanded());
    groups[0]->set_expanded(true);
    auto* metallic=find<bgui::field>(*groups[0],[](auto& field) { return field.get_label().get_buffer()=="Metallic"; });
    ASSERT_NE(metallic,nullptr);
    metallic->get_inputbox().m_enter_func("0.8");
    auto renderer=registry->get<commons::renderer>(second.id);
    EXPECT_FLOAT_EQ(commons::pbr_value(renderer->m_modelo->meshes[0].getMaterial(),commons::pbr_factors[0]),.8f);
    EXPECT_FLOAT_EQ(commons::pbr_value(renderer->m_modelo->meshes[1].getMaterial(),commons::pbr_factors[0]),0.f);
    ASSERT_TRUE(context->undo());
    EXPECT_FLOAT_EQ(commons::pbr_value(renderer->m_modelo->meshes[0].getMaterial(),commons::pbr_factors[0]),0.f);
    const unsigned char bytes[]{137,80,78,71,13,10,26,10,0,0,0,13,73,72,68,82,0,0,0,1,0,0,0,1,8,6,0,0,0,31,21,196,137,0,0,0,11,73,68,65,84,120,156,99,248,15,4,0,9,251,3,253,251,94,107,43,0,0,0,0,73,69,78,68,174,66,96,130};
    const auto texture_path=context->project_root/"texture.png";
    { std::ofstream out(texture_path,std::ios::binary); out.write(reinterpret_cast<const char*>(bytes),sizeof(bytes)); }
    auto* texture_input=find<bgui::inputbox>(*groups[0],[](auto& input) { return input.has_class("material-texture-path") && input.get_buffer().empty(); });
    ASSERT_NE(texture_input,nullptr);
    texture_input->m_enter_func(texture_path.string());
    EXPECT_EQ(renderer->m_modelo->meshes[0].getMaterial().getTextura("tex_albedo").path,texture_path.string());
    EXPECT_TRUE(renderer->m_modelo->meshes[1].getMaterial().getTextura("tex_albedo").path.empty());
    ASSERT_TRUE(context->undo());
    EXPECT_TRUE(renderer->m_modelo->meshes[0].getMaterial().getTextura("tex_albedo").path.empty());
    auto* material_input=find<bgui::inputbox>(*groups[0],[](auto& input) { return input.has_class("material-asset-path"); });
    ASSERT_NE(material_input,nullptr);
    commons::material reusable=renderer->m_modelo->meshes[0].getMaterial();
    reusable.set_uniform("material.roughness",.29f);
    std::filesystem::path reusable_path;
    ASSERT_TRUE(commons::store_material_asset(context->project_root/"materials",reusable,reusable_path,error)) << error;
    material_input->m_enter_func(reusable_path.string());
    EXPECT_FLOAT_EQ(renderer->m_modelo->meshes[0].getMaterial().getUniforme("material.roughness").valor.f,.29f);
    ASSERT_TRUE(context->undo());
    // Navigation switches independently from mesh selection and ignores text entry.
    io.m_mouse_position={image->processed_x()+image->processed_width()/2,
        image->processed_y()+image->processed_height()/2};
    bgui::on_update();
    io.m_input_map[bgui::input_key::o]=bgui::input_action::press;
    bgui::on_update();
    EXPECT_TRUE(context->orbital_view);
    bgui::on_update();
    EXPECT_TRUE(context->orbital_view);
    io.m_input_map.clear(); bgui::on_update();
    const auto orbit_eye=panel.preview_camera().position;
    io.m_input_map[bgui::input_key::mouse_right]=bgui::input_action::press;
    bgui::on_update();
    io.m_mouse_position.x+=30;
    bgui::on_update();
    EXPECT_NE(panel.preview_camera().position,orbit_eye);
    io.m_input_map.clear(); bgui::on_update();
    io.m_input_map[bgui::input_key::o]=bgui::input_action::press;
    bgui::on_update();
    EXPECT_FALSE(context->orbital_view);
    io.m_input_map.clear(); bgui::on_update();
    const auto normal_eye=panel.preview_camera().position;
    const auto normal_view=panel.preview_camera().viewMatrix;
    io.m_input_map[bgui::input_key::mouse_right]=bgui::input_action::press;
    bgui::on_update();
    io.m_mouse_position.x+=30;
    bgui::on_update();
    EXPECT_EQ(panel.preview_camera().position,normal_eye);
    EXPECT_NE(panel.preview_camera().viewMatrix,normal_view);
    io.m_input_map.clear();
    registry->remove<commons::renderer>(second.id);
    bgui::on_update();
    EXPECT_NE(find<bgui::text>(dock, [](auto& text) { return text.get_buffer() == "Nenhum modelo"; }), nullptr);
    std::filesystem::remove_all(context->project_root);
    context->selected_entity.reset();
    bgui::on_update();
    EXPECT_NE(find<bgui::text>(dock, [](auto& text) { return text.get_buffer() == "Nenhum objeto selecionado"; }), nullptr);
}

TEST(EditorInvisibleControllers, ShortcutsNeverEmitCornerQuads) {
    bgui::scoped_interface ui_scope;
    auto context = std::make_shared<editor::ui::editor_context>(std::make_shared<commons::ecs>());
    editor::ui::undo_redo_shortcuts_system history(context);
    bgui::draw_data data;
    history.style.visual.visible = true;
    history.set_final_rect(0, 0, 100, 100);
    history.get_requires(&data);
    EXPECT_TRUE(data.m_quad_requires.empty());
}

TEST_F(EditorMenuTest, PlayDispatchesAfterClickAndAllowsRetryAfterFailure) {
    std::function<void()> pending;
    editor.set_load_dispatcher([&](auto action) { pending = std::move(action); });
    int calls = 0;
    editor.set_play_state_callback([&](bool playing, std::string& error) {
        EXPECT_TRUE(playing);
        ++calls;
        error = "snapshot failed";
        return false;
    });
    auto* play = find<bgui::button>(bgui::get_layout(), [](auto& item) {
        return item.has_class("runtime-play-button");
    });
    ASSERT_NE(play, nullptr);
    EXPECT_EQ(play->get_parent(), &scene_toolbar);
    EXPECT_EQ(find<bgui::button>(menu, [](auto& item) {
        return item.has_class("runtime-play-button");
    }), nullptr);
    for (int attempt = 1; attempt <= 2; ++attempt) {
        play->on_pressed();
        play->on_released();
        bgui::on_update();
        ASSERT_TRUE(pending);
        EXPECT_EQ(calls, attempt - 1);
        EXPECT_FALSE(play->is_enabled());
        auto action = std::move(pending);
        action();
        EXPECT_EQ(calls, attempt);
        EXPECT_TRUE(play->is_enabled());
    }
}

TEST_F(EditorMenuTest, PlayStopsWhenRuntimeExitsIndependently) {
    bool playing = false;
    int stop_requests = 0;
    editor.set_play_state_callback([&](bool should_play, std::string&) {
        playing = should_play;
        if (!should_play) ++stop_requests;
        return true;
    });
    editor.set_runtime_running_callback([](std::string&) { return false; });

    auto* play = find<bgui::button>(bgui::get_layout(), [](auto& item) {
        return item.has_class("runtime-play-button");
    });
    ASSERT_NE(play, nullptr);

    play->on_pressed();
    play->on_released();
    bgui::on_update();
    ASSERT_TRUE(playing);

    bgui::on_update();
    EXPECT_FALSE(playing);
    EXPECT_EQ(stop_requests, 1);
}

TEST(EditorProjectTransition, KeepsUnsavedChangesAndReopensPickerAfterDeferredFailure) {
    namespace fs = std::filesystem;
    const auto folder = fs::temp_directory_path() / ("bengine-project-transition-" +
        std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
    fs::create_directories(folder);
    struct cleanup_folder {
        fs::path path;
        ~cleanup_folder() { std::error_code ignored; fs::remove_all(path, ignored); }
    } cleanup{folder};
    const auto active = folder / "active.bengine";
    const auto broken = folder / "broken.scene";
    std::ofstream(broken) << "{";

    bgui::scoped_interface ui;
    auto registry = std::make_shared<commons::ecs>();
    auto camera = registry->create();
    registry->add<commons::camera>(camera);
    editor::ui::project_persistence_system persistence(registry, camera.id);
    std::string error;
    ASSERT_TRUE(persistence.save(active.string(), error)) << error;

    auto& root = bgui::get_layout();
    auto& menu = root.add<bgui::menu_bar>(root);
    auto& side = root.add<bgui::linear>();
    auto& dock = root.add<bgui::dock>();
    auto& models = root.add<bgui::dock>();
    auto& management = root.add<bgui::dock>();
    editor::ui::ui_persistence_system layout;
    editor::ui::editor_ui editor(dock, models, management, menu, side, layout, persistence,
        registry, active.string(), folder);
    std::function<void()> pending;
    editor.set_load_dispatcher([&](auto task) { pending = std::move(task); });

    auto* picker = find<bgui::modal>(root, [](auto& modal) {
        return find<bgui::text>(modal, [](auto& text) { return text.get_buffer() == "Project Manager"; });
    });
    ASSERT_NE(picker, nullptr);
    picker->set_enable(true);
    auto* input = find<bgui::inputbox>(*picker, [&](auto& item) { return item.get_buffer() == active.string(); });
    auto* open = find<bgui::button>(*picker, [](auto& item) { return item.get_label().get_buffer() == "Open"; });
    ASSERT_NE(input, nullptr);
    ASSERT_NE(open, nullptr);
    input->set_buffer(broken.string());
    const auto click_open = [&] {
        open->on_pressed();
        open->on_released();
        bgui::on_update();
    };

    registry->create(23);
    click_open();
    EXPECT_FALSE(pending);
    EXPECT_TRUE(registry->is_alive(23));
    EXPECT_TRUE(picker->is_enabled());
    EXPECT_NE(find<bgui::text>(*picker, [](auto& item) {
        return item.get_buffer().find("Save the current project") != std::string::npos;
    }), nullptr);

    ASSERT_TRUE(persistence.save(active.string(), error)) << error;
    for (int attempt = 0; attempt < 2; ++attempt) {
        click_open();
        ASSERT_TRUE(pending);
        EXPECT_FALSE(picker->is_enabled());
        auto load = std::move(pending);
        load();
        EXPECT_TRUE(picker->is_enabled());
        EXPECT_EQ(input->get_buffer(), broken.string());
        EXPECT_TRUE(registry->is_alive(23));
    }
}

TEST(HudEditor, SelectedWidgetPropertiesAppearInInspector) {
    bgui::scoped_interface ui;
    auto registry=std::make_shared<commons::ecs>();
    auto entity=registry->create(); registry->add<commons::hud>(entity);
    auto h=registry->get<commons::hud>(entity.id);
    auto widget=h->add("button","Use");
    auto context=std::make_shared<editor::ui::editor_context>(registry);
    context->select_entity(entity.id); context->selected_hud_widget=widget;
    auto& dock=bgui::get_layout().add<bgui::dock>();
    editor::ui::components_view inspector(context); inspector.build(dock); inspector.update();
    EXPECT_NE(find<bgui::inputbox>(dock,[&](auto& input){return input.get_buffer()==widget->id;}),nullptr);
    EXPECT_NE(find<bgui::text>(dock,[](auto& text){return text.get_buffer()=="Lua callback";}),nullptr);
    auto* title=find<bgui::inputbox>(dock,[](auto& input){return input.get_buffer()=="Use";});
    ASSERT_NE(title,nullptr); title->m_enter_func("Interact");
    EXPECT_EQ(widget->text,"Interact");
    auto* layer=find<bgui::field>(dock,[](auto& field){return field.get_label().get_buffer()=="Layer";});
    ASSERT_NE(layer,nullptr); ASSERT_TRUE(layer->get_inputbox().m_enter_func);
    layer->get_inputbox().m_enter_func("3"); EXPECT_EQ(widget->layer,3);
    EXPECT_TRUE(context->undo()); EXPECT_EQ(widget->layer,0);
    EXPECT_TRUE(context->undo()); EXPECT_EQ(widget->text,"Use");
    registry->remove(entity.id); EXPECT_NO_THROW(inspector.update());
}

TEST(HudEditor, RightClickAddsWidgetToGameCamera) {
    bgui::scoped_interface ui;
    auto& io=bgui::get_context(); io.m_size={900,600}; io.m_input_map.clear();
    io.m_last_mouse_left=false;
    auto registry=std::make_shared<commons::ecs>();
    auto context=std::make_shared<editor::ui::editor_context>(registry);
    auto camera = registry->create();
    registry->add<commons::camera>(camera);
    const auto other = registry->create();
    context->selected_entity = other.id;
    auto& dock=bgui::get_layout().add<bgui::dock>();
    dock.style.layout.require_mode(bgui::mode::match_parent,bgui::mode::match_parent);
    editor::ui::game_view panel(context); panel.build(dock);
    for(int i=0;i<3;++i) bgui::on_update();
    auto* image=find<bgui::image>(dock,[](auto& value){return value.has_class("editor-viewport-surface");});
    ASSERT_NE(image,nullptr); ASSERT_GT(image->processed_width(),0);
    io.m_mouse_position={image->processed_x()+80,image->processed_y()+80};
    io.m_input_map[bgui::input_key::mouse_left]=bgui::input_action::press;
    bgui::on_update();
    io.m_input_map[bgui::input_key::mouse_left]=bgui::input_action::release;
    bgui::on_update(); bgui::on_update();
    EXPECT_EQ(find<editor::ui::action_popup>(bgui::get_layout(), [](auto&) { return true; }), nullptr);
    io.m_input_map[bgui::input_key::mouse_right]=bgui::input_action::press;
    bgui::on_update();
    io.m_input_map[bgui::input_key::mouse_right]=bgui::input_action::release;
    bgui::on_update();
    auto* option=find<bgui::button>(bgui::get_layout(),[](auto& button){return button.get_label().get_buffer()=="Add text";});
    ASSERT_NE(option,nullptr);
    EXPECT_EQ(find<bgui::button>(bgui::get_layout(), [](auto& button) {
        return button.get_label().get_buffer() == "Add 3D text";
    }), nullptr);
    option->on_pressed(); option->on_released(); bgui::on_update(); bgui::on_update();
    auto widget=context->selected_hud_widget.lock(); ASSERT_NE(widget,nullptr);
    EXPECT_EQ(widget->kind,"text"); EXPECT_TRUE(widget->absolute);
    EXPECT_EQ(context->selected_entity, camera.id);
    ASSERT_TRUE(registry->get<commons::hud>(camera.id));
    EXPECT_FALSE(registry->get<commons::hud>(other.id));
}

TEST_F(EditorMenuTest, UnifiesOnlyIdenticalSceneMaterialsAndKeepsEditsIndependent) {
    const auto add_mesh = [&](const commons::material& material) -> commons::mesh& {
        auto entity = registry->create();
        auto model = std::make_unique<commons::model>();
        model->meshes.emplace_back(std::vector<commons::vertex>{}, std::vector<unsigned>{}, material);
        registry->add<commons::renderer>(entity, model.release());
        return registry->get<commons::renderer>(entity.id)->m_modelo->meshes.front();
    };

    commons::material material;
    material.set_uniform("material.roughness", 0.5f);
    material.set_texture("tex_albedo", commons::texture(0, "albedo.png"));
    auto& first = add_mesh(material);
    auto& duplicate = add_mesh(material);
    material.textures.at("tex_albedo").filtering = commons::texture_filter::trilinear;
    auto& different = add_mesh(material);

    ASSERT_NE(&first.material_configuration(), &duplicate.material_configuration());
    click("Unify Identical Materials");
    EXPECT_EQ(&first.material_configuration(), &duplicate.material_configuration());
    EXPECT_NE(&first.material_configuration(), &different.material_configuration());
    click("OK");

    duplicate.setMaterial(material);
    EXPECT_NE(&first.material_configuration(), &duplicate.material_configuration());
    EXPECT_EQ(first.material_configuration().textures.at("tex_albedo").filtering,
        commons::texture_filter::original);
}

TEST(EditorSceneManagement, CreatesOpensAndDeletesScenesThroughTheWorkspace) {
    namespace fs = std::filesystem;
    const auto folder = fs::temp_directory_path() / ("bengine-scene-workspace-" +
        std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
    fs::create_directories(folder);
    struct cleanup_folder {
        fs::path path;
        ~cleanup_folder() { std::error_code ignored; fs::remove_all(path, ignored); }
    } cleanup{folder};

    bgui::scoped_interface ui;
    bgui::get_context().m_size = {1200, 800};
    auto registry = std::make_shared<commons::ecs>();
    auto camera = registry->create(1);
    registry->add<commons::camera>(camera);
    registry->create(22);
    editor::ui::project_persistence_system persistence(registry, camera.id);
    const auto project = folder / "project.bengine";
    std::string error;
    ASSERT_TRUE(persistence.save(project.string(), error)) << error;
    const auto initial_scene = persistence.active_scene();

    auto& root = bgui::get_layout();
    auto& menu = root.add<bgui::menu_bar>(root);
    auto& side = root.add<bgui::linear>();
    auto& dock = root.add<bgui::dock>();
    auto& models = root.add<bgui::dock>();
    auto& management = root.add<bgui::dock>();
    editor::ui::ui_persistence_system layout;
    editor::ui::editor_ui editor(dock, models, management, menu, side, layout, persistence,
        registry, project.string(), folder);
    auto context = std::make_shared<editor::ui::editor_context>(registry);
    context->project_root = folder;
    editor.set_editor_context(context);
    auto& files = editor.add_panel<editor::ui::files_view>(project);
    int scene_changes = 0;
    editor.setup_scene_management(files, [&] { ++scene_changes; });
    editor.set_workspace_mode(editor::ui::editor_workspace_mode::scene_management);
    bgui::on_update();

    auto* name = find<bgui::inputbox>(management, [](auto& input) {
        return input.has_class("scene-file-name");
    });
    ASSERT_NE(name, nullptr);
    name->set_buffer("Level 2");
    const auto click = [&editor](bgui::element& scope, const std::string& label) {
        std::string available;
        auto* button = find<bgui::button>(scope, [&](auto& item) {
            available += "[" + item.get_label().get_buffer() + "] ";
            return item.get_tooltip() == editor::ui::tr(label);
        });
        ASSERT_NE(button, nullptr) << label << "; available: " << available;
        button->on_pressed();
        button->on_released();
        bgui::on_update();
        editor.update();
        bgui::on_update();
    };
    click(management, "Criar cena");
    ASSERT_TRUE(fs::exists(folder / "Level 2.scene"));
    auto unsaved = registry->create(42);
    registry->get<commons::transform>(unsaved.id)->set_position({3.f, 0.f, 0.f});
    ASSERT_TRUE(persistence.has_unsaved_changes(project.string()));
    click(management, "Abrir e tornar inicial");
    EXPECT_EQ(persistence.active_scene(), folder / "Level 2.scene");
    EXPECT_EQ(scene_changes, 1);
    EXPECT_FALSE(registry->is_alive(22));
    click(management, "Abrir e tornar inicial");
    EXPECT_EQ(persistence.active_scene(), initial_scene);
    ASSERT_TRUE(registry->is_alive(42));
    EXPECT_EQ(registry->get<commons::transform>(42)->get_position(), (bgui::vec3{3.f, 0.f, 0.f}));
    click(management, "Abrir e tornar inicial");
    EXPECT_EQ(persistence.active_scene(), folder / "Level 2.scene");

    click(management, "Excluir...");
    EXPECT_TRUE(fs::exists(initial_scene));
    click(root, editor::ui::tr("Cancelar"));
    EXPECT_TRUE(fs::exists(initial_scene));
    click(management, "Excluir...");
    click(root, "Excluir definitivamente");
    EXPECT_FALSE(fs::exists(initial_scene));
    EXPECT_TRUE(fs::exists(persistence.active_scene()));
}

TEST(EditorProjectManagerTest, MainManagerCallbackPreservesUnsavedProjectGuard) {
    bgui::scoped_interface scope;
    auto registry = std::make_shared<commons::ecs>();
    auto camera = registry->create();
    registry->add<commons::camera>(camera);
    editor::ui::project_persistence_system project(registry, camera.id);
    const auto directory = std::filesystem::temp_directory_path() /
        ("bengine-manager-" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
    std::filesystem::create_directories(directory);
    const auto path = directory / "project.bengine";
    std::string error;
    ASSERT_TRUE(project.save(path.string(), error)) << error;
    auto& root = bgui::get_layout().add<bgui::linear>();
    auto& menu = root.add<bgui::menu_bar>(root);
    auto& side = root.add<bgui::linear>();
    auto& dock = root.add<bgui::dock>();
    auto& model = root.add<bgui::dock>();
    auto& management = root.add<bgui::dock>();
    editor::ui::ui_persistence_system ui_persistence;
    editor::ui::editor_ui ui(dock, model, management, menu, side, ui_persistence,
        project, registry, path.string(), {});
    int opened = 0;
    ui.set_project_manager_callback([&] { ++opened; });
    auto* button = find<bgui::button>(root, [](auto& item) {
        return item.get_label().get_buffer() == "Project Manager";
    });
    ASSERT_NE(button, nullptr);
    button->on_released();
    bgui::on_update();
    EXPECT_EQ(opened, 1);
    auto entity = registry->create();
    registry->get<commons::transform>(entity.id)->position.x = 2;
    button->on_released();
    bgui::on_update();
    EXPECT_EQ(opened, 1);
    std::filesystem::remove_all(directory);
}

TEST_F(EditorMenuTest, DedicatedScriptingModeKeepsScenePanelsSeparateAndUsesSidebarButton) {
    editor::ui::save_visual_scripting_enabled(true);
    editor.refresh_feature_settings();
    const auto folder=std::filesystem::temp_directory_path()/("bengine-scripting-mode-"+std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
    std::filesystem::create_directories(folder);std::ofstream(folder/"logic.lua")<<"function update()\nend\n";
    editor.set_loaded_project_path((folder/"project.bengine").string());
    auto& files=editor.add_panel<editor::ui::files_view>(folder);editor.setup_scene_management(files,[]{});
    editor.set_workspace_mode(editor::ui::editor_workspace_mode::scene_management);bgui::on_update();
    EXPECT_NE(find<bgui::window>(management_dock,[](auto& w){return w.get_title().get_buffer()=="Conexões entre cenas";}),nullptr);
    EXPECT_EQ(find<bgui::window>(management_dock,[](auto& w){return w.get_title().get_buffer()=="Script em blocos" || w.get_title().get_buffer()=="Scripts do projeto";}),nullptr);
    auto* scripting=find<bgui::dock>(root,[](auto& d){return d.id=="visual-scripting-workspace";});ASSERT_TRUE(scripting);
    auto* button=find<bgui::button>(side_bar,[](auto& b){return b.id=="workspace-mode-3";});ASSERT_TRUE(button);
    button->on_pressed();button->on_released();bgui::on_update();bgui::on_update();
    EXPECT_TRUE(scripting->is_enabled());EXPECT_FALSE(management_dock.is_enabled());EXPECT_EQ(context->workspace_mode,3);
    EXPECT_NE(find<bgui::window>(*scripting,[](auto& w){return w.get_title().get_buffer()=="Script em blocos";}),nullptr);
    EXPECT_EQ(find<bgui::window>(*scripting,[](auto& w){return w.get_title().get_buffer()=="Conexões entre cenas";}),nullptr);
    std::filesystem::remove_all(folder);
}

#include "opengl_test_support.hpp"
#include "os/window.hpp"
#include "systems/ui_system.hpp"
#include <bgui_backend_gl3.hpp>
#include <bgui_backend_glfw.hpp>
TEST(EditorScriptingNative, RendersDedicatedWorkspaceAndOneFullSizedDragCard) {
    scoped_editor_features features{true};
    if(!test_support::supports_opengl33()) GTEST_SKIP()<<"OpenGL 3.3 unavailable";
    const auto folder=std::filesystem::temp_directory_path()/("bengine-native-scripting-"+std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
    std::filesystem::create_directories(folder);
    std::ofstream(folder/"movement.lua")<<"function setup()\n Debug.Log(\"Pronto\")\nend\nfunction update()\n gameObject.transform:Translate(Vector3(1, 0, 0))\n if Input.GetKey(\"Space\") then\n  SceneManager.LoadScene(\"next.scene\")\n end\nend\n";
    std::ofstream(folder/"main.scene")<<R"({"entities":[{"components":{"code":{"directory":"movement.lua"}}}]})";
    std::ofstream(folder/"next.scene")<<R"({"entities":[]})";
    commons::window window("Bubble Engine - Visual scripting",1600,1000);window.add<commons::ui_system>();
    auto registry=std::make_shared<commons::ecs>();auto context=std::make_shared<editor::ui::editor_context>(registry);
    editor::ui::project_persistence_system persistence(registry,0);editor::ui::ui_persistence_system layout;
    auto& root=bgui::get_layout().add<bgui::linear>(bgui::orientation::horizontal);
    root.style.layout.require_mode(bgui::mode::match_parent,bgui::mode::match_parent);
    auto& side=root.add<bgui::linear>(bgui::orientation::vertical);side.style.layout.require_mode(bgui::mode::pixel,bgui::mode::match_parent);side.style.layout.require_width(bgui::mode::pixel,44);
    auto& center=root.add<bgui::linear>(bgui::orientation::vertical);center.style.layout.require_mode(bgui::mode::stretch,bgui::mode::match_parent);
    auto& menu=center.add<bgui::menu_bar>(root);auto& dock=center.add<bgui::dock>();auto& models=center.add<bgui::dock>();auto& scenes=center.add<bgui::dock>();
    for(auto* surface:{&dock,&models,&scenes}) surface->style.layout.require_mode(bgui::mode::match_parent,bgui::mode::match_parent);
    editor::ui::editor_ui editor(dock,models,scenes,menu,side,layout,persistence,registry,(folder/"project.bengine").string(),{});
    editor.set_editor_context(context);
    auto& files=editor.add_panel<editor::ui::files_view>(folder);editor.setup_scene_management(files,[]{});
    editor.set_workspace_mode(editor::ui::editor_workspace_mode::visual_scripting);
    auto* scripting=find<bgui::dock>(center,[](auto& d){return d.id=="visual-scripting-workspace";});ASSERT_TRUE(scripting);
    const auto frame=[&](bool native=true) {
        if(native) bgui::glfw_update(bgui::get_context());bgui::load_font_queue();editor.update();bgui::on_update();
        glBindFramebuffer(GL_FRAMEBUFFER,0);glViewport(0,0,1600,1000);glDisable(GL_FRAMEBUFFER_SRGB);bgui::gl3_clear();bgui::gl3_render(bgui::get_draw_data());
    };
    const auto capture=[&](const char* name) {
        if(const auto* directory=std::getenv("BENGINE_SCRIPTING_SCREENSHOTS")) {
            std::filesystem::create_directories(directory);
            std::vector<unsigned char> pixels(1600*1000*3);glReadPixels(0,0,1600,1000,GL_RGB,GL_UNSIGNED_BYTE,pixels.data());
            std::ofstream output(std::filesystem::path(directory)/(std::string(name)+".ppm"),std::ios::binary);output<<"P6\n1600 1000\n255\n";
            for(int y=999;y>=0;--y) output.write(reinterpret_cast<const char*>(pixels.data()+y*1600*3),1600*3);
        }
    };
    frame();frame();
    auto* script=find<bgui::button>(*scripting,[](auto& b){return b.get_label().get_buffer()=="movement.lua";});ASSERT_TRUE(script);
    script->on_pressed();script->on_released();frame();frame();
    auto* categories=find<bgui::linear>(*scripting,[](auto& e){return e.type=="visual-script-categories";});ASSERT_TRUE(categories);
    auto* palette=find<bgui::linear>(*scripting,[](auto& e){return e.type=="visual-script-palette";});ASSERT_TRUE(palette);
    auto* tree=find<bgui::linear>(*scripting,[](auto& e){return e.type=="visual-script-tree";});ASSERT_TRUE(tree);
    EXPECT_GT(palette->processed_x(),categories->processed_x());EXPECT_GT(tree->processed_x(),palette->processed_x());
    EXPECT_GT(tree->processed_width(),600);EXPECT_GT(tree->processed_height(),500);
    EXPECT_FALSE(scenes.is_enabled());capture("03-scripting-workspace");
    auto* mover=find<bgui::button>(*scripting,[](auto& b){return b.get_label().get_buffer()==":: Mover";});ASSERT_TRUE(mover);
    auto& io=bgui::get_context();io.m_mouse_position={mover->processed_x()+30,mover->processed_y()+10};mover->on_pressed();
    io.m_mouse_position={1250,430};mover->set_drag({100,100});
    io.m_input_map[bgui::input_key::mouse_left]=bgui::input_action::press;io.m_last_mouse_left=true;
    frame(false);frame(false);
    auto* preview=find<bgui::element>(bgui::get_layout(),[](auto& e){return e.type=="visual-block-drag-preview";});ASSERT_TRUE(preview);
    EXPECT_TRUE(preview->is_enabled());EXPECT_GT(preview->processed_width(),300);EXPECT_GT(preview->processed_height(),60);
    bgui::draw_data data;data.m_clip_rect={0,0,1600,1000};preview->get_requires(&data);int cards=0;
    while(!data.m_quad_requires.empty()) {
        const auto r=data.m_quad_requires.front().m_rect;data.m_quad_requires.pop();
        if(int(r.z)==preview->processed_width() && int(r.w)==preview->processed_height()) ++cards;
    }
    EXPECT_EQ(cards,1);capture("04-drag-preview");
    io.m_mouse_position={-100,-100};mover->on_released();io.m_input_map[bgui::input_key::mouse_left]=bgui::input_action::release;frame(false);
    EXPECT_FALSE(preview->is_enabled());
    editor.set_workspace_mode(editor::ui::editor_workspace_mode::scene_management);frame();frame();
    EXPECT_TRUE(scenes.is_enabled());EXPECT_FALSE(scripting->is_enabled());capture("05-scenes-only");
    auto* graph=find<bgui::element>(scenes,[](auto& e){return e.type=="scene-connection-canvas";});ASSERT_TRUE(graph);
    EXPECT_EQ(find<bgui::window>(scenes,[](auto& w){return w.get_title().get_buffer()=="Script em blocos";}),nullptr);
    auto* node=find<bgui::button>(*graph,[](auto& b){return b.get_label().get_buffer()=="main.scene";});ASSERT_TRUE(node);
    node->on_pressed();node->on_released();frame();frame();
    auto* link=find<bgui::button>(scenes,[](auto& b){return b.get_label().get_buffer()=="Script: movement.lua";});ASSERT_TRUE(link);
    link->on_pressed();link->on_released();frame();frame();
    EXPECT_TRUE(scripting->is_enabled());EXPECT_EQ(context->workspace_mode,3);capture("06-return-to-script");
    auto* properties=find<bgui::button>(*categories,[](auto& b){return b.get_label().get_buffer()=="Propriedades";});ASSERT_TRUE(properties);
    properties->on_pressed();properties->on_released();frame();frame();capture("07-properties");
    auto* events=find<bgui::button>(*categories,[](auto& b){return b.get_label().get_buffer()=="Eventos";});ASSERT_TRUE(events);
    events->on_pressed();events->on_released();frame();frame();capture("08-events");
    EXPECT_EQ(glGetError(),GL_NO_ERROR);
    std::filesystem::remove_all(folder);
}

TEST_F(EditorMenuTest, SidebarCentersButtonsAndIconsAtDifferentScales) {
    for (float scale : {1.f, 1.5f}) {
        bgui::set_global_scale(scale);
        for (int frame=0; frame<3; ++frame) bgui::on_update();
        EXPECT_NEAR(side_bar.processed_width(), 36.f * scale, 1.f);
        ASSERT_TRUE(side_bar.style.visual.border_radius.has_value());
        EXPECT_FLOAT_EQ(*side_bar.style.visual.border_radius, 9.f);
        for (int mode=0; mode<4; ++mode) {
            auto* button = find<bgui::button>(side_bar, [mode](auto& item) {
                return item.id == "workspace-mode-" + std::to_string(mode);
            });
            ASSERT_NE(button, nullptr);
            if (!button->is_enabled()) {
                EXPECT_EQ(mode, 3);
                continue;
            }
            auto* icon = find<bgui::icon>(*button, [](auto&) { return true; });
            ASSERT_NE(icon, nullptr);
            EXPECT_NEAR(button->processed_width(), 26.f * scale, 1.f);
            EXPECT_NEAR(button->processed_height(), 26.f * scale, 1.f);
            ASSERT_TRUE(button->style.visual.border_radius.has_value());
            EXPECT_FLOAT_EQ(*button->style.visual.border_radius, 8.f);
            EXPECT_FLOAT_EQ(button->computed_style.visual.border.a, 1.f);
            EXPECT_FLOAT_EQ(button->computed_style.visual.border_size, 0.f);
            const float center = side_bar.processed_x() + side_bar.processed_width() * .5f;
            EXPECT_NEAR(button->processed_x() + button->processed_width() * .5f, center, 1.f);
            EXPECT_NEAR(icon->processed_x() + icon->processed_width() * .5f, center, 1.f);
            EXPECT_GE(icon->processed_y(), button->processed_y());
            EXPECT_LE(icon->processed_y()+icon->processed_height(), button->processed_y()+button->processed_height());
        }
    }
}

TEST(EditorAppearanceNative, RendersCompactInspectorTabsAndCenteredModeGlyphs) {
    if (!test_support::supports_opengl33())
        GTEST_SKIP() << "OpenGL 3.3 unavailable";
    commons::window window("Bubble Engine - Compact interface", 1600, 1000);
    window.add<commons::ui_system>();
    auto registry = std::make_shared<commons::ecs>();
    auto context = std::make_shared<editor::ui::editor_context>(registry);
    auto entity = registry->create();
    registry->add<commons::camera>(entity);
    context->selected_entity = entity.id;
    editor::ui::project_persistence_system persistence(registry, 0);
    editor::ui::ui_persistence_system layout;
    auto& root = bgui::get_layout().add<bgui::linear>(bgui::orientation::horizontal);
    root.style.layout.require_mode(bgui::mode::match_parent, bgui::mode::match_parent);
    auto& side = root.add<bgui::linear>(bgui::orientation::vertical);
    side.style.layout.require_mode(bgui::mode::pixel, bgui::mode::match_parent);
    auto& center = root.add<bgui::linear>(bgui::orientation::vertical);
    center.style.layout.require_mode(bgui::mode::stretch, bgui::mode::match_parent);
    auto& menu = center.add<bgui::menu_bar>(root);
    auto& dock = center.add<bgui::dock>();
    auto& models = center.add<bgui::dock>();
    auto& scenes = center.add<bgui::dock>();
    dock.style.layout.require_mode(bgui::mode::match_parent, bgui::mode::stretch);
    editor::ui::editor_ui editor(dock, models, scenes, menu, side, layout,
        persistence, registry, "", {});
    editor.set_editor_context(context);
    editor.add_panel<editor::ui::components_view>(context);
    dock.add_window("Viewport", bgui::dock_area::center, .6f);
    auto& assets = dock.add_window("Assets", bgui::dock_area::bottom, .2f);
    auto& console = dock.add_window("Console", bgui::dock_area::bottom, .2f);
    dock.merge_window_as_tab(assets, console);
    const auto frame = [&] {
        bgui::glfw_update(bgui::get_context());
        bgui::load_font_queue();
        editor.update();
        bgui::on_update();
        glBindFramebuffer(GL_FRAMEBUFFER, 0);
        glViewport(0, 0, 1600, 1000);
        glDisable(GL_FRAMEBUFFER_SRGB);
        bgui::gl3_clear();
        bgui::gl3_render(bgui::get_draw_data());
    };
    for (const float scale : {1.f, 1.5f}) {
        bgui::set_global_scale(scale);
        for (int i = 0; i < 3; ++i) frame();
        for (int mode = 0; mode < 4; ++mode) {
            auto* button = find<bgui::button>(side, [mode](auto& item) {
                return item.id == "workspace-mode-" + std::to_string(mode);
            });
            ASSERT_NE(button, nullptr);
            if (!button->is_enabled()) {
                EXPECT_EQ(mode, 3);
                continue;
            }
            auto* icon = find<bgui::icon>(*button, [](auto&) { return true; });
            ASSERT_NE(icon, nullptr);
            bgui::draw_data data;
            data.m_clip_rect = {0, 0, 1600, 1000};
            icon->get_requires(&data);
            ASSERT_EQ(data.m_quad_requires.size(), 1u);
            const auto rect = data.m_quad_requires.front().m_rect;
            EXPECT_NEAR(rect.x + rect.z * .5f,
                button->processed_x() + button->processed_width() * .5f, 1.f);
            EXPECT_NEAR(rect.y + rect.w * .5f,
                button->processed_y() + button->processed_height() * .5f, 1.f);
        }
        auto* tab = find<bgui::element>(dock, [](auto& item) { return item.has_class("dock-tab"); });
        ASSERT_NE(tab, nullptr);
        EXPECT_GT(tab->processed_height(), 0);
        EXPECT_LE(tab->processed_height(), 20.f * scale);
        auto* fov = find<bgui::field>(dock, [](auto& item) {
            return item.get_label().get_buffer() == editor::ui::tr("Field of View");
        });
        ASSERT_NE(fov, nullptr);
        EXPECT_EQ(fov->get_inputbox().processed_height(), static_cast<int>(26.f * scale));
        auto& input = fov->get_inputbox();
        const auto& padding = input.computed_style.layout.padding;
        EXPECT_GT(input.get_label().get_content_size().y, 0);
        EXPECT_LE(input.get_label().get_content_size().y,
            input.processed_height() - padding.y - padding.w);
        if (const auto* directory = std::getenv("BENGINE_APPEARANCE_SCREENSHOTS")) {
            std::filesystem::create_directories(directory);
            std::vector<unsigned char> pixels(1600 * 1000 * 3);
            glReadPixels(0, 0, 1600, 1000, GL_RGB, GL_UNSIGNED_BYTE, pixels.data());
            std::ofstream output(std::filesystem::path(directory) /
                (scale == 1.f ? "compact-100.ppm" : "compact-150.ppm"), std::ios::binary);
            output << "P6\n1600 1000\n255\n";
            for (int y = 999; y >= 0; --y)
                output.write(reinterpret_cast<const char*>(pixels.data() + y * 1600 * 3), 1600 * 3);
        }
        EXPECT_EQ(glGetError(), GL_NO_ERROR);
    }
}

TEST(ModelRigEditor, CreatesBindsSavesAndAutomaticallyRecordsBonePose) {
    bgui::scoped_interface scope;
    bgui::get_context().m_size = {1200,900};
    const auto directory = std::filesystem::temp_directory_path() /
        ("bengine-rig-editor-" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
    std::filesystem::create_directories(directory);
    struct cleanup { std::filesystem::path path; ~cleanup() { std::filesystem::remove_all(path); } } cleanup{directory};
    commons::editable_model_data definition;
    auto& mesh = definition.meshes.emplace_back();
    for (auto point : {bgui::vec3{0,0,0}, {1,0,0}, {1,1,0}, {0,1,0}})
        mesh.vertices.emplace_back(point, bgui::vec3{0,0,1}, bgui::vec2{});
    mesh.faces = {{0,1,2,3}};
    std::string error;
    const auto file = directory / "model.bmodel";
    ASSERT_TRUE(commons::save_editable_model(file, definition, error)) << error;
    auto registry = std::make_shared<commons::ecs>();
    auto entity = registry->create();
    registry->add<commons::renderer>(entity, commons::model::prepare(file.string()).release());
    auto context = std::make_shared<editor::ui::editor_context>(registry);
    context->project_root = directory; context->selected_entity = entity.id; context->workspace_mode = 1;
    auto& dock = bgui::get_layout().add<bgui::dock>();
    editor::ui::model_editor_view model(context); model.build(dock); model.update();
    const auto click = [&](const std::string& name) {
        auto* button = find<bgui::button>(dock, [&](auto& value) {
            return value.get_label().get_buffer() == editor::ui::tr(name) || value.get_tooltip() == editor::ui::tr(name);
        });
        if (!button) return false;
        button->on_released(); bgui::on_update(); model.update(); return true;
    };
    ASSERT_TRUE(click("Criar rig"));
    ASSERT_TRUE(click("Adicionar osso filho"));
    ASSERT_TRUE(click("Vincular automaticamente"));
    model.save(); model.update();
    ASSERT_TRUE(commons::load_editable_model(file, definition, error)) << error;
    ASSERT_EQ(definition.rig.joints.size(), 2u);
    ASSERT_EQ(definition.meshes[0].skin.size(), 4u);
    const auto joint = definition.rig.joints.back().id;
    ASSERT_TRUE(click("Editar pose"));
    {
        auto renderer = registry->get<commons::renderer>(entity.id);
        auto replacement = renderer->m_modelo->clone();
        std::unique_ptr<commons::model> previous(renderer->m_modelo);
        renderer->m_modelo = replacement.release();
    }
    model.update();
    editor::ui::animation_editor edits(context);
    ASSERT_TRUE(edits.create(entity.id, "BoneMotion", error)) << error;
    editor::ui::animation_view animation(context); animation.build(dock); animation.update();
    ASSERT_TRUE(click("● Gravar")); animation.update();
    auto* time = find<bgui::field>(dock, [](auto& field) { return field.get_label().get_buffer() == editor::ui::tr("Tempo (s)"); });
    ASSERT_NE(time, nullptr); time->get_inputbox().m_enter_func("1"); animation.update();
    auto* rotation = find<bgui::text>(dock, [](auto& text) { return text.get_buffer() == editor::ui::tr("Rotação"); });
    ASSERT_NE(rotation, nullptr);
    int index = 0;
    auto* z = find<bgui::inputbox>(*rotation->get_parent(), [&](auto&) { return index++ == 2; });
    ASSERT_NE(z, nullptr); z->m_enter_func("45"); animation.update();
    const auto asset = edits.clip(entity.id);
    ASSERT_NE(asset, nullptr);
    ASSERT_EQ(asset->tracks.size(), 1u);
    EXPECT_EQ(asset->tracks[0].target, commons::renderer::mask);
    EXPECT_EQ(asset->tracks[0].property, "rig[" + joint + "].rotation.z");
    EXPECT_DOUBLE_EQ(asset->tracks[0].keys.back().time, 1);
    EXPECT_DOUBLE_EQ(asset->tracks[0].keys.back().value, 45);
    EXPECT_EQ(registry->get<commons::transform>(entity.id)->position, (bgui::vec3{}));
    ASSERT_TRUE(context->undo());
    EXPECT_TRUE(asset->tracks.empty());
    EXPECT_DOUBLE_EQ(*registry->get<commons::renderer>(entity.id)->read_animation_property("rig[" + joint + "].rotation.z"), 0);
    ASSERT_TRUE(context->redo());
    EXPECT_EQ(asset->tracks.size(), 1u);
    ASSERT_TRUE(commons::load_editable_model(file, definition, error));
    EXPECT_EQ(definition.meshes[0].vertices[2].position, (bgui::vec3{1,1,0}));
    auto* scale = find<bgui::text>(dock, [](auto& text) { return text.get_buffer() == editor::ui::tr("Escala"); });
    ASSERT_NE(scale, nullptr);
    auto* x = find<bgui::inputbox>(*scale->get_parent(), [](auto&) { return true; });
    ASSERT_NE(x, nullptr);
    const auto history = context->undo_stack.size(); x->m_enter_func("0");
    EXPECT_EQ(context->undo_stack.size(), history);
    EXPECT_DOUBLE_EQ(*registry->get<commons::renderer>(entity.id)->read_animation_property("rig[" + joint + "].scale.x"), 1);
    ASSERT_TRUE(click("Editar repouso e pesos"));
    ASSERT_TRUE(click("Excluir osso"));
    EXPECT_FALSE(registry->get<commons::renderer>(entity.id)->m_modelo->joint_pose(joint));
    ASSERT_TRUE(click("Desfazer"));
    EXPECT_DOUBLE_EQ(*registry->get<commons::renderer>(entity.id)->read_animation_property("rig[" + joint + "].rotation.z"), 45);
    ASSERT_TRUE(click("Refazer"));
    EXPECT_FALSE(registry->get<commons::renderer>(entity.id)->m_modelo->joint_pose(joint));
    ASSERT_TRUE(click("Desfazer"));
    EXPECT_DOUBLE_EQ(*registry->get<commons::renderer>(entity.id)->read_animation_property("rig[" + joint + "].rotation.z"), 45);
    auto* name = find<bgui::field>(dock, [](auto& field) { return field.get_label().get_buffer() == editor::ui::tr("Nome do osso"); });
    ASSERT_NE(name, nullptr); name->get_inputbox().m_enter_func("Renamed bone");
    { std::ofstream external(file, std::ios::app); external << "\n"; }
    model.save();
    const auto contents = editor::ui::project_files::read(file);
    EXPECT_FALSE(contents.empty()); EXPECT_EQ(contents.back(), '\n');
    ASSERT_TRUE(commons::load_editable_model(file, definition, error));
    EXPECT_NE(definition.rig.joints.back().name, "Renamed bone");
}

TEST(ModelRigAnimationNative, RendersRigTimelineAndDetailedTooltipAtTwoScales) {
    if (!test_support::supports_opengl33()) GTEST_SKIP() << "OpenGL 3.3 unavailable";
    commons::window window("Bubble Engine - Rig and animation", 1500, 1000);
    window.add<commons::ui_system>();
    const auto directory = std::filesystem::temp_directory_path() /
        ("bengine-rig-native-" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
    std::filesystem::create_directories(directory);
    struct cleanup { std::filesystem::path path; ~cleanup() { std::filesystem::remove_all(path); } } cleanup{directory};
    commons::editable_model_data definition;
    definition.rig.joints = {{"root", "Base", "", {}}, {"tip", "Braço", "root", {{0,1,0},{0,0,0},{1,1,1}}}};
    auto& mesh = definition.meshes.emplace_back();
    for (auto point : {bgui::vec3{-.3f,0,-.3f}, {.3f,0,-.3f}, {.3f,0,.3f}, {-.3f,0,.3f},
         {-.3f,2,-.3f}, {.3f,2,-.3f}, {.3f,2,.3f}, {-.3f,2,.3f}})
        mesh.vertices.emplace_back(point, bgui::vec3{}, bgui::vec2{});
    mesh.faces = {{0,3,2,1},{4,5,6,7},{0,1,5,4},{1,2,6,5},{2,3,7,6},{3,0,4,7}};
    for (int i = 0; i < 8; ++i) mesh.skin.push_back({{i < 4 ? "root" : "tip", 1}});
    mesh.recalculate_normals();
    std::string error;
    const auto file = directory / "rig.bmodel";
    ASSERT_TRUE(commons::save_editable_model(file, definition, error)) << error;
    auto registry = std::make_shared<commons::ecs>();
    auto entity = registry->create();
    registry->add<commons::renderer>(entity, commons::model::prepare(file.string()).release());
    auto context = std::make_shared<editor::ui::editor_context>(registry);
    context->project_root = directory; context->selected_entity = entity.id; context->workspace_mode = 1;
    context->entity_names[entity.id] = "Modelo com rig";
    editor::ui::animation_editor edits(context);
    commons::animation_clip clip;
    clip.tracks.push_back({commons::renderer::mask, "rig[tip].rotation.z", false, {{0,0},{2,70},{4,0}}});
    ASSERT_TRUE(edits.commit(entity.id, clip));
    ASSERT_TRUE(edits.create(entity.id, "BoneMotion", error)) << error;
    auto& dock = bgui::get_layout().add<bgui::dock>();
    dock.style.layout.require_mode(bgui::mode::match_parent, bgui::mode::match_parent);
    editor::ui::model_editor_view model(context); model.build(dock); model.update();
    editor::ui::animation_view animation(context); animation.build(dock); animation.show(); animation.update();
    auto* chooser = find<bgui::combo_box>(dock, [](auto& value) { return value.has_class("model-rig-joints"); });
    ASSERT_NE(chooser, nullptr); chooser->set_selected_index(1);
    auto* skeleton = find<bgui::button>(dock, [](auto& value) { return value.get_label().get_buffer() == editor::ui::tr("Mostrar / ocultar esqueleto"); });
    ASSERT_NE(skeleton, nullptr); skeleton->on_released();
    const auto frame = [&](bool native_input = true) {
        if (native_input) bgui::glfw_update(bgui::get_context());
        bgui::load_font_queue(); model.update(); animation.update(); bgui::on_update();
        glBindFramebuffer(GL_FRAMEBUFFER, 0); glViewport(0,0,1500,1000); glDisable(GL_FRAMEBUFFER_SRGB);
        bgui::gl3_clear(); bgui::gl3_render(bgui::get_draw_data());
    };
    frame(); frame();
    auto* time = find<bgui::field>(dock, [](auto& field) { return field.get_label().get_buffer() == editor::ui::tr("Tempo (s)"); });
    ASSERT_NE(time, nullptr); time->get_inputbox().m_enter_func("1");
    for (float scale : {1.f, 1.5f}) {
        bgui::set_global_scale(scale); for (int i = 0; i < 3; ++i) frame();
        auto* timeline = find<bgui::element>(dock, [](auto& value) { return value.type == "animation-timeline"; });
        ASSERT_NE(timeline, nullptr);
        EXPECT_GT(timeline->processed_width(), 0); EXPECT_GT(timeline->processed_height(), 0);
        EXPECT_EQ(find<bgui::field>(dock, [](auto& field) { return field.get_label().get_buffer() == editor::ui::tr("Tempo (s)"); }), time);
        auto* hint = find<bgui::button>(dock, [](auto& button) { return button.get_tooltip() == editor::ui::tr("Extrudar face (E)"); });
        ASSERT_NE(hint, nullptr); EXPECT_FALSE(hint->get_tooltip_description().empty());
        hint->set_tooltip(hint->get_tooltip(), hint->get_tooltip_description(), std::chrono::milliseconds{0});
        bgui::get_context().m_mouse_position = {hint->processed_x()+hint->processed_width()/2, hint->processed_y()+hint->processed_height()/2};
        frame(false); frame(false);
        if (const auto* output = std::getenv("BENGINE_RIG_SCREENSHOTS")) {
            std::filesystem::create_directories(output);
            std::vector<unsigned char> pixels(1500*1000*3);
            glReadPixels(0,0,1500,1000,GL_RGB,GL_UNSIGNED_BYTE,pixels.data());
            std::ofstream image(std::filesystem::path(output) / (scale == 1.f ? "rig-100.ppm" : "rig-150.ppm"), std::ios::binary);
            image << "P6\n1500 1000\n255\n";
            for (int y = 999; y >= 0; --y) image.write(reinterpret_cast<const char*>(pixels.data()+y*1500*3),1500*3);
        }
        EXPECT_EQ(glGetError(), GL_NO_ERROR);
    }
    EXPECT_DOUBLE_EQ(*registry->get<commons::renderer>(entity.id)->read_animation_property("rig[tip].rotation.z"), 35);
}

TEST(ModelRigEditor, WeightPaintCommitsOneStrokeCancelsAndRoundTripsHistory) {
    bgui::scoped_interface scope;
    auto& io = bgui::get_context();
    io.m_size = {1200,900}; io.m_input_map.clear();
    const auto directory = std::filesystem::temp_directory_path() /
        ("bengine-weight-editor-" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
    std::filesystem::create_directories(directory);
    struct cleanup { std::filesystem::path path; ~cleanup() { std::filesystem::remove_all(path); } } cleanup{directory};
    commons::editable_model_data definition;
    definition.rig.joints = {{"root", "Root", "", {}}, {"tip", "Tip", "root", {{0,1,0},{},{1,1,1}}}};
    auto& mesh = definition.meshes.emplace_back();
    for (auto point : {bgui::vec3{0,0,0}, {1,0,0}, {1,1,0}, {0,1,0}})
        mesh.vertices.emplace_back(point, bgui::vec3{0,0,1}, bgui::vec2{});
    mesh.faces = {{0,1,2,3}};
    mesh.skin.resize(4, {{"tip",1.f}});
    std::string error;
    const auto file = directory / "paint.bmodel";
    ASSERT_TRUE(commons::save_editable_model(file, definition, error)) << error;
    auto registry = std::make_shared<commons::ecs>();
    auto entity = registry->create();
    registry->add<commons::renderer>(entity, commons::model::prepare(file.string()).release());
    auto context = std::make_shared<editor::ui::editor_context>(registry);
    context->project_root = directory; context->selected_entity = entity.id; context->workspace_mode = 1;
    auto& dock = bgui::get_layout().add<bgui::dock>();
    dock.style.layout.require_mode(bgui::mode::match_parent, bgui::mode::match_parent);
    editor::ui::model_editor_view panel(context); panel.build(dock);
    const auto frame = [&] { panel.update(); bgui::on_update(); };
    frame(); frame();
    const auto click = [&](const std::string& label) {
        auto* button = find<bgui::button>(dock, [&](auto& value) { return value.get_label().get_buffer() == editor::ui::tr(label); });
        if (!button) return false;
        button->on_released(); frame(); return true;
    };
    ASSERT_TRUE(click("Editar repouso e pesos"));
    ASSERT_TRUE(click("Weight Paint"));
    auto* image = find<bgui::image>(dock, [](auto& value) { return value.has_class("model-editor-preview"); });
    ASSERT_NE(image, nullptr);
    frame();
    const auto matrix = panel.preview_camera().projMatriz * panel.preview_camera().viewMatrix;
    const auto clip = matrix * glm::vec4{1,1,0,1};
    io.m_mouse_position = {int(image->processed_x() + (clip.x / clip.w * .5f + .5f) * image->processed_width()),
        int(image->processed_y() + (.5f - clip.y / clip.w * .5f) * image->processed_height())};
    frame();
    ASSERT_NE(bgui::get_mouse_target(), nullptr);
    ASSERT_TRUE(bgui::get_mouse_target()->has_class("model-editor-viewport-input"));
    io.m_input_map[bgui::input_key::mouse_left] = bgui::input_action::press;
    frame(); frame(); frame();
    io.m_input_map.clear(); frame();
    panel.save(); frame();
    commons::editable_model_data painted;
    ASSERT_TRUE(commons::load_editable_model(file, painted, error)) << error;
    const auto painted_root = editor::ui::rig_vertex_weight(painted.meshes[0].skin[2], "root");
    EXPECT_GT(painted_root, .45f); EXPECT_LE(painted_root, .5f);
    ASSERT_TRUE(panel.handle_history_shortcut(false));
    panel.save(); frame();
    ASSERT_TRUE(commons::load_editable_model(file, painted, error)) << error;
    EXPECT_FLOAT_EQ(editor::ui::rig_vertex_weight(painted.meshes[0].skin[2], "root"), 0);
    ASSERT_TRUE(panel.handle_history_shortcut(true));
    panel.save(); frame();
    ASSERT_TRUE(commons::load_editable_model(file, painted, error)) << error;
    EXPECT_FLOAT_EQ(editor::ui::rig_vertex_weight(painted.meshes[0].skin[2], "root"), painted_root);
    io.m_input_map[bgui::input_key::mouse_left] = bgui::input_action::press;
    frame();
    io.m_input_map[bgui::input_key::escape] = bgui::input_action::press;
    frame();
    io.m_input_map.clear(); frame();
    panel.save(); frame();
    ASSERT_TRUE(commons::load_editable_model(file, painted, error)) << error;
    EXPECT_FLOAT_EQ(editor::ui::rig_vertex_weight(painted.meshes[0].skin[2], "root"), painted_root);
    ASSERT_TRUE(panel.handle_history_shortcut(false));
    panel.save(); frame();
    ASSERT_TRUE(commons::load_editable_model(file, painted, error)) << error;
    EXPECT_FLOAT_EQ(editor::ui::rig_vertex_weight(painted.meshes[0].skin[2], "root"), 0);
}

TEST(ModelEditorTools, DragsExtrusionCutsInEachModeAndExtractsMeshSelection) {
    bgui::scoped_interface ui_scope;
    auto& io = bgui::get_context();
    io.m_size = {1000, 700};
    auto registry = std::make_shared<commons::ecs>();
    auto context = std::make_shared<editor::ui::editor_context>(registry);
    context->project_root = std::filesystem::temp_directory_path() /
        ("model-tools-" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
    std::filesystem::create_directories(context->project_root);
    struct cleanup {
        std::filesystem::path path;
        ~cleanup() { std::error_code error; std::filesystem::remove_all(path, error); }
    } guard{context->project_root};
    commons::editable_mesh_data mesh;
    mesh.vertices = {{{-1,-1,0},{},{}}, {{1,-1,0},{},{}}, {{1,1,0},{},{}}, {{-1,1,0},{},{}}};
    mesh.faces = {{0,1,2,3}};
    mesh.recalculate_normals();
    commons::editable_model_data data{{mesh, mesh, mesh}};
    const auto native = context->project_root / "quads.bmodel";
    std::string error;
    ASSERT_TRUE(commons::save_editable_model(native, data, error)) << error;
    auto entity = registry->create();
    registry->add<commons::renderer>(entity, new commons::model(native.string()));
    context->selected_entity = entity.id;
    auto& dock = bgui::get_layout().add<bgui::dock>();
    editor::ui::model_editor_view panel(context);
    panel.build(dock);
    bgui::on_update(); bgui::on_update();
    auto* image = find<bgui::image>(dock, [](auto& item) { return item.has_class("model-editor-preview"); });
    ASSERT_NE(image, nullptr);
    auto* extrude = find<bgui::button>(dock, [](auto& item) {
        return item.get_tooltip() == editor::ui::tr("Extrudar face (E)");
    });
    auto* cut = find<bgui::button>(dock, [](auto& item) {
        return item.get_tooltip() == editor::ui::tr("Loop Cut (Ctrl+R)");
    });
    ASSERT_NE(extrude, nullptr);
    ASSERT_NE(cut, nullptr);
    std::vector<bgui::button*> mesh_buttons;
    std::function<void(bgui::element&)> collect = [&](bgui::element& item) {
        if (auto* button = dynamic_cast<bgui::button*>(&item);
            button && button->get_label().get_buffer() == editor::ui::tr("Selecionar malha"))
            mesh_buttons.push_back(button);
        if (auto* layout = item.as_layout())
            for (auto& [layer, children] : layout->get_elements())
                for (auto& child : children) collect(*child);
    };
    const auto select_mesh = [&](std::size_t index) {
        mesh_buttons.clear();
        collect(dock);
        ASSERT_EQ(mesh_buttons.size(), 3u);
        mesh_buttons[index]->on_released();
    };
    const auto screen = [&](bgui::vec3 position) {
        const auto clip = panel.preview_camera().projMatriz * panel.preview_camera().viewMatrix *
            glm::vec4(position.x, position.y, position.z, 1.f);
        return bgui::vec2i{int(image->processed_x()+(clip.x/clip.w*.5f+.5f)*image->processed_width()),
            int(image->processed_y()+(.5f-clip.y/clip.w*.5f)*image->processed_height())};
    };
    select_mesh(0);
    extrude->on_released();
    const auto center = screen({0,0,0});
    const auto normal = screen({0,0,1}) - center;
    const auto axis_length = std::hypot(normal.x, normal.y);
    const bgui::vec2i along = axis_length < 4.f ? bgui::vec2i{0,-40} :
        bgui::vec2i{int(40 * normal.x / axis_length), int(40 * normal.y / axis_length)};
    io.m_mouse_position = center + along;
    bgui::on_update();
    io.m_input_map[bgui::input_key::mouse_left] = bgui::input_action::press;
    bgui::on_update();
    io.m_mouse_position = io.m_mouse_position + along;
    bgui::on_update();
    io.m_input_map.clear(); bgui::on_update();
    panel.save();
    commons::editable_model_data loaded;
    ASSERT_TRUE(commons::load_editable_model(native, loaded, error)) << error;
    ASSERT_EQ(loaded.meshes[0].faces.size(), 5u);
    EXPECT_GT(loaded.meshes[0].vertices[4].position.z, 0.f);
    EXPECT_EQ(loaded.meshes[1].faces.size(), 1u);
    ASSERT_TRUE(panel.handle_history_shortcut(false));
    panel.save();
    ASSERT_TRUE(commons::load_editable_model(native, loaded, error)) << error;
    EXPECT_EQ(loaded.meshes[0].faces.size(), 1u);

    // Cancelling restores geometry and leaves the operation available again.
    select_mesh(0);
    extrude->on_released();
    io.m_input_map[bgui::input_key::escape] = bgui::input_action::press;
    bgui::on_update();
    io.m_input_map.clear(); bgui::on_update();
    panel.save();
    ASSERT_TRUE(commons::load_editable_model(native, loaded, error)) << error;
    EXPECT_EQ(loaded.meshes[0].faces.size(), 1u);

    select_mesh(0);
    io.m_input_map[bgui::input_key::e] = bgui::input_action::press;
    bgui::on_update();
    io.m_input_map.clear(); bgui::on_update();
    io.m_input_map[bgui::input_key::mouse_left] = bgui::input_action::press;
    bgui::on_update();
    io.m_input_map.clear(); bgui::on_update();
    EXPECT_NE(find<bgui::text>(dock, [](auto& item) {
        return item.get_buffer() == "Extrusão sem deslocamento cancelada.";
    }), nullptr);

    for (auto mode : {editor::ui::model_selection_mode::object,
            editor::ui::model_selection_mode::faces, editor::ui::model_selection_mode::edges}) {
        context->model_selection = static_cast<int>(mode);
        bgui::on_update();
        cut->on_released();
        EXPECT_EQ(context->model_selection, static_cast<int>(mode));
        io.m_mouse_position = screen({0,0,0});
        bgui::on_update();
        io.m_input_map[bgui::input_key::mouse_left] = bgui::input_action::press;
        bgui::on_update();
        io.m_input_map.clear(); bgui::on_update();
        panel.save();
        ASSERT_TRUE(commons::load_editable_model(native, loaded, error)) << error;
        EXPECT_EQ(loaded.meshes[0].faces.size(), 1u);
        const bool horizontal = mode == editor::ui::model_selection_mode::edges;
        io.m_mouse_position = screen(horizontal ? bgui::vec3{.5f,0,0} : bgui::vec3{0,-.5f,0});
        bgui::on_update();
        io.m_input_map[bgui::input_key::mouse_left] = bgui::input_action::press;
        bgui::on_update();
        io.m_input_map.clear(); bgui::on_update();
        if (horizontal) io.m_mouse_position.y += 20;
        else io.m_mouse_position.x += 20;
        bgui::on_update();
        io.m_input_map[mode == editor::ui::model_selection_mode::faces
            ? bgui::input_key::mouse_left : bgui::input_key::mouse_right] = bgui::input_action::press;
        bgui::on_update();
        io.m_input_map.clear(); bgui::on_update();
        panel.save();
        ASSERT_TRUE(commons::load_editable_model(native, loaded, error)) << error;
        EXPECT_EQ(loaded.meshes[0].faces.size(), 2u);
        ASSERT_EQ(loaded.meshes[0].vertices.size(), 6u);
        if (mode == editor::ui::model_selection_mode::faces)
            EXPECT_GT(std::abs(loaded.meshes[0].vertices[4].position.x), .001f);
        else EXPECT_FLOAT_EQ(horizontal ? loaded.meshes[0].vertices[4].position.y :
            loaded.meshes[0].vertices[4].position.x, 0.f);
        EXPECT_EQ(context->model_selection, static_cast<int>(mode));
        ASSERT_TRUE(panel.handle_history_shortcut(false));
        panel.save();
        cut->on_released();
        io.m_mouse_position = screen({0,0,0});
        bgui::on_update();
        io.m_input_map[bgui::input_key::mouse_left] = bgui::input_action::press;
        bgui::on_update();
        io.m_input_map.clear(); bgui::on_update();
        io.m_input_map[bgui::input_key::escape] = bgui::input_action::press;
        bgui::on_update();
        io.m_input_map.clear(); bgui::on_update();
        panel.save();
        ASSERT_TRUE(commons::load_editable_model(native, loaded, error)) << error;
        EXPECT_EQ(loaded.meshes[0].faces.size(), 1u);
        EXPECT_EQ(loaded.meshes[0].vertices.size(), 4u);
    }

    auto* cube = find<bgui::button>(dock, [](auto& item) {
        return item.get_label().get_buffer() == editor::ui::tr("Cubo");
    });
    ASSERT_NE(cube, nullptr);
    cube->on_released(); bgui::on_update();
    panel.save();
    ASSERT_TRUE(commons::load_editable_model(native, loaded, error)) << error;
    const auto composed_faces = loaded.meshes[0].faces.size();
    EXPECT_GT(composed_faces, 1u);
    ASSERT_FALSE(loaded.meshes[0].face_groups.empty());
    EXPECT_EQ(loaded.meshes[0].face_groups.back().faces.size(), composed_faces - 1);
    cube->on_released(); bgui::on_update();
    panel.save();
    ASSERT_TRUE(commons::load_editable_model(native, loaded, error)) << error;
    EXPECT_EQ(loaded.meshes[0].faces.size(), 2 * composed_faces - 1);
    ASSERT_TRUE(panel.handle_history_shortcut(false));
    ASSERT_TRUE(panel.handle_history_shortcut(false));
    panel.save();
    ASSERT_TRUE(commons::load_editable_model(native, loaded, error)) << error;
    EXPECT_EQ(loaded.meshes[0].faces.size(), 1u);
    ASSERT_TRUE(panel.handle_history_shortcut(true));
    panel.save();
    ASSERT_TRUE(commons::load_editable_model(native, loaded, error)) << error;
    EXPECT_EQ(loaded.meshes[0].faces.size(), composed_faces);
    ASSERT_TRUE(panel.handle_history_shortcut(false));
    panel.save();

    select_mesh(0);
    bgui::on_update();
    io.m_input_map[bgui::input_key::left_shift] = bgui::input_action::press;
    select_mesh(1);
    bgui::on_update();
    io.m_input_map.clear();
    panel.request_extract(); bgui::on_update();
    auto* modal = find<bgui::modal>(bgui::get_layout(), [](auto&) { return true; });
    ASSERT_NE(modal, nullptr);
    auto* confirm = find<bgui::button>(*modal, [](auto& button) { return button.has_class("modal-confirm"); });
    ASSERT_NE(confirm, nullptr);
    auto* extract_name = find<bgui::inputbox>(*modal, [](auto&) { return true; });
    ASSERT_NE(extract_name, nullptr);
    EXPECT_EQ(extract_name->get_buffer(), "quads-malha-1");
    confirm->on_released(); bgui::on_update();
    ASSERT_TRUE(commons::load_editable_model(context->project_root /
        "assets/models/quads_parts/quads-malha-1.bmodel", loaded, error)) << error;
    EXPECT_EQ(loaded.meshes.size(), 2u);
}

TEST_F(EditorMenuTest, LoadingPreferencesPreserveLegacyAndUnknownSettings) {
    const auto path = editor::distribution::user_path("editor-features.json");
    std::ofstream(path) << R"({"visual_scripting":true,"other":42})";
    auto features = editor::ui::read_editor_features();
    EXPECT_TRUE(features.startup_screen);
    EXPECT_TRUE(features.loading_message);
    features.startup_screen = false;
    editor::ui::save_editor_features(features);
    features = editor::ui::read_editor_features();
    EXPECT_FALSE(features.startup_screen);
    EXPECT_TRUE(features.loading_message);
    features.loading_message = false;
    editor::ui::save_editor_features(features);
    editor::ui::save_visual_scripting_enabled(false);
    features = editor::ui::read_editor_features();
    EXPECT_FALSE(features.startup_screen);
    EXPECT_FALSE(features.loading_message);
    EXPECT_EQ(editor::ui::feature_document()["other"].GetInt(), 42);
}

TEST_F(EditorMenuTest, VisualScriptingDefaultsOffAndCanBeEnabledAndDisabled) {
    EXPECT_FALSE(editor::ui::visual_scripting_enabled());
    editor.set_workspace_mode(editor::ui::editor_workspace_mode::visual_scripting);
    EXPECT_EQ(context->workspace_mode, 0);
    editor::ui::save_visual_scripting_enabled(true);
    editor.refresh_feature_settings();
    editor.set_workspace_mode(editor::ui::editor_workspace_mode::visual_scripting);
    EXPECT_EQ(context->workspace_mode, 3);
    editor::ui::save_visual_scripting_enabled(false);
    editor.refresh_feature_settings();
    EXPECT_EQ(context->workspace_mode, 0);
}

TEST(ModelEditorSelection, LocalGizmoFollowsRotatedModelAndKeepsGeometryHistory) {
    bgui::scoped_interface ui_scope;
    auto& io = bgui::get_context();
    io.m_input_map.clear();
    io.m_size = {1000, 700};
    auto registry = std::make_shared<commons::ecs>();
    auto context = std::make_shared<editor::ui::editor_context>(registry);
    context->project_root =
        std::filesystem::temp_directory_path() /
        ("model-local-gizmo-" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
    std::filesystem::create_directories(context->project_root);
    const auto native = context->project_root / "triangle.bmodel";
    commons::editable_model_data geometry;
    const std::vector<commons::vertex> vertices{
        {{-1.f, -1.f, 0.f}, {}, {}}, {{1.f, -1.f, 0.f}, {}, {}}, {{0.f, 1.f, 0.f}, {}, {}}};
    geometry.meshes.push_back({vertices, {{0, 1, 2}}});
    std::string error;
    ASSERT_TRUE(commons::save_editable_model(native, geometry, error)) << error;
    auto entity = registry->create();
    auto transform = registry->get<commons::transform>(entity.id);
    transform->set_rotation({0.f, 0.f, 60.f});
    registry->add<commons::renderer>(entity, new commons::model(native.string()));
    context->select_entity(entity.id);
    auto& dock = bgui::get_layout().add<bgui::dock>();
    editor::ui::model_editor_view panel(context);
    panel.build(dock);
    bgui::on_update();
    bgui::on_update();
    auto* image = find<bgui::image>(dock, [](auto& item) { return item.has_class("model-editor-preview"); });
    ASSERT_NE(image, nullptr);
    const auto matrix = panel.preview_camera().projMatriz * panel.preview_camera().viewMatrix *
                        transform->get_world_model_matrix();
    const auto screen = [&](glm::vec3 position) {
        const auto clip = matrix * glm::vec4(position, 1.f);
        return bgui::vec2{image->processed_x() + (clip.x / clip.w * .5f + .5f) * image->processed_width(),
                          image->processed_y() + (.5f - clip.y / clip.w * .5f) * image->processed_height()};
    };
    const auto pivot = screen({0.f, -1.f / 3.f, 0.f});
    const auto axis = screen({1.f, -1.f / 3.f, 0.f}) - pivot;
    const auto direction = axis / std::sqrt(axis.x * axis.x + axis.y * axis.y);
    io.m_mouse_position = {int(std::round(pivot.x + direction.x * 50.f)),
                           int(std::round(pivot.y + direction.y * 50.f))};
    bgui::on_update();
    io.m_input_map[bgui::input_key::l] = bgui::input_action::press;
    bgui::on_update();
    io.m_input_map[bgui::input_key::mouse_left] = bgui::input_action::press;
    bgui::on_update();
    io.m_mouse_position = {int(std::round(pivot.x + direction.x * 70.f)),
                           int(std::round(pivot.y + direction.y * 70.f))};
    bgui::on_update();
    io.m_input_map.clear();
    bgui::on_update();
    auto* save = find<bgui::button>(
        dock, [](auto& item) { return item.get_label().get_buffer() == editor::ui::tr("Salvar .bmodel"); });
    ASSERT_NE(save, nullptr);
    save->on_released();
    bgui::on_update();
    commons::editable_model_data changed;
    ASSERT_TRUE(commons::load_editable_model(native, changed, error)) << error;
    const float movement = changed.meshes[0].vertices[0].position.x - vertices[0].position.x;
    EXPECT_GT(movement, .01f);
    for (std::size_t i = 0; i < vertices.size(); ++i) {
        EXPECT_NEAR(changed.meshes[0].vertices[i].position.x, vertices[i].position.x + movement, .001f);
        EXPECT_NEAR(changed.meshes[0].vertices[i].position.y, vertices[i].position.y, .001f);
        EXPECT_NEAR(changed.meshes[0].vertices[i].position.z, vertices[i].position.z, .001f);
    }
    ASSERT_TRUE(panel.handle_history_shortcut(false));
    save->on_released();
    bgui::on_update();
    commons::editable_model_data restored;
    ASSERT_TRUE(commons::load_editable_model(native, restored, error)) << error;
    for (std::size_t i = 0; i < vertices.size(); ++i)
        EXPECT_NEAR(restored.meshes[0].vertices[i].position.x, vertices[i].position.x, .001f);
    EXPECT_EQ(transform->get_rotation(), (bgui::vec3{0.f, 0.f, 60.f}));
    registry->entities.clear();
    std::filesystem::remove_all(context->project_root);
}

TEST_F(EditorMenuTest, CommandPaletteShortcutOpensOnceAndExecutesWorkspaceAction) {
    auto& input = bgui::get_context().m_input_map;
    input[bgui::input_key::left_control] = bgui::input_action::press;
    input[bgui::input_key::left_shift] = bgui::input_action::press;
    input[bgui::input_key::p] = bgui::input_action::press;
    editor.update();
    auto* search = find<bgui::inputbox>(bgui::get_layout(), [](auto& item) { return item.has_class("command-search"); });
    ASSERT_NE(search, nullptr);
    editor.update();
    EXPECT_EQ(search, find<bgui::inputbox>(bgui::get_layout(), [](auto& item) { return item.has_class("command-search"); }));
    input.clear();
    search->set_buffer("Workspace: Modelos");
    search->m_enter_func(search->get_buffer());
    bgui::on_update();
    EXPECT_EQ(context->workspace_mode, static_cast<int>(editor::ui::editor_workspace_mode::model_editing));
    EXPECT_EQ(find<bgui::inputbox>(bgui::get_layout(), [](auto& item) { return item.has_class("command-search"); }), nullptr);
}
