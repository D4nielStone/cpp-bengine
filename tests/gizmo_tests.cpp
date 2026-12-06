#include <gtest/gtest.h>
#include <glad.h>
#define GLFW_INCLUDE_NONE
#include <bgui.hpp>
#include <chrono>
#include <limits>
#include "guizmo_system.hpp"

namespace {
class BlenderGizmoTest : public testing::Test {
  protected:
    bgui::scoped_interface scope;
    commons::camera camera;
    commons::transform target;
    editor::transform_gizmo gizmo;
    const bgui::vec4i rect{0, 0, 400, 400};
    void SetUp() override {
        bgui::get_context().m_input_map.clear();
        camera.viewMatrix = glm::mat4(1.f);
        camera.projMatriz = glm::mat4(1.f);
    }
    bool drag(bgui::vec2i mouse, bool first = false, bool down = true) {
        return gizmo.update(camera, &target, rect, {rect}, mouse, {}, true, first, down);
    }
    void key(bgui::input_key key) { bgui::get_context().m_input_map[key] = bgui::input_action::press; }
};

TEST_F(BlenderGizmoTest, CenterTranslationWorksInBothProjections) {
    for (bool perspective : {false, true}) {
        target.set_position({0, 0, 0});
        camera.viewMatrix = glm::translate(glm::mat4(1.f), glm::vec3(0, 0, -5));
        camera.projMatriz = perspective ? glm::perspective(glm::radians(45.f), 1.f, .1f, 100.f)
                                        : glm::ortho(-2.f, 2.f, -2.f, 2.f, .1f, 100.f);
        ASSERT_TRUE(drag({200, 200}, true));
        drag({220, 180});
        EXPECT_GT(target.get_position().x, 0.f);
        EXPECT_GT(target.get_position().y, 0.f);
        EXPECT_NEAR(target.get_position().z, 0.f, 1e-5f);
        drag({220, 180}, false, false);
    }
}

TEST_F(BlenderGizmoTest, PerspectiveProjectionRejectsZeroAndNonFiniteDepth) {
    camera.projMatriz = glm::perspective(glm::radians(45.f), 1.f, .1f, 100.f);
    auto& draw = bgui::get_draw_list();
    draw.clear();
    EXPECT_FALSE(drag({200, 200}, true));
    EXPECT_FALSE(gizmo.is_dragging());
    EXPECT_TRUE(draw.get_vertices().empty());

    camera.viewMatrix = glm::translate(glm::mat4(1.f), glm::vec3(0, 0, -5));
    ASSERT_TRUE(drag({200, 160}, true));
    ASSERT_TRUE(gizmo.is_dragging());
    camera.viewMatrix = glm::mat4(1.f);
    EXPECT_FALSE(drag({200, 160}));
    EXPECT_FALSE(gizmo.is_dragging());

    camera.projMatriz = glm::mat4(1.f);
    camera.projMatriz[3][3] = std::numeric_limits<float>::quiet_NaN();
    draw.clear();
    EXPECT_FALSE(drag({200, 200}, true));
    EXPECT_TRUE(draw.get_vertices().empty());
}

TEST_F(BlenderGizmoTest, TranslationConesAndScaleCubesUseFlatAxisColors) {
    auto& draw = bgui::get_draw_list();
    const auto flat_red_handle = [&] {
        bool found = false;
        for (const auto& vertex : draw.get_vertices()) {
            if (vertex.m_position.x < 269.f || vertex.m_position.x > 290.f ||
                vertex.m_position.y < 190.f || vertex.m_position.y > 210.f ||
                vertex.m_color.r < .5f || vertex.m_color.g > .3f || vertex.m_color.b > .3f)
                continue;
            found = true;
            EXPECT_NEAR(vertex.m_color.r, .95f, .001f);
            EXPECT_NEAR(vertex.m_color.g, .22f, .001f);
            EXPECT_NEAR(vertex.m_color.b, .20f, .001f);
        }
        EXPECT_TRUE(found);
    };

    draw.clear();
    drag({0, 0}, false, false);
    flat_red_handle();

    draw.clear();
    key(bgui::input_key::s);
    drag({0, 0}, false, false);
    flat_red_handle();
}

TEST_F(BlenderGizmoTest, PlaneHandleMovesOnlyInItsPlane) {
    ASSERT_TRUE(drag({226, 174}, true));
    drag({246, 154});
    EXPECT_NEAR(target.get_position().x, .1f, 1e-5f);
    EXPECT_NEAR(target.get_position().y, .1f, 1e-5f);
    EXPECT_NEAR(target.get_position().z, 0.f, 1e-5f);
}

TEST_F(BlenderGizmoTest, PickingUsesLargerToleranceAndRespectsOcclusion) {
    EXPECT_FALSE(gizmo.update(camera, &target, rect, {}, {240, 207}, {}, true, true, true));
    ASSERT_TRUE(drag({240, 207}, true));
    drag({260, 207});
    EXPECT_NEAR(target.get_position().x, .1f, 1e-5f);
}

TEST_F(BlenderGizmoTest, FineAndSnappedTranslationAccumulatesSmallDeltas) {
    ASSERT_TRUE(drag({240, 200}, true));
    key(bgui::input_key::left_shift);
    drag({260, 200});
    EXPECT_NEAR(target.get_position().x, .01f, 1e-5f);
    bgui::get_context().m_input_map.clear();
    key(bgui::input_key::left_control);
    for (int x = 261; x <= 330; ++x)
        drag({x, 200});
    EXPECT_NEAR(target.get_position().x, .5f, 1e-5f);
    bgui::get_context().m_input_map.clear();
    drag({330, 200});
    EXPECT_NEAR(target.get_position().x, .36f, 1e-5f);
}

TEST_F(BlenderGizmoTest, LocalAxesAndOrientationAreFrozenDuringDrag) {
    target.set_rotation({0, 0, 90});
    gizmo.set_local(true);
    ASSERT_TRUE(drag({200, 160}, true));
    gizmo.set_local(false);
    EXPECT_TRUE(gizmo.is_local());
    drag({200, 140});
    EXPECT_NEAR(target.get_position().x, 0.f, 1e-5f);
    EXPECT_NEAR(target.get_position().y, .1f, 1e-5f);
    drag({200, 140}, false, false);
    key(bgui::input_key::l);
    drag({0, 0}, false, false);
    EXPECT_FALSE(gizmo.is_local());
}

TEST_F(BlenderGizmoTest, UniformScalePreservesProportionsWithSnapAndFineMotion) {
    target.set_scale({1, 2, 3});
    key(bgui::input_key::s);
    ASSERT_TRUE(drag({200, 200}, true));
    bgui::get_context().m_input_map.clear();
    key(bgui::input_key::left_control);
    drag({241, 200});
    EXPECT_EQ(target.get_scale(), (bgui::vec3{1.5f, 3.f, 4.5f}));
    bgui::get_context().m_input_map.clear();
    key(bgui::input_key::left_shift);
    drag({282, 200});
    EXPECT_NEAR(target.get_scale().x, 1.55f, 1e-5f);
}

TEST_F(BlenderGizmoTest, FreeRotationSnappingAccumulatesSubsteps) {
    key(bgui::input_key::r);
    ASSERT_TRUE(drag({200, 200}, true));
    bgui::get_context().m_input_map.clear();
    key(bgui::input_key::left_control);
    for (int x = 201; x <= 220; ++x)
        drag({x, 200});
    EXPECT_NEAR(target.get_rotation().y, 15.f, .01f);
}

TEST_F(BlenderGizmoTest, GeometryCostRemainsBoundedAfterWarmup) {
    key(bgui::input_key::r);
    auto& draw = bgui::get_draw_list();
    drag({0, 0}, false, false);
    bgui::get_context().m_input_map.clear();
    const auto start = std::chrono::steady_clock::now();
    std::size_t count = 0;
    for (int i = 0; i < 1000; ++i) {
        draw.clear();
        drag({0, 0}, false, false);
        if (i == 0)
            count = draw.get_vertices().size();
        EXPECT_EQ(draw.get_vertices().size(), count);
    }
    EXPECT_LT(count, 10000u);
    RecordProperty(
        "microseconds_per_update",
        std::chrono::duration<double, std::micro>(std::chrono::steady_clock::now() - start).count() / 1000);
}
} // namespace

namespace {
class SceneGizmoTest : public testing::Test {
  protected:
    bgui::scoped_interface scope;
    std::shared_ptr<commons::ecs> registry = std::make_shared<commons::ecs>();
    std::shared_ptr<editor::ui::editor_context> context =
        std::make_shared<editor::ui::editor_context>(registry);
    std::shared_ptr<commons::camera> camera = std::make_shared<commons::camera>();
    std::shared_ptr<editor::ui::viewport_input_state> state =
        std::make_shared<editor::ui::viewport_input_state>();
    bgui::image* image{};
    std::unique_ptr<editor::ui::guizmo_system> overlay;
    bgui::vec2i start{};
    void SetUp() override {
        auto& io = bgui::get_context();
        io.m_input_map.clear();
        io.m_size = {900, 600};
        auto& window = bgui::get_layout().add<bgui::window>("Viewport", true);
        window.style.layout.require_size(500.f, 400.f);
        image = &window.add<bgui::image>();
        image->set_size_mode(bgui::mode::match_parent, bgui::mode::match_parent);
        image->receives_input(true);
        bgui::on_update();
        camera->viewMatrix = camera->projMatriz = glm::mat4(1.f);
        context->preferences.show_grid = false;
        overlay = std::make_unique<editor::ui::guizmo_system>(camera, *image, context, state, nullptr);
        start = {image->processed_x() + image->processed_width() / 2 + 40,
                 image->processed_y() + image->processed_height() / 2};
    }
    std::uint32_t entity(bgui::vec3 position = {}) {
        auto e = registry->create();
        registry->add<commons::transform>(e);
        registry->get<commons::transform>(e.id)->set_position(position);
        return e.id;
    }
    void frame(bgui::vec2i mouse, bool down) {
        auto& io = bgui::get_context();
        io.m_mouse_position = mouse;
        io.m_input_map[bgui::input_key::mouse_left] =
            down ? bgui::input_action::press : bgui::input_action::release;
        bgui::on_update();
        bgui::draw_data data;
        overlay->get_requires(&data);
    }
};

TEST_F(SceneGizmoTest, MultipleSelectionMovesTogetherAndUndoesInOneAction) {
    const auto a = entity(), b = entity({1, 0, 0});
    context->select_entity(b);
    context->select_entity(a, true);
    frame(start, false);
    frame(start, true);
    ASSERT_TRUE(state->gizmo_active);
    frame(start + bgui::vec2i{30, 0}, true);
    const auto moved = registry->get<commons::transform>(a)->get_position().x;
    EXPECT_GT(moved, 0.f);
    EXPECT_NEAR(registry->get<commons::transform>(b)->get_position().x, 1.f + moved, 1e-5f);
    frame(start + bgui::vec2i{30, 0}, false);
    ASSERT_EQ(context->undo_stack.size(), 1u);
    ASSERT_TRUE(context->undo());
    EXPECT_NEAR(registry->get<commons::transform>(a)->get_position().x, 0.f, 1e-5f);
    EXPECT_NEAR(registry->get<commons::transform>(b)->get_position().x, 1.f, 1e-5f);
    ASSERT_TRUE(context->redo());
    EXPECT_NEAR(registry->get<commons::transform>(a)->get_position().x, moved, 1e-5f);
    EXPECT_EQ(context->selected_entities.size(), 2u);
}

TEST_F(SceneGizmoTest, SelectedParentAndChildReceiveOnlyOneDelta) {
    const auto parent = entity(), child = entity({.4f, 0, 0});
    auto child_transform = registry->get<commons::transform>(child);
    ASSERT_TRUE(child_transform->set_parent(parent, true));
    context->select_entity(child);
    context->select_entity(parent, true);
    frame(start, false);
    frame(start, true);
    frame(start + bgui::vec2i{30, 0}, true);
    const float moved = registry->get<commons::transform>(parent)->get_position().x;
    EXPECT_GT(moved, 0.f);
    EXPECT_NEAR(child_transform->get_world_position().x, .4f + moved, 1e-5f);
    EXPECT_NEAR(child_transform->get_position().x, .4f, 1e-5f);
    frame(start + bgui::vec2i{30, 0}, false);
    ASSERT_TRUE(context->undo());
    EXPECT_NEAR(child_transform->get_world_position().x, .4f, 1e-5f);
}

TEST_F(SceneGizmoTest, ControlBeforeAndDuringDragKeepsCaptureAndSnaps) {
    const auto id = entity();
    context->select_entity(id);
    bgui::get_context().m_input_map[bgui::input_key::left_control] = bgui::input_action::press;
    frame(start, false);
    frame(start, true);
    ASSERT_TRUE(state->gizmo_active);
    frame(start + bgui::vec2i{100, 0}, true);
    EXPECT_TRUE(state->gizmo_active);
    const auto value = registry->get<commons::transform>(id)->get_position().x;
    EXPECT_GT(value, 0.f);
    EXPECT_NEAR(value / .5f, std::round(value / .5f), 1e-5f);
    frame(start + bgui::vec2i{100, 0}, false);
    EXPECT_FALSE(state->gizmo_active);
    EXPECT_EQ(context->undo_stack.size(), 1u);
}

TEST_F(SceneGizmoTest, UndoDoesNotMutateAReplacedComponent) {
    const auto id = entity();
    context->select_entity(id);
    frame(start, false);
    frame(start, true);
    frame(start + bgui::vec2i{30, 0}, true);
    frame(start, false);
    registry->remove<commons::transform>(id);
    commons::entity e{id};
    registry->add<commons::transform>(e);
    auto replacement = registry->get<commons::transform>(id);
    replacement->set_position({9, 8, 7});
    ASSERT_TRUE(context->undo());
    EXPECT_EQ(replacement->get_position(), (bgui::vec3{9, 8, 7}));
}
} // namespace

namespace {
TEST_F(BlenderGizmoTest, GlobalScaleUsesWorldAxisAndLocalScaleUsesObjectAxis) {
    target.set_rotation({0, 0, 90});
    key(bgui::input_key::s);
    ASSERT_TRUE(drag({240, 200}, true));
    drag({281, 200});
    EXPECT_NEAR(target.get_scale().x, 1.f, 1e-5f);
    EXPECT_NEAR(target.get_scale().y, 1.5f, 1e-5f);
    drag({281, 200}, false, false);
    target.set_scale({1, 1, 1});
    gizmo.set_local(true);
    ASSERT_TRUE(drag({200, 160}, true));
    drag({200, 119});
    EXPECT_NEAR(target.get_scale().x, 1.5f, 1e-5f);
    EXPECT_NEAR(target.get_scale().y, 1.f, 1e-5f);
}

TEST_F(BlenderGizmoTest, LocalRotationUsesObjectBasisAndQuaternionOrder) {
    camera.projMatriz = glm::perspective(glm::radians(45.f), 1.f, .1f, 100.f);
    camera.viewMatrix = glm::translate(glm::mat4(1.f), glm::vec3(0, 0, -5));
    target.set_rotation({20, 30, 40});
    gizmo.set_local(true);
    const auto initial = target.get_world_model_matrix();
    const auto point = [&](float angle) {
        const auto world = initial * glm::vec4(.75f * std::cos(angle), .75f * std::sin(angle), 0, 1);
        const auto clip = camera.projMatriz * camera.viewMatrix * world;
        return bgui::vec2i{int(std::round((clip.x / clip.w * .5f + .5f) * 400)),
                           int(std::round((.5f - clip.y / clip.w * .5f) * 400))};
    };
    key(bgui::input_key::r);
    ASSERT_TRUE(drag(point(glm::radians(45.f)), true));
    drag(point(glm::radians(135.f)));
    const auto expected = initial * glm::rotate(glm::mat4(1.f), glm::radians(90.f), glm::vec3(0, 0, 1));
    const auto actual = target.get_world_model_matrix();
    for (int c = 0; c < 3; ++c)
        for (int r = 0; r < 3; ++r)
            EXPECT_NEAR(actual[c][r], expected[c][r], .025f);
}

TEST_F(BlenderGizmoTest, OverlayPreservesDrawStateAndClipsAntialiasFringe) {
    auto& draw = bgui::get_draw_list();
    draw.clear();
    const bgui::vec4 color{.1f, .2f, .3f, .4f};
    const bgui::vec4i clip{210, 190, 35, 20};
    draw.set_color(color);
    draw.set_clip_rect(clip);
    drag({0, 0}, false, false);
    EXPECT_EQ(draw.get_color(), color);
    EXPECT_EQ(draw.get_clip_rect(), clip);
    EXPECT_TRUE(draw.has_clip_rect());
    ASSERT_FALSE(draw.get_vertices().empty());
    for (const auto& vertex : draw.get_vertices()) {
        EXPECT_GE(vertex.m_position.x, clip.x);
        EXPECT_LE(vertex.m_position.x, clip.x + clip.z);
        EXPECT_GE(vertex.m_position.y, clip.y);
        EXPECT_LE(vertex.m_position.y, clip.y + clip.w);
    }
}

TEST_F(BlenderGizmoTest, OrientationToggleIsAnEdgeAndTargetRemovalReleasesCapture) {
    key(bgui::input_key::l);
    drag({0, 0}, false, false);
    drag({0, 0}, false, false);
    EXPECT_TRUE(gizmo.is_local());
    bgui::get_context().m_input_map.clear();
    drag({0, 0}, false, false);
    key(bgui::input_key::l);
    drag({0, 0}, false, false);
    EXPECT_FALSE(gizmo.is_local());
    ASSERT_TRUE(drag({240, 200}, true));
    EXPECT_FALSE(gizmo.update(camera, nullptr, rect, {rect}, {240, 200}, {}, true, false, true));
    EXPECT_FALSE(gizmo.is_dragging());
}

TEST_F(SceneGizmoTest, GroupRotationAndUniformScaleKeepRelativePositionsAndHistory) {
    const auto a = entity(), b = entity({.4f, 0, 0});
    context->select_entity(b);
    context->select_entity(a, true);
    auto& inputs = bgui::get_context().m_input_map;
    inputs[bgui::input_key::r] = bgui::input_action::press;
    const bgui::vec2i center{start.x - 40, start.y};
    const int vertical = int(std::round(52.f * image->processed_height() / image->processed_width()));
    frame(center + bgui::vec2i{52, -vertical}, false);
    frame(center + bgui::vec2i{52, -vertical}, true);
    ASSERT_TRUE(state->gizmo_active);
    frame(center + bgui::vec2i{-52, -vertical}, true);
    frame(center + bgui::vec2i{-52, -vertical}, false);
    const auto rotated = registry->get<commons::transform>(b)->get_world_position();
    EXPECT_NEAR(rotated.x, 0.f, .01f);
    EXPECT_NEAR(rotated.y, .4f, .01f);
    ASSERT_TRUE(context->undo());
    EXPECT_NEAR(registry->get<commons::transform>(b)->get_position().x, .4f, 1e-5f);
    inputs[bgui::input_key::r] = bgui::input_action::release;
    inputs[bgui::input_key::s] = bgui::input_action::press;
    frame(center, false);
    frame(center, true);
    ASSERT_TRUE(state->gizmo_active);
    frame(center + bgui::vec2i{41, 0}, true);
    frame(center + bgui::vec2i{41, 0}, false);
    EXPECT_NEAR(registry->get<commons::transform>(b)->get_position().x, .6f, 1e-5f);
    EXPECT_NEAR(registry->get<commons::transform>(a)->get_scale().x, 1.5f, 1e-5f);
    ASSERT_TRUE(context->undo());
    ASSERT_TRUE(context->redo());
    EXPECT_NEAR(registry->get<commons::transform>(b)->get_position().x, .6f, 1e-5f);
}
} // namespace

namespace {
TEST_F(BlenderGizmoTest, PlanePickingAndMotionWorkFromAnObliquePerspective) {
    camera.projMatriz = glm::perspective(glm::radians(45.f), 1.f, .1f, 100.f);
    camera.viewMatrix = glm::lookAt(glm::vec3(4, 3, 5), glm::vec3(0), glm::vec3(0, 1, 0));
    const auto vp = camera.projMatriz * camera.viewMatrix;
    std::array<bgui::vec2, 3> directions;
    for (int i = 0; i < 3; ++i) {
        glm::vec4 a(0);
        a[i] = 1;
        const auto projected = vp * a;
        const bgui::vec2 d{projected.x, -projected.y};
        directions[i] = d / std::sqrt(d.x * d.x + d.y * d.y);
    }
    for (int normal = 0; normal < 3; ++normal) {
        target.set_position({});
        gizmo = editor::transform_gizmo{};
        const auto position =
            bgui::vec2{200, 200} + (directions[(normal + 1) % 3] + directions[(normal + 2) % 3]) * 26.f;
        const bgui::vec2i mouse{int(std::round(position.x)), int(std::round(position.y))};
        ASSERT_TRUE(drag(mouse, true)) << normal;
        drag(mouse + bgui::vec2i{17, 13});
        const auto result = target.get_position();
        EXPECT_NEAR(result[normal], 0.f, 1e-4f) << normal;
        EXPECT_GT(std::abs(result[(normal + 1) % 3]) + std::abs(result[(normal + 2) % 3]), .001f);
        drag(mouse, false, false);
    }
}

TEST_F(SceneGizmoTest, GlobalTranslationRespectsRotatedAndScaledParent) {
    const auto parent = entity(), child = entity();
    auto p = registry->get<commons::transform>(parent);
    auto c = registry->get<commons::transform>(child);
    p->set_rotation({0, 0, 90});
    p->set_scale({2, 3, 1});
    ASSERT_TRUE(c->set_parent(parent, false));
    context->select_entity(child);
    frame(start, false);
    frame(start, true);
    frame(start + bgui::vec2i{30, 0}, true);
    EXPECT_GT(c->get_world_position().x, 0.f);
    EXPECT_NEAR(c->get_world_position().y, 0.f, 1e-5f);
    EXPECT_NEAR(c->get_position().x, 0.f, 1e-5f);
    EXPECT_LT(c->get_position().y, 0.f);
    frame(start, false);
    ASSERT_TRUE(context->undo());
    EXPECT_NEAR(c->get_world_position().x, 0.f, 1e-5f);
}

TEST_F(SceneGizmoTest, ActiveChildDoesNotReceiveItsSelectedParentsDeltaTwice) {
    const auto parent = entity(), child = entity({.4f, 0, 0});
    auto c = registry->get<commons::transform>(child);
    ASSERT_TRUE(c->set_parent(parent, true));
    context->select_entity(parent);
    context->select_entity(child, true);
    const auto mouse = start + bgui::vec2i{int(std::round(.2f * image->processed_width())), 0};
    frame(mouse, false);
    frame(mouse, true);
    ASSERT_TRUE(state->gizmo_active);
    frame(mouse + bgui::vec2i{30, 0}, true);
    frame(mouse, false);
    const auto moved = registry->get<commons::transform>(parent)->get_position().x;
    EXPECT_GT(moved, 0.f);
    EXPECT_NEAR(c->get_world_position().x, .4f + moved, 1e-5f);
    EXPECT_NEAR(c->get_position().x, .4f, 1e-5f);
    ASSERT_TRUE(context->undo());
    EXPECT_NEAR(c->get_world_position().x, .4f, 1e-5f);
}
} // namespace

namespace {
TEST_F(BlenderGizmoTest, PerspectiveAxisTranslationUsesRayIntersectionInsteadOfLinearPixelScale) {
    camera.projMatriz = glm::perspective(glm::radians(45.f), 1.f, .1f, 100.f);
    camera.viewMatrix = glm::translate(glm::mat4(1.f), glm::vec3(0, 0, -5));
    target.set_rotation({15, 45, 20});
    gizmo.set_local(true);
    const auto axis = glm::normalize(glm::vec3(target.get_world_model_matrix()[0]));
    const auto mouse = [&](float distance) {
        const auto clip = camera.projMatriz * camera.viewMatrix * glm::vec4(axis * distance, 1.f);
        return bgui::vec2i{int(std::round((clip.x / clip.w * .5f + .5f) * 400)),
                           int(std::round((.5f - clip.y / clip.w * .5f) * 400))};
    };
    ASSERT_TRUE(drag(mouse(.5f), true));
    drag(mouse(1.f));
    const auto actual = target.get_position();
    EXPECT_NEAR(actual.x, axis.x * .5f, .02f);
    EXPECT_NEAR(actual.y, axis.y * .5f, .02f);
    EXPECT_NEAR(actual.z, axis.z * .5f, .02f);
}
} // namespace

namespace {
TEST_F(BlenderGizmoTest, CachedGeometryInvalidatesForHoverCameraViewportAndClip) {
    auto& draw = bgui::get_draw_list();
    const auto render = [&](bgui::vec2i mouse, bgui::vec4i viewport) {
        draw.clear();
        gizmo.update(camera, &target, viewport, {viewport}, mouse, {}, true, false, false);
    };
    const auto yellow = [&] {
        return std::any_of(draw.get_vertices().begin(), draw.get_vertices().end(), [](const auto& v) {
            return v.m_color.r > .99f && v.m_color.g > .8f && v.m_color.b < .4f;
        });
    };
    render({0, 0}, rect);
    EXPECT_FALSE(yellow());
    render({240, 200}, rect);
    EXPECT_TRUE(yellow());
    render({0, 0}, rect);
    EXPECT_FALSE(yellow());
    camera.viewMatrix = glm::translate(glm::mat4(1.f), glm::vec3(.1f, 0, 0));
    render({0, 0}, rect);
    float right = 0.f;
    for (const auto& v : draw.get_vertices())
        right = std::max(right, v.m_position.x);
    EXPECT_NEAR(right, 302.f, 1.f);
    render({0, 0}, {0, 0, 600, 300});
    right = 0.f;
    for (const auto& v : draw.get_vertices())
        right = std::max(right, v.m_position.x);
    EXPECT_NEAR(right, 412.f, 1.f);
    const bgui::vec4i clip{320, 130, 40, 40};
    draw.set_clip_rect(clip);
    render({0, 0}, {0, 0, 600, 300});
    ASSERT_FALSE(draw.get_vertices().empty());
    for (const auto& v : draw.get_vertices()) {
        EXPECT_GE(v.m_position.x, clip.x);
        EXPECT_LE(v.m_position.x, clip.x + clip.z);
        EXPECT_GE(v.m_position.y, clip.y);
        EXPECT_LE(v.m_position.y, clip.y + clip.w);
    }
}

TEST_F(BlenderGizmoTest, CachedRingsFollowCameraAndTargetChanges) {
    key(bgui::input_key::r);
    auto& draw = bgui::get_draw_list();
    draw.clear();
    drag({0, 0}, false, false);
    bgui::get_context().m_input_map.clear();
    target.set_position({.2f, 0, 0});
    draw.clear();
    drag({0, 0}, false, false);
    float right = 0.f;
    for (const auto& v : draw.get_vertices())
        right = std::max(right, v.m_position.x);
    EXPECT_NEAR(right, 314.f, 3.f);
    camera.viewMatrix = glm::translate(glm::mat4(1.f), glm::vec3(.1f, 0, 0));
    draw.clear();
    drag({0, 0}, false, false);
    right = 0.f;
    for (const auto& v : draw.get_vertices())
        right = std::max(right, v.m_position.x);
    EXPECT_NEAR(right, 334.f, 3.f);
}
} // namespace
