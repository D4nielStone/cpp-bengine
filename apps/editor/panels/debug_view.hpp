#pragma once
#include "../core/localization.hpp"

#include "panel.hpp"
#include "debugging/script_log.hpp"
#include <elem/button.hpp>
#include <elem/text.hpp>
#include <lay/linear.hpp>
#include <elem/window.hpp>
#include <functional>
#include <limits>

namespace editor::ui {

class debug_view_layout final : public bgui::linear {
public:
    debug_view_layout()
        : bgui::linear(bgui::orientation::vertical) {}

    std::function<void()> before_update;

    void on_update() override {
        if (before_update)
            before_update();
        bgui::linear::on_update();
    }
};

class debug_view final : public panel {
public:
    void build(bgui::dock& dock) override {
        auto& window = dock.add_window(tr("Debug"), bgui::dock_area::bottom, .3f);
        window.add_class("editor-panel");
        window.add_class("editor-surface");
        auto& content = bgui::panel_content(window).add<debug_view_layout>();
        content.before_update = [this]() { update(); };
        content.add_class("editor-surface");
        content.style.layout.require_mode(bgui::mode::match_parent, bgui::mode::match_parent);

        auto& toolbar = content.add<bgui::linear>(bgui::orientation::horizontal);
        toolbar.add_class("debug-toolbar");
        toolbar.style.layout.require_mode(bgui::mode::match_parent, bgui::mode::wrap_content);
        m_status = &toolbar.add<bgui::text>(tr("0 registros"), .30f);
        m_status->add_class("debug-log-status");
        m_status->style.layout.require_mode(bgui::mode::stretch, bgui::mode::wrap_content);
        auto& copy_all = toolbar.add<bgui::button>(
            tr("Copiar tudo"), .30f, [] {
                auto& io = bgui::get_context();
                if (!io.m_set_clipboard) return;
                const auto& log = commons::script_log::instance();
                std::string text;
                for (const auto& entry : log.entries()) {
                    if (!text.empty()) text += '\n';
                    text += entry.timestamp + ' ' + entry.source + ' ' + entry.message;
                }
                io.m_set_clipboard(text);
            }
        );
        copy_all.add_class("debug-copy-all");
        copy_all.style.layout.require_mode(bgui::mode::wrap_content, bgui::mode::wrap_content);
        auto& clear = toolbar.add<bgui::button>(
            tr("Limpar"), .30f, [] { commons::script_log::instance().clear(); }
        );
        clear.add_class("debug-clear-button");
        clear.style.layout.require_mode(bgui::mode::wrap_content, bgui::mode::wrap_content);

        m_scroll = &content.add<bgui::linear>(bgui::orientation::vertical);
        m_scroll->add_class("debug-log-scroll");
        m_scroll->style.layout.require_mode(bgui::mode::match_parent, bgui::mode::stretch);
        m_scroll->style.layout.padding = bgui::vec4i{6, 4, 6, 4};
        m_scroll->style.visual.background.normal = bgui::color{0.055f, 0.06f, 0.075f, 1.f};
        m_scroll->set_scrollable(true);
        auto config = dock.get_configuration();
        config.tab_groups.push_back({tr("Arquivos"), tr("Arquivos"), {tr("Arquivos"), tr("Debug")}});
        dock.apply_configuration(config);
        update();
    }

    void update() override {
        const auto& log = commons::script_log::instance();
        if (!m_scroll || !m_status || !widgets_attached() || m_revision == log.revision()) return;
        auto& children = m_scroll->get_elements()[bgui::layer::base];
        while (!children.empty()) m_scroll->remove(children.back().get());
        if (log.entries().empty()) {
            auto& empty = m_scroll->add<bgui::text>(tr("Nenhum log Lua."), .30f);
            empty.add_class("debug-log-empty");
            empty.receives_input(false);
        } else {
            std::size_t index = 0;
            for (const auto& entry : log.entries()) {
                auto& row = m_scroll->add<bgui::linear>(bgui::orientation::horizontal);
                row.add_class("debug-log-row");
                row.style.layout.require_mode(bgui::mode::match_parent, bgui::mode::wrap_content);
                row.style.layout.padding = bgui::vec4i{4, 2, 4, 2};
                row.style.visual.background.normal =
                    index++ % 2 == 0 ? bgui::color{0.07f, 0.075f, 0.09f, 1.f}
                                      : bgui::color{0.06f, 0.065f, 0.078f, 1.f};
                auto& timestamp = row.add<bgui::text>(entry.timestamp, .26f);
                timestamp.add_class("debug-log-time");
                timestamp.style.layout.require_width(bgui::mode::pixel, 60.f);
                timestamp.receives_input(false);
                auto& source = row.add<bgui::text>(entry.source, .26f);
                source.add_class("debug-log-source");
                source.style.layout.require_width(bgui::mode::pixel, 90.f);
                source.receives_input(false);
                auto& message = row.add<bgui::text>(entry.source + ' ' + entry.message, .30f);
                message.add_class("debug-log-message");
                message.style.layout.require_mode(bgui::mode::stretch, bgui::mode::wrap_content);
                message.receives_input(false);
                auto& copy = row.add<bgui::button>(tr("Copiar"), .26f,
                    [text = entry.timestamp + ' ' + entry.source + ' ' + entry.message] {
                        auto& io = bgui::get_context();
                        if (io.m_set_clipboard) io.m_set_clipboard(text);
                    });
                copy.add_class("debug-log-copy");
                copy.style.layout.require_width(bgui::mode::pixel, 74.f);
            }
        }
        const auto count = log.lines().size();
        m_status->set_buffer(
            std::to_string(count) + (count == 1 ? " registro" : " registros")
        );
        m_revision = log.revision();
    }
private:
    bool widgets_attached() const {
        bool text_attached = false;
        bool status_attached = false;
        const auto visit = [&](auto&& self, bgui::layout& layout) -> void {
            for (const auto& [layer, children] : layout.get_elements()) {
                (void)layer;
                for (const auto& child : children) {
                    text_attached |= child.get() == m_scroll;
                    status_attached |= child.get() == m_status;
                    if (text_attached && status_attached)
                        return;
                    if (auto* nested = child->as_layout())
                        self(self, *nested);
                }
            }
        };
        visit(visit, bgui::get_layout());
        return text_attached && status_attached;
    }

    bgui::linear* m_scroll{nullptr};
    bgui::text* m_status{nullptr};
    std::size_t m_revision{std::numeric_limits<std::size_t>::max()};
};

}
