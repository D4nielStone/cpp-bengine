#pragma once

#include "lua_completion_rules.hpp"
#include <algorithm>
#include <cctype>
#include <optional>
#include <regex>
#include <string>
#include <string_view>
#include <vector>

namespace editor::ui {
struct lua_completion {
    std::size_t begin{};
    std::size_t end{};
    std::vector<std::string> members;
    std::string receiver_type;
    lua_symbols symbols;
    std::string description(const std::string& name) const {
        const auto it = symbols.find(name);
        return it == symbols.end() ? "" : it->second.documentation;
    }
};

inline std::optional<lua_completion> complete_lua(std::string_view source, std::size_t cursor,
    const lua_symbols& project = {}) {
    if (cursor > source.size()) return std::nullopt;
    auto [code, inside, quote] = mask_lua(source, cursor);
    if (inside) {
        if (quote == source.npos) return std::nullopt;
        static const std::regex lookup(R"(\bGlobals\s*\.\s*(Get|Set|Has|Remove)\s*\(\s*$)");
        if (!std::regex_search(code.cbegin(), code.cbegin() + quote, lookup)) return std::nullopt;
        const auto prefix = source.substr(quote + 1, cursor - quote - 1);
        auto visible = declared_lua_symbols(source, code, quote, true);
        visible.insert(project.begin(), project.end());
        lua_completion result{quote + 1, cursor, {}, "Globals", {}};
        while (result.end < source.size() && lua_identifier(source[result.end])) ++result.end;
        for (const auto& [qualified, symbol] : visible) {
            if (!qualified.starts_with("Globals.")) continue;
            auto key = qualified.substr(8);
            if (!key.starts_with(prefix)) continue;
            result.members.push_back(key);
            result.symbols[key] = symbol;
        }
        if (result.members.empty()) return std::nullopt;
        return result;
    }
    const auto identifier = lua_identifier;
    auto start = cursor;
    while (start && identifier(source[start - 1])) --start;
    const bool member = start && (source[start - 1] == '.' || source[start - 1] == ':');
    const bool methods = member && source[start - 1] == ':';
    auto object_start = member ? start - 1 : start;
    if (member)
        while (object_start && (identifier(source[object_start - 1]) || source[object_start - 1] == '.'))
            --object_start;
    const std::string object(member ? source.substr(object_start, start - 1 - object_start) : "");
    if (!member && (start == cursor || (start && identifier(source[start - 1])))) return std::nullopt;
    std::string type = object;
    if (object == "gameObject.transform") type = "transform";
    // Infer common local aliases, without executing user code.
    const std::string before(source.substr(0, object_start));
    if (!object.empty() && std::all_of(object.begin(), object.end(), identifier)) {
        const std::regex assignment("\\b" + object + R"(\s*=\s*([^\n;]+))");
        for (auto it = std::sregex_iterator(before.begin(), before.end(), assignment);
             it != std::sregex_iterator(); ++it) {
            if (code[static_cast<std::size_t>((*it).position())] == ' ') continue;
            auto value = (*it)[1].str();
            value.erase(value.find_last_not_of(" \t\r") + 1);
            if (const auto comment = value.find("--"); comment != std::string::npos)
                value.erase(comment);
            value.erase(value.find_last_not_of(" \t\r") + 1);
            static const std::regex component_call(R"(GetComponent\s*\(\s*["'](\w+)["']\s*\))");
            std::smatch component;
            if (std::regex_search(value, component, component_call)) {
                const auto& components = lua_completion_rules().components;
                const auto found = components.find(component[1].str());
                type = found == components.end() ? "" : found->second;
            }
            else if (value.find(":AddHUD(") != std::string::npos) type = "hud";
            else if (std::regex_search(value, std::regex(R"(^[A-Za-z_][A-Za-z0-9_]*:(Add|Get|Find)\()"))) {
                const auto receiver = value.substr(0, value.find(':'));
                const std::regex hud_assignment("\\b" + receiver + R"(\s*=\s*[^\n;]*(AddHUD\(|GetComponent\(["']HUD["']))");
                type = std::regex_search(before, hud_assignment) ? "hudElement" : "";
            }
            else if (value.starts_with("Color(")) type = "color";
            else if (value.starts_with("Vector3(")) type = "vector3";
            else if (value.starts_with("gameObject.transform") || value == "transform") type = "transform";
            else if (value.starts_with("GameObject.Find(") || value == "gameObject") type = "gameObject";
            else type.clear();
        }
    }
    std::vector<std::string> names;
    lua_symbols symbols;
    const auto& rules = lua_completion_rules();
    const auto key = member ? type + (methods ? ":" : ".") : "root";
    if (const auto group = rules.groups.find(key); group != rules.groups.end()) {
        names = group->second;
        for (const auto& name : names) {
            const auto qualified = member ? type + "." + name : name;
            if (const auto it = rules.details.find(qualified); it != rules.details.end())
                symbols[name] = it->second;
        }
    }
    if (!member) {
        auto visible = project;
        for (auto& [name, symbol] : declared_lua_symbols(source, code, start, false))
            visible[name] = std::move(symbol);
        for (auto& [name, symbol] : visible) {
            if (name.starts_with("Globals.")) continue;
            names.push_back(name);
            symbols[name] = std::move(symbol);
        }
    }
    const auto prefix = source.substr(start, cursor - start);
    names.erase(std::remove_if(names.begin(), names.end(), [&](const auto& name) {
        return !std::string_view(name).starts_with(prefix);
    }), names.end());
    if (names.empty()) return std::nullopt;
    std::sort(names.begin(), names.end());
    names.erase(std::unique(names.begin(), names.end()), names.end());
    auto end = cursor;
    while (end < source.size() && identifier(source[end])) ++end;
    return lua_completion{start, end, std::move(names), std::move(type), std::move(symbols)};
}
}
