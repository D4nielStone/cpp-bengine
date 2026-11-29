#include "profiling/profiler.hpp"
#include "systems/sound_system.hpp"

#include "components/sound_listener.hpp"
#include "audio/listener_pose.hpp"
#include "audio/stereo_node.hpp"
#include "components/sound_player.hpp"
#include "components/transform.hpp"

#include <miniaudio.h>
#include <os/resource_files.hpp>

#include <algorithm>
#include <cmath>
#include <iostream>
#include <unordered_map>
#include <utility>

namespace COMMONS_NS {
namespace {

struct voice {
    std::weak_ptr<sound_player> owner;
    std::string clip;
    bgui::resource_files::bytes encoded;
    ma_decoder decoder{};
    ma_sound sound{};
    bubble::stereo_audio_node stereo;
    bool playable{false};
    std::uint64_t restart_revision{};
    ma_uint64 paused_frame{};
    bool paused{};
    bool decoder_ready{false};
    bool sound_ready{false};

    ~voice() {
        if (sound_ready) ma_sound_uninit(&sound);
        if (decoder_ready) ma_decoder_uninit(&decoder);
    }

    ma_result open(ma_engine& engine, const std::filesystem::path& path) {
        auto config = ma_decoder_config_init(ma_format_f32, 1, 0);
        ma_result result;
        if (bgui::resource_files::embedded()) {
            encoded = bgui::resource_files::read(path);
            result = ma_decoder_init_memory(encoded.data(), encoded.size(), &config, &decoder);
        } else {
#ifdef _WIN32
            result = ma_decoder_init_file_w(path.c_str(), &config, &decoder);
#else
            result = ma_decoder_init_file(path.c_str(), &config, &decoder);
#endif
        }
        if (result != MA_SUCCESS) return result;
        decoder_ready = true;

        result = stereo.init(engine);
        if (result != MA_SUCCESS) return result;
        result = ma_sound_init_from_data_source(&engine, &decoder,
            MA_SOUND_FLAG_NO_SPATIALIZATION | MA_SOUND_FLAG_NO_DEFAULT_ATTACHMENT, nullptr, &sound);
        if (result != MA_SUCCESS) return result;
        sound_ready = true;
        result = ma_node_attach_output_bus(&sound, 0, &stereo.base, 0);
        if (result != MA_SUCCESS) return result;
        result = ma_node_attach_output_bus(&stereo.base, 0,
            ma_node_graph_get_endpoint(ma_engine_get_node_graph(&engine)), 0);
        playable = result == MA_SUCCESS;
        return result;
    }
};

float bounded(float value, float min, float max, float fallback) {
    return std::isfinite(value) ? std::clamp(value, min, max) : fallback;
}

}

struct sound_system::playback {
    ma_engine engine{};
    bool ready{false};
    std::unordered_map<std::uint32_t, std::unique_ptr<voice>> voices;

    ~playback() {
        voices.clear();
        if (ready) ma_engine_uninit(&engine);
    }
};

sound_system::sound_system(std::filesystem::path asset_root, std::uint32_t camera_entity)
    : m_asset_root(std::move(asset_root)), m_camera_entity(camera_entity) {}

sound_system::~sound_system() = default;

void sound_system::setup(const std::shared_ptr<ecs>&) {}

void sound_system::update(const std::shared_ptr<ecs>& registry) {
    BUBBLE_PROFILE("sound", "Audio");
    if (m_device_attempted && !m_playback) return;

    if (m_playback) {
        std::erase_if(m_playback->voices, [&](const auto& entry) {
            const auto player = registry->get<sound_player>(entry.first);
            return !player || (player->playback_request() == sound_player::transport::stopped ||
                (player->playback_request() == sound_player::transport::automatic && !player->play_on_awake)) || !registry->has<transform>(entry.first) ||
                player != entry.second->owner.lock() || player->clip != entry.second->clip;
        });
    }

    std::shared_ptr<transform> listener;
    bool has_explicit_listener = false;
    std::uint32_t listener_id = 0;
    registry->cada<sound_listener>([&](std::uint32_t id) {
        has_explicit_listener = true;
        if (!registry->get<sound_listener>(id)->enabled || (listener && listener_id <= id))
            return;
        if (auto pose = registry->get<transform>(id)) {
            listener = std::move(pose);
            listener_id = id;
        }
    });
    if (!has_explicit_listener)
        listener = registry->get<transform>(m_camera_entity);

    glm::vec3 listener_position{}, right{0,0,1};
    if (listener) {
        const auto position = listener->get_world_position();
        listener_position = {position.x, position.y, position.z};
        right = bubble::listener_right(*listener, *registry);
    }

    registry->cada<sound_player>([&](std::uint32_t id) {
        const auto player = registry->get<sound_player>(id);
        player->report_playing(false);
        const auto request = player->playback_request();
        if (request == sound_player::transport::stopped ||
            (request == sound_player::transport::automatic && !player->play_on_awake) ||
            player->clip.empty()) return;
        if (request == sound_player::transport::paused &&
            (!m_playback || !m_playback->voices.contains(id))) return;
        const auto pose = registry->get<transform>(id);
        if (!pose) return;

        if (!m_device_attempted) {
            m_device_attempted = true;
            auto backend = std::make_unique<playback>();
            auto config = ma_engine_config_init();
            config.channels = 2;
            const auto result = ma_engine_init(&config, &backend->engine);
            if (result != MA_SUCCESS) {
                std::cerr << "[audio] Could not initialize playback: " << ma_result_description(result) << '\n';
                return;
            }
            backend->ready = true;
            m_playback = std::move(backend);
        }
        if (!m_playback) return;

        auto& slot = m_playback->voices[id];
        const bool first_update = !slot;
        if (first_update) {
            slot = std::make_unique<voice>();
            slot->owner = player;
            slot->clip = player->clip;
            try {
                const auto path = (m_asset_root / std::filesystem::path(player->clip)).lexically_normal();
                const auto result = slot->open(m_playback->engine, path);
                if (result != MA_SUCCESS)
                    std::cerr << "[audio] " << player->clip << ": " << ma_result_description(result) << '\n';
            } catch (const std::exception& error) {
                std::cerr << "[audio] " << player->clip << ": " << error.what() << '\n';
            }
        }
        if (!slot->playable) return;

        const auto source = pose->get_world_position();
        const glm::vec3 offset = glm::vec3(source.x, source.y, source.z)-listener_position;
        const float pan = bubble::relative_stereo_pan(offset, right);
        const auto gains = bubble::sample_stereo_pan(player->pan_curve, pan);
        const float volume = listener ? bounded(player->volume, 0.f, 1.f, 1.f) *
            bubble::distance_gain(glm::length(offset), bounded(player->radius, .1f, 10000.f, 10.f)) : 0.f;
        slot->stereo.gains.set_target({volume*bounded(gains.left, 0.f, 1.f, 0.f),
            volume*bounded(gains.right, 0.f, 1.f, 0.f)});
        ma_sound_set_pitch(&slot->sound, bounded(player->pitch, 0.1f, 3.f, 1.f));
        ma_sound_set_looping(&slot->sound, player->looping);
        if (request == sound_player::transport::paused) {
            if (!slot->paused) {
                ma_sound_get_cursor_in_pcm_frames(&slot->sound, &slot->paused_frame);
                ma_sound_stop(&slot->sound);
                slot->paused = true;
            }
        } else {
            if (slot->restart_revision != player->restart_revision()) {
                ma_sound_seek_to_pcm_frame(&slot->sound, 0);
                slot->restart_revision = player->restart_revision();
                slot->paused = false;
                ma_sound_start(&slot->sound);
            } else if (slot->paused) {
                ma_sound_seek_to_pcm_frame(&slot->sound, slot->paused_frame);
                slot->paused = false;
                ma_sound_start(&slot->sound);
            } else if (first_update || !ma_sound_is_playing(&slot->sound)) {
                // A completed one-shot remains completed until Play requests a rewind.
                if (!ma_sound_at_end(&slot->sound)) ma_sound_start(&slot->sound);
            }
            player->report_playing(ma_sound_is_playing(&slot->sound));
        }
    });
}

}
