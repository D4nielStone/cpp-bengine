#include "foliage/foliage.hpp"
#include "util/mesh.hpp"
#include "loaders/shader.hpp"
#include "profiling/profiler.hpp"
#define GLFW_INCLUDE_NONE
#include <GLFW/glfw3.h>
#include <algorithm>
#include <cmath>
#include <limits>
#include <stdexcept>
#include <glm/gtc/type_ptr.hpp>

namespace Bubble {
namespace {
std::uint32_t hash(std::uint32_t x) {
    x ^= x >> 16; x *= 0x7feb352dU; x ^= x >> 15; x *= 0x846ca68bU; return x ^ (x >> 16);
}
float random(std::uint32_t& state) { state = hash(state + 0x9e3779b9U); return float(state >> 8) / 16777216.f; }
float smooth(float a, float b, float x) { x=std::clamp((x-a)/(b-a),0.f,1.f); return x*x*(3-2*x); }
}
float foliage_settings::ground_height(float x,float z) const {
    if (heights.empty()) return 0;
    const int cells=int(std::sqrt(heights.size()))-1;
    const float u=std::clamp(x/width+.5f,0.f,1.f)*cells;
    const float v=std::clamp(z/depth+.5f,0.f,1.f)*cells;
    const int i=std::min(int(u),cells-1), j=std::min(int(v),cells-1);
    const float fx=u-i,fz=v-j;
    const size_t a=j*(cells+1)+i,b=a+cells+1;
    if(fx+fz<=1) return heights[a]+fx*(heights[a+1]-heights[a])+fz*(heights[b]-heights[a]);
    return heights[b+1]+(1-fx)*(heights[b]-heights[b+1])+(1-fz)*(heights[a+1]-heights[b+1]);
}
bool foliage_settings::valid() const {
    if (!heights.empty()) {
        const auto side=size_t(std::sqrt(heights.size()));
        if(side<2 || side>49 || side*side!=heights.size()) return false;
        for(float y:heights) if(!std::isfinite(y) || std::abs(y)>10000) return false;
    }
    for (float x : {width,depth,chunk_size,density,near_distance,middle_distance,far_distance,transition,
            shadow_distance,wind,recovery,radius,min_scale,max_scale}) if (!std::isfinite(x)) return false;
    if (width<=0 || depth<=0 || width>10000 || depth>10000 || chunk_size<1 || chunk_size>256 ||
        density<0 || density>256 || near_distance<=0 || middle_distance<=near_distance ||
        far_distance<=middle_distance || far_distance>10000 || transition<=0 ||
        transition>std::min(middle_distance-near_distance,far_distance-middle_distance) ||
        shadow_distance<0 || shadow_distance>far_distance || wind<0 || wind>4 || recovery<=0 ||
        recovery>60 || radius<=0 || radius>32 || min_scale<=0 || max_scale<min_scale || max_scale>32 ||
        species.empty() || species.size()>32) return false;
    if (std::ceil(width/chunk_size)*std::ceil(depth/chunk_size)*species.size()>foliage::chunk_limit ||
        std::ceil(double(width)*depth*density)>foliage::instance_limit) return false;
    for (std::size_t i=0;i<species.size();++i) {
        if (species[i]>=4096) return false;
        for (std::size_t j=0;j<i;++j) if(species[i]==species[j]) return false;
    }
    for (const auto* lod : {&lod1,&lod2}) {
        if (!lod->empty() && lod->size()!=species.size()) return false;
        for (auto index:*lod) if(index>=4096) return false;
    }
    return true;
}
bool foliage_settings::analyze(const rapidjson::Value& source) {
    if (!source.IsObject()) return false;
    auto staged=*this;
    for (const auto& [key,field] : {std::pair{"width",&staged.width},{"depth",&staged.depth},
        {"chunk_size",&staged.chunk_size},{"density",&staged.density},{"near_distance",&staged.near_distance},
        {"middle_distance",&staged.middle_distance},{"far_distance",&staged.far_distance},
        {"transition",&staged.transition},{"shadow_distance",&staged.shadow_distance},{"wind",&staged.wind},
        {"recovery",&staged.recovery},{"radius",&staged.radius},{"min_scale",&staged.min_scale},{"max_scale",&staged.max_scale}}) {
        if (!source.HasMember(key)) continue;
        const auto& x=source[key];
        if (!x.IsNumber() || !std::isfinite(x.GetDouble()) || std::abs(x.GetDouble())>std::numeric_limits<float>::max()) return false;
        *field=x.GetFloat();
    }
    for (const auto& [key,field] : {std::pair{"seed",&staged.seed},{"player",&staged.player}}) {
        if (!source.HasMember(key)) continue;
        if (!source[key].IsUint()) return false;
        *field=source[key].GetUint();
    }
    for (const auto& [key,destination] : {std::pair{"species",&staged.species},{"lod1",&staged.lod1},{"lod2",&staged.lod2}}) {
        if (!source.HasMember(key)) continue;
        const auto& list=source[key];
        if (!list.IsArray() || list.Size()>32) return false;
        destination->clear();
        for (const auto& x:list.GetArray()) { if(!x.IsUint()) return false; destination->push_back(x.GetUint()); }
    }
    if (source.HasMember("heights")) {
        const auto& grid=source["heights"];
        if(!grid.IsArray() || grid.Size()>49*49) return false;
        staged.heights.clear();
        for(const auto& y:grid.GetArray()) {
            if(!y.IsNumber()) return false;
            staged.heights.push_back(y.GetFloat());
        }
    }
    if (!staged.valid()) return false;
    *this=std::move(staged); return true;
}
void foliage_settings::serialize(rapidjson::Value& target, rapidjson::Document::AllocatorType& a) const {
    target.SetObject();
    if(!heights.empty()) {
        rapidjson::Value grid(rapidjson::kArrayType);
        for(float y:heights) grid.PushBack(y,a);
        target.AddMember("heights",grid,a);
    }
    for (const auto& [key,x] : {std::pair{"width",width},{"depth",depth},{"chunk_size",chunk_size},
        {"density",density},{"near_distance",near_distance},{"middle_distance",middle_distance},
        {"far_distance",far_distance},{"transition",transition},{"shadow_distance",shadow_distance},
        {"wind",wind},{"recovery",recovery},{"radius",radius},{"min_scale",min_scale},{"max_scale",max_scale}})
        target.AddMember(rapidjson::StringRef(key),x,a);
    target.AddMember("seed",seed,a); target.AddMember("player",player,a);
    for (const auto& [key,source] : {std::pair{"species",&species},{"lod1",&lod1},{"lod2",&lod2}}) {
        rapidjson::Value list(rapidjson::kArrayType);
        for(auto x:*source) list.PushBack(x,a);
        target.AddMember(rapidjson::StringRef(key),list,a);
    }
}
float foliage::density_at(float d,const foliage_settings& s) {
    float result=1.f-.55f*smooth(s.near_distance-s.transition,s.near_distance,d);
    result-=.30f*smooth(s.middle_distance-s.transition,s.middle_distance,d);
    return result*(1-smooth(s.far_distance-s.transition,s.far_distance,d));
}
bool foliage::configure(const foliage_settings& settings) {
    if (!settings.valid()) return false;
    if (!instances_.empty() && settings==settings_) return true;
    std::vector<foliage_instance> instances;
    std::vector<foliage_chunk> chunks;
    const int nx=int(std::ceil(settings.width/settings.chunk_size)), nz=int(std::ceil(settings.depth/settings.chunk_size));
    std::uint32_t state=settings.seed;
    // Generate only on edits. Prefix order is deterministic and spatially unbiased for density LOD.
    for(int z=0;z<nz;++z) for(int x=0;x<nx;++x) {
        const float x0=x*settings.chunk_size-settings.width*.5f, z0=z*settings.chunk_size-settings.depth*.5f;
        const float w=std::min(settings.chunk_size,settings.width-x*settings.chunk_size);
        const float d=std::min(settings.chunk_size,settings.depth-z*settings.chunk_size);
        std::vector<std::vector<foliage_instance>> groups(settings.species.size());
        const double expected=double(w)*d*settings.density;
        auto count=std::size_t(expected);
        if(random(state)<expected-count) ++count;
        if(instances.size()+count>instance_limit) return false;
        for(std::size_t i=0;i<count;++i) {
            const float px=x0+random(state)*w, pz=z0+random(state)*d;
            const float yaw=random(state)*6.283185307f;
            const float scale=settings.min_scale+random(state)*(settings.max_scale-settings.min_scale);
            const float tint=.8f+.4f*random(state), rank=random(state);
            const auto species=std::min(std::size_t(random(state)*groups.size()),groups.size()-1);
            groups[species].push_back({{px,settings.ground_height(px,pz),pz,yaw},{scale,tint,rank,0}});
        }
        for(std::size_t i=0;i<groups.size();++i) {
            for (std::size_t j=0;j<groups[i].size();++j) groups[i][j].scale_tint.z=float(j)/groups[i].size();
            float low=0, high=0;
            if(!groups[i].empty()) {
                low=high=groups[i].front().position_yaw.y;
                for(const auto& plant:groups[i]) {
                    low=std::min(low,plant.position_yaw.y);
                    high=std::max(high,plant.position_yaw.y);
                }
            }
            chunks.push_back({{x0+w*.5f,(high+low)*.5f,z0+d*.5f},glm::length(glm::vec3{w,high-low,d})*.5f,
                settings.species[i],std::uint32_t(instances.size()),std::uint32_t(groups[i].size())});
            instances.insert(instances.end(),groups[i].begin(),groups[i].end());
        }
    }
    settings_=settings; instances_.swap(instances); chunks_.swap(chunks); dirty_=true;
    previous_player_.reset(); time_=-1; return true;
}
foliage::~foliage() { release_graphics_resources(); }
void foliage::release_graphics_resources() {
    if (!buffer_ && !buffer_texture_ && !textures_[0] && !framebuffer_ && !fullscreen_vao_) return;
    if (!glfwGetCurrentContext() || context_!=glfwGetCurrentContext()) {
        buffer_=buffer_texture_=framebuffer_=fullscreen_vao_=textures_[0]=textures_[1]=0;
        dirty_=true; time_=-1; previous_player_.reset(); return;
    }
    if(buffer_texture_) glDeleteTextures(1,&buffer_texture_);
    buffer_texture_=0;
    if(buffer_) glDeleteBuffers(1,&buffer_);
    if(framebuffer_) glDeleteFramebuffers(1,&framebuffer_);
    if(textures_[0]) glDeleteTextures(2,textures_);
    if(fullscreen_vao_) glDeleteVertexArrays(1,&fullscreen_vao_);
    buffer_=framebuffer_=fullscreen_vao_=textures_[0]=textures_[1]=0;
    dirty_=true; time_=-1; previous_player_.reset();
}
void foliage::prepare(double now,const std::optional<glm::vec3>& player) {
    BUBBLE_PROFILE("Foliage preparation","Render");
    if (!glfwGetCurrentContext()) return;
    if (context_!=glfwGetCurrentContext()) { release_graphics_resources(); context_=glfwGetCurrentContext(); }
    if (chunks_.empty()) configure(settings_);
    GLint array=0; glGetIntegerv(GL_ARRAY_BUFFER_BINDING,&array);
    if (dirty_) {
        GLint maximum_texels; glGetIntegerv(GL_MAX_TEXTURE_BUFFER_SIZE,&maximum_texels);
        if (instances_.size()*2>std::size_t(maximum_texels)) {
            std::cerr << "[foliage] Field exceeds GL_MAX_TEXTURE_BUFFER_SIZE; reduce density or split the field.\n";
            release_graphics_resources(); dirty_=false; return;
        }
        if (!buffer_) glGenBuffers(1,&buffer_);
        glBindBuffer(GL_ARRAY_BUFFER,buffer_);
        glBufferData(GL_ARRAY_BUFFER,instances_.size()*sizeof(foliage_instance),instances_.data(),GL_STATIC_DRAW);
        BUBBLE_COUNTER("foliage_upload_bytes",instances_.size()*sizeof(foliage_instance));
        glBindBuffer(GL_ARRAY_BUFFER,array);
    }
    if (!buffer_) return;
    GLint active,texture,draw,read,vao,program,viewport[4];
    glGetIntegerv(GL_ACTIVE_TEXTURE,&active); glActiveTexture(GL_TEXTURE12);
    glGetIntegerv(GL_TEXTURE_BINDING_2D,&texture);
    glGetIntegerv(GL_DRAW_FRAMEBUFFER_BINDING,&draw); glGetIntegerv(GL_READ_FRAMEBUFFER_BINDING,&read);
    glGetIntegerv(GL_VERTEX_ARRAY_BINDING,&vao); glGetIntegerv(GL_CURRENT_PROGRAM,&program); glGetIntegerv(GL_VIEWPORT,viewport);
    const bool depth=glIsEnabled(GL_DEPTH_TEST),blend=glIsEnabled(GL_BLEND),scissor=glIsEnabled(GL_SCISSOR_TEST),cull=glIsEnabled(GL_CULL_FACE);
    GLboolean mask[4]; glGetBooleanv(GL_COLOR_WRITEMASK,mask);
    glDisable(GL_DEPTH_TEST); glDisable(GL_BLEND); glDisable(GL_SCISSOR_TEST); glDisable(GL_CULL_FACE); glColorMask(1,1,1,1);
    if (!textures_[0]) {
        glGenTextures(2,textures_); glGenFramebuffers(1,&framebuffer_); glGenVertexArrays(1,&fullscreen_vao_);
        dirty_=true;
    }
    if (dirty_) for(unsigned tex:textures_) {
        glBindTexture(GL_TEXTURE_2D,tex);
        glTexImage2D(GL_TEXTURE_2D,0,GL_RGBA16F,256,256,0,GL_RGBA,GL_FLOAT,nullptr);
        glTexParameteri(GL_TEXTURE_2D,GL_TEXTURE_MIN_FILTER,GL_LINEAR); glTexParameteri(GL_TEXTURE_2D,GL_TEXTURE_MAG_FILTER,GL_LINEAR);
        glTexParameteri(GL_TEXTURE_2D,GL_TEXTURE_WRAP_S,GL_CLAMP_TO_EDGE); glTexParameteri(GL_TEXTURE_2D,GL_TEXTURE_WRAP_T,GL_CLAMP_TO_EDGE);
    }
    commons::shader update("ambient_occlusion.vert","foliage_interaction.frag");
    update.use();
    const float delta=time_<0 ? 0.f : float(std::max(0.,now-time_));
    update.setInt("previousMap",12); update.setBool("resetMap",dirty_);
    update.setFloat("decay",std::exp(-delta/settings_.recovery));
    update.setVec2("fieldSize",settings_.width,settings_.depth);
    update.setFloat("radius",settings_.radius); update.setBool("hasPlayer",player.has_value());
    const auto end=player.value_or(glm::vec3{}), start=previous_player_.value_or(end);
    update.setVec2("segmentStart",start.x,start.z); update.setVec2("segmentEnd",end.x,end.z);
    glBindFramebuffer(GL_FRAMEBUFFER,framebuffer_);
    glFramebufferTexture2D(GL_FRAMEBUFFER,GL_COLOR_ATTACHMENT0,GL_TEXTURE_2D,textures_[1-current_],0);
    if (glCheckFramebufferStatus(GL_FRAMEBUFFER)==GL_FRAMEBUFFER_COMPLETE) {
        glBindTexture(GL_TEXTURE_2D,textures_[current_]); glViewport(0,0,256,256); glBindVertexArray(fullscreen_vao_);
        glDrawArrays(GL_TRIANGLES,0,3);
        BUBBLE_COUNTER("foliage_interaction_passes",1);
        current_=1-current_; dirty_=false;
        time_=now; previous_player_=player;
    }
    glBindFramebuffer(GL_DRAW_FRAMEBUFFER,draw); glBindFramebuffer(GL_READ_FRAMEBUFFER,read);
    glViewport(viewport[0],viewport[1],viewport[2],viewport[3]); glBindVertexArray(vao); glUseProgram(program);
    glBindTexture(GL_TEXTURE_2D,texture); glActiveTexture(active); glColorMask(mask[0],mask[1],mask[2],mask[3]);
    if(depth) glEnable(GL_DEPTH_TEST); if(blend) glEnable(GL_BLEND); if(scissor) glEnable(GL_SCISSOR_TEST); if(cull) glEnable(GL_CULL_FACE);
    BUBBLE_COUNTER("foliage_resident_instances",instances_.size());
    BUBBLE_COUNTER("foliage_resident_bytes",instances_.size()*sizeof(foliage_instance)+256*256*8*2);
}
void foliage::draw(commons::mesh& mesh,std::size_t mesh_index,commons::shader& shader,
        const glm::mat4& parent,const glm::mat4& clip,const glm::vec3& eye,bool shadow) {
    if(!buffer_ || dirty_ || (shadow && settings_.shadow_distance<=0)) return;
    BUBBLE_PROFILE("Foliage chunks","Render");
    if(!mesh.isLoaded()) mesh.load();
    float geometry_radius=0;
    for(const auto& vertex:mesh.vertices()) geometry_radius=std::max(geometry_radius,
        glm::length(glm::vec3(vertex.position.x,vertex.position.y,vertex.position.z)));
    const glm::mat3 linear{parent};
    const auto gram=glm::transpose(linear)*linear;
    float squared_stretch=0;
    for (int row=0;row<3;++row) {
        float bound=0;
        for (int column=0;column<3;++column) bound+=std::abs(gram[column][row]);
        squared_stretch=std::max(squared_stretch,bound);
    }
    // A Gram-matrix row-sum bound is exact for ordinary TRS and conservative for shear.
    const float stretch=std::sqrt(squared_stretch);
    if (!std::isfinite(stretch) || stretch<=0) return;
    shader.setMat4("model",glm::value_ptr(parent)); shader.setVec3("foliageEye",eye.x,eye.y,eye.z);
    shader.setVec4("foliageLOD",{settings_.near_distance,settings_.middle_distance,settings_.far_distance,settings_.transition});
    shader.setBool("shadowPass",shadow); shader.setFloat("foliageShadowDistance",settings_.shadow_distance);
    shader.setFloat("windStrength",settings_.wind); shader.setInt("interactionMap",12);
    shader.setVec2("fieldSize",settings_.width,settings_.depth);
    GLint vao,array,active,texture; glGetIntegerv(GL_VERTEX_ARRAY_BINDING,&vao); glGetIntegerv(GL_ARRAY_BUFFER_BINDING,&array);
    glGetIntegerv(GL_ACTIVE_TEXTURE,&active); glActiveTexture(GL_TEXTURE12); glGetIntegerv(GL_TEXTURE_BINDING_2D,&texture);
    glBindTexture(GL_TEXTURE_2D,textures_[current_]); glBindVertexArray(mesh.getVertexArray()); glBindBuffer(GL_ARRAY_BUFFER,buffer_);
    glActiveTexture(GL_TEXTURE11);
    GLint previous_buffer_texture; glGetIntegerv(GL_TEXTURE_BINDING_BUFFER,&previous_buffer_texture);
    if (!buffer_texture_) {
        glGenTextures(1,&buffer_texture_); glBindTexture(GL_TEXTURE_BUFFER,buffer_texture_);
        glTexBuffer(GL_TEXTURE_BUFFER,GL_RGBA32F,buffer_);
    } else glBindTexture(GL_TEXTURE_BUFFER,buffer_texture_);
    shader.setInt("instanceBuffer",11);
    const bool cull=glIsEnabled(GL_CULL_FACE); glDisable(GL_CULL_FACE);
    const glm::mat4 rows=glm::transpose(clip);
    std::array<glm::vec4,6> planes{rows[3]+rows[0],rows[3]-rows[0],rows[3]+rows[1],rows[3]-rows[1],rows[3]+rows[2],rows[3]-rows[2]};
    for(auto& p:planes) p/=glm::length(glm::vec3(p));
    constexpr std::array<const char*,6> plane_names{
        "cullPlane[0]","cullPlane[1]","cullPlane[2]","cullPlane[3]","cullPlane[4]","cullPlane[5]"};
    for(size_t i=0;i<planes.size();++i) {
        const auto& p=planes[i];
        shader.setVec4(plane_names[i],{p.x,p.y,p.z,p.w});
    }
    const float plant_radius=geometry_radius*(1+settings_.wind+1.5f)*stretch;
    shader.setFloat("plantRadius",plant_radius);
    for(const auto& chunk:chunks_) {
        if(!chunk.count) continue;
        const auto slot=std::size_t(std::find(settings_.species.begin(),settings_.species.end(),chunk.species)-settings_.species.begin());
        const auto mid=settings_.lod1.empty()?chunk.species:settings_.lod1[slot];
        const auto far=settings_.lod2.empty()?mid:settings_.lod2[slot];
        const glm::vec3 levels{chunk.species==mesh_index?1.f:0.f,mid==mesh_index?1.f:0.f,far==mesh_index?1.f:0.f};
        if (levels==glm::vec3{0}) continue;
        shader.setVec3("geometryLevels",levels.x,levels.y,levels.z);
        const auto center=glm::vec3(parent*glm::vec4(chunk.center,1));
        const float radius=chunk.radius*stretch+plant_radius*settings_.max_scale;
        bool visible=true;
        bool crosses_plane=false;
        for(const auto& p:planes) {
            const auto side=glm::dot(glm::vec3(p),center)+p.w;
            if(side < -radius) { visible=false; break; }
            if(side < radius) crosses_plane=true;
        }
        if(!visible) continue;
        // LOD is evaluated at roots, independently of plant height and deformation bounds.
        const float root_radius=chunk.radius*stretch;
        const float distance=std::max(0.f,glm::length(center-eye)-root_radius);
        const float maximum_distance=glm::length(center-eye)+root_radius;
        const float begin=levels.x>0 ? 0.f : levels.y>0 ? settings_.near_distance-settings_.transition : settings_.middle_distance-settings_.transition;
        const float end=levels.z>0 ? settings_.far_distance : levels.y>0 ? settings_.middle_distance : settings_.near_distance;
        if (distance>end || maximum_distance<begin) continue;
        if(distance>settings_.far_distance || (shadow && distance>settings_.shadow_distance)) continue;
        // The shader performs smooth density transitions. Prefix trimming avoids submitting distant discarded plants.
        const auto count=std::uint32_t(std::ceil(chunk.count*density_at(distance,settings_)));
        if(!count) continue;
        shader.setBool("cullPlants",crosses_plane);
        shader.setInt("instanceOffset",chunk.first);
        glDrawElementsInstanced(GL_TRIANGLES,mesh.indices().size(),GL_UNSIGNED_INT,nullptr,count);
#if BENGINE_PROFILING
        profiler::instance().draw_instanced(mesh.indices().size()*count,mesh.indices().size()/3*count,count);
#endif
        BUBBLE_COUNTER("foliage_visible_chunks",1);
    }
    glBindTexture(GL_TEXTURE_BUFFER,previous_buffer_texture); glActiveTexture(GL_TEXTURE12);
    if(cull) glEnable(GL_CULL_FACE);
    glBindVertexArray(vao); glBindBuffer(GL_ARRAY_BUFFER,array); glBindTexture(GL_TEXTURE_2D,texture); glActiveTexture(active);
}
}
