#pragma once
#include "distribution_paths.hpp"
#include "project_file_transaction.hpp"

namespace editor::ui {
struct editor_features {
    bool visual_scripting = false;
    bool startup_screen = true;
    bool loading_message = true;
};

inline rapidjson::Document feature_document() {
    const auto path = editor::distribution::user_path("editor-features.json");
    rapidjson::Document value(rapidjson::kObjectType);
    if (std::filesystem::exists(path)) {
        value.Parse(project_files::read(path).c_str());
        if (!value.IsObject()) throw std::runtime_error("Invalid editor-features.json");
    }
    return value;
}

inline editor_features read_editor_features() {
    editor_features features;
    try {
        const auto value = feature_document();
        const auto read = [&](const char* key, bool& setting) {
            if (value.HasMember(key) && value[key].IsBool()) setting = value[key].GetBool();
        };
        read("visual_scripting", features.visual_scripting);
        read("startup_screen", features.startup_screen);
        read("loading_message", features.loading_message);
    } catch (const std::exception&) {}
    return features;
}

inline void save_editor_features(editor_features features) {
    auto value = feature_document();
    const auto set = [&](const char* key, bool enabled) {
        if (value.HasMember(key)) value[key].SetBool(enabled);
        else value.AddMember(rapidjson::Value(key, value.GetAllocator()).Move(),
                             rapidjson::Value(enabled).Move(), value.GetAllocator());
    };
    set("visual_scripting", features.visual_scripting);
    set("startup_screen", features.startup_screen);
    set("loading_message", features.loading_message);
    const auto path = editor::distribution::user_path("editor-features.json");
    project_files::stage({path, project_files::encode(value)});
    project_files::replace(path);
}

inline bool visual_scripting_enabled() { return read_editor_features().visual_scripting; }
inline void save_visual_scripting_enabled(bool enabled) {
    auto features = read_editor_features();
    features.visual_scripting = enabled;
    save_editor_features(features);
}
}
