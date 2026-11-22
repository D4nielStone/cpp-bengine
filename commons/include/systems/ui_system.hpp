#pragma once

#include <memory>

#include "systems/system.hpp"
#include "profiling/gpu_timer.hpp"

namespace COMMONS_NS {
    class ui_system final : public system {
    public:
        ~ui_system() override;

        void setup(const std::shared_ptr<ecs>&) override;
        void update(const std::shared_ptr<ecs>&) override;

    private:
        Bubble::gpu_timer m_profile_gpu{"BGUI"};
        bool m_initialized{false};
    };
}
