#include <gtest/gtest.h>
#include "runtime_process.hpp"
#include "runtime_scene_preview.hpp"
#include "scene_loading_modal.hpp"
#include "project_persistence_system.hpp"
#include "project_creation_system.hpp"
#include "components/camera.hpp"
#include "os/window.hpp"
#include "debugging/script_log.hpp"

#include <algorithm>
#include <chrono>
#include <cstdlib>
#include <fstream>
#include <thread>

namespace {
namespace fs = std::filesystem;
class RuntimeProcessTest : public testing::Test {
protected:
    fs::path root = fs::temp_directory_path() / ("bengine runtime with spaces " +
        std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
    fs::path project = root / "snapshot.bengine";
    fs::path scene = root / "snapshot.scene";
    void SetUp() override {
        fs::create_directories(root);
        commons::script_log::instance().clear();
        snapshot();
    }
    void TearDown() override { fs::remove_all(root); }
    void snapshot(const char* mode = "wait") {
        std::ofstream(project) << mode;
        std::ofstream(scene) << "temporary scene";
    }
    template<class Predicate> bool wait_for(Predicate predicate) {
        const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(20);
        do {
            if (predicate()) return true;
            std::this_thread::sleep_for(std::chrono::milliseconds(10));
        } while (std::chrono::steady_clock::now() < deadline);
        return false;
    }
    void expect_clean() {
        EXPECT_FALSE(fs::exists(project));
        EXPECT_FALSE(fs::exists(scene));
        EXPECT_FALSE(fs::exists(project.string() + ".lua-log"));
        EXPECT_FALSE(fs::exists(project.string() + ".runtime-output.log"));
    }
};
}

TEST_F(RuntimeProcessTest, MissingExecutableReportsErrorAndCleansSnapshot) {
    editor::ui::runtime_process process;
    std::string error;
    EXPECT_FALSE(process.start(root / "missing runtime", project, error));
    EXPECT_FALSE(error.empty());
    EXPECT_FALSE(process.running(error));
    expect_clean();
}

TEST_F(RuntimeProcessTest, PlayPauseResumeStopAndPlayAgain) {
    editor::ui::runtime_process process;
    std::string error;
    for (int run = 0; run < 2; ++run) {
        snapshot();
        ASSERT_TRUE(process.start(RUNTIME_PROCESS_HELPER, project, error)) << error;
        ASSERT_TRUE(wait_for([&] {
            process.collect_script_logs();
            return !commons::script_log::instance().lines().empty();
        }));
        EXPECT_FALSE(process.start(RUNTIME_PROCESS_HELPER, project, error));
        ASSERT_TRUE(process.running(error)) << error;
        ASSERT_TRUE(process.set_paused(true, error)) << error;
        EXPECT_TRUE(process.running(error));
        ASSERT_TRUE(process.set_paused(false, error)) << error;
        ASSERT_TRUE(process.set_paused(true, error)) << error;
        ASSERT_TRUE(process.stop(error)) << error;
        EXPECT_FALSE(process.running(error));
        EXPECT_TRUE(process.stop(error));
        expect_clean();
        commons::script_log::instance().clear();
    }
}

TEST_F(RuntimeProcessTest, PlayKeepsMaterialFilesUntilEditorSessionEnds) {
    fs::path directory;
    {
        editor::ui::runtime_process process;
        std::string error;
        const auto snapshot = process.snapshot_path(error);
        ASSERT_FALSE(snapshot.empty()) << error;
        directory = snapshot.parent_path();
        const auto materials = directory / "runtime.materials";
        fs::create_directory(materials);
        const auto material = materials / "unchanged.bmat";
        std::ofstream(material) << "material";
        for (int run = 0; run < 2; ++run) {
            EXPECT_EQ(process.snapshot_path(error), snapshot);
            std::ofstream(snapshot) << "wait";
            ASSERT_TRUE(process.start(RUNTIME_PROCESS_HELPER, snapshot, error)) << error;
            ASSERT_TRUE(process.stop(error)) << error;
            EXPECT_FALSE(fs::exists(snapshot));
            EXPECT_TRUE(fs::exists(material));
        }
    }
    EXPECT_FALSE(fs::exists(directory));
}

TEST_F(RuntimeProcessTest, NaturalExitCollectsLogsAndCleansSnapshot) {
    snapshot("exit");
    editor::ui::runtime_process process;
    std::string error;
    ASSERT_TRUE(process.start(RUNTIME_PROCESS_HELPER, project, error)) << error;
    ASSERT_TRUE(wait_for([&] { return !process.running(error); }));
    EXPECT_TRUE(error.empty()) << error;
    ASSERT_FALSE(commons::script_log::instance().lines().empty());
    EXPECT_EQ(commons::script_log::instance().lines().back(), "runtime helper ready");
    expect_clean();
}

TEST_F(RuntimeProcessTest, RuntimeStartupFailureIsCollectedForDebugConsole) {
    snapshot("startup-error");
    editor::ui::runtime_process process;
    std::string error;
    ASSERT_TRUE(process.start(RUNTIME_PROCESS_HELPER, project, error)) << error;
    ASSERT_TRUE(wait_for([&] { return !process.running(error); }));
    EXPECT_EQ(process.exit_code(), 1);
    const auto& lines = commons::script_log::instance().lines();
    EXPECT_NE(std::find_if(lines.begin(), lines.end(), [](const auto& line) {
        return line.find("[runtime] Runtime initialization failed: required asset is missing.") !=
            std::string::npos;
    }), lines.end());
    EXPECT_NE(std::find_if(lines.begin(), lines.end(), [](const auto& line) {
        return line.find("[runtime] Process exited with code 1.") != std::string::npos;
    }), lines.end());
    ASSERT_FALSE(commons::script_log::instance().entries().empty());
    EXPECT_EQ(commons::script_log::instance().entries().back().level,
        commons::script_log_level::error);
    expect_clean();
}

TEST_F(RuntimeProcessTest, DestructionStopsChildAndCleansSnapshot) {
    {
        editor::ui::runtime_process process;
        std::string error;
        ASSERT_TRUE(process.start(RUNTIME_PROCESS_HELPER, project, error)) << error;
    }
    expect_clean();
}

#ifdef BENGINE_RUNTIME_EXECUTABLE
TEST_F(RuntimeProcessTest, FppTemplateStartsAndRestartsThroughEditorProcess) {
    if (!std::getenv("BENGINE_RUNTIME_SMOKE"))
        GTEST_SKIP() << "Set BENGINE_RUNTIME_SMOKE=1 with an OpenGL display to run the FPP template";
    const auto template_directory = root / "fpp_template";
    std::string error;
    ASSERT_TRUE(editor::ui::create_project_files(template_directory, error,
        editor::ui::project_template::fpp)) << error;
    const auto controller_path = template_directory / "scripts" / "fpp_controller.lua";
    {
        std::ifstream input(controller_path);
        std::string source{std::istreambuf_iterator<char>(input), {}};
        ASSERT_FALSE(source.empty());
        const auto setup_point = source.find("    enabled = true");
        ASSERT_NE(setup_point, std::string::npos);
        source.insert(setup_point + std::string("    enabled = true").size(),
            "\n    Debug.Log(\"FPP controller setup completed.\")");
        std::ofstream(controller_path) << source;
    }
    const auto template_project = template_directory / "project.bengine";
    const auto original = fs::file_size(template_project);
    commons::window window("Editor runtime snapshot test", 100, 100);
    auto registry = window.get_ecs();
    auto editor_camera = registry->create();
    registry->add<commons::camera>(editor_camera);
    editor::ui::project_persistence_system persistence(registry, editor_camera.id);
    persistence.set_migration_writes_enabled(false);
    editor::ui::runtime_process process;
    ASSERT_TRUE(persistence.load(template_project.string(), error)) << error;
    const auto runtime_snapshot = process.snapshot_path(error);
    ASSERT_FALSE(runtime_snapshot.empty()) << error;
    for (int run = 0; run < 2; ++run) {
        ASSERT_TRUE(editor::ui::save_project_with_modal(
            persistence, runtime_snapshot.string(), error)) << error;
        commons::script_log::instance().clear();
        ASSERT_TRUE(process.start(BENGINE_RUNTIME_EXECUTABLE, runtime_snapshot, error)) << error;
        const bool reached_ready_or_exit = wait_for([&] {
            if (!process.running(error)) return true;
            for (const auto& line : commons::script_log::instance().lines())
                if (line.find("FPP controller setup completed.") != std::string::npos) return true;
            return false;
        });
        std::string startup_log;
        for (const auto& line : commons::script_log::instance().lines())
            startup_log += line + '\n';
        ASSERT_TRUE(reached_ready_or_exit) << "Runtime did not report startup or exit: "
            << error << '\n' << startup_log;
        std::string runtime_log;
        for (const auto& line : commons::script_log::instance().lines())
            runtime_log += line + '\n';
        ASSERT_TRUE(process.running(error)) << "Runtime exited before loading the FPP template: "
            << error << '\n' << runtime_log;
        bool ready = false;
        for (const auto& line : commons::script_log::instance().lines()) {
            ready |= line.find("FPP controller setup completed.") != std::string::npos;
            EXPECT_EQ(line.find("Initialization failed:"), std::string::npos) << line;
            EXPECT_EQ(line.find("Update failed:"), std::string::npos) << line;
        }
        ASSERT_TRUE(ready);
        const auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(500);
        while (std::chrono::steady_clock::now() < deadline) {
            ASSERT_TRUE(process.running(error)) << error;
            std::this_thread::sleep_for(std::chrono::milliseconds(10));
        }
        for (const auto& line : commons::script_log::instance().lines()) {
            EXPECT_EQ(line.find("Initialization failed:"), std::string::npos) << line;
            EXPECT_EQ(line.find("Update failed:"), std::string::npos) << line;
        }
        const auto preview_path = fs::path(runtime_snapshot.string() + ".preview");
        ASSERT_TRUE(fs::exists(preview_path));
        const auto preview = editor::ui::project_files::read(preview_path);
        ASSERT_TRUE(editor::ui::apply_runtime_preview(preview, registry, editor_camera.id));
        ASSERT_TRUE(process.set_paused(true, error)) << error;
        ASSERT_TRUE(process.set_paused(false, error)) << error;
        ASSERT_TRUE(process.stop(error)) << error;
        EXPECT_FALSE(fs::exists(preview_path));
        EXPECT_FALSE(fs::exists(runtime_snapshot));
    }
    EXPECT_TRUE(fs::exists(template_project));
    EXPECT_TRUE(fs::exists(template_directory / "project.scene"));
    EXPECT_EQ(fs::file_size(template_project), original);
}
#endif

#ifdef BENGINE_RUNTIME_EXECUTABLE
#include "components/code.hpp"
#include "components/pathfinder.hpp"
TEST_F(RuntimeProcessTest, LuaSwitchesScenesFromSetupAndPlansEnemyRoute) {
    if (!std::getenv("BENGINE_RUNTIME_SMOKE"))
        GTEST_SKIP() << "Set BENGINE_RUNTIME_SMOKE=1 with an OpenGL display";
    commons::window window("Scene transition test",100,100);
    auto registry=window.get_ecs();
    auto editor_camera=registry->create(1); registry->add<commons::camera>(editor_camera);
    auto game_camera=registry->create(2); registry->add<commons::camera>(game_camera);
    auto enemy=registry->create(3); registry->add<commons::pathfinder>(enemy);
    std::ofstream(root/"first.lua") << R"(
        function setup()
            assert(not SceneManager.SetLoadingScreen("../outside.png"))
            assert(not SceneManager.SetLoadingScreen("missing.png"))
            assert(SceneManager.SetLoadingScreen("loading.png"), SceneManager.GetLastError())
            assert(SceneManager.LoadScene("next.scene"))
        end
    )";
    std::ofstream(root/"next.lua") << R"(
        function setup()
            assert(SceneManager.GetActiveScene()=="next.scene")
            assert(SceneManager.SetLoadingScreen(""))
            local p=gameObject:GetComponent("Pathfinder")
            assert(p:FindPath(Vector3(2,0,0)))
            assert(#p:GetPath()>1)
            Debug.Log("scene transition and enemy route ready")
        end
    )";
    registry->add<commons::code>(enemy,(root/"first.lua").string());
    editor::ui::project_persistence_system persistence(registry,editor_camera.id);
    std::string error;
    fs::create_directory(root/"source");
    fs::copy_file(fs::path(COMMONS_ASSET_DIR) / "bubble-engine.png", root/"source/loading.png");
    const auto source_project=root/"source/project.bengine";
    ASSERT_TRUE(persistence.save(source_project.string(),error)) << error;
    const auto original=editor::ui::project_files::read(source_project);
    registry->add<commons::code>(enemy,(root/"next.lua").string());
    ASSERT_TRUE(persistence.save((root/"source/next.scene").string(),error)) << error;
    registry->add<commons::code>(enemy,(root/"first.lua").string());
    ASSERT_TRUE(persistence.save_snapshot(project.string(),error)) << error;
    editor::ui::runtime_process process;
    ASSERT_TRUE(process.start(BENGINE_RUNTIME_EXECUTABLE,project,error)) << error;
    bool ready=false;
    ASSERT_TRUE(wait_for([&] {
        process.collect_script_logs();
        for(const auto& line:commons::script_log::instance().lines())
            ready |= line.find("scene transition and enemy route ready")!=std::string::npos;
        return ready || !process.running(error);
    }));
    EXPECT_TRUE(ready) << error;
    for(const auto& line:commons::script_log::instance().lines()) {
        EXPECT_EQ(line.find("Initialization failed:"),std::string::npos) << line;
        EXPECT_EQ(line.find("Scene load failed:"),std::string::npos) << line;
    }
    EXPECT_EQ(editor::ui::project_files::read(source_project),original);
    ASSERT_TRUE(process.stop(error)) << error;
}
#endif

TEST_F(RuntimeProcessTest, PreservedProjectSurvivesNaturalExitAndMissingExecutable) {
    snapshot("exit");
    editor::ui::runtime_process process;
    std::string error;
    ASSERT_TRUE(process.start(RUNTIME_PROCESS_HELPER, project, error, {true, {}})) << error;
    ASSERT_TRUE(wait_for([&] { return !process.running(error); }));
    EXPECT_EQ(process.exit_code(), 0);
    EXPECT_TRUE(fs::exists(project));
    EXPECT_TRUE(fs::exists(scene));
    ASSERT_FALSE(process.start(root / "missing", project, error, {true, {}}));
    EXPECT_TRUE(fs::exists(project));
    EXPECT_TRUE(fs::exists(scene));
}
