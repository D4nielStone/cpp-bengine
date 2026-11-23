#pragma once
#include "audio/stereo_pan.hpp"
#include <miniaudio.h>
#include <type_traits>

namespace bubble {
struct stereo_audio_node {
    ma_node_base base{};
    stereo_gain_smoother gains;
    bool initialized{};

    stereo_audio_node() = default;
    stereo_audio_node(const stereo_audio_node&) = delete;
    stereo_audio_node& operator=(const stereo_audio_node&) = delete;
    ~stereo_audio_node() { if (initialized) ma_node_uninit(&base, nullptr); }

    ma_result init(ma_engine& engine) {
        const ma_uint32 channels = 2;
        auto config = ma_node_config_init();
        config.vtable = &vtable;
        config.pInputChannels = &channels;
        config.pOutputChannels = &channels;
        gains.set_sample_rate(ma_engine_get_sample_rate(&engine));
        const auto result = ma_node_init(ma_engine_get_node_graph(&engine), &config, nullptr, &base);
        initialized = result == MA_SUCCESS;
        return result;
    }
    static void process(ma_node* node, const float** input, ma_uint32*, float** output, ma_uint32* frames) {
        reinterpret_cast<stereo_audio_node*>(node)->gains.process(input[0], output[0], *frames);
    }
    inline static const ma_node_vtable vtable{process, nullptr, 1, 1, 0};
};
static_assert(std::is_standard_layout_v<stereo_audio_node>);
}
