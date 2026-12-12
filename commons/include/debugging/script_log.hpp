#pragma once

#include <cstdint>
#include <deque>
#include <ctime>
#include <iostream>
#include <fstream>
#include <filesystem>
#include <optional>
#include <string>

namespace commons {

enum class script_log_level {
    info,
    warning,
    error
};

struct script_log_entry {
    std::string timestamp;
    std::string source;
    std::string message;
    std::optional<std::size_t> line;
    script_log_level level{script_log_level::info};
};

// Shared by script states in this process; the engine runs scripts on its UI thread.
class script_log {
public:
    static constexpr std::size_t capacity = 1000;
    static script_log& instance() { static script_log value; return value; }
    void write(
        std::uint32_t entity,
        const std::string& message,
        const script_log_level level = script_log_level::info
    ) {
        auto text = message.substr(0, 65536);
        auto line = "[lua][" + std::to_string(entity) + "] " + text;
        std::clog << line << '\n';
        if (m_output.is_open()) {
            const auto size = static_cast<std::uint32_t>(line.size());
            m_output.write(reinterpret_cast<const char*>(&size), sizeof(size));
            m_output.write(line.data(), size);
            m_output.flush();
        }
        script_log_entry entry;
        entry.timestamp = timestamp();
        entry.source = "[lua][" + std::to_string(entity) + "]";
        entry.message = text;
        entry.line = parse_line(text);
        entry.level = level;
        append(std::move(line), std::move(entry));
    }
    void set_output_file(const std::filesystem::path& path) {
        m_output = std::ofstream(path, std::ios::binary | std::ios::trunc);
    }
    void append(
        std::string line,
        const script_log_level level = script_log_level::info
    ) {
        script_log_entry entry;
        entry.timestamp = timestamp();
        entry.source = source_from_line(line);
        entry.message = line;
        entry.line = parse_line(line);
        entry.level = level;
        append(std::move(line), std::move(entry));
    }
    void append(std::string line, script_log_entry entry) {
        if (m_lines.size() == capacity) m_lines.pop_front();
        if (m_entries.size() == capacity) m_entries.pop_front();
        m_lines.push_back(std::move(line));
        m_entries.push_back(std::move(entry));
        ++m_revision;
    }
    void clear() { m_lines.clear(); m_entries.clear(); ++m_revision; }
    const std::deque<std::string>& lines() const { return m_lines; }
    const std::deque<script_log_entry>& entries() const { return m_entries; }
    std::size_t revision() const { return m_revision; }
private:
    std::ofstream m_output;
    std::deque<std::string> m_lines;
    std::deque<script_log_entry> m_entries;
    std::size_t m_revision{0};

    static std::string timestamp() {
        const auto now = std::time(nullptr);
        std::tm local{};
#if defined(_WIN32)
        localtime_s(&local, &now);
#else
        localtime_r(&now, &local);
#endif
        char buffer[16];
        std::strftime(buffer, sizeof(buffer), "%H:%M:%S", &local);
        return buffer;
    }
    static std::optional<std::size_t> parse_line(const std::string& message) {
        std::size_t colon = message.find(':');
        while (colon != std::string::npos) {
            ++colon;
            if (colon < message.size() && message[colon] >= '0' && message[colon] <= '9') {
                const auto end = message.find_first_not_of("0123456789", colon);
                try {
                    const auto value = std::stoull(message.substr(colon, end - colon));
                    if (value > 0) return static_cast<std::size_t>(value);
                } catch (...) {}
            }
            colon = message.find(':', colon);
        }
        return std::nullopt;
    }
    static std::string source_from_line(const std::string& line) {
        if (line.starts_with("[lua][")) {
            const auto end = line.find("] ");
            if (end != std::string::npos) return line.substr(0, end + 1);
        }
        return "runtime";
    }
};

// Read only complete records; a concurrent writer can still be flushing the last one.
inline void read_script_log(const std::filesystem::path& path, std::uintmax_t& offset) {
    std::ifstream input(path, std::ios::binary);
    if (!input) return;
    input.seekg(static_cast<std::streamoff>(offset));
    std::uint32_t size;
    while (input.read(reinterpret_cast<char*>(&size), sizeof(size))) {
        if (size > 66000) return;
        std::string line(size, '\0');
        if (!input.read(line.data(), size)) return;
        script_log::instance().append(std::move(line));
        offset += sizeof(size) + size;
    }
}

}
