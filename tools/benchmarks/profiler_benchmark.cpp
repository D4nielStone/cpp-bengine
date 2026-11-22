#include "profiling/profiler.hpp"
#include <barrier>
#include <iostream>
#include <thread>

int main() {
    constexpr int frames = 120, scopes = 1000;
    auto& profiler = Bubble::profiler::instance();
    for (const int threads : {1,2,4}) for (const bool enabled : {false,true}) {
        if (enabled && !BENGINE_PROFILING) continue;
        profiler.enabled = enabled;
        std::barrier start(threads+1), done(threads+1);
        std::vector<std::jthread> workers;
        for (int i=0;i<threads;++i) workers.emplace_back([&] {
            for(int frame=0;frame<frames;++frame) {
                start.arrive_and_wait();
                for(int i=0;i<scopes/threads;++i) { BUBBLE_PROFILE("benchmark","CPU"); }
                done.arrive_and_wait();
            }
        });
        const auto begin=std::chrono::steady_clock::now();
        for(int frame=0;frame<frames;++frame) {
            profiler.next_frame(1./60); start.arrive_and_wait(); done.arrive_and_wait();
        }
        const auto ns=std::chrono::duration<double,std::nano>(std::chrono::steady_clock::now()-begin).count();
        std::cout << threads << " threads / " << (enabled?"enabled":"disabled") << ": "
            << ns/(frames*scopes) << " ns/scope (1000 total/frame; includes frame collection and barriers)\n";
    }
#if BENGINE_PROFILING
    // Compare identical retained data with an external clock, alternating order.
    profiler.enabled=true;
    constexpr int snapshot_scopes=42;
    Bubble::profile_context_scope view("Scene","Geometry and lighting");
    std::cout << "snapshot workload: 240 frames x " << snapshot_scopes << " scopes\n";
    for(int frame=0;frame<240;++frame) {
        profiler.next_frame(1./60);
        for(int i=0;i<snapshot_scopes;++i) { BUBBLE_PROFILE("Skeleton update","Animation"); }
    }
    profiler.next_frame(1./60);
    std::size_t consumed=0;
    auto measure = [&](bool full) {
        const auto begin=std::chrono::steady_clock::now();
        for (int i=0;i<20;++i) {
            auto history=full ? profiler.snapshot() : profiler.summaries();
            if (!full && !history.empty()) {
                const auto selected=profiler.inspect(history.back().id);
                if(selected) consumed+=selected->events.size();
            }
            consumed+=history.size();
        }
        return std::chrono::duration<double,std::milli>(std::chrono::steady_clock::now()-begin).count()/20;
    };
    measure(false); measure(true);
    for(int pair=0;pair<3;++pair) {
        double baseline{}, candidate{};
        if (pair%2) { candidate=measure(false); baseline=measure(true); }
        else { baseline=measure(true); candidate=measure(false); }
        std::cout << "snapshot pair " << pair+1 << ": full=" << baseline << " ms; summaries+selected=" << candidate << " ms\n";
    }
    std::cout << "consumed=" << consumed << '\n';
#endif
}
