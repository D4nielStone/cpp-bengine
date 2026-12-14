#include "components/transform.hpp"
#include "core/ecs.hpp"
#include "systems/rig_entities.hpp"

#include <cmath>
#include <unordered_set>

#include <glm/gtc/quaternion.hpp>
#include <glm/gtx/euler_angles.hpp>
#include <glm/gtx/matrix_decompose.hpp>

using namespace COMMONS_NS;

glm::vec3 to_glm(const bgui::vec3 &v) { return glm::vec3(v.x, v.y, v.z); }

transform::transform(const bgui::vec3 &p, const bgui::vec3 &r,
                     const bgui::vec3 &e)
    : position(p), up({0.f, 1.f, 0.f}), rotation(r),
      target(new bgui::vec3(1.f)), m_target_novo(true), scale(e),
      m_usar_target(false) {}

transform::~transform() {
  if (m_target_novo)
    delete target;
}

transform &transform::operator=(const transform &tr) {
  this->position = tr.get_position();
  this->rotation = tr.get_rotation();
  this->scale = tr.get_scale();
  this->parent_id = tr.parent_id;
  rig_joint_id = tr.rig_joint_id;
  rig_last_pose = tr.rig_last_pose;
  rig_pose_initialized = tr.rig_pose_initialized;
  *this->target = tr.get_target();
  this->up = tr.get_up();
  return *this;
}

bool transform::analyze(const rapidjson::Value &value) {
  rig_pose_initialized = false;
  if (value.HasMember("rig_joint")) {
    if (!value["rig_joint"].IsString())
      return false;
    rig_joint_id.assign(value["rig_joint"].GetString(),
                        value["rig_joint"].GetStringLength());
  } else
    rig_joint_id.clear();
  if (value.HasMember("position")) {
    auto pos = value["position"].GetArray();
    position = {pos[0].GetFloat(), pos[1].GetFloat(), pos[2].GetFloat()};
  } else
    return false;
  if (value.HasMember("rotation")) {
    auto rot = value["rotation"].GetArray();
    rotation = {rot[0].GetFloat(), rot[1].GetFloat(), rot[2].GetFloat()};
  } else
    return false;
  if (value.HasMember("scale")) {
    auto esc = value["scale"].GetArray();
    scale = {esc[0].GetFloat(), esc[1].GetFloat(), esc[2].GetFloat()};
  } else
    return false;
  return true;
}

bool transform::serialize(rapidjson::Value &value,
                          rapidjson::Document::AllocatorType &allocator) const {
  if (!rig_joint_id.empty())
    value.AddMember("rig_joint",
                    rapidjson::Value(rig_joint_id.c_str(), allocator),
                    allocator);
  // posição Vetor 3
  rapidjson::Value pos(rapidjson::kArrayType);
  pos.PushBack(position.x, allocator);
  pos.PushBack(position.y, allocator);
  pos.PushBack(position.z, allocator);
  value.AddMember("position", pos, allocator);

  // rotação Vetor 3
  rapidjson::Value rot(rapidjson::kArrayType);
  rot.PushBack(rotation.x, allocator);
  rot.PushBack(rotation.y, allocator);
  rot.PushBack(rotation.z, allocator);
  value.AddMember("rotation", rot, allocator);

  // scale Vetor 3
  rapidjson::Value esc(rapidjson::kArrayType);
  esc.PushBack(scale.x, allocator);
  esc.PushBack(scale.y, allocator);
  esc.PushBack(scale.z, allocator);
  value.AddMember("scale", esc, allocator);
  return true;
}

glm::mat4 transform::get_model_matrix() {
  matrizmodelo = get_world_model_matrix();
  return matrizmodelo;
}

namespace {

// ---------------------------------------------------------------------------
// Convenções de Euler (graus <-> quaternion)
//
// Entidades normais: R = Rx * Ry * Rz (mesma ordem de local_matrix).
//   Euler -> quat: eulerAngleXYZ
//   quat -> Euler: extractEulerAngleXYZ (inversa exata da anterior)
//
// Entidades de rig: mantém a convenção do GLM (quat(vec3) / eulerAngles,
// ou seja Rz * Ry * Rx), que já é consistente nos dois sentidos.
// Se rig_entity_matrix usar outra ordem, troque apenas as duas funções
// abaixo (ramo rig = true).
// ---------------------------------------------------------------------------
glm::quat euler_to_quat(const bgui::vec3 &euler, bool rig) {
  if (rig)
    return glm::quat(glm::radians(glm::vec3(euler.x, euler.y, euler.z)));
  const glm::mat4 m = glm::eulerAngleXYZ(
      glm::radians(euler.x), glm::radians(euler.y), glm::radians(euler.z));
  return glm::normalize(glm::quat_cast(m));
}

bgui::vec3 quat_to_euler(const glm::quat &q, bool rig) {
  const glm::quat n = glm::normalize(q);
  if (rig) {
    const glm::vec3 e = glm::degrees(glm::eulerAngles(n));
    return {e.x, e.y, e.z};
  }
  float x = 0.f, y = 0.f, z = 0.f;
  glm::extractEulerAngleXYZ(glm::mat4_cast(n), x, y, z);
  const glm::vec3 e = glm::degrees(glm::vec3(x, y, z));
  return {e.x, e.y, e.z};
}

glm::mat4 local_matrix(const transform &value) {
  auto result = glm::mat4(1.f);
  result = glm::translate(result, to_glm(value.position));
  result = glm::rotate(result, glm::radians(value.rotation.x),
                       glm::vec3(1.f, 0.f, 0.f));
  result = glm::rotate(result, glm::radians(value.rotation.y),
                       glm::vec3(0.f, 1.f, 0.f));
  result = glm::rotate(result, glm::radians(value.rotation.z),
                       glm::vec3(0.f, 0.f, 1.f));
  return glm::scale(result, to_glm(value.scale));
}

glm::mat4 world_matrix(const transform &value,
                       std::unordered_set<uint32_t> &visited) {
  auto local = local_matrix(value);
  if (!value.rig_joint_id.empty())
    local = rig_entity_rest_matrix(value) *
            rig_entity_matrix({value.position, value.rotation, value.scale});
  const auto registry = value.reg.lock();
  if (!value.parent_id || !registry || !visited.insert(value.my_object).second)
    return local;
  const auto parent = registry->get<transform>(value.parent_id);
  if (!parent)
    return local;
  return world_matrix(*parent, visited) * local;
}

// Decompõe a matriz em posição, orientação (quat) e escala.
bool decompose_matrix(const glm::mat4 &matrix, bgui::vec3 &position,
                      glm::quat &orientation, bgui::vec3 &scale) {
  glm::vec3 translation{};
  glm::vec3 decomposed_scale{};
  glm::vec3 skew{};
  glm::vec4 perspective{};
  if (!glm::decompose(matrix, decomposed_scale, orientation, translation, skew,
                      perspective))
    return false;
  orientation = glm::normalize(orientation);
  position = {translation.x, translation.y, translation.z};
  scale = {decomposed_scale.x, decomposed_scale.y, decomposed_scale.z};
  return true;
}

bool decompose_transform(const glm::mat4 &matrix, bgui::vec3 &position,
                         bgui::vec3 &rotation, bgui::vec3 &scale,
                         bool rig = false) {
  glm::quat orientation{};
  if (!decompose_matrix(matrix, position, orientation, scale))
    return false;
  rotation = quat_to_euler(orientation, rig);
  return true;
}

} // namespace

glm::mat4 transform::get_world_model_matrix() const {
  std::unordered_set<uint32_t> visited;
  return world_matrix(*this, visited);
}

bgui::vec3 transform::get_position() const { return position; }

bgui::vec3 transform::get_world_position() const {
  const auto matrix = get_world_model_matrix();
  return {matrix[3][0], matrix[3][1], matrix[3][2]};
}

bgui::vec3 transform::get_scale() const { return scale; }

bgui::vec3 transform::get_rotation() const { return rotation; }

bgui::vec3 transform::get_world_rotation() const {
  bgui::vec3 world_position{}, world_rotation{}, world_scale{};
  if (!decompose_transform(get_world_model_matrix(), world_position,
                           world_rotation, world_scale, !rig_joint_id.empty()))
    return rotation;
  return world_rotation;
}

bgui::vec3 transform::get_target() const { return *target; }

bgui::vec3 transform::get_up() const { return up; }

bool transform::is_using_target() const { return m_usar_target; }

void transform::set_model_matrix(const glm::mat4 &m) { matrizmodelo = m; }

void transform::set_up(const bgui::vec3 &c) { up = c; }

void transform::set_position(const bgui::vec3 &v) { position = v; }

void transform::set_world_position(const bgui::vec3 &value) {
  const auto registry = reg.lock();
  if (!parent_id || !registry) {
    position = value;
    return;
  }
  const auto parent = registry->get<transform>(parent_id);
  if (!parent) {
    position = value;
    return;
  }
  const auto parent_matrix =
      parent->get_world_model_matrix() * rig_entity_rest_matrix(*this);
  if (std::abs(glm::determinant(parent_matrix)) < 1e-8f)
    return;
  const auto local =
      glm::inverse(parent_matrix) * glm::vec4(value.x, value.y, value.z, 1.f);
  position = {local.x, local.y, local.z};
}

void transform::set_scale(const bgui::vec3 &v) { scale = v; }

void transform::set_rotation(const bgui::vec3 &v) {
  m_usar_target = false;
  rotation = v;
}

void transform::set_world_rotation(const bgui::vec3 &value) {
  m_usar_target = false;
  const auto registry = reg.lock();
  if (!parent_id || !registry) {
    rotation = value;
    return;
  }
  const auto parent = registry->get<transform>(parent_id);
  if (!parent) {
    rotation = value;
    return;
  }

  const bool rig = !rig_joint_id.empty();

  // Orientação de mundo do pai (já considerando o rest do rig, se houver).
  bgui::vec3 parent_position{}, parent_scale{};
  glm::quat parent_orientation{};
  if (!decompose_matrix(parent->get_world_model_matrix() *
                            rig_entity_rest_matrix(*this),
                        parent_position, parent_orientation, parent_scale))
    return; // matriz degenerada: mantém o estado atual

  // local = inverse(pai) * mundo_desejado, tudo na mesma convenção de Euler.
  // Obs.: exato apenas se a escala do pai for uniforme (sem shear).
  const glm::quat world_orientation = euler_to_quat(value, rig);
  const glm::quat local_orientation =
      glm::normalize(glm::inverse(parent_orientation) * world_orientation);

  rotation = quat_to_euler(local_orientation, rig);
}

bool transform::set_parent(const uint32_t new_parent,
                           const bool preserve_world) {
  if (new_parent == parent_id)
    return true;
  if (!rig_joint_id.empty())
    return false;
  if (new_parent == my_object)
    return false;

  const auto registry = reg.lock();
  std::shared_ptr<transform> parent_transform;
  if (new_parent) {
    if (!registry)
      return false;
    parent_transform = registry->get<transform>(new_parent);
    if (!parent_transform)
      return false;

    auto ancestor = parent_transform;
    std::unordered_set<uint32_t> visited;
    while (ancestor) {
      if (ancestor->my_object == my_object ||
          !visited.insert(ancestor->my_object).second)
        return false;
      ancestor = ancestor->parent_id
                     ? registry->get<transform>(ancestor->parent_id)
                     : nullptr;
    }
  }

  bgui::vec3 next_position = position;
  bgui::vec3 next_rotation = rotation;
  bgui::vec3 next_scale = scale;
  if (preserve_world) {
    const auto world = get_world_model_matrix();
    auto local = world;
    if (parent_transform) {
      const auto parent_world = parent_transform->get_world_model_matrix();
      if (std::abs(glm::determinant(parent_world)) < 1e-8f)
        return false;
      local = glm::inverse(parent_world) * world;
    }
    // Entidade sem rig: convenção XYZ, igual à de local_matrix.
    if (!decompose_transform(local, next_position, next_rotation, next_scale,
                             false))
      return false;
  }

  parent_id = new_parent;
  if (preserve_world) {
    position = next_position;
    rotation = next_rotation;
    scale = next_scale;
  }
  return true;
}

void transform::move(const bgui::vec3 &v) { position = position + v; }

void transform::apply_scale(const bgui::vec3 &v) { scale = scale + v; }

void transform::rotate(const bgui::vec3 &v) {
  m_usar_target = false;
  rotation = rotation + v;
}

void transform::look_at_vector(const bgui::vec3 &pos) {
  m_usar_target = true;
  if (!m_target_novo)
    target = new bgui::vec3(1.f);
  m_target_novo = true;
  *target = pos;
}
void transform::set_rotation_x(const float value) {
  m_usar_target = false;
  rotation.x = value;
}

void transform::set_rotation_y(const float value) {
  m_usar_target = false;
  rotation.y = value;
}

void transform::set_rotation_z(const float value) {
  m_usar_target = false;
  rotation.z = value;
}
