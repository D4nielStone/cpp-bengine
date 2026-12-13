#include "components/terrain.hpp"
#include "debugging/debug.hpp"
#include "util/vertex.hpp"
#include "loaders/model.hpp"
#include "components/renderer.hpp"
#include "components/physics.hpp"
#include "core/ecs.hpp"
#include <glm/glm.hpp>
#include <iostream>

using namespace COMMONS_NS;

bool terrain::analyze(const rapidjson::Value& value) {
    if(value.HasMember("heightmap") && value["heightmap"].IsString())
        directory = value["heightmap"].GetString();
    if (value.HasMember("procedural") && value["procedural"].IsObject()) {
        const auto& procedural = value["procedural"];
        streaming_enabled = true;
        bubble::procedural_terrain_settings settings;
        if (procedural.HasMember("seed") && procedural["seed"].IsUint()) settings.seed = procedural["seed"].GetUint();
        if (procedural.HasMember("chunk_size") && procedural["chunk_size"].IsInt()) settings.chunk_size = procedural["chunk_size"].GetInt();
        if (procedural.HasMember("load_radius") && procedural["load_radius"].IsInt()) settings.load_radius = procedural["load_radius"].GetInt();
        if (procedural.HasMember("resolution") && procedural["resolution"].IsInt()) settings.resolution = procedural["resolution"].GetInt();
        if (!streamer.configure(settings)) streaming_enabled = false;
        seed = settings.seed;
        chunk_size = settings.chunk_size;
        chunk_load_radius = settings.load_radius;
        chunk_resolution = settings.resolution;
    }
    return true;
}

bool terrain::serialize(rapidjson::Value& value, rapidjson::Document::AllocatorType& allocator) const {
    value.AddMember("heightmap", rapidjson::Value(directory.c_str(), allocator), allocator);
    if (streaming_enabled) {
        rapidjson::Value procedural(rapidjson::kObjectType);
        procedural.AddMember("seed", seed, allocator);
        procedural.AddMember("chunk_size", chunk_size, allocator);
        procedural.AddMember("load_radius", chunk_load_radius, allocator);
        procedural.AddMember("resolution", chunk_resolution, allocator);
        value.AddMember("procedural", procedural, allocator);
    }
    return true;
}

bool terrain::update_stream(float world_x, float world_z) {
    if (!streaming_enabled) return false;
    return streamer.update(world_x, world_z);
}

bool terrain::rebuild_model(model& target) {
    if (!streaming_enabled) return false;
    if (target.meshes.empty()) target.meshes.emplace_back();
    std::vector<vertex> vertices;
    std::vector<unsigned int> indices;
    const int resolution = chunk_resolution;
    for (const auto& [coordinate, chunk] : streamer.chunks()) {
        const unsigned int first = static_cast<unsigned int>(vertices.size());
        const int side = resolution + 1;
        const float origin_x = float(coordinate.x * chunk_size);
        const float origin_z = float(coordinate.z * chunk_size);
        for (int z = 0; z < side; ++z) {
            for (int x = 0; x < side; ++x) {
                const float px = origin_x + float(x) * chunk_size / resolution;
                const float pz = origin_z + float(z) * chunk_size / resolution;
                const float py = chunk.heights[static_cast<std::size_t>(z * side + x)];
                vertices.push_back({{px, py, pz}, {}, {
                    float(x) / resolution,
                    float(z) / resolution
                }});
            }
        }
        for (int z = 0; z < resolution; ++z) {
            for (int x = 0; x < resolution; ++x) {
                const unsigned int a = first + static_cast<unsigned int>(z * side + x);
                const unsigned int b = a + static_cast<unsigned int>(side);
                indices.push_back(a);
                indices.push_back(b);
                indices.push_back(b + 1);
                indices.push_back(a);
                indices.push_back(b + 1);
                indices.push_back(a + 1);
            }
        }
    }
    for (std::size_t i = 0; i < indices.size(); i += 3) {
        const auto& a = vertices[indices[i]].position;
        const auto& b = vertices[indices[i + 1]].position;
        const auto& c = vertices[indices[i + 2]].position;
        const glm::vec3 ab{b.x - a.x, b.y - a.y, b.z - a.z};
        const glm::vec3 ac{c.x - a.x, c.y - a.y, c.z - a.z};
        const glm::vec3 normal = glm::normalize(glm::cross(ab, ac));
        for (const unsigned int index : {indices[i], indices[i + 1], indices[i + 2]})
            vertices[index].normal = vertices[index].normal + bgui::vec3{normal.x, normal.y, normal.z};
    }
    for (auto& vertex : vertices) {
        const glm::vec3 normal{vertex.normal.x, vertex.normal.y, vertex.normal.z};
        const glm::vec3 normalized = glm::length(normal) > 0.f ? glm::normalize(normal) : glm::vec3{0.f, 1.f, 0.f};
        vertex.normal = {normalized.x, normalized.y, normalized.z};
    }
    auto& mesh = target.meshes.front();
    mesh.set_vertices(vertices);
    mesh.set_indices(indices);
    mesh.load();
    return true;
}

bool terrain::update_at(float world_x, float world_z, renderer* visual) {
    if (!streaming_enabled || !visual || !visual->m_modelo) return false;
    if (!update_stream(world_x, world_z)) return false;
    rebuild_model(*visual->m_modelo);
    if (auto owner = reg.lock()) {
        if (auto body = owner->get<physics>(my_object))
            body->setModelo(visual->m_modelo);
    }
    return true;
}

void terrain::gerarHeightMap(unsigned char* data, int width, int height)
{
    heightmap = std::vector<std::vector<float>>(height, std::vector<float>(width));
    for (int j = 0; j < height; j++)
    {
        for (int i = 0; i < width; i++)
        {
            // Cada pixel has 4 bytes (ARGB).
            int indiceARGB = (j * width + i) * 4;
            heightmap[j][i] = data[indiceARGB] / 255.0f;
        }
    }

        std::vector<vertex> vertices;
    std::vector<unsigned int> indices;

    // Criar vértices do terrain
    for (int j = 0; j < height; j++)
    {
        for (int i = 0; i < width; i++)
        {
            vertex v;
            v.position = {i/(float)(width-1), heightmap[j][i], j/(float)(height-1)};
            v.uvcoords = {i / (float)width, j / (float)height};

            vertices.push_back(v);
        }
    }

    // Criar índices para triângulos
    for (int j = 0; j < height - 1; j++)
    {
        for (int i = 0; i < width - 1; i++)
        {
            int topLeft = j * width + i;
            int topRight = topLeft + 1;
            int bottomLeft = (j + 1) * width + i;
            int bottomRight = bottomLeft + 1;

            // Triângulo 1
            indices.push_back(topLeft);
            indices.push_back(bottomLeft);
            indices.push_back(topRight);

            // Triângulo 2
            indices.push_back(topRight);
            indices.push_back(bottomLeft);
            indices.push_back(bottomRight);
        }
    }

    // Inicializar as normais como (0, 0, 0)
    for (auto &v : vertices)
    {
    v.normal = {0.0f, 0.0f, 0.0f};
    }

    // Percorrer os triângulos e calculate as normais das faces
    for (size_t i = 0; i < indices.size(); i += 3)
    {
    int i1 = indices[i];
    int i2 = indices[i + 1];
    int i3 = indices[i + 2];

    glm::vec3 v1 = {vertices[i1].position.x,vertices[i1].position.y,vertices[i1].position.z};
    glm::vec3 v2 = {vertices[i2].position.x,vertices[i2].position.y,vertices[i2].position.z};
    glm::vec3 v3 = {vertices[i3].position.x,vertices[i3].position.y,vertices[i3].position.z};

    glm::vec3 _normal = glm::normalize(glm::cross(v2 - v1, v3 - v1));
    bgui::vec3 normal = {_normal.x, _normal.y, _normal.z};

    // Adicionar a normal ao vértice (antes de normalize no final)
    vertices[i1].normal = vertices[i1].normal + normal;
    vertices[i2].normal = vertices[i2].normal + normal;
    vertices[i3].normal = vertices[i3].normal + normal;
    }

    // Normalizar todas as normais dos vértices
    for (auto &v : vertices)
    {
        v.normal = v.normal / glm::length(glm::vec3(v.normal.x, v.normal.y, v.normal.z));
    }
    // Criar a mesh
    m_mesh.set_vertices(vertices);
    m_mesh.set_indices(indices);
    m_mesh.load(); // Configura VBO, VAO, EBO
}

// Constructor do terrain
terrain::terrain(const std::string &path) : directory(path)
{
    // Carregar image como Heightmap
}

// Método para draw o terrain
void terrain::draw()
{
    m_mesh.draw(m_shader);
}
