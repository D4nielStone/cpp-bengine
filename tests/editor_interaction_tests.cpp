#include <tuple>
#include <gtest/gtest.h>
#include <glad.h>
#define GLFW_INCLUDE_NONE
#include <bgui.hpp>
#include "camera_movement.hpp"
#include "scene_navigation.hpp"
#include "direction_gizmo.hpp"
#include "entity_picking_system.hpp"
#include "guizmo/transform_gizmo.hpp"
#include "guizmo_system.hpp"
#include "components_view.hpp"
#include "entities_view.hpp"

namespace {
template<class T, class Predicate>
T* find_element(bgui::element& root, Predicate predicate) {
    if (auto* item = dynamic_cast<T*>(&root); item && predicate(*item))
        return item;
    if (auto* layout = root.as_layout()) {
        for (auto& [layer, children] : layout->get_elements())
            for (auto& child : children)
                if (auto* result = find_element<T>(*child, predicate))
                    return result;
    }
    return nullptr;
}

class EditorInteractionTest : public testing::Test {
protected:
    bgui::scoped_interface ui_scope;
    std::shared_ptr<commons::ecs> registry = std::make_shared<commons::ecs>();
    std::shared_ptr<editor::ui::editor_context> context =
        std::make_shared<editor::ui::editor_context>(registry);

    void SetUp() override {
        auto& io = bgui::get_context();
        io.m_input_map.clear();
        io.m_char_buffer.clear();
        io.m_size = {900, 600};
        io.m_last_mouse_left = false;
        io.m_scroll_delta_y = 0.f;
        io.m_scroll_delta_x = 0.f;
        io.m_mouse_position = {200, 150};
    }
};
}

TEST_F(EditorInteractionTest, RightDragLooksAroundWithoutMovingTheEye) {
    auto& window = bgui::get_layout().add<bgui::window>("Viewport", true);
    window.style.layout.require_size(500.f, 400.f);
    auto& image = window.add<bgui::image>();
    image.set_size_mode(bgui::mode::match_parent, bgui::mode::match_parent);
    image.receives_input(true);
    bgui::on_update();
    bgui::get_context().m_mouse_position = {
        image.processed_x() + 80, image.processed_y() + 80
    };
    bgui::on_update();
    ASSERT_TRUE(editor::ui::viewport_owns_mouse(&image));
    auto entity = registry->create();
    registry->add<commons::camera>(entity);
    auto camera = registry->get<commons::camera>(entity.id);
    auto transform = registry->get<commons::transform>(entity.id);
    transform->set_position({2.f, 3.f, 4.f});
    float time = 0.f;
    editor::ui::camera_movement_system movement(camera, image, {}, [&]() { return time; });
    movement.setup(registry);
    bgui::get_context().m_input_map[bgui::input_key::mouse_right] =
        bgui::input_action::press;
    movement.update(registry);
    bgui::get_context().m_mouse_position.x += 40;
    time += 1.f / 60.f;
    movement.update(registry);
    EXPECT_GT(transform->get_rotation().y, 0.f);
    EXPECT_LT(transform->get_rotation().y, 6.f); // Lerp, not an immediate jump.
    EXPECT_EQ(transform->get_position(), (bgui::vec3{2.f, 3.f, 4.f}));
    bgui::get_context().m_input_map[bgui::input_key::mouse_right] = bgui::input_action::release;
    for (int frame = 0; frame < 60; ++frame) {
        time += 1.f / 60.f;
        movement.update(registry);
    }
    EXPECT_NEAR(transform->get_rotation().y, 6.f, 0.001f);
    EXPECT_EQ(transform->get_position(), (bgui::vec3{2.f, 3.f, 4.f}));
}

TEST_F(EditorInteractionTest, TrackpadPrimaryDragPanAndKeyboardNavigationUseLerp) {
    auto& window = bgui::get_layout().add<bgui::window>("Viewport", true);
    window.style.layout.require_size(500.f, 400.f);
    auto& image = window.add<bgui::image>();
    image.set_size_mode(bgui::mode::match_parent, bgui::mode::match_parent);
    image.receives_input(true);
    bgui::on_update();
    auto& io = bgui::get_context();
    io.m_mouse_position = {image.processed_x() + 80, image.processed_y() + 80};
    bgui::on_update();
    auto entity = registry->create();
    registry->add<commons::camera>(entity);
    auto transform = registry->get<commons::transform>(entity.id);
    float time = 0.f;
    editor::ui::camera_movement_system movement(
        registry->get<commons::camera>(entity.id), image, {}, [&]() { return time; });
    movement.setup(registry);
    io.m_input_map[bgui::input_key::left_control] = bgui::input_action::press;
    io.m_input_map[bgui::input_key::mouse_left] = bgui::input_action::press;
    movement.update(registry);
    io.m_mouse_position.x += 40;
    time += 1.f / 60.f;
    movement.update(registry);
    EXPECT_GT(transform->get_rotation().y, 0.f);
    EXPECT_LT(transform->get_rotation().y, 6.f);
    EXPECT_EQ(transform->get_position(), (bgui::vec3{0.f, 0.f, 0.f}));
    io.m_input_map[bgui::input_key::left_shift] = bgui::input_action::press;
    io.m_mouse_position.y += 20;
    time += 1.f / 60.f;
    movement.update(registry);
    EXPECT_GT(transform->get_position().y, 0.f);
    EXPECT_LT(transform->get_position().y, 0.4f);
    io.m_input_map[bgui::input_key::mouse_left] = bgui::input_action::release;
    io.m_input_map[bgui::input_key::left_shift] = bgui::input_action::release;
    io.m_input_map[bgui::input_key::w] = bgui::input_action::press;
    time += 1.f / 60.f;
    movement.update(registry);
    EXPECT_GT(transform->get_position().x, 0.f);
}

TEST_F(EditorInteractionTest, EntityDeleteActionHasAVisibleIconAndSupportsUndo) {
    auto entity = registry->create();
    auto owner = registry->create();
    registry->add<commons::code>(owner, "Control.lua");
    auto script = registry->get<commons::code>(owner.id);
    script->properties.push_back({"player", "entity", entity.id});
    context->selected_entity = entity.id;
    auto& dock = bgui::get_layout().add<bgui::dock>();
    editor::ui::entities_view panel(context);
    panel.build(dock);
    auto* remove = find_element<bgui::button>(dock, [](auto& item) {
        return item.has_class("entities-remove-button");
    });
    ASSERT_NE(remove, nullptr);
    EXPECT_NE(find_element<bgui::icon>(*remove, [](auto&) { return true; }), nullptr);
    remove->on_pressed();
    remove->on_released();
    bgui::on_update();
    EXPECT_FALSE(registry->is_alive(entity.id));
    EXPECT_EQ(std::get<std::uint32_t>(script->properties.front().value), 0u);
    ASSERT_TRUE(context->undo());
    EXPECT_TRUE(registry->is_alive(entity.id));
    EXPECT_EQ(std::get<std::uint32_t>(script->properties.front().value), entity.id);
    EXPECT_TRUE(registry->validate_invariants());
}

TEST_F(EditorInteractionTest, ExpandedHierarchyOnlyInvalidatesRowsWhenTheirStateChanges) {
    const auto entity = registry->create();
    auto& dock = bgui::get_layout().add<bgui::dock>();
    editor::ui::entities_view panel(context);
    panel.build(dock);

    auto* scene = find_element<bgui::tree>(dock, [](auto& item) {
        return item.label().get_buffer() == "Scene";
    });
    ASSERT_NE(scene, nullptr);
    scene->set_expanded(false);
    scene->set_expanded(true);
    auto* node = find_element<bgui::tree>(scene->children(), [](auto&) { return true; });
    ASSERT_NE(node, nullptr);
    auto& header = node->header();
    auto* eye = find_element<bgui::icon>(header, [](auto& item) {
        return item.get_buffer() == "\xef\x81\xae";
    });
    auto* key = find_element<bgui::icon>(header, [](auto& item) {
        return item.get_buffer() == "\xef\x82\x84";
    });
    ASSERT_NE(eye, nullptr);
    ASSERT_NE(key, nullptr);
    bgui::element* const widgets[] = {&header, eye, key};

    for (const auto& [selected, hidden, locked] : {
             std::tuple{false, false, false}, std::tuple{true, true, false},
             std::tuple{false, true, true}, std::tuple{false, false, false}}) {
        context->selected_entity.reset();
        context->selected_entities.clear();
        context->hidden_entities.clear();
        context->locked_entities.clear();
        if (selected)
            context->selected_entity = entity.id;
        if (hidden)
            context->hidden_entities.insert(entity.id);
        if (locked)
            context->locked_entities.insert(entity.id);
        panel.update();
        EXPECT_EQ(header.has_class("editor-entity-row-selected"), selected);
        EXPECT_EQ(eye->get_buffer(), hidden ? "\xef\x81\xb0" : "\xef\x81\xae");
        EXPECT_EQ(eye->has_class("entity-hidden-icon"), hidden);
        EXPECT_EQ(eye->has_class("entity-visible-icon"), !hidden);
        EXPECT_EQ(key->has_class("entity-locked-icon"), locked);
        EXPECT_EQ(key->has_class("entity-unlocked-icon"), !locked);

        for (auto* widget : widgets) {
            widget->clear_style_dirty();
            widget->clear_layout_dirty();
        }
        panel.update();
        for (const auto* widget : widgets) {
            EXPECT_FALSE(widget->is_style_dirty());
            EXPECT_FALSE(widget->is_layout_dirty());
        }
    }
}

TEST_F(EditorInteractionTest, HierarchySupportsControlShiftRangeSelection) {
    const auto first = registry->create();
    const auto second = registry->create();
    const auto third = registry->create();
    context->entity_names[first.id] = "First";
    context->entity_names[second.id] = "Second";
    context->entity_names[third.id] = "Third";
    auto& dock = bgui::get_layout().add<bgui::dock>();
    editor::ui::entities_view panel(context);
    panel.build(dock);
    bgui::on_update();

    auto* first_row = find_element<bgui::tree>(dock, [](auto& item) {
        return item.label().get_buffer() == "First";
    });
    auto* third_row = find_element<bgui::tree>(dock, [](auto& item) {
        return item.label().get_buffer() == "Third";
    });
    ASSERT_NE(first_row, nullptr);
    ASSERT_NE(third_row, nullptr);
    first_row->header().on_pressed();
    first_row->header().on_released();

    auto& input = bgui::get_context().m_input_map;
    input[bgui::input_key::left_control] = bgui::input_action::press;
    input[bgui::input_key::left_shift] = bgui::input_action::press;
    third_row->header().on_pressed();
    third_row->header().on_released();
    EXPECT_EQ(context->selected_entities,
        (std::unordered_set<std::uint32_t>{first.id, second.id, third.id}));
    EXPECT_TRUE(first_row->header().has_class("editor-hierarchy-row-selected"));

    input[bgui::input_key::left_control] = bgui::input_action::release;
    input[bgui::input_key::left_shift] = bgui::input_action::release;
    context->select_entity(std::nullopt);
    input[bgui::input_key::left_control] = bgui::input_action::press;
    input[bgui::input_key::a] = bgui::input_action::press;
    panel.update();
    EXPECT_EQ(context->selected_entities,
        (std::unordered_set<std::uint32_t>{first.id, second.id, third.id}));
}

TEST_F(EditorInteractionTest, EntityDeletionHistoryDoesNotKeepItsContextAlive) {
    for (const bool leave_in_redo : {false, true}) {
        auto entity = registry->create();
        std::weak_ptr<commons::transform> removed = registry->get<commons::transform>(entity.id);
        auto owner = std::make_shared<editor::ui::editor_context>(registry);
        std::weak_ptr<editor::ui::editor_context> weak_owner = owner;
        owner->selected_entity = entity.id;
        {
            bgui::dock dock;
            editor::ui::entities_view panel(owner);
            panel.build(dock);
            auto* remove = find_element<bgui::button>(dock, [](auto& item) {
                return item.has_class("entities-remove-button");
            });
            ASSERT_NE(remove, nullptr);
            remove->on_pressed();
            remove->on_released();
            bgui::on_update();
            ASSERT_FALSE(registry->is_alive(entity.id));
            if (leave_in_redo)
                ASSERT_TRUE(owner->undo());
        }
        owner.reset();
        EXPECT_TRUE(weak_owner.expired());
        registry->remove(entity.id);
        EXPECT_TRUE(removed.expired());
    }
}

TEST_F(EditorInteractionTest, InspectorExposesPbrFactorsAndNormalMap) {
    auto entity = registry->create();
    registry->add<commons::renderer>(entity, new commons::model());
    auto renderer = registry->get<commons::renderer>(entity.id);
    commons::material material;
    material.set_uniform("material.metallic", 0.2f);
    material.set_uniform("material.roughness", 0.6f);
    renderer->m_modelo->meshes.emplace_back(
        std::vector<commons::vertex>{}, std::vector<unsigned int>{}, material
    );
    context->selected_entity = entity.id;
    auto& dock = bgui::get_layout().add<bgui::dock>();
    editor::ui::components_view panel(context);
    panel.build(dock);
    panel.update();
    for (const auto* label : {"Metallic", "Roughness", "Ambient Occlusion", "Normal Map"}) {
        EXPECT_NE(find_element<bgui::text>(dock, [label](auto& item) {
            return item.get_buffer() == label;
        }), nullptr) << label;
    }
    auto* metallic = find_element<bgui::field>(dock, [](auto& item) {
        return item.get_label().get_buffer() == "Metallic";
    });
    ASSERT_NE(metallic, nullptr);
    metallic->get_inputbox().m_enter_func("0.85");
    EXPECT_FLOAT_EQ(renderer->m_modelo->meshes[0].getMaterial()
        .getUniforme("material.metallic").valor.f, 0.85f);
    ASSERT_TRUE(context->undo());
    EXPECT_FLOAT_EQ(renderer->m_modelo->meshes[0].getMaterial()
        .getUniforme("material.metallic").valor.f, 0.2f);
    panel.update();
    metallic = find_element<bgui::field>(dock, [](auto& item) {
        return item.get_label().get_buffer() == "Metallic";
    });
    ASSERT_NE(metallic, nullptr);
    EXPECT_EQ(metallic->get_inputbox().get_buffer(), "0.2");
}

TEST_F(EditorInteractionTest, DeleteDoesNotRemoveAnEntityWhileEditingText) {
    const auto entity = registry->create();
    context->selected_entity = entity.id;
    auto& dock = bgui::get_layout().add<bgui::dock>();
    editor::ui::entities_view panel(context);
    panel.build(dock);
    bgui::on_update();
    auto* input = find_element<bgui::inputbox>(dock, [](auto&) { return true; });
    ASSERT_NE(input, nullptr);
    auto& io = bgui::get_context();
    io.m_mouse_position = {input->processed_x() + input->processed_width() / 2,
        input->processed_y() + input->processed_height() / 2};
    io.m_input_map[bgui::input_key::mouse_left] = bgui::input_action::press;
    bgui::on_update();
    io.m_input_map[bgui::input_key::mouse_left] = bgui::input_action::release;
    bgui::on_update();
    ASSERT_EQ(bgui::get_keyboard_focus(), input);
    io.m_input_map[bgui::input_key::delete_key] = bgui::input_action::press;
    bgui::on_update();
    EXPECT_TRUE(registry->is_alive(entity.id));
    io.m_input_map[bgui::input_key::delete_key] = bgui::input_action::release;
    bgui::on_update();
    bgui::clear_keyboard_focus();
    io.m_input_map[bgui::input_key::delete_key] = bgui::input_action::press;
    bgui::on_update();
    EXPECT_FALSE(registry->is_alive(entity.id));
    ASSERT_TRUE(context->undo());
    EXPECT_TRUE(registry->is_alive(entity.id));
}

TEST_F(EditorInteractionTest, CameraModifierUsesOnlyLeftControlAndRespectsTextFocus) {
    auto& io = bgui::get_context();
    io.m_input_map[bgui::input_key::space] = bgui::input_action::press;
    EXPECT_FALSE(editor::ui::viewport_camera_modifier());
    io.m_input_map.clear();
    io.m_input_map[bgui::input_key::right_control] = bgui::input_action::press;
    EXPECT_FALSE(editor::ui::viewport_camera_modifier());
    io.m_input_map[bgui::input_key::left_control] = bgui::input_action::press;
    EXPECT_TRUE(editor::ui::viewport_camera_modifier());
    std::string text;
    auto& input = bgui::get_layout().add<bgui::inputbox>(text);
    bgui::focus_keyboard(input);
    EXPECT_FALSE(editor::ui::viewport_camera_modifier());
}

TEST_F(EditorInteractionTest, CameraForwardRemainsContinuousAcrossYawNinetyDegrees) {
    auto entity = registry->create();
    registry->add<commons::camera>(entity);
    auto camera = registry->get<commons::camera>(entity.id);
    auto transform = registry->get<commons::transform>(entity.id);
    for (float yaw : {89.f, 91.f, 179.f, 181.f, 269.f, 271.f, 359.f, 361.f}) {
        transform->set_rotation({20.f, yaw, 0.f});
        camera->getViewMatrix();
        EXPECT_NEAR(camera->forward.x, std::cos(glm::radians(yaw)) * std::cos(glm::radians(20.f)), 0.0001f);
        EXPECT_NEAR(camera->forward.y, std::sin(glm::radians(20.f)), 0.0001f);
        EXPECT_NEAR(camera->forward.z, std::sin(glm::radians(yaw)) * std::cos(glm::radians(20.f)), 0.0001f);
    }
}

TEST_F(EditorInteractionTest, GizmoContinuesWhenItsCenterLeavesViewport) {
    commons::camera camera;
    camera.projMatriz = glm::mat4(1.f);
    camera.viewMatrix = glm::mat4(1.f);
    commons::transform target;
    editor::transform_gizmo gizmo;
    const bgui::vec4i viewport{0, 0, 400, 400};
    ASSERT_TRUE(gizmo.update(camera, &target, viewport, {viewport}, {240, 200}, {}, true, true, true));
    gizmo.update(camera, &target, viewport, {viewport}, {600, 200}, {360, 0}, false, false, true);
    const auto outside = target.get_position();
    ASSERT_GT(outside.x, 1.f);
    gizmo.update(camera, &target, viewport, {viewport}, {620, 200}, {20, 0}, false, false, true);
    EXPECT_GT(target.get_position().x, outside.x);
    gizmo.update(camera, &target, viewport, {viewport}, {620, 200}, {}, false, false, false);
    EXPECT_FALSE(gizmo.is_dragging());
}

TEST_F(EditorInteractionTest, GizmoDragKeepsCaptureOutsideSceneWindow) {
    auto& window = bgui::get_layout().add<bgui::window>("Viewport", true);
    window.style.layout.require_size(500.f, 400.f);
    auto& image = window.add<bgui::image>();
    image.set_size_mode(bgui::mode::match_parent, bgui::mode::match_parent);
    image.receives_input(true);
    bgui::on_update();
    auto entity = registry->create();
    registry->add<commons::transform>(entity);
    context->selected_entity = entity.id;
    context->preferences.show_grid = false;
    auto camera = std::make_shared<commons::camera>();
    camera->projMatriz = glm::mat4(1.f);
    camera->viewMatrix = glm::mat4(1.f);
    auto state = std::make_shared<editor::ui::viewport_input_state>();
    editor::ui::guizmo_system overlay(camera, image, context, state, {});
    auto& io = bgui::get_context();
    io.m_mouse_position = {image.processed_x() + image.processed_width() / 2 + 40,
                           image.processed_y() + image.processed_height() / 2};
    bgui::on_update();
    bgui::draw_data draw;
    overlay.get_requires(&draw);
    io.m_input_map[bgui::input_key::mouse_left] = bgui::input_action::press;
    overlay.get_requires(&draw);
    ASSERT_TRUE(state->gizmo_active);
    auto transform = registry->get<commons::transform>(entity.id);
    io.m_mouse_position.x = 850;
    bgui::on_update();
    ASSERT_FALSE(editor::ui::viewport_owns_mouse(&image));
    overlay.get_requires(&draw);
    EXPECT_TRUE(state->gizmo_active);
    EXPECT_GT(transform->get_position().x, 0.f);
    io.m_input_map[bgui::input_key::mouse_left] = bgui::input_action::release;
    overlay.get_requires(&draw);
    EXPECT_FALSE(state->gizmo_active);
    EXPECT_FALSE(context->undo_stack.empty());
    context->undo();
    EXPECT_EQ(transform->get_position(), (bgui::vec3{0.f, 0.f, 0.f}));
}

TEST_F(EditorInteractionTest, InspectorUsesCompactAlignedPropertyRows) {
    auto entity = registry->create();
    registry->add<commons::camera>(entity);
    context->selected_entity = entity.id;
    auto& dock = bgui::get_layout().add<bgui::dock>();
    editor::ui::components_view panel(context);
    panel.build(dock);
    panel.update();
    auto* position = find_element<bgui::text>(dock, [](auto& item) {
        return item.get_buffer() == "Position";
    });
    auto* axis = find_element<bgui::text>(dock, [](auto& item) {
        return item.get_buffer() == "X";
    });
    ASSERT_NE(position, nullptr);
    ASSERT_NE(axis, nullptr);
    EXPECT_EQ(position->get_parent(), axis->get_parent()->get_parent());
    std::size_t row_children = 0;
    for (const auto& [layer, children] : position->get_parent()->as_layout()->get_elements())
        row_children += children.size();
    EXPECT_EQ(row_children, 2u);
    auto* fov = find_element<bgui::field>(dock, [](auto& item) {
        return item.get_label().get_buffer() == "Field of View";
    });
    auto* scale = find_element<bgui::field>(dock, [](auto& item) {
        return item.get_label().get_buffer() == "Orthographic Scale";
    });
    ASSERT_NE(fov, nullptr);
    ASSERT_NE(scale, nullptr);
    bgui::on_update();
    EXPECT_EQ(fov->get_inputbox().processed_x(), scale->get_inputbox().processed_x());
    EXPECT_EQ(fov->get_inputbox().processed_height(), 26);
    auto* rotation = find_element<bgui::text>(dock, [](auto& item) {
        return item.get_buffer() == "Rotation";
    });
    ASSERT_NE(rotation, nullptr);
    const auto* position_row = position->get_parent();
    const auto* rotation_row = rotation->get_parent();
    EXPECT_EQ(position_row->processed_height(), 26);
    EXPECT_EQ(rotation_row->processed_y() -
        (position_row->processed_y() + position_row->processed_height()), 2);
}

TEST_F(EditorInteractionTest, RotationGizmoUsesWorldQuaternionAndKeepsWorldRings) {
    commons::camera camera;
    camera.projMatriz = glm::perspective(glm::radians(45.f), 1.f, 0.1f, 100.f);
    camera.viewMatrix = glm::translate(glm::mat4(1.f), glm::vec3(0.f, 0.f, -5.f));
    commons::transform target({}, {35.f, 20.f, 15.f});
    const auto initial = target.get_world_model_matrix();
    editor::transform_gizmo gizmo;
    const bgui::vec4i viewport{0, 0, 400, 400};
    bgui::get_context().m_input_map[bgui::input_key::r] = bgui::input_action::press;
    // World Z ring: 74 pixels from center, away from the edge-on X/Y rings.
    ASSERT_TRUE(gizmo.update(camera, &target, viewport, {viewport}, {252, 148}, {}, true, true, true));
    EXPECT_EQ(target.get_rotation(), (bgui::vec3{35.f, 20.f, 15.f}));
    gizmo.update(camera, &target, viewport, {viewport}, {148, 148}, {-104, 0}, true, false, true);
    const auto expected = glm::rotate(glm::mat4(1.f), glm::radians(90.f), glm::vec3(0, 0, 1)) * initial;
    const auto actual = target.get_world_model_matrix();
    for (int c = 0; c < 3; ++c)
        for (int r = 0; r < 3; ++r)
            EXPECT_NEAR(actual[c][r], expected[c][r], 0.001f);
    gizmo.update(camera, &target, viewport, {viewport}, {148, 148}, {}, true, false, false);
    // Ring remains in world XY after releasing an already rotated object.
    ASSERT_TRUE(gizmo.update(camera, &target, viewport, {viewport}, {252, 148}, {}, true, true, true));
}

TEST_F(EditorInteractionTest, RotationClockShowsSweepAndDisappearsOnRelease) {
    commons::camera camera;
    camera.projMatriz = glm::mat4(1.f);
    camera.viewMatrix = glm::mat4(1.f);
    commons::transform target;
    editor::transform_gizmo gizmo;
    const bgui::vec4i viewport{0, 0, 400, 400};
    bgui::get_context().m_input_map[bgui::input_key::r] = bgui::input_action::press;
    ASSERT_TRUE(gizmo.update(camera, &target, viewport, {viewport}, {252, 148}, {}, true, true, true));
    auto& draw = bgui::get_draw_list();
    draw.clear();
    gizmo.update(camera, &target, viewport, {viewport}, {148, 148}, {-104, 0}, true, false, true);
    int sector_vertices = 0;
    for (const auto& vertex : draw.get_vertices()) {
        if (std::abs(vertex.m_color.w - 0.22f) < 0.001f) {
            ++sector_vertices;
            EXPECT_GE(vertex.m_position.x, 0.f);
            EXPECT_LE(vertex.m_position.x, 400.f);
            EXPECT_LE(vertex.m_position.y, 200.001f);
        }
    }
    EXPECT_GT(sector_vertices, 0);
    draw.clear();
    gizmo.update(camera, &target, viewport, {viewport}, {148, 148}, {}, true, false, false);
    for (const auto& vertex : draw.get_vertices())
        EXPECT_NE(vertex.m_color.w, 0.22f);
}

TEST_F(EditorInteractionTest, RotationUsesPlaneAngleForObliqueRingAndAccumulatesTurns) {
    commons::camera camera;
    camera.projMatriz = glm::ortho(-2.f, 2.f, -2.f, 2.f, -10.f, 10.f);
    camera.viewMatrix = glm::rotate(glm::mat4(1.f), glm::radians(60.f), glm::vec3(1, 0, 0));
    commons::transform target;
    editor::transform_gizmo gizmo;
    const bgui::vec4i viewport{0, 0, 400, 400};
    bgui::get_context().m_input_map[bgui::input_key::r] = bgui::input_action::press;
    ASSERT_TRUE(gizmo.update(camera, &target, viewport, {viewport}, {252, 174}, {}, true, true, true));
    // Equal world-plane angles are not equal screen polar angles on this ellipse.
    const std::vector<bgui::vec2i> points{{148,174}, {148,226}, {252,226}, {252,174}, {148,174}};
    for (const auto& point : points)
        gizmo.update(camera, &target, viewport, {viewport}, point, {}, true, false, true);
    const auto expected = glm::rotate(glm::mat4(1.f), glm::radians(90.f), glm::vec3(0, 0, 1));
    const auto actual = target.get_world_model_matrix();
    for (int c = 0; c < 3; ++c)
        for (int r = 0; r < 3; ++r)
            EXPECT_NEAR(actual[c][r], expected[c][r], 0.001f);
}

TEST_F(EditorInteractionTest, WorldRotationGizmoRespectsRotatedParent) {
    auto parent_entity = registry->create();
    registry->add<commons::transform>(parent_entity);
    auto child_entity = registry->create();
    registry->add<commons::transform>(child_entity);
    auto parent = registry->get<commons::transform>(parent_entity.id);
    auto child = registry->get<commons::transform>(child_entity.id);
    parent->set_rotation({30.f, 20.f, 10.f});
    child->set_rotation({15.f, 25.f, 35.f});
    ASSERT_TRUE(child->set_parent(parent_entity.id, false));
    const auto initial = child->get_world_model_matrix();
    commons::camera camera;
    camera.projMatriz = glm::mat4(1.f);
    camera.viewMatrix = glm::mat4(1.f);
    editor::transform_gizmo gizmo;
    const bgui::vec4i viewport{0, 0, 400, 400};
    bgui::get_context().m_input_map[bgui::input_key::r] = bgui::input_action::press;
    ASSERT_TRUE(gizmo.update(camera, child.get(), viewport, {viewport}, {252, 148}, {}, true, true, true));
    gizmo.update(camera, child.get(), viewport, {viewport}, {148, 148}, {-104, 0}, true, false, true);
    const auto expected = glm::rotate(glm::mat4(1.f), glm::radians(90.f), glm::vec3(0, 0, 1)) * initial;
    const auto actual = child->get_world_model_matrix();
    for (int c = 0; c < 3; ++c)
        for (int r = 0; r < 3; ++r)
            EXPECT_NEAR(actual[c][r], expected[c][r], 0.001f);
}

TEST_F(EditorInteractionTest, EdgeOnRotationRemainsFiniteAndReversesWithDrag) {
    commons::camera camera;
    camera.projMatriz = glm::mat4(1.f);
    camera.viewMatrix = glm::mat4(1.f);
    commons::transform target;
    editor::transform_gizmo gizmo;
    const bgui::vec4i viewport{0, 0, 400, 400};
    bgui::get_context().m_input_map[bgui::input_key::r] = bgui::input_action::press;
    ASSERT_TRUE(gizmo.update(camera, &target, viewport, {viewport}, {200, 148}, {}, true, true, true));
    gizmo.update(camera, &target, viewport, {viewport}, {200, 170}, {0, 22}, true, false, true);
    EXPECT_GT(std::abs(target.get_rotation().x), 1.f);
    gizmo.update(camera, &target, viewport, {viewport}, {200, 148}, {0, -22}, true, false, true);
    const auto actual = target.get_world_model_matrix();
    for (int c = 0; c < 4; ++c)
        for (int r = 0; r < 4; ++r)
            EXPECT_NEAR(actual[c][r], c == r ? 1.f : 0.f, 0.001f);
}

TEST_F(EditorInteractionTest, InspectorComponentsAreIndependentTreesAndPickerFollowsThem) {
    auto entity = registry->create();
    context->selected_entity = entity.id;
    auto& dock = bgui::get_layout().add<bgui::dock>();
    editor::ui::components_view panel(context);
    panel.build(dock);
    panel.update();
    auto* transform = find_element<bgui::tree>(dock, [](auto& item) {
        return item.label().get_buffer() == "Transform";
    });
    auto* add = find_element<bgui::combo_box>(dock, [](auto& item) {
        return item.has_class("component-picker");
    });
    ASSERT_NE(transform, nullptr);
    ASSERT_NE(add, nullptr);
    EXPECT_EQ(transform->get_parent(), add->get_parent());
    EXPECT_TRUE(transform->has_icon());
    bgui::on_update();
    EXPECT_GT(add->processed_y(), transform->processed_y());
}

TEST_F(EditorInteractionTest, InspectorAddsAndEditsSoundComponents) {
    auto entity = registry->create();
    context->selected_entity = entity.id;
    auto& dock = bgui::get_layout().add<bgui::dock>();
    editor::ui::components_view panel(context);
    panel.build(dock);
    panel.update();

    const auto choose = [&](const std::string& label) {
        auto* picker=find_element<bgui::combo_box>(dock, [](auto& item){return item.has_class("component-picker");});
        ASSERT_NE(picker,nullptr);
        picker->on_clicked();
        auto* option=find_element<bgui::button>(bgui::get_layout(),[&](auto& item){
            return item.has_class("combo-box-option") && item.get_label().get_buffer()==label;
        });
        ASSERT_NE(option,nullptr);
        option->on_released();
        bgui::on_update();
        panel.update();
    };
    choose("Sound Player");
    auto player = registry->get<commons::sound_player>(entity.id);
    ASSERT_NE(player, nullptr);
    EXPECT_NE(find_element<bgui::tree>(dock, [](auto& item) {
        return item.label().get_buffer() == "Sound Player";
    }), nullptr);
    auto* radius = find_element<bgui::field>(dock, [](auto& item) {
        return item.get_label().get_buffer() == "Area Radius";
    });
    ASSERT_NE(radius, nullptr);
    radius->get_inputbox().m_enter_func("24");
    EXPECT_FLOAT_EQ(player->radius, 24.f);
    ASSERT_TRUE(context->undo());
    EXPECT_FLOAT_EQ(player->radius, 10.f);
    ASSERT_TRUE(context->redo());
    EXPECT_FLOAT_EQ(player->radius, 24.f);

    choose("Sound Listener");
    EXPECT_NE(registry->get<commons::sound_listener>(entity.id), nullptr);
    EXPECT_NE(find_element<bgui::tree>(dock, [](auto& item) {
        return item.label().get_buffer() == "Sound Listener";
    }), nullptr);
}

TEST_F(EditorInteractionTest, ParentedCameraKeepsPitchAndYawAcrossFullTurns) {
    auto parent = registry->create();
    auto child = registry->create();
    registry->add<commons::camera>(child);
    auto body = registry->get<commons::transform>(parent.id);
    auto eye = registry->get<commons::transform>(child.id);
    ASSERT_TRUE(eye->set_parent(parent.id, false));
    eye->set_rotation({20.f, 0.f, 0.f});
    body->set_scale({2.f, 0.5f, 3.f});
    auto camera = registry->get<commons::camera>(child.id);
    for (float yaw : {-721.f, -181.f, -91.f, -89.f, 89.f, 91.f, 181.f, 361.f, 721.f}) {
        body->set_rotation({0.f, yaw, 0.f});
        camera->getViewMatrix();
        EXPECT_NEAR(camera->forward.x, std::cos(glm::radians(yaw)) * std::cos(glm::radians(20.f)), 0.0001f);
        EXPECT_NEAR(camera->forward.y, std::sin(glm::radians(20.f)), 0.0001f);
        EXPECT_NEAR(camera->forward.z, -std::sin(glm::radians(yaw)) * std::cos(glm::radians(20.f)), 0.0001f);
    }
}

TEST_F(EditorInteractionTest, SwitchingOrbitalAndNormalPreservesEyeAndChangesDragPivot) {
    auto& window = bgui::get_layout().add<bgui::window>("Viewport", true);
    window.style.layout.require_size(500.f, 400.f);
    auto& image = window.add<bgui::image>();
    image.set_size_mode(bgui::mode::match_parent, bgui::mode::match_parent);
    image.receives_input(true);
    bgui::on_update();
    auto& io = bgui::get_context();
    io.m_mouse_position = {image.processed_x() + 80, image.processed_y() + 80};
    bgui::on_update();
    auto entity = registry->create();
    registry->add<commons::camera>(entity);
    auto eye = registry->get<commons::transform>(entity.id);
    eye->set_position({2.f, 3.f, 4.f});
    float time = 0.f;
    editor::ui::camera_movement_system movement(
        registry->get<commons::camera>(entity.id), image, {}, [&] { return time; });
    movement.setup(registry);
    movement.set_orbital(true);
    ASSERT_TRUE(movement.is_orbital());
    EXPECT_EQ(eye->get_position(), (bgui::vec3{2.f, 3.f, 4.f}));
    io.m_input_map[bgui::input_key::mouse_right] = bgui::input_action::press;
    movement.update(registry);
    io.m_mouse_position.x += 100;
    for (int i = 0; i < 90; ++i) { time += 1.f / 60.f; movement.update(registry); }
    auto position = eye->get_position();
    EXPECT_GT((position - bgui::vec3{2.f, 3.f, 4.f}).length(), 1.f);
    EXPECT_NEAR((position - bgui::vec3{12.f, 3.f, 4.f}).length(), 10.f, 0.001f);
    movement.set_orbital(false);
    ASSERT_FALSE(movement.is_orbital());
    io.m_mouse_position.x += 100;
    for (int i = 0; i < 90; ++i) { time += 1.f / 60.f; movement.update(registry); }
    EXPECT_EQ(eye->get_position(), position);
}

TEST_F(EditorInteractionTest, SelectedOrbitUsesWorldPivotAndObjectRelativeDistance) {
    auto& window = bgui::get_layout().add<bgui::window>("Viewport", true);
    window.style.layout.require_size(500.f, 400.f);
    auto& image = window.add<bgui::image>();
    image.set_size_mode(bgui::mode::match_parent, bgui::mode::match_parent);
    image.receives_input(true);
    bgui::on_update();
    auto camera_entity = registry->create();
    registry->add<commons::camera>(camera_entity);
    auto camera = registry->get<commons::camera>(camera_entity.id);
    auto eye = registry->get<commons::transform>(camera_entity.id);
    auto parent = registry->create();
    auto target_entity = registry->create();
    auto target = registry->get<commons::transform>(target_entity.id);
    registry->get<commons::transform>(parent.id)->set_position({20.f, 0.f, 0.f});
    target->set_parent(parent.id, false);
    target->set_position({3.f, 4.f, 5.f});
    const auto initial_distance = editor::ui::selected_orbit_distance(*target, nullptr, 45.f);
    target->set_scale({4.f, 4.f, 4.f});
    const auto large = editor::ui::selected_orbit_distance(*target, nullptr, 45.f);
    EXPECT_NEAR(large, initial_distance * 4.f, 0.001f);
    float time = 0.f;
    editor::ui::camera_movement_system movement(camera, image, {}, [&] { return time; });
    movement.setup(registry);
    movement.focus_orbit_target(target, large);
    for (int i = 0; i < 100; ++i) { time += 1.f / 60.f; movement.update(registry); }
    EXPECT_NEAR((eye->get_position() - target->get_world_position()).length(), large, 0.001f);
    EXPECT_NEAR(eye->get_position().x, 23.f - large, 0.001f);
    target->set_position({5.f, 4.f, 5.f});
    for (int i = 0; i < 100; ++i) { time += 1.f / 60.f; movement.update(registry); }
    EXPECT_NEAR(eye->get_position().x, 25.f - large, 0.001f);
}

TEST_F(EditorInteractionTest, PrimaryDragRotatesWithoutSelectingAndGizmoBlocksCamera) {
    auto& window = bgui::get_layout().add<bgui::window>("Viewport", true);
    window.style.layout.require_size(500.f, 400.f);
    auto& image = window.add<bgui::image>();
    image.set_size_mode(bgui::mode::match_parent, bgui::mode::match_parent);
    image.receives_input(true);
    bgui::on_update();
    auto& io = bgui::get_context();
    io.m_mouse_position = {image.processed_x() + 80, image.processed_y() + 80};
    bgui::on_update();
    auto entity = registry->create();
    registry->add<commons::camera>(entity);
    auto camera = registry->get<commons::camera>(entity.id);
    auto eye = registry->get<commons::transform>(entity.id);
    auto state = std::make_shared<editor::ui::viewport_input_state>();
    float time = 0.f;
    editor::ui::camera_movement_system movement(camera, image, state, [&] { return time; });
    editor::ui::entity_picking_system picker(camera, image, context, state);
    context->selected_entity = entity.id;
    movement.setup(registry);
    picker.setup(registry);
    io.m_input_map[bgui::input_key::mouse_left] = bgui::input_action::press;
    movement.update(registry); picker.update(registry);
    io.m_mouse_position.x += 40;
    time += 1.f / 60.f;
    movement.update(registry); picker.update(registry);
    EXPECT_GT(eye->get_rotation().y, 0.f);
    io.m_input_map[bgui::input_key::mouse_left] = bgui::input_action::release;
    picker.update(registry);
    EXPECT_EQ(context->selected_entity, entity.id);
    // Let smoothing settle before checking that a new gizmo drag adds no rotation.
    for (int i = 0; i < 100; ++i) { time += 1.f / 60.f; movement.update(registry); }
    const auto rotation = eye->get_rotation();
    state->gizmo_active = true;
    io.m_input_map[bgui::input_key::mouse_left] = bgui::input_action::press;
    movement.update(registry);
    io.m_mouse_position.x += 80;
    time += 1.f / 60.f;
    movement.update(registry);
    EXPECT_NEAR(eye->get_rotation().y, rotation.y, 0.001f);
    state->gizmo_active = false;
    io.m_input_map[bgui::input_key::mouse_left] = bgui::input_action::release;
    picker.update(registry);
    io.m_input_map[bgui::input_key::mouse_left] = bgui::input_action::press;
    picker.update(registry);
    EXPECT_EQ(context->selected_entity, entity.id);
    io.m_input_map[bgui::input_key::mouse_left] = bgui::input_action::release;
    picker.update(registry);
    EXPECT_FALSE(context->selected_entity); // Short click on empty space still selects/clears.
}

TEST_F(EditorInteractionTest, InspectorShadowControlsSupportUndoAndRedo) {
    auto entity = registry->create();
    registry->add<commons::renderer>(entity, new commons::model());
    registry->add<commons::directional_light>(entity);
    const auto renderer = registry->get<commons::renderer>(entity.id);
    const auto light = registry->get<commons::directional_light>(entity.id);
    context->selected_entity = entity.id;
    auto& dock = bgui::get_layout().add<bgui::dock>();
    editor::ui::components_view panel(context);
    panel.build(dock);
    panel.update();
    for (const auto& [label, value] : {std::pair{"Cast Shadows", &renderer->cast_shadows},
            {"Receive Shadows", &renderer->receive_shadows}, {"Shadows", &light->shadows}}) {
        auto* checkbox = find_element<bgui::checkbox>(dock, [label](auto& item) {
            return item.get_label().get_buffer() == label;
        });
        ASSERT_NE(checkbox, nullptr) << label;
        EXPECT_TRUE(*value);
        checkbox->on_clicked();
        EXPECT_FALSE(*value);
        ASSERT_TRUE(context->undo());
        EXPECT_TRUE(*value);
        ASSERT_TRUE(context->redo());
        EXPECT_FALSE(*value);
    }
    auto* resolution = find_element<bgui::field>(dock, [](auto& item) {
        return item.get_label().get_buffer() == "Shadow Resolution";
    });
    ASSERT_NE(resolution, nullptr);
    resolution->get_inputbox().m_enter_func("1024");
    EXPECT_EQ(light->shadow_resolution, 1024);
    ASSERT_TRUE(context->undo());
    EXPECT_EQ(light->shadow_resolution, 2048);
    ASSERT_TRUE(context->redo());
    EXPECT_EQ(light->shadow_resolution, 1024);
    resolution->get_inputbox().m_enter_func("-5");
    EXPECT_EQ(light->shadow_resolution, 128);
    resolution->get_inputbox().m_enter_func("99999");
    EXPECT_EQ(light->shadow_resolution, 8192);
    auto* distance = find_element<bgui::field>(dock, [](auto& item) {
        return item.get_label().get_buffer() == "Shadow Distance";
    });
    ASSERT_NE(distance, nullptr);
    distance->get_inputbox().m_enter_func("75");
    EXPECT_FLOAT_EQ(light->shadow_distance, 75.f);
    ASSERT_TRUE(context->undo());
    EXPECT_FLOAT_EQ(light->shadow_distance, 50.f);
}

TEST_F(EditorInteractionTest, InspectorKeepsSectionExpansionAcrossRefreshes) {
    auto entity = registry->create();
    context->selected_entity = entity.id;
    auto& dock = bgui::get_layout().add<bgui::dock>();
    editor::ui::components_view panel(context);
    panel.build(dock);
    panel.update();

    auto* section = find_element<bgui::tree>(dock, [](auto& item) {
        return item.label().get_buffer() == "Transform";
    });
    ASSERT_NE(section, nullptr);
    ASSERT_TRUE(section->is_expanded());
    section->set_expanded(false);

    panel.refresh();
    panel.update();

    section = find_element<bgui::tree>(dock, [](auto& item) {
        return item.label().get_buffer() == "Transform";
    });
    ASSERT_NE(section, nullptr);
    EXPECT_FALSE(section->is_expanded());
}

TEST_F(EditorInteractionTest, InspectorRefreshesUnfocusedInputsWhenPropertiesChange) {
    auto entity = registry->create();
    auto transform = registry->get<commons::transform>(entity.id);
    ASSERT_NE(transform, nullptr);
    transform->set_position({2.25f, 3.5f, 4.75f});
    context->selected_entity = entity.id;
    auto& dock = bgui::get_layout().add<bgui::dock>();
    editor::ui::components_view panel(context);
    panel.build(dock);
    panel.update();

    auto* x_input = find_element<bgui::inputbox>(dock, [](auto& item) {
        return item.get_buffer() == "2.25";
    });
    ASSERT_NE(x_input, nullptr);
    transform->set_position({7.25f, 8.5f, 9.75f});
    panel.update();

    x_input = find_element<bgui::inputbox>(dock, [](auto& item) {
        return item.get_buffer() == "7.25";
    });
    EXPECT_NE(x_input, nullptr);
    EXPECT_NE(find_element<bgui::inputbox>(dock, [](auto& item) {
        return item.get_buffer() == "8.5";
    }), nullptr);
    EXPECT_NE(find_element<bgui::inputbox>(dock, [](auto& item) {
        return item.get_buffer() == "9.75";
    }), nullptr);

    ASSERT_NE(x_input, nullptr);
    x_input->set_focused(true);
    x_input->set_buffer("editing");
    transform->set_position({6.f, 8.5f, 9.75f});
    panel.update();
    EXPECT_EQ(x_input->get_buffer(), "editing");
    x_input->set_focused(false);
    panel.update();
    EXPECT_EQ(x_input->get_buffer(), "6");
}

TEST_F(EditorInteractionTest, SpotShadowControlsSupportUndoRedoAndClampValues) {
    auto entity = registry->create();
    registry->add<commons::spot_light>(entity);
    const auto light = registry->get<commons::spot_light>(entity.id);
    context->selected_entity = entity.id;
    auto& dock = bgui::get_layout().add<bgui::dock>();
    editor::ui::components_view panel(context);
    panel.build(dock);
    panel.update();
    for (const auto& [label, member] : {
        std::pair{"Shadows", &commons::spot_light::shadows}}) {
        auto* toggle = find_element<bgui::checkbox>(dock, [label](auto& item) {
            return item.get_label().get_buffer() == label;
        });
        ASSERT_NE(toggle, nullptr);
        toggle->on_clicked();
        EXPECT_FALSE(light.get()->*member);
        ASSERT_TRUE(context->undo());
        EXPECT_TRUE(light.get()->*member);
        ASSERT_TRUE(context->redo());
        EXPECT_FALSE(light.get()->*member);
    }
    for (const auto& [label, member, initial, updated, maximum] : {
        std::tuple{"Shadow Distance", &commons::spot_light::shadow_distance, 50.f, 75.f, 10000.f},
        {"Shadow Bias", &commons::spot_light::shadow_bias, 0.001f, 0.002f, 0.1f},
        {"Shadow Strength", &commons::spot_light::shadow_strength, 1.f, 0.5f, 1.f}}) {
        auto* field = find_element<bgui::field>(dock, [label](auto& item) {
            return item.get_label().get_buffer() == label;
        });
        ASSERT_NE(field, nullptr);
        field->get_inputbox().m_enter_func(std::to_string(updated));
        EXPECT_FLOAT_EQ(light.get()->*member, updated);
        ASSERT_TRUE(context->undo());
        EXPECT_FLOAT_EQ(light.get()->*member, initial);
        ASSERT_TRUE(context->redo());
        EXPECT_FLOAT_EQ(light.get()->*member, updated);
        field->get_inputbox().m_enter_func("99999");
        EXPECT_FLOAT_EQ(light.get()->*member, maximum);
    }
}

TEST_F(EditorInteractionTest, CameraPostProcessingControlsSupportUndoAndRedo) {
    auto entity = registry->create();
    registry->add<commons::camera>(entity);
    const auto camera = registry->get<commons::camera>(entity.id);
    context->selected_entity = entity.id;
    auto& dock = bgui::get_layout().add<bgui::dock>();
    editor::ui::components_view panel(context);
    panel.build(dock);
    panel.update();

    using mode = commons::ambient_occlusion_mode;
    auto* picker = find_element<bgui::combo_box>(dock, [](auto& item) {
        return item.get_selected_option() == "Off";
    });
    ASSERT_NE(picker, nullptr);
    picker->set_selected_index(static_cast<std::size_t>(mode::gtao));
    EXPECT_EQ(camera->config.post_processing.occlusion, mode::gtao);
    ASSERT_TRUE(context->undo());
    EXPECT_EQ(camera->config.post_processing.occlusion, mode::off);
    ASSERT_TRUE(context->redo());
    EXPECT_EQ(camera->config.post_processing.occlusion, mode::gtao);
}

TEST_F(EditorInteractionTest, SpotLightColorUsesColorPickerAndSupportsUndoRedo) {
    auto entity = registry->create();
    registry->add<commons::spot_light>(entity);
    const auto light = registry->get<commons::spot_light>(entity.id);
    light->color = {0.2f, 0.4f, 0.6f};
    context->selected_entity = entity.id;
    auto& dock = bgui::get_layout().add<bgui::dock>();
    editor::ui::components_view panel(context);
    panel.build(dock);
    panel.update();

    auto* picker = find_element<bgui::color_picker>(dock, [](auto&) { return true; });
    ASSERT_NE(picker, nullptr);
    EXPECT_FLOAT_EQ(picker->get_color().x, 0.2f);
    EXPECT_FLOAT_EQ(picker->get_color().y, 0.4f);
    EXPECT_FLOAT_EQ(picker->get_color().z, 0.6f);
    const auto expect_color = [&light](const bgui::vec3& expected) {
        EXPECT_NEAR(light->color.x, expected.x, 0.0001f);
        EXPECT_NEAR(light->color.y, expected.y, 0.0001f);
        EXPECT_NEAR(light->color.z, expected.z, 0.0001f);
    };
    picker->set_color({0.8f, 0.3f, 0.1f, 1.f});
    expect_color({0.8f, 0.3f, 0.1f});
    ASSERT_TRUE(context->undo());
    expect_color({0.2f, 0.4f, 0.6f});
    ASSERT_TRUE(context->redo());
    expect_color({0.8f, 0.3f, 0.1f});
}


TEST_F(EditorInteractionTest, InspectorAddsNavigatesDuplicatesAndRemovesMeshInstances) {
    auto entity = registry->create();
    auto geometry = std::make_unique<commons::model>();
    geometry->meshes.emplace_back(std::vector<commons::vertex>{},
        std::vector<unsigned int>{}, commons::material{});
    registry->add<commons::renderer>(entity, geometry.release());
    auto renderer = registry->get<commons::renderer>(entity.id);
    auto& mesh = renderer->m_modelo->meshes.front();
    context->selected_entity = entity.id;
    auto& dock = bgui::get_layout().add<bgui::dock>();
    editor::ui::components_view panel(context);
    panel.build(dock);
    panel.update();

    const auto button = [&](const std::string& action) {
        return find_element<bgui::button>(dock, [&](auto& item) {
            return item.id == "instance-" + action + "-0";
        });
    };
    const auto click = [&](const std::string& action) {
        auto* control = button(action);
        ASSERT_NE(control, nullptr) << action;
        control->on_pressed();
        control->on_released();
        bgui::on_update();
        panel.update();
    };
    const auto index = [&] {
        auto* input = find_element<bgui::inputbox>(dock, [](auto& item) { return item.id == "instance-index-0"; });
        EXPECT_NE(input, nullptr);
        return input ? input->get_buffer() : std::string{};
    };

    EXPECT_EQ(button("remove"), nullptr);
    auto transform = registry->get<commons::transform>(entity.id);
    transform->set_position({3, 0, 0});
    click("add");
    ASSERT_EQ(mesh.instances().size(), 1u);
    EXPECT_EQ(index(), "1");
    EXPECT_EQ(mesh.instances()[0].get_position(), (bgui::vec3{3, 0, 0}));
    transform->set_position({5, 0, 0});
    click("add");
    ASSERT_EQ(mesh.instances().size(), 2u);
    EXPECT_EQ(index(), "2");
    click("previous");
    EXPECT_EQ(index(), "1");
    click("next");
    EXPECT_EQ(index(), "2");
    click("next");
    EXPECT_EQ(index(), "1");
    auto* input = find_element<bgui::inputbox>(dock, [](auto& item) { return item.id == "instance-index-0"; });
    ASSERT_NE(input, nullptr);
    input->m_enter_func("2");
    panel.update();
    EXPECT_EQ(index(), "2");
    click("previous");
    click("duplicate");
    ASSERT_EQ(mesh.instances().size(), 3u);
    EXPECT_EQ(index(), "2");
    EXPECT_EQ(mesh.instances()[0].get_position(), mesh.instances()[1].get_position());
    EXPECT_EQ(mesh.instances()[2].get_position(), (bgui::vec3{5, 0, 0}));
    EXPECT_NE(mesh.instances()[0].target, mesh.instances()[1].target);

    click("remove");
    ASSERT_EQ(mesh.instances().size(), 2u);
    EXPECT_EQ(mesh.instances()[1].get_position(), (bgui::vec3{5, 0, 0}));
    ASSERT_TRUE(context->undo());
    ASSERT_EQ(mesh.instances().size(), 3u);
    ASSERT_TRUE(context->undo());
    ASSERT_EQ(mesh.instances().size(), 2u);
    ASSERT_TRUE(context->redo());
    ASSERT_EQ(mesh.instances().size(), 3u);
    ASSERT_TRUE(context->redo());
    EXPECT_EQ(mesh.instances().size(), 2u);
}

TEST_F(EditorInteractionTest, InspectorExposesBodyTypesAndColliderControlsWithHistory) {
    auto entity = registry->create();
    registry->add<commons::physics>(entity);
    auto physics = registry->get<commons::physics>(entity.id);
    context->selected_entity = entity.id;
    auto& dock = bgui::get_layout().add<bgui::dock>();
    editor::ui::components_view panel(context); panel.build(dock); panel.update();
    auto* type = find_element<bgui::combo_box>(dock, [](auto& item) {
        return item.get_selected_option() == "Rigid Body";
    });
    auto* shape = find_element<bgui::combo_box>(dock, [](auto& item) {
        return item.get_selected_option() == "Box";
    });
    ASSERT_NE(type, nullptr); ASSERT_NE(shape, nullptr);
    // Programmatic selection follows the same callback as user selection.
    type->set_selected_index(1);
    EXPECT_EQ(physics->type, commons::physics::body_type::character);
    EXPECT_EQ(physics->m_rigid_body->getAngularFactor(), btVector3(0,0,0));
    ASSERT_TRUE(context->undo());
    EXPECT_EQ(physics->type, commons::physics::body_type::rigid);
    ASSERT_TRUE(context->redo());
    shape->set_selected_index(2);
    EXPECT_EQ(physics->e_forma, commons::physics::shapes::forma_esfera);
    auto* trigger = find_element<bgui::checkbox>(dock, [](auto& item) {
        return item.get_label().get_buffer() == "Trigger";
    });
    ASSERT_NE(trigger, nullptr); trigger->on_clicked(); EXPECT_TRUE(physics->trigger);
    ASSERT_TRUE(context->undo()); EXPECT_FALSE(physics->trigger);
    auto* enabled = find_element<bgui::checkbox>(dock, [](auto& item) {
        return item.get_label().get_buffer() == "Collision Enabled";
    });
    ASSERT_NE(enabled, nullptr); enabled->on_clicked(); EXPECT_FALSE(physics->collision_enabled);
    registry->remove(entity.id);
}


TEST_F(EditorInteractionTest, ColliderFitAndRotationOffsetsAreAvailableInTheInspector) {
    auto entity = registry->create(); registry->add<commons::physics>(entity);
    auto body = registry->get<commons::physics>(entity.id);
    context->selected_entity = entity.id;
    auto& dock = bgui::get_layout().add<bgui::dock>();
    editor::ui::components_view panel(context); panel.build(dock); panel.update();
    auto* fit = find_element<bgui::checkbox>(dock, [](auto& item) {
        return item.get_label().get_buffer() == "Fit to Model";
    });
    ASSERT_NE(fit,nullptr); EXPECT_TRUE(body->fit_to_model);
    fit->on_clicked(); EXPECT_FALSE(body->fit_to_model);
    ASSERT_TRUE(context->undo()); EXPECT_TRUE(body->fit_to_model);
    EXPECT_NE(find_element<bgui::text>(dock, [](auto& item) {
        return item.get_buffer() == "Rotation Offset";
    }),nullptr);
    registry->remove(entity.id);
}

TEST_F(EditorInteractionTest, InspectorOffersModelColliderForEntitiesWithRenderer) {
    auto entity = registry->create();
    auto* geometry = new commons::model();
    geometry->meshes.emplace_back(std::vector<commons::vertex>{
        {{-1,-1,-1},{0,1,0},{0,0}}, {{1,-1,-1},{0,1,0},{1,0}},
        {{0,1,-1},{0,1,0},{0.5f,1}}, {{0,0,1},{0,1,0},{0.5f,0.5f}}
    }, std::vector<unsigned int>{}, commons::material{});
    registry->add<commons::renderer>(entity, geometry);
    registry->add<commons::physics>(entity, true);
    auto physics = registry->get<commons::physics>(entity.id);
    context->selected_entity = entity.id;
    auto& dock = bgui::get_layout().add<bgui::dock>();
    editor::ui::components_view panel(context);
    panel.build(dock);
    panel.update();

    auto* shape = find_element<bgui::combo_box>(dock, [](auto& item) {
        return item.get_selected_option() == "Box";
    });
    ASSERT_NE(shape, nullptr);
    shape->set_selected_index(6);
    EXPECT_EQ(physics->e_forma, commons::physics::shapes::mesh_shape);
    ASSERT_EQ(physics->m_forma->getShapeType(), CONVEX_HULL_SHAPE_PROXYTYPE);
    panel.refresh();
    panel.update();
    auto* model_collider = find_element<bgui::combo_box>(dock, [](auto& item) {
        return item.get_selected_option() == "Convex Hull";
    });
    ASSERT_NE(model_collider, nullptr);
    model_collider->set_selected_index(1);
    EXPECT_EQ(
        physics->model_collider,
        commons::physics::model_collider_type::concave
    );
    EXPECT_EQ(physics->m_forma->getShapeType(), TRIANGLE_MESH_SHAPE_PROXYTYPE);
    ASSERT_TRUE(context->undo());
    EXPECT_EQ(
        physics->model_collider,
        commons::physics::model_collider_type::convex
    );
    ASSERT_TRUE(context->redo());
    EXPECT_EQ(
        physics->model_collider,
        commons::physics::model_collider_type::concave
    );
    panel.refresh();
    panel.update();
    model_collider = find_element<bgui::combo_box>(dock, [](auto& item) {
        return item.get_selected_option() == "Concave Mesh";
    });
    ASSERT_NE(model_collider, nullptr);
    ASSERT_TRUE(context->undo());
    EXPECT_EQ(
        physics->model_collider,
        commons::physics::model_collider_type::convex
    );
    ASSERT_TRUE(context->undo());
    EXPECT_EQ(physics->e_forma, commons::physics::shapes::box_shape);
    ASSERT_TRUE(context->redo());
    EXPECT_EQ(physics->e_forma, commons::physics::shapes::mesh_shape);
    registry->remove(entity.id);
}

TEST_F(EditorInteractionTest, InspectorTextureMappingSupportsUndoAndRedo) {
    auto entity = registry->create();
    registry->add<commons::renderer>(entity, new commons::model());
    auto renderer = registry->get<commons::renderer>(entity.id);
    renderer->m_modelo->meshes.emplace_back(std::vector<commons::vertex>{},
        std::vector<unsigned int>{}, commons::material{});
    context->selected_entity = entity.id;
    auto& dock = bgui::get_layout().add<bgui::dock>();
    editor::ui::components_view panel(context);
    panel.build(dock); panel.update();
    for (const auto& factor : commons::texture_factors) {
        auto* field = find_element<bgui::field>(dock, [&](auto& item) {
            return item.get_label().get_buffer() == factor.label;
        });
        ASSERT_NE(field, nullptr);
        EXPECT_EQ(field->get_inputbox().get_buffer(), factor.fallback == 0 ? "0" : "1");
        field->get_inputbox().m_enter_func("-2.5");
        auto value = [&]() { return commons::pbr_value(renderer->m_modelo->meshes[0].getMaterial(), factor); };
        EXPECT_FLOAT_EQ(value(), -2.5f);
        ASSERT_TRUE(context->undo()); EXPECT_FLOAT_EQ(value(), factor.fallback);
        ASSERT_TRUE(context->redo()); EXPECT_FLOAT_EQ(value(), -2.5f);
    }
    auto* world = find_element<bgui::checkbox>(dock, [](auto& item) {
        return item.get_label().get_buffer() == "WorldTexture";
    });
    ASSERT_NE(world, nullptr);
    world->on_clicked();
    EXPECT_TRUE(commons::world_texture(renderer->m_modelo->meshes[0].getMaterial()));
    ASSERT_TRUE(context->undo());
    EXPECT_FALSE(commons::world_texture(renderer->m_modelo->meshes[0].getMaterial()));
    ASSERT_TRUE(context->redo());
    EXPECT_TRUE(commons::world_texture(renderer->m_modelo->meshes[0].getMaterial()));
}

TEST(DirectionGizmo, ProjectsWorldAxesUsingViewRotationOnly) {
    const auto identity = editor::ui::direction_gizmo_axes(glm::mat4(1.f));
    EXPECT_FLOAT_EQ(identity[0].x, 1.f);
    EXPECT_FLOAT_EQ(identity[1].y, 1.f);
    EXPECT_FLOAT_EQ(identity[2].z, 1.f);
    auto view = glm::lookAt(glm::vec3(4, 0, 0), glm::vec3(0), glm::vec3(0, 1, 0));
    const auto axes = editor::ui::direction_gizmo_axes(view);
    EXPECT_NEAR(axes[0].z, 1.f, 0.0001f);
    EXPECT_NEAR(axes[2].x, -1.f, 0.0001f);
    view[3] = glm::vec4(100, 200, 300, 1);
    const auto moved = editor::ui::direction_gizmo_axes(view);
    EXPECT_EQ(axes, moved);
}

TEST(DirectionGizmo, FitsTopRightWithScalingAndSmallViewports) {
    const auto rect = editor::ui::direction_gizmo_rect({20, 30, 800, 600}, 2.f);
    EXPECT_EQ(rect.x, 596);
    EXPECT_EQ(rect.y, 54);
    EXPECT_EQ(rect.z, 200);
    const auto small_viewport = editor::ui::direction_gizmo_rect({0, 0, 70, 60}, 1.f);
    EXPECT_EQ(small_viewport.z, 36);
    EXPECT_EQ(small_viewport.x + small_viewport.z, 58);
    EXPECT_EQ(editor::ui::direction_gizmo_rect({0, 0, 0, 0}, 1.f).z, 0);
}

TEST_F(EditorInteractionTest, DirectionGizmoDrawsInsideViewportWithoutTakingInput) {
    auto& root = bgui::get_layout();
    auto& image = root.add<bgui::image>();
    image.set_final_rect(20, 30, 800, 600);
    auto camera = std::make_shared<commons::camera>();
    auto& gizmo = root.add<editor::ui::direction_gizmo, bgui::layer::overlay>(camera, image);
    gizmo.on_update();
    bgui::draw_data data;
    gizmo.get_requires(&data);
    // The global draw list is rendered after all windows, even modal windows.
    EXPECT_TRUE(data.m_draw_list.get_vertices().empty());
    ASSERT_EQ(data.m_quad_requires.size(), 1u);
    const auto& call = data.m_quad_requires.front();
    EXPECT_EQ(call.m_rect.x, gizmo.processed_x());
    EXPECT_EQ(call.m_rect.y, gizmo.processed_y());
    EXPECT_EQ(call.m_rect.z, gizmo.processed_width());
    EXPECT_EQ(call.m_material.m_shader_tag, "ui::image");
    EXPECT_TRUE(call.m_material.m_texture.m_has_alpha);
    EXPECT_FALSE(call.m_material.m_texture.m_buffer.empty());
    EXPECT_FALSE(gizmo.receives_input());
    EXPECT_FALSE(gizmo.supports_render_cache());
}

TEST_F(EditorInteractionTest, DirectionGizmoStaysBeforeLaterWindowsAndModals) {
    auto& root = bgui::get_layout();
    auto& scene = root.add<bgui::window>("Scene", true);
    auto& image = scene.add<bgui::image>();
    image.set_final_rect(0, 0, 800, 600);
    auto camera = std::make_shared<commons::camera>();
    auto& gizmo = scene.add<editor::ui::direction_gizmo, bgui::layer::overlay>(camera, image);
    gizmo.on_update();
    auto& window = root.add<bgui::window>("Floating", true);
    auto& modal = root.add<bgui::modal, bgui::layer::overlay>();
    bgui::draw_data data;
    data.m_clip_rect = {0, 0, 900, 600};
    gizmo.get_requires(&data);
    window.bgui::element::get_requires(&data);
    modal.bgui::element::get_requires(&data);
    EXPECT_TRUE(data.m_draw_list.get_vertices().empty());
    ASSERT_EQ(data.m_quad_requires.size(), 3u);
    EXPECT_EQ(data.m_quad_requires.front().m_material.m_shader_tag, "ui::image");
    data.m_quad_requires.pop();
    EXPECT_NE(data.m_quad_requires.front().m_material.m_shader_tag, "ui::image");
    data.m_quad_requires.pop();
    EXPECT_NE(data.m_quad_requires.front().m_material.m_shader_tag, "ui::image");
}

TEST_F(EditorInteractionTest, DirectionGizmoTextureTracksRotationAndScale) {
    auto& root = bgui::get_layout();
    auto& image = root.add<bgui::image>();
    image.set_final_rect(0, 0, 800, 600);
    auto camera = std::make_shared<commons::camera>();
    camera->viewMatrix = glm::mat4(1.f);
    auto& gizmo = root.add<editor::ui::direction_gizmo>(camera, image);
    gizmo.on_update();
    bgui::draw_data first;
    gizmo.get_requires(&first);
    const auto original = first.m_quad_requires.front().m_material.m_texture;
    ASSERT_FALSE(original.m_buffer.empty());
    EXPECT_EQ(original.m_buffer[3], 0); // Transparent outside the disk.
    bgui::draw_data second;
    gizmo.get_requires(&second);
    EXPECT_EQ(second.m_quad_requires.front().m_material.m_texture.m_revision, original.m_revision);
    camera->viewMatrix = glm::lookAt(glm::vec3(4, 0, 0), glm::vec3(0), glm::vec3(0, 1, 0));
    bgui::draw_data rotated;
    gizmo.get_requires(&rotated);
    const auto changed = rotated.m_quad_requires.front().m_material.m_texture;
    EXPECT_GT(changed.m_revision, original.m_revision);
    EXPECT_NE(changed.m_buffer, original.m_buffer);
    image.set_final_rect(0, 0, 70, 60);
    gizmo.on_update();
    bgui::draw_data resized;
    gizmo.get_requires(&resized);
    EXPECT_EQ(resized.m_quad_requires.front().m_material.m_texture.m_buffer.size(), 36u * 36u * 4u);
}

TEST_F(EditorInteractionTest, CameraInspectorUsesOneCubemapImageAndSupportsUndo) {
    auto entity = registry->create(); registry->add<commons::camera>(entity);
    auto camera = registry->get<commons::camera>(entity.id);
    camera->config.skybox_image = "assets/original-cross.png";
    context->selected_entity = entity.id;
    auto& dock = bgui::get_layout().add<bgui::dock>();
    editor::ui::components_view panel(context); panel.build(dock); panel.update();
    auto* image = find_element<bgui::inputbox>(dock, [](auto& field) {
        return field.get_buffer() == "assets/original-cross.png";
    });
    ASSERT_NE(image, nullptr);
    EXPECT_EQ(find_element<bgui::text>(dock, [](auto& text) {
        return text.get_buffer() == "Right (+X)";
    }), nullptr);
    image->m_enter_func("assets/new-cross.png");
    EXPECT_EQ(camera->config.skybox_image, "assets/new-cross.png");
    ASSERT_TRUE(context->undo()); EXPECT_EQ(camera->config.skybox_image, "assets/original-cross.png");
    ASSERT_TRUE(context->redo()); EXPECT_EQ(camera->config.skybox_image, "assets/new-cross.png");
    registry->entities.clear();
}

namespace {
class helper_test_panel final : public editor::ui::panel {
public:
    std::vector<std::pair<std::function<void()>, std::function<void()>>> edits;
    void build(bgui::dock&) override {}
    void update() override {}
protected:
    void record_edit(std::function<void()> undo, std::function<void()> redo) override {
        edits.emplace_back(std::move(undo), std::move(redo));
    }
};
}

TEST_F(EditorInteractionTest, PanelFloatBindingValidatesInputAndRecordsHistory) {
    helper_test_panel panel;
    bgui::linear root(bgui::orientation::vertical);
    float value = 2.f;
    panel.add_float(root, "Value", &value);
    auto* field = find_element<bgui::field>(root, [](const auto&) { return true; });
    ASSERT_NE(field, nullptr);
    for (const char* invalid : {"nan", "inf", "1junk", "", "1e100"}) {
        field->get_inputbox().m_enter_func(invalid);
        EXPECT_EQ(value, 2.f);
    }
    EXPECT_TRUE(panel.edits.empty());
    field->get_inputbox().m_enter_func("3.5");
    EXPECT_EQ(value, 3.5f);
    ASSERT_EQ(panel.edits.size(), 1u);
    panel.edits.back().first();
    EXPECT_EQ(value, 2.f);
    panel.edits.back().second();
    EXPECT_EQ(value, 3.5f);
}

TEST_F(EditorInteractionTest, PanelVectorBindingEditsOnlySelectedAxis) {
    helper_test_panel panel;
    bgui::linear root(bgui::orientation::vertical);
    bgui::vec3 value{1.f, 2.f, 3.f};
    panel.add_vec_field(root, "Vector", &value);
    auto* input = find_element<bgui::inputbox>(root, [](const auto&) { return true; });
    ASSERT_NE(input, nullptr);
    input->m_enter_func("4");
    EXPECT_EQ(value, (bgui::vec3{4.f, 2.f, 3.f}));
    ASSERT_EQ(panel.edits.size(), 1u);
    panel.edits.back().first();
    EXPECT_EQ(value, (bgui::vec3{1.f, 2.f, 3.f}));
}

TEST_F(EditorInteractionTest, PanelBindingsRejectNullStorage) {
    helper_test_panel panel;
    bgui::linear root(bgui::orientation::vertical);
    EXPECT_THROW(panel.add_float(root, "Value", static_cast<float*>(nullptr)), std::invalid_argument);
    EXPECT_THROW(panel.add_vec_field(root, "Vector", static_cast<bgui::vec3*>(nullptr)), std::invalid_argument);
    EXPECT_THROW(panel.add_color(root, static_cast<bgui::color*>(nullptr)), std::invalid_argument);
}

TEST_F(EditorInteractionTest, PanelHistoryReadsCurrentBoundValue) {
    helper_test_panel panel;
    bgui::linear root(bgui::orientation::vertical);
    float value = 2.f;
    panel.add_float(root, "Value", &value);
    auto* field = find_element<bgui::field>(root, [](const auto&) { return true; });
    ASSERT_NE(field, nullptr);
    value = 7.f;
    field->get_inputbox().m_enter_func("9");
    ASSERT_EQ(panel.edits.size(), 1u);
    panel.edits.back().first();
    EXPECT_EQ(value, 7.f);
}


TEST_F(EditorInteractionTest, EditorCameraInspectorExposesEnvironmentWithoutComponentManagement) {
    auto entity = registry->create();
    registry->add<commons::camera>(entity);
    auto camera = registry->get<commons::camera>(entity.id);
    context->editor_camera_entity = entity.id;
    context->selected_entity = entity.id;
    auto& dock = bgui::get_layout().add<bgui::dock>();
    editor::ui::components_view panel(context);
    panel.build(dock);
    panel.update();
    EXPECT_NE(find_element<bgui::text>(dock, [](auto& text) {
        return text.get_buffer() == "Editor Camera";
    }), nullptr);
    EXPECT_EQ(find_element<bgui::button>(dock, [](auto& button) {
        return button.get_label().get_buffer() == "Add Component";
    }), nullptr);
    auto* section = find_element<bgui::tree>(dock, [](auto& tree) {
        return tree.label().get_buffer() == "Camera";
    });
    ASSERT_NE(section, nullptr);
    EXPECT_EQ(find_element<bgui::button>(section->header(), [](auto& button) { return button.has_class("component-remove-button"); }), nullptr);
    auto* fov = find_element<bgui::field>(dock, [](auto& field) {
        return field.get_label().get_buffer() == "Field of View";
    });
    ASSERT_NE(fov, nullptr);
    fov->get_inputbox().m_enter_func("200");
    EXPECT_FLOAT_EQ(camera->config.fov, 179.f);
    auto* near_clip = find_element<bgui::field>(dock, [](auto& field) {
        return field.get_label().get_buffer() == "Near Clip";
    });
    ASSERT_NE(near_clip, nullptr);
    near_clip->get_inputbox().m_enter_func("0.25");
    EXPECT_FLOAT_EQ(camera->config.corte_curto, 0.25f);
    ASSERT_TRUE(context->undo());
    EXPECT_FLOAT_EQ(camera->config.corte_curto, 0.1f);
    ASSERT_TRUE(context->redo());
    EXPECT_FLOAT_EQ(camera->config.corte_curto, 0.25f);
    auto* atmosphere = find_element<bgui::color_picker>(dock, [](auto& picker) {
        return std::abs(picker.get_color().x - 0.16f) < 0.0001f;
    });
    ASSERT_NE(atmosphere, nullptr);
    atmosphere->set_color({0.4f, 0.25f, 0.55f, 1.f});
    EXPECT_FLOAT_EQ(camera->config.atmosphere_zenith.x, 0.4f);
    ASSERT_TRUE(context->undo());
    EXPECT_FLOAT_EQ(camera->config.atmosphere_zenith.x, 0.16f);
    auto* image = find_element<bgui::inputbox>(dock, [](auto& field) {
        return field.get_buffer().empty();
    });
    ASSERT_NE(image, nullptr);
    image->m_enter_func("assets/editor-sky.png");
    EXPECT_EQ(camera->config.skybox_image, "assets/editor-sky.png");
    ASSERT_TRUE(context->undo());
    EXPECT_TRUE(camera->config.skybox_image.empty());
    auto* fog_enabled = find_element<bgui::checkbox>(dock, [](auto& item) {
        return item.get_label().get_buffer() == "Enable Fog";
    });
    ASSERT_NE(fog_enabled, nullptr);
    fog_enabled->on_clicked();
    EXPECT_TRUE(camera->config.fog_enabled);
    ASSERT_TRUE(context->undo());
    EXPECT_FALSE(camera->config.fog_enabled);
    ASSERT_TRUE(context->redo());
    EXPECT_TRUE(camera->config.fog_enabled);
    auto* fog_density = find_element<bgui::field>(dock, [](auto& item) {
        return item.get_label().get_buffer() == "Fog Density";
    });
    ASSERT_NE(fog_density, nullptr);
    fog_density->get_inputbox().m_enter_func("0.04");
    EXPECT_FLOAT_EQ(camera->config.fog_density, 0.04f);
    ASSERT_TRUE(context->undo());
    EXPECT_FLOAT_EQ(camera->config.fog_density, 0.01f);
    auto* fog_min_distance = find_element<bgui::field>(dock, [](auto& item) {
        return item.get_label().get_buffer() == "Fog Min Distance";
    });
    ASSERT_NE(fog_min_distance, nullptr);
    fog_min_distance->get_inputbox().m_enter_func("25");
    EXPECT_FLOAT_EQ(camera->config.fog_min_distance, 25.f);
    ASSERT_TRUE(context->undo());
    EXPECT_FLOAT_EQ(camera->config.fog_min_distance, 0.f);
    auto* fog_max_distance = find_element<bgui::field>(dock, [](auto& item) {
        return item.get_label().get_buffer() == "Fog Max Distance";
    });
    ASSERT_NE(fog_max_distance, nullptr);
    fog_max_distance->get_inputbox().m_enter_func("500");
    EXPECT_FLOAT_EQ(camera->config.fog_max_distance, 500.f);
    ASSERT_TRUE(context->undo());
    EXPECT_FLOAT_EQ(camera->config.fog_max_distance, 300.f);
    fog_max_distance->get_inputbox().m_enter_func("0");
    EXPECT_FLOAT_EQ(camera->config.fog_max_distance, 300.f);
    auto* fog_picker = find_element<bgui::color_picker>(dock, [](auto& picker) {
        return picker.has_class("inspector-fog-color");
    });
    ASSERT_NE(fog_picker, nullptr);
    fog_picker->set_color({0.2f, 0.78f, 0.86f, 1.f});
    EXPECT_FLOAT_EQ(camera->config.fog_color.r, 0.2f);
    ASSERT_TRUE(context->undo());
    EXPECT_FLOAT_EQ(camera->config.fog_color.r, 0.43f);
    registry->entities.clear();
}

TEST_F(EditorInteractionTest, GizmoScreenSizeStaysConstantAtExtremeZoom) {
    commons::camera camera;
    camera.viewMatrix = glm::mat4(1.f);
    commons::transform target;
    const bgui::vec4i viewport{0,0,400,400};
    for (const float zoom : {1e-6f, 1.f, 1e6f}) {
        editor::transform_gizmo gizmo;
        camera.projMatriz = glm::mat4(1.f);
        camera.projMatriz[0][0] = zoom;
        camera.projMatriz[1][1] = zoom;
        auto& draw = bgui::get_draw_list();
        draw.clear();
        gizmo.update(camera,&target,viewport,{viewport},{0,0},{},false,false,false);
        float extent = 0.f;
        for (const auto& v : draw.get_vertices()) extent = std::max(extent,std::abs(v.m_position.x-200.f));
        EXPECT_NEAR(extent,82.f,2.f) << zoom;
        draw.clear();
        bgui::get_context().m_input_map[bgui::input_key::r] = bgui::input_action::press;
        gizmo.update(camera,&target,viewport,{viewport},{0,0},{},true,false,false);
        float radius = 0.f;
        for (const auto& v : draw.get_vertices()) {
            const auto p=v.m_position-bgui::vec2{200.f,200.f};
            radius=std::max(radius,std::sqrt(p.x*p.x+p.y*p.y));
        }
        EXPECT_NEAR(radius,74.f,3.f) << zoom;
        bgui::get_context().m_input_map.clear();
    }
}

TEST_F(EditorInteractionTest, GizmoKeepsNearCameraDepthAxisAtFixedScreenSize) {
    commons::camera camera;
    camera.viewMatrix=glm::mat4(1.f);
    camera.projMatriz=glm::perspective(glm::radians(75.f),1.f,.001f,100.f);
    commons::transform target;
    target.set_position({.02f,.02f,-.1f});
    const bgui::vec4i viewport{0,0,400,400};
    editor::transform_gizmo gizmo;
    auto& draw=bgui::get_draw_list(); draw.clear();
    gizmo.update(camera,&target,viewport,{viewport},{0,0},{},false,false,false);
    const auto clip=camera.projMatriz*glm::vec4(.02f,.02f,-.1f,1.f);
    const bgui::vec2 center{(clip.x/clip.w*.5f+.5f)*400,(.5f-clip.y/clip.w*.5f)*400};
    float radius=0.f;
    for (const auto& vertex : draw.get_vertices()) if (vertex.m_color.b > vertex.m_color.r+.2f && vertex.m_color.b > vertex.m_color.g+.2f) {
        const auto p=vertex.m_position-center;
        radius=std::max(radius,std::sqrt(p.x*p.x+p.y*p.y));
    }
    EXPECT_NEAR(radius,82.f,2.f);
}

TEST(EditorSelection, AdditiveSelectionTogglesAndReplacementClears) {
    auto registry = std::make_shared<commons::ecs>();
    editor::ui::editor_context context(registry);
    auto first = registry->create();
    auto second = registry->create();
    context.select_entity(first.id);
    context.select_entity(second.id, true);
    EXPECT_EQ(context.selected_entities.size(), 2u);
    context.select_entity(second.id, true);
    EXPECT_EQ(context.selected_entity, first.id);
    context.select_entity(second.id);
    EXPECT_EQ(context.selected_entities.size(), 1u);
    context.select_entity(std::nullopt);
    EXPECT_TRUE(context.selected_entities.empty());
    EXPECT_FALSE(context.selected_entity);
}

TEST_F(EditorInteractionTest, HierarchyGroupsSelectionAndUndoesInOneStep) {
    auto first = registry->create();
    auto second = registry->create();
    registry->add<commons::transform>(first);
    registry->add<commons::transform>(second);
    registry->get<commons::transform>(first.id)->set_position({2.f, 3.f, 4.f});
    context->select_entity(first.id);
    context->select_entity(second.id, true);
    auto& dock = bgui::get_layout().add<bgui::dock>();
    editor::ui::entities_view panel(context);
    panel.build(dock);
    bgui::on_update();
    auto* button = find_element<bgui::button>(dock, [](auto& item) {
        return item.get_label().get_buffer() == editor::ui::tr("Agrupar");
    });
    ASSERT_NE(button, nullptr);
    button->on_pressed(); button->on_released();
    bgui::on_update();
    ASSERT_TRUE(context->selected_entity);
    const auto group = *context->selected_entity;
    EXPECT_EQ(registry->get<commons::transform>(first.id)->parent_id, group);
    EXPECT_EQ(registry->get<commons::transform>(second.id)->parent_id, group);
    EXPECT_EQ(registry->get<commons::transform>(first.id)->get_position(), (bgui::vec3{2.f, 3.f, 4.f}));
    ASSERT_TRUE(context->undo());
    EXPECT_FALSE(registry->is_alive(group));
    EXPECT_EQ(registry->get<commons::transform>(first.id)->parent_id, 0u);
    ASSERT_TRUE(context->redo());
    EXPECT_TRUE(registry->is_alive(group));
    EXPECT_EQ(registry->get<commons::transform>(first.id)->parent_id, group);
}

TEST_F(EditorInteractionTest, LargeHierarchyReusesRowsAfterScrollingAndFiltering) {
    std::vector<std::uint32_t> ids;
    for (int i = 0; i < 1000; ++i) {
        const auto id = registry->create().id;
        ids.push_back(id);
        context->entity_names[id] = "Post " + std::to_string(i);
    }
    auto& dock = bgui::get_layout().add<bgui::dock>();
    editor::ui::entities_view panel(context);
    panel.build(dock);
    auto frame = [&] { panel.update(); bgui::on_update(); };
    for (int i = 0; i < 4; ++i) frame();
    auto* list = find_element<bgui::linear>(dock, [](auto& item) {
        return item.has_class("entities-list");
    });
    ASSERT_NE(list, nullptr);
    auto* first = find_element<bgui::tree>(*list, [](auto& node) {
        return node.label().get_buffer() == "Post 0";
    });
    ASSERT_NE(first, nullptr);
    const auto pool_size = first->get_parent()->get_elements()[bgui::layer::base].size();
    EXPECT_LT(pool_size, 64u);
    auto& io = bgui::get_context();
    io.m_mouse_position = {list->processed_x() + 5, list->processed_y() + 25};
    io.m_scroll_delta_y = -10000.f;
    for (int i = 0; i < 4; ++i) frame();
    EXPECT_GT(list->get_scroll_offset(), 0);
    EXPECT_EQ(first->get_parent()->get_elements()[bgui::layer::base].size(), pool_size);
    auto* last = find_element<bgui::tree>(*list, [](auto& node) {
        return node.label().get_buffer() == "Post 999";
    });
    ASSERT_NE(last, nullptr);
    last->header().on_released();
    frame();
    EXPECT_EQ(panel.selected(), ids.back());
    auto* filter = find_element<bgui::inputbox>(dock, [](auto&) { return true; });
    ASSERT_NE(filter, nullptr);
    filter->set_buffer("Post 357");
    frame();
    EXPECT_EQ(first->label().get_buffer(), "Post 357");
    first->header().on_released();
    frame();
    EXPECT_EQ(panel.selected(), ids[357]);
}

TEST_F(EditorInteractionTest, InspectorSavesMaterialFileAndNotifiesFilesView) {
    namespace fs = std::filesystem;
    struct temporary_folder {
        fs::path path = fs::temp_directory_path() /
            ("bengine-material-inspector-" + std::to_string(
                std::chrono::steady_clock::now().time_since_epoch().count()));
        ~temporary_folder() { std::error_code error; fs::remove_all(path, error); }
    } folder;
    ASSERT_TRUE(fs::create_directory(folder.path));
    context->project_root = fs::canonical(folder.path);
    const auto path = editor::ui::create_material_file(context->project_root, context->project_root, "Stone");
    context->selected_material = path;
    auto& dock = bgui::get_layout().add<bgui::dock>();
    editor::ui::components_view inspector(context);
    fs::path saved;
    inspector.set_material_saved_callback([&](const auto& file) { saved = file; });
    inspector.build(dock);
    inspector.update();

    auto* roughness = find_element<bgui::field>(dock, [](auto& field) {
        return field.get_label().get_buffer() == "Roughness";
    });
    ASSERT_NE(roughness, nullptr);
    ASSERT_TRUE(roughness->get_inputbox().m_enter_func);
    roughness->get_inputbox().m_enter_func("0.32");
    EXPECT_EQ(saved, path);
    commons::material material;
    std::string error;
    ASSERT_TRUE(commons::load_material_asset(path, material, error)) << error;
    EXPECT_FLOAT_EQ(material.getUniforme("material.roughness").valor.f, .32f);

    context->is_playing = true;
    saved.clear();
    roughness->get_inputbox().m_enter_func("0.87");
    EXPECT_TRUE(saved.empty());
    ASSERT_TRUE(commons::load_material_asset(path, material, error)) << error;
    EXPECT_FLOAT_EQ(material.getUniforme("material.roughness").valor.f, .32f);
}

TEST_F(EditorInteractionTest, BlockEditorFocusProtectsEntitiesFromDeleteAndViewportModifiers) {
    const auto entity=registry->create();context->selected_entity=entity.id;
    auto& dock=bgui::get_layout().add<bgui::dock>();
    editor::ui::entities_view panel(context);panel.build(dock);bgui::on_update();
    auto& blocks=bgui::get_layout().add<bgui::linear>();blocks.type="visual-script-tree";
    bgui::focus_keyboard(blocks);
    auto& io=bgui::get_context();io.m_input_map[bgui::input_key::delete_key]=bgui::input_action::press;
    bgui::on_update();EXPECT_TRUE(registry->is_alive(entity.id));
    io.m_input_map[bgui::input_key::left_control]=bgui::input_action::press;
    EXPECT_FALSE(editor::ui::viewport_camera_modifier());
}

TEST_F(EditorInteractionTest, EntityHierarchyRowsFillWidthAndAlternateThemeClasses) {
    const auto first = registry->create();
    const auto child = registry->create();
    const auto second = registry->create();
    for (const auto entity : {first, child, second})
        registry->add<commons::transform>(entity);
    registry->get<commons::transform>(child.id)->parent_id = first.id;
    context->entity_names[first.id] = "First";
    context->entity_names[child.id] = "Child";
    context->entity_names[second.id] = "Second";
    context->selected_entity = child.id;

    auto& dock = bgui::get_layout().add<bgui::dock>();
    editor::ui::entities_view panel(context);
    panel.build(dock);
    bgui::on_update();

    auto* first_row = find_element<bgui::tree>(dock, [](auto& item) {
        return item.label().get_buffer() == "First";
    });
    auto* child_row = find_element<bgui::tree>(dock, [](auto& item) {
        return item.label().get_buffer() == "Child";
    });
    auto* second_row = find_element<bgui::tree>(dock, [](auto& item) {
        return item.label().get_buffer() == "Second";
    });
    ASSERT_NE(first_row, nullptr);
    ASSERT_NE(child_row, nullptr);
    ASSERT_NE(second_row, nullptr);
    EXPECT_EQ(first_row->header().processed_width(), child_row->header().processed_width());
    EXPECT_TRUE(first_row->header().has_class("editor-hierarchy-row-even"));
    EXPECT_TRUE(child_row->header().has_class("editor-hierarchy-row-odd"));
    EXPECT_TRUE(child_row->header().has_class("editor-hierarchy-row-selected"));
    EXPECT_TRUE(second_row->header().has_class("editor-hierarchy-row-even"));
}

TEST_F(EditorInteractionTest, KeypadViewsAndProjectionDoNotRepeatWhileHeld) {
    auto& window = bgui::get_layout().add<bgui::window>("Viewport", true);
    window.style.layout.require_size(500.f, 400.f);
    auto& image = window.add<bgui::image>();
    image.set_size_mode(bgui::mode::match_parent, bgui::mode::match_parent);
    image.receives_input(true);
    bgui::on_update();
    auto entity = registry->create(); registry->add<commons::camera>(entity);
    auto camera = registry->get<commons::camera>(entity.id);
    auto transform = registry->get<commons::transform>(entity.id);
    float time = 0;
    editor::ui::camera_movement_system movement(camera, image, {}, [&] { return time; });
    movement.setup(registry);
    auto& io = bgui::get_context();
    io.m_mouse_position = {image.processed_x()+30, image.processed_y()+30};
    io.m_input_map[bgui::input_key::keypad_one] = bgui::input_action::press;
    movement.update(registry);
    EXPECT_FLOAT_EQ(transform->get_rotation().y, -90.f);
    io.m_input_map.clear(); movement.update(registry);
    io.m_input_map[bgui::input_key::keypad_five] = bgui::input_action::press;
    movement.update(registry);
    EXPECT_TRUE(camera->config.flag_orth);
    movement.update(registry);
    EXPECT_TRUE(camera->config.flag_orth);
}

TEST_F(EditorInteractionTest, SceneRectangleSelectsWorldOriginsAndFiltersUnavailableEntities) {
    auto camera_entity = registry->create();
    registry->add<commons::camera>(camera_entity);
    auto camera = registry->get<commons::camera>(camera_entity.id);
    camera->viewport({200, 200});
    context->editor_camera_entity = camera_entity.id;
    auto parent = registry->create();
    registry->get<commons::transform>(parent.id)->set_position({5.f, 0.f, 0.f});
    auto child = registry->create();
    registry->get<commons::transform>(child.id)->set_parent(parent.id, false);
    auto hidden = registry->create();
    auto locked = registry->create();
    auto behind = registry->create();
    auto invisible = registry->create();
    for (auto id : {hidden.id, locked.id, invisible.id})
        registry->get<commons::transform>(id)->set_position({5.f, 0.f, 0.f});
    registry->get<commons::transform>(behind.id)->set_position({-5.f, 0.f, 0.f});
    registry->add<commons::renderer>(invisible, new commons::model());
    registry->get<commons::renderer>(invisible.id)->visible = false;
    context->hidden_entities.insert(hidden.id);
    context->locked_entities.insert(locked.id);
    auto& image = bgui::get_layout().add<bgui::image>();
    image.set_final_rect(50, 40, 200, 200);
    editor::ui::entity_picking_system picker(camera, image, context, {});
    picker.select_rectangle({170, 160}, {130, 120}, false);
    EXPECT_EQ(context->selected_entities, (std::unordered_set<std::uint32_t>{parent.id, child.id}));
    picker.select_rectangle({130, 120}, {170, 160}, true);
    EXPECT_EQ(context->selected_entities.size(), 2u);
    picker.select_rectangle({50, 40}, {60, 50}, true);
    EXPECT_EQ(context->selected_entities.size(), 2u);
    picker.select_rectangle({50, 40}, {60, 50}, false);
    EXPECT_TRUE(context->selected_entities.empty());
    EXPECT_FALSE(context->selected_entity);
}

TEST_F(EditorInteractionTest, SceneRectangleDragSelectsOnReleaseAndEscapeCancels) {
    auto& window = bgui::get_layout().add<bgui::window>("Viewport", true);
    window.style.layout.require_size(500.f, 400.f);
    auto& image = window.add<bgui::image>();
    image.set_size_mode(bgui::mode::match_parent, bgui::mode::match_parent);
    image.receives_input(true);
    bgui::on_update();
    auto camera_entity = registry->create();
    registry->add<commons::camera>(camera_entity);
    auto camera = registry->get<commons::camera>(camera_entity.id);
    camera->viewport({image.processed_width(), image.processed_height()});
    auto entity = registry->create();
    registry->get<commons::transform>(entity.id)->set_position({5.f, 0.f, 0.f});
    auto state = std::make_shared<editor::ui::viewport_input_state>();
    editor::ui::entity_picking_system picker(camera, image, context, state);
    picker.set_rectangle_selection_enabled(true);
    picker.setup(registry);
    auto& io = bgui::get_context();
    const bgui::vec2i center{image.processed_x() + image.processed_width() / 2,
        image.processed_y() + image.processed_height() / 2};
    const auto press = [&] {
        io.m_mouse_position = center - bgui::vec2i{20, 20};
        bgui::on_update();
        io.m_input_map[bgui::input_key::mouse_left] = bgui::input_action::press;
        picker.update(registry);
        io.m_mouse_position = center + bgui::vec2i{20, 20};
        picker.update(registry);
    };
    const auto release = [&] {
        io.m_input_map[bgui::input_key::mouse_left] = bgui::input_action::release;
        picker.update(registry);
    };
    press();
    EXPECT_FALSE(context->selected_entity);
    release();
    EXPECT_EQ(context->selected_entity, entity.id);
    context->select_entity(std::nullopt);
    press();
    io.m_input_map[bgui::input_key::escape] = bgui::input_action::press;
    picker.update(registry);
    io.m_input_map[bgui::input_key::escape] = bgui::input_action::release;
    release();
    EXPECT_FALSE(context->selected_entity);
    press();
    state->gizmo_active = true;
    picker.update(registry);
    state->gizmo_active = false;
    release();
    EXPECT_FALSE(context->selected_entity);
}

TEST_F(EditorInteractionTest, HierarchySelectionIncludesNestedChildrenAndTogglesTheSubtree) {
    const auto root = registry->create();
    const auto child = registry->create();
    const auto grandchild = registry->create();
    const auto sibling = registry->create();
    const auto outside = registry->create();
    registry->get<commons::transform>(child.id)->parent_id = root.id;
    registry->get<commons::transform>(grandchild.id)->parent_id = child.id;
    registry->get<commons::transform>(sibling.id)->parent_id = root.id;
    editor::ui::editor_api api(context);
    api.select_hierarchy(child.id);
    EXPECT_EQ(context->selected_entity, child.id);
    EXPECT_EQ(context->selected_entities, (std::unordered_set<std::uint32_t>{child.id, grandchild.id}));
    api.select_hierarchy(root.id);
    EXPECT_EQ(context->selected_entity, root.id);
    EXPECT_EQ(context->selected_entities.size(), 4u);
    api.select_hierarchy(outside.id, true);
    api.select_hierarchy(root.id, true);
    EXPECT_EQ(context->selected_entities, (std::unordered_set<std::uint32_t>{outside.id}));
    EXPECT_EQ(context->selected_entity, outside.id);
    api.select_hierarchy(outside.id, true);
    EXPECT_TRUE(context->selected_entities.empty());
    EXPECT_FALSE(context->selected_entity);
}

TEST_F(EditorInteractionTest, HierarchySelectionTraversesLockedNodesAndProtectsTheEditorCamera) {
    const auto root = registry->create();
    const auto locked = registry->create();
    const auto leaf = registry->create();
    const auto camera = registry->create();
    registry->get<commons::transform>(locked.id)->parent_id = root.id;
    registry->get<commons::transform>(leaf.id)->parent_id = locked.id;
    registry->get<commons::transform>(camera.id)->parent_id = root.id;
    context->locked_entities.insert(locked.id);
    context->editor_camera_entity = camera.id;
    editor::ui::editor_api api(context);
    api.select_hierarchy(root.id);
    EXPECT_EQ(context->selected_entities, (std::unordered_set<std::uint32_t>{root.id, leaf.id}));
    api.select_hierarchy(locked.id);
    EXPECT_EQ(context->selected_entity, root.id);
    registry->get<commons::transform>(root.id)->parent_id = leaf.id;
    api.select_hierarchy(root.id);
    EXPECT_EQ(context->selected_entities.size(), 2u);
}

TEST_F(EditorInteractionTest, InspectorHudAssetsAndOpacitySupportUndo) {
    auto entity=registry->create(); registry->add<commons::hud>(entity);
    auto hud=registry->get<commons::hud>(entity.id);
    auto parent=hud->add("text","Parent"); parent->id="parent_text";
    auto widget=hud->add("button","Use",0);
    widget->font="old.ttf"; widget->image="old.png"; widget->shader="old.frag";
    context->selected_entity=entity.id; context->selected_hud_widget=widget;
    auto& dock=bgui::get_layout().add<bgui::dock>();
    editor::ui::components_view inspector(context); inspector.build(dock); inspector.update();
    auto* title=find_element<bgui::inputbox>(dock,[](auto& value){return value.get_buffer()=="Use";});
    ASSERT_NE(title,nullptr); ASSERT_TRUE(title->m_enter_func);
    title->m_enter_func("Renamed"); EXPECT_EQ(widget->text,"Renamed");
    ASSERT_TRUE(context->undo()); EXPECT_EQ(widget->text,"Use");
    auto* font=find_element<bgui::inputbox>(dock,[](auto& value){return value.get_buffer()=="old.ttf";});
    ASSERT_NE(font,nullptr); ASSERT_TRUE(font->m_enter_func);
    font->m_enter_func("new.ttf"); EXPECT_EQ(widget->font,"new.ttf");
    ASSERT_TRUE(context->undo()); EXPECT_EQ(widget->font,"old.ttf");
    auto* opacity=find_element<bgui::field>(dock,[](auto& value){return value.get_label().get_buffer()=="Opacity";});
    ASSERT_NE(opacity,nullptr); ASSERT_TRUE(opacity->get_inputbox().m_enter_func);
    opacity->get_inputbox().m_enter_func("0.4"); EXPECT_FLOAT_EQ(widget->opacity,.4f);
    ASSERT_TRUE(context->undo()); EXPECT_FLOAT_EQ(widget->opacity,1.f);
    EXPECT_NE(find_element<bgui::combo_box>(dock,[](auto& value){return value.get_selected_option()=="parent_text";}),nullptr);
}

TEST_F(EditorInteractionTest, StereoPanCurveResetUsesHistoryAndRejectsReplacedComponent) {
    auto entity = registry->create();
    registry->add<commons::sound_player>(entity);
    auto player = registry->get<commons::sound_player>(entity.id);
    player->pan_curve[1].left = .25f;
    const auto custom = player->pan_curve;
    bubble::stereo_pan_editor curve(context,player);
    curve.reset();
    EXPECT_EQ(player->pan_curve,bubble::default_stereo_pan_curve());
    ASSERT_TRUE(context->undo());
    EXPECT_EQ(player->pan_curve,custom);
    ASSERT_TRUE(context->redo());
    EXPECT_EQ(player->pan_curve,bubble::default_stereo_pan_curve());
    registry->remove<commons::sound_player>(entity.id);
    registry->add<commons::sound_player>(entity);
    auto replacement = registry->get<commons::sound_player>(entity.id);
    ASSERT_TRUE(context->undo());
    EXPECT_EQ(replacement->pan_curve,bubble::default_stereo_pan_curve());
    EXPECT_EQ(player->pan_curve,bubble::default_stereo_pan_curve());
    const auto history = context->undo_stack.size();
    curve.reset();
    EXPECT_EQ(context->undo_stack.size(),history);
}

TEST_F(EditorInteractionTest, StereoPanCurveInspectorOffersPreviewMirrorAndReset) {
    auto entity = registry->create();
    registry->add<commons::sound_player>(entity);
    context->selected_entity=entity.id;
    auto& dock=bgui::get_layout().add<bgui::dock>();
    editor::ui::components_view panel(context);
    panel.build(dock); panel.update();
    auto* curve=find_element<bubble::stereo_pan_editor>(dock,[](auto&) { return true; });
    ASSERT_NE(curve,nullptr);
    auto* mirror=find_element<bgui::checkbox>(dock,[](auto& item) {
        return item.get_label().get_buffer()=="Mirror pan edits";
    });
    ASSERT_NE(mirror,nullptr);
    EXPECT_NE(find_element<bgui::button>(dock,[](auto& item) {
        return item.get_label().get_buffer()=="Reset stereo pan";
    }),nullptr);
    curve->preview_pan=-1;
    EXPECT_FLOAT_EQ(curve->preview().left,1);
    EXPECT_FLOAT_EQ(curve->preview().right,0);
    curve->preview_pan=1;
    EXPECT_FLOAT_EQ(curve->preview().left,0);
    EXPECT_FLOAT_EQ(curve->preview().right,1);
}

TEST_F(EditorInteractionTest, StereoPanCurveDragsMirrorAndCommitOneUndoStep) {
    auto entity=registry->create();
    registry->add<commons::sound_player>(entity);
    auto player=registry->get<commons::sound_player>(entity.id);
    auto& window=bgui::get_layout().add<bgui::window>("Audio",true);
    window.style.layout.require_size(500.f,400.f);
    auto& curve=window.add<bubble::stereo_pan_editor>(context,player);
    bgui::on_update();
    ASSERT_GT(curve.processed_width(),16);
    const auto original=player->pan_curve;
    const auto drag_left = [&](float gain, std::size_t index = 1) {
        const auto p=player->pan_curve[index];
        auto& mouse=bgui::get_context().m_mouse_position;
        mouse={int(curve.processed_x()+8+(p.pan+1)*.5f*(curve.processed_width()-16)-3*bgui::get_global_scale()),
            int(curve.processed_y()+8+(1-p.left)*(curve.processed_height()-16))};
        curve.on_clicked();
        mouse.y=int(curve.processed_y()+8+(1-gain)*(curve.processed_height()-16));
        curve.set_drag({0,0});
        EXPECT_EQ(player->pan_curve[index].left,p.left);
        curve.on_released();
    };
    const auto history=context->undo_stack.size();
    drag_left(.4f);
    EXPECT_NEAR(player->pan_curve[1].left,.4f,.02f);
    EXPECT_FLOAT_EQ(player->pan_curve[3].right,player->pan_curve[1].left);
    EXPECT_FLOAT_EQ(player->pan_curve[3].pan,-player->pan_curve[1].pan);
    EXPECT_EQ(context->undo_stack.size(),history+1);
    ASSERT_TRUE(context->undo());
    EXPECT_EQ(player->pan_curve,original);
    ASSERT_TRUE(context->redo());
    player->mirror_pan=false;
    const auto opposite=player->pan_curve[3];
    drag_left(.2f);
    EXPECT_NEAR(player->pan_curve[1].left,.2f,.02f);
    EXPECT_EQ(player->pan_curve[3],opposite);
    player->pan_curve=bubble::default_stereo_pan_curve();
    player->pan_curve[1].pan=-.0005f;
    player->pan_curve[3].pan=.0005f;
    drag_left(.3f,2);
    EXPECT_NEAR(player->pan_curve[2].left,.3f,.02f);
    EXPECT_TRUE(bubble::valid_stereo_pan_curve(player->pan_curve));
}

TEST_F(EditorInteractionTest, RemovingSelectedHudBranchPreservesSiblingHierarchyAndUndo) {
    auto owner=registry->create();
    registry->add<commons::hud>(owner);
    auto hud=registry->get<commons::hud>(owner.id);
    auto branch=hud->add("column","");
    auto child=hud->add("text","remove",0);
    auto sibling=hud->add("row","");
    auto retained=hud->add("text","keep",2);
    context->selected_entity=owner.id;
    context->selected_hud_widget=branch;
    auto& dock=bgui::get_layout().add<bgui::dock>();
    editor::ui::components_view panel(context);
    panel.build(dock);
    panel.update();
    auto* section=find_element<bgui::tree>(dock,[&](auto& tree) {
        return tree.label().get_buffer()=="column / "+branch->id;
    });
    ASSERT_TRUE(section);
    auto* remove=find_element<bgui::button>(section->header(),[](auto& button){
        return button.has_class("component-remove-button");
    });
    ASSERT_TRUE(remove);
    remove->on_released();
    bgui::on_update();
    ASSERT_EQ(hud->elements.size(),2u);
    EXPECT_EQ(hud->elements[0],sibling);
    EXPECT_EQ(retained->parent,0);
    ASSERT_TRUE(context->undo());
    ASSERT_EQ(hud->elements.size(),4u);
    EXPECT_EQ(hud->elements[1],child);
    EXPECT_EQ(retained->parent,2);
    ASSERT_TRUE(context->redo());
    EXPECT_EQ(hud->elements.size(),2u);
    EXPECT_EQ(retained->parent,0);
}
