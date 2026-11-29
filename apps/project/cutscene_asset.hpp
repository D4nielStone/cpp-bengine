#pragma once

#include "components/component.hpp"

#include <filesystem>
#include <memory>
#include <optional>
#include <string>
#include <vector>

namespace editor::ui {

struct cutscene_key {
    double time{}, value{};
    bool operator==(const cutscene_key&) const = default;
};

struct cutscene_property_track {
    std::uint32_t entity{};
    commons::component::mask component{commons::component::COMPONENTE_NONE};
    std::string property;
    bool stepped{};
    std::vector<cutscene_key> keys;
    bool operator==(const cutscene_property_track&) const = default;
    std::optional<double> sample(double time) const;
    void insert(cutscene_key key);
};

struct cutscene_audio_track {
    std::string clip;
    double start{}, duration{1.}, fade_in{}, fade_out{};
    double volume{1.};
    std::uint32_t entity{};
    bool operator==(const cutscene_audio_track&) const = default;
};

struct cutscene_object_track {
    std::uint32_t entity{};
    double start{}, duration{5.};
    bool operator==(const cutscene_object_track&) const = default;
};

struct cutscene_asset {
    double duration{5.};
    std::vector<cutscene_property_track> property_tracks;
    std::vector<cutscene_audio_track> audio_tracks;
    std::vector<cutscene_object_track> object_tracks;
    bool restore_on_finish{};
    std::filesystem::path source_path;
    std::string source_contents, saved_definition;

    bool analyze(const rapidjson::Value& value);
    bool serialize(rapidjson::Value& value, rapidjson::Document::AllocatorType& allocator) const;
    void assign_definition(const cutscene_asset& value) {
        duration = value.duration;
        property_tracks = value.property_tracks;
        audio_tracks = value.audio_tracks;
        object_tracks = value.object_tracks;
        restore_on_finish = value.restore_on_finish;
    }
    std::string encode() const;
    bool dirty() const { return encode() != saved_definition; }
};

std::filesystem::path cutscene_asset_path(const std::filesystem::path& root, const std::string& reference);
std::shared_ptr<cutscene_asset> load_cutscene_asset(const std::filesystem::path& path);
bool save_cutscene_asset(cutscene_asset& asset, std::string& error);

}
