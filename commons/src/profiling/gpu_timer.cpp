#include "profiling/gpu_timer.hpp"
#include "profiling/profiler.hpp"
#include <glad.h>
#define GLFW_INCLUDE_NONE
#include <GLFW/glfw3.h>
namespace Bubble {
namespace {
constexpr GLenum timestamp_query = 0x8E28; // GL_TIMESTAMP (core 3.3 / ARB_timer_query).
using query_counter = void (APIENTRY*)(GLuint, GLenum);
using query_result = void (APIENTRY*)(GLuint, GLenum, GLuint64*);
}
gpu_timer::~gpu_timer() {
#if BENGINE_PROFILING
    for (const auto& s : samples_) if(s.pending)
        profiler::instance().query(s.frame,s.view.c_str(),pass_,s.detail.c_str(),0,0,1,0,s.camera,s.width,s.height);
    if (context_ && glfwGetCurrentContext() == context_)
        for (auto& s : samples_) if (s.query[0]) glDeleteQueries(2, s.query);
#endif
}
bool gpu_timer::begin() {
#if BENGINE_PROFILING
    const auto frame = profiler::instance().frame_id.load(std::memory_order_relaxed);
    const auto label = current_profile_context();
    const bool collecting = profiler::instance().enabled.load(std::memory_order_relaxed);
    if (collecting) profiler::instance().query(frame,label.view,pass_,label.phase,1,0,0,0,label.camera,label.width,label.height);
    auto skipped = [&] { if(collecting) profiler::instance().query(frame,label.view,pass_,label.phase,0,0,1,0,label.camera,label.width,label.height); return false; };
    auto* context = glfwGetCurrentContext();
    if (active_ || !context || (context_ && context_ != context) || !glad_glGenQueries || !glad_glGetQueryObjectiv || !glad_glGetQueryiv) return skipped();
    if (!context_) {
        context_ = context;
        const int major = glfwGetWindowAttrib(context, GLFW_CONTEXT_VERSION_MAJOR);
        const int minor = glfwGetWindowAttrib(context, GLFW_CONTEXT_VERSION_MINOR);
        if (major > 3 || (major == 3 && minor >= 3) || glfwExtensionSupported("GL_ARB_timer_query")) {
            query_counter_ = glfwGetProcAddress("glQueryCounter");
            query_result_ = glfwGetProcAddress("glGetQueryObjectui64v");
            GLint bits{}; glGetQueryiv(timestamp_query,GL_QUERY_COUNTER_BITS,&bits);
            if (!bits) { query_counter_=nullptr; query_result_=nullptr; }
        }
    }
    if (!query_counter_ || !query_result_) return skipped();
    for (auto& s : samples_) {
        if (s.pending) {
            GLint ready = GL_FALSE;
            glGetQueryObjectiv(s.query[1], GL_QUERY_RESULT_AVAILABLE, &ready);
            if (!ready) continue;
            GLuint64 start{}, end{};
            reinterpret_cast<query_result>(query_result_)(s.query[0], GL_QUERY_RESULT, &start);
            reinterpret_cast<query_result>(query_result_)(s.query[1], GL_QUERY_RESULT, &end);
            if (end >= start) {
                const auto ms = static_cast<double>(end-start)/1e6;
                profiler::instance().gpu(s.frame,ms,pass_);
                profiler::instance().query(s.frame,s.view.c_str(),pass_,s.detail.c_str(),0,1,0,ms,s.camera,s.width,s.height);
            } else profiler::instance().query(s.frame,s.view.c_str(),pass_,s.detail.c_str(),0,0,1,0,s.camera,s.width,s.height);
            s.pending = false;
        }
    }
    if (!profiler::instance().enabled.load(std::memory_order_relaxed)) return false;
    for (auto& s : samples_) if (!s.pending) {
        if (!s.query[0]) glGenQueries(2, s.query);
        s.frame = frame; s.view = label.view; s.detail = label.phase; s.camera=label.camera; s.width=label.width; s.height=label.height;
        reinterpret_cast<query_counter>(query_counter_)(s.query[0], timestamp_query); active_ = &s; break;
    }
    return active_ ? true : skipped();
#else
    return false;
#endif
}
void gpu_timer::end() {
#if BENGINE_PROFILING
    if (!active_) return;
    if (glfwGetCurrentContext() != context_) {
        profiler::instance().query(active_->frame,active_->view.c_str(),pass_,active_->detail.c_str(),0,0,1,0,active_->camera,active_->width,active_->height);
        active_ = nullptr; return;
    }
    reinterpret_cast<query_counter>(query_counter_)(active_->query[1], timestamp_query);
    active_->pending = true; active_ = nullptr;
#endif
}
}
