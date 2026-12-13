#include "procedural/terrain.hpp"
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <limits>

namespace bubble {
namespace {
std::uint32_t hash32(std::uint32_t value) {
    value ^= value >> 16;
    value *= 0x7feb352dU;
    value ^= value >> 15;
    value *= 0x846ca68bU;
    return value ^ (value >> 16);
}

float fade(float value) {
    return value * value * (3.f - 2.f * value);
}
}

procedural_terrain_streamer::procedural_terrain_streamer(procedural_terrain_settings settings) {
    configure(settings);
}

bool procedural_terrain_streamer::configure(procedural_terrain_settings settings) {
    if (settings.chunk_size < 2 || settings.chunk_size > 256 ||
        settings.resolution < 2 || settings.resolution > 64 ||
        settings.load_radius < 0 || settings.load_radius > 32 ||
        settings.unload_radius < settings.load_radius || settings.unload_radius > 64 ||
        !std::isfinite(settings.height_scale) || settings.height_scale < 0.f ||
        settings.height_scale > 10000.f || !std::isfinite(settings.frequency) ||
        settings.frequency <= 0.f || settings.frequency > 1.f ||
        !std::isfinite(settings.foliage_density) || settings.foliage_density < 0.f ||
        settings.foliage_density > 1.f ||
        !std::isfinite(settings.foliage_min_height) ||
        !std::isfinite(settings.foliage_max_slope) ||
        settings.foliage_max_slope < 0.f || settings.foliage_max_slope > 90.f) {
        return false;
    }
    settings_ = settings;
    chunks_.clear();
    return true;
}

procedural_chunk_coordinate procedural_terrain_streamer::chunk_at(
    float world_x, float world_z, int chunk_size
) {
    const auto floor_div = [](float value, int size) {
        const int quotient = static_cast<int>(std::floor(value / size));
        return quotient;
    };
    return {floor_div(world_x, chunk_size), floor_div(world_z, chunk_size)};
}

float procedural_terrain_streamer::hash_noise(float world_x, float world_z) const {
    const int ix = static_cast<int>(std::floor(world_x));
    const int iz = static_cast<int>(std::floor(world_z));
    const float fx = world_x - ix;
    const float fz = world_z - iz;
    auto sample = [&](int x, int z) {
        std::uint32_t value = static_cast<std::uint32_t>(x * 374761393u + z * 668265263u + settings_.seed);
        return static_cast<float>(hash32(value) & 0xffffffu) / 16777215.f * 2.f - 1.f;
    };
    const float sx = fade(fx);
    const float sz = fade(fz);
    const float a = sample(ix, iz);
    const float b = sample(ix + 1, iz);
    const float c = sample(ix, iz + 1);
    const float d = sample(ix + 1, iz + 1);
    const float ab = a + (b - a) * sx;
    const float cd = c + (d - c) * sx;
    return ab + (cd - ab) * sz;
}

float procedural_terrain_streamer::height_at(float world_x, float world_z) const {
    const float x = world_x * settings_.frequency;
    const float z = world_z * settings_.frequency;
    const float broad = hash_noise(x, z);
    const float detail = hash_noise(x * 3.f + 31.7f, z * 3.f - 17.2f) * .25f;
    const float ridge = std::abs(hash_noise(x * .5f - 9.f, z * .5f + 11.f));
    return settings_.height_scale * (broad + detail + ridge * .35f - .15f);
}

float procedural_terrain_streamer::slope_at(float world_x, float world_z) const {
    const float e = std::max(1.f, settings_.chunk_size / float(settings_.resolution));
    const float dx = height_at(world_x + e, world_z) - height_at(world_x - e, world_z);
    const float dz = height_at(world_x, world_z + e) - height_at(world_x, world_z - e);
    return std::atan2(std::sqrt(dx * dx + dz * dz), 2.f * e) * 180.f / std::acos(-1.f);
}

bool procedural_terrain_streamer::foliage_allowed(float world_x, float world_z) const {
    if (settings_.foliage_density <= 0.f) return false;
    if (height_at(world_x, world_z) < settings_.foliage_min_height ||
        slope_at(world_x, world_z) > settings_.foliage_max_slope) return false;
    const std::uint32_t x = static_cast<std::uint32_t>(std::floor(world_x * 1000.f));
    const std::uint32_t z = static_cast<std::uint32_t>(std::floor(world_z * 1000.f));
    std::uint32_t value = hash32(x * 0x1f123bb5U ^ z * 0x5f356495U ^ settings_.seed);
    return (static_cast<float>(value & 0xffffu) / 65535.f) < settings_.foliage_density;
}

bool procedural_terrain_streamer::update(float world_x, float world_z) {
    const auto center = chunk_at(world_x, world_z, settings_.chunk_size);
    bool changed = false;

    for (int dz = -settings_.load_radius; dz <= settings_.load_radius; ++dz) {
        for (int dx = -settings_.load_radius; dx <= settings_.load_radius; ++dx) {
            if (dx * dx + dz * dz > settings_.load_radius * settings_.load_radius) continue;
            procedural_chunk_coordinate coordinate{center.x + dx, center.z + dz};
            if (chunks_.contains(coordinate)) continue;
            procedural_terrain_chunk chunk{coordinate};
            const int side = settings_.resolution + 1;
            chunk.heights.reserve(static_cast<std::size_t>(side * side));
            const float origin_x = float(coordinate.x * settings_.chunk_size);
            const float origin_z = float(coordinate.z * settings_.chunk_size);
            for (int z = 0; z < side; ++z) {
                for (int x = 0; x < side; ++x) {
                    const float px = origin_x + settings_.chunk_size * float(x) / settings_.resolution;
                    const float pz = origin_z + settings_.chunk_size * float(z) / settings_.resolution;
                    chunk.heights.push_back(height_at(px, pz));
                }
            }
            const int vegetation_step = std::max(1, settings_.resolution / 8);
            for (int z = 0; z < settings_.resolution; z += vegetation_step) {
                for (int x = 0; x < settings_.resolution; x += vegetation_step) {
                    const float px = origin_x + settings_.chunk_size * float(x) / settings_.resolution;
                    const float pz = origin_z + settings_.chunk_size * float(z) / settings_.resolution;
                    if (foliage_allowed(px, pz))
                        chunk.vegetation_positions.emplace_back(px, height_at(px, pz), pz);
                }
            }
            chunks_.emplace(coordinate, std::move(chunk));
            changed = true;
        }
    }

    for (auto it = chunks_.begin(); it != chunks_.end();) {
        const int dx = it->first.x - center.x;
        const int dz = it->first.z - center.z;
        if (dx * dx + dz * dz > settings_.unload_radius * settings_.unload_radius) {
            it = chunks_.erase(it);
            changed = true;
        } else {
            ++it;
        }
    }
    return changed;
}
}
