#pragma once
#include "editor_context.hpp"
#include "components/sound_player.hpp"
#include <bgui.hpp>
#include <optional>

namespace Bubble {
class stereo_pan_editor final : public bgui::element {
public:
    stereo_pan_editor(std::shared_ptr<editor::ui::editor_context> context,
        std::shared_ptr<commons::sound_player> player)
        : m_context(context), m_player(player) {
        type = "stereo-pan-editor";
        style.layout.require_mode(bgui::mode::match_parent, bgui::mode::pixel);
        style.layout.require_height(bgui::mode::pixel, 150);
        style.layout.limit_min = bgui::vec2i{0,0};
        receives_input(true);
    }
    float preview_pan{};
    stereo_gains preview() const {
        const auto player = m_player.lock();
        if (m_drag) return sample_stereo_pan(m_draft, preview_pan);
        if (player) return sample_stereo_pan(player->pan_curve, preview_pan);
        return {};
    }
    std::function<void(stereo_gains)> on_preview;
    void on_update() override {
        bgui::element::on_update();
        const auto gains = preview();
        if (on_preview && (!m_last_preview || *m_last_preview != gains)) {
            m_last_preview = gains;
            on_preview(gains);
        }
    }
    void reset() { commit(default_stereo_pan_curve()); }
    void on_clicked() override {
        bgui::element::on_clicked();
        const auto player = live();
        if (!player) return;
        m_drag.reset();
        m_draft = player->pan_curve;
        m_before = m_draft;
        const auto mouse = bgui::get_mouse_position();
        float nearest = 12*bgui::get_global_scale();
        for (std::size_t i=0; i<m_draft.size(); ++i) {
            for (unsigned channel=0; channel<2; ++channel) {
                const auto p = handle_point(m_draft[i].pan, channel ? m_draft[i].right : m_draft[i].left, channel);
                const float d = std::hypot(float(mouse.x)-p.x, float(mouse.y)-p.y);
                if (d < nearest) { nearest = d; m_drag = i; m_channel = channel; }
            }
        }
        if (!m_drag) update_preview();
    }
    void set_drag(const bgui::vec2i&) override {
        auto player = live();
        if (!player || processed_width() <= 16 || processed_height() <= 16) return;
        if (!m_drag) { update_preview(); return; }
        auto next = m_draft;
        const auto i = *m_drag;
        auto& p = next[i];
        const auto mouse = bgui::get_mouse_position();
        const auto minimum = i ? next[i-1].pan+.001f : -1.f;
        const auto maximum = i+1<next.size() ? next[i+1].pan-.001f : 1.f;
        if (minimum <= maximum && i && i+1<next.size()) p.pan = std::clamp(2.f*(mouse.x-(m_channel ? 3.f : -3.f)*bgui::get_global_scale()-processed_x()-8)/(processed_width()-16)-1, minimum, maximum);
        const float gain = std::clamp(1.f-float(mouse.y-processed_y()-8)/(processed_height()-16), 0.f, 1.f);
        (m_channel ? p.right : p.left) = gain;
        if (player->mirror_pan) {
            const auto opposite = next.size()-1-i;
            if (opposite == i) { p.pan = 0; p.left = p.right = gain; }
            else next[opposite] = {-p.pan, p.right, p.left};
        }
        preview_pan = p.pan;
        if (valid_stereo_pan_curve(next)) m_draft = std::move(next);
    }
    void on_released() override {
        bgui::element::on_released();
        if (m_drag) {
            const auto player = live();
            if (player && player->pan_curve == m_before) commit(m_draft);
        }
        m_drag.reset();
    }
    bool supports_render_cache() const override { return false; }
    void get_requires(bgui::draw_data* data) override {
        bgui::element::get_requires(data);
        auto player = live();
        if (!player || processed_width() <= 16 || processed_height() <= 16) return;
        auto& draw = data->m_draw_list;
        const auto color = draw.get_color();
        const auto& curve = m_drag ? m_draft : player->pan_curve;
        draw.set_color({.08f,.08f,.08f,1});
        draw.add_quad({float(processed_x()),float(processed_y())},
            {float(processed_x()+processed_width()),float(processed_y())},
            {float(processed_x()+processed_width()),float(processed_y()+processed_height())},
            {float(processed_x()),float(processed_y()+processed_height())});
        draw.set_color({.3f,.3f,.3f,1});
        for (float pan : {-1.f,0.f,1.f}) draw.add_line(point(pan,0),point(pan,1));
        for (unsigned channel=0; channel<2; ++channel) {
            draw.set_color(channel ? bgui::vec4{1,.6f,.25f,1} : bgui::vec4{.25f,.7f,1,1});
            auto previous = sample_stereo_pan(curve,-1);
            for (unsigned step=1; step<=128; ++step) {
                const float pan = -1+2.f*step/128;
                const auto gain = sample_stereo_pan(curve,pan);
                draw.add_line(point(pan-2.f/128,channel ? previous.right : previous.left),
                    point(pan,channel ? gain.right : gain.left), 2);
                previous = gain;
            }
            for (const auto& p : curve) {
                const auto xy = handle_point(p.pan,channel ? p.right : p.left,channel);
                const float size = 4*bgui::get_global_scale();
                draw.add_quad({xy.x-size,xy.y-size},{xy.x+size,xy.y-size},
                    {xy.x+size,xy.y+size},{xy.x-size,xy.y+size});
            }
        }
        draw.set_color({.9f,.9f,.9f,1});
        draw.add_line(point(preview_pan,0),point(preview_pan,1));
        draw.set_color(color);
    }
private:
    std::weak_ptr<editor::ui::editor_context> m_context;
    std::weak_ptr<commons::sound_player> m_player;
    stereo_pan_curve m_draft, m_before;
    std::optional<std::size_t> m_drag;
    unsigned m_channel{};
    std::optional<stereo_gains> m_last_preview;
    std::shared_ptr<commons::sound_player> live() const {
        const auto context = m_context.lock();
        const auto player = m_player.lock();
        return context && player && context->registry->get<commons::sound_player>(player->my_object) == player ? player : nullptr;
    }
    bgui::vec2 point(float pan, float gain) const {
        return {processed_x()+8+(pan+1)*.5f*(processed_width()-16),
            processed_y()+8+(1-gain)*(processed_height()-16)};
    }
    bgui::vec2 handle_point(float pan, float gain, unsigned channel) const {
        auto p = point(pan,gain);
        p.x += (channel ? 3.f : -3.f)*bgui::get_global_scale();
        return p;
    }
    void update_preview() {
        if (processed_width() > 16) preview_pan = std::clamp(
            2.f*(bgui::get_mouse_position().x-processed_x()-8)/(processed_width()-16)-1, -1.f, 1.f);
    }
    void commit(const stereo_pan_curve& next) {
        const auto context = m_context.lock();
        const auto player = live();
        if (!context || !player || !valid_stereo_pan_curve(next) || player->pan_curve == next) return;
        const auto previous = player->pan_curve;
        const auto apply = [weak_context=m_context, weak_player=m_player](const stereo_pan_curve& curve) {
            const auto ctx = weak_context.lock();
            const auto owner = weak_player.lock();
            if (ctx && owner && ctx->registry->get<commons::sound_player>(owner->my_object) == owner) owner->pan_curve = curve;
        };
        apply(next);
        context->record_action([apply,previous] { apply(previous); }, [apply,next] { apply(next); });
    }
};
}
