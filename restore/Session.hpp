#pragma once

#include "Apps.hpp"
#include "Hyprland.hpp"

#include <optional>
#include <string>
#include <vector>

// One window of the saved session.
struct Entry {
    std::string                  address, id; // while it is open
    int                          process = 0;
    std::string                  type, title, workspace;
    std::optional<Hyprland::Box> box; // none if it was opened on the canvas
    bool                         floating = false, pinned = false;
    int                          fullscreen = 0;
    Apps::Start                  start;
    double                       until = 0; // still starting: remembered until then
    std::string                  tag;       // the launch it comes from

    bool tiled() const {
        return !floating;
    }
};

namespace Session {
    struct Saved {
        std::string        instance, when;
        std::vector<Entry> windows;
    };

    Saved load();
    void  write(const std::vector<Entry>& entries);
    // What is open now. pending: windows that are still starting; without it,
    // those an earlier save still remembered.
    std::vector<Entry> current(const std::vector<Entry>* pending = nullptr);
}
