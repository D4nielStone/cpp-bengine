#include "profiling/profiler.hpp"
#include "systems/code_system.hpp"
#include "debugging/script_log.hpp"

#include <algorithm>
#include <chrono>
#include <map>
#include <unordered_set>

namespace commons {

code_system::~code_system() = default;

code_system::script_state& code_system::initialize(
    const std::shared_ptr<code>& script, std::uint32_t id
) {
    auto& state = m_scripts[script.get()];
    if (!state.instance.expired())
        return state;

    state = {script, false, false};
    try {
        script->setup(m_physics_world);
    } catch (const sol::error& error) {
        state.failed = true;
        state.initialization_failed = true;
        script_log::instance().write(
            id,
            std::string("Initialization failed: ") + error.what(),
            script_log_level::error
        );
    }
    return state;
}

void code_system::setup(const std::shared_ptr<ecs>& registry) {
    m_scripts.clear();
    m_project_functions.clear();
    m_last_update = std::chrono::steady_clock::now();
    m_next_project_function_scan = {};
    if (!registry)
        return;

    registry->script_globals.clear();
    registry->script_entity_states.clear();
    registry->script_event_subscriptions.clear();
    registry->script_collision_events.clear();
    registry->cada<code>([this, &registry](std::uint32_t id) {
        const auto component = registry->get<code>(id);
        if (!component)
            return;
        auto entries = component->scripts;
        entries.insert(entries.begin(), component);
        for (const auto& script : entries) {
            if (!script)
                continue;
            script->reg = registry;
            script->my_object = id;
            initialize(script, id);
        }
    });
    for (const auto& [instance, state] : m_scripts) {
        (void)instance;
        const auto script = state.instance.lock();
        if (!script || script->asset_root.empty()) continue;
        const auto root = std::filesystem::path(script->asset_root).lexically_normal().generic_string();
        if (m_project_functions.contains(root)) continue;
        auto& snapshot = m_project_functions[root];
        snapshot.ready = code::read_project_function_sources(root, snapshot.sources, snapshot.error);
    }
}

void code_system::refresh_project_functions() {
    std::map<std::string, std::vector<std::pair<std::shared_ptr<code>, std::uint32_t>>> scripts_by_root;
    for (const auto& [instance, state] : m_scripts) {
        (void)instance;
        const auto script = state.instance.lock();
        if (!script || script->asset_root.empty()) continue;
        scripts_by_root[std::filesystem::path(script->asset_root).lexically_normal().generic_string()]
            .emplace_back(script, script->my_object);
    }

    for (const auto& [root, scripts] : scripts_by_root) {
        auto& current = m_project_functions[root];
        code::project_function_sources sources;
        std::string error;
        if (!code::read_project_function_sources(root, sources, error)) {
            if (current.error != error && !scripts.empty())
                script_log::instance().write(scripts.front().second,
                    "Could not scan project functions: " + error,
                    script_log_level::error);
            current.error = std::move(error);
            continue;
        }
        if (current.ready && current.sources == sources) {
            current.error.clear();
            continue;
        }
        current.sources = sources;
        current.ready = true;
        current.error.clear();
        for (const auto& [script, id] : scripts) {
            auto& state = m_scripts[script.get()];
            if (state.initialization_failed) {
                state.instance.reset();
                state.failed = false;
                state.initialization_failed = false;
                initialize(script, id);
                continue;
            }
            if (state.failed) continue;
            if (!script->load_project_functions(sources, error))
                script_log::instance().write(
                    id,
                    "Project function reload failed: " + error,
                    script_log_level::error
                );
        }
    }
}

void code_system::update(const std::shared_ptr<ecs>& registry) {
    BUBBLE_PROFILE("code", "Lua");
    if (!registry)
        return;

    const auto now = std::chrono::steady_clock::now();
    const float delta_time = m_last_update.time_since_epoch().count() == 0
        ? 0.f
        : std::clamp(
              std::chrono::duration<float>(now - m_last_update).count(),
              0.f,
              0.1f
          );
    m_last_update = now;
    if (now >= m_next_project_function_scan) {
        m_next_project_function_scan = now + std::chrono::milliseconds(250);
        refresh_project_functions();
    }

    auto collision_events = std::move(registry->script_collision_events);
    registry->script_collision_events.clear();
    for (const auto& [first, second] : collision_events) {
        for (const auto [owner_id, other_id] : {std::pair{first, second}, std::pair{second, first}}) {
            const auto host = registry->get<code>(owner_id);
            if (!host) continue;
            for (auto& [instance_key, state] : m_scripts) {
                (void)instance_key;
                if (state.failed) continue;
                const auto script = state.instance.lock();
                if (!script || registry->get<code>(owner_id) != host || script->my_object != owner_id ||
                    (script != host && std::find(host->scripts.begin(), host->scripts.end(), script) == host->scripts.end()))
                    continue;
                try {
                    script->on_collision(other_id);
                } catch (const sol::error& error) {
                    state.failed = true;
                    state.initialization_failed = false;
                    script_log::instance().write(
                        owner_id,
                        std::string("onCollide failed: ") + error.what(),
                        script_log_level::error
                    );
                }
            }
        }
    }

    std::unordered_set<const code*> present;
    registry->cada<code>(
        [this, &registry, &present, delta_time](const std::uint32_t id) {
            const auto component = registry->get<code>(id);
            if (!component) return;
            auto entries = component->scripts;
            entries.insert(entries.begin(), component);
            for (const auto& script : entries) {
                if (!script)
                    continue;
                script->reg = registry;
                script->my_object = id;
                present.insert(script.get());
                auto& state = initialize(script, id);
                if (state.failed)
                    continue;

                try {
                    auto bubble = script->estado_lua["bubble"].get<sol::table>();
                    bubble["delta_time"] = delta_time;
                    auto time = script->estado_lua["Time"].get<sol::table>();
                    time["deltaTime"] = delta_time;
                    time["time"] = time["time"].get<float>() + delta_time;
                    BUBBLE_PROFILE(script->file.c_str(), "Lua");
                    script->update();
                } catch (const sol::error& error) {
                    state.failed = true;
                    state.initialization_failed = false;
                    script_log::instance().write(
                        id,
                        std::string("Update failed: ") + error.what(),
                        script_log_level::error
                    );
                }
            }
        }
    );

    std::erase_if(m_scripts, [&](const auto& entry) { return !present.contains(entry.first); });
}

}
