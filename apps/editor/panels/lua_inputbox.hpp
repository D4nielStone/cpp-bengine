#pragma once
#include "lua_completion.hpp"
#include <bgui.hpp>
#include <elem/inputbox.hpp>
#include <elem/button.hpp>
#include <elem/icon.hpp>
#include <lay/linear.hpp>
#include <os/os.hpp>
#include <array>
#include <cmath>
#include <chrono>
#include <functional>

namespace editor::ui {
class document_inputbox : public bgui::inputbox {
public:
    using bgui::inputbox::inputbox;
    void on_update() override {
        auto& tab = bgui::get_context().m_input_map[bgui::input_key::tab];
        const auto saved = tab;
        if (bgui::get_pressed(bgui::input_key::left_control) || bgui::get_pressed(bgui::input_key::right_control))
            tab = bgui::input_action::none;
        bgui::inputbox::on_update();
        bgui::get_context().m_input_map[bgui::input_key::tab] = saved;
    }
};

class lua_inputbox : public document_inputbox {
public:
    explicit lua_inputbox(const std::string& buffer,
        std::function<std::string(const std::string&)> translate = {},
        std::function<lua_symbols()> project_symbols = {})
        : document_inputbox(buffer, "", .30f, nullptr, bgui::input_mode::multiline), m_translate(std::move(translate)),
          m_project_symbols(std::move(project_symbols)) {
        m_popup = &add<bgui::linear, bgui::layer::overlay>(bgui::orientation::vertical);
        m_popup->add_class("context-menu-popup");
        m_popup->add_class("lua-completion-popup");
        m_popup->style.layout.padding = bgui::vec4i{2};
        m_popup->style.layout.margin = bgui::vec4i{0};
        m_popup->set_flex(false);
        m_popup->set_scrollable(true);
        m_popup->style.layout.require_mode(bgui::mode::pixel, bgui::mode::pixel);
        m_popup->set_enable(false);
    }

    void on_update() override {
        auto& io = bgui::get_context();
        const auto typed = io.m_char_buffer;
        const auto previous_buffer = m_input_buffer;
        const auto previous_cursor = m_cursor_position;
        constexpr std::array keys{bgui::input_key::up, bgui::input_key::down,
            bgui::input_key::enter, bgui::input_key::tab, bgui::input_key::escape};
        std::array<bgui::input_action, keys.size()> saved;
        const bool was_open = m_popup->is_enabled() && is_focused();
        for (std::size_t i = 0; i < keys.size(); ++i) {
            saved[i] = io.m_input_map[keys[i]];
            const bool down = saved[i] == bgui::input_action::press || saved[i] == bgui::input_action::repeat;
            if (i == 3 && (bgui::get_pressed(bgui::input_key::left_control) ||
                           bgui::get_pressed(bgui::input_key::right_control))) {
                io.m_input_map[keys[i]] = bgui::input_action::none;
                continue;
            }
            if (was_open) {
                if (down && !m_key_down[i] && m_popup->is_enabled()) {
                    if (i == 0) m_selected = (m_selected + m_suggestions.size() - 1) % m_suggestions.size();
                    else if (i == 1) m_selected = (m_selected + 1) % m_suggestions.size();
                    else if (i == 2 || i == 3) accept(m_selected);
                    else dismiss();
                }
                m_consumed[i] = down;
            }
            if (!down) m_consumed[i] = false;
            if (m_consumed[i]) io.m_input_map[keys[i]] = bgui::input_action::none;
            m_key_down[i] = down;
        }
        // Reuse the inputbox history for the conventional Ctrl+Y redo alias.
        const auto z=io.m_input_map[bgui::input_key::z], shift=io.m_input_map[bgui::input_key::left_shift];
        const bool redo_y=is_focused() && bgui::get_pressed(bgui::input_key::y) &&
            (bgui::get_pressed(bgui::input_key::left_control) || bgui::get_pressed(bgui::input_key::right_control));
        if(redo_y) {
            io.m_input_map[bgui::input_key::z]=io.m_input_map[bgui::input_key::y];
            io.m_input_map[bgui::input_key::left_shift]=bgui::input_action::press;
        }
        document_inputbox::on_update();
        io.m_input_map[bgui::input_key::z]=z;io.m_input_map[bgui::input_key::left_shift]=shift;
        for (std::size_t i = 0; i < keys.size(); ++i) io.m_input_map[keys[i]] = saved[i];
        const bool typed_trigger = !typed.empty() &&
            (typed.back() == '.' || typed.back() == ':') &&
            m_cursor_position > 0 &&
            (m_input_buffer[m_cursor_position - 1] == '.' || m_input_buffer[m_cursor_position - 1] == ':');
        if (typed_trigger) {
            m_completion_active = true;
            m_dismissed_buffer.clear();
            m_dismissed_cursor = std::string::npos;
        } else if (m_completion_active &&
            (m_input_buffer != previous_buffer || m_cursor_position != previous_cursor) && typed.empty()) {
            m_completion_active = false;
        }
        const auto mouse = bgui::get_mouse_position();
        const bool popup_hover = m_popup->is_enabled() &&
            mouse.x >= m_popup->processed_x() && mouse.x < m_popup->processed_x() + m_popup->processed_width() &&
            mouse.y >= m_popup->processed_y() && mouse.y < m_popup->processed_y() + m_popup->processed_height();
        if (!is_focused()) {
            if (!popup_hover) m_popup->set_enable(false);
            return;
        }
        if (m_dismissed_buffer == m_input_buffer && m_dismissed_cursor == m_cursor_position) return;
        const auto now = std::chrono::steady_clock::now();
        if (m_project_symbols && now >= m_next_scan) {
            const auto globals = m_project_symbols();
            m_next_scan = now + std::chrono::seconds(1);
            if (globals != m_globals) {
                m_globals = globals;
                m_completion_source.clear();
                m_completion_cursor = std::string::npos;
            }
        }
        if (!m_completion_active && !typed.empty()) {
            if (m_completion_source != m_input_buffer || m_completion_cursor != m_cursor_position) {
                m_completion_source = m_input_buffer;
                m_completion_cursor = m_cursor_position;
                m_completion = complete_lua(m_input_buffer, m_cursor_position, m_globals);
            }
            if (m_completion) {
                m_completion_active = true;
                m_dismissed_buffer.clear();
                m_dismissed_cursor = std::string::npos;
            }
        }
        if (!m_completion_active) { m_popup->set_enable(false); return; }
        if (m_completion_source != m_input_buffer || m_completion_cursor != m_cursor_position) {
            m_completion_source = m_input_buffer;
            m_completion_cursor = m_cursor_position;
            m_completion = complete_lua(m_input_buffer, m_cursor_position, m_globals);
        }
        const auto& completion = m_completion;
        if (!completion) { m_popup->set_enable(false); return; }
        m_begin = completion->begin;
        m_end = completion->end;
        if (completion->members != m_suggestions || completion->symbols != m_symbols) {
            auto& children = m_popup->get_elements()[bgui::layer::base];
            while (!children.empty()) m_popup->remove(children.back().get());
            m_suggestions = completion->members;
            m_symbols = completion->symbols;
            m_selected = 0;
            for (std::size_t i = 0; i < m_suggestions.size(); ++i) {
                auto& option = m_popup->add<bgui::button>(m_suggestions[i], .30f, [this, i]() { accept(i); });
                option.get_label().set_buffer("");
                const auto found = m_symbols.find(m_suggestions[i]);
                const auto symbol = found == m_symbols.end() ? lua_symbol{} : found->second;
                const auto kind_icon = symbol.kind == "function" ? "code" :
                    symbol.kind == "local" ? "circle" : "square";
                auto& icon = option.add<bgui::icon>(kind_icon, .27f);
                icon.add_class(symbol.kind == "local"
                    ? "lua-completion-local-kind"
                    : "lua-completion-global-kind");
                icon.receives_input(false);
                icon.style.layout.require_mode(bgui::mode::pixel, bgui::mode::pixel);
                icon.style.layout.require_size(18.f, 18.f);
                auto& content = option.add<bgui::linear>(bgui::orientation::vertical);
                content.receives_input(false);
                content.style.layout.require_mode(bgui::mode::match_parent, bgui::mode::wrap_content);
                auto& name = content.add<bgui::text>(m_suggestions[i], .30f);
                name.add_class("lua-completion-name");
                name.set_wrap(false);
                name.receives_input(false);
                if (!symbol.detail.empty()) {
                    auto& detail = content.add<bgui::text>(symbol.detail, .27f);
                    detail.add_class("lua-completion-detail");
                    detail.set_wrap(false);
                    detail.receives_input(false);
                }
                const auto description = completion->description(m_suggestions[i]);
                if (!description.empty()) {
                    auto& documentation = content.add<bgui::text>(
                        m_translate ? m_translate(description) : description, .25f);
                    documentation.add_class("lua-completion-documentation");
                    documentation.set_wrap(true);
                    documentation.receives_input(false);
                }
                option.set_tooltip(m_suggestions[i], m_translate ? m_translate(description) : description);
                option.add_class("context-menu-option");
                option.style.layout.margin = bgui::vec4i{0};
                option.style.layout.padding = bgui::vec4i{4, 2, 4, 2};
                option.style.layout.require_mode(bgui::mode::match_parent, bgui::mode::pixel);
                option.style.layout.require_height(bgui::mode::pixel, 48.f);
            }
        }
        std::size_t i = 0;
        for (auto& child : m_popup->get_elements()[bgui::layer::base]) {
            child->remove_class("lua-completion-option-selected");
            child->remove_class("lua-completion-option");
            child->add_class(i++ == m_selected
                ? "lua-completion-option-selected"
                : "lua-completion-option");
        }
        m_popup->set_enable(true);
        mark_layout_dirty();
    }

    void arrange() override {
        inputbox::arrange();
        if (!m_popup->is_enabled()) return;
        const float scale = bgui::get_global_scale();
        const int width = std::min(processed_width(), static_cast<int>(440 * scale));
        constexpr std::size_t max_visible_suggestions = 4;
        const auto content_height = static_cast<int>((4 + m_suggestions.size() * 48) * scale);
        const auto max_height = static_cast<int>((4 + max_visible_suggestions * 48) * scale);
        const int height = std::min({processed_height(), content_height, max_height});
        const auto line_start = m_cursor_position == 0 ? std::string::npos : m_input_buffer.rfind('\n', m_cursor_position - 1);
        const auto start = line_start == std::string::npos ? 0 : line_start + 1;
        const int row = static_cast<int>(std::count(m_input_buffer.begin(), m_input_buffer.begin() + m_cursor_position, '\n'));
        const int lines = 1 + static_cast<int>(std::count(m_input_buffer.begin(), m_input_buffer.end(), '\n'));
        const int line_height = std::max(1, get_label().get_content_size().y / lines);
        int x = get_label().processed_x() + static_cast<int>(get_label().get_text_width(m_input_buffer.substr(start, m_cursor_position - start)));
        int y = get_label().processed_y() + (row + 1) * line_height;
        if (y + height > processed_y() + processed_height()) y -= height + line_height;
        x = std::clamp(x, processed_x(), processed_x() + processed_width() - width);
        y = std::clamp(y, processed_y(), processed_y() + processed_height() - height);
        m_popup->set_final_rect(x, y, width, height);
        m_popup->arrange();
    }

private:
    std::string m_completion_source;
    std::size_t m_completion_cursor{std::string::npos};
    std::optional<lua_completion> m_completion;
    bgui::linear* m_popup{};
    std::function<std::string(const std::string&)> m_translate;
    std::function<lua_symbols()> m_project_symbols;
    std::chrono::steady_clock::time_point m_next_scan{};
    lua_symbols m_globals, m_symbols;
    std::vector<std::string> m_suggestions;
    std::size_t m_selected{}, m_begin{}, m_end{};
    std::array<bool, 5> m_key_down{}, m_consumed{};
    bool m_completion_active{};
    std::string m_dismissed_buffer;
    std::size_t m_dismissed_cursor{std::string::npos};

    void dismiss() {
        m_popup->set_enable(false);
        m_completion_active = false;
        m_dismissed_buffer = m_input_buffer;
        m_dismissed_cursor = m_cursor_position;
    }
    void accept(std::size_t index) {
        if (index >= m_suggestions.size()) return;
        m_undo_stack.push_back({m_input_buffer, m_cursor_position, m_selection_anchor});
        m_redo_stack.clear();
        m_input_buffer.replace(m_begin, m_end - m_begin, m_suggestions[index]);
        m_cursor_position = m_begin + m_suggestions[index].size();
        clear_selection();
        bgui::focus_keyboard(*this);
        dismiss();
        update_display();
    }
};
}
