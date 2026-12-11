#include "../core/localization.hpp"
#include "runtime_tools_view.hpp"
#include <elem/button.hpp>
#include <elem/inputbox.hpp>
#include <lay/linear.hpp>
#include <algorithm>
#include <array>
#include <fstream>
#include <map>
#include <iomanip>
#include <sstream>
#include <stdexcept>
#include <unordered_map>
#if defined(__linux__)
#include <unistd.h>
#endif

namespace editor::ui {
namespace {

constexpr std::size_t max_profiler_timeline_events = 40;

class profiler_graph final : public bgui::element {
public:
    const std::vector<bubble::profile_frame>* frames{};
    bool supports_render_cache() const override { return false; }

    void get_requires(bgui::draw_data* data) override {
        bgui::element::get_requires(data);
        if (!frames || frames->size() < 2)
            return;

        auto& draw = data->m_draw_list;
        const auto color = draw.get_color();
        const float x = processed_x();
        const float y = processed_y();
        const float width = processed_width();
        const float height = processed_height();
        double maximum = 33.333;
        for (const auto& frame : *frames)
            maximum = std::max(maximum, frame.ms);
        const auto point = [&](std::size_t index) {
            return bgui::vec2{
                x + width * static_cast<float>(index) / static_cast<float>(frames->size() - 1),
                y + height - height * static_cast<float>((*frames)[index].ms / maximum)
            };
        };

        draw.set_color({.24f, .27f, .31f, .8f});
        for (int row = 1; row < 4; ++row) {
            const float line_y = y + height * static_cast<float>(row) / 4.f;
            draw.add_line({x, line_y}, {x + width, line_y}, 1.f);
        }
        draw.set_color({.4f, .8f, .5f, 1.f});
        for (std::size_t index = 1; index < frames->size(); ++index)
            draw.add_line(point(index - 1), point(index), 1.5f);
        draw.set_color({.9f, .4f, .3f, 1.f});
        const float threshold = y + height - height * static_cast<float>(33.333 / maximum);
        draw.add_line({x, threshold}, {x + width, threshold});
        draw.set_color(color);
    }
};

class profiler_layout final : public bgui::linear {
public:
    profiler_layout() : bgui::linear(bgui::orientation::vertical) { set_scrollable(true); }
    std::function<void()> refresh;
    void on_update() override {
        if (refresh)
            refresh();
        bgui::linear::on_update();
    }
};

void style_section(bgui::linear& section) {
    section.add_class("profiler-section");
    section.style.layout.require_mode(bgui::mode::match_parent, bgui::mode::wrap_content);
    section.style.layout.padding = bgui::vec4i{8, 6, 8, 6};
    section.style.layout.margin = bgui::vec4i{0, 0, 0, 6};
}

void style_button(bgui::button& button) {
    button.add_class("profiler-toolbar-button");
    button.style.layout.require_mode(bgui::mode::stretch, bgui::mode::pixel);
    button.style.layout.require_height(bgui::mode::pixel, 26.f);
}

void add_metric_card(bgui::linear& parent, const char* label, bgui::text*& value) {
    auto& card = parent.add<bgui::linear>(bgui::orientation::vertical);
    card.add_class("profiler-metric-card");
    card.style.layout.require_mode(bgui::mode::stretch, bgui::mode::wrap_content);
    card.style.layout.padding = bgui::vec4i{7, 5, 7, 5};
    card.style.layout.margin = bgui::vec4i{2, 0, 2, 0};
    auto& heading = card.add<bgui::text>(label, .25f);
    heading.add_class("profiler-metric-label");
    value = &card.add<bgui::text>("—", .38f);
    value->add_class("profiler-metric-value");
}

}

runtime_tools_view::runtime_tools_view(
    commons::window&,
    std::shared_ptr<editor_context> context,
    std::shared_ptr<commons::render_system> renderer
)
    : runtime_tools_view(std::move(context), std::move(renderer)) {}

runtime_tools_view::runtime_tools_view(
    std::shared_ptr<editor_context> context,
    std::shared_ptr<commons::render_system> renderer
)
    : m_context(std::move(context)) {
    if (!m_context || !m_context->registry || !renderer)
        throw std::invalid_argument("Profiler requires editor context and renderer");
}

void runtime_tools_view::build(bgui::dock& dock) {
    auto& window = dock.add_window(tr("Profiler"), bgui::dock_area::right, .30f);
    window.add_class("editor-panel");
    auto& content = bgui::panel_content(window).add<profiler_layout>();
    content.style.layout.require_mode(bgui::mode::match_parent, bgui::mode::match_parent);
    content.style.layout.padding = bgui::vec4i{8};
    content.refresh = [this] { update(); };

    auto& capture_controls = content.add<bgui::linear>(bgui::orientation::horizontal);
    capture_controls.style.layout.require_mode(bgui::mode::match_parent, bgui::mode::wrap_content);
    capture_controls.style.layout.margin = bgui::vec4i{0, 0, 0, 4};
    auto& pause = capture_controls.add<bgui::button>("Pause capture", .30f, [this] {
        if (!m_paused) {
            m_capture = bubble::profiler::instance().snapshot();
            if (!m_capture.empty())
                m_selected = m_capture.size() - 1;
        }
        m_paused = !m_paused;
        bubble::profiler::instance().enabled = !m_paused && BENGINE_PROFILING;
    });
    style_button(pause);
    auto& previous = capture_controls.add<bgui::button>("Previous", .30f, [this] {
        if (m_selected) {
            if (!m_paused)
                m_capture = bubble::profiler::instance().snapshot();
            m_paused = true;
            bubble::profiler::instance().enabled = false;
            --m_selected;
        }
    });
    style_button(previous);
    auto& next = capture_controls.add<bgui::button>("Next", .30f, [this] {
        if (m_selected + 1 < m_capture.size()) {
            if (!m_paused)
                m_capture = bubble::profiler::instance().snapshot();
            m_paused = true;
            bubble::profiler::instance().enabled = false;
            ++m_selected;
        }
    });
    style_button(next);

    auto& export_controls = content.add<bgui::linear>(bgui::orientation::horizontal);
    export_controls.style.layout.require_mode(bgui::mode::match_parent, bgui::mode::wrap_content);
    export_controls.style.layout.margin = bgui::vec4i{0, 0, 0, 4};
    auto& baseline = export_controls.add<bgui::button>("Set baseline", .30f, [this] {
        m_baseline = m_capture;
    });
    style_button(baseline);
    for (const bool chrome : {false, true}) {
        auto& export_button = export_controls.add<bgui::button>(
            chrome ? "Chrome Trace" : "Export JSON", .30f, [this, chrome] {
                if (m_context->project_root.empty()) {
                    m_status = "Open a saved project before exporting";
                    return;
                }
                const auto stamp = std::chrono::duration_cast<std::chrono::microseconds>(
                    std::chrono::system_clock::now().time_since_epoch()).count();
                const auto path = m_context->project_root / ("profiler-" +
                    std::to_string(stamp) + (chrome ? ".trace.json" : ".json"));
                std::string error;
                const auto saved = m_paused
                    ? bubble::profiler::export_frames(m_capture, path, chrome, error)
                    : bubble::profiler::instance().export_capture(path, chrome, error);
                m_status = saved ? path.string() : error;
            });
        style_button(export_button);
    }

    auto& filter = content.add<bgui::inputbox>(
        "", "Filter name / category / thread", .30f,
        [this](const std::string& value) { m_filter = value.substr(0, 256); },
        bgui::input_mode::inputbox
    );
    filter.add_class("profiler-filter");
    filter.style.layout.require_mode(bgui::mode::match_parent, bgui::mode::pixel);
    filter.style.layout.require_height(bgui::mode::pixel, 28.f);
    filter.style.layout.margin = bgui::vec4i{0, 0, 0, 6};

    auto& frame_section = content.add<bgui::linear>(bgui::orientation::vertical);
    style_section(frame_section);
    auto& frame_heading = frame_section.add<bgui::text>("Frame overview", .30f);
    frame_heading.add_class("profiler-section-heading");
    auto& graph = frame_section.add<profiler_graph>();
    graph.frames = &m_capture;
    graph.style.layout.require_mode(bgui::mode::match_parent, bgui::mode::pixel);
    graph.style.layout.require_height(bgui::mode::pixel, 88.f);

    auto& metrics = content.add<bgui::linear>(bgui::orientation::vertical);
    metrics.style.layout.require_mode(bgui::mode::match_parent, bgui::mode::wrap_content);
    metrics.style.layout.margin = bgui::vec4i{0, 0, 0, 6};
    auto& primary_metrics = metrics.add<bgui::linear>(bgui::orientation::horizontal);
    primary_metrics.style.layout.require_mode(bgui::mode::match_parent, bgui::mode::wrap_content);
    add_metric_card(primary_metrics, "FRAME TIME", m_frametime_value);
    add_metric_card(primary_metrics, "FPS", m_fps_value);
    auto& render_metrics = metrics.add<bgui::linear>(bgui::orientation::horizontal);
    render_metrics.style.layout.require_mode(bgui::mode::match_parent, bgui::mode::wrap_content);
    add_metric_card(render_metrics, "GPU", m_gpu_value);
    add_metric_card(render_metrics, "MESH DRAWS", m_draws_value);

    auto& statistics_section = content.add<bgui::linear>(bgui::orientation::vertical);
    style_section(statistics_section);
    auto& statistics_heading = statistics_section.add<bgui::text>("History and diagnostics", .30f);
    statistics_heading.add_class("profiler-section-heading");
    m_stats = &statistics_section.add<bgui::text>("Waiting for frames", .28f);
    m_stats->add_class("profiler-statistics");
    m_stats->style.layout.require_mode(bgui::mode::match_parent, bgui::mode::wrap_content);

    auto& timeline_section = content.add<bgui::linear>(bgui::orientation::vertical);
    style_section(timeline_section);
    auto& timeline_heading = timeline_section.add<bgui::text>("CPU timeline and hot spots", .30f);
    timeline_heading.add_class("profiler-section-heading");
    m_summary = &timeline_section.add<bgui::text>("Waiting for frames", .28f);
    m_summary->add_class("profiler-frame-status");
    m_details = &timeline_section.add<bgui::text>("", .27f);
    m_details->add_class("profiler-timeline");
    m_details->style.layout.require_mode(bgui::mode::match_parent, bgui::mode::wrap_content);
}

void runtime_tools_view::update() {
    if (!m_summary || !m_stats || !m_details || !m_frametime_value ||
        !m_fps_value || !m_gpu_value || !m_draws_value)
        return;
    const auto now = std::chrono::steady_clock::now();
    if (now - m_refresh < std::chrono::milliseconds(200))
        return;
    m_refresh = now;
    BUBBLE_PROFILE("Profiler panel", "Editor");

    const std::array<bgui::text*, 7> targets{
        m_summary, m_stats, m_details, m_frametime_value, m_fps_value, m_gpu_value, m_draws_value
    };
    std::array<bool, 7> attached{};
    const auto visit = [&](auto&& self, bgui::layout& layout) -> void {
        for (const auto& [layer, children] : layout.get_elements()) {
            (void)layer;
            for (const auto& child : children) {
                for (std::size_t index = 0; index < targets.size(); ++index)
                    attached[index] = attached[index] || child.get() == targets[index];
                if (std::all_of(attached.begin(), attached.end(), [](bool value) { return value; }))
                    return;
                if (auto* nested = child->as_layout())
                    self(self, *nested);
            }
        }
    };
    visit(visit, bgui::get_layout());
    if (!std::all_of(attached.begin(), attached.end(), [](bool value) { return value; })) {
        m_summary = m_stats = m_details = nullptr;
        m_frametime_value = m_fps_value = m_gpu_value = m_draws_value = nullptr;
        return;
    }

    {
        BUBBLE_PROFILE("Profiler snapshot", "Editor");
        if (!m_paused) {
            m_capture = bubble::profiler::instance().summaries();
            if (!m_capture.empty())
                m_selected = m_capture.size() - 1;
        }
    }
    if (m_paused) {
        const auto completed = bubble::profiler::instance().summaries();
        for (auto& frozen : m_capture) {
            const auto found = std::find_if(completed.begin(), completed.end(),
                [&](const auto& frame) { return frame.id == frozen.id; });
            if (found != completed.end()) {
                frozen.gpu_ms = found->gpu_ms;
                frozen.gpu_passes = found->gpu_passes;
                frozen.queries = found->queries;
            }
        }
    }
    if (m_capture.empty()) {
        const auto waiting = BENGINE_PROFILING
            ? "Waiting for frames" : "Profiling disabled at build time";
        m_summary->set_buffer(waiting);
        m_stats->set_buffer(waiting);
        m_frametime_value->set_buffer("—");
        m_fps_value->set_buffer("—");
        m_gpu_value->set_buffer("—");
        m_draws_value->set_buffer("—");
        return;
    }

    m_selected = std::min(m_selected, m_capture.size() - 1);
    const auto stats = [&] {
        BUBBLE_PROFILE("Profiler statistics", "Editor");
        return bubble::summarize_frames(m_capture);
    }();
    const auto selected = m_paused
        ? std::optional<bubble::profile_frame>{}
        : bubble::profiler::instance().inspect(m_capture[m_selected].id);
    const auto& frame = selected ? *selected : m_capture[m_selected];
    BUBBLE_PROFILE("Profiler formatting", "Editor");

    std::ostringstream metric;
    metric << std::fixed << std::setprecision(2) << frame.ms << " ms";
    m_frametime_value->set_buffer(metric.str());
    metric.str({});
    metric.clear();
    metric << std::fixed << std::setprecision(1) << (frame.ms > 0 ? 1000 / frame.ms : 0);
    m_fps_value->set_buffer(metric.str());
    metric.str({});
    metric.clear();
    if (frame.gpu_ms < 0)
        metric << "Pending";
    else
        metric << std::fixed << std::setprecision(2) << frame.gpu_ms << " ms";
    m_gpu_value->set_buffer(metric.str());
    m_draws_value->set_buffer(std::to_string(frame.draw_calls));
    m_summary->set_buffer(std::string(m_context->is_playing ? "Play" : "Editor") +
        (m_paused ? "  |  Frozen" : "  |  Live") + "  |  Frame " + std::to_string(frame.id));

    std::ostringstream out;
    out << std::fixed << std::setprecision(2)
        << "Frame history (ms)  mean " << stats.mean << "  |  median " << stats.median
        << "  |  P95 " << stats.p95 << "  |  P99 " << stats.p99
        << "\nFPS history  avg " << (stats.mean > 0 ? 1000 / stats.mean : 0)
        << "  |  min " << (stats.maximum > 0 ? 1000 / stats.maximum : 0)
        << "  |  max " << (stats.minimum > 0 ? 1000 / stats.minimum : 0)
        << "\nGPU render interval: ";
    if (frame.gpu_ms < 0)
        out << "unavailable / pending";
    else
        out << frame.gpu_ms << " ms";
    for (const auto& [pass, ms] : frame.gpu_passes)
        if (pass != "Render")
            out << "\nGPU " << pass << ": " << ms << " ms";
    for (const auto& query : frame.queries)
        if (!query.complete())
            out << "\nGPU incomplete: " << query.view << "/" << query.detail << " "
                << query.completed << "/" << query.expected << " | skipped " << query.skipped;
    out << "\nMesh draws: " << frame.draw_calls
        << "  |  Submitted triangles: " << frame.triangles
        << "  |  Index references: " << frame.vertices;

    std::size_t components = 0;
    for (const auto& [id, list] : m_context->registry->entities) {
        (void)id;
        components += list.size();
    }
    out << "\nECS entities (live): " << m_context->registry->entities.size()
        << "  |  Components: " << components;
#if defined(__linux__)
    std::ifstream memory("/proc/self/statm");
    std::uint64_t pages{}, resident{};
    if (memory >> pages >> resident)
        out << "\nProcess RSS (live): "
            << resident * static_cast<double>(sysconf(_SC_PAGESIZE)) / (1024 * 1024) << " MiB";
    else
        out << "\nProcess RSS: unavailable";
#else
    out << "\nProcess RSS: unavailable on this platform";
#endif
    if (frame.ms > 33.333)
        out << "\nALERT: frame over 33.33 ms";
    if (frame.ms > stats.median * 2 && frame.ms > 16.667)
        out << "  |  Stutter (>2x median)";
    if (frame.dropped)
        out << "\nDropped scope events: " << frame.dropped;
    if (!m_baseline.empty())
        out << "\nMean delta from baseline: "
            << stats.mean - bubble::summarize_frames(m_baseline).mean << " ms";
    out << "\nVRAM / asset bytes / allocation tracking: unavailable";
    if (!m_status.empty())
        out << "\nExport: " << m_status;
    double cpu = 0;
    for (const auto& event : frame.events)
        if (!event.parent)
            cpu += event.total_us;
    out << "\nCPU instrumented root scopes (sum): " << cpu / 1000 << " ms";
    m_stats->set_buffer(out.str());

    if (m_details_frame_id != frame.id || m_details_filter != m_filter) {
        std::ostringstream details;
        details << std::fixed << std::setprecision(3);
        details << "Thread | Scope | Offset | Total / self ms\n";
        std::vector<const bubble::profile_event*> events;
        events.reserve(frame.events.size());
        for (const auto& event : frame.events)
            events.push_back(&event);
        std::sort(events.begin(), events.end(),
            [](const auto* a, const auto* b) {
                if (a->start_us != b->start_us)
                    return a->start_us < b->start_us;
                return a->id < b->id;
            });

        std::unordered_map<std::uint64_t, std::size_t> depths;
        depths.reserve(events.size());
        for (const auto* event : events) {
            std::size_t depth = 0;
            if (const auto parent = depths.find(event->parent); parent != depths.end())
                depth = parent->second + 1;
            depths.emplace(event->id, depth);
        }

        std::size_t shown = 0;
        for (const auto* event : events) {
            const auto thread = std::to_string(event->thread);
            if (!m_filter.empty() && event->name.find(m_filter) == std::string::npos &&
                event->category.find(m_filter) == std::string::npos &&
                event->view.find(m_filter) == std::string::npos &&
                event->phase.find(m_filter) == std::string::npos &&
                thread.find(m_filter) == std::string::npos)
                continue;
            if (shown == max_profiler_timeline_events) {
                details << "More events available in export\n";
                break;
            }
            ++shown;
            const auto depth = depths.find(event->id);
            const auto offset = events.empty() ? 0 : event->start_us - events.front()->start_us;
            details << thread << " | "
                << std::string(depth == depths.end() ? 0 : depth->second * 2, ' ')
                << event->view << "/" << event->phase << " " << event->name << " | +"
                << offset / 1000 << " | " << event->total_us / 1000 << " / "
                << event->self_us / 1000 << "\n";
        }

        struct cost {
            std::size_t calls{};
            double self{};
        };
        std::map<std::string, cost> totals;
        for (const auto* event : events) {
            const auto thread = std::to_string(event->thread);
            if (!m_filter.empty() && event->name.find(m_filter) == std::string::npos &&
                event->category.find(m_filter) == std::string::npos &&
                event->view.find(m_filter) == std::string::npos &&
                event->phase.find(m_filter) == std::string::npos &&
                thread.find(m_filter) == std::string::npos)
                continue;
            auto& total = totals[event->name];
            ++total.calls;
            total.self += event->self_us;
        }
        std::vector<std::pair<std::string, cost>> ranked(totals.begin(), totals.end());
        std::sort(ranked.begin(), ranked.end(),
            [](const auto& a, const auto& b) { return a.second.self > b.second.self; });
        details << "\nTop scopes by self time | Calls\n";
        for (std::size_t index = 0; index < std::min<std::size_t>(10, ranked.size()); ++index)
            details << ranked[index].first << " | " << ranked[index].second.self / 1000
                << " ms | " << ranked[index].second.calls << "\n";
        m_details->set_buffer(details.str());
        m_details_frame_id = frame.id;
        m_details_filter = m_filter;
    }
}

}
