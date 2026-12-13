#pragma once

#include "commons_namespace.hpp"
#include <cstdint>
#include <functional>
#include <unordered_map>
#include <unordered_set>
#include <vector>
#include <glm/glm.hpp>

namespace bubble {
struct procedural_terrain_settings {
    std::uint32_t seed{138};
    int chunk_size{16};
    int resolution{16};
    int load_radius{3};
    int unload_radius{4};
    float height_scale{8.f};
    float frequency{.06f};
    float foliage_density{.12f};
    float foliage_min_height{.25f};
    float foliage_max_slope{55.f};
};

struct procedural_chunk_coordinate {
    int x{}, z{};
    bool operator==(const procedural_chunk_coordinate&) const = default;
};
}

namespace std {
template<>
struct hash<bubble::procedural_chunk_coordinate> {
    std::size_t operator()(const bubble::procedural_chunk_coordinate& key) const noexcept {
        std::uint64_t x=static_cast<std::uint32_t>(key.x);
        std::uint64_t z=static_cast<std::uint32_t>(key.z);
        x ^= x << 21;
        z ^= z << 35;
        return static_cast<std::size_t>(x ^ (z + 0x9e3779b9U + (x << 6) + (x >> 2)));
    }
};
}

namespace bubble {
struct procedural_terrain_chunk {
    procedural_chunk_coordinate coordinate{};
    std::vector<float> heights;
    std::vector<glm::vec3> vegetation_positions;
};

class procedural_terrain_streamer {
public:
    explicit procedural_terrain_streamer(procedural_terrain_settings settings={});
    bool configure(procedural_terrain_settings settings);
    bool update(float world_x, float world_z);
    float height_at(float world_x, float world_z) const;
    float slope_at(float world_x, float world_z) const;
    bool foliage_allowed(float world_x, float world_z) const;
    const procedural_terrain_settings& settings() const { return settings_; }
    const std::unordered_map<procedural_chunk_coordinate, procedural_terrain_chunk>& chunks() const { return chunks_; }
    std::size_t loaded_chunk_count() const { return chunks_.size(); }
    static procedural_chunk_coordinate chunk_at(float world_x, float world_z, int chunk_size);

private:
    procedural_terrain_settings settings_;
    std::unordered_map<procedural_chunk_coordinate, procedural_terrain_chunk> chunks_;
    float hash_noise(float world_x, float world_z) const;
};
}
