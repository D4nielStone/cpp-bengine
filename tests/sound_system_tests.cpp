#include <gtest/gtest.h>
#include "components/sound_player.hpp"
#include "components/transform.hpp"
#include "core/ecs.hpp"
#include "systems/sound_system.hpp"
#include <chrono>
#include <filesystem>
#include <fstream>

TEST(SoundSystem, TransportControlsVoiceAndRejectsRemovedOwner) {
    const auto root = std::filesystem::temp_directory_path() /
        ("bubble-audio-" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
    std::filesystem::create_directory(root);
    struct cleanup {
        std::filesystem::path path;
        ~cleanup() { std::error_code error; std::filesystem::remove_all(path, error); }
    } cleanup{root};
    // A silent mono PCM clip; looped so the test does not depend on wall time.
    std::ofstream file(root / "silence.wav", std::ios::binary);
    auto integer = [&](unsigned value, unsigned bytes) {
        for (unsigned i=0;i<bytes;++i) file.put(static_cast<char>((value >> (8*i)) & 255));
    };
    file.write("RIFF", 4); integer(36+16000,4); file.write("WAVEfmt ",8);
    integer(16,4); integer(1,2); integer(1,2); integer(8000,4); integer(16000,4);
    integer(2,2); integer(16,2); file.write("data",4); integer(16000,4);
    for (unsigned i=0;i<16000;++i) file.put(0);
    file.close();
    auto registry = std::make_shared<commons::ecs>();
    auto entity = registry->create();
    registry->add<commons::transform>(entity);
    registry->add<commons::sound_player>(entity);
    auto player = registry->get<commons::sound_player>(entity.id);
    player->clip = "silence.wav";
    player->looping = true;
    player->volume = 0;
    commons::sound_system system(root, entity.id);
    system.update(registry);
    EXPECT_FALSE(player->is_playing());
    ASSERT_TRUE(player->play());
    system.update(registry);
    if (!player->is_playing()) GTEST_SKIP() << "Audio backend/device unavailable";
    ASSERT_TRUE(player->pause()); system.update(registry);
    EXPECT_FALSE(player->is_playing());
    ASSERT_TRUE(player->resume()); system.update(registry);
    EXPECT_TRUE(player->is_playing());
    ASSERT_TRUE(player->stop()); system.update(registry);
    EXPECT_FALSE(player->is_playing());
    ASSERT_TRUE(player->play()); system.update(registry);
    EXPECT_TRUE(player->is_playing());
    registry->remove<commons::sound_player>(entity.id);
    registry->add<commons::sound_player>(entity);
    system.update(registry);
    EXPECT_FALSE(player->is_playing());
    EXPECT_FALSE(player->play());
    EXPECT_FALSE(registry->get<commons::sound_player>(entity.id)->is_playing());
}

#include "audio/listener_pose.hpp"

TEST(SpatialAudio, FullRotationsStayContinuousAndKeepConstantPower) {
    auto registry = std::make_shared<commons::ecs>();
    const auto entity = registry->create();
    const auto pose = registry->get<commons::transform>(entity.id);
    const auto curve = Bubble::default_stereo_pan_curve();
    float last_pan = 0, last_side_pan = 0;
    Bubble::stereo_gains last{};
    for (int degree=-7200; degree<=7200; ++degree) {
        const float yaw = degree*.1f;
        pose->set_rotation({23,yaw,0});
        const auto right = Bubble::listener_right(*pose,*registry);
        EXPECT_NEAR(glm::length(right),1,1e-6);
        const float pan = Bubble::relative_stereo_pan({0,0,4},right);
        EXPECT_NEAR(pan,std::cos(glm::radians(yaw)),1e-5);
        const float side_pan = Bubble::relative_stereo_pan({4,0,0},right);
        EXPECT_NEAR(side_pan,-std::sin(glm::radians(yaw)),1e-5);
        if (degree > -7200) EXPECT_LT(std::abs(side_pan-last_side_pan),.002f);
        last_side_pan = side_pan;
        const auto gains = Bubble::sample_stereo_pan(curve,pan);
        EXPECT_NEAR(gains.left*gains.left+gains.right*gains.right,1,1e-6);
        if (degree > -7200) {
            EXPECT_LT(std::abs(pan-last_pan),.002f);
            EXPECT_LT(std::abs(gains.left-last.left),.003f);
            EXPECT_LT(std::abs(gains.right-last.right),.003f);
        }
        last_pan=pan; last=gains;
    }
    EXPECT_FLOAT_EQ(Bubble::relative_stereo_pan({0,0,0},{0,0,1}),0);
    const auto center = Bubble::sample_stereo_pan(curve,0);
    EXPECT_NEAR(center.left,std::sqrt(.5f),1e-6);
    EXPECT_NEAR(center.left,center.right,1e-6);
}

TEST(SpatialAudio, ParentRotationsIgnoreScaleAndRemainStableAtPoles) {
    auto registry = std::make_shared<commons::ecs>();
    const auto parent = registry->create(), child = registry->create();
    auto root = registry->get<commons::transform>(parent.id);
    auto listener = registry->get<commons::transform>(child.id);
    ASSERT_TRUE(listener->set_parent(parent.id,false));
    root->set_scale({2,.5f,-3});
    for (float pitch : {-270.f,-90.f,0.f,90.f,270.f}) {
        listener->set_rotation({pitch,31,0});
        const glm::vec3 local{-std::sin(glm::radians(31.f)),0,std::cos(glm::radians(31.f))};
        for (int yaw=-720; yaw<=720; ++yaw) {
            root->set_rotation({17,float(yaw),29});
            const auto expected = glm::angleAxis(glm::radians(17.f),glm::vec3(1,0,0)) *
                glm::angleAxis(glm::radians(float(yaw)),glm::vec3(0,1,0)) *
                glm::angleAxis(glm::radians(29.f),glm::vec3(0,0,1)) * local;
            EXPECT_LT(glm::length(Bubble::listener_right(*listener,*registry)-expected),1e-5);
        }
    }
    listener->set_rotation({0,0,90});
    root->set_rotation({0,0,0});
    EXPECT_LT(glm::length(Bubble::listener_right(*listener,*registry)-glm::vec3(0,-1,0)),1e-5);
}

TEST(SpatialAudio, CurveRoundTripCopyLegacyAndMalformedData) {
    commons::sound_player original;
    original.pan_curve[1].left=.25f;
    original.mirror_pan=false;
    rapidjson::Document document;
    document.SetObject();
    ASSERT_TRUE(original.serialize(document,document.GetAllocator()));
    commons::sound_player loaded;
    ASSERT_TRUE(loaded.analyze(document));
    EXPECT_EQ(loaded.pan_curve,original.pan_curve);
    EXPECT_FALSE(loaded.mirror_pan);
    EXPECT_EQ(commons::sound_player(original).pan_curve,original.pan_curve);
    document.RemoveMember("pan_curve"); document.RemoveMember("mirror_pan");
    commons::sound_player legacy;
    ASSERT_TRUE(legacy.analyze(document));
    EXPECT_EQ(legacy.pan_curve,Bubble::default_stereo_pan_curve());
    EXPECT_TRUE(legacy.mirror_pan);
    ASSERT_TRUE(loaded.analyze(document));
    EXPECT_EQ(loaded.pan_curve,original.pan_curve);
    EXPECT_FALSE(loaded.mirror_pan);
    document.Parse(R"({"pan_curve":[[-1,1,0],[0,0,1],[0,1,0],[1,0,1]]})");
    EXPECT_FALSE(loaded.analyze(document));
    document.Parse(R"({"pan_curve":[[-1,1,0],[1,0,2]]})");
    EXPECT_FALSE(loaded.analyze(document));
    original.pan_curve[1].pan=-1;
    document.SetObject();
    EXPECT_FALSE(original.serialize(document,document.GetAllocator()));
}

TEST(SpatialAudio, DistanceAndPanAreIndependent) {
    const auto curve=Bubble::default_stereo_pan_curve();
    EXPECT_FLOAT_EQ(Bubble::distance_gain(0,10),1);
    EXPECT_FLOAT_EQ(Bubble::distance_gain(5,10),.5f);
    EXPECT_FLOAT_EQ(Bubble::distance_gain(10,10),0);
    EXPECT_FLOAT_EQ(Bubble::distance_gain(20,10),0);
    EXPECT_FLOAT_EQ(Bubble::relative_stereo_pan({0,0,1},{0,0,1}),
        Bubble::relative_stereo_pan({0,0,100},{0,0,1}));
    for (float pan : {-1.f,-.7f,0.f,.3f,1.f}) {
        const auto a=Bubble::sample_stereo_pan(curve,pan), b=Bubble::sample_stereo_pan(curve,-pan);
        EXPECT_NEAR(a.left,b.right,1e-6);
    }
}

TEST(SpatialAudio, SmoothingDependsOnSamplesAndNotFrameOrBlockSize) {
    for (unsigned rate : {44100u,48000u,96000u}) {
        Bubble::stereo_gain_smoother a,b;
        a.set_sample_rate(rate); b.set_sample_rate(rate);
        a.set_target({1,.5f}); b.set_target({1,.5f});
        const unsigned count=rate/50;
        std::vector<float> input(count*2,1), whole(count*2), blocks(count*2);
        a.process(input.data(),whole.data(),count);
        unsigned offset=0;
        while (offset<count) {
            const auto frames=std::min(127u,count-offset);
            b.process(input.data()+offset*2,blocks.data()+offset*2,frames);
            offset+=frames;
        }
        EXPECT_EQ(whole,blocks);
        EXPECT_NEAR(whole[count*2-2],1-std::exp(-1.f),2e-5);
        EXPECT_NEAR(whole[count*2-1],.5f*(1-std::exp(-1.f)),2e-5);
        EXPECT_GT(whole[0],0); EXPECT_LT(whole[0],.002f);
        a.set_target({0,0});
        a.process(input.data(),whole.data(),count);
        EXPECT_NEAR(whole[count*2-2],(1-std::exp(-1.f))*std::exp(-1.f),2e-5);
    }
}

#include "audio/stereo_node.hpp"

TEST(SpatialAudio, BackendOfflineRendersSingleStereoGainStage) {
    struct engine_owner {
        ma_engine engine{};
        ~engine_owner() { ma_engine_uninit(&engine); }
    } backend;
    auto config = ma_engine_config_init();
    config.noDevice = MA_TRUE;
    config.channels = 2;
    config.sampleRate = 48000;
    ASSERT_EQ(ma_engine_init(&config,&backend.engine),MA_SUCCESS);
    Bubble::stereo_audio_node node;
    ASSERT_EQ(node.init(backend.engine),MA_SUCCESS);
    std::vector<float> pcm(48000,1.f);
    ma_audio_buffer_config buffer_config=ma_audio_buffer_config_init(ma_format_f32,1,pcm.size(),pcm.data(),nullptr);
    ma_audio_buffer buffer;
    ASSERT_EQ(ma_audio_buffer_init(&buffer_config,&buffer),MA_SUCCESS);
    struct sound_owner {
        ma_sound sound{};
        bool ready{};
        ~sound_owner() { if (ready) ma_sound_uninit(&sound); }
    } source;
    ASSERT_EQ(ma_sound_init_from_data_source(&backend.engine,&buffer,
        MA_SOUND_FLAG_NO_SPATIALIZATION | MA_SOUND_FLAG_NO_DEFAULT_ATTACHMENT,nullptr,&source.sound),MA_SUCCESS);
    source.ready=true;
    ASSERT_EQ(ma_node_attach_output_bus(&source.sound,0,&node.base,0),MA_SUCCESS);
    ASSERT_EQ(ma_node_attach_output_bus(&node.base,0,
        ma_node_graph_get_endpoint(ma_engine_get_node_graph(&backend.engine)),0),MA_SUCCESS);
    node.gains.set_target({.3f,.8f});
    ma_sound_set_position(&source.sound,100,0,-50);
    ma_engine_listener_set_direction(&backend.engine,0,-1,0,0);
    ASSERT_EQ(ma_sound_start(&source.sound),MA_SUCCESS);
    std::vector<float> output(4800*2);
    ASSERT_EQ(ma_engine_read_pcm_frames(&backend.engine,output.data(),4800,nullptr),MA_SUCCESS);
    EXPECT_NEAR(output[output.size()-2],.3f*(1-std::exp(-5.f)),2e-5);
    EXPECT_NEAR(output.back(),.8f*(1-std::exp(-5.f)),2e-5);
    ma_engine_listener_set_direction(&backend.engine,0,0,0,1);
    ASSERT_EQ(ma_engine_read_pcm_frames(&backend.engine,output.data(),4800,nullptr),MA_SUCCESS);
    EXPECT_NEAR(output[output.size()-2],.3f,1e-4);
    EXPECT_NEAR(output.back(),.8f,1e-4);
    ma_sound_uninit(&source.sound); source.ready=false;
    ma_audio_buffer_uninit(&buffer);
}

TEST(SpatialAudio, ReportsGainProcessingThroughput) {
    constexpr unsigned frames=48000;
    std::vector<float> input(frames*2,1), output(frames*2);
    Bubble::stereo_gain_smoother processor;
    processor.set_sample_rate(48000);
    const auto begin=std::chrono::steady_clock::now();
    float checksum=0;
    for (unsigned voice=0;voice<64;++voice) {
        processor.set_target({float(voice)/64,1-float(voice)/64});
        processor.process(input.data(),output.data(),frames);
        checksum+=output.back();
    }
    const auto nanoseconds=std::chrono::duration<double,std::nano>(std::chrono::steady_clock::now()-begin).count();
    RecordProperty("ns_per_stereo_frame",nanoseconds/(64*frames));
    EXPECT_GT(checksum,0);
}
