#include "cutscene_system.hpp"

#include "components/sound_player.hpp"
#include "components/transform.hpp"
#include "systems/animation_system.hpp"

#include <algorithm>
#include <cmath>
#include <stdexcept>

namespace editor::ui {

cutscene_system::cutscene_system(std::filesystem::path project_root, std::function<double()> delta)
    : m_project_root(std::move(project_root)), m_delta(std::move(delta)) {}

cutscene_system::~cutscene_system() {
    if (const auto registry = m_registry.lock()) stop();
}

bool cutscene_system::play(const std::string& reference, const std::shared_ptr<commons::ecs>& registry) {
    m_last_error.clear();
    try {
        if (!registry) throw std::runtime_error("Cutscene runtime is unavailable.");
        const auto path = cutscene_asset_path(m_project_root, reference);
        auto asset = load_cutscene_asset(path);
        if (m_playing) stop();
        std::vector<saved_value> saved;
        std::vector<std::weak_ptr<commons::component>> targets(asset->property_tracks.size());
        for (std::size_t index = 0; index < asset->property_tracks.size(); ++index) {
            const auto& track = asset->property_tracks[index];
            if (!registry->is_alive(track.entity)) continue;
            auto target = commons::animation_target(*registry, track.entity, track.component);
            if (!target) continue;
            targets[index] = target;
            const auto value = commons::read_animation_property(*target, track.property);
            if (value) saved.push_back({track.entity, track.component, track.property, target, *value});
        }
        std::vector<audio_voice> voices(asset->audio_tracks.size());
        m_asset = std::move(asset);
        m_initial_state = std::move(saved);
        m_playback_targets = std::move(targets);
        m_audio = std::move(voices);
        m_registry = registry;
        m_time = 0.;
        m_paused = false;
        m_playing = true;
        return true;
    } catch (const std::exception& error) {
        m_last_error = error.what();
        return false;
    }
}

bool cutscene_system::pause() {
    if (!m_playing || m_paused) return false;
    m_paused = true;
    if (const auto registry = m_registry.lock()) {
        for (const auto& voice : m_audio)
            if (voice.started)
                if (auto player = registry->get<commons::sound_player>(voice.entity)) player->pause();
    }
    return true;
}

bool cutscene_system::resume() {
    if (!m_playing || !m_paused) return false;
    m_paused = false;
    if (const auto registry = m_registry.lock()) {
        for (const auto& voice : m_audio)
            if (voice.started)
                if (auto player = registry->get<commons::sound_player>(voice.entity)) player->resume();
    }
    return true;
}

bool cutscene_system::stop() {
    if (!m_playing && !m_asset) return false;
    auto registry = m_registry.lock();
    if (registry) {
        clear_audio(registry);
        if (m_asset && m_asset->restore_on_finish) restore(registry);
    }
    m_asset.reset();
    m_initial_state.clear();
    m_playback_targets.clear();
    m_audio.clear();
    m_registry.reset();
    m_time = 0.;
    m_playing = m_paused = false;
    return true;
}

void cutscene_system::update(const std::shared_ptr<commons::ecs>& registry) {
    update(registry, m_delta ? m_delta() : 0.);
}

void cutscene_system::update(const std::shared_ptr<commons::ecs>& registry, const double delta_seconds) {
    if (!m_playing || m_paused || !m_asset) return;
    if (!registry || registry != m_registry.lock()) {
        stop();
        return;
    }
    const double delta = std::isfinite(delta_seconds) && delta_seconds > 0. ? delta_seconds : 0.;
    m_time = std::min(m_asset->duration, m_time + delta);
    apply(m_time, registry);
    for (std::size_t index = 0; index < m_asset->audio_tracks.size(); ++index) {
        const auto& track = m_asset->audio_tracks[index];
        auto& voice = m_audio[index];
        const double local = m_time - track.start;
        const bool active = local >= 0. && local < track.duration;
        if (!active) {
            if (voice.started) {
                if (auto player = registry->get<commons::sound_player>(voice.entity)) player->stop();
                registry->remove(voice.entity);
                voice = {};
            }
            continue;
        }
        if (!voice.started) {
            auto entity = registry->create();
            registry->add<commons::transform>(entity);
            registry->add<commons::sound_player>(entity);
            auto player = registry->get<commons::sound_player>(entity.id);
            player->clip = track.clip;
            player->play_on_awake = false;
            if (track.entity && registry->is_alive(track.entity)) {
                const auto source = registry->get<commons::transform>(track.entity);
                const auto pose = registry->get<commons::transform>(entity.id);
                if (source && pose) pose->set_position(source->get_world_position());
            }
            voice.entity = entity.id;
            voice.started = player->play();
        }
        if (voice.started) {
            const double fade_in = track.fade_in > 0. ? std::clamp(local / track.fade_in, 0., 1.) : 1.;
            const double remaining = track.duration - local;
            const double fade_out = track.fade_out > 0. ? std::clamp(remaining / track.fade_out, 0., 1.) : 1.;
            if (const auto player = registry->get<commons::sound_player>(voice.entity))
                player->volume = static_cast<float>(std::clamp(track.volume * std::min(fade_in, fade_out), 0., 1.));
            if (track.entity && registry->is_alive(track.entity)) {
                const auto source = registry->get<commons::transform>(track.entity);
                const auto pose = registry->get<commons::transform>(voice.entity);
                if (source && pose) pose->set_position(source->get_world_position());
            }
        }
    }
    if (m_time >= m_asset->duration) {
        if (m_asset->restore_on_finish) restore(registry);
        clear_audio(registry);
        m_asset.reset();
        m_initial_state.clear();
        m_playback_targets.clear();
        m_audio.clear();
        m_registry.reset();
        m_time = 0.;
        m_playing = m_paused = false;
    }
}

void cutscene_system::apply(const double time, const std::shared_ptr<commons::ecs>& registry) {
    if (!m_asset) return;
    for (std::size_t index = 0; index < m_asset->property_tracks.size(); ++index) {
        const auto& track = m_asset->property_tracks[index];
        const auto object = std::find_if(m_asset->object_tracks.begin(), m_asset->object_tracks.end(),
            [&](const auto& candidate) { return candidate.entity == track.entity; });
        if (object == m_asset->object_tracks.end() ||
            time < object->start || time > object->start + object->duration ||
            !registry->is_alive(track.entity)) continue;
        const auto target = commons::animation_target(*registry, track.entity, track.component);
        if (!target) continue;
        if (index >= m_playback_targets.size() || target != m_playback_targets[index].lock()) continue;
        if (const auto value = track.sample(time))
            commons::write_animation_property(*target, track.property, *value);
    }
}

void cutscene_system::restore(const std::shared_ptr<commons::ecs>& registry) {
    for (const auto& saved : m_initial_state) {
        if (!registry->is_alive(saved.entity)) continue;
        const auto target = commons::animation_target(*registry, saved.entity, saved.component);
        if (!target || target != saved.target.lock()) continue;
        commons::write_animation_property(*target, saved.property, saved.value);
    }
}

void cutscene_system::clear_audio(const std::shared_ptr<commons::ecs>& registry) {
    for (const auto& voice : m_audio) {
        if (!voice.started || !registry->is_alive(voice.entity)) continue;
        if (auto player = registry->get<commons::sound_player>(voice.entity)) player->stop();
        registry->remove(voice.entity);
    }
}

}
