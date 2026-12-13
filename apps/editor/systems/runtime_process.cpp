#include "runtime_process.hpp"
#include "debugging/script_log.hpp"

#include <chrono>
#include <iostream>

#ifdef _WIN32
#define NOMINMAX
#include <windows.h>
#include <tlhelp32.h>
#else
#include <cerrno>
#include <cstring>
#include <fcntl.h>
#include <signal.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <unistd.h>
#endif

#include <vector>

namespace editor::ui {
namespace {

#ifdef _WIN32
bool set_process_threads_paused(
    const DWORD process_id,
    const bool paused,
    std::string& error
) {
    const HANDLE snapshot = CreateToolhelp32Snapshot(TH32CS_SNAPTHREAD, 0);
    if (snapshot == INVALID_HANDLE_VALUE) {
        error = "Could not inspect runtime process threads (Windows error " +
            std::to_string(GetLastError()) + ").";
        return false;
    }

    std::vector<DWORD> changed_threads;
    THREADENTRY32 entry{};
    entry.dwSize = sizeof(entry);
    bool success = true;
    if (!Thread32First(snapshot, &entry)) {
        error = "Could not enumerate runtime process threads (Windows error " +
            std::to_string(GetLastError()) + ").";
        success = false;
    }

    while (success) {
        if (entry.th32OwnerProcessID == process_id) {
            const HANDLE thread = OpenThread(
                THREAD_SUSPEND_RESUME,
                FALSE,
                entry.th32ThreadID
            );
            if (!thread) {
                error = "Could not access runtime process thread (Windows error " +
                    std::to_string(GetLastError()) + ").";
                success = false;
                break;
            }

            const DWORD result = paused
                ? SuspendThread(thread)
                : ResumeThread(thread);
            if (result == static_cast<DWORD>(-1)) {
                error = std::string("Could not ") +
                    (paused ? "pause" : "resume") +
                    " runtime process thread (Windows error " +
                    std::to_string(GetLastError()) + ").";
                success = false;
            } else {
                changed_threads.push_back(entry.th32ThreadID);
            }
            CloseHandle(thread);
            if (!success)
                break;
        }

        entry.dwSize = sizeof(entry);
        if (!Thread32Next(snapshot, &entry)) {
            if (GetLastError() != ERROR_NO_MORE_FILES) {
                error = "Could not enumerate runtime process threads (Windows error " +
                    std::to_string(GetLastError()) + ").";
                success = false;
            }
            break;
        }
    }

    CloseHandle(snapshot);
    if (success)
        return true;

    for (const DWORD thread_id : changed_threads) {
        const HANDLE thread = OpenThread(
            THREAD_SUSPEND_RESUME,
            FALSE,
            thread_id
        );
        if (!thread)
            continue;
        if (paused)
            ResumeThread(thread);
        else
            SuspendThread(thread);
        CloseHandle(thread);
    }
    return false;
}
#endif

}

runtime_process::~runtime_process() {
    std::string error;
    if (!stop(error))
        std::cerr << "[editor] Could not stop runtime process: " << error << '\n';
    else if (!m_snapshot_directory.empty()) {
        std::error_code ignored;
        std::filesystem::remove_all(m_snapshot_directory, ignored);
    }
}

std::filesystem::path runtime_process::snapshot_path(std::string& error) {
    error.clear();
    if (m_snapshot_directory.empty()) {
        std::error_code ec;
        const auto temporary = std::filesystem::temp_directory_path(ec);
        if (!ec) {
            const auto stamp = std::chrono::steady_clock::now().time_since_epoch().count();
            for (unsigned suffix = 0; !ec; ++suffix) {
                const auto candidate = temporary /
                    ("cpp-bengine-runtime-" + std::to_string(stamp) + "-" + std::to_string(suffix));
                if (std::filesystem::create_directory(candidate, ec)) {
                    m_snapshot_directory = candidate;
                    break;
                }
            }
        }
        if (ec) {
            error = "Could not create runtime snapshot directory: " + ec.message();
            return {};
        }
    }
    return m_snapshot_directory / "runtime.bengine";
}

bool runtime_process::start(
    const std::filesystem::path& executable,
    const std::filesystem::path& project,
    std::string& error
) {
    return start(executable, project, error, {});
}

bool runtime_process::start(const std::filesystem::path& executable,
    const std::filesystem::path& project, std::string& error, const runtime_launch_options& options) {
    error.clear();
    if (running(error)) {
        error = "The game runtime is already running.";
        return false;
    }
    if (!error.empty())
        return false;

    m_preserve_project = options.preserve_project;
    m_preserve_runtime_output = !options.test_spec.empty();
    m_exit_code = -1;
    m_project_file = project;
    m_log_file = (options.test_spec.empty() ? project.string() : options.test_spec.string()) + ".lua-log";
    m_output_file = (options.test_spec.empty() ? project.string() : options.test_spec.string()) +
        (options.test_spec.empty() ? ".runtime-output.log" : ".log");
    m_log_offset = 0;
    m_output_offset = 0;
    m_output_pending.clear();
    m_is_paused = false;

#ifdef _WIN32
    std::wstring command = L"\"" + executable.wstring() +
        L"\" --project \"" + project.wstring() + L"\" --script-log \"" + m_log_file.wstring() + L"\"";
    if (!options.test_spec.empty()) command += L" --test-spec \"" + options.test_spec.wstring() + L"\"";
    SECURITY_ATTRIBUTES security{};
    security.nLength = sizeof(security);
    security.bInheritHandle = TRUE;
    const HANDLE output = CreateFileW(m_output_file.c_str(), GENERIC_WRITE,
        FILE_SHARE_READ | FILE_SHARE_WRITE, &security, CREATE_ALWAYS,
        FILE_ATTRIBUTE_NORMAL, nullptr);
    const HANDLE input = CreateFileW(L"NUL", GENERIC_READ,
        FILE_SHARE_READ | FILE_SHARE_WRITE, &security, OPEN_EXISTING,
        FILE_ATTRIBUTE_NORMAL, nullptr);
    if (output == INVALID_HANDLE_VALUE || input == INVALID_HANDLE_VALUE) {
        const DWORD failure = GetLastError();
        if (output != INVALID_HANDLE_VALUE) CloseHandle(output);
        if (input != INVALID_HANDLE_VALUE) CloseHandle(input);
        error = "Could not capture runtime output (Windows error " +
            std::to_string(failure) + ").";
        cleanup_project_file();
        return false;
    }
    STARTUPINFOW startup_info{};
    startup_info.cb = sizeof(startup_info);
    startup_info.dwFlags = STARTF_USESTDHANDLES;
    startup_info.hStdInput = input;
    startup_info.hStdOutput = output;
    startup_info.hStdError = output;
    PROCESS_INFORMATION process_info{};
    if (!CreateProcessW(
            executable.c_str(),
            command.data(),
            nullptr,
            nullptr,
            TRUE,
            0,
            nullptr,
            nullptr,
            &startup_info,
            &process_info
        )) {
        const DWORD failure = GetLastError();
        CloseHandle(output);
        CloseHandle(input);
        error = "Could not start runtime process (Windows error " +
            std::to_string(failure) + ").";
        cleanup_project_file();
        return false;
    }
    CloseHandle(output);
    CloseHandle(input);
    CloseHandle(process_info.hThread);
    m_process_handle = process_info.hProcess;
#else
    int exec_status[2]{};
    if (pipe(exec_status) != 0) {
        error = "Could not create runtime startup pipe: " +
            std::string(std::strerror(errno));
        cleanup_project_file();
        return false;
    }
    if (fcntl(exec_status[1], F_SETFD, FD_CLOEXEC) < 0) {
        error = "Could not configure runtime startup pipe: " +
            std::string(std::strerror(errno));
        close(exec_status[0]);
        close(exec_status[1]);
        cleanup_project_file();
        return false;
    }

    const pid_t child = fork();
    if (child < 0) {
        error = "Could not fork runtime process: " +
            std::string(std::strerror(errno));
        close(exec_status[0]);
        close(exec_status[1]);
        cleanup_project_file();
        return false;
    }

    if (child == 0) {
        close(exec_status[0]);
        const int output = open(m_output_file.c_str(), O_WRONLY | O_CREAT | O_TRUNC, 0600);
        if (output < 0 || dup2(output, STDOUT_FILENO) < 0 || dup2(output, STDERR_FILENO) < 0) {
            const int failure = errno;
            if (write(exec_status[1], &failure, sizeof(failure)) != sizeof(failure)) _exit(127);
            _exit(127);
        }
        close(output);
        if (!options.test_spec.empty()) {
            execl(executable.c_str(), executable.c_str(), "--project", project.c_str(),
                "--script-log", m_log_file.c_str(), "--test-spec", options.test_spec.c_str(),
                static_cast<char*>(nullptr));
        } else execl(
            executable.c_str(),
            executable.c_str(),
            "--project",
            project.c_str(),
            "--script-log",
            m_log_file.c_str(),
            static_cast<char*>(nullptr)
        );
        const int exec_error = errno;
        if (write(exec_status[1], &exec_error, sizeof(exec_error)) != sizeof(exec_error)) _exit(127);
        _exit(127);
    }

    close(exec_status[1]);
    int exec_error = 0;
    ssize_t bytes_read;
    do {
        bytes_read = read(exec_status[0], &exec_error, sizeof(exec_error));
    } while (bytes_read < 0 && errno == EINTR);
    close(exec_status[0]);
    if (bytes_read != 0) {
        if (bytes_read < 0) {
            error = "Could not verify runtime startup: " +
                std::string(std::strerror(errno));
        } else {
            error = "Could not start runtime executable '" +
                executable.string() + "': " +
                std::string(std::strerror(exec_error));
        }
        int status = 0;
        while (waitpid(child, &status, 0) < 0 && errno == EINTR) {}
        cleanup_project_file();
        return false;
    }

    m_process_id = static_cast<int>(child);
#endif
    return true;
}

bool runtime_process::running(std::string& error) {
    collect_script_logs();
    collect_runtime_output();
    error.clear();
#ifdef _WIN32
    if (!m_process_handle)
        return false;

    const DWORD result = WaitForSingleObject(
        static_cast<HANDLE>(m_process_handle),
        0
    );
    if (result == WAIT_TIMEOUT)
        return true;
    if (result != WAIT_OBJECT_0)
    {
        error = "Could not check runtime process state (Windows error " +
            std::to_string(GetLastError()) + ").";
        return true;
    }

    DWORD exit_status{};
    GetExitCodeProcess(static_cast<HANDLE>(m_process_handle), &exit_status);
    m_exit_code = static_cast<int>(exit_status);
    CloseHandle(static_cast<HANDLE>(m_process_handle));
    m_process_handle = nullptr;
#else
    if (m_process_id < 0)
        return false;

    int status = 0;
    const pid_t result = waitpid(
        static_cast<pid_t>(m_process_id),
        &status,
        WNOHANG
    );
    if (result == 0)
        return true;
    if (result < 0 && errno != EINTR) {
        error = "Could not check runtime process state: " +
            std::string(std::strerror(errno));
        return true;
    }
    if (result < 0)
        return true;

    m_exit_code = WIFEXITED(status) ? WEXITSTATUS(status) : 128 + WTERMSIG(status);
    m_process_id = -1;
#endif
    m_is_paused = false;
    collect_runtime_output(true);
    if (m_exit_code != 0)
        commons::script_log::instance().append(
            "[runtime] Process exited with code " + std::to_string(m_exit_code) + ".",
            commons::script_log_level::error
        );
    cleanup_project_file();
    return false;
}

bool runtime_process::set_paused(
    const bool paused,
    std::string& error
) {
    error.clear();
    if (paused == m_is_paused)
        return true;

    if (!running(error)) {
        if (error.empty())
            error = "The game runtime is not running.";
        return false;
    }

#ifdef _WIN32
    if (!set_process_threads_paused(
            GetProcessId(static_cast<HANDLE>(m_process_handle)),
            paused,
            error
        )) {
        return false;
    }
#else
    const int signal = paused ? SIGSTOP : SIGCONT;
    if (kill(static_cast<pid_t>(m_process_id), signal) != 0) {
        error = "Could not " + std::string(paused ? "pause" : "resume") +
            " runtime process: " + std::string(std::strerror(errno));
        return false;
    }
#endif

    m_is_paused = paused;
    return true;
}

bool runtime_process::stop(std::string& error) {
    error.clear();
    const bool process_running = running(error);
    if (!error.empty())
        return false;
    if (!process_running)
        return true;
    if (m_is_paused && !set_paused(false, error))
        return false;

#ifdef _WIN32
    const auto process = static_cast<HANDLE>(m_process_handle);
    if (!TerminateProcess(process, 0)) {
        error = "Could not stop runtime process (Windows error " +
            std::to_string(GetLastError()) + ").";
        return false;
    }
    WaitForSingleObject(process, INFINITE);
    CloseHandle(process);
    m_process_handle = nullptr;
#else
    const pid_t process = static_cast<pid_t>(m_process_id);
    if (kill(process, SIGTERM) != 0 && errno != ESRCH) {
        error = "Could not stop runtime process: " +
            std::string(std::strerror(errno));
        return false;
    }

    int status = 0;
    while (waitpid(process, &status, 0) < 0) {
        if (errno == EINTR)
            continue;
        if (errno != ECHILD) {
            error = "Could not wait for runtime process: " +
                std::string(std::strerror(errno));
            return false;
        }
        break;
    }
    m_process_id = -1;
#endif
    m_is_paused = false;
    cleanup_project_file();
    return true;
}

void runtime_process::collect_script_logs() {
    commons::read_script_log(m_log_file, m_log_offset);
}

void runtime_process::collect_runtime_output(const bool flush) {
    if (!m_output_file.empty()) {
        std::ifstream input(m_output_file, std::ios::binary);
        if (input) {
            input.seekg(static_cast<std::streamoff>(m_output_offset));
            std::string added{std::istreambuf_iterator<char>(input), {}};
            m_output_offset += added.size();
            m_output_pending += added;
        }
    }

    std::size_t end = 0;
    while ((end = m_output_pending.find('\n')) != std::string::npos) {
        auto line = m_output_pending.substr(0, end);
        if (!line.empty() && line.back() == '\r')
            line.pop_back();
        commons::script_log::instance().append("[runtime] " + line);
        m_output_pending.erase(0, end + 1);
    }
    if (flush && !m_output_pending.empty()) {
        commons::script_log::instance().append("[runtime] " + m_output_pending);
        m_output_pending.clear();
    }
}

void runtime_process::cleanup_project_file() {
    collect_script_logs();
    collect_runtime_output(true);
    if (m_preserve_project) {
        m_project_file.clear();
        m_log_file.clear();
        std::error_code ignored;
        if (!m_preserve_runtime_output) {
            if (!m_output_file.empty()) std::filesystem::remove(m_output_file, ignored);
            m_output_file.clear();
        }
        return;
    }
    std::error_code log_error;
    if (!m_log_file.empty()) std::filesystem::remove(m_log_file, log_error);
    m_log_file.clear();
    log_error.clear();
    if (!m_preserve_runtime_output) {
        if (!m_output_file.empty()) std::filesystem::remove(m_output_file, log_error);
        m_output_file.clear();
    }
    if (m_project_file.empty())
        return;

    std::error_code error;
    const auto scene_file = m_project_file.parent_path() /
        (m_project_file.stem().string() + ".scene");
    std::filesystem::remove(scene_file, error);
    if (error)
        std::cerr << "[editor] Could not remove runtime scene file '"
                  << scene_file.string() << "': " << error.message() << '\n';

    error.clear();
    std::filesystem::remove(m_project_file, error);
    if (error)
        std::cerr << "[editor] Could not remove runtime project file '"
                  << m_project_file.string() << "': " << error.message() << '\n';
    std::filesystem::remove(m_project_file.string() + ".preview", error);
    std::filesystem::remove(m_project_file.string() + ".preview.tmp", error);
    m_project_file.clear();
}

}
