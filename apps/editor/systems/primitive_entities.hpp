#pragma once
#include "editor_context.hpp"
#include "components/renderer.hpp"
#include "primitive_catalog.hpp"
#include "loaders/editable_model.hpp"
#include <functional>
#include <filesystem>
#include <stdexcept>

namespace editor::ui {
using primitive_loader = std::function<std::unique_ptr<commons::model>(const std::filesystem::path&)>;

inline std::filesystem::path instantiate_primitive_asset(
    const std::filesystem::path& source,
    const std::filesystem::path& project_root,
    std::uint32_t entity_id,
    std::string& error
) {
    if (project_root.empty())
        throw std::runtime_error("Crie ou abra um projeto antes de adicionar uma primitiva.");
    const auto destination = std::filesystem::absolute(project_root) / "assets" / "models" /
        (source.stem().string() + "-" + std::to_string(entity_id) + ".bmodel");
    std::filesystem::create_directories(destination.parent_path());
    if (std::filesystem::is_regular_file(destination))
        return destination.lexically_normal();

    commons::editable_model_data data;
    if (!commons::load_editable_model(source, data, error))
        throw std::runtime_error(error);

    const auto source_materials = source.parent_path() / (source.stem().string() + ".materials");
    const auto destination_materials = destination.parent_path() /
        (destination.stem().string() + ".materials");
    if (std::filesystem::is_directory(source_materials)) {
        std::filesystem::create_directories(destination_materials);
        for (const auto& entry : std::filesystem::recursive_directory_iterator(source_materials)) {
            if (!entry.is_regular_file()) continue;
            const auto relative = entry.path().lexically_relative(source_materials);
            const auto copied = destination_materials / relative;
            std::filesystem::create_directories(copied.parent_path());
            if (!std::filesystem::exists(copied))
                std::filesystem::copy_file(entry.path(), copied);
        }
    }

    for (auto& mesh : data.meshes) {
        if (mesh.material_path.empty()) continue;
        const std::filesystem::path reference(mesh.material_path);
        const auto source_material = reference.is_absolute()
            ? reference : source.parent_path() / reference;
        if (!std::filesystem::is_regular_file(source_material)) continue;
        std::filesystem::create_directories(destination_materials);
        const auto copied = destination_materials / source_material.filename();
        if (!std::filesystem::exists(copied))
            std::filesystem::copy_file(source_material, copied);
        mesh.material_path = copied.lexically_relative(destination.parent_path()).generic_string();
    }

    if (!commons::save_editable_model(destination, data, error))
        throw std::runtime_error(error);
    return destination.lexically_normal();
}

inline std::optional<editor_context::entity_id> create_primitive_entity(
    const std::shared_ptr<editor_context>& context, size_t index,
    const primitive_loader& loader = [](const auto& path) { return std::make_unique<commons::model>(path.string()); }) {
    if (!context || !context->registry || context->is_playing || index >= primitive_entities.size()) return std::nullopt;
    const auto& primitive = primitive_entities[index];
    auto entity = context->registry->create();
    try {
        const auto source = std::filesystem::path(COMMONS_MODEL_ASSET_DIR) / primitive.asset;
        std::string error;
        const auto destination = instantiate_primitive_asset(source, context->project_root, entity.id, error);
        auto geometry = loader(destination);
        if (!geometry || geometry->meshes.empty()) throw std::runtime_error("Não foi possível carregar o modelo primitivo.");
        context->registry->add<commons::renderer>(entity, geometry.get());
        geometry.release();
        context->entity_names[entity.id] = primitive.name;
        context->registry->entity_names[entity.id] = primitive.name;
        context->record_entity_creation(entity.id);
        context->selected_entity = entity.id;
    } catch (...) { context->registry->remove(entity.id); context->entity_names.erase(entity.id); throw; }
    return entity.id;
}
}
