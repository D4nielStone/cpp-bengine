#pragma once

#include <string>
#include <string_view>
#include <set>

namespace editor::ui {

class ui_persistence_system final {
public:
    bool save(const std::string& path, std::string& error) const;
    bool load(const std::string& path, std::string& error) const;
    void set_panel_hidden(std::string_view title, bool hidden);

private:
    mutable std::set<std::string, std::less<>> m_hidden_panels;
};

}
