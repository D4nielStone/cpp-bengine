#pragma once
#include <array>
#include <cstdint>
#include <optional>
#include <vector>
#include <glm/glm.hpp>
#include <rapidjson/document.h>
#include "commons_namespace.hpp"

namespace COMMONS_NS { class mesh; class shader; }
namespace bubble {
struct foliage_settings {
    float width{32}, depth{32}, chunk_size{8}, density{16};
    float near_distance{8}, middle_distance{20}, far_distance{45}, transition{3};
    float shadow_distance{20}, wind{.25f}, recovery{1.5f}, radius{.75f};
    float min_scale{.7f}, max_scale{1.3f};
    std::uint32_t seed{1}, player{0};
    // Mesh indices are species. Each species reuses its model material.
    std::vector<std::uint32_t> species{0};
    std::vector<std::uint32_t> lod1, lod2;
    std::vector<float> heights;
    float ground_height(float x,float z) const;
    bool valid() const;
    bool operator==(const foliage_settings&) const = default;
    bool analyze(const rapidjson::Value&);
    void serialize(rapidjson::Value&, rapidjson::Document::AllocatorType&) const;
};
struct foliage_instance { glm::vec4 position_yaw, scale_tint; };
struct foliage_chunk {
    glm::vec3 center{};
    float radius{};
    std::uint32_t species{}, first{}, count{};
};
class foliage {
public:
    static constexpr std::size_t instance_limit = 1000000;
    static constexpr std::size_t chunk_limit = 16384;
    foliage() = default;
    ~foliage();
    foliage(const foliage&) = delete;
    foliage& operator=(const foliage&) = delete;
    const foliage_settings& settings() const { return settings_; }
    bool configure(const foliage_settings&);
    const std::vector<foliage_instance>& instances() const { return instances_; }
    const std::vector<foliage_chunk>& chunks() const { return chunks_; }
    static float density_at(float distance, const foliage_settings&);
    void release_graphics_resources();
    void prepare(double time, const std::optional<glm::vec3>& local_player);
    void draw(commons::mesh&, std::size_t mesh_index, commons::shader&,
        const glm::mat4& parent, const glm::mat4& clip, const glm::vec3& eye, bool shadow);
private:
    foliage_settings settings_;
    std::vector<foliage_instance> instances_;
    std::vector<foliage_chunk> chunks_;
    unsigned buffer_{}, buffer_texture_{}, textures_[2]{}, framebuffer_{}, fullscreen_vao_{};
    void* context_{};
    unsigned current_{};
    bool dirty_{true};
    double time_{-1};
    std::optional<glm::vec3> previous_player_;
};
}
