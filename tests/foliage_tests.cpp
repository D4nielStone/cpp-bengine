#include <gtest/gtest.h>
#include "foliage/foliage.hpp"
#include "components/renderer.hpp"
#include "components/terrain.hpp"
#include "procedural/terrain.hpp"

TEST(ProceduralTerrain, ChunkBoundariesAndFoliageAreDeterministic) {
    bubble::procedural_terrain_streamer a,b;
    ASSERT_TRUE(a.update(0.f,0.f));
    ASSERT_TRUE(b.update(0.f,0.f));
    ASSERT_EQ(a.loaded_chunk_count(),b.loaded_chunk_count());
    EXPECT_EQ(a.height_at(12.25f,-7.5f),b.height_at(12.25f,-7.5f));
    EXPECT_EQ(a.foliage_allowed(12.25f,-7.5f),b.foliage_allowed(12.25f,-7.5f));
    const auto c=a.chunk_at(31.9f,-0.1f,16);
    EXPECT_EQ(c,(bubble::procedural_chunk_coordinate{1, -1}));
    const float before=a.height_at(12.25f,-7.5f);
    bubble::procedural_terrain_settings settings=a.settings();
    settings.seed++;
    ASSERT_TRUE(a.configure(settings));
    ASSERT_TRUE(a.update(0.f,0.f));
    EXPECT_NE(before,a.height_at(12.25f,-7.5f));
}

TEST(ProceduralTerrain, StreamingLoadsAroundPlayerAndUnloadsDistantChunks) {
    bubble::procedural_terrain_streamer terrain;
    ASSERT_TRUE(terrain.update(0.f,0.f));
    const auto initial=terrain.loaded_chunk_count();
    EXPECT_GE(initial,9u);
    ASSERT_TRUE(terrain.update(0.f,0.f) == false);
    ASSERT_TRUE(terrain.update(400.f,400.f));
    EXPECT_EQ(terrain.loaded_chunk_count(),initial);
    for(const auto& [coordinate,chunk]:terrain.chunks()) {
        EXPECT_LE(std::abs(coordinate.x-25),5);
        EXPECT_LE(std::abs(coordinate.z-25),5);
    }
}

TEST(ProceduralTerrain, RebuildProducesIndexedTriangleMesh) {
    bubble::procedural_terrain_streamer streamer;
    ASSERT_TRUE(streamer.update(0.f, 0.f));
    commons::model model;
    commons::terrain terrain;
    terrain.streaming_enabled = true;
    terrain.chunk_size = streamer.settings().chunk_size;
    terrain.chunk_resolution = streamer.settings().resolution;
    terrain.streamer = streamer;
    ASSERT_TRUE(terrain.rebuild_model(model));
    ASSERT_EQ(model.meshes.size(), 1u);
    EXPECT_GT(model.meshes.front().vertices().size(), 1u);
    EXPECT_GT(model.meshes.front().indices().size(), 0u);
    EXPECT_EQ(model.meshes.front().indices().size() % 3u, 0u);
}

TEST(Foliage, DeterministicBoundedDistributionAndPrefixRanks) {
    bubble::foliage_settings s; s.width=16; s.depth=16; s.species={0,2};
    bubble::foliage a,b;
    ASSERT_TRUE(a.configure(s)); ASSERT_TRUE(b.configure(s));
    ASSERT_EQ(a.instances().size(),4096u); ASSERT_EQ(a.chunks().size(),8u);
    ASSERT_EQ(a.instances().size(),b.instances().size());
    for(std::size_t i=0;i<a.instances().size();++i) {
        EXPECT_EQ(a.instances()[i].position_yaw,b.instances()[i].position_yaw);
        EXPECT_EQ(a.instances()[i].scale_tint,b.instances()[i].scale_tint);
        EXPECT_LE(std::abs(a.instances()[i].position_yaw.x),8);
        EXPECT_LE(std::abs(a.instances()[i].position_yaw.z),8);
    }
    for(const auto& c:a.chunks()) for(std::size_t i=1;i<c.count;++i)
        EXPECT_GT(a.instances()[c.first+i].scale_tint.z,a.instances()[c.first+i-1].scale_tint.z);
    const auto previous=a.instances()[0].position_yaw;
    s.seed++; ASSERT_TRUE(a.configure(s)); EXPECT_NE(previous,a.instances()[0].position_yaw);
}
TEST(Foliage, InvalidConfigurationIsAtomicAndAllocationBounded) {
    bubble::foliage f; ASSERT_TRUE(f.configure({}));
    const auto previous=f.instances().size();
    auto s=f.settings(); s.density=10000;
    EXPECT_FALSE(f.configure(s)); EXPECT_EQ(f.instances().size(),previous);
    s=f.settings(); s.width=10000; s.depth=10000; EXPECT_FALSE(s.valid());
    s=f.settings(); s.species={0,0}; EXPECT_FALSE(s.valid());
    s=f.settings(); s.chunk_size=1; s.width=1000; s.depth=1000; s.density=0; EXPECT_FALSE(s.valid());
}
TEST(Foliage, DensityIsContinuousMonotonicAndReachesZero) {
    bubble::foliage_settings s;
    float previous=1;
    for(float d=0;d<50;d+=.01f) {
        const float next=bubble::foliage::density_at(d,s);
        EXPECT_LE(next,previous+.00001f); EXPECT_GE(next,0); previous=next;
    }
    EXPECT_FLOAT_EQ(bubble::foliage::density_at(50,s),0);
}
TEST(Foliage, RendererRoundTripAndMalformedDataPreserveField) {
    auto model=new commons::model();
    model->meshes.emplace_back(); commons::renderer r(model);
    rapidjson::Document input; input.Parse(R"({"foliage":{"seed":42,"density":3}})");
    ASSERT_TRUE(r.analyze_instances(input)); ASSERT_TRUE(r.foliage);
    rapidjson::Document saved(rapidjson::kObjectType);
    ASSERT_TRUE(r.serialize_instances(saved,saved.GetAllocator()));
    ASSERT_TRUE(saved.HasMember("foliage"));
    EXPECT_EQ(saved["foliage"]["seed"].GetUint(),42u);
    const auto previous=r.foliage;
    for(const char* text:{R"({"foliage":{"species":[99]}})",R"({"foliage":{"density":-1}})",R"({"foliage":false})"}) {
        rapidjson::Document bad; bad.Parse(text);
        EXPECT_FALSE(r.analyze_instances(bad)); EXPECT_EQ(previous,r.foliage);
    }
    ASSERT_TRUE(r.analyze_instances(saved)); EXPECT_EQ(r.foliage->settings().seed,42u);
}

TEST(Foliage, LodMappingsValidateAndRoundTripWithoutRebuildingUnchangedFields) {
    bubble::foliage_settings settings;
    settings.species={0,1};settings.lod1={2}; EXPECT_FALSE(settings.valid());
    settings.lod1={2,3};settings.lod2={4,5};ASSERT_TRUE(settings.valid());
    rapidjson::Document data; settings.serialize(data,data.GetAllocator());
    bubble::foliage_settings restored;ASSERT_TRUE(restored.analyze(data));EXPECT_EQ(restored,settings);
    bubble::foliage field;ASSERT_TRUE(field.configure(settings));
    const auto* instances=field.instances().data();ASSERT_TRUE(field.configure(settings));EXPECT_EQ(field.instances().data(),instances);
}

TEST(Foliage, RootsFollowBothTerrainTrianglesAndBoundsIncludeElevation) {
    bubble::foliage_settings s;
    s.width=s.depth=2; s.heights={0,2,4,10};
    EXPECT_FLOAT_EQ(s.ground_height(-.5f,-.5f),1.5f);
    EXPECT_FLOAT_EQ(s.ground_height(.5f,.5f),6.5f);
    bubble::foliage field;
    ASSERT_TRUE(field.configure(s));
    for(const auto& chunk:field.chunks()) for(unsigned i=0;i<chunk.count;++i) {
        glm::vec3 p{field.instances()[chunk.first+i].position_yaw};
        EXPECT_FLOAT_EQ(p.y,s.ground_height(p.x,p.z));
        EXPECT_LE(glm::distance(p,chunk.center),chunk.radius+.0001f);
    }
    rapidjson::Document json;
    s.serialize(json,json.GetAllocator());
    bubble::foliage_settings restored;
    ASSERT_TRUE(restored.analyze(json));
    EXPECT_EQ(restored.heights,s.heights);
    restored.heights.pop_back();
    EXPECT_FALSE(restored.valid());
}

TEST(Foliage, MeshCullingBoundsTrackGeometryEdits) {
    commons::mesh mesh({{{-3, 4, 0}, {}, {}}, {{1, -2, 0}, {}, {}}}, {}, {});
    EXPECT_EQ(mesh.local_bounds().center, glm::vec3(-1, 1, 0));
    EXPECT_EQ(mesh.local_bounds().half_extent, glm::vec3(2, 3, 0));
    EXPECT_FLOAT_EQ(mesh.local_bounds().origin_radius, 5.f);
    EXPECT_FLOAT_EQ(mesh.local_bounds().positive_height, 4.f);
    mesh.set_vertices({{{0, -8, 0}, {}, {}}});
    EXPECT_FLOAT_EQ(mesh.local_bounds().positive_height, 0.f);
    EXPECT_FLOAT_EQ(mesh.local_bounds().origin_radius, 8.f);
    mesh.set_vertices({});
    EXPECT_EQ(mesh.local_bounds().center, glm::vec3(0));
    EXPECT_FLOAT_EQ(mesh.local_bounds().origin_radius, 0.f);
}
