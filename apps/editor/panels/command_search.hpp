#pragma once

#include <elem/inputbox.hpp>
#include <elem/button.hpp>
#include <algorithm>
#include <string>
#include <vector>

namespace editor::ui {

// Borrows buttons owned by the same modal.
class command_search final : public bgui::inputbox {
public:
    command_search() : bgui::inputbox("", "Buscar comandos...", .30f) {
        m_enter_func = [this](const std::string&) {
            filter();
            for (auto* button : m_buttons)
                if (button->is_enabled()) { button->on_released(); break; }
        };
    }

    void add_command(bgui::button& button) { m_buttons.push_back(&button); }

    void on_update() override {
        bgui::inputbox::on_update();
        if (m_previous != get_buffer()) filter();
    }

private:
    std::vector<bgui::button*> m_buttons;
    std::string m_previous;

    static std::string lower(std::string value) {
        std::transform(value.begin(), value.end(), value.begin(), [](unsigned char c) {
            return c >= 'A' && c <= 'Z' ? static_cast<char>(c + ('a' - 'A')) : static_cast<char>(c);
        });
        return value;
    }

    void filter() {
        m_previous = get_buffer();
        const auto needle = lower(m_previous);
        for (auto* button : m_buttons)
            button->set_enable(lower(button->get_label().get_buffer()).find(needle) != std::string::npos);
    }
};

}
