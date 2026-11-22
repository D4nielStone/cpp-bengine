#pragma once

#include <algorithm>
#include <array>
#include <filesystem>
#include <string>
#include <string_view>
#include <vector>

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#else
#include <cerrno>
#include <fcntl.h>
#include <spawn.h>
#include <sys/wait.h>
#include <unistd.h>
extern char** environ;
#endif

namespace editor::ui::git {

inline std::filesystem::path path_from_git(std::string_view value) {
#ifdef _WIN32
    const auto* first = reinterpret_cast<const char8_t*>(value.data());
    return std::filesystem::path(first, first + value.size());
#else
    return std::filesystem::path(value);
#endif
}

struct result {
    int code{-1};
    std::string output;
    bool truncated{};
};

inline result run(const std::filesystem::path& root, const std::vector<std::string>& args) {
    result value;
    constexpr std::size_t limit = 256 * 1024;
    const auto append = [&](const char* data, std::size_t size) {
        const auto count = std::min(size, limit - value.output.size());
        value.output.append(data, count);
        value.truncated |= count < size;
    };
    const std::vector<std::string> options{"--no-pager", "--no-optional-locks", "--literal-pathspecs",
        "-c", "core.fsmonitor=false", "-c", "color.ui=false", "-C"};
    std::array<char, 4096> buffer;
#ifdef _WIN32
    const auto quote = [](const std::wstring& arg) {
        std::wstring quoted = L"\"";
        std::size_t slashes = 0;
        for (const auto c : arg) {
            if (c == L'\\') { ++slashes; continue; }
            quoted.append(c == L'"' ? 2 * slashes + 1 : slashes, L'\\');
            slashes = 0;
            quoted += c;
        }
        quoted.append(2 * slashes, L'\\');
        return quoted + L'"';
    };
    std::wstring command = L"git.exe";
    for (const auto& option : options) command += L" " + quote(std::filesystem::path(option).wstring());
    command += L" " + quote(root.wstring());
    for (const auto& arg : args) command += L" " + quote(path_from_git(arg).wstring());
    HANDLE read_pipe{}, write_pipe{};
    SECURITY_ATTRIBUTES access{sizeof(access), nullptr, TRUE};
    if (!CreatePipe(&read_pipe, &write_pipe, &access, 0)) return value;
    if (!SetHandleInformation(read_pipe, HANDLE_FLAG_INHERIT, 0)) {
        CloseHandle(read_pipe);
        CloseHandle(write_pipe);
        return value;
    }
    STARTUPINFOW startup{};
    startup.cb = sizeof(startup);
    startup.dwFlags = STARTF_USESTDHANDLES;
    startup.hStdOutput = startup.hStdError = write_pipe;
    const auto input = CreateFileW(L"NUL", GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE,
        &access, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    startup.hStdInput = input;
    PROCESS_INFORMATION process{};
    const bool started = input != INVALID_HANDLE_VALUE &&
        CreateProcessW(nullptr, command.data(), nullptr, nullptr, TRUE,
            CREATE_NO_WINDOW, nullptr, nullptr, &startup, &process);
    if (input != INVALID_HANDLE_VALUE) CloseHandle(input);
    CloseHandle(write_pipe);
    if (started) {
        DWORD count{};
        while (ReadFile(read_pipe, buffer.data(), static_cast<DWORD>(buffer.size()), &count, nullptr) && count)
            append(buffer.data(), count);
        WaitForSingleObject(process.hProcess, INFINITE);
        DWORD code{};
        if (GetExitCodeProcess(process.hProcess, &code)) value.code = static_cast<int>(code);
        CloseHandle(process.hThread);
        CloseHandle(process.hProcess);
    }
    CloseHandle(read_pipe);
#else
    int channel[2];
    if (pipe(channel) != 0) return value;
    posix_spawn_file_actions_t actions;
    if (posix_spawn_file_actions_init(&actions) != 0) {
        close(channel[0]);
        close(channel[1]);
        return value;
    }
    auto words = options;
    words.insert(words.begin(), "git");
    words.push_back(root.string());
    words.insert(words.end(), args.begin(), args.end());
    std::vector<char*> argv;
    for (auto& word : words) argv.push_back(word.data());
    argv.push_back(nullptr);
    pid_t child{};
    const bool ready = posix_spawn_file_actions_addopen(&actions, STDIN_FILENO, "/dev/null", O_RDONLY, 0) == 0 &&
        posix_spawn_file_actions_addclose(&actions, channel[0]) == 0 &&
        posix_spawn_file_actions_adddup2(&actions, channel[1], STDOUT_FILENO) == 0 &&
        posix_spawn_file_actions_adddup2(&actions, channel[1], STDERR_FILENO) == 0 &&
        posix_spawn_file_actions_addclose(&actions, channel[1]) == 0;
    const bool started = ready && posix_spawnp(&child, "git", &actions, nullptr, argv.data(), environ) == 0;
    posix_spawn_file_actions_destroy(&actions);
    close(channel[1]);
    if (started) {
        for (;;) {
            const auto count = read(channel[0], buffer.data(), buffer.size());
            if (count < 0 && errno == EINTR) continue;
            if (count <= 0) break;
            append(buffer.data(), static_cast<std::size_t>(count));
        }
        int status{};
        pid_t waited{};
        do { waited = waitpid(child, &status, 0); } while (waited < 0 && errno == EINTR);
        if (waited == child && WIFEXITED(status)) value.code = WEXITSTATUS(status);
    }
    close(channel[0]);
#endif
    return value;
}

struct file_status {
    std::string path;
    std::string previous_path;
    char index{};
    char working{};
};

struct status {
    std::string branch;
    std::vector<file_status> files;
};

inline status parse_status(std::string_view records) {
    status value;
    const auto take = [&records] {
        const auto end = records.find('\0');
        if (end == std::string_view::npos) { records = {}; return std::string_view{}; }
        const auto item = records.substr(0, end);
        records.remove_prefix(end + 1);
        return item;
    };
    for (auto line = take(); line.size() >= 3; line = take()) {
        if (line.starts_with("## ")) {
            value.branch = line.substr(3);
            continue;
        }
        file_status file{std::string(line.substr(3)), {}, line[0], line[1]};
        if (file.index == 'R' || file.index == 'C' || file.working == 'R' || file.working == 'C')
            file.previous_path = take();
        value.files.push_back(std::move(file));
    }
    return value;
}

}
