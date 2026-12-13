#include "profiling/profiler.hpp"
#include <algorithm>
#include <array>
#include "commons_namespace.hpp"
#include "glad.h"
#include "util/mesh.hpp"
#include "util/material.hpp"
#include "debugging/debug.hpp"
#include "util/vertex.hpp"
#include "systems/render_system.hpp"
#define GLFW_INCLUDE_NONE
#include <GLFW/glfw3.h>

using namespace COMMONS_NS;


mesh::mesh(const std::vector<vertex>& vertices, const std::vector<unsigned int>& indices, const material& material) :
    m_vertices(vertices), m_indices(indices), m_material(std::make_shared<commons::material>(material)) {
    update_bounds();
}

std::vector<vertex> mesh::getVertices() const {
    return m_vertices;
}

std::vector<transform> mesh::getInstances() const {
    std::vector<transform> result(m_instances.size());
    for (std::size_t i=0;i<result.size();++i) {
        result[i]=m_instances[i];
        result[i].reg=m_instances[i].reg;
        result[i].my_object=m_instances[i].my_object;
        result[i].m_usar_target=m_instances[i].m_usar_target;
    }
    return result;
}

std::vector<unsigned int> mesh::getIndices() const  {
    return m_indices;
}

material mesh::getMaterial() const {
    return *m_material;
}

unsigned int mesh::getVertexArray() const {
    return m_VAO;
}

unsigned int mesh::getElementBuffer() const {
    return m_EBO;
}

unsigned int mesh::getVertexBuffer() const {
    return m_VBO;
}

void mesh::update_bounds() {
    m_bounds = {};
    if (m_vertices.empty()) return;
    glm::vec3 low{std::numeric_limits<float>::max()}, high{-low};
    float radius_squared = 0.f;
    for (const auto& vertex : m_vertices) {
        const glm::vec3 p{vertex.position.x, vertex.position.y, vertex.position.z};
        low = glm::min(low, p);
        high = glm::max(high, p);
        radius_squared = std::max(radius_squared, glm::dot(p, p));
    }
    m_bounds.center = (low + high) * .5f;
    m_bounds.half_extent = (high - low) * .5f;
    m_bounds.origin_radius = std::sqrt(radius_squared);
    m_bounds.positive_height = std::max(high.y, 0.f);
}

void mesh::set_vertices(const std::vector<vertex>& v) {
    m_vertices = v;
    update_bounds();
    if (m_loaded && glfwGetCurrentContext()) {
        GLint previous = 0;
        glGetIntegerv(GL_ARRAY_BUFFER_BINDING, &previous);
        glBindBuffer(GL_ARRAY_BUFFER, m_VBO);
        glBufferData(GL_ARRAY_BUFFER, m_vertices.size() * sizeof(vertex), m_vertices.data(), GL_DYNAMIC_DRAW);
        glBindBuffer(GL_ARRAY_BUFFER, previous);
    }
}

void mesh::setInstance(std::size_t index, const transform& pose) {
    auto& target = m_instances.at(index);
    target = pose;
    target.m_usar_target = pose.m_usar_target;
}

void mesh::setInstances(const std::vector<transform>& i) {
    std::vector<transform> copied(i.size());
    for (std::size_t index=0;index<i.size();++index) {
        copied[index]=i[index];
        copied[index].reg=i[index].reg;
        copied[index].my_object=i[index].my_object;
        copied[index].m_usar_target=i[index].m_usar_target;
    }
    m_instances=std::move(copied);
}

bool mesh::set_instance_transform_component(std::size_t instance, instance_transform_member member,
    std::size_t axis, float value) noexcept {
    if (instance >= m_instances.size() || axis >= 3 || !std::isfinite(value)) return false;
    auto& pose = m_instances[instance];
    auto& vector = member == instance_transform_member::position ? pose.position :
        member == instance_transform_member::rotation ? pose.rotation : pose.scale;
    vector[axis] = value;
    return true;
}

void mesh::set_indices(const std::vector<unsigned int>& i) {
    m_indices = i;
    if (m_loaded && glfwGetCurrentContext()) {
        GLint previous = 0;
        glGetIntegerv(GL_ELEMENT_ARRAY_BUFFER_BINDING, &previous);
        glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, m_EBO);
        glBufferData(GL_ELEMENT_ARRAY_BUFFER, m_indices.size() * sizeof(unsigned int),
            m_indices.data(), GL_DYNAMIC_DRAW);
        glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, previous);
    }
}

void mesh::setMaterial(const material& m) {
    m_material = std::make_shared<material>(m);
}

void mesh::setSobreposition(const bool s) {
    m_overlayed = s;
}

void mesh::unload() {
    if(!m_loaded) return;
    debugging::emit(debug, "mesh", "descarregando");
    glDeleteVertexArrays(1, &m_VAO);
    glDeleteBuffers(1, &m_VBO);
    glDeleteBuffers(1, &m_EBO);
    m_loaded = false;
}

/**
 * @brief Carrega os dados do mesh para a GPU
 */
void mesh::load() {
    if(m_loaded || !glad_glGenVertexArrays || !glfwGetCurrentContext()) return;

    glGenVertexArrays(1, &m_VAO);
    glGenBuffers(1, &m_VBO);
    glGenBuffers(1, &m_EBO);

    glBindVertexArray(m_VAO);
    glBindBuffer(GL_ARRAY_BUFFER, m_VBO);

    glBufferData(GL_ARRAY_BUFFER, m_vertices.size() * sizeof(vertex), m_vertices.data(), GL_STATIC_DRAW);

    glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, m_EBO);
    glBufferData(GL_ELEMENT_ARRAY_BUFFER, m_indices.size() * sizeof(unsigned int),
        m_indices.data(), GL_STATIC_DRAW);

    // vertex positions
    glEnableVertexAttribArray(0);
    glVertexAttribPointer(0, 3, GL_FLOAT, GL_FALSE, sizeof(vertex), (void*)0);
    // vertex normals
    glEnableVertexAttribArray(1);
    glVertexAttribPointer(1, 3, GL_FLOAT, GL_FALSE, sizeof(vertex), (void*)offsetof(vertex, normal));
    // vertex texture coords
    glEnableVertexAttribArray(2);
    glVertexAttribPointer(2, 2, GL_FLOAT, GL_FALSE, sizeof(vertex), (void*)offsetof(vertex, uvcoords));

    glBindVertexArray(0);
    m_loaded = true;
}

void mesh::draw(shader& shader) {
    draw(shader, nullptr);
}

void mesh::draw(shader& shader, const glm::mat4* instance_parent, const std::array<glm::vec4,6>* planes, float padding) {
    material_binding binding(*m_material, shader);
    draw_instances(shader, instance_parent, planes, padding);
}

void mesh::draw_instances(shader& shader, const glm::mat4* instance_parent, const std::array<glm::vec4,6>* planes, float padding) const {
    shader.setBool("instance", !m_instances.empty());
    if (m_instances.empty()) {
        draw_geometry();
        return;
    }
    constexpr std::size_t maximum_batch = 128;
    std::array<glm::mat4, maximum_batch> matrices;
    const auto location = shader.uniform_location("transformacoes[0]");
    std::size_t batch_size = maximum_batch;
    if (location >= 0 && shader.uniform_location("transformacoes[127]") < 0) {
        const char* const name = "transformacoes[0]";
        GLuint index = GL_INVALID_INDEX;
        glGetUniformIndices(shader.ID, 1, &name, &index);
        GLint size = 1;
        if (index != GL_INVALID_INDEX)
            glGetActiveUniformsiv(shader.ID, 1, &index, GL_UNIFORM_SIZE, &size);
        batch_size = std::clamp<std::size_t>(size, 1, maximum_batch);
    }
    size_t count=0;
    auto flush=[&] {
        if(location>=0) glUniformMatrix4fv(location,count,GL_FALSE,glm::value_ptr(matrices.front()));
        draw_geometry(count);
        count=0;
    };
    for (const auto& instance:m_instances) {
        auto pose=instance.get_world_model_matrix();
        if(instance_parent) pose=*instance_parent*pose;
        if(planes && location>=0) {
            const glm::vec3 center = glm::vec3(pose * glm::vec4(m_bounds.center, 1.f));
            const auto world_to_local_normal = glm::transpose(glm::mat3(pose));
            if (std::any_of(planes->begin(), planes->end(), [&](glm::vec4 plane) {
                const glm::vec3 normal{plane};
                const float radius = glm::dot(glm::abs(world_to_local_normal * normal), m_bounds.half_extent);
                return glm::dot(normal, center) + plane.w + radius + padding < 0.f;
            })) continue;
        }
        matrices[count++]=pose;
        if(count==batch_size) flush();
    }
    if(count) flush();
}

void mesh::draw_geometry(std::size_t instance_count) const {
    GLint depth_function = GL_LESS;
    if (m_overlayed) {
        glGetIntegerv(GL_DEPTH_FUNC, &depth_function);
        glDepthFunc(GL_ALWAYS);
    }

#if BENGINE_PROFILING
    const auto submitted_instances = m_instances.empty() ? 1 :
        (instance_count ? instance_count : std::min<std::size_t>(128, m_instances.size()));
    bubble::profiler::instance().draw_instanced(m_indices.size() * submitted_instances,
        (m_indices.size() / 3) * submitted_instances, submitted_instances);
#endif
    glBindVertexArray(m_VAO);
    if (m_instances.empty()) {
        glDrawElements(GL_TRIANGLES, m_indices.size(), GL_UNSIGNED_INT, nullptr);
    } else {
        glDrawElementsInstanced(GL_TRIANGLES, m_indices.size(), GL_UNSIGNED_INT, nullptr, instance_count ? instance_count : std::min<std::size_t>(128, m_instances.size()));
    }
    glBindVertexArray(0);

    if (m_overlayed)
        glDepthFunc(depth_function);
}

bool mesh::isLoaded() const {
    return m_loaded;
}

bool mesh::isOverlayed() const {
    return m_overlayed;
}

mesh::~mesh() {
    unload();
}
