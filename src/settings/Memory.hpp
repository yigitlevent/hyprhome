#pragma once

#include "globals.hpp"

#include <hyprland/src/desktop/DesktopTypes.hpp>
#include <hyprland/src/helpers/math/Math.hpp>

#include <optional>
#include <string>
#include <unordered_map>
#include <vector>

// Where windows live on the canvas, how big each app's windows are and what each
// screen looks at, remembered across restarts. A closed window keeps its entry so
// it can come home when it is opened again.
namespace Hyprhome::Memory {

    struct SWindowPlacement {
        PHLWINDOW   window;
        CBox        box;
        std::string monitor;
    };

    struct SCamera {
        Vector2D offset;
        double   zoom = 0; // 0: not known
    };
    using Cameras = std::unordered_map<std::string, SCamera>;

    // A dialog, or a window that can't be resized (often a startup window). It
    // says nothing about how big the app's windows are, or where they go.
    bool isDialog(const PHLWINDOW& window);
    bool isFixedSize(const PHLWINDOW& window);

    // restoring: true while a fresh canvas is being populated (login, first
    // open). Then any window of a remembered app may take that app's most
    // recent free spot, at the size it had. Afterwards only the first window
    // of an app comes home, at the size of the app.
    std::optional<CBox> claim(const PHLWINDOW& window, const std::string& monitor, bool restoring);
    void                closed(const PHLWINDOW& window);

    // The size an app's next window gets: what its last one was resized to, or
    // opened as.
    std::optional<Vector2D> appSize(const PHLWINDOW& window);
    void                    setAppSize(const PHLWINDOW& window, const Vector2D& size);

    std::optional<SCamera> camera(const std::string& monitor);
    void                   saveCameras(const Cameras& cameras);
    void                   save(const std::vector<SWindowPlacement>& windows, const Cameras& cameras);
    std::string            path();
}
