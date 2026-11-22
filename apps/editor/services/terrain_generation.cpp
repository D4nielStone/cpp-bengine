#include "terrain_generation.hpp"
#include <glm/gtc/noise.hpp>
#include <lua.hpp>
#include <cmath>
#include <fstream>
#include <iomanip>
#include <locale>
#include <memory>
#include <sstream>
#include <stdexcept>

namespace editor {
std::filesystem::path generate_terrain(const std::filesystem::path& directory,
    const std::string& expression, int cells, float size) {
    if (cells < 2 || cells > 48 || !std::isfinite(size) || size < 1 || size > 256 || expression.size()>4096)
        throw std::invalid_argument("Use 2–48 células e largura de 1–256.");
    std::unique_ptr<lua_State, decltype(&lua_close)> state(luaL_newstate(),lua_close);
    auto* lua = state.get();
    if (!lua) throw std::bad_alloc();
    luaL_requiref(lua,LUA_MATHLIBNAME,luaopen_math,1);
    lua_pop(lua,1);
    lua_pushcclosure(lua, [](lua_State* s) -> int {
        const glm::vec2 p{float(luaL_checknumber(s,1)),float(luaL_checknumber(s,2))};
        lua_pushnumber(s,glm::perlin(p));
        return 1;
    },0);
    lua_setglobal(lua,"perlin");
    auto limit=[](lua_State* s,lua_Debug*) { luaL_error(s,"Expressão de altura excedeu o limite."); };
    lua_sethook(lua,limit,LUA_MASKCOUNT,10000);
    const auto source = "return function(x,z) return " + expression + "\nend";
    if (luaL_loadbufferx(lua,source.data(),source.size(),"height","t") || lua_pcall(lua,0,1,0))
        throw std::runtime_error(lua_tostring(lua,-1));
    std::ostringstream obj, heights;
    obj.imbue(std::locale::classic()); heights.imbue(std::locale::classic());
    obj << std::setprecision(9) << "o Terrain\ns 1\n";
    heights << std::setprecision(9);
    for(int z=0;z<=cells;++z) for(int x=0;x<=cells;++x) {
        const float px=size*(float(x)/cells-.5f), pz=size*(float(z)/cells-.5f);
        lua_pushvalue(lua,1); lua_pushnumber(lua,px); lua_pushnumber(lua,pz);
        lua_sethook(lua,limit,LUA_MASKCOUNT,10000);
        if (lua_pcall(lua,2,1,0)) throw std::runtime_error(lua_tostring(lua,-1));
        const float y=float(lua_tonumber(lua,-1));
        if (lua_type(lua,-1)!=LUA_TNUMBER || !std::isfinite(y) || std::abs(y)>10000)
            throw std::runtime_error("Altura inválida na amostra do terreno.");
        lua_pop(lua,1);
        obj << "v " << px << ' ' << y << ' ' << pz << '\n';
        obj << "vt " << float(x)/cells << ' ' << float(z)/cells << '\n';
        if(x || z) heights << ',';
        heights << y;
    }
    auto face=[&](int a,int b,int c) {
        obj << "f " << a << '/' << a << ' ' << b << '/' << b << ' ' << c << '/' << c << '\n';
    };
    for(int z=0;z<cells;++z) for(int x=0;x<cells;++x) {
        const int a=z*(cells+1)+x+1,b=a+cells+1;
        face(a,b,a+1); face(a+1,b,b+1);
    }
    std::ostringstream script;
    script.imbue(std::locale::classic());
    script << std::setprecision(9) << "function setup()\n    local renderer = gameObject:GetComponent(\"Renderer\")\n"
           << "    renderer:ConfigureFoliage([[{\"width\":" << size << ",\"depth\":" << size
           << ",\"density\":4,\"heights\":[" << heights.str() << "]}]])\nend\n";
    auto folder=directory/"Terrain";
    for (int n=2;!std::filesystem::create_directory(folder);++n)
        folder=directory/("Terrain-"+std::to_string(n));
    try {
        auto write=[&](const char* name,const std::string& data) {
            std::ofstream output;
            output.exceptions(std::ios::badbit|std::ios::failbit);
            output.open(folder/name); output << data; output.close();
        };
        write("terrain.obj",obj.str());
        write("grass.lua",script.str());
    } catch (...) {
        std::filesystem::remove_all(folder);
        throw;
    }
    return folder;
}
}
