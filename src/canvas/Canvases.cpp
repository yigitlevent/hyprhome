#include "canvas/IOverview.hpp"

#include <algorithm>

#include <hyprland/src/desktop/state/FocusState.hpp>
#include <hyprland/src/output/Monitor.hpp>

// The list of open canvases, one per screen.

static std::vector<SP<IOverview>> g_canvases;

const std::vector<SP<IOverview>>& canvases() {
    return g_canvases;
}

SP<IOverview> canvasForMonitor(PHLMONITOR monitor) {
    if (!monitor)
        return {};

    const auto IT = std::ranges::find_if(g_canvases, [&monitor](const auto& overview) { return overview && overview->pMonitor.lock() == monitor; });
    return IT == g_canvases.end() ? SP<IOverview>{} : *IT;
}

SP<IOverview> canvasAt(const Vector2D& point) {
    const auto IT = std::ranges::find_if(g_canvases, [&point](const auto& overview) {
        const auto monitor = overview ? overview->pMonitor.lock() : PHLMONITOR{};
        return monitor && monitor->logicalBox().containsPoint(point);
    });
    return IT == g_canvases.end() ? SP<IOverview>{} : *IT;
}

bool canvasSteppedAside(const PHLMONITOR& monitor); // Fullscreen.cpp

// The canvas on the screen in use. None if that screen has no canvas: keys and
// focus there are not for the canvases on other screens.
SP<IOverview> focusedCanvas() {
    return canvasForMonitor(Desktop::focusState()->monitor());
}

// The canvas being drawn or searched, which need not be on the screen in use.
SP<IOverview> activeCanvas() {
    if (const auto monitor = Desktop::focusState()->monitor()) {
        if (const auto overview = canvasForMonitor(monitor))
            return overview;
        // A fullscreen window has the focused screen to itself (its canvas
        // stepped aside); the other screens' canvases must not take focus
        // or keys from it.
        if (canvasSteppedAside(monitor))
            return {};
    }

    if (g_activeCanvas && std::ranges::find(g_canvases, g_activeCanvas) != g_canvases.end())
        return g_activeCanvas;

    return g_canvases.empty() ? SP<IOverview>{} : g_canvases.front();
}

void closeAll() {
    const auto overviews = g_canvases;
    for (const auto& overview : overviews) {
        if (overview)
            overview->close();
    }
}

void registerCanvas(const SP<IOverview>& overview) {
    if (!overview || std::ranges::find(g_canvases, overview) != g_canvases.end())
        return;

    g_canvases.emplace_back(overview);
    g_activeCanvas = overview;
}

void unregisterCanvas(IOverview* overview) {
    if (!overview)
        return;

    // Keep it alive until it is off the list. Its destructor puts windows back,
    // which runs hooks that look canvases up; destroying it from inside the
    // erase let them find the dying one and free it twice.
    std::vector<SP<IOverview>> doomed;
    for (const auto& candidate : g_canvases) {
        if (candidate.get() == overview)
            doomed.emplace_back(candidate);
    }

    std::erase_if(g_canvases, [overview](const auto& candidate) { return candidate.get() == overview; });
    g_activeCanvas = activeCanvas();
}

void unregisterCanvasForMonitor(PHLMONITOR monitor) {
    const auto overview = canvasForMonitor(monitor);
    if (overview)
        unregisterCanvas(overview.get());
}

void clearCanvases() {
    auto overviews = std::move(g_canvases);
    g_canvases.clear();
    g_activeCanvas.reset();
    overviews.clear();
}
