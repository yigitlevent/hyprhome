#include "Spots.hpp"
#include "Files.hpp"

#include "viewporter-client-protocol.h"
#include "xdg-shell-client-protocol.h"

#include <algorithm>
#include <cstring>
#include <poll.h>
#include <sys/mman.h>
#include <sys/socket.h>
#include <unistd.h>
#include <wayland-client.h>

struct Spots::Listeners {
    static void found(void* data, wl_registry* registry, uint32_t name, const char* interface, uint32_t) {
        auto& self = *static_cast<Spots*>(data);
        if (!std::strcmp(interface, wl_compositor_interface.name))
            self.m_compositor = static_cast<wl_compositor*>(wl_registry_bind(registry, name, &wl_compositor_interface, 4));
        else if (!std::strcmp(interface, wl_shm_interface.name))
            self.m_shm = static_cast<wl_shm*>(wl_registry_bind(registry, name, &wl_shm_interface, 1));
        else if (!std::strcmp(interface, wp_viewporter_interface.name))
            self.m_viewporter = static_cast<wp_viewporter*>(wl_registry_bind(registry, name, &wp_viewporter_interface, 1));
        else if (!std::strcmp(interface, xdg_wm_base_interface.name)) {
            self.m_shell = static_cast<xdg_wm_base*>(wl_registry_bind(registry, name, &xdg_wm_base_interface, 1));
            xdg_wm_base_add_listener(self.m_shell, &SHELL, nullptr);
        }
    }
    static void lost(void*, wl_registry*, uint32_t) {}
    static void ping(void*, xdg_wm_base* shell, uint32_t serial) {
        xdg_wm_base_pong(shell, serial);
    }

    static void resized(void* data, xdg_toplevel*, int32_t width, int32_t height, wl_array*) {
        auto& spot  = *static_cast<Spot*>(data);
        spot.width  = width;
        spot.height = height;
    }
    static void closed(void* data, xdg_toplevel*) {
        auto& spot = *static_cast<Spot*>(data);
        spot.owner->close(spot.number);
    }
    static void configured(void* data, xdg_surface* shell, uint32_t serial) {
        auto& spot = *static_cast<Spot*>(data);
        xdg_surface_ack_configure(shell, serial);
        wp_viewport_set_destination(spot.view, spot.width > 0 ? spot.width : 100, spot.height > 0 ? spot.height : 100);
        wl_surface_attach(spot.surface, spot.owner->m_nothing, 0, 0);
        wl_surface_damage_buffer(spot.surface, 0, 0, 1, 1);
        wl_surface_commit(spot.surface);
    }

    static constexpr wl_registry_listener  REGISTRY{.global = found, .global_remove = lost};
    static constexpr xdg_wm_base_listener  SHELL{.ping = ping};
    static constexpr xdg_toplevel_listener WINDOW{.configure = resized, .close = closed, .configure_bounds = nullptr, .wm_capabilities = nullptr};
    static constexpr xdg_surface_listener  SURFACE{.configure = configured};
};

Spots::Spot::~Spot() {
    if (window)
        xdg_toplevel_destroy(window);
    if (shell)
        xdg_surface_destroy(shell);
    if (view)
        wp_viewport_destroy(view);
    if (surface)
        wl_surface_destroy(surface);
}

Spots::Spots() {
    m_display = wl_display_connect(nullptr);
    if (!m_display)
        return;
    m_registry = wl_display_get_registry(m_display);
    wl_registry_add_listener(m_registry, &Listeners::REGISTRY, this);
    wl_display_roundtrip(m_display);
    const int FD = memfd_create("hyprhome-spot", MFD_CLOEXEC);
    if (!m_compositor || !m_shm || !m_viewporter || !m_shell || FD < 0 || ftruncate(FD, 4) != 0) {
        if (FD >= 0)
            ::close(FD);
        disconnect();
        return;
    }
    auto* const POOL = wl_shm_create_pool(m_shm, FD, 4);
    m_nothing        = wl_shm_pool_create_buffer(POOL, 0, 1, 1, 4, WL_SHM_FORMAT_ARGB8888);
    wl_shm_pool_destroy(POOL);
    ::close(FD);
}

Spots::~Spots() {
    disconnect();
}

void Spots::disconnect() {
    m_spots.clear();
    if (m_display)
        wl_display_disconnect(m_display);
    m_display = nullptr;
}

void Spots::open(int number) {
    if (!m_display || isOpen(number))
        return;
    auto  owned  = std::make_unique<Spot>();
    auto& spot   = *owned;
    spot.owner   = this;
    spot.number  = number;
    spot.surface = wl_compositor_create_surface(m_compositor);
    spot.view    = wp_viewporter_get_viewport(m_viewporter, spot.surface);
    spot.shell   = xdg_wm_base_get_xdg_surface(m_shell, spot.surface);
    xdg_surface_add_listener(spot.shell, &Listeners::SURFACE, &spot);
    spot.window = xdg_surface_get_toplevel(spot.shell);
    xdg_toplevel_add_listener(spot.window, &Listeners::WINDOW, &spot);
    xdg_toplevel_set_app_id(spot.window, "hyprhome-spot");
    xdg_toplevel_set_title(spot.window, titleOf(number).c_str());
    // Clicks and scrolling go through it.
    auto* const NOWHERE = wl_compositor_create_region(m_compositor);
    wl_surface_set_input_region(spot.surface, NOWHERE);
    wl_region_destroy(NOWHERE);
    wl_surface_commit(spot.surface);
    m_spots[number] = std::move(owned);
}

void Spots::close(int number) {
    m_spots.erase(number);
    if (m_display)
        wl_display_flush(m_display);
}

void Spots::wait(int milliseconds, int other) {
    const double END = now() + milliseconds / 1000.0;
    while (true) {
        if (m_display) {
            bool lost = false;
            while (!lost && wl_display_prepare_read(m_display) != 0)
                lost = wl_display_dispatch_pending(m_display) < 0;
            if (lost)
                disconnect();
            else
                wl_display_flush(m_display);
        }
        pollfd    ready[2] = {{other, POLLIN, 0}, {m_display ? wl_display_get_fd(m_display) : -1, POLLIN, 0}};
        const int LEFT     = std::max(0, int((END - now()) * 1000));
        const int COUNT    = poll(ready, 2, LEFT);
        if (m_display) {
            if (COUNT > 0 && ready[1].revents)
                wl_display_read_events(m_display);
            else
                wl_display_cancel_read(m_display);
            wl_display_dispatch_pending(m_display);
            if (wl_display_get_error(m_display)) {
                say("lost the connection that keeps places free");
                disconnect();
            }
        }
        if (COUNT > 0 && ready[0].revents) {
            // What happened does not matter, only that something did.
            char       news[8192];
            const auto SIZE = recv(other, news, sizeof(news), MSG_DONTWAIT);
            if (SIZE == 0)
                usleep(100000); // Hyprland is going away
            return;
        }
        if (now() >= END)
            return;
    }
}
