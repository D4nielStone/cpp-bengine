#include <ranges>
#include "creative_service.hpp"
#include "editor_connection.hpp"
#include <rapidjson/stringbuffer.h>
#include <rapidjson/writer.h>
#include "project_snapshot.hpp"
#include "editor/systems/project_creation_system.hpp"
#include "project/project_file_transaction.hpp"
#include "project/project_persistence_system.hpp"
#include "resources/animation_clip.hpp"
#include "loaders/editable_model.hpp"
#include <lua.hpp>
#include <algorithm>
#include <set>
#include <stdexcept>

namespace bubble::mcp {
namespace {
namespace fs = std::filesystem;
namespace files = editor::ui::project_files;
using rapidjson::Value;
using rapidjson::Document;
using Allocator = Document::AllocatorType;
const Value& field(const Value& value, const char* key) {
    static const Value empty;
    return value.IsObject() && value.HasMember(key) ? value[key] : empty;
}
std::string text(const Value& value) {
    if (!value.IsString()) throw std::runtime_error("Expected a string.");
    std::string result(value.GetString(), value.GetStringLength());
    if (result.find('\0') != std::string::npos) throw std::runtime_error("NUL is not allowed.");
    return result;
}
Value str(const std::string& value, Allocator& a) { return Value(value.c_str(), value.size(), a); }
bool inside(const fs::path& child, const fs::path& root) {
    const auto relative = child.lexically_relative(root);
    return !relative.empty() && relative != "." && *relative.begin() != "..";
}
fs::path confined(const fs::path& root, const std::string& name) {
    const fs::path relative(name);
    if (relative.empty() || relative.is_absolute()) throw std::runtime_error("Use a relative path.");
    auto current = root;
    for (const auto& part : relative) {
        if (part == ".." || part == ".") throw std::runtime_error("Path traversal is not allowed.");
        current /= part;
        if (fs::is_symlink(fs::symlink_status(current))) throw std::runtime_error("Symlinks are not allowed.");
    }
    if (!inside(current.lexically_normal(), root)) throw std::runtime_error("Path escapes workspace.");
    return current.lexically_normal();
}
std::string read(const fs::path& file) {
    if (!fs::is_regular_file(file) || fs::file_size(file) > 32 * 1024 * 1024)
        throw std::runtime_error("Expected a regular file of at most 32 MiB.");
    return files::read(file);
}
void validate_json(const Value& value, unsigned depth = 64) {
    if (!depth) throw std::runtime_error("JSON nesting exceeds 64 levels.");
    if (value.IsObject()) {
        std::set<std::string> names;
        for (const auto& member : std::ranges::subrange(value.MemberBegin(), value.MemberEnd())) {
            if (!names.insert(text(member.name)).second) throw std::runtime_error("Duplicate JSON key.");
            validate_json(member.value, depth - 1);
        }
    } else if (value.IsArray()) for (const auto& child : value.GetArray()) validate_json(child, depth - 1);
}
std::string compact(const Value& value) {
    rapidjson::StringBuffer buffer;
    rapidjson::Writer writer(buffer);
    value.Accept(writer);
    return {buffer.GetString(), buffer.GetSize()};
}
Document parse(const std::string& bytes) {
    Document doc;
    doc.Parse<rapidjson::kParseIterativeFlag | rapidjson::kParseValidateEncodingFlag>(bytes.data(), bytes.size());
    if (doc.HasParseError() || !doc.IsObject()) throw std::runtime_error("Expected a JSON object.");
    validate_json(doc);
    return doc;
}
void validate_scene(const Value& doc) {
    std::string error;
    if (text(field(doc, "format")) != "bubble-engine-scene" || !field(doc, "version").IsUint() ||
        doc["version"].GetUint() != 1 || !editor::ui::validate_scene_entities(field(doc, "entities"), error))
        throw std::runtime_error("Invalid scene: " + error);
}
unsigned number(const Value& args, const char* name, unsigned fallback, unsigned low, unsigned high) {
    const auto& value = field(args, name);
    if (value.IsNull()) return fallback;
    if (!value.IsUint() || value.GetUint() < low || value.GetUint() > high)
        throw std::runtime_error("Invalid numeric argument: " + std::string(name));
    return value.GetUint();
}
void references(const Value& value, const fs::path& root) {
    if (value.IsObject()) for (const auto& member : std::ranges::subrange(value.MemberBegin(), value.MemberEnd())) {
        const auto key = text(member.name);
        if ((key == "model" || key == "file" || key == "clip" || key == "material" || key == "directory") && member.value.IsString()) {
            const auto name = text(member.value);
            if (!name.empty()) confined(root, name);
        }
        if (key == "fragment_shaders" && member.value.IsArray())
            for (const auto& shader : member.value.GetArray()) if (shader.IsString() && shader.GetStringLength()) confined(root,text(shader));
        references(member.value, root);
    }
    else if (value.IsArray()) for (const auto& item : value.GetArray()) references(item, root);
}
void collect_missing_assets(const Value& value, const fs::path& root, std::set<std::string>& missing) {
    const auto check = [&](const Value& reference) {
        if (!reference.IsString()) return;
        const auto name = text(reference);
        if (!name.empty() && !fs::is_regular_file(confined(root, name)))
            missing.insert(name);
    };
    if (value.IsObject()) {
        for (const auto& member : std::ranges::subrange(value.MemberBegin(), value.MemberEnd())) {
            const auto key = text(member.name);
            if (key == "model" || key == "file" || key == "clip" ||
                key == "material" || key == "directory" || key == "fragment_shader" ||
                key == "tex_albedo" || key == "tex_normal" || key == "tex_metallic" ||
                key == "tex_roughness" || key == "tex_ao")
                check(member.value);
            else if (key == "fragment_shaders" && member.value.IsArray())
                for (const auto& shader : member.value.GetArray()) check(shader);
            collect_missing_assets(member.value, root, missing);
        }
    } else if (value.IsArray()) {
        for (const auto& item : value.GetArray())
            collect_missing_assets(item, root, missing);
    }
}
}

creative_service::creative_service(fs::path project, fs::path workspace, fs::path runtime, unsigned port)
    : m_project(std::move(project)), m_workspace(std::move(workspace)), m_runtime(std::move(runtime)),
      m_editor_port(port) {}

Document creative_service::live_request(std::string_view action, const Value* data) {
    if (!connected()) throw std::runtime_error("Connect with --editor-port first.");
    Document request(rapidjson::kObjectType);
    auto& memory = request.GetAllocator();
    if (data) request.CopyFrom(*data, memory);
    request.AddMember("token", str(editor_token(), memory), memory);
    request.AddMember("action", str(std::string(action), memory), memory);
    request.AddMember("project", str(m_project.string(), memory), memory);
    auto result = parse(call_editor(m_editor_port, compact(request)));
    if (result.HasMember("error")) throw std::runtime_error(text(result["error"]));
    return result;
}

Document creative_service::live_snapshot() {
    auto snapshot = live_request("snapshot");
    const fs::path active = text(field(snapshot, "project"));
    if (active.extension() != ".bengine" || (!m_workspace.empty() && !inside(active, m_workspace)))
        throw std::runtime_error("The editor project is outside the configured workspace.");
    m_project = active;
    return snapshot;
}
fs::path creative_service::path(const std::string& relative) const {
    if (m_project.empty()) throw std::runtime_error("Create or open a project first.");
    return confined(m_project.parent_path(), relative);
}
void creative_service::write(const fs::path& target, const std::string& contents, const Value& args) {
    std::string process_error;
    if (m_process.running(process_error)) throw std::runtime_error("Stop the active test before editing assets.");
    if (!process_error.empty()) throw std::runtime_error(process_error);
    if (connected()) {
        Document payload(rapidjson::kObjectType);
        auto& memory = payload.GetAllocator();
        payload.AddMember("path", str(target.lexically_relative(m_project.parent_path()).generic_string(), memory), memory);
        payload.AddMember("contents", str(contents, memory), memory);
        if (args.HasMember("expectedContents"))
            payload.AddMember("expectedContents", Value(args["expectedContents"], memory), memory);
        live_request("write_asset", &payload);
        return;
    }
    if (fs::exists(files::journal_path(target)))
        throw std::runtime_error("Pending save transaction; recover in the editor before editing.");
    if (fs::exists(target)) {
        if (!field(args, "expectedContents").IsString() || text(args["expectedContents"]) != read(target))
            throw std::runtime_error("File changed or expectedContents missing. Read the file and retry.");
    } else if (!field(args, "expectedContents").IsNull())
        throw std::runtime_error("File no longer exists.");
    fs::create_directories(target.parent_path());
    std::string error;
    if (!files::save(target, {{target, contents}}, error)) throw std::runtime_error(error);
}
fs::path creative_service::capture() const { return m_test.empty() ? fs::path{} : fs::path(m_test.string() + ".preview.png"); }

Value creative_service::call(std::string_view name, const Value& args, Allocator& a) {
    Value result(rapidjson::kObjectType);
    Document live;
    const bool needs_live = connected() && name != "test_status" && name != "stop_test" && name != "authoring_guide";
    if (needs_live) live = live_snapshot();
    const auto is_active = [&](const fs::path& target) {
        return needs_live && target == (m_project.parent_path() / text(live["manifest"]["scene"])).lexically_normal();
    };
    const auto replace_live = [&](const Value& scene) {
        if (!field(args, "expectedContents").IsString() ||
            text(args["expectedContents"]) != compact(live["scene"]))
            throw std::runtime_error("The live scene changed or expectedContents is missing. Read it again and retry.");
        Document payload(rapidjson::kObjectType);
        auto& memory = payload.GetAllocator();
        payload.AddMember("expected", Value(live["scene"], memory), memory);
        payload.AddMember("scene", Value(scene, memory), memory);
        payload.AddMember("path", Value(live["manifest"]["scene"], memory), memory);
        live_request("replace_scene", &payload);
    };
    if (name == "capture_live_view") {
        Document payload(rapidjson::kObjectType);
        auto& memory = payload.GetAllocator();
        payload.AddMember("view", args.HasMember("view") ? Value(args["view"], memory) : Value("game"), memory);
        return Value(live_request("capture_view", &payload), a);
    }
    if (name == "save_live_project" || name == "undo_live_edit" || name == "redo_live_edit") {
        auto response = live_request(name == "save_live_project" ? "save" : name == "undo_live_edit" ? "undo" : "redo");
        return Value(response, a);
    }
    if (name == "authoring_guide") {
        auto guide = parse(R"json({
            "workflow":["create_project or open_project", "create_model / write_asset", "read_file then compose_scene", "set_main_scene", "validate_project", "run_test then poll test_status and review PNG against specification"],
            "editing":"Saved files only. Close editor or reload after MCP changes. Existing file edits require exact expectedContents. Lua scripts execute only in runtime tests.",
            "entityExample":{"id":2,"name":"Animated cube","components":{"transform":{"position":[0,0,0],"rotation":[0,0,0],"scale":[1,1,1]},"renderer":{"model":"assets/models/cube.bmodel","materials":[{"albedo":[0.2,0.5,1,1]}]},"animation":{"clip":"assets/animations/spin.banim","autoplay":true,"speed":1},"code":{"directory":"scripts/example.lua"}}},
            "cameraExample":{"id":3,"name":"Camera","components":{"transform":{"position":[0,1,5],"rotation":[0,-90,0],"scale":[1,1,1]},"camera":{}}},
            "animationExample":{"format":"bubble-animation-clip","version":1,"duration":2,"loop":true,"tracks":[{"component":8,"property":"rotation.y","stepped":false,"keys":[[0,0],[2,360]]}]},
            "modelExample":{"format":"bengine-model","version":1,"meshes":[{"vertices":[[-0.5,0,-0.5,0,0],[0.5,0,-0.5,1,0],[0.5,0,0.5,1,1],[-0.5,0,0.5,0,1]],"faces":[[0,3,2,1]]}]},
            "scriptExample":"function onCreate()\n    Debug.Log(\"Scene ready\")\nend\n\nfunction onCollide(other)\nend\n\nfunction onUpdate()\nend\n",
            "capture":"Camera framebuffer only; HUD excluded. width/height 64..2048, frames 1..3600. Real-time simulation, not deterministic. Reports do not automatically verify visual expectations. Artifacts persist in the project captures directory. PNG is also returned as MCP image content.",
            "validation":"Call validate_project before run_test to check scene structure and report missing referenced assets."
        })json");
        if (connected())
            guide["workflow"][0].SetString("Open a project in the connected editor");
        return Value(guide, a);
    } else if (name == "validate_project") {
        if (m_project.empty()) throw std::runtime_error("Open a project first.");
        Document manifest;
        Document scene;
        if (needs_live) {
            manifest.CopyFrom(live["manifest"], manifest.GetAllocator());
            if (live["scene"].IsObject())
                scene.CopyFrom(live["scene"], scene.GetAllocator());
        } else {
            project_snapshot snapshot(m_project);
            manifest.CopyFrom(snapshot.manifest, manifest.GetAllocator());
            if (snapshot.scene.IsObject())
                scene.CopyFrom(snapshot.scene, scene.GetAllocator());
        }
        if (scene.IsObject()) validate_scene(scene);
        const auto& entities = scene.IsObject() ? scene["entities"] : manifest["entities"];
        if (!entities.IsArray()) throw std::runtime_error("The project has no valid scene entity list.");

        std::set<std::string> missing;
        const auto root = m_project.parent_path();
        collect_missing_assets(manifest, root, missing);
        if (scene.IsObject()) collect_missing_assets(scene, root, missing);
        const auto& scene_path = field(manifest, "scene");
        if (scene_path.IsString()) {
            const auto name = text(scene_path);
            if (!name.empty() && !fs::is_regular_file(confined(root, name)))
                missing.insert(name);
        }

        Value assets(rapidjson::kArrayType);
        for (const auto& asset : missing) assets.PushBack(str(asset, a), a);
        result.AddMember("valid", missing.empty(), a);
        result.AddMember("entityCount", entities.Size(), a);
        result.AddMember("missingAssets", assets, a);
        result.AddMember("missingAssetCount", static_cast<unsigned>(missing.size()), a);
        if (scene_path.IsString())
            result.AddMember("scene", Value(scene_path, a), a);
    } else if (name == "create_model") {
        if (path(text(field(args, "path"))).extension() != ".bmodel") throw std::runtime_error("Expected .bmodel path.");
        auto model = parse(R"({"format":"bengine-model","version":1,"meshes":[{"vertices":[[-0.5,-0.5,-0.5,0,0],[0.5,-0.5,-0.5,1,0],[0.5,0.5,-0.5,1,1],[-0.5,0.5,-0.5,0,1],[-0.5,-0.5,0.5,0,0],[0.5,-0.5,0.5,1,0],[0.5,0.5,0.5,1,1],[-0.5,0.5,0.5,0,1]],"faces":[[0,3,2,1],[4,5,6,7],[0,4,7,3],[1,2,6,5],[0,1,5,4],[3,7,6,2]]}]})");
        if (text(field(args, "shape")) == "plane") {
            model = parse(R"({"format":"bengine-model","version":1,"meshes":[{"vertices":[[-0.5,0,-0.5,0,0],[0.5,0,-0.5,1,0],[0.5,0,0.5,1,1],[-0.5,0,0.5,0,1]],"faces":[[0,3,2,1]]}]})");
        }
        Document request;
        request.CopyFrom(args, request.GetAllocator());
        request.AddMember("contents", str(files::encode(model), request.GetAllocator()), request.GetAllocator());
        return call("write_asset", request, a);
    } else if (name == "compose_scene") {
        const auto target = path(text(field(args, "path")));
        if (target.extension() != ".scene" && target.extension() != ".world") throw std::runtime_error("Expected scene path.");
        const bool active = is_active(target);
        auto scene = active ? parse(compact(live["scene"])) : fs::exists(target) ? parse(read(target)) :
            parse(R"({"format":"bubble-engine-scene","version":1,"entities":[]})");
        validate_scene(scene);
        auto& memory = scene.GetAllocator();
        auto& entities = scene["entities"];
        const auto& removals = field(args, "removeIds");
        if (removals.IsArray()) for (const auto& id : removals.GetArray())
            for (auto it = entities.Begin(); it != entities.End();) {
                if ((*it)["id"].GetUint() == id.GetUint()) it = entities.Erase(it);
                else ++it;
            }
        std::set<unsigned> updated;
        for (const auto& entity : args["entities"].GetArray()) {
            const auto& id = field(entity, "id");
            if (!id.IsUint() || !id.GetUint() || !updated.insert(id.GetUint()).second)
                throw std::runtime_error("Expected unique positive entity IDs.");
            bool replaced = false;
            for (auto& existing : entities.GetArray()) if (existing["id"].GetUint() == id.GetUint()) {
                existing.CopyFrom(entity, memory); replaced = true; break;
            }
            if (!replaced) entities.PushBack(Value(entity, memory), memory);
        }
        validate_json(scene);
        validate_scene(scene);
        references(args["entities"], m_project.parent_path());
        if (active) replace_live(scene);
        else write(target, files::encode(scene), args);
        result.AddMember("live", active, a);
        result.AddMember("entityCount", entities.Size(), a);
    } else if (name == "create_project" || name == "open_project") {
        if (connected()) throw std::runtime_error("Select the active project in the editor.");
        if (m_workspace.empty()) throw std::runtime_error("Start MCP with --workspace to create or switch projects.");
        std::string error;
        if (m_process.running(error)) throw std::runtime_error("Stop the current test before switching projects.");
        const auto target = confined(m_workspace, text(field(args, "path")));
        if (name == "create_project") {
            const auto preset = text(field(args, "template"));
            if (preset != "empty" && preset != "fpp" && preset != "survival")
                throw std::runtime_error("Choose empty, fpp or survival template.");
            const auto selected = preset == "fpp" ? editor::ui::project_template::fpp :
                preset == "survival" ? editor::ui::project_template::survival :
                editor::ui::project_template::empty;
            if (!editor::ui::create_project_files(target, error, selected)) throw std::runtime_error(error);
            m_project = target / "project.bengine";
        } else {
            if (target.extension() != ".bengine") throw std::runtime_error("Expected .bengine project.");
            project_snapshot checked(target);
            m_project = target;
        }
        m_test.clear();
        result.AddMember("project", str(m_project.string(), a), a);
    } else if (name == "list_files") {
        if (m_project.empty()) throw std::runtime_error("Open a project first.");
        Value paths(rapidjson::kArrayType);
        std::vector<std::string> names;
        for (const auto& entry : fs::recursive_directory_iterator(m_project.parent_path())) {
            if (fs::is_regular_file(entry.symlink_status()))
                names.push_back(entry.path().lexically_relative(m_project.parent_path()).generic_string());
            if (names.size() > 10000) throw std::runtime_error("Project exceeds the 10000 file listing limit.");
        }
        std::sort(names.begin(), names.end());
        const auto offset = number(args, "offset", 0, 0, 10000);
        const auto end = std::min<std::size_t>(names.size(), offset + 100);
        for (auto i = std::min<std::size_t>(offset, names.size()); i < end; ++i) paths.PushBack(str(names[i], a), a);
        result.AddMember("files", paths, a);
        if (end < names.size()) result.AddMember("nextOffset", static_cast<unsigned>(end), a);
    } else if (name == "read_file") {
        const auto target = path(text(field(args, "path")));
        const bool active = is_active(target);
        const auto bytes = active ? compact(live["scene"]) :
            needs_live && target == m_project ? compact(live["manifest"]) : read(target);
        if (bytes.size() > 400000 || bytes.find('\0') != std::string::npos)
            throw std::runtime_error("read_file supports text files up to 400000 bytes.");
        result.AddMember("contents", str(bytes, a), a);
    } else if (name == "write_asset") {
        const auto target = path(text(field(args, "path")));
        const auto bytes = text(field(args, "contents"));
        if (bytes.size() > 400000) throw std::runtime_error("Asset exceeds 400000 bytes.");
        const auto ext = target.extension();
        if (ext == ".lua") {
            auto* state = luaL_newstate();
            if (!state) throw std::runtime_error("Could not allocate Lua parser.");
            const int status = luaL_loadbufferx(state, bytes.data(), bytes.size(), target.filename().string().c_str(), "t");
            std::string error = status ? lua_tostring(state, -1) : "";
            lua_close(state);
            if (status) throw std::runtime_error(error);
        } else if (ext == ".vert" || ext == ".frag") {
            // No GL context in authoring: the runtime/editor compiles the source.
            if (bytes.empty()) throw std::runtime_error("Shader source must not be empty.");
        } else {
            auto doc = parse(bytes);
            references(doc, m_project.parent_path());
            if (ext == ".scene" || ext == ".world") validate_scene(doc);
            else if (ext == ".banim") {
                commons::animation_clip clip;
                if (!clip.analyze(doc)) throw std::runtime_error("Invalid .banim animation clip.");
            } else if (ext == ".bmodel") {
                std::string error;
                const auto temporary = m_process.snapshot_path(error);
                if (temporary.empty()) throw std::runtime_error(error);
                const auto staged = temporary.parent_path() / "validate.bmodel";
                files::stage({staged, bytes}); files::replace(staged);
                commons::editable_model_data model;
                if (!commons::load_editable_model(staged, model, error)) throw std::runtime_error(error);
            } else throw std::runtime_error("Supported editable assets: .lua, .vert, .frag, .scene, .world, .banim, .bmodel.");
        }
        if (is_active(target)) replace_live(parse(bytes));
        else write(target, bytes, args);
        result.AddMember("path", str(target.string(), a), a);
    } else if (name == "set_main_scene") {
        const auto scene = path(text(field(args, "path")));
        if (connected()) {
            if (!field(args, "expectedContents").IsString() ||
                text(args["expectedContents"]) != compact(live["manifest"]))
                throw std::runtime_error("The live project changed or expectedContents is missing. Read it again and retry.");
            Document payload(rapidjson::kObjectType);
            auto& memory = payload.GetAllocator();
            payload.AddMember("expected", Value(live["manifest"], memory), memory);
            payload.AddMember("path", Value(args["path"], memory), memory);
            live_request("switch_scene", &payload);
        } else {
            validate_scene(parse(read(scene)));
            auto project = parse(read(m_project));
            project.RemoveMember("scene");
            project.AddMember("scene", str(scene.lexically_relative(m_project.parent_path()).generic_string(), project.GetAllocator()), project.GetAllocator());
            write(m_project, files::encode(project), args);
        }
        result.AddMember("scene", str(scene.string(), a), a);
    } else if (name == "run_test") {
        if (m_runtime.empty()) throw std::runtime_error("Configure a trusted runtime executable with --runtime.");
        if (m_project.empty()) throw std::runtime_error("Open a project first.");
        std::string error;
        if (m_process.running(error)) throw std::runtime_error("A test is already running.");
        const auto specification = text(field(args, "specification"));
        if (specification.empty() || specification.size() > 8192) throw std::runtime_error("Provide a specification up to 8192 characters.");
        const unsigned width = number(args, "width", 1280, 64, 2048);
        const unsigned height = number(args, "height", 720, 64, 2048);
        const unsigned frames = number(args, "frames", 120, 1, 3600);
        const unsigned timeout = number(args, "timeoutSeconds", 30, 1, 120);
        const auto stamp = std::chrono::steady_clock::now().time_since_epoch().count();
        m_test = path("captures/test-" + std::to_string(stamp) + ".json");
        fs::create_directories(m_test.parent_path());
        Document spec(rapidjson::kObjectType);
        auto& memory = spec.GetAllocator();
        spec.AddMember("timeoutSeconds", timeout, memory);
        spec.AddMember("width", width, memory).AddMember("height", height, memory).AddMember("frames", frames, memory);
        spec.AddMember("specification", str(specification, memory), memory);
        spec.AddMember("project", str(m_project.string(), memory), memory);
        files::stage({m_test, files::encode(spec)}); files::replace(m_test);
        if (!m_process.start(m_runtime, m_project, error, {true, m_test})) throw std::runtime_error(error);
        m_deadline = std::chrono::steady_clock::now() + std::chrono::seconds(timeout);
        m_timed_out = false;
        result.AddMember("started", true, a);
    } else if (name == "test_status" || name == "stop_test") {
        if (m_test.empty()) throw std::runtime_error("No test has been started.");
        std::string error;
        bool running = m_process.running(error);
        if (!error.empty()) throw std::runtime_error(error);
        if (running && (name == "stop_test" || std::chrono::steady_clock::now() >= m_deadline)) {
            m_timed_out = name != "stop_test";
            if (!m_process.stop(error)) throw std::runtime_error(error);
            running = false;
        }
        if (!running && m_process.exit_code() == 124) m_timed_out = true;
        result.AddMember("running", running, a).AddMember("timedOut", m_timed_out, a);
        result.AddMember("exitCode", m_process.exit_code(), a);
        const auto log = fs::path(m_test.string() + ".log");
        if (fs::exists(log)) {
            std::ifstream stream(log, std::ios::binary);
            const auto size = fs::file_size(log);
            stream.seekg(size > 65536 ? size - 65536 : 0);
            std::string tail(static_cast<std::size_t>(std::min<std::uintmax_t>(size, 65536)), '\0');
            stream.read(tail.data(), static_cast<std::streamsize>(tail.size()));
            tail.resize(static_cast<std::size_t>(stream.gcount()));
            result.AddMember("log", str(tail, a), a);
        }
        const auto report = fs::path(m_test.string() + ".report.json");
        if (!running && fs::exists(report)) {
            auto doc = parse(read(report));
            result.AddMember("report", Value(doc, a), a);
            result.AddMember("capture", str(capture().string(), a), a);
        }
    } else throw std::runtime_error("Unknown creative tool.");
    return result;
}
}
