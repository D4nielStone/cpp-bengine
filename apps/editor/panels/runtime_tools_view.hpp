#pragma once
#include "editor_context.hpp"
#include "panel.hpp"
#include "systems/render_system.hpp"
#include "os/window.hpp"
#include "profiling/profiler.hpp"
#include <elem/text.hpp>
#include <memory>
namespace editor::ui {
// Retain the panel type for existing editor integrations and workspace ownership.
class runtime_tools_view final : public panel {
public:
    runtime_tools_view(std::shared_ptr<editor_context>, std::shared_ptr<commons::render_system>);
    runtime_tools_view(commons::window&, std::shared_ptr<editor_context>, std::shared_ptr<commons::render_system>);
    void build(bgui::dock&) override;
    void update() override;
private:
    std::shared_ptr<editor_context> m_context;
    bgui::text* m_summary{};
    bgui::text* m_stats{};
    bgui::text* m_details{};
    bgui::text* m_frametime_value{};
    bgui::text* m_fps_value{};
    bgui::text* m_gpu_value{};
    bgui::text* m_draws_value{};
    std::vector<bubble::profile_frame> m_capture, m_baseline;
    std::string m_filter, m_status;
    std::string m_details_filter;
    std::size_t m_selected{};
    std::uint64_t m_details_frame_id{};
    bool m_paused{};
    std::chrono::steady_clock::time_point m_refresh{};
};
}
