#pragma once

#include "../core/localization.hpp"
#include "panel.hpp"
#include "cutscene_asset.hpp"
#include "../core/editor_context.hpp"
#include "systems/animation_system.hpp"
#include "components/sound_player.hpp"

#include <array>
#include <algorithm>
#include <charconv>
#include <chrono>
#include <cmath>
#include <iomanip>
#include <sstream>
#include <unordered_map>
#include <unordered_set>

namespace editor::ui {

class cutscene_view final : public panel {
public:
    using clock = std::chrono::steady_clock;
    explicit cutscene_view(std::shared_ptr<editor_context> context,
        std::function<clock::time_point()> now = [] { return clock::now(); })
        : m_context(std::move(context)), m_now(std::move(now)) {}
    ~cutscene_view() override { if (attached()) m_dock->remove_window(m_window); }

    double time() const { return m_cursor; }
    bool playing() const { return m_playing; }

    void build(bgui::dock& dock) override {
        m_dock = &dock;
        bgui::panel_facade facade(dock, tr("Cutscene"), bgui::dock_area::bottom);
        m_window = &facade.native();
        m_window->add_class("editor-panel");
        auto body = facade.content();
        body.native().set_scrollable(false);
        body.native().style.layout.padding = bgui::vec4i{2, 2, 2, 2};
        body.native().style.visual.visible = true;
        body.native().style.visual.background.normal = bgui::color{.065f, .065f, .065f, 1.f};
        m_controls = &body.add<bgui::linear>(bgui::orientation::vertical);
        m_controls->style.layout.require_mode(bgui::mode::match_parent, bgui::mode::stretch);
        m_controls->set_scrollable(true);
        m_controls->style.layout.limit_min = bgui::vec2i{0, 0};
        m_controls->style.visual.visible = true;
        m_controls->style.visual.background.normal = bgui::color{.065f, .065f, .065f, 1.f};
        auto& driver = body.add<refresh_driver, bgui::layer::overlay>();
        driver.refresh = [this] { update(); };
        driver.set_flex(false);
        driver.receives_input(false);
        for (const auto& [layer, elements] : dock.get_elements())
            for (const auto& element : elements)
                if (auto* files = dynamic_cast<bgui::window*>(element.get());
                    files && files->get_title().get_buffer() == tr("Arquivos")) {
                    dock.merge_window_as_tab(*files, *m_window);
                    break;
                }
        m_dirty = true;
    }

    void show() {
        if (!attached()) build(*m_dock);
        m_window->set_enable(true);
        auto configuration = m_dock->get_configuration();
        configuration.bottom_ratio = std::max(configuration.bottom_ratio, .26f);
        m_dock->apply_configuration(configuration);
        m_dock->focus_window(m_window);
    }

    void update() override {
        if (!attached()) {
            m_play_button = nullptr;
            m_record_button = nullptr;
            m_time_input = nullptr;
            m_timeline = nullptr;
            m_lanes.clear();
            if (m_snapshot_captured) stop_playback();
            else if (m_recording) stop_recording();
            return;
        }
        if (!m_window->is_enabled() || !m_dock->is_enabled()) {
            if (m_snapshot_captured) stop_playback();
            else if (m_recording) stop_recording();
            sync_transport_controls();
            return;
        }
        m_context->synchronize_selection();
        const auto active_root = normalized_root(m_context->project_root);
        if (active_root != m_asset_root && m_recording) stop_recording();
        if (m_context->is_playing && m_recording) stop_recording();
        if (active_root != m_asset_root && m_asset) {
            if (!m_asset->dirty()) {
                if (m_snapshot_captured) stop_playback();
                else if (m_recording) stop_recording();
                m_asset.reset();
                m_reference.clear();
                m_asset_root = active_root;
                m_dirty = true;
            } else {
                status(tr("Cutscene não salva do projeto anterior; salve antes de abrir ou criar outra."));
            }
        } else if (active_root != m_asset_root) {
            m_asset_root = active_root;
        }
        const auto selected = m_context->selected_entity == m_context->editor_camera_entity
            ? std::optional<std::uint32_t>{} : m_context->selected_entity;
        if (selected != m_selected) {
            m_selected = selected;
            m_dirty = true;
        }
        const auto revision = m_context->history_revision + m_context->events.revision(editor_event::scene);
        if (revision != m_revision) {
            m_revision = revision;
            m_dirty = true;
        }
        if (m_dirty) {
            m_dirty = false;
            rebuild();
        }
        if (m_timeline_scroll && m_timeline_scroll->processed_width() > 0) {
            const int width = std::max(1, int(m_timeline_scroll->processed_width() /
                bgui::get_global_scale()) - track_header_width - 12);
            if (m_viewport_width != width) {
                m_viewport_width = width;
                set_timeline_zoom(m_timeline_zoom);
            }
        }
        advance_playhead();
    }

private:
    class refresh_driver final : public bgui::element {
    public:
        std::function<void()> refresh;
        void on_update() override { if (refresh) refresh(); }
        void get_requires(bgui::draw_data*) override {}
    };

    class lane final : public bgui::element {
    public:
        double duration{5.}, cursor{};
        std::vector<double> keys;
        std::optional<std::array<double, 4>> audio;
        std::optional<std::array<double, 2>> clip;
        std::function<void(double)> seek;
        std::function<void(std::size_t, double)> move_key;
        std::function<void(double, double)> edit_clip;
        std::optional<std::size_t> dragging;
        double drag_x{}, original_time{}, drag_time{};
        double clip_start{}, clip_duration{}, clip_drag_x{};
        enum class clip_drag { none, move, left, right } clip_drag_mode{};
        bool scrubbing{}, is_ruler{};
        lane() {
            type = "cutscene-timeline-lane";
            receives_input(true);
            style.layout.limit_min = bgui::vec2i{0, 0};
            style.layout.require_mode(bgui::mode::match_parent, bgui::mode::pixel);
            style.layout.require_height(bgui::mode::pixel, 32.f);
        }
        void on_clicked() override {
            bgui::element::on_clicked();
            dragging.reset();
            scrubbing = false;
            const auto mouse = bgui::get_mouse_position();
            if (clip && edit_clip && processed_width() > 0) {
                const double left = processed_x() + processed_width() * (*clip)[0] / duration;
                const double right = processed_x() + processed_width() * ((*clip)[0] + (*clip)[1]) / duration;
                const double edge = 8. * bgui::get_global_scale();
                if (mouse.x >= left - edge && mouse.x <= right + edge) {
                    clip_start = (*clip)[0];
                    clip_duration = (*clip)[1];
                    clip_drag_x = mouse.x;
                    clip_drag_mode = std::abs(mouse.x - left) <= edge ? clip_drag::left :
                        std::abs(mouse.x - right) <= edge ? clip_drag::right : clip_drag::move;
                    return;
                }
            }
            if (move_key && processed_width() > 0) {
                double nearest = 9. * bgui::get_global_scale();
                for (std::size_t index = 0; index < keys.size(); ++index) {
                    const double x = processed_x() + processed_width() * keys[index] / duration;
                    const double distance = std::abs(mouse.x - x);
                    if (distance < nearest) {
                        nearest = distance;
                        dragging = index;
                    }
                }
                if (dragging) {
                    drag_x = mouse.x;
                    original_time = drag_time = keys[*dragging];
                    return;
                }
            }
            if (seek && processed_width() > 0) {
                scrubbing = true;
                seek(std::clamp(double(mouse.x - processed_x()) / processed_width(), 0., 1.) * duration);
            }
        }
        void set_drag(const bgui::vec2i&) override {
            if (clip_drag_mode != clip_drag::none && clip && processed_width() > 0) {
                const double delta = double(bgui::get_mouse_position().x - clip_drag_x) *
                    duration / processed_width();
                if (clip_drag_mode == clip_drag::move) {
                    clip_start = std::clamp((*clip)[0] + delta, 0., duration - (*clip)[1]);
                    clip_duration = (*clip)[1];
                } else if (clip_drag_mode == clip_drag::left) {
                    const double end = (*clip)[0] + (*clip)[1];
                    clip_start = std::clamp((*clip)[0] + delta, 0., end - .05);
                    clip_duration = end - clip_start;
                } else {
                    clip_start = (*clip)[0];
                    clip_duration = std::clamp((*clip)[1] + delta, .05, duration - clip_start);
                }
            } else if (dragging && processed_width() > 0)
                drag_time = std::clamp(original_time +
                    double(bgui::get_mouse_position().x - drag_x) * duration / processed_width(), 0., duration);
            else if (scrubbing && seek && processed_width() > 0)
                seek(std::clamp(double(bgui::get_mouse_position().x - processed_x()) /
                    processed_width(), 0., 1.) * duration);
        }
        void on_released() override {
            bgui::element::on_released();
            const auto key = dragging;
            dragging.reset();
            scrubbing = false;
            if (clip_drag_mode != clip_drag::none) {
                clip_drag_mode = clip_drag::none;
                if (clip && edit_clip && (clip_start != (*clip)[0] || clip_duration != (*clip)[1]))
                    edit_clip(clip_start, clip_duration);
            }
            if (key && move_key) move_key(*key, drag_time);
        }
        bool supports_render_cache() const override { return false; }
        void get_requires(bgui::draw_data* data) override {
            bgui::element::get_requires(data);
            auto& draw = data->m_draw_list;
            const auto previous = draw.get_color();
            const float x = processed_x(), y = processed_y(), width = processed_width(), height = processed_height();
            draw.set_color({.125f, .125f, .13f, 1.f});
            draw.add_quad({x, y}, {x + width, y}, {x + width, y + height}, {x, y + height});
            if (width > 0 && height > 0) {
                const double major_step = tick_step(duration, width / bgui::get_global_scale());
                double minor_step = major_step / 5.;
                if (duration / minor_step > 2000.) minor_step = duration / 2000.;
                for (double tick = 0.; tick <= duration; tick += minor_step) {
                    const float px = x + width * float(tick / duration);
                    const bool major = std::abs(std::remainder(tick, major_step)) < minor_step * .1;
                    draw.set_color(major ? bgui::color{.25f, .25f, .25f, 1.f} :
                        bgui::color{.155f, .155f, .16f, 1.f});
                    draw.add_line({px, y + (is_ruler && !major ? height * .5f : 0.f)},
                        {px, y + height - 1});
                }
            }
            draw.set_color({.20f, .20f, .20f, 1.f});
            draw.add_line({x, y + height - 1}, {x + width, y + height - 1});
            if (clip) {
                const double start = clip_drag_mode == clip_drag::none ? (*clip)[0] : clip_start;
                const double length = clip_drag_mode == clip_drag::none ? (*clip)[1] : clip_duration;
                const float left = x + width * float(start / duration);
                const float right = x + width * float((start + length) / duration);
                draw.set_color({.31f, .19f, .32f, 1.f});
                draw.add_quad({left, y + 6}, {right, y + 6}, {right, y + height - 6}, {left, y + height - 6});
                draw.set_color({.64f, .43f, .65f, 1.f});
                draw.add_line({left + 2, y + 6}, {left + 2, y + height - 6}, 2.f);
                draw.add_line({right - 2, y + 6}, {right - 2, y + height - 6}, 2.f);
            }
            if (audio) {
                const float left = x + width * float((*audio)[0] / duration);
                const float right = x + width * float(((*audio)[0] + (*audio)[1]) / duration);
                draw.set_color({.22f, .38f, .58f, 1.f});
                draw.add_quad({left, y + 7}, {right, y + 7}, {right, y + height - 9}, {left, y + height - 9});
                const float fade_in = x + width * float(((*audio)[0] + (*audio)[2]) / duration);
                const float fade_out = x + width * float(((*audio)[0] + (*audio)[1] - (*audio)[3]) / duration);
                draw.set_color({.48f, .68f, .88f, 1.f});
                draw.add_line({left, y + 7}, {fade_in, y + height - 9}, 2.f);
                draw.add_line({fade_out, y + height - 9}, {right, y + 7}, 2.f);
            }
            draw.set_color({.90f, .72f, .24f, 1.f});
            for (std::size_t index = 0; index < keys.size(); ++index) {
                const double time = dragging == index ? drag_time : keys[index];
                const float px = x + width * float(time / duration);
                draw.add_quad({px, y + 8}, {px + 4, y + 13}, {px, y + 18}, {px - 4, y + 13});
            }
            const float cursor_x = x + width * float(std::clamp(cursor / duration, 0., 1.));
            draw.set_color({.60f, .77f, .09f, 1.f});
            draw.add_line({cursor_x, y + 1}, {cursor_x, y + height - 1}, 2.f);
            if (is_ruler) {
                const float half = 3.f * bgui::get_global_scale();
                draw.add_triangle({cursor_x - half, y}, {cursor_x + half, y},
                    {cursor_x, y + 2.f * half});
            }
            draw.set_color(previous);
        }

        static double tick_step(double duration, double width) {
            const double raw = 80. * duration / std::max(1., double(width));
            const double decade = std::pow(10., std::floor(std::log10(std::max(raw, 1.e-9))));
            const double fraction = raw / decade;
            return decade * (fraction <= 1. ? 1. : fraction <= 2. ? 2. : fraction <= 5. ? 5. : 10.);
        }
    };

    bool attached() const {
        if (!m_dock) return false;
        for (const auto& [layer, elements] : m_dock->get_elements())
            for (const auto& element : elements)
                if (element.get() == m_window) return true;
        return false;
    }

    static std::filesystem::path normalized_root(const std::filesystem::path& path) {
        if (path.empty()) return {};
        std::error_code error;
        auto result = std::filesystem::weakly_canonical(path, error);
        return error ? path.lexically_normal() : result;
    }

    static std::string number_text(double value) {
        std::ostringstream stream;
        stream << std::setprecision(15) << value;
        return stream.str();
    }

    std::string entity_label(std::uint32_t id) const {
        const auto name = m_context->entity_names.find(id);
        return name == m_context->entity_names.end()
            ? "Entity " + std::to_string(id)
            : name->second + " · Entity " + std::to_string(id);
    }

    static bool number(const std::string& text, double& value) {
        const auto parsed = std::from_chars(text.data(), text.data() + text.size(), value);
        return parsed.ec == std::errc{} && parsed.ptr == text.data() + text.size() && std::isfinite(value);
    }

    static bgui::panel_content row(bgui::panel_content body) {
        auto result = body.row();
        result.native().style.layout.limit_min = bgui::vec2i{480, 0};
        result.native().style.layout.require_height(bgui::mode::pixel, 28.f);
        result.native().style.layout.padding = bgui::vec4i{0};
        result.native().style.layout.margin = bgui::vec4i{0, 1, 0, 2};
        return result;
    }

    void status(const std::string& message) {
        if (m_status) m_status->set_buffer(message);
    }

    cutscene_asset current() const {
        return m_asset ? *m_asset : cutscene_asset{};
    }

    bool commit(cutscene_asset next) {
        if (!m_asset || m_context->is_playing) return false;
        try { (void)next.encode(); }
        catch (const std::exception& error) { status(error.what()); return false; }
        const auto asset = m_asset;
        const auto before = *asset;
        asset->assign_definition(next);
        m_context->record_action(
            [asset, before] { asset->assign_definition(before); },
            [asset, next] { asset->assign_definition(next); },
            editor_event::scene);
        m_dirty = true;
        return true;
    }

    std::optional<cutscene_object_track> object_track(const cutscene_asset& asset, std::uint32_t id) const {
        const auto found = std::find_if(asset.object_tracks.begin(), asset.object_tracks.end(),
            [id](const auto& track) { return track.entity == id; });
        if (found == asset.object_tracks.end()) return {};
        return *found;
    }

    void capture_state() {
        if (m_snapshot_captured) return;
        m_initial_state.clear();
        m_playback_targets.clear();
        if (!m_asset || !m_context->registry) {
            m_snapshot_captured = true;
            return;
        }
        m_playback_targets.resize(m_asset->property_tracks.size());
        for (std::size_t index = 0; index < m_asset->property_tracks.size(); ++index) {
            const auto& track = m_asset->property_tracks[index];
            if (!m_context->registry->is_alive(track.entity)) continue;
            const auto target = commons::animation_target(*m_context->registry, track.entity, track.component);
            if (!target) continue;
            m_playback_targets[index] = target;
            const auto value = commons::read_animation_property(*target, track.property);
            if (value) m_initial_state.push_back({track.entity, track.component, track.property, target, *value});
        }
        m_snapshot_captured = true;
    }

    void restore_state() {
        for (const auto& saved : m_initial_state) {
            if (!m_context->registry->is_alive(saved.entity)) continue;
            const auto target = commons::animation_target(*m_context->registry, saved.entity, saved.component);
            if (!target || target != saved.target.lock()) continue;
            commons::write_animation_property(*target, saved.property, saved.value);
        }
        m_initial_state.clear();
        m_playback_targets.clear();
        m_snapshot_captured = false;
    }

    void apply_time(double time) {
        if (!m_asset || !m_context->registry) return;
        for (std::size_t index = 0; index < m_asset->property_tracks.size(); ++index) {
            const auto& track = m_asset->property_tracks[index];
            const auto range = object_track(*m_asset, track.entity);
            if (!range || time < range->start || time > range->start + range->duration) continue;
            if (!m_context->registry->is_alive(track.entity)) continue;
            const auto target = commons::animation_target(*m_context->registry, track.entity, track.component);
            if (!target) continue;
            if (m_snapshot_captured && (index >= m_playback_targets.size() ||
                target != m_playback_targets[index].lock())) continue;
            if (const auto value = track.sample(time))
                commons::write_animation_property(*target, track.property, *value);
        }
    }

    void create_asset(const std::string& reference) {
        try {
            if (m_asset && m_asset->dirty())
                throw std::runtime_error("Salve a cutscene atual antes de criar outra.");
            if (m_context->project_root.empty()) throw std::runtime_error("Abra um projeto antes de criar cutscenes.");
            const auto path = cutscene_asset_path(m_context->project_root, reference);
            if (std::filesystem::exists(path)) throw std::runtime_error("Já existe uma cutscene com esse nome.");
            if (m_snapshot_captured) stop_playback();
            auto asset = std::make_shared<cutscene_asset>();
            asset->source_path = path;
            std::string error;
            if (!save_cutscene_asset(*asset, error)) throw std::runtime_error(error);
            m_asset = std::move(asset);
            m_collapsed_entities.clear();
            m_asset_root = normalized_root(m_context->project_root);
            m_reference = std::filesystem::relative(path, m_context->project_root).generic_string();
            m_cursor = 0.;
            m_dirty = true;
        } catch (const std::exception& error) { status(error.what()); }
    }

    void open_asset(const std::string& reference) {
        try {
            if (m_asset && m_asset->dirty())
                throw std::runtime_error("Salve a cutscene atual antes de abrir outra.");
            if (m_context->project_root.empty()) throw std::runtime_error("Abra um projeto antes de abrir cutscenes.");
            const auto path = cutscene_asset_path(m_context->project_root, reference);
            auto asset = load_cutscene_asset(path);
            if (m_snapshot_captured) stop_playback();
            m_asset = std::move(asset);
            m_collapsed_entities.clear();
            m_asset_root = normalized_root(m_context->project_root);
            m_reference = std::filesystem::relative(path, m_context->project_root).generic_string();
            m_cursor = 0.;
            m_dirty = true;
        } catch (const std::exception& error) { status(error.what()); }
    }

    void save_asset() {
        if (!m_asset) return status("Crie ou abra uma cutscene primeiro.");
        std::string error;
        if (save_cutscene_asset(*m_asset, error)) status("Cutscene salva.");
        else status(error);
    }

    bool add_property_track(std::uint32_t id, commons::component::mask mask,
        const std::string& property, bool stepped) {
        if (!m_asset || !m_context->registry->is_alive(id)) return false;
        const auto target = commons::animation_target(*m_context->registry, id, mask);
        if (!target || !commons::read_animation_property(*target, property)) return false;
        auto next = current();
        if (std::find_if(next.property_tracks.begin(), next.property_tracks.end(), [&](const auto& track) {
            return track.entity == id && track.component == mask && track.property == property;
        }) != next.property_tracks.end()) return false;
        next.property_tracks.push_back({id, mask, property, stepped, {}});
        if (!object_track(next, id)) next.object_tracks.push_back({id, 0., next.duration});
        return commit(std::move(next));
    }

    void edit_object_track(std::uint32_t id, double start, double duration) {
        auto next = current();
        const auto found = std::find_if(next.object_tracks.begin(), next.object_tracks.end(),
            [id](const auto& track) { return track.entity == id; });
        if (found == next.object_tracks.end()) return;
        const double delta = start - found->start;
        const double end = start + duration;
        for (const auto& track : next.property_tracks) {
            if (track.entity != id) continue;
            for (const auto& key : track.keys) {
                const double moved = key.time + delta;
                if (moved < start || moved > end)
                    return status("A faixa não pode ser redimensionada além de seus keyframes.");
            }
        }
        if (delta != 0.) for (auto& track : next.property_tracks) {
            if (track.entity != id) continue;
            for (auto& key : track.keys) key.time += delta;
        }
        found->start = start;
        found->duration = duration;
        commit(std::move(next));
    }

    void move_key(std::size_t track_index, std::size_t key_index, double time) {
        auto next = current();
        if (track_index >= next.property_tracks.size() ||
            key_index >= next.property_tracks[track_index].keys.size()) return;
        const auto range = object_track(next, next.property_tracks[track_index].entity);
        if (!range || time < range->start || time > range->start + range->duration)
            return status("O keyframe está fora da faixa do objeto.");
        auto& keys = next.property_tracks[track_index].keys;
        if (std::any_of(keys.begin(), keys.end(), [&](const auto& key) {
            return key.time == time && key.time != keys[key_index].time;
        })) return status("Já existe uma chave neste tempo.");
        const double value = keys[key_index].value;
        keys.erase(keys.begin() + static_cast<std::ptrdiff_t>(key_index));
        next.property_tracks[track_index].insert({time, value});
        commit(std::move(next));
    }

    void add_key(std::size_t index) {
        if (!m_asset || index >= m_asset->property_tracks.size()) return;
        auto next = current();
        auto& track = next.property_tracks[index];
        const auto range = object_track(next, track.entity);
        if (!range || m_cursor < range->start || m_cursor > range->start + range->duration)
            return status("O cursor está fora da faixa do objeto.");
        double value{};
        const auto sampled = track.sample(m_cursor);
        if (sampled) value = *sampled;
        else if (m_context->registry->is_alive(track.entity)) {
            const auto component = commons::animation_target(*m_context->registry, track.entity, track.component);
            if (!component) return status("O componente da trilha não está mais disponível.");
            const auto live = commons::read_animation_property(*component, track.property);
            if (!live) return status("A propriedade da trilha não está mais disponível.");
            value = *live;
        }
        track.insert({m_cursor, value});
        commit(std::move(next));
    }

    void seek(double value) {
        if (!m_asset) return;
        m_cursor = std::clamp(value, 0., m_asset->duration);
        if (m_playing) m_last_tick = m_now();
        apply_time(m_cursor);
        sync_timeline_position();
    }

    static constexpr int track_header_width = 166;
    int m_viewport_width{800};
    std::unordered_set<std::uint32_t> m_collapsed_entities;

    double timeline_width() const {
        return std::clamp(m_viewport_width * m_timeline_zoom, 1., 120000.);
    }

    void set_timeline_zoom(double value) {
        m_timeline_zoom = std::clamp(value, .25, 8.);
        if (!m_timeline_canvas) return;
        m_timeline_canvas->style.layout.require_width(bgui::mode::pixel, float(track_header_width + timeline_width()));
        m_timeline_canvas->mark_style_dirty();
        rebuild_time_ruler();
    }

    static void add_track_header(bgui::linear& row, const std::string& name,
        std::function<void()> toggle = {}) {
        auto& cell = row.add<bgui::linear>(bgui::orientation::horizontal);
        cell.style.layout.require_width(bgui::mode::pixel, track_header_width);
        cell.style.layout.require_height(bgui::mode::match_parent);
        cell.style.layout.limit_min = bgui::vec2i{0};
        cell.style.layout.padding = bgui::vec4i{5, 0, 3, 0};
        cell.style.visual.visible = true;
        cell.style.visual.background.normal = bgui::color{.15f, .15f, .155f, 1.f};
        if (toggle) {
            auto& button = cell.add<bgui::button>(name, .23f, std::move(toggle));
            button.style.layout.require_mode(bgui::mode::match_parent, bgui::mode::match_parent);
            button.style.layout.align = {bgui::alignment::start, bgui::alignment::center};
            button.get_label().set_wrap(false);
            button.set_tooltip(name);
        } else {
            auto& header = cell.add<bgui::text>(name, .23f);
            header.set_wrap(false);
            header.set_tooltip(name);
            header.style.layout.require_mode(bgui::mode::match_parent, bgui::mode::match_parent);
        }
    }

    lane& add_timeline_row(const std::string& name, float height, std::function<void()> toggle = {}) {
        auto& row = m_timeline_canvas->add<bgui::linear>(bgui::orientation::horizontal);
        row.style.layout.require_width(bgui::mode::match_parent);
        row.style.layout.require_height(bgui::mode::pixel, height);
        row.style.layout.limit_min = bgui::vec2i{0};
        row.style.layout.padding = bgui::vec4i{0};
        add_track_header(row, name, std::move(toggle));
        auto& plot = row.add<lane>();
        plot.style.layout.require_mode(bgui::mode::stretch, bgui::mode::match_parent);
        plot.duration = m_asset->duration;
        plot.cursor = m_cursor;
        plot.seek = [this](double time) { seek(time); };
        return plot;
    }

    void rebuild_time_ruler() {
        if (!m_asset || !m_time_ruler) return;
        for (auto& [layer, elements] : m_time_ruler->get_elements())
            while (!elements.empty()) m_time_ruler->remove(elements.back().get());
        const double width = timeline_width();
        const double major_step = lane::tick_step(m_asset->duration, width);
        m_time_ruler->style.layout.require_size(float(track_header_width + width), 18.f);
        add_track_header(*m_time_ruler, tr("Tempo (s)"));
        for (double tick = 0.; tick < m_asset->duration; tick += major_step) {
            const auto next = std::min(tick + major_step, m_asset->duration);
            const float tick_width = float((next - tick) / m_asset->duration * width);
            auto& label = m_time_ruler->add<bgui::text>(number_text(tick) + " s", .22f);
            label.style.layout.require_width(bgui::mode::pixel, tick_width);
            label.style.layout.require_height(bgui::mode::pixel, 18.f);
        }
    }

    void sync_timeline_position() {
        if (m_time_input && !m_time_input->is_focused()) m_time_input->set_buffer(number_text(m_cursor));
        if (m_timeline) m_timeline->cursor = m_cursor;
        for (auto* plot : m_lanes) plot->cursor = m_cursor;
    }

    void toggle_playback() {
        if (!m_asset) return;
        if (m_recording) stop_recording();
        if (!m_playing) {
            capture_state();
            if (m_cursor >= m_asset->duration) m_cursor = 0.;
            apply_time(m_cursor);
            sync_timeline_position();
            m_playing = true;
            m_last_tick = m_now();
        } else m_playing = false;
        sync_transport_controls();
    }

    void stop_playback() {
        if (m_recording) stop_recording();
        m_playing = false;
        m_cursor = 0.;
        if (m_asset && m_asset->restore_on_finish) restore_state();
        else {
            m_initial_state.clear();
            m_playback_targets.clear();
            m_snapshot_captured = false;
            apply_time(m_cursor);
        }
        sync_timeline_position();
        sync_transport_controls();
    }

    void sync_transport_controls() {
        if (m_play_button) {
            m_play_button->get_label().set_buffer(tr(m_playing ? "❚❚" : "▶"));
            m_play_button->set_tooltip(tr(m_playing ? "Pausar" : "Reproduzir"));
        }
        if (m_record_button) {
            m_record_button->get_label().set_buffer(tr(m_recording ? "■ Gravando" : "● Gravar"));
            m_record_button->set_tooltip(tr(m_recording
                ? "Parar gravação automática de propriedades" : "Gravar alterações de componentes em todas as entidades"));
            m_record_button->remove_class(m_recording ? "primary" : "danger");
            m_record_button->add_class(m_recording ? "danger" : "primary");
        }
    }

    void advance_playhead() {
        if ((!m_playing && !m_recording) || !m_asset) return;
        const auto now = m_now();
        const double elapsed = std::chrono::duration<double>(now - m_last_tick).count();
        m_last_tick = now;
        if (!std::isfinite(elapsed) || elapsed <= 0.) return;
        const double next = m_cursor + elapsed;
        if (!std::isfinite(next) || next >= m_asset->duration) {
            m_cursor = m_asset->duration;
            if (m_recording) record_changes();
            else apply_time(m_cursor);
            m_playing = false;
            if (m_recording) stop_recording();
            else if (m_asset->restore_on_finish) restore_state();
            else {
                m_initial_state.clear();
                m_playback_targets.clear();
                m_snapshot_captured = false;
            }
            sync_timeline_position();
            sync_transport_controls();
            return;
        }
        m_cursor = next;
        if (m_recording) record_changes();
        else apply_time(m_cursor);
        sync_timeline_position();
    }

    void toggle_recording() {
        if (m_recording) {
            stop_recording();
            return;
        }
        if (!m_asset) return status("Crie ou abra uma cutscene primeiro.");
        if (m_context->is_playing) return status("Pare a execução da cena antes de gravar.");
        if (m_playing) stop_playback();
        if (m_cursor >= m_asset->duration) m_cursor = 0.;
        sync_timeline_position();
        m_recording_start = m_cursor;
        m_recording_before = *m_asset;
        m_recording_initial_values = observe_properties();
        m_recording_baseline = m_recording_initial_values;
        m_recording = true;
        m_last_tick = m_now();
        sync_transport_controls();
        status("Gravando alterações de propriedades de todas as entidades.");
    }

    void stop_recording() {
        if (!m_recording) return;
        m_recording = false;
        if (m_asset && m_recording_before &&
            m_recording_before->encode() != m_asset->encode()) {
            const auto asset = m_asset;
            const auto before = *m_recording_before;
            const auto after = *m_asset;
            m_context->record_action(
                [asset, before] { asset->assign_definition(before); },
                [asset, after] { asset->assign_definition(after); },
                editor_event::scene);
        }
        m_recording_before.reset();
        m_recording_initial_values.clear();
        m_recording_baseline.clear();
        m_dirty = true;
        sync_transport_controls();
    }

    struct observed_property {
        std::uint32_t entity{};
        commons::component::mask component{};
        commons::animation_property property;
        std::weak_ptr<commons::component> target;
        double value{};
    };

    std::vector<observed_property> observe_properties() const {
        std::vector<observed_property> result;
        if (!m_context->registry) return result;
        for (const auto& [id, components] : m_context->registry->entities) {
            if (!m_context->registry->is_alive(id) ||
                (m_context->editor_camera_entity && id == *m_context->editor_camera_entity) ||
                m_context->locked_entities.contains(id)) continue;
            for (const auto& [mask, component] : components) {
                if (!component || mask == commons::component::COMPONENTE_ANIMATION) continue;
                for (auto property : commons::animation_properties(*component))
                    if (const auto value = commons::read_animation_property(*component, property.path);
                        value && std::isfinite(*value))
                        result.push_back({id, mask, std::move(property), component, *value});
            }
        }
        return result;
    }

    void record_changes() {
        if (!m_asset || !m_context->registry || !m_recording) return;
        const auto current_values = observe_properties();
        auto next = *m_asset;
        bool changed = false;
        for (const auto& now : current_values) {
            const auto old = std::find_if(m_recording_baseline.begin(), m_recording_baseline.end(),
                [&](const auto& before) {
                    return before.entity == now.entity && before.component == now.component &&
                        before.target.lock() == now.target.lock() && before.property.path == now.property.path;
                });
            if (old == m_recording_baseline.end() || old->value == now.value) continue;
            auto object = std::find_if(next.object_tracks.begin(), next.object_tracks.end(),
                [&](const auto& track) { return track.entity == now.entity; });
            if (object == next.object_tracks.end()) {
                next.object_tracks.push_back({now.entity, 0., next.duration});
                object = std::prev(next.object_tracks.end());
            }
            if (m_cursor < object->start || m_cursor > object->start + object->duration) continue;
            auto track = std::find_if(next.property_tracks.begin(), next.property_tracks.end(),
                [&](const auto& candidate) {
                    return candidate.entity == now.entity && candidate.component == now.component &&
                        candidate.property == now.property.path;
                });
            if (track == next.property_tracks.end()) {
                next.property_tracks.push_back({now.entity, now.component, now.property.path,
                    now.property.stepped, {}});
                track = std::prev(next.property_tracks.end());
            }
            if (track->keys.empty() && m_recording_start < m_cursor) {
                const auto initial = std::find_if(m_recording_initial_values.begin(),
                    m_recording_initial_values.end(), [&](const auto& value) {
                        return value.entity == now.entity && value.component == now.component &&
                            value.target.lock() == now.target.lock() && value.property.path == now.property.path;
                    });
                if (initial != m_recording_initial_values.end())
                    track->insert({m_recording_start, initial->value});
            }
            track->insert({m_cursor, now.value});
            changed = true;
        }
        m_recording_baseline = current_values;
        if (!changed) return;
        try {
            (void)next.encode();
            m_asset->assign_definition(next);
            m_dirty = true;
        } catch (const std::exception& error) {
            stop_recording();
            status(error.what());
        }
    }

    void rebuild() {
        m_status = nullptr;
        m_time_input = nullptr;
        m_timeline = nullptr;
        m_timeline_canvas = nullptr;
        m_timeline_scroll = nullptr;
        m_time_ruler = nullptr;
        m_play_button = nullptr;
        m_record_button = nullptr;
        m_lanes.clear();
        for (auto& [layer, elements] : m_controls->get_elements())
            while (!elements.empty()) m_controls->remove(elements.back().get());
        auto body = bgui::panel_content(*m_controls);

        auto band = row(body);
        band.native().style.layout.require_height(bgui::mode::pixel, 17.f);
        band.native().style.layout.align = {bgui::alignment::center, bgui::alignment::center};
        band.native().style.visual.visible = true;
        band.native().style.visual.background.normal = bgui::color{.48f, .63f, .035f, 1.f};
        auto& title = band.label(tr("Timeline"), .23f);
        title.style.layout.require_mode(bgui::mode::match_parent, bgui::mode::match_parent);
        title.style.layout.align = {bgui::alignment::center, bgui::alignment::center};
        title.style.visual.text.normal = bgui::color{.055f, .065f, .035f, 1.f};

        auto file_controls = [&] {
            auto file_row = row(body);
            auto& path = file_row.add<bgui::inputbox>(m_reference.empty() ? "assets/cutscenes/intro.bcutscene" : m_reference,
                tr("assets/cutscenes/minha-cutscene.bcutscene"), .32f);
            path.style.layout.require_mode(bgui::mode::stretch, bgui::mode::match_parent);
            file_row.action(tr("Criar cutscene"), [this, input = &path] { create_asset(input->get_buffer()); }, .24f);
            file_row.action(tr("Abrir"), [this, input = &path] { open_asset(input->get_buffer()); }, .24f);
            file_row.action(tr("Salvar"), [this] { save_asset(); }, .24f);
            m_status = &body.label("", .25f);
            m_status->style.layout.require_mode(bgui::mode::match_parent, bgui::mode::wrap_content);
        };
        if (!m_asset) {
            file_controls();
            body.label(tr("Crie ou abra um .bcutscene para montar uma timeline de propriedades e áudio."), .25f);
            return;
        }
        m_cursor = std::clamp(m_cursor, 0., m_asset->duration);
        auto transport = row(body);
        transport.native().style.layout.require_height(bgui::mode::pixel, 28.f);
        transport.action("+", [this] { set_timeline_zoom(m_timeline_zoom * 1.5); }, .22f)
            .set_tooltip(tr("Aumentar zoom da timeline"));
        transport.action("−", [this] { set_timeline_zoom(m_timeline_zoom / 1.5); }, .22f)
            .set_tooltip(tr("Diminuir zoom da timeline"));
        transport.action(tr("Ajustar"), [this] {
            set_timeline_zoom(1.);
        }, .22f).set_tooltip(tr("Enquadrar toda a duração"));
        auto& spacer = transport.add<bgui::element>();
        spacer.style.layout.require_width(bgui::mode::stretch);
        spacer.receives_input(false);
        transport.action("|◀", [this] { stop_playback(); }, .22f)
            .set_tooltip(tr("Ir ao início"));
        m_play_button = &transport.action(m_playing ? "❚❚" : "▶",
            [this] { toggle_playback(); }, .22f);
        m_play_button->add_class("primary");
        m_play_button->set_tooltip(tr(m_playing ? "Pausar" : "Reproduzir"));
        m_record_button = &transport.action(tr(m_recording ? "■ Gravando" : "● Gravar"),
            [this] { toggle_recording(); }, .22f);
        m_record_button->add_class(m_recording ? "danger" : "primary");
        m_record_button->set_tooltip(tr("Gravar alterações de componentes em todas as entidades"));
        auto& cursor_field = transport.property(tr("Cursor (s)"), number_text(m_cursor), [this](const std::string& text) {
            double value;
            if (!number(text, value) || value < 0 || value > current().duration) return status("Tempo fora da duração.");
            seek(value);
        }, .24f);
        cursor_field.style.layout.require_width(bgui::mode::pixel, 134.f);
        m_time_input = &cursor_field.get_inputbox();
        auto& trailing_space = transport.add<bgui::element>();
        trailing_space.style.layout.require_width(bgui::mode::stretch);
        trailing_space.receives_input(false);

        m_timeline_scroll = &body.add<bgui::linear>(bgui::orientation::vertical);
        m_timeline_scroll->add_class("cutscene-timeline-scroll");
        m_timeline_scroll->style.layout.require_mode(bgui::mode::match_parent, bgui::mode::pixel);
        m_timeline_scroll->style.layout.require_height(bgui::mode::pixel, 170.f);
        m_timeline_scroll->style.layout.limit_min = bgui::vec2i{0, 80};
        m_timeline_scroll->style.layout.padding = bgui::vec4i{0, 0, 10, 10};
        m_timeline_scroll->style.visual.visible = true;
        m_timeline_scroll->style.visual.background.normal = bgui::color{.035f, .035f, .04f, 1.f};
        m_timeline_scroll->set_scrollable(true);
        m_timeline_canvas = &m_timeline_scroll->add<bgui::linear>(bgui::orientation::vertical);
        m_timeline_canvas->add_class("cutscene-timeline-canvas");
        m_timeline_canvas->style.layout.require_mode(bgui::mode::pixel, bgui::mode::wrap_content);
        m_timeline_canvas->style.layout.padding = bgui::vec4i{0};
        set_timeline_zoom(m_timeline_zoom);

        m_time_ruler = &m_timeline_canvas->add<bgui::linear>(bgui::orientation::horizontal);
        m_time_ruler->add_class("cutscene-time-ruler");
        m_time_ruler->style.layout.padding = bgui::vec4i{0};
        m_time_ruler->style.layout.require_mode(bgui::mode::pixel, bgui::mode::pixel);
        rebuild_time_ruler();
        auto& ruler = add_timeline_row("", 10.f);
        m_timeline = &ruler;
        ruler.add_class("cutscene-ruler");
        ruler.is_ruler = true;

        std::unordered_map<std::uint32_t, std::vector<std::size_t>> properties_by_entity;
        for (std::size_t index = 0; index < m_asset->property_tracks.size(); ++index)
            properties_by_entity[m_asset->property_tracks[index].entity].push_back(index);
        for (const auto& object : m_asset->object_tracks) {
            const auto children = properties_by_entity.find(object.entity);
            const bool has_children = children != properties_by_entity.end();
            const bool collapsed = m_collapsed_entities.contains(object.entity);
            std::function<void()> toggle;
            if (has_children) toggle = [this, id = object.entity] {
                if (!m_collapsed_entities.erase(id)) m_collapsed_entities.insert(id);
                m_dirty = true;
            };
            const auto prefix = has_children ? (collapsed ? "▸ " : "▾ ") : "";
            auto& plot = add_timeline_row(prefix + entity_label(object.entity), 24.f, std::move(toggle));
            plot.clip = std::array<double, 2>{object.start, object.duration};
            plot.edit_clip = [this, id = object.entity](double start, double length) {
                edit_object_track(id, start, length);
            };
            m_lanes.push_back(&plot);
            if (!has_children || collapsed) continue;
            for (const auto index : children->second) {
                const auto& track = m_asset->property_tracks[index];
                const auto component_name = commons::component::mapa_nomes_componentes.find(track.component);
                const auto title = component_name == commons::component::mapa_nomes_componentes.end()
                    ? std::to_string(static_cast<unsigned>(track.component)) : component_name->second;
                auto& plot = add_timeline_row("    " + title + " / " + track.property, 22.f);
                for (const auto& key : track.keys) plot.keys.push_back(key.time);
                plot.move_key = [this, index](std::size_t key_index, double time) {
                    move_key(index, key_index, time);
                };
                m_lanes.push_back(&plot);
            }
        }
        for (std::size_t index = 0; index < m_asset->audio_tracks.size(); ++index) {
            const auto& track = m_asset->audio_tracks[index];
            auto& plot = add_timeline_row(tr("Áudio") + " · " + track.clip, 24.f);
            plot.set_tooltip(track.clip + (track.entity ? " · " + entity_label(track.entity) : ""));
            plot.audio = std::array<double, 4>{track.start, track.duration, track.fade_in, track.fade_out};
            m_lanes.push_back(&plot);
        }
        if (m_asset->object_tracks.empty() && m_asset->property_tracks.empty() && m_asset->audio_tracks.empty()) {
            auto& empty = m_timeline_canvas->add<bgui::text>(tr("Adicione uma faixa para começar a montar a sequência."), .24f);
            empty.style.layout.require_height(bgui::mode::pixel, 38.f);
            empty.style.layout.padding = bgui::vec4i{8, 0, 0, 0};
        }
        file_controls();
        auto settings = row(body);
        settings.property(tr("Duração (s)"), number_text(m_asset->duration), [this](const std::string& text) {
            double value;
            if (!number(text, value) || value <= 0 || value > 86400) return status("Duração inválida.");
            auto next = current();
            next.duration = value;
            if (!commit(std::move(next))) status("A duração não pode terminar antes de uma chave ou faixa.");
        }, .24f).style.layout.require_width(bgui::mode::pixel, 180.f);
        settings.action(tr("Restaurar estado ao terminar") +
            (m_asset->restore_on_finish ? " ✓" : " —"), [this] {
            auto next = current();
            next.restore_on_finish = !next.restore_on_finish;
            commit(std::move(next));
        }, .24f).set_tooltip(tr(m_asset->restore_on_finish ? "Ativado" : "Desativado"));

        if (m_selected && !m_context->is_playing) {
            const auto name = m_context->entity_names.find(*m_selected);
            body.label(tr("Adicionar propriedade da entidade selecionada") + ": " +
                (name == m_context->entity_names.end() ? std::to_string(*m_selected) : name->second), .24f);
            const auto entity = m_context->registry->entities.find(*m_selected);
            if (entity != m_context->registry->entities.end()) {
                for (const auto& [mask, component] : entity->second) {
                    if (!component || mask == commons::component::COMPONENTE_ANIMATION) continue;
                    const auto component_name = commons::component::mapa_nomes_componentes.find(mask);
                    const auto title = component_name == commons::component::mapa_nomes_componentes.end()
                        ? std::to_string(static_cast<unsigned>(mask)) : component_name->second;
                    for (const auto& property : commons::animation_properties(*component)) {
                        auto property_row = row(body);
                        property_row.label(title + " / " + property.path, .24f)
                            .style.layout.require_width(bgui::mode::stretch);
                        property_row.action(tr("Adicionar trilha"), [this, id = *m_selected, mask, property] {
                            if (!add_property_track(id, mask, property.path, property.stepped))
                                status("A propriedade já está na cutscene ou não pode ser lida.");
                        }, .24f);
                    }
                }
            }
            if (const auto sound = m_context->registry->get<commons::sound_player>(*m_selected);
                sound && !sound->clip.empty()) {
                auto audio_row = row(body);
                audio_row.label(tr("Áudio selecionado") + ": " + sound->clip, .24f)
                    .style.layout.require_width(bgui::mode::stretch);
                audio_row.action(tr("Adicionar faixa de áudio"), [this, sound] {
                    auto next = current();
                    const double remaining = next.duration - m_cursor;
                    if (remaining <= 0) return status("Não há duração restante para adicionar áudio.");
                    const double duration = std::min(2., remaining);
                    const double fade = std::min(.2, duration * .25);
                    next.audio_tracks.push_back({sound->clip, m_cursor, duration, fade, fade,
                        std::clamp(double(sound->volume), 0., 1.), m_selected.value_or(0)});
                    if (!commit(std::move(next))) status("A faixa de áudio excede a duração da cutscene.");
                }, .24f);
            }
        }

        body.label(tr("Trilhas de propriedades"), .25f);
        if (m_asset->property_tracks.empty()) body.label(tr("Selecione uma entidade e adicione propriedades animáveis."), .24f);
        for (std::size_t index = 0; index < m_asset->property_tracks.size(); ++index) {
            const auto track = m_asset->property_tracks[index];
            const auto component_name = commons::component::mapa_nomes_componentes.find(track.component);
            const auto title = component_name == commons::component::mapa_nomes_componentes.end()
                ? std::to_string(static_cast<unsigned>(track.component)) : component_name->second;
            auto heading = row(body);
            heading.label(entity_label(track.entity) + " / " + title + " / " + track.property, .24f)
                .style.layout.require_width(bgui::mode::stretch);
            heading.action(tr("Excluir trilha"), [this, index] {
                auto next = current();
                if (index >= next.property_tracks.size()) return;
                next.property_tracks.erase(next.property_tracks.begin() + static_cast<std::ptrdiff_t>(index));
                commit(std::move(next));
            }, .24f);
            for (std::size_t key_index = 0; key_index < track.keys.size(); ++key_index) {
                const auto key = track.keys[key_index];
                auto key_row = row(body);
                key_row.property(tr("Tempo (s)"), number_text(key.time), [this, index, key_index](const std::string& text) {
                    double time;
                    if (!number(text, time)) return status("Tempo inválido.");
                    auto next = current();
                    if (index >= next.property_tracks.size() || key_index >= next.property_tracks[index].keys.size()) return;
                    const auto range = object_track(next, next.property_tracks[index].entity);
                    if (!range || time < range->start || time > range->start + range->duration)
                        return status("Tempo fora da faixa do objeto.");
                    const auto& keys = next.property_tracks[index].keys;
                    if (std::any_of(keys.begin(), keys.end(), [&](const auto& other) {
                        return other.time == time && other.time != keys[key_index].time;
                    })) return status("Já existe uma chave neste tempo.");
                    const double value = next.property_tracks[index].keys[key_index].value;
                    next.property_tracks[index].keys.erase(next.property_tracks[index].keys.begin() + static_cast<std::ptrdiff_t>(key_index));
                    next.property_tracks[index].insert({time, value});
                    commit(std::move(next));
                }, .24f).style.layout.require_width(bgui::mode::stretch);
                key_row.property(tr("Valor"), number_text(key.value), [this, index, key_index](const std::string& text) {
                    double value;
                    if (!number(text, value)) return status("Valor inválido.");
                    auto next = current();
                    if (index >= next.property_tracks.size() || key_index >= next.property_tracks[index].keys.size()) return;
                    const auto& track = next.property_tracks[index];
                    if (m_context->registry->is_alive(track.entity)) {
                        const auto component = commons::animation_target(*m_context->registry, track.entity, track.component);
                        if (component) for (const auto& property : commons::animation_properties(*component))
                            if (property.path == track.property) {
                                if (value < property.minimum || value > property.maximum)
                                    return status("Valor fora dos limites da propriedade.");
                                if (property.stepped) value = std::round(value);
                            }
                    }
                    const auto time = next.property_tracks[index].keys[key_index].time;
                    next.property_tracks[index].keys[key_index].value = value;
                    if (!commit(std::move(next))) status("Valor incompatível com o componente.");
                }, .24f).style.layout.require_width(bgui::mode::stretch);
                key_row.action(tr("Ir"), [this, time = key.time] { seek(time); }, .24f);
                key_row.action(tr("Excluir"), [this, index, key_index] {
                    auto next = current();
                    if (index >= next.property_tracks.size() || key_index >= next.property_tracks[index].keys.size()) return;
                    auto& keys = next.property_tracks[index].keys;
                    keys.erase(keys.begin() + static_cast<std::ptrdiff_t>(key_index));
                    if (keys.empty()) next.property_tracks.erase(next.property_tracks.begin() + static_cast<std::ptrdiff_t>(index));
                    commit(std::move(next));
                }, .24f);
            }
            auto add_row = row(body);
            add_row.label(std::to_string(track.keys.size()) + tr(" chaves"), .24f)
                .style.layout.require_width(bgui::mode::stretch);
            add_row.action(tr("Adicionar chave no cursor"), [this, index] { add_key(index); }, .24f);
        }

        body.label(tr("Faixas de áudio · início, duração e fades em segundos"), .25f);
        if (m_asset->audio_tracks.empty()) body.label(tr("Selecione uma entidade com Sound Player para adicionar áudio."), .24f);
        for (std::size_t index = 0; index < m_asset->audio_tracks.size(); ++index) {
            const auto track = m_asset->audio_tracks[index];
            auto audio_heading = row(body);
            audio_heading.label(track.clip, .24f).style.layout.require_width(bgui::mode::stretch);
            audio_heading.action(tr("Excluir áudio"), [this, index] {
                auto next = current();
                if (index < next.audio_tracks.size()) next.audio_tracks.erase(next.audio_tracks.begin() + static_cast<std::ptrdiff_t>(index));
                commit(std::move(next));
            }, .24f);
            auto edit = [this, index](int field, const std::string& text) {
                double value;
                if (!number(text, value)) return status("Valor de áudio inválido.");
                auto next = current();
                if (index >= next.audio_tracks.size()) return;
                auto& item = next.audio_tracks[index];
                if (field == 0) item.start = value;
                else if (field == 1) item.duration = value;
                else if (field == 2) item.fade_in = value;
                else if (field == 3) item.fade_out = value;
                else item.volume = value;
                if (!commit(std::move(next))) status("Início, duração, volume ou fades inválidos.");
            };
            auto audio_values = row(body);
            audio_values.property(tr("Início"), number_text(track.start), [edit](const std::string& text) { edit(0, text); }, .24f);
            audio_values.property(tr("Duração"), number_text(track.duration), [edit](const std::string& text) { edit(1, text); }, .24f);
            audio_values.property(tr("Fade in"), number_text(track.fade_in), [edit](const std::string& text) { edit(2, text); }, .24f);
            audio_values.property(tr("Fade out"), number_text(track.fade_out), [edit](const std::string& text) { edit(3, text); }, .24f);
            audio_values.property(tr("Volume"), number_text(track.volume), [edit](const std::string& text) { edit(4, text); }, .24f);
        }
        status(m_asset->dirty() ? tr("Cutscene modificada · salve para gravar o arquivo.") : tr("Cutscene salva."));
    }

    std::shared_ptr<editor_context> m_context;
    bgui::dock* m_dock{};
    bgui::window* m_window{};
    bgui::linear* m_controls{};
    bgui::linear* m_timeline_scroll{};
    bgui::linear* m_timeline_canvas{};
    bgui::linear* m_time_ruler{};
    bgui::text* m_status{};
    bgui::inputbox* m_time_input{};
    bgui::button* m_play_button{};
    bgui::button* m_record_button{};
    std::shared_ptr<cutscene_asset> m_asset;
    std::filesystem::path m_asset_root;
    std::string m_reference;
    std::optional<std::uint32_t> m_selected;
    std::function<clock::time_point()> m_now;
    clock::time_point m_last_tick{};
    std::vector<lane*> m_lanes;
    struct saved_value {
        std::uint32_t entity{};
        commons::component::mask component{};
        std::string property;
        std::weak_ptr<commons::component> target;
        double value{};
    };
    std::vector<saved_value> m_initial_state;
    std::vector<std::weak_ptr<commons::component>> m_playback_targets;
    std::optional<cutscene_asset> m_recording_before;
    std::vector<observed_property> m_recording_initial_values, m_recording_baseline;
    lane* m_timeline{};
    double m_cursor{}, m_timeline_zoom{1.}, m_recording_start{};
    std::size_t m_revision{};
    bool m_dirty{true}, m_playing{}, m_recording{};
    bool m_snapshot_captured{};
};

}
