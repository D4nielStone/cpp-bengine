#include "cutscene_asset.hpp"

#include "project_file_transaction.hpp"
#include <os/resource_files.hpp>

#include <rapidjson/prettywriter.h>
#include <rapidjson/stringbuffer.h>
#include <algorithm>
#include <cmath>
#include <limits>
#include <set>
#include <stdexcept>
#include <string_view>
#include <tuple>

namespace editor::ui {

std::optional<double> cutscene_property_track::sample(const double time) const {
    if (keys.empty() || !std::isfinite(time)) return {};
    const auto next = std::upper_bound(keys.begin(), keys.end(), time,
        [](double value, const auto& key) { return value < key.time; });
    if (next == keys.begin()) return next->value;
    const auto& previous = *std::prev(next);
    if (next == keys.end() || stepped) return previous.value;
    return std::lerp(previous.value, next->value,
        (time - previous.time) / (next->time - previous.time));
}

void cutscene_property_track::insert(const cutscene_key key) {
    if (!std::isfinite(key.time) || key.time < 0 || !std::isfinite(key.value))
        throw std::invalid_argument("Invalid cutscene keyframe.");
    const auto next = std::lower_bound(keys.begin(), keys.end(), key.time,
        [](const auto& current, double time) { return current.time < time; });
    if (next != keys.end() && next->time == key.time) *next = key;
    else keys.insert(next, key);
}

bool cutscene_asset::analyze(const rapidjson::Value& value) {
    if (!value.IsObject() || !value.HasMember("format") || !value["format"].IsString() ||
        std::string_view(value["format"].GetString(), value["format"].GetStringLength()) != "bubble-cutscene" ||
        !value.HasMember("version") || !value["version"].IsUint() || value["version"].GetUint() != 1 ||
        !value.HasMember("duration") || !value["duration"].IsNumber() ||
        !std::isfinite(value["duration"].GetDouble()) || value["duration"].GetDouble() <= 0 ||
        value["duration"].GetDouble() > 86400 ||
        !value.HasMember("property_tracks") || !value["property_tracks"].IsArray() ||
        value["property_tracks"].Size() > 4096 ||
        !value.HasMember("audio_tracks") || !value["audio_tracks"].IsArray() ||
        value["audio_tracks"].Size() > 4096 ||
        (value.HasMember("restore_on_finish") && !value["restore_on_finish"].IsBool()) ||
        (value.HasMember("object_tracks") && (!value["object_tracks"].IsArray() ||
            value["object_tracks"].Size() > 4096)))
        return false;

    const double next_duration = value["duration"].GetDouble();
    std::vector<cutscene_property_track> next_properties;
    std::vector<cutscene_object_track> next_objects;
    std::set<std::tuple<std::uint32_t, unsigned, std::string>> identities;
    std::set<std::uint32_t> object_ids;
    if (value.HasMember("object_tracks")) {
        for (const auto& track : value["object_tracks"].GetArray()) {
            if (!track.IsObject() || !track.HasMember("entity") || !track["entity"].IsUint() ||
                !track.HasMember("start") || !track["start"].IsNumber() ||
                !track.HasMember("duration") || !track["duration"].IsNumber())
                return false;
            cutscene_object_track entry{track["entity"].GetUint(),
                track["start"].GetDouble(), track["duration"].GetDouble()};
            if (!entry.entity || !std::isfinite(entry.start) || !std::isfinite(entry.duration) ||
                entry.start < 0 || entry.duration <= 0 || entry.start + entry.duration > next_duration ||
                !object_ids.insert(entry.entity).second)
                return false;
            next_objects.push_back(entry);
        }
    }
    for (const auto& track : value["property_tracks"].GetArray()) {
        if (!track.IsObject() || !track.HasMember("entity") || !track["entity"].IsUint() ||
            !track.HasMember("component") || !track["component"].IsUint() ||
            !track.HasMember("property") || !track["property"].IsString() ||
            !track.HasMember("stepped") || !track["stepped"].IsBool() ||
            !track.HasMember("keys") || !track["keys"].IsArray() || track["keys"].Size() > 100000)
            return false;
        const auto entity = track["entity"].GetUint();
        const auto component = track["component"].GetUint();
        std::string property(track["property"].GetString(), track["property"].GetStringLength());
        if (!entity || !component || (component & (component - 1)) ||
            component == commons::component::COMPONENTE_ANIMATION || property.empty() ||
            property.size() > 1024 || property.find('\0') != std::string::npos ||
            !identities.emplace(entity, component, property).second)
            return false;
        cutscene_property_track entry{entity, static_cast<commons::component::mask>(component),
            std::move(property), track["stepped"].GetBool(), {}};
        const auto object = std::find_if(next_objects.begin(), next_objects.end(),
            [entity](const auto& candidate) { return candidate.entity == entity; });
        const double object_start = object == next_objects.end() ? 0. : object->start;
        const double object_end = object == next_objects.end() ? next_duration : object->start + object->duration;
        if (!object_ids.contains(entity)) {
            next_objects.push_back({entity, 0., next_duration});
            object_ids.insert(entity);
        }
        double previous = -1.;
        for (const auto& key : track["keys"].GetArray()) {
            if (!key.IsArray() || key.Size() != 2 || !key[0].IsNumber() || !key[1].IsNumber())
                return false;
            const double time = key[0].GetDouble(), number = key[1].GetDouble();
            if (!std::isfinite(time) || !std::isfinite(number) ||
                std::abs(number) > std::numeric_limits<float>::max() || time < 0 ||
                time <= previous || time > next_duration || time < object_start || time > object_end)
                return false;
            entry.keys.push_back({time, number});
            previous = time;
        }
        next_properties.push_back(std::move(entry));
    }

    std::vector<cutscene_audio_track> next_audio;
    for (const auto& track : value["audio_tracks"].GetArray()) {
        if (!track.IsObject() || !track.HasMember("clip") || !track["clip"].IsString() ||
            !track.HasMember("start") || !track["start"].IsNumber() ||
            !track.HasMember("duration") || !track["duration"].IsNumber() ||
            !track.HasMember("fade_in") || !track["fade_in"].IsNumber() ||
            !track.HasMember("fade_out") || !track["fade_out"].IsNumber() ||
            !track.HasMember("volume") || !track["volume"].IsNumber() ||
            (track.HasMember("entity") && !track["entity"].IsUint()))
            return false;
        cutscene_audio_track entry{
            std::string(track["clip"].GetString(), track["clip"].GetStringLength()),
            track["start"].GetDouble(), track["duration"].GetDouble(),
            track["fade_in"].GetDouble(), track["fade_out"].GetDouble(),
            track["volume"].GetDouble(), track.HasMember("entity") ? track["entity"].GetUint() : 0u};
        if (entry.clip.empty() || entry.clip.size() > 4096 || entry.clip.find('\0') != std::string::npos ||
            !std::isfinite(entry.start) || !std::isfinite(entry.duration) ||
            !std::isfinite(entry.fade_in) || !std::isfinite(entry.fade_out) ||
            !std::isfinite(entry.volume) || entry.start < 0 || entry.duration <= 0 ||
            entry.start + entry.duration > next_duration || entry.fade_in < 0 ||
            entry.fade_out < 0 || entry.fade_in + entry.fade_out > entry.duration ||
            entry.volume < 0 || entry.volume > 1)
            return false;
        const std::filesystem::path clip_path(entry.clip);
        if (clip_path.is_absolute() || std::any_of(clip_path.begin(), clip_path.end(),
            [](const auto& part) { return part == ".."; }))
            return false;
        next_audio.push_back(std::move(entry));
    }
    duration = next_duration;
    property_tracks = std::move(next_properties);
    audio_tracks = std::move(next_audio);
    object_tracks = std::move(next_objects);
    restore_on_finish = value.HasMember("restore_on_finish") && value["restore_on_finish"].GetBool();
    return true;
}

bool cutscene_asset::serialize(rapidjson::Value& value, rapidjson::Document::AllocatorType& allocator) const {
    rapidjson::Value result(rapidjson::kObjectType), properties(rapidjson::kArrayType),
        audio(rapidjson::kArrayType), objects(rapidjson::kArrayType);
    result.AddMember("format", "bubble-cutscene", allocator).AddMember("version", 1, allocator);
    result.AddMember("duration", duration, allocator);
    for (const auto& track : property_tracks) {
        rapidjson::Value item(rapidjson::kObjectType), keys(rapidjson::kArrayType);
        item.AddMember("entity", track.entity, allocator);
        item.AddMember("component", static_cast<unsigned>(track.component), allocator);
        item.AddMember("property", rapidjson::Value(track.property.c_str(), allocator), allocator);
        item.AddMember("stepped", track.stepped, allocator);
        for (const auto& key : track.keys) {
            rapidjson::Value pair(rapidjson::kArrayType);
            pair.PushBack(key.time, allocator).PushBack(key.value, allocator);
            keys.PushBack(pair, allocator);
        }
        item.AddMember("keys", keys, allocator);
        properties.PushBack(item, allocator);
    }
    for (const auto& track : audio_tracks) {
        rapidjson::Value item(rapidjson::kObjectType);
        item.AddMember("clip", rapidjson::Value(track.clip.c_str(), allocator), allocator);
        item.AddMember("start", track.start, allocator);
        item.AddMember("duration", track.duration, allocator);
        item.AddMember("fade_in", track.fade_in, allocator);
        item.AddMember("fade_out", track.fade_out, allocator);
        item.AddMember("volume", track.volume, allocator);
        if (track.entity) item.AddMember("entity", track.entity, allocator);
        audio.PushBack(item, allocator);
    }
    for (const auto& track : object_tracks) {
        rapidjson::Value item(rapidjson::kObjectType);
        item.AddMember("entity", track.entity, allocator);
        item.AddMember("start", track.start, allocator);
        item.AddMember("duration", track.duration, allocator);
        objects.PushBack(item, allocator);
    }
    result.AddMember("property_tracks", properties, allocator);
    result.AddMember("audio_tracks", audio, allocator);
    result.AddMember("object_tracks", objects, allocator);
    result.AddMember("restore_on_finish", restore_on_finish, allocator);
    cutscene_asset checked;
    if (!checked.analyze(result)) return false;
    value = std::move(result);
    return true;
}

std::string cutscene_asset::encode() const {
    rapidjson::Document document(rapidjson::kObjectType);
    if (!serialize(document, document.GetAllocator())) throw std::runtime_error("Invalid cutscene data.");
    rapidjson::StringBuffer buffer;
    rapidjson::PrettyWriter<rapidjson::StringBuffer> writer(buffer);
    if (!document.Accept(writer)) throw std::runtime_error("Could not encode cutscene.");
    return {buffer.GetString(), buffer.GetSize()};
}

std::filesystem::path cutscene_asset_path(const std::filesystem::path& root, const std::string& reference) {
    if (root.empty() || reference.empty() || reference.find('\0') != std::string::npos)
        throw std::runtime_error("Invalid cutscene path.");
    const std::filesystem::path relative(reference);
    if (relative.is_absolute()) throw std::runtime_error("Cutscenes must be inside the open project.");
    const auto normalized_root = std::filesystem::weakly_canonical(root);
    const auto normalized = std::filesystem::weakly_canonical(normalized_root / relative);
    if (normalized.extension() != ".bcutscene")
        throw std::runtime_error("Cutscene files must use .bcutscene.");
    const auto within_root = normalized.lexically_relative(normalized_root);
    if (within_root.empty() || *within_root.begin() == "..")
        throw std::runtime_error("Cutscene path escapes the project directory.");
    return normalized;
}

std::shared_ptr<cutscene_asset> load_cutscene_asset(const std::filesystem::path& path) {
    const auto contents = bgui::resource_files::embedded()
        ? bgui::resource_files::text(path.string()) : project_files::read(path);
    if (contents.size() > 32 * 1024 * 1024) throw std::runtime_error("Cutscene exceeds 32 MiB.");
    rapidjson::Document document;
    document.Parse(contents.data(), contents.size());
    auto result = std::make_shared<cutscene_asset>();
    if (document.HasParseError() || !result->analyze(document))
        throw std::runtime_error("Invalid cutscene: " + path.string());
    result->source_path = path;
    result->source_contents = contents;
    result->saved_definition = result->encode();
    return result;
}

bool save_cutscene_asset(cutscene_asset& asset, std::string& error) {
    try {
        if (asset.source_path.empty()) throw std::runtime_error("Create a cutscene file first.");
        const auto encoded = asset.encode();
        if (!project_files::recover(asset.source_path, error)) return false;
        const bool exists = std::filesystem::exists(asset.source_path);
        if (exists) {
            if (project_files::read(asset.source_path) != asset.source_contents)
                throw std::runtime_error("Cutscene changed on disk; reload it before saving.");
        } else if (!asset.source_contents.empty()) {
            throw std::runtime_error("Cutscene was removed; create another file instead of overwriting it.");
        }
        if (!exists || asset.dirty()) {
            std::filesystem::create_directories(asset.source_path.parent_path());
            if (!project_files::save(asset.source_path, {{asset.source_path, encoded}}, error)) return false;
            asset.source_contents = encoded;
        }
        asset.saved_definition = encoded;
        return true;
    } catch (const std::exception& failure) {
        error = failure.what();
        return false;
    }
}

}
