#pragma once

#include <map>
#include <memory>
#include <string>

struct wl_buffer;
struct wl_compositor;
struct wl_display;
struct wl_registry;
struct wl_shm;
struct wl_surface;
struct wp_viewport;
struct wp_viewporter;
struct xdg_surface;
struct xdg_toplevel;
struct xdg_wm_base;

// Invisible windows that keep a place in the layout for an app that is still
// starting. They belong to this program, so they are gone when it is.
class Spots {
  public:
    Spots();
    ~Spots();
    Spots(const Spots&) = delete;

    bool works() const {
        return m_display != nullptr;
    }
    void open(int number);
    void close(int number);
    bool isOpen(int number) const {
        return m_spots.contains(number);
    }
    bool none() const {
        return m_spots.empty();
    }
    static std::string titleOf(int number) {
        return "spot " + std::to_string(number);
    }

    // Waits this long at most, less when Hyprland has news on the other socket.
    void wait(int milliseconds, int other);

  private:
    struct Spot {
        Spots*        owner   = nullptr;
        int           number  = 0;
        wl_surface*   surface = nullptr;
        wp_viewport*  view    = nullptr;
        xdg_surface*  shell   = nullptr;
        xdg_toplevel* window  = nullptr;
        int           width = 0, height = 0;
        ~Spot();
    };
    struct Listeners;

    void disconnect();

    wl_display*                          m_display    = nullptr;
    wl_registry*                         m_registry   = nullptr;
    wl_compositor*                       m_compositor = nullptr;
    wl_shm*                              m_shm        = nullptr;
    wp_viewporter*                       m_viewporter = nullptr;
    xdg_wm_base*                         m_shell      = nullptr;
    wl_buffer*                           m_nothing    = nullptr; // one see-through pixel
    std::map<int, std::unique_ptr<Spot>> m_spots;
};
