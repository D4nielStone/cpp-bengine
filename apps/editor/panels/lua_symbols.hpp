#pragma once

#include <algorithm>
#include <cctype>
#include <map>
#include <deque>
#include <string>
#include <string_view>
#include <vector>

namespace editor::ui {
struct lua_symbol {
    std::string kind, detail, documentation;
    bool operator==(const lua_symbol&) const = default;
};
using lua_symbols = std::map<std::string, lua_symbol>;

inline bool lua_identifier(char c) {
    return std::isalnum(static_cast<unsigned char>(c)) || c == '_';
}

struct lua_source_mask {
    std::string code;
    bool inside{};
    std::size_t quoted_start{std::string_view::npos};
};

inline lua_source_mask mask_lua(std::string_view source, std::size_t cursor) {
    std::string code(source);
    bool inside = false;
    auto quoted_start = std::string_view::npos;
    for (std::size_t i = 0; i < source.size();) {
        const auto begin = i;
        bool comment = source.substr(i, 2) == "--";
        if (comment) i += 2;
        std::size_t bracket = i;
        if (i < source.size() && source[i] == '[') {
            auto end = i + 1;
            while (end < source.size() && source[end] == '=') ++end;
            if (end < source.size() && source[end] == '[') {
                const auto closing = "]" + std::string(end - i - 1, '=') + "]";
                const auto close = source.find(closing, end + 1);
                i = close == std::string_view::npos ? source.size() : close + closing.size();
                if (cursor > begin && (close == std::string_view::npos || cursor < i)) inside = true;
            }
        }
        if (i == bracket) {
            if (comment) {
                const auto end = source.find('\n', i);
                i = end == std::string_view::npos ? source.size() : end;
                if (cursor > begin && cursor <= i) inside = true;
            } else if (i < source.size() && (source[i] == '\'' || source[i] == '"')) {
                const auto quote = source[i++];
                bool closed = false;
                while (i < source.size()) {
                    if (source[i] == '\\') i = std::min(i + 2, source.size());
                    else if (source[i++] == quote) { closed = true; break; }
                }
                if (cursor > begin && (cursor < i || (!closed && cursor == i))) {
                    inside = true;
                    quoted_start = begin;
                }
            } else { ++i; continue; }
        }
        for (auto j = begin; j < i; ++j) if (code[j] != '\n') code[j] = ' ';
    }
    return {std::move(code), inside, quoted_start};
}

inline lua_symbols declared_lua_symbols(std::string_view source, std::string_view masked,
    std::size_t limit, bool globals_only) {
    const auto code = masked.substr(0, limit);
    std::vector<std::string_view> tokens;
    std::vector<std::size_t> offsets;
    for (std::size_t i = 0; i < code.size();) {
        if (std::isspace(static_cast<unsigned char>(code[i]))) { ++i; continue; }
        const auto start = i++;
        if (lua_identifier(code[start]))
            while (i < code.size() && lua_identifier(code[i])) ++i;
        offsets.push_back(start);
        tokens.push_back(code.substr(start, i - start));
    }
    auto token = [&](std::size_t i) { return i < tokens.size() ? tokens[i] : std::string_view{}; };
    auto identifier = [](std::string_view t) {
        return !t.empty() && (std::isalpha(static_cast<unsigned char>(t.front())) || t.front() == '_');
    };
    lua_symbols globals;
    std::deque<lua_symbols> scopes(1);
    int braces = 0;
    std::vector<std::string> loop_names;
    for (std::size_t i = 0; i < tokens.size(); ++i) {
        auto t = token(i);
        if (t == "Globals" && token(i + 1) == "." && token(i + 2) == "Set" && token(i + 3) == "(") {
            const auto open = source.find_first_not_of(" \t\r\n", offsets[i + 3] + 1);
            if (open < code.size() && (source[open] == '\'' || source[open] == '"')) {
                const auto close = source.find(source[open], open + 1);
                if (close < code.size()) {
                    const auto key = source.substr(open + 1, close - open - 1);
                    if (!key.empty() && std::all_of(key.begin(), key.end(), lua_identifier))
                        globals["Globals." + std::string(key)] = {"global", {}, "Globals.Set / Globals.Get"};
                }
            }
        }
        if ((t == "State") && token(i + 1) == "." &&
            (token(i + 2) == "Scene" || token(i + 2) == "Entity" || token(i + 2) == "Session") &&
            token(i + 3) == "." && token(i + 4) == "Set" && token(i + 5) == "(") {
            const auto open = source.find_first_not_of(" \t\r\n", offsets[i + 5] + 1);
            if (open < code.size() && (source[open] == '\'' || source[open] == '"')) {
                const auto close = source.find(source[open], open + 1);
                if (close < code.size()) {
                    const auto key = source.substr(open + 1, close - open - 1);
                    if (!key.empty() && std::all_of(key.begin(), key.end(), lua_identifier)) {
                        const auto qualified = "State." + std::string(token(i + 2)) + "." + std::string(key);
                        globals[qualified] = {"global", {}, "State." + std::string(token(i + 2)) + ".Set / Get"};
                    }
                }
            }
        }
        if (t == "for") {
            for (auto n = i + 1; identifier(token(n)); n += 2) {
                loop_names.emplace_back(token(n));
                if (token(n + 1) != ",") break;
            }
        }
        if (t == "{") ++braces;
        if (t == "}" && braces) --braces;
        if (t == "end" || t == "until" || t == "elseif" || t == "else") {
            if (scopes.size() > 1) scopes.pop_back();
        }
        if (t == "then" || t == "do" || t == "repeat" || t == "else") scopes.emplace_back();
        if (t == "do") {
            for (const auto& name : loop_names) scopes.back()[name] = {"local", {}, {}};
            loop_names.clear();
        }
        const bool local = t == "local";
        if (local) t = token(++i);
        const bool function = t == "function";
        if (function) t = token(++i);
        const bool anonymous = function && t == "(";
        if (anonymous) {
            scopes.emplace_back();
            while (++i < tokens.size() && token(i) != ")")
                if (identifier(token(i))) scopes.back()[std::string(token(i))] = {"local", {}, {}};
            continue;
        }
        if (!identifier(t)) {
            if (function) { scopes.emplace_back(); --i; }
            continue;
        }
        const auto previous = i ? token(i - 1) : std::string_view{};
        auto last_name = i;
        if (!function)
            while (token(last_name + 1) == "," && identifier(token(last_name + 2))) last_name += 2;
        if (!function && !local && (braces || token(last_name + 1) != "=" || token(last_name + 2) == "=" ||
            previous == "." || previous == ":" || previous == "," || previous == "for")) continue;
        lua_symbols* dest = local ? &scopes.back() : &globals;
        if (!local)
            for (auto it = scopes.rbegin(); it != scopes.rend(); ++it)
                if (it->contains(std::string(t))) { dest = &*it; break; }
        lua_symbol value{function ? "function" : dest == &globals ? "global" : "local", {}, {}};
        if (function) {
            const auto open = i + 1;
            scopes.emplace_back();
            if (token(open) != "(") continue;
            auto end = open + 1;
            while (end < tokens.size() && token(end) != ")") {
                if (identifier(token(end))) scopes.back()[std::string(token(end))] = {"local", {}, {}};
                ++end;
            }
            if (end < tokens.size()) {
                value.detail = source.substr(offsets[open], offsets[end] + 1 - offsets[open]);
                i = end;
            }
            auto line = source.rfind('\n', offsets[open]);
            if (line != source.npos && line > 0) {
                const auto prev = source.rfind('\n', line - 1);
                auto doc = source.substr(prev == source.npos ? 0 : prev + 1, line - (prev == source.npos ? 0 : prev + 1));
                const auto start = doc.find_first_not_of(" \t");
                if (start != doc.npos && doc.substr(start).starts_with("--")) {
                    const auto text = doc.find_first_not_of("- ", start);
                    if (text != doc.npos) value.documentation = doc.substr(text);
                }
            }
        } else if (token(i + 1) == "=") {
            auto begin = offsets[i + 1] + 1;
            const auto end = source.find_first_of("\n;\r", begin);
            begin = source.find_first_not_of(" \t", begin);
            if (begin != source.npos && begin < end)
                value.detail = source.substr(begin, std::min<std::size_t>(72, end - begin));
        }
        (*dest)[std::string(t)] = std::move(value);
        while (i < last_name) {
            i += 2;
            const std::string name(token(i));
            if (local) scopes.back()[name] = {"local", {}, {}};
            else {
                const bool shadowed = std::any_of(scopes.begin(), scopes.end(),
                    [&](const auto& scope) { return scope.contains(name); });
                if (!shadowed) globals[name] = {"global", {}, {}};
            }
        }
    }
    if (!globals_only)
        for (auto& scope : scopes)
            for (auto& [name, symbol] : scope) globals[name] = std::move(symbol);
    return globals;
}
}
