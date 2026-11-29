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
    const fs::path& root, const fs::path& from, const fs::path& to, bool path_value = false,
    bool include_descendants = false, const fs::path& replacement_root = {},
    bool rebase_relative_paths = false) {
    bool changed = false;
    if (value.IsString() && path_value && value.GetStringLength()) {
        const fs::path stored(value.GetString());
        const auto absolute = (stored.is_absolute() ? stored : root / stored).lexically_normal();
        const bool moved_path = absolute == from || (include_descendants && path_inside(absolute, from));
        if (moved_path || (rebase_relative_paths && !stored.is_absolute())) {
            const auto destination = absolute == from ? to : to / absolute.lexically_relative(from);
            const auto mapped = moved_path ? destination : absolute;
            const auto output_root = replacement_root.empty() ? root : replacement_root;
            const auto replacement = stored.is_absolute() ? mapped : mapped.lexically_relative(output_root);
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
            const bool is_path = hud_asset || image_value || path_value || key == "scene" || key == "model" ||
                key == "directory" || key == "scripts" || key == "maps" || key == "file" || key == "material" || key == "path" || key == "vertex_shader" || key == "fragment_shader" || key == "fragment_shaders";
            changed |= rewrite_paths(it->value, allocator, root, from, to, is_path,
                include_descendants, replacement_root, rebase_relative_paths);
        }
    } else if (value.IsArray()) {
        for (auto& item : value.GetArray())
            changed |= rewrite_paths(item, allocator, root, from, to, path_value,
                include_descendants, replacement_root, rebase_relative_paths);
    }
    return changed;
}

inline std::string rewrite_document(const std::string& contents, const fs::path& root,
    const fs::path& from, const fs::path& to, bool include_descendants = false,
    const fs::path& replacement_root = {}, bool rebase_relative_paths = false) {
    rapidjson::Document document;
    document.Parse(contents.c_str());
    if (document.HasParseError())
        throw std::runtime_error("Há um documento de cena/projeto com JSON inválido. Corrija-o antes de mover arquivos.");
    if (!rewrite_paths(document, document.GetAllocator(), root, from, to, false,
        include_descendants, replacement_root, rebase_relative_paths)) return contents;
    return project_files::encode(document);
}

inline fs::path move_to(const fs::path& requested, const fs::path& requested_target,
    const fs::path& project, bool model) {
    const auto root = fs::canonical(project);
    const auto source = editable_file(requested, root);
    const auto directory = fs::canonical(requested_target.parent_path());
    if (!fs::is_directory(directory) || !path_inside(directory, root) ||
        requested_target.filename().empty() || requested_target.filename() == "." ||
        requested_target.filename() == "..")
        throw std::runtime_error("Escolha uma pasta dentro do projeto.");
    const auto target = directory / requested_target.filename();
    if (target == source) return source;
    if (fs::exists(target)) throw std::runtime_error("Já existe um arquivo com esse nome na pasta de destino.");

    struct replacement { fs::path path; std::string before, after; };
    std::vector<replacement> changes;
    bool main_scene_moved = false;
    for (const auto& entry : fs::recursive_directory_iterator(root)) {
        if (!entry.is_regular_file() || entry.is_symlink()) continue;
        const bool native=entry.path().extension()==".bmodel" || entry.path().extension()==".bmat" || entry.path().extension()==".bobject";
        if (!scene_document(entry.path()) && !native) continue;
        const auto before = project_files::read(entry.path());
        const auto after = rewrite_document(before, native ? entry.path().parent_path() : root, source, target);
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

inline fs::path move_directory_to(const fs::path& requested, const fs::path& requested_target,
    const fs::path& project) {
    const auto root = fs::canonical(project);
    const auto source = fs::canonical(requested);
    if (!path_inside(source, root) || source == root || !fs::is_directory(source) ||
        fs::is_symlink(requested) || source.filename().string().starts_with('.'))
        throw std::runtime_error("Escolha uma pasta visível dentro do projeto.");

    const auto directory = fs::canonical(requested_target.parent_path());
    if (!fs::is_directory(directory) || !path_inside(directory, root) ||
        requested_target.filename().empty() || requested_target.filename() == "." ||
        requested_target.filename() == "..")
        throw std::runtime_error("Escolha uma pasta de destino dentro do projeto.");
    const auto target = directory / requested_target.filename();
    if (target == source) return source;
    if (path_inside(directory, source))
        throw std::runtime_error("Uma pasta não pode ser movida para dentro dela mesma.");
    if (fs::exists(target))
        throw std::runtime_error("Já existe uma pasta ou arquivo com esse nome no destino.");

    for (fs::recursive_directory_iterator it(source), end; it != end; ++it) {
        std::error_code error;
        if (it->is_symlink(error) || error)
            throw std::runtime_error("Não é possível mover uma pasta que contenha links simbólicos.");
    }

    struct replacement { fs::path path, staged_at; std::string before, after; };
    std::vector<replacement> changes;
    for (fs::recursive_directory_iterator it(root), end; it != end; ++it) {
        if (it->is_symlink() || !it->is_regular_file()) continue;
        const auto path = it->path();
        const bool native = path.extension() == ".bmodel" || path.extension() == ".bmat" ||
            path.extension() == ".bobject";
        if (!scene_document(path) && !native) continue;
        const auto before = project_files::read(path);
        const bool inside_source = path_inside(path, source);
        const auto new_path = inside_source ? target / path.lexically_relative(source) : path;
        const auto old_base = native ? path.parent_path() : root;
        const auto new_base = native ? new_path.parent_path() : root;
        const auto after = rewrite_document(before, old_base, source, target, true,
            new_base, inside_source && native);
        if (before != after) changes.push_back({new_path, path, before, after});
    }

    const auto marker = root / ".bengine-main-scene";
    const bool marker_exists = fs::exists(marker);
    const auto old_marker = marker_exists ? project_files::read(marker) : std::string{};
    std::istringstream marker_input(old_marker);
    std::string marker_value;
    std::getline(marker_input, marker_value);
    const auto marker_scene = marker_value.empty() ? fs::path{} : (root / marker_value).lexically_normal();
    if (!marker_scene.empty() && path_inside(marker_scene, source))
        changes.push_back({marker, marker, old_marker,
            (target / marker_scene.lexically_relative(source)).lexically_relative(root).generic_string() + "\n"});

    std::vector<fs::path> temporaries;
    std::size_t replaced = 0;
    bool renamed = false;
    try {
        for (const auto& change : changes) {
            const auto temporary = project_files::temporary_path(change.staged_at);
            if (fs::exists(fs::symlink_status(temporary)))
                throw std::runtime_error("Já existe uma gravação temporária pendente: " + temporary.string());
            temporaries.push_back(temporary);
            project_files::stage({change.staged_at, change.after});
        }
        fs::rename(source, target);
        renamed = true;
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
        if (renamed) fs::rename(target, source);
        std::error_code ignored;
        for (const auto& temporary : temporaries) fs::remove(temporary, ignored);
        std::rethrow_exception(failure);
    }
    return target;
}

inline fs::path move_directory(const fs::path& requested, const fs::path& folder,
    const fs::path& project) {
    return move_directory_to(requested, folder / requested.filename(), project);
}

inline void erase(const fs::path& requested, const fs::path& project) {
    const auto source = editable_file(requested, project);
    if (!fs::remove(source)) throw std::runtime_error("O arquivo não foi encontrado.");
}
}
}
