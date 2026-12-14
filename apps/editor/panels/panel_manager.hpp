#pragma once

#include "panel.hpp"

#include <lay/dock.hpp>
#include <elem/window.hpp>

#include <algorithm>
#include <cctype>
#include <memory>
#include <string>
#include <utility>
#include <vector>

namespace editor::ui {

namespace detail {

inline const char* panel_icon_for_title(std::string title) {
    std::transform(title.begin(), title.end(), title.begin(), [](unsigned char ch) {
        return static_cast<char>(std::tolower(ch));
    });
    if (title.find("scene") != std::string::npos ||
        title.find("cena") != std::string::npos)
        return "camera";
    if (title.find("game") != std::string::npos ||
        title.find("jogo") != std::string::npos)
        return "play_circle";
    if (title.find("entity") != std::string::npos ||
        title.find("entidade") != std::string::npos ||
        title.find("hierarchy") != std::string::npos ||
        title.find("hierarquia") != std::string::npos)
        return "cube";
    if (title.find("component") != std::string::npos ||
        title.find("componente") != std::string::npos ||
        title.find("profiler") != std::string::npos)
        return "settings";
    if (title.find("file") != std::string::npos ||
        title.find("arquivo") != std::string::npos)
        return "folder";
    if (title.find("debug") != std::string::npos)
        return "bug";
    if (title.find("script") != std::string::npos)
        return "code";
    if (title.find("model") != std::string::npos ||
        title.find("modelo") != std::string::npos ||
        title.find("mesh") != std::string::npos ||
        title.find("malha") != std::string::npos)
        return "cube";
    if (title.find("animation") != std::string::npos ||
        title.find("anima") != std::string::npos)
        return "play";
    return "info";
}

}

class panel_manager final {
public:
    explicit panel_manager(bgui::dock& dock) : m_dock(dock) {}

    template <typename T, typename... Args>
    T& add(Args&&... args) {
        auto value = std::make_unique<T>(std::forward<Args>(args)...);
        auto& result = *value;
        result.build(m_dock);
        for (auto& [layer, children] : m_dock.get_elements()) {
            (void)layer;
            for (auto& child : children)
                if (auto* window = dynamic_cast<bgui::window*>(child.get()))
                    window->set_icon_glyph(
                        detail::panel_icon_for_title(
                            window->get_title().get_buffer()
                        )
                    );
        }
        m_panels.push_back(std::move(value));
        return result;
    }

    void update() {
        for (auto& value : m_panels)
            if (value)
                value->update();
    }

private:
    bgui::dock& m_dock;
    std::vector<std::unique_ptr<editor_panel>> m_panels;
};

}
