#include <glad.h>
#define GLFW_INCLUDE_NONE
#include <GLFW/glfw3.h>
#include "foliage/foliage.hpp"
#include "util/mesh.hpp"
#include "profiling/profiler.hpp"
#include <glm/gtc/matrix_transform.hpp>
#include <glm/gtc/type_ptr.hpp>
#include <chrono>
#include <algorithm>
#include <iostream>
#include <numeric>
#include <filesystem>

int main(int argc,char** argv) {
    const auto output=argc>1 ? std::filesystem::path(argv[1]) : std::filesystem::current_path();
    std::filesystem::create_directories(output);
    if(!glfwInit()) return 1;
    glfwWindowHint(GLFW_VISIBLE,GLFW_FALSE); glfwWindowHint(GLFW_CONTEXT_VERSION_MAJOR,3);
    glfwWindowHint(GLFW_CONTEXT_VERSION_MINOR,3); glfwWindowHint(GLFW_OPENGL_PROFILE,GLFW_OPENGL_CORE_PROFILE);
    auto* window=glfwCreateWindow(1280,720,"Foliage benchmark",nullptr,nullptr);
    if(!window) {glfwTerminate();return 2;}
    glfwMakeContextCurrent(window);
    if(!gladLoadGLLoader(reinterpret_cast<GLADloadproc>(glfwGetProcAddress))) return 3;
    using result_fn=void(APIENTRY*)(GLuint,GLenum,GLuint64*);
    const auto query_result=reinterpret_cast<result_fn>(glfwGetProcAddress("glGetQueryObjectui64v"));
    if(!query_result) return 4;
    std::cout<<"GPU: "<<glGetString(GL_RENDERER)<<"\nOpenGL: "<<glGetString(GL_VERSION)<<'\n';
    {
    Bubble::foliage field; Bubble::foliage_settings settings;
    settings.width=32; settings.depth=32; settings.density=32; field.configure(settings);
    commons::mesh mesh({{{-.1f,0,0},{0,0,1},{0,0}},{{.1f,0,0},{0,0,1},{1,0}},{{0,.8f,0},{0,0,1},{.5f,1}}},{0,1,2},commons::material{});
    std::vector<commons::transform> poses(field.instances().size());
    for(std::size_t i=0;i<poses.size();++i) {
        const auto& p=field.instances()[i]; poses[i].set_position({p.position_yaw.x,0,p.position_yaw.z});
        poses[i].set_rotation({0,glm::degrees(p.position_yaw.w),0}); poses[i].set_scale({p.scale_tint.x,p.scale_tint.x,p.scale_tint.x});
    }
    mesh.setInstances(std::move(poses)); mesh.load();
    const glm::vec3 eye{0,6,18};
    const auto view=glm::lookAt(eye,glm::vec3{0,0,0},glm::vec3{0,1,0});
    const auto projection=glm::perspective(glm::radians(70.f),1280.f/720,.1f,100.f);
    for(bool foliage:{false,true}) {
        commons::shader shader(foliage?"foliage.vert":"vegetation_wind.vert","pbr.frag");
        constexpr int frames=300,warmup=60;
        std::vector<GLuint> queries(frames); glGenQueries(frames,queries.data());
        std::vector<double> cpu,gpu; std::vector<std::uint64_t> frame_ids;
        auto previous_frame=std::chrono::steady_clock::now();
        Bubble::profiler::instance().enabled=true;
        for(int i=-warmup;i<frames;++i) {
            glViewport(0,0,1280,720); glClearColor(0,0,0,1); glClear(GL_COLOR_BUFFER_BIT|GL_DEPTH_BUFFER_BIT);
            glEnable(GL_DEPTH_TEST); glDisable(GL_CULL_FACE); glDisable(GL_BLEND);
            const auto frame_start=std::chrono::steady_clock::now();
            Bubble::profiler::instance().next_frame(std::chrono::duration<double>(frame_start-previous_frame).count());
            previous_frame=frame_start;
            if(i>=0) frame_ids.push_back(Bubble::profiler::instance().frame_id.load());
            const auto start=std::chrono::steady_clock::now();
            if(i>=0) glBeginQuery(0x88BF,queries[i]);
            if(foliage) field.prepare((i+warmup)/60.,glm::vec3{float(std::sin(i*.02)*4),0,0});
            shader.use(); shader.setMat4("view",glm::value_ptr(view)); shader.setMat4("projection",glm::value_ptr(projection));
            shader.setMat4("model",glm::value_ptr(glm::mat4{1})); shader.setVec3("viewPos",eye.x,eye.y,eye.z);
            shader.setVec3("dirLight.ambient",.3f,.3f,.3f); shader.setVec3("dirLight.color",1.f,.8f,.5f);
            shader.setFloat("dirLight.intensity",1); shader.setVec3("dirLight.direction",.4f,-1.f,.3f);
            shader.setFloat("engineTime",(i+warmup)/60.f);
            commons::material_binding binding(mesh.material_configuration(),shader);
            shader.setBool("foliageEnabled",foliage);
            if(foliage) field.draw(mesh,0,shader,glm::mat4{1},projection*view,eye,false); else mesh.draw(shader);
            if(i>=0) glEndQuery(0x88BF);
            glFlush();
            const double elapsed=std::chrono::duration<double,std::milli>(std::chrono::steady_clock::now()-start).count();
            if(i>=0) cpu.push_back(elapsed);
        }
        Bubble::profiler::instance().next_frame(std::chrono::duration<double>(std::chrono::steady_clock::now()-previous_frame).count());
        glFinish(); // Benchmark completion only; the runtime path has no synchronous readback.
        for(std::size_t i=0;i<queries.size();++i) {
            GLuint64 ns{};query_result(queries[i],GL_QUERY_RESULT,&ns);gpu.push_back(ns/1.e6);
            Bubble::profiler::instance().gpu(frame_ids[i],ns/1.e6);
        }
        auto report=[](std::vector<double> values) {std::sort(values.begin(),values.end());std::cout<<std::accumulate(values.begin(),values.end(),0.)/values.size()<<", p95 "<<values[std::size_t(values.size()*.95)];};
        std::cout<<(foliage?"foliage":"uniform_batches")<<" CPU submission ms ";report(cpu);std::cout<<" GPU ms ";report(gpu);
        auto snapshot=Bubble::profiler::instance().snapshot();
        if(!snapshot.empty()) {const auto& frame=snapshot.back();std::cout<<" mesh draws "<<frame.draw_calls;
            for(const auto& counter:frame.counters) if(counter.name=="instances_submitted" || counter.name=="foliage_interaction_passes")
                std::cout<<" "<<counter.name<<" "<<counter.value;
            std::cout<<"\n";}
        std::string error;
        if(!Bubble::profiler::instance().export_capture(output/(foliage?"foliage.capture.json":"instances.capture.json"),false,error)) {
            std::cerr<<error<<'\n'; return 5;
        }
        glDeleteQueries(frames,queries.data());
    }
    std::cout<<"baseline CPU transform storage lower bound "<<mesh.instances().size()*sizeof(commons::transform)<<" bytes (excludes pointed allocations)\n";
    std::cout<<"resident plants "<<field.instances().size()<<" compact bytes "<<field.instances().size()*sizeof(Bubble::foliage_instance)<<" interaction bytes "<<256*256*8*2<<'\n';
    commons::desload_shaders();
    }
    glfwDestroyWindow(window);glfwTerminate();
}
