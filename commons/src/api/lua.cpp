#include "api/lua.hpp"
#include "apps/editor/core/editor_context.hpp"
#include "components/animation.hpp"
#include "components/camera.hpp"
#include "components/code.hpp"
#include "components/directional_light.hpp"
#include "components/hud.hpp"
#include "components/pathfinder.hpp"
#include "components/physics.hpp"
#include "components/point_light.hpp"
#include "components/renderer.hpp"
#include "components/sound_listener.hpp"
#include "components/sound_player.hpp"
#include "components/spot_light.hpp"
#include "components/terrain.hpp"
#include "components/transform.hpp"
#include "core/ecs.hpp"
#include "systems/physics_system.hpp"

#include <cmath>
#include <filesystem>
#include <limits>
#include <rapidjson/document.h>
#include <rapidjson/stringbuffer.h>
#include <rapidjson/writer.h>
#include <stdexcept>

namespace commons::api {

void setClasses(sol::state &lua) {
  lua.open_libraries(sol::lib::math);
  luaL_openlibs(lua.lua_state());
  lua["math"].get<sol::table>().set_function(
      "lerp", [](double a, double b, double t) { return std::lerp(a, b, t); });
}

void setNamespaces(sol::state &lua) {
  lua["bubble"].get_or_create<sol::table>();
}

} // namespace commons::api

namespace commons::api {
namespace {
void validate_name(const std::string &name) {
  if (name.empty() || name.find('\0') != std::string::npos)
    throw std::invalid_argument(
        "Names must be nonempty and contain no NUL bytes.");
}

bool lua_integer(const sol::object &value) {
  auto *state = value.lua_state();
  value.push();
  const bool integer = lua_isinteger(state, -1);
  lua_pop(state, 1);
  return integer;
}

rapidjson::Value copy_global(const sol::object &value,
                             rapidjson::Document::AllocatorType &a,
                             unsigned depth, unsigned &remaining) {
  if (remaining == 0 || depth > 32)
    throw std::invalid_argument("Global value is too large or cyclic.");
  --remaining;
  // Nested table iterators retain Lua stack slots across C++ recursion.
  if (!lua_checkstack(value.lua_state(), 8))
    throw std::runtime_error("Cannot grow the Lua value stack.");
  rapidjson::Value out;
  switch (value.get_type()) {
  case sol::type::boolean:
    out.SetBool(value.as<bool>());
    break;
  case sol::type::number: {
    const auto n = value.as<double>();
    if (!std::isfinite(n))
      throw std::invalid_argument("Global numbers must be finite.");
    if (lua_integer(value))
      out.SetInt64(value.as<lua_Integer>());
    else
      out.SetDouble(n);
    break;
  }
  case sol::type::string: {
    const auto text = value.as<std::string>();
    out.SetString(text.data(), text.size(), a);
    break;
  }
  case sol::type::table:
    out.SetArray();
    for (const auto &[key, entry] : value.as<sol::table>()) {
      if (key.get_type() != sol::type::string &&
          !(key.get_type() == sol::type::number && lua_integer(key)))
        throw std::invalid_argument(
            "Global table keys must be strings or integers.");
      rapidjson::Value pair(rapidjson::kArrayType);
      pair.PushBack(copy_global(key, a, depth + 1, remaining), a);
      pair.PushBack(copy_global(entry, a, depth + 1, remaining), a);
      out.PushBack(pair, a);
    }
    break;
  default:
    throw std::invalid_argument(
        "Globals accept booleans, numbers, strings and value tables.");
  }
  return out;
}

sol::object restore_global(const rapidjson::Value &value, sol::state_view lua) {
  if (!lua_checkstack(lua.lua_state(), 8))
    throw std::runtime_error("Cannot grow the Lua value stack.");
  if (value.IsNull())
    return sol::make_object(lua, sol::nil);
  if (value.IsBool())
    return sol::make_object(lua, value.GetBool());
  if (value.IsInt64())
    return sol::make_object(lua, value.GetInt64());
  if (value.IsNumber())
    return sol::make_object(lua, value.GetDouble());
  if (value.IsString())
    return sol::make_object(
        lua, std::string(value.GetString(), value.GetStringLength()));
  auto table = lua.create_table();
  for (const auto &pair : value.GetArray())
    table[restore_global(pair[0], lua)] = restore_global(pair[1], lua);
  return sol::make_object(lua, table);
}

uniform read_lua_uniform(const std::string &type, const sol::object &value) {
  if (type == "bool" && value.get_type() == sol::type::boolean)
    return uniform(value.as<bool>());
  if (type == "int" && value.get_type() == sol::type::number &&
      lua_integer(value) &&
      value.as<lua_Integer>() >= std::numeric_limits<int>::min() &&
      value.as<lua_Integer>() <= std::numeric_limits<int>::max())
    return uniform(value.as<int>());
  auto number = [](const sol::object &v) {
    if (v.get_type() != sol::type::number)
      throw std::invalid_argument("Expected a uniform number.");
    const double n = v.as<double>();
    if (!std::isfinite(n) || std::abs(n) > std::numeric_limits<float>::max())
      throw std::invalid_argument("Uniform numbers must be finite floats.");
    return static_cast<float>(n);
  };
  if (type == "float")
    return uniform(number(value));
  const unsigned count = type == "vec2"   ? 2
                         : type == "vec3" ? 3
                         : type == "vec4" ? 4
                         : type == "mat4" ? 16
                                          : 0;
  if (!count || value.get_type() != sol::type::table)
    throw std::invalid_argument("Invalid uniform type or value.");
  auto table = value.as<sol::table>();
  if (table.size() != count)
    throw std::invalid_argument("Wrong uniform vector/matrix size.");
  float n[16]{};
  for (unsigned i = 0; i < count; ++i)
    n[i] = number(table.get<sol::object>(i + 1));
  if (count == 2)
    return uniform(bgui::vec2{n[0], n[1]});
  if (count == 3)
    return uniform(bgui::vec3{n[0], n[1], n[2]});
  if (count == 4)
    return uniform(bgui::vec4{n[0], n[1], n[2], n[3]});
  return uniform(glm::make_mat4(n));
}

template <class T> void require_live(T &component) {
  auto owner = component.reg.lock();
  if (!owner || owner->template get<T>(component.my_object).get() != &component)
    throw std::runtime_error(
        "Component is no longer attached to a live entity.");
}

mesh &script_mesh(renderer &value, lua_Integer index) {
  require_live(value);
  if (!value.m_modelo || index < 1 ||
      static_cast<std::uint64_t>(index) > value.m_modelo->meshes.size())
    throw std::out_of_range(
        "Renderer mesh index is out of range (indices start at 1).");
  return value.m_modelo->meshes[index - 1];
}

lua_Integer instance_index(const sol::object &value) {
  if (value.get_type() != sol::type::number || !lua_integer(value))
    throw std::invalid_argument("Mesh and instance indices must be integers.");
  return value.as<lua_Integer>();
}

const transform &script_instance(const mesh &target, const sol::object &index) {
  const auto i = instance_index(index);
  if (i < 1 || static_cast<std::uint64_t>(i) > target.instances().size())
    throw std::out_of_range(
        "Renderer instance index is out of range (indices start at 1).");
  return target.instances()[i - 1];
}

void set_instance_pose(transform &pose, const sol::table &data) {
  const auto read = [&data](const char *field, bgui::vec3 fallback) {
    const sol::object value = data.raw_get<sol::object>(field);
    if (value == sol::nil)
      return fallback;
    if (!value.is<bgui::vec3>())
      throw std::invalid_argument(std::string(field) + " must be a Vector3.");
    const auto v = value.as<bgui::vec3>();
    if (!std::isfinite(v.x) || !std::isfinite(v.y) || !std::isfinite(v.z))
      throw std::invalid_argument(
          "Instance transforms must use finite numbers.");
    return v;
  };
  const auto position = read("position", {0.f, 0.f, 0.f});
  const auto rotation = read("rotation", {0.f, 0.f, 0.f});
  const auto scale = read("scale", {1.f, 1.f, 1.f});
  pose.set_position(position);
  pose.set_rotation(rotation);
  pose.set_scale(scale);
  pose.m_usar_target = false;
}

void set_script_instances(renderer &value, const sol::object &index,
                          const sol::table &records) {
  auto &target = script_mesh(value, instance_index(index));
  std::size_t other_count = 0;
  for (const auto &item : value.m_modelo->meshes)
    if (&item != &target)
      other_count += item.instances().size();
  const auto count = records.size();
  if (other_count > renderer::instance_limit ||
      count > renderer::instance_limit - other_count)
    throw std::length_error(
        "Renderer instance limit exceeded (100000 per Renderer).");
  std::vector<transform> next(count);
  std::size_t entries = 0;
  for (const auto &[key, record] : records) {
    const auto i = instance_index(key);
    if (i < 1 || static_cast<std::uint64_t>(i) > count ||
        record.get_type() != sol::type::table)
      throw std::invalid_argument(
          "Expected a dense array of instance pose tables.");
    set_instance_pose(next[i - 1], record.as<sol::table>());
    ++entries;
  }
  if (entries != count)
    throw std::invalid_argument(
        "Expected a dense array of instance pose tables.");
  target.setInstances(std::move(next));
}

std::string script_shader_path(const std::string &path, sol::this_state state) {
  if (path.empty())
    return {};
  validate_name(path);
  const auto root =
      sol::state_view(state).registry()["bengine.asset_root"].get_or(
          std::string{});
  return (std::filesystem::path(root) / path).lexically_normal().string();
}

void register_globals(sol::state &lua, const std::weak_ptr<ecs> &registry) {
  auto globals = lua.create_named_table("Globals");
  globals.set_function(
      "Set", [registry](const std::string &name, sol::object value) {
        validate_name(name);
        auto owner = registry.lock();
        if (!owner)
          throw std::runtime_error("The script scene is no longer available.");
        if (value == sol::nil) {
          owner->script_globals.erase(name);
          return;
        }
        rapidjson::Document document;
        unsigned remaining = 10000;
        auto copy = copy_global(value, document.GetAllocator(), 0, remaining);
        rapidjson::StringBuffer buffer;
        rapidjson::Writer<rapidjson::StringBuffer> writer(buffer);
        copy.Accept(writer);
        owner->script_globals[name] =
            std::string(buffer.GetString(), buffer.GetSize());
      });
  globals.set_function("Get",
                       [registry](const std::string &name,
                                  sol::this_state state) -> sol::object {
                         validate_name(name);
                         sol::state_view view(state);
                         auto owner = registry.lock();
                         if (!owner)
                           return sol::make_object(view, sol::nil);
                         const auto found = owner->script_globals.find(name);
                         if (found == owner->script_globals.end())
                           return sol::make_object(view, sol::nil);
                         rapidjson::Document document;
                         document.Parse(found->second.data(),
                                        found->second.size());
                         return restore_global(document, view);
                       });
  globals.set_function("Has", [registry](const std::string &name) {
    validate_name(name);
    auto owner = registry.lock();
    return owner && owner->script_globals.contains(name);
  });
  globals.set_function("Remove", [registry](const std::string &name) {
    validate_name(name);
    auto owner = registry.lock();
    return owner && owner->script_globals.erase(name) != 0;
  });
  globals.set_function("Clear", [registry]() {
    if (auto owner = registry.lock())
      owner->script_globals.clear();
  });
}

std::string serialize_shared_value(const sol::object &value) {
  rapidjson::Document document;
  unsigned remaining = 10000;
  auto copy = copy_global(value, document.GetAllocator(), 0, remaining);
  rapidjson::StringBuffer buffer;
  rapidjson::Writer<rapidjson::StringBuffer> writer(buffer);
  copy.Accept(writer);
  return std::string(buffer.GetString(), buffer.GetSize());
}

void register_state_and_events(sol::state &lua,
                               const std::weak_ptr<ecs> &registry,
                               std::uint32_t entity_id) {
  auto state = lua.create_named_table("State");
  auto scene = lua.create_table();
  state["Scene"] = scene;
  scene.set_function(
      "Set", [registry](const std::string &name, sol::object value) {
        validate_name(name);
        auto owner = registry.lock();
        if (!owner)
          throw std::runtime_error("The script scene is no longer available.");
        if (value == sol::nil) {
          owner->script_globals.erase(name);
          return;
        }
        owner->script_globals[name] = serialize_shared_value(value);
      });
  scene.set_function(
      "Get",
      [registry](const std::string &name, sol::this_state call) -> sol::object {
        validate_name(name);
        auto owner = registry.lock();
        if (!owner)
          return sol::make_object(call, sol::nil);
        const auto found = owner->script_globals.find(name);
        if (found == owner->script_globals.end())
          return sol::make_object(call, sol::nil);
        rapidjson::Document document;
        document.Parse(found->second.c_str(), found->second.size());
        return document.HasParseError() ? sol::make_object(call, sol::nil)
                                        : restore_global(document, call);
      });
  scene.set_function("Has", [registry](const std::string &name) {
    validate_name(name);
    auto owner = registry.lock();
    return owner && owner->script_globals.contains(name);
  });
  scene.set_function("Remove", [registry](const std::string &name) {
    validate_name(name);
    auto owner = registry.lock();
    return owner && owner->script_globals.erase(name) != 0;
  });
  scene.set_function("Clear", [registry]() {
    if (auto owner = registry.lock())
      owner->script_globals.clear();
  });

  auto session = lua.create_table();
  state["Session"] = session;
  session.set_function("Set", [registry](const std::string &name,
                                         sol::object value) {
    validate_name(name);
    auto owner = registry.lock();
    if (!owner)
      throw std::runtime_error("The script session is no longer available.");
    if (value == sol::nil) {
      owner->script_session_states.erase(name);
      return;
    }
    owner->script_session_states[name] = serialize_shared_value(value);
  });
  session.set_function(
      "Get",
      [registry](const std::string &name, sol::this_state call) -> sol::object {
        validate_name(name);
        auto owner = registry.lock();
        if (!owner)
          return sol::make_object(call, sol::nil);
        const auto found = owner->script_session_states.find(name);
        if (found == owner->script_session_states.end())
          return sol::make_object(call, sol::nil);
        rapidjson::Document document;
        document.Parse(found->second.c_str(), found->second.size());
        return document.HasParseError() ? sol::make_object(call, sol::nil)
                                        : restore_global(document, call);
      });
  session.set_function("Has", [registry](const std::string &name) {
    validate_name(name);
    auto owner = registry.lock();
    return owner && owner->script_session_states.contains(name);
  });
  session.set_function("Remove", [registry](const std::string &name) {
    validate_name(name);
    auto owner = registry.lock();
    return owner && owner->script_session_states.erase(name) != 0;
  });
  session.set_function("Clear", [registry]() {
    if (auto owner = registry.lock())
      owner->script_session_states.clear();
  });

  auto entity = lua.create_table();
  state["Entity"] = entity;
  entity.set_function(
      "Set", [registry, entity_id](const std::string &name, sol::object value) {
        validate_name(name);
        auto owner = registry.lock();
        if (!owner)
          throw std::runtime_error("The script entity is no longer available.");
        auto &store = owner->script_entity_states[entity_id];
        if (value == sol::nil) {
          store.erase(name);
          if (store.empty())
            owner->script_entity_states.erase(entity_id);
          return;
        }
        store[name] = serialize_shared_value(value);
      });
  entity.set_function(
      "Get",
      [registry, entity_id](const std::string &name,
                            sol::this_state call) -> sol::object {
        validate_name(name);
        auto owner = registry.lock();
        if (!owner)
          return sol::make_object(call, sol::nil);
        const auto entity_store = owner->script_entity_states.find(entity_id);
        if (entity_store == owner->script_entity_states.end())
          return sol::make_object(call, sol::nil);
        const auto found = entity_store->second.find(name);
        if (found == entity_store->second.end())
          return sol::make_object(call, sol::nil);
        rapidjson::Document document;
        document.Parse(found->second.c_str(), found->second.size());
        return document.HasParseError() ? sol::make_object(call, sol::nil)
                                        : restore_global(document, call);
      });
  entity.set_function("Has", [registry, entity_id](const std::string &name) {
    validate_name(name);
    auto owner = registry.lock();
    if (!owner)
      return false;
    const auto found = owner->script_entity_states.find(entity_id);
    return found != owner->script_entity_states.end() &&
           found->second.contains(name);
  });
  entity.set_function("Remove", [registry, entity_id](const std::string &name) {
    validate_name(name);
    auto owner = registry.lock();
    if (!owner)
      return false;
    const auto found = owner->script_entity_states.find(entity_id);
    if (found == owner->script_entity_states.end())
      return false;
    const bool removed = found->second.erase(name) != 0;
    if (found->second.empty())
      owner->script_entity_states.erase(found);
    return removed;
  });
  entity.set_function("Clear", [registry, entity_id]() {
    if (auto owner = registry.lock())
      owner->script_entity_states.erase(entity_id);
  });
  entity.set_function("SetFor", [registry](std::uint32_t id,
                                           const std::string &name,
                                           sol::object value) {
    validate_name(name);
    auto owner = registry.lock();
    if (!owner || !owner->is_alive(id))
      throw std::runtime_error("State.Entity.SetFor requires a live entity.");
    auto &store = owner->script_entity_states[id];
    if (value == sol::nil) {
      store.erase(name);
      if (store.empty())
        owner->script_entity_states.erase(id);
      return;
    }
    store[name] = serialize_shared_value(value);
  });

  auto local = lua.create_named_table("LocalState");
  lua.registry()["bengine.local_state"] = lua.create_table();
  lua["State"]["Local"] = local;
  local.set_function("Set", [](sol::this_state call, const std::string &name,
                               sol::object value) {
    validate_name(name);
    auto values = sol::state_view(call)
                      .registry()["bengine.local_state"]
                      .get<sol::table>();
    if (value == sol::nil) {
      values[name] = sol::nil;
      return;
    }
    values[name] = value;
  });
  local.set_function(
      "Get", [](sol::this_state call, const std::string &name) -> sol::object {
        validate_name(name);
        auto values = sol::state_view(call)
                          .registry()["bengine.local_state"]
                          .get<sol::table>();
        return values.raw_get<sol::object>(name);
      });
  local.set_function("Has", [](sol::this_state call, const std::string &name) {
    validate_name(name);
    auto values = sol::state_view(call)
                      .registry()["bengine.local_state"]
                      .get<sol::table>();
    return values.raw_get<sol::object>(name).get_type() != sol::type::lua_nil;
  });
  local.set_function(
      "Remove", [](sol::this_state call, const std::string &name) {
        validate_name(name);
        auto values = sol::state_view(call)
                          .registry()["bengine.local_state"]
                          .get<sol::table>();
        const bool found =
            values.raw_get<sol::object>(name).get_type() != sol::type::lua_nil;
        if (found)
          values[name] = sol::nil;
        return found;
      });
  local.set_function("Clear", [](sol::this_state call) {
    auto values = sol::state_view(call)
                      .registry()["bengine.local_state"]
                      .get<sol::table>();
    std::vector<std::string> names;
    for (const auto &entry : values) {
      if (entry.first.get_type() == sol::type::string)
        names.push_back(entry.first.as<std::string>());
    }
    for (const auto &name : names)
      values[name] = sol::nil;
  });

  auto events = lua.create_named_table("Events");
  events.set_function(
      "Subscribe",
      [registry](const std::string &name, sol::protected_function callback) {
        validate_name(name);
        auto owner = registry.lock();
        if (!owner)
          throw std::runtime_error("The script scene is no longer available.");
        const auto id = owner->next_script_event_subscription++;
        owner->script_event_subscriptions[name].emplace_back(
            id, [callback](const std::string &payload) {
              rapidjson::Document document;
              document.Parse(payload.c_str(), payload.size());
              if (document.HasParseError())
                throw std::runtime_error("Invalid Lua event payload.");
              sol::state_view view(callback.lua_state());
              const auto result =
                  callback(document.IsNull() ? sol::make_object(view, sol::nil)
                                             : restore_global(document, view));
              if (!result.valid())
                throw result.get<sol::error>();
            });
        return id;
      });
  events.set_function("Unsubscribe", [registry](std::uint64_t id) {
    auto owner = registry.lock();
    if (!owner)
      return false;
    bool removed = false;
    for (auto &[name, subscriptions] : owner->script_event_subscriptions) {
      const auto old_size = subscriptions.size();
      subscriptions.erase(std::remove_if(subscriptions.begin(),
                                         subscriptions.end(),
                                         [id](const auto &subscription) {
                                           return subscription.first == id;
                                         }),
                          subscriptions.end());
      removed = removed || subscriptions.size() != old_size;
    }
    return removed;
  });
  events.set_function(
      "Emit", [registry](const std::string &name, sol::object payload) {
        validate_name(name);
        auto owner = registry.lock();
        if (!owner)
          throw std::runtime_error("The script scene is no longer available.");
        std::string serialized = "null";
        if (payload != sol::nil)
          serialized = serialize_shared_value(payload);
        const auto found = owner->script_event_subscriptions.find(name);
        if (found != owner->script_event_subscriptions.end()) {
          auto listeners = found->second;
          for (const auto &[id, listener] : listeners)
            listener(serialized);
        }
        return static_cast<std::size_t>(
            found == owner->script_event_subscriptions.end()
                ? 0
                : found->second.size());
      });
  events.set_function("Clear", [registry](sol::optional<std::string> name) {
    auto owner = registry.lock();
    if (!owner)
      return;
    if (name)
      owner->script_event_subscriptions.erase(*name);
    else
      owner->script_event_subscriptions.clear();
  });
}

std::shared_ptr<scene_control> script_scenes(sol::this_state state) {
  const auto owner = sol::state_view(state)
                         .registry()["bengine.scene_registry"]
                         .get<std::weak_ptr<ecs>>()
                         .lock();
  return owner ? owner->scenes : nullptr;
}

float vector_length(const bgui::vec3 &value) {
  return std::hypot(value.x, value.y, value.z);
}

void register_vector_type(sol::state &lua) {
  lua.new_usertype<bgui::vec3>(
      "Vector3", sol::call_constructor,
      sol::factories(
          []() { return bgui::vec3{0.f, 0.f, 0.f}; },
          [](float x, float y, float z) { return bgui::vec3{x, y, z}; }),
      "x", &bgui::vec3::x, "y", &bgui::vec3::y, "z", &bgui::vec3::z,
      sol::meta_function::addition,
      [](const bgui::vec3 &a, const bgui::vec3 &b) { return a + b; },
      sol::meta_function::subtraction,
      [](const bgui::vec3 &a, const bgui::vec3 &b) { return a - b; },
      sol::meta_function::unary_minus,
      [](const bgui::vec3 &value) { return value * -1.f; },
      sol::meta_function::multiplication,
      sol::overload(
          [](const bgui::vec3 &value, float scalar) { return value * scalar; },
          [](float scalar, const bgui::vec3 &value) { return value * scalar; }),
      sol::meta_function::division,
      [](const bgui::vec3 &value, float scalar) {
        if (scalar == 0.f)
          throw std::domain_error("Cannot divide a Vector3 by zero.");
        return value / scalar;
      },
      "length", vector_length, "normalized",
      [](const bgui::vec3 &value) {
        const auto length = vector_length(value);
        return length == 0.f ? bgui::vec3{} : value / length;
      },
      "distance",
      [](const bgui::vec3 &a, const bgui::vec3 &b) {
        return vector_length(a - b);
      },
      "lerp",
      [](const bgui::vec3 &a, const bgui::vec3 &b, float t) {
        return bgui::vec3{std::lerp(a.x, b.x, t), std::lerp(a.y, b.y, t),
                          std::lerp(a.z, b.z, t)};
      },
      "dot",
      [](const bgui::vec3 &a, const bgui::vec3 &b) {
        return a.x * b.x + a.y * b.y + a.z * b.z;
      },
      "cross",
      [](const bgui::vec3 &a, const bgui::vec3 &b) {
        return bgui::vec3{a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z,
                          a.x * b.y - a.y * b.x};
      });
}

struct game_object {
  std::weak_ptr<ecs> registry;
  std::string name;
  std::uint32_t id;
  std::shared_ptr<transform> get_transform() const {
    auto owner = registry.lock();
    return owner ? owner->get<transform>(id) : nullptr;
  }
  bool is_descendant_of(const game_object &ancestor) const {
    const auto owner = registry.lock();
    if (!owner || owner != ancestor.registry.lock() ||
        !owner->is_alive(ancestor.id))
      return false;
    std::unordered_set<std::uint32_t> visited{id};
    auto current = get_transform();
    while (current && current->parent_id &&
           visited.insert(current->parent_id).second) {
      if (current->parent_id == ancestor.id)
        return true;
      current = owner->get<transform>(current->parent_id);
    }
    return false;
  }
  bool set_parent(const sol::object &parent,
                  sol::optional<bool> preserve_world) const {
    const auto owner = registry.lock();
    const auto pose = get_transform();
    if (!owner || !pose)
      return false;
    if (!parent.valid())
      return pose->set_parent(0, preserve_world.value_or(true));
    if (!parent.is<game_object>())
      return false;
    const auto target = parent.as<game_object>();
    return owner == target.registry.lock() && target.get_transform() &&
           pose->set_parent(target.id, preserve_world.value_or(true));
  }
};

std::shared_ptr<ecs> camera_owner(const camera &value) {
  auto owner = value.reg.lock();
  if (!owner || owner->get<camera>(value.my_object).get() != &value ||
      !owner->has<transform>(value.my_object))
    return nullptr;
  return owner;
}

std::shared_ptr<physics_system> script_physics_world(sol::this_state state) {
  return sol::state_view(state)
      .registry()["bengine.physics_world"]
      .get<std::weak_ptr<physics_system>>()
      .lock();
}

bool objects_have_contact(const game_object &a, const sol::object &other,
                          bool second_is_trigger, sol::this_state state) {
  const auto owner = a.registry.lock();
  if (!owner || !other.is<game_object>())
    return false;
  const auto b = other.as<game_object>();
  const auto world = script_physics_world(state);
  return owner == b.registry.lock() && world &&
         world->has_contact(owner, a.id, b.id, second_is_trigger);
}

sol::object trace_camera_ray(camera &value, sol::optional<float> range,
                             sol::optional<game_object> ignore,
                             sol::optional<float> x, sol::optional<float> y,
                             sol::this_state state) {
  const auto miss = sol::make_object(state, sol::nil);
  const auto owner = camera_owner(value);
  const auto world = script_physics_world(state);
  const float max_distance = range.value_or(300.f);
  if (!owner || !world || !std::isfinite(max_distance) || max_distance <= 0.f ||
      x.has_value() != y.has_value() ||
      (ignore && ignore->registry.lock() != owner))
    return miss;

  const auto size = value.viewport_size();
  const bgui::vec3 screen{x.value_or(size.x * 0.5f), y.value_or(size.y * 0.5f),
                          0.f};
  const auto near_point = value.screen_to_world(screen);
  if (!near_point)
    return miss;
  const bool orthographic = value.config.flag_orth;
  const auto origin = orthographic ? *near_point : value.position;
  const auto direction = orthographic ? bgui::vec3{-value.viewMatrix[0][2],
                                                   -value.viewMatrix[1][2],
                                                   -value.viewMatrix[2][2]}
                                      : *near_point - origin;
  const auto length = vector_length(direction);
  if (!std::isfinite(length) || length <= 0.f)
    return miss;
  const auto hit =
      world->cast_scene_ray({origin, direction / length}, max_distance, owner,
                            ignore ? ignore->id : 0);
  if (!hit.atingiu)
    return miss;

  const auto id =
      static_cast<std::uint32_t>(hit.objetoAtingido->getUserIndex());
  return sol::state_view(state).create_table_with(
      "entity", game_object{owner, "Noname", id}, "point", hit.pontoDeColisao,
      "normal", hit.normalAtingida, "distance",
      vector_length(hit.pontoDeColisao - origin));
}

void register_types(sol::state &lua) {
  // Re-registering usertypes invalidates metatables when setup runs again.
  if (lua.registry()["bengine.lua_types_registered"].get_or(false))
    return;
  register_vector_type(lua);
  auto anchor = [](int hud_element::*field) {
    return sol::property([field](const hud_element &e) { return e.*field; },
                         [field](hud_element &e, double value) {
                           if (!(value == 0 || value == 1 || value == 2))
                             throw std::invalid_argument(
                                 "Anchor must be 0, 1 or 2");
                           e.*field = int(value);
                         });
  };
  auto layer = [](int hud_element::*field) {
    return sol::property([field](const hud_element &e) { return e.*field; },
                         [field](hud_element &e, double value) {
                           if (!std::isfinite(value) || value < 0 ||
                               value > 10000 || value != std::floor(value))
                             throw std::invalid_argument(
                                 "Layer must be an integer from 0 to 10000");
                           e.*field = int(value);
                         });
  };
  lua.new_usertype<hud_element>(
      "HudElement", sol::no_constructor, "text", &hud_element::text, "width",
      &hud_element::width, "height", &hud_element::height, "scale",
      &hud_element::scale, "visible", &hud_element::visible, "position",
      &hud_element::position, "layer", layer(&hud_element::layer), "absolute",
      &hud_element::absolute, "relative", &hud_element::relative, "id",
      &hud_element::id, "callback", &hud_element::callback, "font",
      &hud_element::font, "image", &hud_element::image, "shader",
      &hud_element::shader, "opacity", &hud_element::opacity, "padding",
      &hud_element::padding, "margin", &hud_element::margin, "alignment",
      &hud_element::alignment, "anchorX", anchor(&hud_element::anchor_x),
      "anchorY", anchor(&hud_element::anchor_y), "borderSize",
      &hud_element::border_size, "borderRadius", &hud_element::border_radius,
      "color",
      sol::property(
          [](const hud_element &e) {
            return color{e.color.r, e.color.g, e.color.b, e.color.a};
          },
          [](hud_element &e, const color &c) {
            e.color = {c.r, c.g, c.b, c.a};
          }),
      "background",
      sol::property(
          [](const hud_element &e) {
            return color{e.background.r, e.background.g, e.background.b,
                         e.background.a};
          },
          [](hud_element &e, const color &c) {
            e.background = {c.r, c.g, c.b, c.a};
          }),
      "hoverColor",
      sol::property(
          [](const hud_element &e) {
            return color{e.hover_color.r, e.hover_color.g, e.hover_color.b,
                         e.hover_color.a};
          },
          [](hud_element &e, const color &c) {
            e.hover_color = {c.r, c.g, c.b, c.a};
          }),
      "pressedColor",
      sol::property(
          [](const hud_element &e) {
            return color{e.pressed_color.r, e.pressed_color.g,
                         e.pressed_color.b, e.pressed_color.a};
          },
          [](hud_element &e, const color &c) {
            e.pressed_color = {c.r, c.g, c.b, c.a};
          }),
      "borderColor",
      sol::property(
          [](const hud_element &e) {
            return color{e.border_color.r, e.border_color.g, e.border_color.b,
                         e.border_color.a};
          },
          [](hud_element &e, const color &c) {
            e.border_color = {c.r, c.g, c.b, c.a};
          }),

      "SetScreenPosition", &hud_element::set_screen_position, "ConsumeClick",
      &hud_element::consume_click);
  lua.new_usertype<hud>(
      "HUD", sol::no_constructor, "enabled", &hud::enabled, "Add",
      sol::overload([](hud &h, const std::string &kind,
                       const std::string &text) { return h.add(kind, text); },
                    &hud::add,
                    [](hud &h, const std::string &kind, const std::string &text,
                       const std::string &parent) {
                      const auto node = h.find(parent);
                      if (!node)
                        throw std::invalid_argument("HUD parent ID not found");
                      const auto it =
                          std::find(h.elements.begin(), h.elements.end(), node);
                      return h.add(kind, text, int(it - h.elements.begin()));
                    }),
      "count", sol::property([](const hud &h) { return h.elements.size(); }),
      "Find", &hud::find, "Remove", &hud::remove, "Get",
      sol::overload(
          [](const hud &h, int index) -> std::shared_ptr<hud_element> {
            return index >= 0 && static_cast<size_t>(index) < h.elements.size()
                       ? h.elements[index]
                       : nullptr;
          },
          &hud::find));
  lua.new_usertype<transform>(
      "Transform", sol::no_constructor, "position",
      sol::property(&transform::get_world_position,
                    &transform::set_world_position),
      "localPosition",
      sol::property(&transform::get_position, &transform::set_position),
      "eulerAngles",
      sol::property(&transform::get_world_rotation,
                    &transform::set_world_rotation),
      "localEulerAngles",
      sol::property(&transform::get_rotation, &transform::set_rotation),
      "localScale", sol::property(&transform::get_scale, &transform::set_scale),
      "Translate",
      [](transform &value, const bgui::vec3 &offset) {
        const auto euler = value.get_rotation();
        const auto orientation =
            glm::angleAxis(glm::radians(euler.x), glm::vec3{1.f, 0.f, 0.f}) *
            glm::angleAxis(glm::radians(euler.y), glm::vec3{0.f, 1.f, 0.f}) *
            glm::angleAxis(glm::radians(euler.z), glm::vec3{0.f, 0.f, 1.f});
        const auto rotated =
            orientation * glm::vec3{offset.x, offset.y, offset.z};
        value.move({rotated.x, rotated.y, rotated.z});
      },
      "SetRotationX", &transform::set_rotation_x,
      "SetRotationY", &transform::set_rotation_y,
      "SetRotationZ", &transform::set_rotation_z,
      "Rotate", &transform::rotate);
  lua.new_usertype<renderer>(
      "Renderer", sol::no_constructor, "enabled", &renderer::visible, "visible",
      &renderer::visible, "castShadows", &renderer::cast_shadows,
      "receiveShadows", &renderer::receive_shadows, "localInstances",
      sol::property(
          [](renderer &value) {
            require_live(value);
            return value.local_instances;
          },
          [](renderer &value, bool local) {
            require_live(value);
            value.local_instances = local;
          }),
      "GetInstanceCount",
      [](renderer &value, const sol::object &mesh_index) {
        return script_mesh(value, instance_index(mesh_index))
            .instances()
            .size();
      },
      "GetInstance",
      [](renderer &value, const sol::object &mesh_index,
         const sol::object &index, sol::this_state state) {
        const auto &pose = script_instance(
            script_mesh(value, instance_index(mesh_index)), index);
        return sol::state_view(state).create_table_with(
            "position", pose.get_position(), "rotation", pose.get_rotation(),
            "scale", pose.get_scale());
      },
      "ConfigureFoliage",
      [](renderer &value, const std::string &json) {
        require_live(value);
        if (!value.m_modelo || json.size() > 65536)
          throw std::invalid_argument(
              "Foliage requires a model and at most 65536 JSON bytes.");
        rapidjson::Document source;
        source.Parse(json.c_str(), json.size());
        bubble::foliage_settings settings;
        if (source.HasParseError() || !settings.analyze(source))
          throw std::invalid_argument("Invalid foliage settings.");
        for (const auto *indices :
             {&settings.species, &settings.lod1, &settings.lod2})
          for (auto index : *indices)
            if (index >= value.m_modelo->meshes.size())
              throw std::invalid_argument(
                  "Foliage species mesh index is out of range (zero based).");
        if (!value.foliage)
          value.foliage = std::make_shared<bubble::foliage>();
        if (!value.foliage->configure(settings))
          throw std::invalid_argument("Foliage budget exceeded.");
      },
      "ClearFoliage",
      [](renderer &value) {
        require_live(value);
        value.foliage.reset();
      },
      "SetInstances", &set_script_instances, "SetInstance",
      [](renderer &value, const sol::object &mesh_index,
         const sol::object &index, const sol::table &data) {
        auto &target = script_mesh(value, instance_index(mesh_index));
        const auto &previous = script_instance(target, index);
        transform pose;
        set_instance_pose(pose, data);
        target.setInstance(&previous - target.instances().data(), pose);
      },
      "SetShader",
      [](renderer &value, unsigned index, const std::string &vertex,
         const std::string &fragment, sol::this_state state) {
        auto &mesh = script_mesh(value, index);
        auto material = mesh.getMaterial();
        material.vertex_shader = script_shader_path(vertex, state);
        material.fragment_shader = script_shader_path(fragment, state);
        mesh.setMaterial(material);
      },
      "SetUniform",
      [](renderer &value, unsigned index, const std::string &name,
         const std::string &type, sol::object data) {
        validate_name(name);
        auto &mesh = script_mesh(value, index);
        auto material = mesh.getMaterial();
        material.set_uniform(name, read_lua_uniform(type, data));
        mesh.setMaterial(material);
      },
      "RemoveUniform",
      [](renderer &value, unsigned index, const std::string &name) {
        auto &mesh = script_mesh(value, index);
        auto material = mesh.getMaterial();
        const bool removed = material.uniforms.erase(name) != 0;
        mesh.setMaterial(material);
        return removed;
      });
  lua.new_usertype<terrain>(
      "Terrain", sol::no_constructor, "Update",
      [](terrain &value, float world_x, float world_z, renderer &visual) {
        require_live(visual);
        return value.update_at(world_x, world_z, &visual);
      },
      "LoadedChunkCount", sol::property([](const terrain &value) {
        return value.streamer.loaded_chunk_count();
      }));
  lua.new_usertype<physics>(
      "Rigidbody", sol::no_constructor, "mass",
      sol::property([](const physics &p) { return p.m_massa; },
                    &physics::setMass),
      "friction",
      sol::property([](const physics &p) { return p.friction; },
                    &physics::setFriccao),
      "restitution",
      sol::property([](const physics &p) { return p.restitution; },
                    &physics::setRestituicao),
      "velocity",
      sol::property(&physics::getVelocidade, &physics::setVelocidade),
      "AddForce", &physics::setForca, "SetLinearFactor",
      &physics::setFatorLinear, "SetAngularFactor", &physics::setFatorAngular);
  lua.new_usertype<color>(
      "Color", sol::call_constructor,
      sol::constructors<color(), color(const float &, const float &,
                                       const float &, const float &)>(),
      "r", &color::r, "g", &color::g, "b", &color::b, "a", &color::a);
  lua.new_usertype<camera>(
      "Camera", sol::no_constructor, "postProcessShader",
      sol::property(
          [](camera &value) {
            require_live(value);
            return value.config.post_processing.fragment_shader;
          },
          [](camera &value, const std::string &path) {
            require_live(value);
            if (!path.empty())
              validate_name(path);
            value.config.post_processing.fragment_shader = path;
          }),
      "postProcessPasses",
      sol::property(
          [](camera &value) {
            require_live(value);
            return sol::as_table(std::vector<std::string>(
                value.config.post_processing.fragment_shaders));
          },
          [](camera &value, const sol::table &paths) {
            require_live(value);
            std::size_t count = 0;
            for (const auto &pair : paths) {
              if (!lua_integer(pair.first) || pair.first.as<double>() < 1 ||
                  pair.first.as<double>() > 8 ||
                  pair.second.get_type() != sol::type::string)
                throw std::invalid_argument(
                    "Expected an ordered array of up to 8 shader paths.");
              ++count;
            }
            std::vector<std::string> next;
            for (std::size_t i = 1; i <= count; ++i) {
              const auto entry = paths.raw_get<sol::object>(i);
              if (entry.get_type() != sol::type::string)
                throw std::invalid_argument("Shader arrays cannot have holes.");
              auto path = entry.as<std::string>();
              validate_name(path);
              if (path.size() > 4096)
                throw std::invalid_argument("Shader path is too long.");
              next.push_back(std::move(path));
            }
            value.config.post_processing.fragment_shaders = std::move(next);
          }),
      "SetUniform",
      [](camera &value, const std::string &name, const std::string &type,
         sol::object data) {
        require_live(value);
        validate_name(name);
        value.config.post_processing.parameters.set_uniform(
            name, read_lua_uniform(type, data));
      },
      "RemoveUniform",
      [](camera &value, const std::string &name) {
        require_live(value);
        return value.config.post_processing.parameters.uniforms.erase(name) !=
               0;
      },
      "viewportWidth", sol::property([](const camera &value) {
        return value.viewport_size().x;
      }),
      "viewportHeight", sol::property([](const camera &value) {
        return value.viewport_size().y;
      }),
      "traceRay", trace_camera_ray, "worldToScreen",
      [](camera &value, const bgui::vec3 &point) -> std::optional<bgui::vec3> {
        return camera_owner(value) ? value.world_to_screen(point)
                                   : std::nullopt;
      },
      "screenToWorld",
      [](camera &value, const bgui::vec3 &point) -> std::optional<bgui::vec3> {
        return camera_owner(value) ? value.screen_to_world(point)
                                   : std::nullopt;
      },
      "forward", sol::property([](camera &value) {
        const auto view = value.getViewMatrix();
        return bgui::vec3{-view[0][2], -view[1][2], -view[2][2]};
      }),
      "fieldOfView",
      sol::property([](camera &value) { return value.config.fov; },
                    [](camera &value, float field_of_view) {
                      value.config.fov = field_of_view;
                    }),
      "aspect",
      sol::property([](camera &value) { return value.config.aspecto; }),
      "nearClipPlane",
      sol::property([](camera &value) { return value.config.corte_curto; },
                    [](camera &value, float near_clip) {
                      value.config.corte_curto = near_clip;
                    }),
      "farClipPlane",
      sol::property([](camera &value) { return value.config.corte_longo; },
                    [](camera &value, float far_clip) {
                      value.config.corte_longo = far_clip;
                    }),
      "orthographic",
      sol::property([](camera &value) { return value.config.flag_orth; },
                    [](camera &value, bool enabled) {
                      value.config.flag_orth = enabled;
                    }),
      "orthographicSize",
      sol::property(
          [](camera &value) { return value.config.scale; },
          [](camera &value, float scale) { value.config.scale = scale; }),
      "backgroundColor",
      sol::property(
          [](camera &value) -> color & { return value.config.sky_solid_color; },
          [](camera &value, const color &background) {
            value.config.sky_solid_color = background;
          }),
      "useSkybox",
      sol::property([](camera &value) { return value.config.use_skybox; },
                    [](camera &value, bool enabled) {
                      value.config.use_skybox = enabled;
                    }),
      "skyboxImage",
      sol::property([](camera &value)
                        -> std::string & { return value.config.skybox_image; },
                    [](camera &value, const std::string &image) {
                      value.config.skybox_image = image;
                    }),
      "fogEnabled",
      sol::property([](camera &value) { return value.config.fog_enabled; },
                    [](camera &value, bool enabled) {
                      value.config.fog_enabled = enabled;
                    }),
      "fogColor",
      sol::property(
          [](camera &value) -> color & { return value.config.fog_color; },
          [](camera &value, const color &fog) {
            value.config.fog_color = fog;
          }),
      "fogDensity",
      sol::property([](camera &value) { return value.config.fog_density; },
                    [](camera &value, float density) {
                      value.config.fog_density = density;
                    }));
  lua.new_usertype<directional_light>(
      "DirectionalLight", sol::no_constructor, "direction",
      &directional_light::direction, "ambient", &directional_light::ambient,
      "color", &directional_light::color, "intensity",
      &directional_light::intensity, "shadows", &directional_light::shadows,
      "shadowDistance", &directional_light::shadow_distance, "shadowBias",
      &directional_light::shadow_bias, "shadowStrength",
      &directional_light::shadow_strength);
  lua.new_usertype<point_light>(
      "PointLight", sol::no_constructor, "position", &point_light::position,
      "color", &point_light::color, "intensity", &point_light::intensity,
      "constant", &point_light::constant, "linear", &point_light::linear,
      "quadratic", &point_light::quadratic);
  lua.new_usertype<spot_light>(
      "SpotLight", sol::no_constructor, "position", &spot_light::position,
      "direction", &spot_light::direction, "color", &spot_light::color,
      "intensity", &spot_light::intensity, "constant", &spot_light::constant,
      "linear", &spot_light::linear, "quadratic", &spot_light::quadratic,
      "worldPosition", sol::property(&spot_light::get_world_position),
      "worldDirection", sol::property(&spot_light::get_world_direction),
      "innerCutoff",
      sol::property([](const spot_light &light) { return light.inner_cutoff; },
                    &spot_light::set_inner_cutoff),
      "outerCutoff",
      sol::property([](const spot_light &light) { return light.outer_cutoff; },
                    &spot_light::set_outer_cutoff),
      "GetWorldDirection", &spot_light::get_world_direction, "SetInnerCutoff",
      &spot_light::set_inner_cutoff, "SetOuterCutoff",
      &spot_light::set_outer_cutoff, "shadows", &spot_light::shadows,
      "shadowDistance", &spot_light::shadow_distance, "shadowBias",
      &spot_light::shadow_bias, "shadowStrength", &spot_light::shadow_strength);
  lua.new_usertype<sound_listener>("SoundListener", sol::no_constructor,
                                   "enabled", &sound_listener::enabled);
  lua.new_usertype<sound_player>(
      "SoundPlayer", sol::no_constructor, "clip", &sound_player::clip, "volume",
      &sound_player::volume, "pitch", &sound_player::pitch, "radius",
      &sound_player::radius, "looping", &sound_player::looping, "playOnAwake",
      &sound_player::play_on_awake, "Play", &sound_player::play, "Pause",
      &sound_player::pause, "Resume", &sound_player::resume, "Stop",
      &sound_player::stop, "isPlaying",
      sol::property(&sound_player::is_playing));
  lua.new_usertype<pathfinder>(
      "Pathfinder", sol::no_constructor, "Configure", &pathfinder::configure,
      "FindPath", &pathfinder::find_path, "Clear", &pathfinder::clear,
      "GetPath", [](const pathfinder &p) { return sol::as_table(p.path()); });
  lua.new_usertype<animation>(
      "Animation", sol::no_constructor, "Play",
      [](animation &value, sol::optional<std::string> clip) {
        return value.play(clip.value_or(""));
      },
      "Pause", &animation::pause, "Stop", &animation::stop, "Seek",
      &animation::seek, "CrossFade", &animation::cross_fade, "SetSpeed",
      &animation::set_speed, "time", sol::property(&animation::playback_time),
      "isPlaying", sol::property(&animation::is_playing), "isBlending",
      sol::property(&animation::is_blending), "speed",
      sol::property([](const animation &value) { return value.speed; },
                    [](animation &value, double speed) {
                      if (!value.set_speed(speed))
                        throw sol::error("Animation speed must be between 0 "
                                         "and 100 on a live component.");
                    }));
  lua.new_usertype<game_object>(
      "GameObject", sol::no_constructor, "name",
      sol::property(&game_object::name), "id", sol::readonly(&game_object::id),
      "transform", sol::property(&game_object::get_transform), "IsDescendantOf",
      &game_object::is_descendant_of, "SetParent", &game_object::set_parent,
      "IsCollidingWith",
      [](const game_object &a, const sol::object &b, sol::this_state state) {
        return objects_have_contact(a, b, false, state);
      },
      "IsOverlappingTrigger",
      [](const game_object &a, const sol::object &trigger,
         sol::this_state state) {
        return objects_have_contact(a, trigger, true, state);
      },
      "AddHUD",
      [](const game_object &object) -> std::shared_ptr<hud> {
        auto owner = object.registry.lock();
        if (!owner || !owner->is_alive(object.id))
          return nullptr;
        if (!owner->has<hud>(object.id)) {
          entity ent;
          ent.id = object.id;
          owner->add<hud>(ent);
        }
        auto h = owner->get<hud>(object.id);
        if (auto script = owner->get<code>(object.id))
          h->asset_root = script->asset_root;
        return h;
      },
      "GetComponent",
      [](const game_object &object, const std::string &name,
         sol::this_state state) -> sol::object {
        auto owner = object.registry.lock();
        if (!owner)
          return sol::make_object(state, sol::nil);
        if (name == "Transform")
          return sol::make_object(state, object.get_transform());
        if (name == "Pathfinder")
          return sol::make_object(state, owner->get<pathfinder>(object.id));
        if (name == "Animation")
          return sol::make_object(state, owner->get<animation>(object.id));
        if (name == "HUD")
          return sol::make_object(state, owner->get<hud>(object.id));
        if (name == "Renderer")
          return sol::make_object(state, owner->get<renderer>(object.id));
        if (name == "Terrain")
          return sol::make_object(state, owner->get<terrain>(object.id));
        if (name == "Camera")
          return sol::make_object(state, owner->get<camera>(object.id));
        if (name == "DirectionalLight")
          return sol::make_object(state,
                                  owner->get<directional_light>(object.id));
        if (name == "PointLight")
          return sol::make_object(state, owner->get<point_light>(object.id));
        if (name == "SpotLight")
          return sol::make_object(state, owner->get<spot_light>(object.id));
        if (name == "SoundListener")
          return sol::make_object(state, owner->get<sound_listener>(object.id));
        if (name == "SoundPlayer")
          return sol::make_object(state, owner->get<sound_player>(object.id));
        if (name == "Rigidbody")
          return sol::make_object(state, owner->get<physics>(object.id));
        return sol::make_object(state, sol::nil);
      });
  lua.registry()["bengine.lua_types_registered"] = true;
}
} // namespace

void setUpApi(sol::state &lua, const std::shared_ptr<ecs> &registry,
              std::uint32_t id) {
  setUpApi(lua, registry, id, {});
}

void setUpApi(sol::state &lua, const std::shared_ptr<ecs> &registry,
              std::uint32_t id,
              const std::weak_ptr<physics_system> &physics_world) {
  register_types(lua);
  register_globals(lua, registry);
  register_state_and_events(lua, registry, id);
  auto shader_api = lua.create_named_table("Shader");
  shader_api.set_function("GetUniforms", [](const std::string &vertex,
                                            const std::string &fragment,
                                            sol::this_state state) {
    if (!glad_glCreateProgram || !glGetString(GL_VERSION))
      throw std::runtime_error(
          "Shader.GetUniforms requires an active graphics context.");
    shader program(script_shader_path(vertex, state).c_str(),
                   script_shader_path(fragment, state).c_str());
    if (!program.ID)
      throw std::runtime_error("Could not compile shader program.");
    sol::state_view view(state);
    auto entries = view.create_table();
    for (const auto &uniform : program.active_uniforms()) {
      auto entry = view.create_table();
      entry["name"] = uniform.name;
      entry["type"] = uniform.type;
      entry["size"] = uniform.size;
      entries.add(entry);
    }
    return entries;
  });
  lua.registry()["bengine.physics_world"] = physics_world;
  lua.set_function("Destroy", [](const std::shared_ptr<physics> &body) {
    if (body) {
      if (const auto registry = body->reg.lock();
          registry && registry->get<physics>(body->my_object) == body)
        registry->remove<physics>(body->my_object);
    }
  });
  const std::weak_ptr<ecs> weak_registry = registry;
  lua["GameObject"]["Find"] = sol::overload(
      [weak_registry](std::uint32_t entity_id) -> sol::optional<game_object> {
        auto owner = weak_registry.lock();
        if (!owner || !owner->is_alive(entity_id))
          return sol::nullopt;
        return game_object{owner, "Noname", entity_id};
      },
      [weak_registry](const std::string &name) -> sol::optional<game_object> {
        auto owner = weak_registry.lock();
        if (!owner)
          return sol::nullopt;
        const auto found = owner->find_by_name(name);
        if (!found)
          return sol::nullopt;
        return game_object{owner, "Noname", *found};
      });
  lua.registry()["bengine.scene_registry"] = weak_registry;
  auto scenes = lua.create_named_table("SceneManager");
  scenes.set_function(
      "LoadScene", +[](const std::string &path, sol::this_state state) {
        auto control = script_scenes(state);
        return control && control->load && control->load(path);
      });
  scenes.set_function(
      "DontDestroyOnLoad",
      +[](const game_object &object, sol::this_state state) {
        auto control = script_scenes(state);
        const auto registry = sol::state_view(state)
                                  .registry()["bengine.scene_registry"]
                                  .get<std::weak_ptr<ecs>>()
                                  .lock();
        const auto owner = object.registry.lock();
        if (!control || !registry || owner != registry ||
            !registry->is_alive(object.id))
          return false;
        registry->persistent_entities.insert(object.id);
        return true;
      });
  scenes.set_function(
      "SetLoadingScreen", +[](const std::string &path, sol::this_state state) {
        auto control = script_scenes(state);
        return control && control->set_loading_screen &&
               control->set_loading_screen(path);
      });
  scenes.set_function(
      "ReloadScene", +[](sol::this_state state) {
        auto control = script_scenes(state);
        return control && control->load && control->load(control->active);
      });
  scenes.set_function(
      "GetActiveScene", +[](sol::this_state state) {
        auto control = script_scenes(state);
        return control ? control->active : std::string{};
      });
  scenes.set_function(
      "GetLastError", +[](sol::this_state state) {
        auto control = script_scenes(state);
        return control ? control->last_error
                       : std::string("Scene management is unavailable.");
      });
  scenes.set_function(
      "IsLoading", +[](sol::this_state state) {
        auto control = script_scenes(state);
        return control && control->loading;
      });
  lua["gameObject"] = game_object{registry, "Noname", id};
  lua["transform"] = registry ? registry->get<transform>(id) : nullptr;
  auto bubble = lua["bubble"].get<sol::table>();
  auto input = lua.create_named_table("Input");
  input["GetKey"] = bubble["input"]["is_key_down"];
  input["GetMouseDelta"] = bubble["input"]["mouse_delta"];
  input["SetMouseCaptured"] = bubble["input"]["set_mouse_captured"];
  input.set_function("GetAxis", [input](const std::string &axis) -> float {
    sol::function held = input["GetKey"];
    if (axis == "Horizontal")
      return float(held("D").get<bool>()) - float(held("A").get<bool>());
    if (axis == "Vertical")
      return float(held("W").get<bool>()) - float(held("S").get<bool>());
    return 0.f;
  });
  auto debug = lua.create_named_table("Debug");
  debug["Log"] = bubble["log"];
  lua.create_named_table("Time", "deltaTime", 0.f, "time", 0.f);
  lua.open_libraries(sol::lib::coroutine);
  lua.script(R"lua(
        local yield = coroutine.yield
        function Time.Wait(seconds)
            if type(seconds) ~= "number" or seconds ~= seconds or seconds < 0 or seconds == math.huge then
                error("Time.Wait expects finite, non-negative seconds", 2)
            end
            if not coroutine.isyieldable() then error("Time.Wait requires setup or update", 2) end
            yield(seconds)
        end
    )lua");
}
} // namespace commons::api

namespace commons::api {
void setUnityApi(sol::state &lua, const std::shared_ptr<ecs> &registry,
                 std::uint32_t id) {
  setUpApi(lua, registry, id);
}
} // namespace commons::api
