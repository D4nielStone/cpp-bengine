#pragma once
#include "asset_import.hpp"
#include "util/texture.hpp"
#include "project_file_transaction.hpp"
#include <sstream>
#include <exception>
#include <string_view>

namespace editor::ui {
namespace asset_files {
namespace fs = std::filesystem;

// Returns the canonical path of a file inside the project, or throws an exception if the file is not editable.
inline fs::path editable_file(const fs::path& requested, const fs::path& project) {
    const auto root = fs::canonical(project);
    const auto source = fs::canonical(requested);
    if (!path_inside(source, root) || !fs::is_regular_file(source) || fs::is_symlink(requested))
        throw std::runtime_error("Escolha um arquivo dentro do projeto.");
    if (source.extension() == ".bengine" || source.filename().string().starts_with('.'))
        throw std::runtime_error("O arquivo de configuração do projeto não pode ser movido ou excluído.");
    return source;
}

// Returns true if the path is a scene document (".scene", ".world" or ".bengine").
inline bool scene_document(const fs::path& path) {
    const auto ext = path.extension().string();
    return ext == ".scene" || ext == ".world" || ext == ".bengine";
}

// Rewrites all paths in a JSON document, returning true if any changes were made.
inline bool rewrite_paths(rapidjson::Value& value, rapidjson::Document::AllocatorType& allocator,
    const fs::path& root, const fs::path& from, const fs::path& to,
    bool path_value = false, std::string_view owner = {}) {
    bool changed = false;
    if (value.IsString() && path_value && value.GetStringLength()) {
        const fs::path stored(value.GetString());
        const auto absolute = (stored.is_absolute() ? stored : root / stored).lexically_normal();
        if (absolute == from) {
            const auto replacement = to.empty() ? fs::path{} :
                (stored.is_absolute() ? to : to.lexically_relative(root));
            value.SetString(replacement.generic_string().c_str(), allocator);
            return true;
        }
    } else if (value.IsObject()) {
        for (auto it = value.MemberBegin(); it != value.MemberEnd(); ++it) {
            const std::string_view key(it->name.GetString(), it->name.GetStringLength());
            const bool image_value = key == "value" && value.HasMember("type") &&
                value["type"].IsString() && std::string_view(value["type"].GetString()) == "image";
            const bool hud_asset = (key=="font" || key=="image" || key=="shader") &&
                value.HasMember("kind") && value["kind"].IsString() &&
                value.HasMember("parent") && value["parent"].IsInt();
            const bool clip = key == "clip" &&
                (owner == "sound_player" || owner == "animation" || owner == "audio_tracks");
            const bool is_path = hud_asset || image_value || path_value || clip ||
                key == "scene" || key == "model" || key == "directory" || key == "scripts" ||
                key == "maps" || key == "file" || key == "material" || key == "path" ||
                key == "uri" || key == "vertex_shader" || key == "fragment_shader" ||
                key == "fragment_shaders";
            changed |= rewrite_paths(it->value, allocator, root, from, to, is_path, key);
        }
    } else if (value.IsArray()) {
        for (auto& item : value.GetArray())
            changed |= rewrite_paths(item, allocator, root, from, to, path_value, owner);
    }
    return changed;
}

inline void remove_empty_asset_components(rapidjson::Value& document) {
    if (document.IsObject() && document.HasMember("entities") && document["entities"].IsArray()) {
        for (auto& entity : document["entities"].GetArray()) {
            if (!entity.IsObject() || !entity.HasMember("components") || !entity["components"].IsObject())
                continue;
            auto& components = entity["components"];
            if (components.HasMember("renderer") && components["renderer"].IsObject() &&
                components["renderer"].HasMember("model") && components["renderer"]["model"].IsString() &&
                components["renderer"]["model"].GetStringLength() == 0)
                components.RemoveMember("renderer");
            if (components.HasMember("code") && components["code"].IsObject() &&
                components["code"].HasMember("directory") && components["code"]["directory"].IsString() &&
                components["code"]["directory"].GetStringLength() == 0)
                components.RemoveMember("code");
            if (components.HasMember("animation") && components["animation"].IsObject() &&
                components["animation"].HasMember("clip") && components["animation"]["clip"].IsString() &&
                components["animation"]["clip"].GetStringLength() == 0 &&
                !components["animation"].HasMember("tracks"))
                components.RemoveMember("animation");
            if (components.HasMember("camera") && components["camera"].IsObject() &&
                components["camera"].HasMember("post_processing") &&
                components["camera"]["post_processing"].IsObject() &&
                components["camera"]["post_processing"].HasMember("fragment_shaders") &&
                components["camera"]["post_processing"]["fragment_shaders"].IsArray()) {
                auto& shaders = components["camera"]["post_processing"]["fragment_shaders"];
                for (auto it = shaders.Begin(); it != shaders.End();) {
                    if (it->IsString() && it->GetStringLength() == 0) it = shaders.Erase(it);
                    else ++it;
                }
            }
            if (components.HasMember("renderer") && components["renderer"].IsObject() &&
                components["renderer"].HasMember("materials") && components["renderer"]["materials"].IsArray()) {
                for (auto& material : components["renderer"]["materials"].GetArray()) {
                    if (material.IsObject() && material.HasMember("file") && material["file"].IsString() &&
                        material["file"].GetStringLength() == 0)
                        material.RemoveMember("file");
                    if (material.IsObject() && material.HasMember("maps") && material["maps"].IsObject()) {
                        auto& maps = material["maps"];
                        for (auto it = maps.MemberBegin(); it != maps.MemberEnd();) {
                            if (it->value.IsString() && it->value.GetStringLength() == 0)
                                it = maps.EraseMember(it);
                            else
                                ++it;
                        }
                    }
                }
            }
            if (components.HasMember("code") && components["code"].IsObject() &&
                components["code"].HasMember("scripts") && components["code"]["scripts"].IsArray()) {
                auto& code = components["code"];
                auto& scripts = code["scripts"];
                auto properties = code.HasMember("script_properties") && code["script_properties"].IsArray()
                    ? &code["script_properties"] : nullptr;
                for (rapidjson::SizeType index = scripts.Size(); index > 0; --index) {
                    const auto current = index - 1;
                    if (!scripts[current].IsString() || scripts[current].GetStringLength() != 0) continue;
                    scripts.Erase(scripts.Begin() + current);
                    if (properties && current < properties->Size())
                        properties->Erase(properties->Begin() + current);
                }
            }
        }
    }
    if (document.IsObject() && document.HasMember("audio_tracks") && document["audio_tracks"].IsArray()) {
        auto& tracks = document["audio_tracks"];
        for (auto it = tracks.Begin(); it != tracks.End();) {
            if (it->IsObject() && it->HasMember("clip") && (*it)["clip"].IsString() &&
                (*it)["clip"].GetStringLength() == 0)
                it = tracks.Erase(it);
            else
                ++it;
        }
    }
}

inline std::string rewrite_text_document(const std::string& contents, const fs::path& root,
    const fs::path& from, const fs::path& to) {
    std::istringstream input(contents);
    std::ostringstream output;
    std::string line;
    bool changed = false;
    bool first = true;
    const auto resolved = [&](const std::string& reference) {
        const fs::path path(reference);
        return (path.is_absolute() ? path : root / path).lexically_normal();
    };
    while (std::getline(input, line)) {
        std::istringstream words(line);
        std::vector<std::string> tokens;
        std::string token;
        while (words >> token) tokens.push_back(token);
        std::string replacement = line;
        if (!tokens.empty() && tokens[0] == "mtllib") {
            std::vector<std::string> libraries;
            for (std::size_t index = 1; index < tokens.size(); ++index) {
                if (resolved(tokens[index]) == from) {
                    changed = true;
                    if (!to.empty()) libraries.push_back(to.lexically_relative(root).generic_string());
                } else libraries.push_back(tokens[index]);
            }
            if (libraries.size() != tokens.size() - 1) {
                replacement.clear();
                if (!libraries.empty()) {
                    replacement = "mtllib";
                    for (const auto& library : libraries) replacement += " " + library;
                }
            } else if (changed && std::any_of(tokens.begin() + 1, tokens.end(),
                [&](const auto& library) { return resolved(library) == from; })) {
                replacement = "mtllib";
                for (const auto& library : libraries) replacement += " " + library;
            }
        } else if (tokens.size() > 1 &&
            (tokens[0].starts_with("map_") || tokens[0] == "bump" ||
             tokens[0] == "norm" || tokens[0] == "disp" || tokens[0] == "decal" ||
             tokens[0] == "refl")) {
            for (std::size_t index = 1; index < tokens.size(); ++index) {
                std::string reference = tokens[index];
                for (std::size_t suffix = index + 1; suffix < tokens.size(); ++suffix)
                    reference += " " + tokens[suffix];
                if (resolved(reference) != from) continue;
                changed = true;
                if (to.empty()) {
                    replacement.clear();
                } else {
                    replacement.clear();
                    for (std::size_t prefix = 0; prefix < index; ++prefix)
                        replacement += (prefix ? " " : "") + tokens[prefix];
                    if (!replacement.empty()) replacement += " ";
                    replacement += to.lexically_relative(root).generic_string();
                }
                break;
            }
        }
        if (!first) output << '\n';
        first = false;
        output << replacement;
    }
    if (!changed) return contents;
    if (contents.ends_with('\n')) output << '\n';
    return output.str();
}

inline std::string rewrite_document(const std::string& contents, const fs::path& root,
    const fs::path& from, const fs::path& to) {
    rapidjson::Document document;
    document.Parse(contents.c_str());
    if (document.HasParseError())
        throw std::runtime_error("Há um documento de projeto/asset com JSON inválido. Corrija-o antes de alterar arquivos.");
    if (!rewrite_paths(document, document.GetAllocator(), root, from, to)) return contents;
    if (to.empty()) remove_empty_asset_components(document);
    return project_files::encode(document);
}

inline bool reference_document(const fs::path& path) {
    const auto extension = path.extension().string();
    return scene_document(path) || extension == ".bmodel" || extension == ".bmat" ||
        extension == ".bobject" || extension == ".bcutscene" || extension == ".gltf" ||
        extension == ".obj" || extension == ".mtl";
}

inline fs::path reference_root(const fs::path& document, const fs::path& project_root) {
    const auto extension = document.extension().string();
    return extension == ".bmodel" || extension == ".bmat" || extension == ".bobject"
        || extension == ".gltf" || extension == ".obj" || extension == ".mtl"
        ? document.parent_path() : project_root;
}

inline std::string rewrite_reference_document(const std::string& contents, const fs::path& path,
    const fs::path& project_root, const fs::path& from, const fs::path& to) {
    const auto extension = path.extension().string();
    if (extension == ".obj" || extension == ".mtl")
        return rewrite_text_document(contents, path.parent_path(), from, to);
    return rewrite_document(contents, reference_root(path, project_root), from, to);
}

inline fs::path move_to(const fs::path& requested, const fs::path& requested_target,
    const fs::path& project, bool model) {
    const auto root = fs::canonical(project);
    const auto source = editable_file(requested, root);
    const auto directory = fs::canonical(requested_target.parent_path());
    if (!fs::is_directory(directory) || !path_inside(directory, root) ||
        requested_target.filename().empty() || requested_target.filename().string().starts_with('.'))
        throw std::runtime_error("Escolha um nome e uma pasta dentro do projeto.");
    const auto target = directory / requested_target.filename();
    if (target == source) return source;
    if (fs::exists(target)) throw std::runtime_error("Já existe um arquivo com esse nome na pasta de destino.");

    struct replacement { fs::path path; std::string before, after; };
    std::vector<replacement> changes;
    bool main_scene_moved = false;
    for (const auto& entry : fs::recursive_directory_iterator(root)) {
        if (!entry.is_regular_file() || entry.is_symlink()) continue;
        if (!reference_document(entry.path())) continue;
        const auto before = project_files::read(entry.path());
        const auto after = rewrite_reference_document(before, entry.path(), root, source, target);
        if (before != after) {
            changes.push_back({entry.path() == source ? target : entry.path(), before, after});
            main_scene_moved |= entry.path().extension() == ".bengine" && scene_document(source);
        }
    }
    const auto marker = root / ".bengine-main-scene";
    const bool marker_exists = fs::exists(marker);
    const auto old_marker = marker_exists ? project_files::read(marker) : std::string{};
    std::istringstream marker_input(old_marker);
    std::string marker_value;
    std::getline(marker_input, marker_value);
    const bool update_marker = main_scene_moved ||
        (!marker_value.empty() && (root / marker_value).lexically_normal() == source);
    if (update_marker) changes.push_back({marker, old_marker, target.lexically_relative(root).generic_string() + "\n"});

    const auto dependencies = asset_dependencies(source, model);
    const auto resolution = commons::texture_resolution_path(source);
    const auto target_resolution = commons::texture_resolution_path(target);
    const bool has_resolution = fs::is_regular_file(resolution);
    if (has_resolution && fs::exists(fs::symlink_status(target_resolution)))
        throw std::runtime_error("Já existe uma configuração de resolução no destino.");
    std::vector<fs::path> copied, temporaries;
    bool renamed = false;
    bool resolution_moved = false;
    std::size_t replaced = 0;
    try {
        for (const auto& dependency : dependencies) {
            if (dependency == source) continue;
            const auto copy = (directory / dependency.lexically_relative(source.parent_path())).lexically_normal();
            if (!path_inside(copy, root))
                throw std::runtime_error("Uma dependência do modelo sairia da pasta do projeto.");
            if (copy == dependency) continue;
            if (fs::exists(copy)) {
                std::ifstream before(dependency, std::ios::binary), existing(copy, std::ios::binary);
                if (before && existing && fs::is_regular_file(copy) && fs::file_size(copy) == fs::file_size(dependency) &&
                    std::equal(std::istreambuf_iterator<char>(before), std::istreambuf_iterator<char>(),
                        std::istreambuf_iterator<char>(existing))) continue;
                throw std::runtime_error("Uma dependência do modelo já existe no destino: " + copy.filename().string());
            }
            fs::create_directories(copy.parent_path());
            if (!path_inside(fs::canonical(copy.parent_path()), root))
                throw std::runtime_error("Uma dependência aponta para fora do projeto.");
            fs::copy_file(dependency, copy);
            copied.push_back(copy);
        }
        for (const auto& change : changes) {
            const auto temporary = project_files::temporary_path(change.path);
            if (fs::exists(fs::symlink_status(temporary)))
                throw std::runtime_error("Já existe uma gravação temporária pendente: " + temporary.string());
            temporaries.push_back(temporary);
            project_files::stage({change.path, change.after});
        }
        fs::rename(source, target);
        renamed = true;
        if (has_resolution) {
            fs::rename(resolution, target_resolution);
            resolution_moved = true;
        }
        for (const auto& change : changes) {
            project_files::replace(change.path);
            ++replaced;
        }
    } catch (...) {
        const auto failure = std::current_exception();
        for (std::size_t i = 0; i < replaced; ++i) {
            const auto& change = changes[i];
            if (change.path == marker && !marker_exists) fs::remove(marker);
            else { project_files::stage({change.path, change.before}); project_files::replace(change.path); }
        }
        if (resolution_moved) fs::rename(target_resolution, resolution);
        if (renamed) fs::rename(target, source);
        std::error_code ignored;
        for (const auto& copy : copied) fs::remove(copy, ignored);
        for (const auto& temporary : temporaries) fs::remove(temporary, ignored);
        std::rethrow_exception(failure);
    }
    return target;
}

inline fs::path move(const fs::path& requested, const fs::path& folder,
    const fs::path& project, bool model) {
    return move_to(requested, folder / requested.filename(), project, model);
}

inline void erase(const fs::path& requested, const fs::path& project) {
    const auto source = editable_file(requested, project);
    const auto root = fs::canonical(project);
    struct replacement { fs::path path; std::string before, after; };
    std::vector<replacement> changes;
    for (const auto& entry : fs::recursive_directory_iterator(root)) {
        if (!entry.is_regular_file() || entry.is_symlink() || entry.path() == source ||
            !reference_document(entry.path())) continue;
        const auto before = project_files::read(entry.path());
        const auto after = rewrite_reference_document(before, entry.path(), root, source, {});
        if (before != after) changes.push_back({entry.path(), before, after});
    }
    std::vector<fs::path> temporaries;
    std::size_t replaced = 0;
    try {
        for (const auto& change : changes) {
            const auto temporary = project_files::temporary_path(change.path);
            if (fs::exists(fs::symlink_status(temporary)))
                throw std::runtime_error("Já existe uma gravação temporária pendente: " + temporary.string());
            temporaries.push_back(temporary);
            project_files::stage({change.path, change.after});
        }
        for (const auto& change : changes) {
            project_files::replace(change.path);
            ++replaced;
        }
        if (!fs::remove(source)) throw std::runtime_error("O arquivo não foi encontrado.");
    } catch (...) {
        const auto failure = std::current_exception();
        for (std::size_t index = 0; index < replaced; ++index) {
            const auto& change = changes[index];
            project_files::stage({change.path, change.before});
            project_files::replace(change.path);
        }
        for (const auto& temporary : temporaries) {
            std::error_code ignored;
            fs::remove(temporary, ignored);
        }
        std::rethrow_exception(failure);
    }
}
}
}
