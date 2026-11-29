#pragma once
#include <functional>
#include <string>

namespace commons {
// Host-owned operations; load requests must be executed between frames.
struct scene_control {
    std::string active, last_error;
    bool loading{false};
    std::function<bool(const std::string&)> load;
    std::function<bool(const std::string&)> set_loading_screen;
    std::function<bool(const std::string&)> play_cutscene;
    std::function<bool()> pause_cutscene, resume_cutscene, stop_cutscene, cutscene_is_playing;
    std::function<std::string()> cutscene_error;
};
}
