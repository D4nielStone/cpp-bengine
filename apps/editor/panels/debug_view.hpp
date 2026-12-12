#pragma once
#include "../core/localization.hpp"

#include "panel.hpp"
#include "debugging/script_log.hpp"
#include <elem/button.hpp>
#include <elem/text.hpp>
#include <lay/linear.hpp>
#include <elem/window.hpp>
#include <algorithm>
#include <charconv>
#include <cctype>
#include <deque>
#include <functional>
#include <limits>
#include <memory>
#include <optional>
#include <regex>
#include <string>
#include <string_view>
#include <vector>

namespace editor::ui {

namespace debug_console {
struct color_span {
    std::size_t begin{}, end{};
    bgui::color color;
};

struct formatted_text {
    std::string text;
    std::vector<color_span> colors;
};

inline bgui::color indexed_color(int index) {
    static const bgui::color palette[]{
        {0.0f, 0.0f, 0.0f, 1.f}, {0.8f, 0.2f, 0.2f, 1.f},
        {0.2f, 0.8f, 0.2f, 1.f}, {0.8f, 0.8f, 0.2f, 1.f},
        {0.2f, 0.4f, 0.9f, 1.f}, {0.8f, 0.2f, 0.8f, 1.f},
        {0.2f, 0.8f, 0.8f, 1.f}, {0.8f, 0.8f, 0.8f, 1.f},
        {0.35f, 0.35f, 0.35f, 1.f}, {1.f, 0.35f, 0.35f, 1.f},
        {0.35f, 1.f, 0.35f, 1.f}, {1.f, 1.f, 0.35f, 1.f},
        {0.4f, 0.65f, 1.f, 1.f}, {1.f, 0.4f, 1.f, 1.f},
        {0.4f, 1.f, 1.f, 1.f}, {1.f, 1.f, 1.f, 1.f}
    };
    if (index < 16) return palette[std::clamp(index, 0, 15)];
    if (index < 232) {
        constexpr int levels[]{0, 95, 135, 175, 215, 255};
        const int offset = index - 16;
        return {levels[offset / 36] / 255.f, levels[(offset / 6) % 6] / 255.f,
            levels[offset % 6] / 255.f, 1.f};
    }
    const auto gray = static_cast<float>(8 + 10 * std::clamp(index - 232, 0, 23)) / 255.f;
    return {gray, gray, gray, 1.f};
}

inline formatted_text parse_ansi(std::string_view input) {
    formatted_text result;
    std::optional<bgui::color> active;
    std::size_t active_begin = 0;
    const auto finish_span = [&] {
        if (active && active_begin < result.text.size())
            result.colors.push_back({active_begin, result.text.size(), *active});
    };
    for (std::size_t i = 0; i < input.size();) {
        if (input[i] != '\x1b' || i + 2 >= input.size() || input[i + 1] != '[') {
            result.text += input[i++];
            continue;
        }
        auto end = i + 2;
        while (end < input.size() &&
            ((input[end] >= '0' && input[end] <= '9') || input[end] == ';')) ++end;
        if (end >= input.size() || input[end] != 'm') {
            result.text += input[i++];
            continue;
        }

        std::vector<int> parameters;
        auto parameter_begin = i + 2;
        while (parameter_begin <= end) {
            const auto separator = input.find(';', parameter_begin);
            const auto parameter_end = separator == std::string_view::npos || separator > end
                ? end : separator;
            int value = 0;
            if (parameter_end > parameter_begin) {
                const auto parsed = std::from_chars(
                    input.data() + parameter_begin, input.data() + parameter_end, value);
                if (parsed.ec != std::errc{}) value = -1;
            }
            parameters.push_back(value);
            if (parameter_end == end) break;
            parameter_begin = parameter_end + 1;
        }

        finish_span();
        for (std::size_t parameter = 0; parameter < parameters.size(); ++parameter) {
            const auto code = parameters[parameter];
            if (code == 0 || code == 39) active.reset();
            else if (code >= 30 && code <= 37) active = indexed_color(code - 30);
            else if (code >= 90 && code <= 97) active = indexed_color(code - 90 + 8);
            else if (code == 38 && parameter + 2 < parameters.size() && parameters[parameter + 1] == 5) {
                active = indexed_color(parameters[parameter + 2]);
                parameter += 2;
            } else if (code == 38 && parameter + 4 < parameters.size() && parameters[parameter + 1] == 2) {
                const auto channel = [&](std::size_t offset) {
                    return std::clamp(parameters[parameter + offset], 0, 255) / 255.f;
                };
                active = bgui::color{channel(2), channel(3), channel(4), 1.f};
                parameter += 4;
            }
        }
        active_begin = result.text.size();
        i = end + 1;
    }
    finish_span();
    return result;
}

inline std::shared_ptr<const std::vector<bgui::syntax_highlight_rule>> highlight_rules(
    const formatted_text& formatted) {
    if (formatted.colors.empty()) return {};
    auto rules = std::make_shared<std::vector<bgui::syntax_highlight_rule>>();
    for (const auto& span : formatted.colors) {
        std::string literal;
        for (const char ch : std::string_view(formatted.text).substr(span.begin, span.end - span.begin)) {
            if (std::string_view(R"(\.^$|()[]{}*+?)").find(ch) != std::string_view::npos)
                literal += '\\';
            literal += ch;
        }
        const auto pattern = literal + "(?=[\\s\\S]{" +
            std::to_string(formatted.text.size() - span.end) + "}$)";
        rules->push_back({pattern, std::regex(pattern), span.color});
    }
    return rules;
}

struct visible_entry {
    const commons::script_log_entry* entry{};
    std::size_t repetitions{1};
};

inline std::string level_label(const commons::script_log_level level) {
    switch (level) {
        case commons::script_log_level::warning: return "WARN";
        case commons::script_log_level::error: return "ERROR";
        default: return "INFO";
    }
}

inline std::vector<visible_entry> filtered_entries(
    const std::deque<commons::script_log_entry>& entries,
    const std::size_t selected_level,
    std::string_view query,
    const bool group_repeats
) {
    std::string normalized_query(query);
    std::transform(normalized_query.begin(), normalized_query.end(),
        normalized_query.begin(), [](const unsigned char character) {
            return static_cast<char>(std::tolower(character));
        });

    std::vector<visible_entry> result;
    std::optional<std::size_t> previous_index;
    for (std::size_t index = 0; index < entries.size(); ++index) {
        const auto& entry = entries[index];
        if (selected_level != 0 &&
            static_cast<std::size_t>(entry.level) != selected_level - 1) {
            previous_index.reset();
            continue;
        }
        const auto message = parse_ansi(entry.message).text;
        std::string searchable = entry.timestamp + ' ' + entry.source + ' ' +
            level_label(entry.level) + ' ' + message;
        std::transform(searchable.begin(), searchable.end(), searchable.begin(),
            [](const unsigned char character) {
                return static_cast<char>(std::tolower(character));
            });
        if (!normalized_query.empty() && searchable.find(normalized_query) == std::string::npos) {
            previous_index.reset();
            continue;
        }

        if (group_repeats && previous_index && *previous_index + 1 == index &&
            !result.empty()) {
            auto& previous = result.back();
            if (previous.entry->source == entry.source &&
                previous.entry->message == entry.message &&
                previous.entry->level == entry.level) {
                ++previous.repetitions;
                previous_index = index;
                continue;
            }
        }
        result.push_back({&entry, 1});
        previous_index = index;
    }
    return result;
}
}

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
        toolbar.style.layout.require_mode(bgui::mode::match_parent, bgui::mode::pixel);
        toolbar.style.layout.require_height(bgui::mode::pixel, 34.f);
        toolbar.style.layout.padding = bgui::vec4i{4, 2, 4, 2};
        toolbar.style.visual.background.normal = bgui::color{0.08f, 0.08f, 0.08f, 1.f};
        m_status = &toolbar.add<bgui::text>(tr("0 registros"), .30f);
        m_status->add_class("debug-log-status");
        m_status->style.layout.require_size(112.f, 28.f);
        m_status->style.layout.require_mode(bgui::mode::pixel, bgui::mode::pixel);
        m_status->style.layout.align = {bgui::alignment::start, bgui::alignment::center};
        m_status->set_tooltip(tr("Registros visíveis / total"));
        m_search = &toolbar.add<bgui::inputbox>("", tr("Buscar no console..."), .30f);
        m_search->add_class("debug-log-search");
        m_search->style.layout.require_size(210.f, 28.f);
        m_search->style.layout.require_mode(bgui::mode::pixel, bgui::mode::pixel);
        m_search->style.layout.padding = bgui::vec4i{5, 2, 5, 2};
        m_search->set_tooltip(tr("Buscar no console"), tr("Filtra por horário, nível, origem ou texto."));
        m_level_filter = &toolbar.add<bgui::combo_box>(
            std::vector<std::string>{tr("Todos"), "Info", "Aviso", "Erro"}, .34f
        );
        m_level_filter->add_class("debug-log-level-filter");
        m_level_filter->style.layout.require_size(108.f, 28.f);
        m_level_filter->style.layout.require_mode(bgui::mode::pixel, bgui::mode::pixel);
        m_level_filter->set_tooltip(tr("Severidade"), tr("Mostra apenas registros do nível escolhido."));
        m_level_filter->set_on_change([this](const std::size_t index, const std::string&) {
            m_selected_level = index;
            m_refresh_requested = true;
        });
        m_group_button = &toolbar.add<bgui::button>(tr("Agrupar"), .30f, [this] {
            m_group_repeats = !m_group_repeats;
            update_group_button();
            m_refresh_requested = true;
        });
        m_group_button->add_class("debug-log-group");
        m_group_button->style.layout.require_size(100.f, 28.f);
        m_group_button->style.layout.require_mode(bgui::mode::pixel, bgui::mode::pixel);
        m_group_button->set_tooltip(tr("Agrupar mensagens repetidas"),
            tr("Agrupa registros consecutivos com a mesma origem, nível e texto."));
        update_group_button();
        auto& copy_all = toolbar.add<bgui::button>(
            tr("Copiar tudo"), .30f, [] {
                auto& io = bgui::get_context();
                if (!io.m_set_clipboard) return;
                const auto& log = commons::script_log::instance();
                std::string text;
                for (const auto& entry : log.entries()) {
                    if (!text.empty()) text += '\n';
                    text += entry.timestamp + ' ' + entry.source + ' ' + debug_console::parse_ansi(entry.message).text;
                }
                io.m_set_clipboard(text);
            }
        );
        copy_all.add_class("debug-copy-all");
        copy_all.style.layout.require_size(86.f, 28.f);
        copy_all.style.layout.require_mode(bgui::mode::pixel, bgui::mode::pixel);
        auto& clear = toolbar.add<bgui::button>(
            tr("Limpar"), .30f, [] { commons::script_log::instance().clear(); }
        );
        clear.add_class("debug-clear-button");
        clear.style.layout.require_size(62.f, 28.f);
        clear.style.layout.require_mode(bgui::mode::pixel, bgui::mode::pixel);

        m_scroll = &content.add<bgui::linear>(bgui::orientation::vertical);
        m_scroll->add_class("debug-log-scroll");
        m_scroll->style.layout.require_mode(bgui::mode::match_parent, bgui::mode::stretch);
        m_scroll->style.layout.padding = bgui::vec4i{6, 4, 6, 4};
        m_scroll->style.visual.background.normal = bgui::color{0.f, 0.f, 0.f, 1.f};
        m_scroll->set_scrollable(true);
        auto config = dock.get_configuration();
        config.tab_groups.push_back({tr("Arquivos"), tr("Arquivos"), {tr("Arquivos"), tr("Debug")}});
        dock.apply_configuration(config);
        update();
    }

    void update() override {
        const auto& log = commons::script_log::instance();
        if (!m_scroll || !m_status || !m_search || !m_level_filter ||
            !widgets_attached())
            return;
        const auto query = m_search->get_buffer();
        if (query != m_last_query)
            m_refresh_requested = true;
        if (!m_refresh_requested && m_revision == log.revision())
            return;
        m_last_query = query;
        m_refresh_requested = false;
        auto& children = m_scroll->get_elements()[bgui::layer::base];
        while (!children.empty()) m_scroll->remove(children.back().get());
        const auto entries = debug_console::filtered_entries(
            log.entries(), m_selected_level, m_last_query, m_group_repeats
        );
        if (entries.empty()) {
            auto& empty = m_scroll->add<bgui::text>(
                log.entries().empty() ? tr("Nenhum log Lua.") : tr("Nenhum registro corresponde aos filtros."),
                .30f
            );
            empty.add_class("debug-log-empty");
            empty.receives_input(false);
        } else {
            for (const auto& visible : entries) {
                const auto& entry = *visible.entry;
                auto& row = m_scroll->add<bgui::linear>(bgui::orientation::horizontal);
                row.add_class("debug-log-row");
                row.style.layout.require_mode(bgui::mode::match_parent, bgui::mode::pixel);
                row.style.layout.require_height(bgui::mode::pixel, 26.f);
                row.style.layout.padding = bgui::vec4i{2, 1, 2, 1};
                auto& timestamp = row.add<bgui::text>(entry.timestamp, .29f);
                timestamp.add_class("debug-log-time");
                timestamp.style.visual.font = "3270NerdFont";
                timestamp.style.layout.require_size(76.f, 22.f);
                timestamp.style.layout.require_mode(bgui::mode::pixel, bgui::mode::pixel);
                timestamp.style.layout.align = {bgui::alignment::start, bgui::alignment::center};
                timestamp.style.layout.margin = bgui::vec4i{0, 0, 5, 0};
                timestamp.receives_input(false);
                auto& level = row.add<bgui::text>(
                    debug_console::level_label(entry.level), .29f
                );
                level.add_class("debug-log-level");
                switch (entry.level) {
                    case commons::script_log_level::warning:
                        level.add_class("debug-log-level-warning");
                        break;
                    case commons::script_log_level::error:
                        level.add_class("debug-log-level-error");
                        break;
                    default:
                        level.add_class("debug-log-level-info");
                        break;
                }
                level.style.layout.require_size(48.f, 22.f);
                level.style.layout.require_mode(bgui::mode::pixel, bgui::mode::pixel);
                level.style.layout.align = {bgui::alignment::start, bgui::alignment::center};
                level.receives_input(false);
                auto& source = row.add<bgui::text>(entry.source, .29f);
                source.add_class("debug-log-source");
                source.style.visual.font = "3270NerdFont";
                source.style.layout.require_size(100.f, 22.f);
                source.style.layout.require_mode(bgui::mode::pixel, bgui::mode::pixel);
                source.style.layout.align = {bgui::alignment::start, bgui::alignment::center};
                source.style.layout.margin = bgui::vec4i{0, 0, 6, 0};
                source.set_tooltip(entry.source);
                source.receives_input(false);
                const auto formatted = debug_console::parse_ansi(entry.message);
                auto& message = row.add<bgui::text>(formatted.text, .32f);
                message.add_class("debug-log-message");
                message.style.visual.font = "3270NerdFont";
                message.style.layout.require_mode(bgui::mode::stretch, bgui::mode::pixel);
                message.style.layout.require_height(bgui::mode::pixel, 22.f);
                message.style.layout.align = {bgui::alignment::start, bgui::alignment::center};
                message.set_wrap(false);
                message.set_tooltip(formatted.text);
                if (auto rules = debug_console::highlight_rules(formatted))
                    message.set_highlight_rules(std::move(rules));
                message.receives_input(false);
                if (visible.repetitions > 1) {
                    auto& repetitions = row.add<bgui::text>(
                        "x" + std::to_string(visible.repetitions), .29f
                    );
                    repetitions.add_class("debug-log-repetitions");
                    repetitions.style.layout.require_mode(
                        bgui::mode::pixel, bgui::mode::pixel
                    );
                    repetitions.style.layout.require_size(38.f, 22.f);
                    repetitions.style.layout.align = {
                        bgui::alignment::center, bgui::alignment::center
                    };
                    repetitions.receives_input(false);
                }
                auto& copy = row.add<bgui::button>("", .26f,
                    [text = entry.timestamp + ' ' + entry.source + ' ' + debug_console::parse_ansi(entry.message).text] {
                        auto& io = bgui::get_context();
                        if (io.m_set_clipboard) io.m_set_clipboard(text);
                    });
                copy.add_class("debug-log-copy");
                copy.style.layout.require_size(24.f, 22.f);
                copy.style.layout.require_mode(bgui::mode::pixel, bgui::mode::pixel);
                copy.get_label().set_enable(false);
                copy.add<bgui::icon>("copy", .22f).receives_input(false);
                copy.set_tooltip(tr("Copiar registro"));
            }
        }
        const auto count = log.entries().size();
        m_status->set_buffer(entries.size() == count
            ? std::to_string(count) + (count == 1 ? " registro" : " registros")
            : std::to_string(entries.size()) + "/" + std::to_string(count));
        m_revision = log.revision();
    }
private:
    void update_group_button() {
        if (m_group_button)
            m_group_button->get_label().set_buffer(
                m_group_repeats ? tr("Agrupar: Sim") : tr("Agrupar: Não")
            );
    }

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
    bgui::inputbox* m_search{nullptr};
    bgui::combo_box* m_level_filter{nullptr};
    bgui::button* m_group_button{nullptr};
    std::string m_last_query;
    std::size_t m_selected_level{};
    bool m_group_repeats{true};
    bool m_refresh_requested{false};
    std::size_t m_revision{std::numeric_limits<std::size_t>::max()};
};

}
