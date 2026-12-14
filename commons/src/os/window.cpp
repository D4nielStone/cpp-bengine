#include "profiling/profiler.hpp"
#include "os/window.hpp"
#include "file_drop_bridge.hpp"
#include "loaders/shader.hpp"

#include <filesystem>
#include <algorithm>
#include <cmath>
#include <optional>
#include <stdexcept>
#include <utility>

#include <glad.h>
#include <bgui.hpp>
#include <bgui_backend_glfw.hpp>
#include <glfw/bgui_backend_glfw_events.hpp>
#include <os/style_manager.hpp>
#include <os/resource_files.hpp>

namespace {
    template<typename T>
    void override_value(std::optional<T>& target, const std::optional<T>& value) {
        if (value)
            target = value;
    }

    void override_color(bgui::state_color& target, const bgui::state_color& value) {
        override_value(target.normal, value.normal);
        override_value(target.hover, value.hover);
        override_value(target.pressed, value.pressed);
        override_value(target.focused, value.focused);
        override_value(target.disabled, value.disabled);
    }

    void override_style(bgui::style& target, const bgui::style& value) {
        override_value(target.layout.size_mode, value.layout.size_mode);
        override_value(target.layout.align, value.layout.align);
        override_value(target.layout.margin, value.layout.margin);
        override_value(target.layout.padding, value.layout.padding);
        override_value(target.layout.limit_min, value.layout.limit_min);
        override_value(target.layout.limit_max, value.layout.limit_max);
        override_value(target.layout.size, value.layout.size);
        override_value(target.layout.ori, value.layout.ori);

        override_color(target.visual.background, value.visual.background);
        override_color(target.visual.border, value.visual.border);
        override_color(target.visual.text, value.visual.text);
        override_value(target.visual.border_radius, value.visual.border_radius);
        override_value(target.visual.border_size, value.visual.border_size);
        override_value(target.visual.font, value.visual.font);
        override_value(target.visual.visible, value.visual.visible);
    }

    void apply_editor_theme_overrides(bgui::theme& theme) {
        const auto apply_styles = [](auto& target, const auto& source) {
            for (const auto& [name, value] : source)
                override_style(target[name], value);
        };
        const auto apply_config = [&](const char* filename) {
            auto override_path = std::filesystem::path("assets") / "themes" / filename;
            if (!bgui::resource_files::exists(override_path))
                override_path = std::filesystem::path(COMMONS_ASSET_DIR) /
                    "themes" / filename;
            if (!bgui::resource_files::exists(override_path))
                throw std::runtime_error(
                    "[ui] Could not find editor theme configuration: " +
                    override_path.string()
                );

            const auto overrides = bgui::load_theme(override_path.string());
            override_style(theme.base, overrides.base);
            apply_styles(theme.types, overrides.types);
            apply_styles(theme.classes, overrides.classes);
            apply_styles(theme.ids, overrides.ids);
        };
        apply_config("editor-visual.cfg");
    }

    bgui::theme editor_theme() {
        auto theme = bgui::dark_theme();
        apply_editor_theme_overrides(theme);
        return theme;
    }

}

using namespace COMMONS_NS;

namespace {
    void initialize_opengl_state() {
        if (!gladLoadGLLoader(reinterpret_cast<GLADloadproc>(glfwGetProcAddress))) {
            throw std::runtime_error("Failed to initialize OpenGL loader.");
        }

        glEnable(GL_BLEND);
        glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
        glEnable(GL_FRAMEBUFFER_SRGB);
    }
}

window::window(const std::string& title, int width, int height, const bool fullscreen)
    : m_ecs(std::make_shared<ecs>()) {
    GLFWmonitor* monitor = nullptr;
    if (fullscreen) {
        if (!glfwInit())
            throw std::runtime_error("Failed to initialize GLFW.");
        monitor = glfwGetPrimaryMonitor();
        const auto* mode = monitor ? glfwGetVideoMode(monitor) : nullptr;
        if (!mode) {
            glfwTerminate();
            throw std::runtime_error("Could not determine the primary display mode.");
        }
        width = mode->width;
        height = mode->height;
    }
    m_window = bgui::set_up_glfw(width, height, title.c_str(), 0, monitor, nullptr, true);
    glfwSetWindowUserPointer(m_window, this);
    bgui::style_manager::get_instance().apply_theme(editor_theme());

    try {
        initialize_opengl_state();
        m_interface = std::make_unique<bgui::scoped_interface>();
    } catch (...) {
        if (m_window) {
            bgui::shutdown_glfw();
            m_window = nullptr;
        }
        throw;
    }
}

window::~window() {
    set_file_drop_callback({});
    bgui::get_context().m_refresh_func = {};
    if (m_window)
        glfwMakeContextCurrent(m_window);
    m_systems.clear();
    for (const auto& [id, components] : m_ecs->entities)
        for (const auto& [mask, component] : components)
            if (component) component->release_graphics_resources();
    m_ecs->entities.clear();
    m_ecs->mascaras.clear();
    m_ecs->live_entities.clear();
    m_ecs->entity_names.clear();
    m_ecs.reset();
    desload_shaders();
    m_interface.reset();

    if (m_window) {
        bgui::shutdown_glfw();
        m_window = nullptr;
    }
}

void window::add(const std::shared_ptr<system>& instance) {
    if (!instance) {
        throw std::invalid_argument("Cannot add a null system to the window.");
    }

    instance->setup(m_ecs);
    m_systems.push_back(instance);
}

std::shared_ptr<ecs> window::get_ecs() const noexcept {
    return m_ecs;
}

double window::delta_time() const noexcept {
    return m_time.delta.count();
}

void window::refresh() {
    if (!m_window || glfwWindowShouldClose(m_window)) {
        return;
    }

    if (m_file_drop_bridge) m_file_drop_bridge->poll_events();
    auto drops = std::move(m_pending_drops);
    m_pending_drops.clear();
    for (const auto& drop : drops)
        if (m_file_drop_callback) m_file_drop_callback(drop.paths, drop.x, drop.y);

    m_time.calculateDT();
    bubble::profiler::instance().next_frame(delta_time());
    BUBBLE_PROFILE("Window systems", "CPU");

    for (const auto& instance : m_systems) {
        if (instance) {
            instance->update(m_ecs);
        }
    }

}

void window::set_close_request_callback(std::function<void()> callback) {
    m_close_request_callback = std::move(callback);
    if (m_window) {
        glfwSetWindowUserPointer(m_window, this);
        glfwSetWindowCloseCallback(
            m_window,
            m_close_request_callback ? close_callback : nullptr
        );
    }
}

void window::close() {
    if (m_window)
        glfwSetWindowShouldClose(m_window, GLFW_TRUE);
}

void window::reopen() {
    if (m_window)
        glfwSetWindowShouldClose(m_window, GLFW_FALSE);
}

void window::resize(const int width, const int height) {
    if (m_window && width > 0 && height > 0)
        glfwSetWindowSize(m_window, width, height);
}

void window::minimize() {
    if (m_window) glfwIconifyWindow(m_window);
}

void window::toggle_maximize() {
    if (!m_window) return;
    if (!m_maximized) {
        glfwGetWindowPos(m_window, &m_restore_x, &m_restore_y);
        glfwGetWindowSize(m_window, &m_restore_width, &m_restore_height);
        glfwMaximizeWindow(m_window);
        m_maximized = true;
    } else {
        glfwRestoreWindow(m_window);
        glfwSetWindowPos(m_window, m_restore_x, m_restore_y);
        glfwSetWindowSize(m_window, m_restore_width, m_restore_height);
        m_maximized = false;
    }
}

void window::drag_by(
    const int dx,
    const int dy,
    const int cursor_x,
    const int cursor_y,
    const bool restore_maximized
) {
    if (!m_window) return;

    if (m_maximized) {
        if (!restore_maximized) return;

        int window_x{}, window_y{}, window_width{}, window_height{};
        glfwGetWindowPos(m_window, &window_x, &window_y);
        glfwGetWindowSize(m_window, &window_width, &window_height);
        const int screen_cursor_x = window_x + cursor_x;
        const int screen_cursor_y = window_y + cursor_y;

        toggle_maximize();

        const int restored_cursor_x = window_width > 0
            ? cursor_x * m_restore_width / window_width
            : cursor_x;
        glfwSetWindowPos(
            m_window,
            screen_cursor_x - restored_cursor_x,
            screen_cursor_y - cursor_y
        );
        return;
    }

    int window_x{}, window_y{};
    glfwGetWindowPos(m_window, &window_x, &window_y);
    window_x += dx;
    window_y += dy;
    glfwSetWindowPos(m_window, window_x, window_y);

    int window_width{}, window_height{};
    glfwGetWindowSize(m_window, &window_width, &window_height);
    int monitor_count{};
    GLFWmonitor** monitors = glfwGetMonitors(&monitor_count);
    constexpr int snap_distance = 12;

    for (int i = 0; monitors && i < monitor_count; ++i) {
        int monitor_x{}, monitor_y{};
        glfwGetMonitorPos(monitors[i], &monitor_x, &monitor_y);
        const auto* mode = glfwGetVideoMode(monitors[i]);
        if (!mode) continue;

        const bool overlaps_monitor =
            window_x < monitor_x + mode->width &&
            window_x + window_width > monitor_x;
        if (overlaps_monitor &&
            std::abs(window_y - monitor_y) <= snap_distance) {
            toggle_maximize();
            return;
        }
    }
}

void window::close_callback(GLFWwindow* native_window) {
    auto* instance = static_cast<window*>(
        glfwGetWindowUserPointer(native_window)
    );
    if (instance)
        instance->handle_close_request();
}

void window::handle_close_request() {
    if (!m_close_request_callback)
        return;

    glfwSetWindowShouldClose(m_window, GLFW_FALSE);
    m_close_request_callback();
}

void window::loop(std::function<void()> first_frame) {
    if (!m_window) {
        throw std::logic_error("The window is not initialized.");
    }

    if (m_looping) {
        throw std::logic_error("The window loop is already running.");
    }

    auto& refresh_callback = bgui::get_context().m_refresh_func;
    const auto previous_callback = refresh_callback;
    refresh_callback = [this, previous_callback, first_frame = std::move(first_frame)]() mutable {
        auto deferred = std::move(m_deferred);
        m_deferred.clear();
        for (auto& task : deferred) task();
        refresh();
        if (previous_callback) {
            previous_callback();
        }
        bgui::swap_glfw();
        if (auto callback = std::exchange(first_frame, {})) callback();
    };
    m_looping = true;
    bgui::glfw_event_observer previous_event_observer;
    previous_event_observer = bgui::set_glfw_event_observer([this, &previous_event_observer]() {
        if (previous_event_observer) previous_event_observer();
        if (m_file_drop_bridge) m_file_drop_bridge->poll_events();
    });

    try {
        bgui::glfw_main_loop();
    } catch (...) {
        bgui::set_glfw_event_observer(std::move(previous_event_observer));
        refresh_callback = previous_callback;
        m_looping = false;
        throw;
    }

    bgui::set_glfw_event_observer(std::move(previous_event_observer));
    refresh_callback = previous_callback;
    m_looping = false;
}

void window::set_file_drop_callback(file_drop_callback callback) {
    m_file_drop_bridge.reset();
    m_file_drop_callback = std::move(callback);
    m_pending_drops.clear();
    if (!m_window) return;
    glfwSetDropCallback(m_window, m_file_drop_callback ? drop_callback : nullptr);
    if (m_file_drop_callback)
        m_file_drop_bridge = detail::make_file_drop_bridge(m_window,
            [this](std::vector<std::filesystem::path> paths, int x, int y) {
                m_pending_drops.push_back({std::move(paths), x, y});
            });
}

bool window::file_drag_hovered() const {
    return m_file_drop_callback && m_file_drop_bridge && m_file_drop_bridge->hovered();
}

void window::drop_callback(GLFWwindow* native_window, int count, const char** paths) {
    auto* instance = static_cast<window*>(glfwGetWindowUserPointer(native_window));
    if (!instance || !instance->m_file_drop_callback) return;
    pending_drop drop;
    double x{}, y{};
    glfwGetCursorPos(native_window, &x, &y);
    drop.x = static_cast<int>(x);
    drop.y = static_cast<int>(y);
    for (int i = 0; i < count; ++i) drop.paths.push_back(std::filesystem::path(reinterpret_cast<const char8_t*>(paths[i])));
    instance->m_pending_drops.push_back(std::move(drop));
}
