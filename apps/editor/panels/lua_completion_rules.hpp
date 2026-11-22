#pragma once

#include "lua_symbols.hpp"
#include "../core/distribution_paths.hpp"
#include <rapidjson/document.h>
#include <fstream>
#include <iterator>

namespace editor::ui {
struct lua_rule_catalog {
    std::map<std::string, std::vector<std::string>> groups;
    std::map<std::string, std::string> components;
    lua_symbols details;
};

inline const lua_rule_catalog& lua_completion_rules() {
    static const auto catalog = [] {
        lua_rule_catalog result;
#ifdef COMMONS_ASSET_DIR
        const auto path = distribution::path("assets/lua/completion.json", COMMONS_ASSET_DIR "/lua/completion.json");
#else
        const auto path = distribution::path("assets/lua/completion.json", "commons/assets/lua/completion.json");
#endif
        std::ifstream file(path);
        const std::string json{std::istreambuf_iterator<char>(file), {}};
        rapidjson::Document rules;
        rules.Parse(json.c_str());
        if (!rules.IsObject()) return result;
        auto add = [&](const char* key, const rapidjson::Value& names) {
            if (names.IsArray()) for (const auto& name : names.GetArray())
                if (name.IsString()) result.groups[key].emplace_back(name.GetString());
        };
        if (rules.HasMember("root")) add("root", rules["root"]);
        if (rules.HasMember("members") && rules["members"].IsObject())
            for (const auto& group : rules["members"].GetObject()) add(group.name.GetString(), group.value);
        if (rules.HasMember("components") && rules["components"].IsObject())
            for (const auto& entry : rules["components"].GetObject())
                if (entry.value.IsString()) result.components.emplace(entry.name.GetString(), entry.value.GetString());
        if (rules.HasMember("details") && rules["details"].IsObject()) {
            for (const auto& entry : rules["details"].GetObject()) {
                if (!entry.value.IsObject()) continue;
                auto field = [&](const char* key) -> std::string {
                    return entry.value.HasMember(key) && entry.value[key].IsString() ? entry.value[key].GetString() : "";
                };
                result.details[entry.name.GetString()] = {field("kind"), field("detail"), field("description")};
            }
        }
        return result;
    }();
    return catalog;
}
}
