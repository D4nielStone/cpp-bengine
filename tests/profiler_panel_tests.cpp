#include <gtest/gtest.h>
#include "runtime_tools_view.hpp"
#include "localized_layout.hpp"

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
