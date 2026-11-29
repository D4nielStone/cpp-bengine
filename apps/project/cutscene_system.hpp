#pragma once

#include "cutscene_asset.hpp"
#include "systems/system.hpp"

#include <filesystem>
#include <functional>
#include <memory>
#include <string>
#include <vector>

namespace editor::ui {

class cutscene_system final : public commons::system {
public:
    cutscene_system(std::filesystem::path project_root, std::function<double()> delta);
    ~cutscene_system() override;

    void setup(const std::shared_ptr<commons::ecs>&) override {}
    bool play(const std::string& reference, const std::shared_ptr<commons::ecs>& registry);
    bool pause();
    bool resume();
    bool stop();
    bool is_playing() const { return m_playing; }
    const std::string& last_error() const { return m_last_error; }
    void update(const std::shared_ptr<commons::ecs>& registry) override;
    void update(const std::shared_ptr<commons::ecs>& registry, double delta_seconds);

private:
    struct saved_value {
        std::uint32_t entity{};
        commons::component::mask component{};
        std::string property;
        std::weak_ptr<commons::component> target;
        double value{};
    };
    struct audio_voice {
        std::uint32_t entity{};
        bool started{};
    };

    void apply(double time, const std::shared_ptr<commons::ecs>& registry);
    void restore(const std::shared_ptr<commons::ecs>& registry);
    void clear_audio(const std::shared_ptr<commons::ecs>& registry);

    std::filesystem::path m_project_root;
    std::function<double()> m_delta;
    std::shared_ptr<cutscene_asset> m_asset;
    std::weak_ptr<commons::ecs> m_registry;
    std::vector<saved_value> m_initial_state;
    std::vector<std::weak_ptr<commons::component>> m_playback_targets;
    std::vector<audio_voice> m_audio;
    double m_time{};
    bool m_playing{}, m_paused{};
    std::string m_last_error;
};

}
