#include <gtest/gtest.h>
#include "runtime_tools_view.hpp"
#include "localized_layout.hpp"

TEST(ProfilerPanel, OrganizesCaptureIntoReadableSections) {
    bgui::scoped_interface scope;
    auto context = std::make_shared<editor::ui::editor_context>(std::make_shared<commons::ecs>());
    editor::ui::runtime_tools_view panel(context, std::make_shared<commons::render_system>());
    auto& dock = bgui::get_layout().add<bgui::dock>();
    panel.build(dock);

    const auto contains_text = [](const std::string& value) {
        bool found = false;
        const auto visit = [&](auto&& self, bgui::layout& layout) -> void {
            for (const auto& [layer, children] : layout.get_elements()) {
                (void)layer;
                for (const auto& child : children) {
                    if (const auto* text = dynamic_cast<const bgui::text*>(child.get());
                        text && text->get_buffer() == value)
                        found = true;
                    if (auto* nested = child->as_layout())
                        self(self, *nested);
                }
            }
        };
        visit(visit, bgui::get_layout());
        return found;
    };

    EXPECT_TRUE(contains_text("Frame overview"));
    EXPECT_TRUE(contains_text("History and diagnostics"));
    EXPECT_TRUE(contains_text("CPU timeline and hot spots"));
}

TEST(ProfilerPanel, DockRemovalLeavesUpdatesSafe) {
    bgui::scoped_interface scope;
    auto context = std::make_shared<editor::ui::editor_context>(std::make_shared<commons::ecs>());
    auto renderer = std::make_shared<commons::render_system>();
    editor::ui::runtime_tools_view panel(context, renderer);
    auto& dock = bgui::get_layout().add<bgui::dock>();
    panel.build(dock);
    bgui::window* window = nullptr;
    for (const auto& [layer, children] : dock.get_elements())
        for (const auto& child : children)
            if (auto* candidate = dynamic_cast<bgui::window*>(child.get())) window = candidate;
    ASSERT_NE(window, nullptr);
    EXPECT_EQ(window->get_title().get_buffer(), editor::ui::tr("Profiler"));
    ASSERT_TRUE(dock.remove_window(window));
    EXPECT_NO_THROW(panel.update());
}
TEST(ProfilerPanel, RootReplacementLeavesUpdatesSafe) {
    bgui::scoped_interface scope;
    auto context = std::make_shared<editor::ui::editor_context>(std::make_shared<commons::ecs>());
    editor::ui::runtime_tools_view panel(context, std::make_shared<commons::render_system>());
    auto& dock = bgui::get_layout().add<bgui::dock>();
    panel.build(dock);
    bgui::get_layout().remove(&dock);
    EXPECT_NO_THROW(panel.update());
}

#if BENGINE_PROFILING
TEST(ProfilerPanel, LimitsRenderedTimelineWithoutTruncatingCapturedEvents) {
    bgui::scoped_interface scope;
    auto context = std::make_shared<editor::ui::editor_context>(std::make_shared<commons::ecs>());
    editor::ui::runtime_tools_view panel(context, std::make_shared<commons::render_system>());
    auto& dock = bgui::get_layout().add<bgui::dock>();
    panel.build(dock);

    auto& profiler = bubble::profiler::instance();
    const bool profiling_was_enabled = profiler.enabled.exchange(true);
    profiler.next_frame(.016);
    for (int index = 0; index < 150; ++index) {
        BUBBLE_PROFILE("panel-test-scope", "test");
    }
    profiler.next_frame(.016);

    panel.update();

    std::string details;
    const auto visit = [&](auto&& self, bgui::layout& layout) -> void {
        for (const auto& [layer, children] : layout.get_elements()) {
            (void)layer;
            for (const auto& child : children) {
                if (const auto* text = dynamic_cast<const bgui::text*>(child.get());
                    text && text->get_buffer().starts_with("Thread | Scope | Offset"))
                    details = text->get_buffer();
                if (auto* nested = child->as_layout())
                    self(self, *nested);
            }
        }
    };
    visit(visit, bgui::get_layout());

    std::size_t rows = 0;
    for (std::size_t position = 0;
         (position = details.find(" | +", position)) != std::string::npos;
         position += 4)
        ++rows;

    profiler.enabled = profiling_was_enabled;
    EXPECT_EQ(rows, 40u);
    EXPECT_NE(details.find("More events available in export"), std::string::npos);
    EXPECT_EQ(profiler.snapshot().back().events.size(), 150u);
}
#endif
