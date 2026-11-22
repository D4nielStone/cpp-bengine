#pragma once
#include <filesystem>
#include <string>

namespace editor {
std::filesystem::path generate_terrain(const std::filesystem::path& directory,
    const std::string& expression, int cells, float size);
}
