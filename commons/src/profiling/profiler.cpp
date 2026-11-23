#include "profiling/profiler.hpp"
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cerrno>
#include <cstring>
#include <numeric>
#include <string_view>
#include <rapidjson/stringbuffer.h>
#include <rapidjson/writer.h>
namespace bubble {
namespace {
std::atomic<std::uint64_t> sequence{1};
thread_local profile_context context;
std::string bounded_label(const char* value, std::size_t limit) {
    const std::string_view text(value ? value : "");
    auto length = std::min(text.size(), limit);
    while (length && length < text.size() &&
        (static_cast<unsigned char>(text[length]) & 0xc0) == 0x80) --length;
    return std::string(text.substr(0, length));
}
}
profile_context current_profile_context() noexcept { return context; }
profile_context_scope::profile_context_scope(const char* view, const char* phase, std::uint32_t camera, int width, int height) noexcept : previous_(context) {
    if (view) context.view = view;
    if (phase) context.phase = phase;
    if (camera || width || height) { context.camera=camera; context.width=width; context.height=height; }
}
profile_context_scope::~profile_context_scope() { context = previous_; }
thread_local profile_scope* profile_scope::top_ = nullptr;
profiler& profiler::instance() { static profiler value; return value; }
profile_statistics summarize_frames(const std::vector<profile_frame>& frames) {
    std::vector<double> values;
    for (const auto& f : frames) if (std::isfinite(f.ms) && f.ms > 0) values.push_back(f.ms);
    if (values.empty()) return {};
    std::sort(values.begin(), values.end());
    auto percentile = [&](double p) { return values[static_cast<std::size_t>(std::ceil(p * values.size())) - 1]; };
    const auto n = values.size();
    return {std::accumulate(values.begin(), values.end(), 0.0) / n,
        (values[(n-1)/2]+values[n/2])/2, percentile(.95), percentile(.99), values.front(), values.back()};
}
void profiler::next_frame(double seconds) {
#if BENGINE_PROFILING
    std::lock_guard lock(mutex_);
    if ((current_.id || !current_.events.empty()) && enabled.load(std::memory_order_relaxed)) {
        current_.ms = std::isfinite(seconds) && seconds > 0 ? seconds * 1000 : 0;
        frames_.push_back(std::move(current_));
        if (frames_.size() > 240) frames_.pop_front();
    }
    current_ = {};
    current_.id = ++frame_id;
#endif
}
void profiler::record(profile_event event) noexcept {
    try {
        std::lock_guard lock(mutex_);
        if (!enabled.load(std::memory_order_relaxed)) return;
        profile_frame* target = event.frame == current_.id ? &current_ : nullptr;
        if (!target) for (auto& frame : frames_) if (frame.id == event.frame) { target = &frame; break; }
        if (!target) return;
        if (target->events.size() < 4096) target->events.push_back(std::move(event));
        else ++target->dropped;
    } catch (...) { }
}
void profiler::add_counter(const char* name, std::uint64_t amount) {
    if (!name) return;
    for (auto& c : current_.counters) if (c.view == context.view && c.phase == context.phase && c.name == name) { c.value += amount; return; }
    if (current_.counters.size() < 512) current_.counters.push_back({bounded_label(context.view,64), bounded_label(context.phase,128), bounded_label(name,64), amount});
    else ++current_.dropped_counter_updates;
}
void profiler::counter(const char* name, std::uint64_t amount) noexcept {
#if BENGINE_PROFILING
    if (!enabled.load(std::memory_order_relaxed)) return;
    try { std::lock_guard lock(mutex_); add_counter(name, amount); } catch (...) { }
#endif
}
void profiler::draw(std::uint64_t vertices, std::uint64_t triangles) noexcept { draw_instanced(vertices,triangles,0); }
void profiler::draw_instanced(std::uint64_t vertices, std::uint64_t triangles, std::uint64_t instances) noexcept {
#if BENGINE_PROFILING
    if (!enabled.load(std::memory_order_relaxed)) return;
    try {
        std::lock_guard lock(mutex_);
        ++current_.draw_calls; current_.vertices += vertices; current_.triangles += triangles;
        add_counter("mesh_draws",1); add_counter("triangles_submitted",triangles);
        add_counter("index_references",vertices); if (instances) add_counter("instances_submitted",instances);
    } catch (...) { }
#endif
}
void profiler::query(std::uint64_t frame, const char* view, const char* pass, const char* detail,
    std::uint64_t expected, std::uint64_t completed, std::uint64_t skipped, double ms, std::uint32_t camera, int width, int height) noexcept {
#if BENGINE_PROFILING
    if (!view || !pass || !detail) return;
    try {
        std::lock_guard lock(mutex_);
        auto* target = current_.id == frame ? &current_ : nullptr;
        if (!target) for (auto& f : frames_) if (f.id == frame) { target = &f; break; }
        if (!target) return;
        auto found = std::find_if(target->queries.begin(),target->queries.end(),[&](const auto& q) { return q.view==view && q.pass==pass && q.detail==detail && q.camera==camera && q.width==width && q.height==height; });
        if (found == target->queries.end()) {
            if (target->queries.size() >= 256) { target->dropped_query_updates += expected+completed+skipped; return; }
            target->queries.push_back({bounded_label(view,64),bounded_label(pass,64),bounded_label(detail,128)});
            found = std::prev(target->queries.end());
            found->camera=camera; found->width=width; found->height=height;
        }
        found->expected += expected; found->completed += completed; found->skipped += skipped;
        if (std::isfinite(ms) && ms >= 0) found->ms += ms;
    } catch (...) { }
#endif
}
std::vector<profile_frame> profiler::summaries() const {
    std::lock_guard lock(mutex_);
    std::vector<profile_frame> result; result.reserve(frames_.size());
    for (const auto& f : frames_) {
        profile_frame summary;
        summary.id=f.id; summary.ms=f.ms; summary.gpu_ms=f.gpu_ms; summary.dropped=f.dropped;
        summary.dropped_query_updates=f.dropped_query_updates; summary.dropped_counter_updates=f.dropped_counter_updates;
        summary.draw_calls=f.draw_calls; summary.triangles=f.triangles; summary.vertices=f.vertices;
        summary.gpu_passes=f.gpu_passes; summary.queries=f.queries;
        result.push_back(std::move(summary));
    }
    return result;
}
std::optional<profile_frame> profiler::inspect(std::uint64_t frame) const {
    std::lock_guard lock(mutex_);
    for (const auto& f : frames_) if (f.id == frame) return f;
    return std::nullopt;
}
void profiler::gpu(std::uint64_t frame, double ms, const char* pass) {
    if (!std::isfinite(ms) || ms < 0 || !pass) return;
    std::lock_guard lock(mutex_);
    auto add = [ms, pass](profile_frame& f) {
        if (std::string_view(pass) == "Render") { if (f.gpu_ms < 0) f.gpu_ms = 0; f.gpu_ms += ms; }
        for (auto& [name, time] : f.gpu_passes) if (name == pass) { time += ms; return; }
        f.gpu_passes.emplace_back(pass, ms);
    };
    if (current_.id == frame) add(current_);
    else for (auto& f : frames_) if (f.id == frame) { add(f); break; }
}
std::vector<profile_frame> profiler::snapshot() const {
    std::lock_guard lock(mutex_); return {frames_.begin(), frames_.end()};
}
profile_scope::profile_scope(const char* name, const char* category) noexcept {
    if (!profiler::instance().enabled.load(std::memory_order_relaxed)) return;
    try {
        event_.name = bounded_label(name, 256);
        event_.category = bounded_label(category, 64);
        event_.view = bounded_label(context.view, 64); event_.phase = bounded_label(context.phase,128);
        event_.id = sequence.fetch_add(1, std::memory_order_relaxed);
        event_.frame = profiler::instance().frame_id.load(std::memory_order_relaxed);
        static thread_local const auto thread_id = sequence.fetch_add(1, std::memory_order_relaxed);
        event_.thread = thread_id;
        parent_ = top_; event_.parent = parent_ ? parent_->event_.id : 0;
        start_ = std::chrono::steady_clock::now();
        event_.start_us = std::chrono::duration<double, std::micro>(start_.time_since_epoch()).count();
        active_ = true; top_ = this;
    } catch (...) { }
}
profile_scope::~profile_scope() {
    if (!active_) return;
    event_.total_us = std::chrono::duration<double, std::micro>(std::chrono::steady_clock::now()-start_).count();
    event_.self_us = std::max(0.0, event_.total_us-children_);
    top_ = parent_;
    if (parent_) parent_->children_ += event_.total_us;
    profiler::instance().record(std::move(event_));
}
bool profiler::export_capture(const std::filesystem::path& path, bool chrome, std::string& error) const {
    return export_frames(snapshot(), path, chrome, error);
}
bool profiler::export_frames(const std::vector<profile_frame>& frames, const std::filesystem::path& path, bool chrome, std::string& error) {
    error.clear();
    try {
        rapidjson::StringBuffer buffer; rapidjson::Writer<rapidjson::StringBuffer> w(buffer);
        w.StartObject(); w.Key("version"); w.Int(1);
        w.Key(chrome ? "traceEvents" : "frames"); w.StartArray();
        for (const auto& f : frames) {
            if (!chrome) {
                w.StartObject(); w.Key("id"); w.Uint64(f.id); w.Key("frametime_ms"); w.Double(f.ms);
                w.Key("gpu_ms"); if(f.gpu_ms < 0) w.Null(); else w.Double(f.gpu_ms);
                w.Key("draw_calls_mesh"); w.Uint64(f.draw_calls); w.Key("triangles_submitted"); w.Uint64(f.triangles);
                w.Key("vertices_submitted"); w.Uint64(f.vertices); w.Key("dropped_events"); w.Uint64(f.dropped);
                w.Key("dropped_query_updates"); w.Uint64(f.dropped_query_updates);
                w.Key("dropped_counter_updates"); w.Uint64(f.dropped_counter_updates);
                w.Key("gpu_passes_ms"); w.StartObject();
                for (const auto& [name, ms] : f.gpu_passes) { w.Key(name.c_str()); w.Double(ms); }
                w.EndObject();
                w.Key("queries"); w.StartArray();
                for (const auto& q : f.queries) {
                    w.StartObject(); w.Key("view"); w.String(q.view.c_str()); w.Key("pass"); w.String(q.pass.c_str());
                    w.Key("detail"); w.String(q.detail.c_str()); w.Key("expected"); w.Uint64(q.expected);
                    w.Key("completed"); w.Uint64(q.completed); w.Key("skipped"); w.Uint64(q.skipped);
                    w.Key("camera_entity"); w.Uint(q.camera); w.Key("width"); w.Int(q.width); w.Key("height"); w.Int(q.height);
                    w.Key("complete"); w.Bool(q.complete()); w.Key("ms"); if(q.completed) w.Double(q.ms); else w.Null(); w.EndObject();
                }
                w.EndArray(); w.Key("counters"); w.StartArray();
                for (const auto& c : f.counters) {
                    w.StartObject(); w.Key("view"); w.String(c.view.c_str()); w.Key("phase"); w.String(c.phase.c_str());
                    w.Key("name"); w.String(c.name.c_str()); w.Key("value"); w.Uint64(c.value); w.EndObject();
                }
                w.EndArray();
                w.Key("events"); w.StartArray();
            }
            for (const auto& e : f.events) {
                w.StartObject(); w.Key("name"); w.String(e.name.c_str()); w.Key("cat"); w.String(e.category.c_str());
                w.Key("ph"); w.String("X"); w.Key("pid"); w.Int(1); w.Key("tid"); w.Uint64(e.thread);
                w.Key("ts"); w.Double(e.start_us); w.Key("dur"); w.Double(e.total_us);
                w.Key("args"); w.StartObject(); w.Key("frame"); w.Uint64(e.frame); w.Key("id"); w.Uint64(e.id);
                w.Key("parent"); w.Uint64(e.parent); w.Key("self_us"); w.Double(e.self_us); w.Key("view"); w.String(e.view.c_str()); w.Key("phase"); w.String(e.phase.c_str()); w.EndObject(); w.EndObject();
            }
            if (!chrome) { w.EndArray(); w.EndObject(); }
        }
        w.EndArray(); w.EndObject();
        // Exclusive creation also protects against another exporter choosing this path.
#ifdef _WIN32
        auto* out = _wfopen(path.c_str(), L"wbx");
#else
        auto* out = std::fopen(path.c_str(), "wbx");
#endif
        if (!out) { error = std::string("Cannot create capture: ") + std::strerror(errno); return false; }
        const bool written = std::fwrite(buffer.GetString(), 1, buffer.GetSize(), out) == buffer.GetSize();
        const bool closed = std::fclose(out) == 0;
        if (!written || !closed) {
            error = "Cannot write capture";
            std::error_code ignored; std::filesystem::remove(path, ignored);
            return false;
        }
        return true;
    } catch (const std::exception& e) { error = e.what(); return false; }
}
}
