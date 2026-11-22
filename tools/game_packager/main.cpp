#include "runtime_template.hpp"
#include <iostream>

namespace {
void export_release(const game_package::fs::path& root, const game_package::fs::path& project,
    const game_package::fs::path& output_root, const game_package::fs::path& workspace,
    const game_package::fs::path& progress_file, const std::string& target,
    const std::string& format, const game_package::fs::path& supplied_template) {
    namespace fs = game_package::fs;
    const auto progress = [&](int percent, const std::string& message) {
        std::ofstream file(progress_file, std::ios::trunc);
        file << percent << '|' << message << '\n';
    };
    try {
        if ((target != "linux" && target != "windows") || (format != "folder" && format != "single"))
            throw std::runtime_error("Unsupported game export platform or format.");
        progress(5, "Checking the precompiled runtime...");
        const auto keys = game_package::read_json(root / "export-keys.json");
        const auto name = target + "/" + format;
        if (!keys.HasMember(name.c_str()) || !keys[name.c_str()].IsString())
            throw std::runtime_error("Missing engine compatibility key for " + name);
        const auto bundled = root / "source/export_templates" / target / format;
        const auto& runtime = supplied_template.empty() ? bundled : supplied_template;
        if (!fs::is_regular_file(runtime / "template.json"))
            throw std::runtime_error("No precompiled runtime for " + name +
                ". Choose folder export for the host platform or supply a matching template.");
        game_package::validate_template(runtime, keys[name.c_str()].GetString(), target, format);
        const auto output = output_root / target;
        const auto staging = workspace / "package";
        progress(35, "Copying project files and engine assets...");
        game_package::prepare(root, project, staging, output, root / "assets");
        progress(80, "Packaging runtime and libraries...");
        game_package::stage_binary(runtime / (target == "windows" ? "runtime_app.exe" : "runtime_app"),
            staging, target == "windows");
        if (fs::is_directory(runtime / "lib"))
            fs::copy(runtime / "lib", staging / "lib", fs::copy_options::recursive);
        game_package::publish(staging, output, format == "single");
        progress(100, "Game exported.");
    } catch (const std::exception& error) {
        progress(0, error.what());
        throw;
    }
}
}

#ifdef _WIN32
int wmain(int argc, wchar_t** argv) {
#else
int main(int argc, char** argv) {
#endif
    const auto path = [argv](int index) { return game_package::fs::path(argv[index]); };
    const auto argument = [&path](int index) { return path(index).string(); };
    try {
        const std::string action = argc > 1 ? argument(1) : "";
        if (action == "export-release" && argc == 10)
            export_release(path(2), path(3), path(4), path(5), path(6), argument(7), argument(8), path(9));
        else if (action == "prepare" && argc == 6)
            game_package::prepare(path(2), path(3), path(4), path(5));
        else if (action == "stage" && argc == 5)
            game_package::stage_binary(path(2), path(3), argument(4) == "windows");
        else if (action == "publish" && (argc == 4 || argc == 5))
            game_package::publish(path(2), path(3), argc == 5 && argument(4) == "single");
        else if (action == "template-key" && argc == 5)
            std::cout << game_package::template_key(path(2), argument(3), argument(4)) << '\n';
        else if (action == "template-check" && argc == 6) {
            try { game_package::validate_template(path(2), argument(3), argument(4), argument(5)); return 0; }
            catch (const std::exception&) { return 1; }
        }
        else if (action == "template-validate" && argc == 6)
            game_package::validate_template(path(2), argument(3), argument(4), argument(5));
        else if (action == "template-create" && argc == 7)
            game_package::create_template(path(2), path(3), argument(4), argument(5), argument(6));
        else throw std::runtime_error("Usage: game_packager prepare <repo> <project> <staging> <output> | stage <binary> <staging> <target> | publish <staging> <output>");
        return 0;
    } catch (const std::exception& error) {
        std::cerr << "Game export failed: " << error.what() << '\n';
        return 1;
    }
}
