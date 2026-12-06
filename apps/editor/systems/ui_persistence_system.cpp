#include "ui_persistence_system.hpp"

#include <bgui.hpp>
#include <elem/window.hpp>
#include <filesystem>
#include <fstream>
#include <stdexcept>
#include <vector>
#include "localized_layout.hpp"
#include "project_file_transaction.hpp"

namespace editor::ui {
namespace {

#include <array>
#include <string>
#include <string_view>

constexpr std::array<std::string_view, 3> optional_panels{ 
    "Debug", "Game", "Editor Diagnostics" 
};

std::string panel_identity(std::string_view title) {
    if (title == "Profiler" || title == tr("Profiler")) {
        return "Editor Diagnostics";
    }
    
    for (std::string_view panel : optional_panels) {
        // Use panel.data() caso tr() não aceite std::string_view nativamente
        if (title == panel || title == tr(panel.data())) {
            return std::string(panel);
        }
    }
    
    return {};
}

std::filesystem::path panel_state_path(const std::string& path) {
    return std::filesystem::path(path + ".panels");
}

void collect_windows(bgui::layout& layout, std::vector<bgui::window*>& windows) {
    for (auto& [layer, children] : layout.get_elements()) {
        (void)layer;
        for (auto& child : children) {
            if (auto* window = dynamic_cast<bgui::window*>(child.get()))
                windows.push_back(window);
            if (auto* nested = child->as_layout())
                collect_windows(*nested, windows);
        }
    }
}

std::set<std::string, std::less<>> read_hidden_panels(const std::string& path, bool& found) {
    const auto state_path = panel_state_path(path);
    std::error_code filesystem_error;
    found = std::filesystem::exists(state_path, filesystem_error);
    if (filesystem_error)
        throw std::runtime_error("Could not inspect panel state '" + state_path.string() +
            "': " + filesystem_error.message());
    if (!found)
        return {};

    const auto contents = project_files::read(state_path);
    rapidjson::Document document;
    document.Parse(contents.data(), contents.size());
    if (document.HasParseError() || !document.IsObject() ||
        !document.HasMember("version") || !document["version"].IsUint() ||
        document["version"].GetUint() != 1 || !document.HasMember("hidden") ||
        !document["hidden"].IsArray())
        throw std::runtime_error("Invalid editor panel state: " + state_path.string());

    std::set<std::string, std::less<>> result;
    for (const auto& item : document["hidden"].GetArray()) {
        if (!item.IsString())
            throw std::runtime_error("Invalid editor panel state entry: " + state_path.string());
        const auto identity = panel_identity(
            std::string_view(item.GetString(), item.GetStringLength()));
        if (identity.empty())
            throw std::runtime_error("Unknown editor panel in state: " +
                std::string(item.GetString(), item.GetStringLength()));
        result.insert(identity);
    }
    return result;
}

std::string encode_hidden_panels(const std::set<std::string, std::less<>>& hidden) {
    rapidjson::Document document(rapidjson::kObjectType);
    auto& allocator = document.GetAllocator();
    document.AddMember("version", 1, allocator);
    rapidjson::Value values(rapidjson::kArrayType);
    for (const auto& title : hidden)
        values.PushBack(rapidjson::Value(title.c_str(), allocator), allocator);
    document.AddMember("hidden", values, allocator);
    return project_files::encode(document);
}

}

bool ui_persistence_system::save(
    const std::string& path,
    std::string& error
) const {
    error.clear();
    canonical_layout_titles titles;
    std::vector<bgui::window*> windows;
    collect_windows(bgui::get_layout(), windows);
    std::set<std::string, std::less<>> present;
    for (auto* window : windows) {
        const auto identity = panel_identity(window->get_title().get_buffer());
        if (!identity.empty())
            present.insert(identity);
    }
    for (const auto panel : optional_panels)
        if (!present.contains(panel))
            m_hidden_panels.insert(std::string(panel));

    if (!bgui::save_configuration(path)) {
        error = "BGUI could not save the interface configuration to '" + path + "'.";
        return false;
    }

    const auto state_path = panel_state_path(path);
    try {
        project_files::stage({state_path, encode_hidden_panels(m_hidden_panels)});
        project_files::replace(state_path);
        return true;
    } catch (const std::exception& failure) {
        project_files::clean_temporaries({{state_path, {}}});
        error = "Could not save editor panel state: " + std::string(failure.what());
        return false;
    }
}

bool ui_persistence_system::load(
    const std::string& path,
    std::string& error
) const {
    error.clear();
    std::set<std::string, std::less<>> hidden;
    bool has_panel_state = false;
    try {
        hidden = read_hidden_panels(path, has_panel_state);
    } catch (const std::exception& failure) {
        error = failure.what();
        return false;
    }

    bool loaded = false;
    {
        canonical_layout_titles titles;
        loaded = bgui::load_configuration(path);
    }
    if (!loaded) {
        error = "BGUI could not load the interface configuration from '" + path + "'.";
        return false;
    }

    m_hidden_panels = has_panel_state ? std::move(hidden) :
        std::set<std::string, std::less<>>{};
    std::vector<bgui::window*> windows;
    collect_windows(bgui::get_layout(), windows);
    for (auto* window : windows) {
        const auto identity = panel_identity(window->get_title().get_buffer());
        if (!identity.empty() && m_hidden_panels.contains(identity))
            window->set_enable(false);
    }
    return true;
}

void ui_persistence_system::set_panel_hidden(std::string_view title, bool hidden) {
    const auto identity = panel_identity(title);
    if (identity.empty())
        return;
    if (hidden)
        m_hidden_panels.insert(identity);
    else
        m_hidden_panels.erase(identity);
}

}
