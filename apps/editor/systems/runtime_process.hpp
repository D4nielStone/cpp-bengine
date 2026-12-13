#pragma once

#include <filesystem>
#include <string>

namespace editor::ui {

struct runtime_launch_options {
    bool preserve_project{false};
    std::filesystem::path test_spec;
};

class runtime_process final {
public:
    runtime_process() = default;
    ~runtime_process();

    runtime_process(const runtime_process&) = delete;
    runtime_process& operator=(const runtime_process&) = delete;

    std::filesystem::path snapshot_path(std::string& error);
    bool start(
        const std::filesystem::path& executable,
        const std::filesystem::path& project,
        std::string& error
    );
    bool start(const std::filesystem::path& executable, const std::filesystem::path& project,
        std::string& error, const runtime_launch_options& options);
    int exit_code() const noexcept { return m_exit_code; }
    bool running(std::string& error);
    void collect_script_logs();
    bool set_paused(bool paused, std::string& error);
    bool stop(std::string& error);

private:
    void cleanup_project_file();
    void collect_runtime_output(bool flush = false);

    std::filesystem::path m_snapshot_directory;
    std::filesystem::path m_project_file;
    std::filesystem::path m_log_file;
    std::filesystem::path m_output_file;
    std::uintmax_t m_log_offset{0};
    std::uintmax_t m_output_offset{0};
    std::string m_output_pending;
    bool m_is_paused{false};
    bool m_preserve_project{false};
    bool m_preserve_runtime_output{false};
    int m_exit_code{-1};
#ifdef _WIN32
    void* m_process_handle{nullptr};
#else
    int m_process_id{-1};
#endif
};

}
