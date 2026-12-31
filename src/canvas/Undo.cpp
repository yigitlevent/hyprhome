#include "canvas/Internal.hpp"

// Undo and redo of window moves on the canvas.

std::vector<std::vector<SCanvasSavedWindow>> g_canvasUndo;
std::vector<std::vector<SCanvasSavedWindow>> g_canvasRedo;

bool CCanvas::nudgeWindow(PHLWINDOW window, const Vector2D& direction, bool checkpoint) {
    const auto MONITOR = pMonitor.lock();
    window             = getOverviewWindowToShow(window);
    const auto TARGET  = window ? window->layoutTarget() : nullptr;
    if (!MONITOR || !shouldShowOverviewWindow(window) || !TARGET || !TARGET->floating())
        return false;

    if (checkpoint)
        checkpointCanvas();
    const float STEP = std::max(8, Hyprhome::Config::getCanvasGridSize());
    auto        BOX  = TARGET->position();
    BOX.translate(direction * STEP);
    BOX = snapCanvasWindowBox(BOX, MONITOR, TARGET);
    TARGET->setPositionGlobal(BOX);
    TARGET->warpPositionSize();
    TARGET->damageEntire();

    // Only chase the window once it starts to leave the view; otherwise the
    // world would appear to slide under a window that stands still.
    auto VIEW = currentCanvasViewportWorld();
    VIEW.expand(-STEP);
    if (!VIEW.containsPoint(BOX.middle()))
        *viewOffset = viewOffset->goal() + direction * STEP;
    markBlurDirty();
    noteCanvasLayoutChanged();
    damage();
    return true;
}

std::vector<SCanvasSavedWindow> captureCanvasSnapshot() {
    std::vector<SCanvasSavedWindow> snapshot;
    for (const auto& w : Desktop::windowState()->windows())
        if (shouldShowOverviewWindow(w) && w->layoutTarget() && !canvasEmbedHost(w))
            snapshot.push_back(saveCanvasWindow(w));
    return snapshot;
}

void applyCanvasSnapshot(const std::vector<SCanvasSavedWindow>& snapshot) {
    g_canvasRestoring = true;
    for (const auto& saved : snapshot) {
        const auto w = saved.window.lock();
        if (!validMapped(w) || !w->layoutTarget())
            continue;
        if (const auto ws = saved.workspace.lock(); ws) {
            moveCanvasWindowToWorkspace(w, ws);
            if (g_canvasNativeLayout.contains(w->metadata().stableID()))
                g_canvasNativeLayout.at(w->metadata().stableID()).workspace = ws;
        }
        const auto TARGET = w->layoutTarget(); // moving workspaces can replace it
        if (!TARGET)
            continue;
        TARGET->rememberFloatingSize(saved.box.size());
        TARGET->setPositionGlobal(saved.box);
        TARGET->warpPositionSize();
    }
    g_canvasRestoring = false;
}

void CCanvas::checkpointCanvas() {
    if (g_canvasRestoring)
        return;
    if (g_canvasUndo.size() >= 30)
        g_canvasUndo.erase(g_canvasUndo.begin());
    g_canvasUndo.push_back(captureCanvasSnapshot());
    g_canvasRedo.clear();
}

bool CCanvas::canvasRedo() {
    if (closing || g_canvasRedo.empty())
        return false;
    auto snapshot = std::move(g_canvasRedo.back());
    g_canvasRedo.pop_back();
    g_canvasUndo.push_back(captureCanvasSnapshot());
    applyCanvasSnapshot(snapshot);
    redrawAll();
    noteCanvasLayoutChanged();
    damage();
    return true;
}
