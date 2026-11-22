#include <gtest/gtest.h>
#include "profiling/profiler.hpp"
#include <rapidjson/document.h>
#include <fstream>
#include <algorithm>
#include <thread>
#include <limits>

TEST(Profiler, StatisticsUseNearestRankAndRejectInvalidValues) {
    std::vector<Bubble::profile_frame> frames(100);
    for (std::size_t i=0; i<100; ++i) frames[i].ms=i+1;
    frames.push_back({}); frames.back().ms=std::numeric_limits<double>::quiet_NaN();
    const auto s=Bubble::summarize_frames(frames);
    EXPECT_DOUBLE_EQ(s.mean,50.5); EXPECT_DOUBLE_EQ(s.median,50.5);
    EXPECT_DOUBLE_EQ(s.p95,95); EXPECT_DOUBLE_EQ(s.p99,99);
    EXPECT_DOUBLE_EQ(s.minimum,1); EXPECT_DOUBLE_EQ(s.maximum,100);
}
#if BENGINE_PROFILING
TEST(Profiler, NestedScopesThreadsBoundedHistoryAndExport) {
    auto& p=Bubble::profiler::instance(); p.enabled=true; p.next_frame(.016);
    {
        BUBBLE_PROFILE("outer", "test");
        { BUBBLE_PROFILE("quoted\"child", "test"); }
        std::thread worker([] { BUBBLE_PROFILE("worker", "task"); }); worker.join();
    }
    p.draw(12,4); p.next_frame(.02);
    auto frames=p.snapshot(); const auto& f=frames.back();
    ASSERT_EQ(f.events.size(),3u); EXPECT_EQ(f.draw_calls,1u); EXPECT_EQ(f.triangles,4u);
    const auto& child=f.events[0]; const auto& outer=f.events.back();
    EXPECT_EQ(child.parent,outer.id); EXPECT_GE(outer.total_us,outer.self_us);
    EXPECT_NE(f.events[1].thread,outer.thread); EXPECT_EQ(f.events[1].parent,0u);
    const auto path=std::filesystem::temp_directory_path()/("bubble-profile-test-"+std::to_string(f.id)+".json");
    std::filesystem::remove(path); std::string error;
    ASSERT_TRUE(p.export_capture(path,true,error)) << error;
    std::ifstream in(path); std::string json((std::istreambuf_iterator<char>(in)),{});
    rapidjson::Document doc; doc.Parse(json.c_str()); ASSERT_FALSE(doc.HasParseError());
    ASSERT_TRUE(doc["traceEvents"].IsArray()); EXPECT_GE(doc["traceEvents"].Size(),3u);
    EXPECT_FALSE(p.export_capture(path,false,error)); std::filesystem::remove(path);
    for(int i=0;i<300;++i) p.next_frame(.01);
    EXPECT_EQ(p.snapshot().size(),240u);
}
TEST(Profiler, ScopeOverflowIsVisibleAndPauseDoesNotRecord) {
    auto& p=Bubble::profiler::instance(); p.enabled=true; p.next_frame(.01);
    for(int i=0;i<4100;++i) { BUBBLE_PROFILE("scope", "test"); }
    p.next_frame(.01); auto frames=p.snapshot();
    EXPECT_EQ(frames.back().events.size(),4096u); EXPECT_EQ(frames.back().dropped,4u);
    const auto count=frames.size(); p.enabled=false;
    { BUBBLE_PROFILE("disabled", "test"); } p.next_frame(.01);
    EXPECT_EQ(p.snapshot().size(),count); p.enabled=true;
}
#endif
#if BENGINE_PROFILING
TEST(Profiler, WorkerSpanningFrameBoundaryKeepsOriginalFrame) {
    auto& p=Bubble::profiler::instance(); p.enabled=true; p.next_frame(.01);
    const auto id=p.frame_id.load();
    {
        BUBBLE_PROFILE("long task", "task");
        p.next_frame(.01);
    }
    const auto frames=p.snapshot();
    ASSERT_EQ(frames.back().id,id); ASSERT_EQ(frames.back().events.size(),1u);
    EXPECT_EQ(frames.back().events.front().name,"long task");
}
#else
TEST(Profiler, DisabledBuildDoesNotEvaluateScopeArgumentsOrRecordDraws) {
    int calls = 0;
    BUBBLE_PROFILE((++calls, "disabled"), "test");
    EXPECT_EQ(calls, 0);
    auto& p = Bubble::profiler::instance();
    p.next_frame(.01); p.draw(3, 1); p.next_frame(.01);
    EXPECT_TRUE(p.snapshot().empty());
}
#endif
TEST(Profiler, JsonUsesNullForUnavailableGpuAndPreservesExistingFiles) {
    const auto stamp = std::chrono::steady_clock::now().time_since_epoch().count();
    const auto path = std::filesystem::temp_directory_path()/("bubble-profile-json-"+std::to_string(stamp)+".json");
    std::vector<Bubble::profile_frame> frames(1); frames.front().id = 7;
    frames.front().gpu_passes.emplace_back("SSAO/HBAO", 2.5);
    std::string error;
    ASSERT_TRUE(Bubble::profiler::export_frames(frames, path, false, error)) << error;
    std::ifstream in(path); std::string json((std::istreambuf_iterator<char>(in)), {});
    rapidjson::Document doc; doc.Parse(json.c_str()); ASSERT_FALSE(doc.HasParseError());
    ASSERT_EQ(doc["frames"].Size(), 1u); EXPECT_TRUE(doc["frames"][0]["gpu_ms"].IsNull());
    EXPECT_DOUBLE_EQ(doc["frames"][0]["gpu_passes_ms"]["SSAO/HBAO"].GetDouble(), 2.5);
    EXPECT_FALSE(Bubble::profiler::export_frames({}, path, true, error));
    std::ifstream unchanged(path); std::string contents((std::istreambuf_iterator<char>(unchanged)), {});
    EXPECT_EQ(contents, json); std::filesystem::remove(path);
}

#if BENGINE_PROFILING
TEST(Profiler, LongUtf8NamesExportValidJson) {
    auto& p=Bubble::profiler::instance(); p.enabled=true; p.next_frame(.01);
    const auto name=std::string(255,'x')+"\xc3\xa9";
    const auto category=std::string(63,'x')+"\xc3\xa9";
    { Bubble::profile_scope scope(name.c_str(),category.c_str()); }
    p.next_frame(.01);
    const auto frames=p.snapshot();
    ASSERT_EQ(frames.back().events.size(),1u);
    EXPECT_EQ(frames.back().events.front().name,std::string(255,'x'));
    EXPECT_EQ(frames.back().events.front().category,std::string(63,'x'));
    const auto path=std::filesystem::temp_directory_path()/("bubble-utf8-test-"+std::to_string(std::chrono::steady_clock::now().time_since_epoch().count())+".json");
    std::string error;
    ASSERT_TRUE(Bubble::profiler::export_frames(frames,path,true,error)) << error;
    std::ifstream in(path); std::string bytes((std::istreambuf_iterator<char>(in)),{});
    rapidjson::Document doc; doc.Parse<rapidjson::kParseValidateEncodingFlag>(bytes.c_str());
    EXPECT_FALSE(doc.HasParseError());
    std::filesystem::remove(path);
}
#endif
#if BENGINE_PROFILING
TEST(Profiler, ViewContextsAreNestedThreadLocalAndCountSubmissions) {
    auto& p=Bubble::profiler::instance(); p.enabled=true; p.next_frame(.01);
    {
        Bubble::profile_context_scope view("Scene","Directional shadow",7,1280,720);
        { BUBBLE_PROFILE("Shadows","Render"); p.draw_instanced(30,10,5); BUBBLE_COUNTER("shadow_casters",1); }
        std::thread worker([] { BUBBLE_PROFILE("Worker","Task"); }); worker.join();
        { Bubble::profile_context_scope game("Game","Render"); BUBBLE_PROFILE("Render","Render"); }
        EXPECT_STREQ(Bubble::current_profile_context().view,"Scene");
    }
    EXPECT_STREQ(Bubble::current_profile_context().view,"");
    p.next_frame(.02);
    const auto frames=p.snapshot(); const auto& f=frames.back();
    ASSERT_EQ(f.events.size(),3u); EXPECT_EQ(f.events[0].view,"Scene");
    EXPECT_EQ(f.events[1].view,""); EXPECT_EQ(f.events[2].view,"Game");
    EXPECT_EQ(f.draw_calls,1); EXPECT_EQ(f.triangles,10);
    auto c=std::find_if(f.counters.begin(),f.counters.end(),[](const auto& c){return c.name=="instances_submitted";});
    ASSERT_NE(c,f.counters.end()); EXPECT_EQ(c->value,5); EXPECT_EQ(c->view,"Scene"); EXPECT_EQ(c->phase,"Directional shadow");
}
TEST(Profiler, SummaryAvoidsEventCopiesAndInspectionPreservesFullCapture) {
    auto& p=Bubble::profiler::instance(); p.enabled=true; p.next_frame(.01);
    { BUBBLE_PROFILE("retained","test"); } p.next_frame(.01);
    const auto summary=p.summaries(); ASSERT_FALSE(summary.empty());
    EXPECT_TRUE(summary.back().events.empty());
    const auto selected=p.inspect(summary.back().id); ASSERT_TRUE(selected);
    ASSERT_EQ(selected->events.size(),1); EXPECT_EQ(selected->events[0].name,"retained");
    EXPECT_FALSE(p.inspect(std::numeric_limits<std::uint64_t>::max()));
    EXPECT_EQ(p.snapshot().back().events.size(),1);
}
TEST(Profiler, QueryCoverageSeparatesViewsAndKeepsPendingIncomplete) {
    auto& p=Bubble::profiler::instance(); p.enabled=true; p.next_frame(.01);
    const auto id=p.frame_id.load();
    p.query(id,"Scene","Shadows","Spot shadow 0",2,0,0,0,7,1280,720);
    p.query(id,"Game","Shadows","Spot shadow 0",1,0,1);
    p.next_frame(.01);
    p.query(id,"Scene","Shadows","Spot shadow 0",0,1,0,2,7,1280,720);
    auto f=p.inspect(id); ASSERT_TRUE(f); ASSERT_EQ(f->queries.size(),2);
    EXPECT_FALSE(f->queries[0].complete()); EXPECT_EQ(f->queries[0].completed,1);
    p.query(id,"Scene","Shadows","Spot shadow 0",0,1,0,3,7,1280,720);
    f=p.inspect(id); EXPECT_TRUE(f->queries[0].complete()); EXPECT_DOUBLE_EQ(f->queries[0].ms,5);
    EXPECT_EQ(f->queries[0].width,1280); EXPECT_FALSE(f->queries[1].complete());
}
#endif
