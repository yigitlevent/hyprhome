#include "canvas/Internal.hpp"

// Turns places on the screen into places on the canvas, and back.

static CBox getOverviewBox(CBox box, PHLMONITOR monitor, float scale, const Vector2D& viewOffset, bool round = true) {
    const auto MONITORSCALE    = monitor->m_scale;
    const auto VIEWPORT_CENTER = CBox{{}, monitor->m_size * MONITORSCALE}.middle();

    box = {box.pos() * MONITORSCALE, box.size() * MONITORSCALE};
    box.translate(-VIEWPORT_CENTER).scale(scale).translate(VIEWPORT_CENTER).translate(-viewOffset * scale * MONITORSCALE);
    if (round)
        box.round();

    return box;
}

CBox getOverviewGlobalBox(CBox globalBox, PHLMONITOR monitor, float scale, const Vector2D& viewOffset, bool round) {
    return getOverviewBox({globalBox.pos() - monitor->m_position, globalBox.size()}, monitor, scale, viewOffset, round);
}

CBox getOverviewWindowBox(const PHLWINDOW& window, PHLMONITOR monitor, float scale, const Vector2D& viewOffset, bool round) {
    if (!window)
        return {};

    return getOverviewGlobalBox(window->geometricBox(Desktop::View::IGeometric::GEOMETRIC_CURRENT), monitor, scale, viewOffset, round);
}

CBox getOverviewDragWindowBox(const PHLWINDOW& window, PHLMONITOR monitor, float scale, const Vector2D& viewOffset, bool round) {
    if (!window)
        return {};

    const auto TARGET = window->layoutTarget();
    if (window->grouping().group() && TARGET)
        return getOverviewGlobalBox(TARGET->position(), monitor, scale, viewOffset, round);

    return getOverviewWindowBox(window, monitor, scale, viewOffset, round);
}

Vector2D getOverviewMousePosLocal(PHLMONITOR monitor) {
    return getOverviewPointLocal(monitor, g_pInputManager->getMouseCoordsInternal());
}

// A point in layout coordinates as the overview sees it: monitor pixels, with
// the lens undone so it lines up with the windows drawn beneath it.
Vector2D getOverviewPointLocal(PHLMONITOR monitor, const Vector2D& global) {
    if (!monitor)
        return {};

    auto        point    = (global - monitor->m_position) * monitor->m_scale;
    const auto  OVERVIEW = canvasForMonitor(monitor);
    const auto  SPATIAL  = OVERVIEW ? dc<CCanvas*>(OVERVIEW.get()) : nullptr;
    const float PROGRESS = SPATIAL ? SPATIAL->distortionProgress() : 0.F;
    if (!Hyprhome::Config::getBarrelEnabled() || Hyprhome::BarrelShader::shaderPath().empty() || PROGRESS <= 0.F)
        return point;

    const auto SIZE = monitor->m_size * monitor->m_scale;
    if (SIZE.x <= 0.F || SIZE.y <= 0.F)
        return point;

    Vector2D    centered{point.x / SIZE.x * 2.F - 1.F, point.y / SIZE.y * 2.F - 1.F};
    const float RADIUS2   = centered.x * centered.x + centered.y * centered.y;
    const float STRENGTH  = Hyprhome::Config::getBarrelStrength() * PROGRESS;
    const float EDGESCALE = 1.F + (Hyprhome::Config::getBarrelEdgeScale() - 1.F) * PROGRESS;
    const float FACTOR    = (1.F + STRENGTH * RADIUS2) / EDGESCALE;
    centered              = centered * FACTOR;
    return {(centered.x * 0.5F + 0.5F) * SIZE.x, (centered.y * 0.5F + 0.5F) * SIZE.y};
}

bool isOverviewPointerOnMonitor(PHLMONITOR monitor) {
    const auto overview = monitor ? canvasAt(g_pInputManager->getMouseCoordsInternal()) : SP<IOverview>{};
    return overview && overview->pMonitor.lock() == monitor;
}

CBox getOverviewWorkspaceBox(PHLMONITOR monitor, float scale, const Vector2D& viewOffset) {
    return getOverviewBox({{}, monitor->m_size}, monitor, scale, viewOffset);
}

static CBox getWorkspaceGlobalBox(PHLWORKSPACE workspace, PHLMONITOR fallbackMonitor) {
    const auto MONITOR = workspace && workspace->m_monitor ? workspace->m_monitor.lock() : fallbackMonitor;
    if (!MONITOR)
        return {};

    return {MONITOR->m_position, MONITOR->m_size};
}

CBox clampBoxToWorkspace(CBox box, PHLWORKSPACE workspace, PHLMONITOR fallbackMonitor, float margin) {
    const auto WORKSPACEBOX = getWorkspaceGlobalBox(workspace, fallbackMonitor);
    if (WORKSPACEBOX.width <= 0 || WORKSPACEBOX.height <= 0)
        return box;

    const float CLAMPMARGIN = std::max(0.F, margin);
    const float MINX        = WORKSPACEBOX.x + CLAMPMARGIN;
    const float MINY        = WORKSPACEBOX.y + CLAMPMARGIN;
    const float MAXX        = WORKSPACEBOX.x + std::max(0.F, sc<float>(WORKSPACEBOX.width - box.width - 2.F * CLAMPMARGIN)) + CLAMPMARGIN;
    const float MAXY        = WORKSPACEBOX.y + std::max(0.F, sc<float>(WORKSPACEBOX.height - box.height - 2.F * CLAMPMARGIN)) + CLAMPMARGIN;

    box.x = std::clamp(sc<float>(box.x), MINX, std::max(MINX, MAXX));
    box.y = std::clamp(sc<float>(box.y), MINY, std::max(MINY, MAXY));

    return box;
}

bool overviewBoxIntersectsMonitor(const CBox& box, PHLMONITOR monitor) {
    if (!monitor || box.width <= 0 || box.height <= 0)
        return false;

    const auto RENDERSIZE = monitor->m_size * monitor->m_scale;

    return box.x < RENDERSIZE.x && box.x + box.width > 0 && box.y < RENDERSIZE.y && box.y + box.height > 0;
}

double overviewBoxCenterDistanceSquared(const CBox& a, const CBox& b) {
    const auto ACENTER = a.middle();
    const auto BCENTER = b.middle();
    const auto DX      = ACENTER.x - BCENTER.x;
    const auto DY      = ACENTER.y - BCENTER.y;

    return DX * DX + DY * DY;
}

PHLWINDOW CCanvas::windowAtOverviewPoint(const Vector2D& point) const {
    return canvasDesktopWindowAtPoint(point);
}

PHLWINDOW CCanvas::windowAtOverviewCursor() {
    return windowAtOverviewPoint(lastMousePosLocal);
}

CBox CCanvas::canvasDesktopWindowBox(const PHLWINDOW& window, bool atGoal) const {
    const auto MONITOR = pMonitor.lock();
    if (MONITOR && canvasScreenFixedWindow(window))
        return getOverviewGlobalBox(window->geometricBox(Desktop::View::IGeometric::GEOMETRIC_CURRENT), MONITOR, 1.F, Vector2D{}, false);
    if (!MONITOR || !shouldShowOverviewWindow(window))
        return {};

    return getOverviewGlobalBox(window->geometricBox(Desktop::View::IGeometric::GEOMETRIC_CURRENT), MONITOR, atGoal ? scale->goal() : scale->value(),
                                atGoal ? viewOffset->goal() : viewOffset->value(), false);
}

CBox CCanvas::canvasWorldToScreen(const CBox& world) const {
    const auto MONITOR = pMonitor.lock();
    if (!MONITOR)
        return world;
    const float    ZOOM = std::max(scale->value(), 0.01F);
    const Vector2D HALF = MONITOR->m_size / 2.0;
    return CBox{MONITOR->m_position + HALF + (world.pos() - MONITOR->m_position - HALF - viewOffset->value()) * ZOOM, world.size() * ZOOM};
}

std::optional<CBox> CCanvas::canvasScreenToWorld(const CBox& screenGlobal, bool atGoal) const {
    const auto MONITOR = pMonitor.lock();
    if (!MONITOR || closing)
        return std::nullopt;
    // The inverse of getOverviewBox: a monitor-local point p shows the real
    // point  position + half + camera + (p - half) / zoom. atGoal: as it will
    // be once the camera has arrived.
    const float    ZOOM   = std::max(atGoal ? scale->goal() : scale->value(), 0.01F);
    const Vector2D CAMERA = atGoal ? viewOffset->goal() : viewOffset->value();
    const Vector2D HALF   = MONITOR->m_size / 2.0;
    const Vector2D P0     = screenGlobal.pos() - MONITOR->m_position;
    return CBox{MONITOR->m_position + HALF + CAMERA + (P0 - HALF) / ZOOM, screenGlobal.size() / ZOOM};
}

// Whether this much of a window, by default nearly all, is on the screens, one or across several,
// once the canvases have moved to where they are going.
bool CCanvas::canvasWindowOnScreen(const PHLWINDOW& window, double share) {
    double visible = 0.0, area = 0.0;
    for (const auto& overview : canvases()) {
        const auto* CANVAS  = canvasOf(overview);
        const auto  MONITOR = CANVAS ? CANVAS->canvasMonitor() : nullptr;
        if (!MONITOR)
            continue;
        const auto BOX = CANVAS->canvasDrawnGlobalBox(window, true);
        if (BOX.empty())
            continue;
        area            = std::max(area, BOX.width * BOX.height);
        const auto PART = BOX.intersection(MONITOR->logicalBox());
        visible += PART.width * PART.height;
    }
    return area > 0.0 && visible >= area * share;
}

CBox CCanvas::canvasDrawnGlobalBox(const PHLWINDOW& window, bool atGoal) const {
    const auto MONITOR = pMonitor.lock();
    if (!MONITOR || closing)
        return {};
    const auto BOX = canvasDesktopWindowBox(window, atGoal);
    if (BOX.empty())
        return {};
    const double SCALE = std::max(0.01, sc<double>(MONITOR->m_scale));
    return CBox{MONITOR->m_position + BOX.pos() / SCALE, BOX.size() / SCALE};
}

PHLWINDOW CCanvas::canvasDesktopWindowAtPoint(const Vector2D& point, CBox* renderedBox, Vector2D* surfaceLocal) const {

    const auto MONITOR = pMonitor.lock();
    if (!MONITOR)
        return {};

    const float FACTOR  = std::max(0.01F, scale->value() * MONITOR->m_scale);
    const auto& WINDOWS = Desktop::windowState()->windows();

    // X11 menus and tooltips first: they are on top, at their screen spot.
    for (auto it = WINDOWS.rbegin(); it != WINDOWS.rend(); ++it) {
        const auto& WINDOW = *it;
        if (!canvasScreenFixedWindow(WINDOW))
            continue;
        const auto BOX = canvasDesktopWindowBox(WINDOW);
        if (!BOX.containsPoint(point))
            continue;
        if (renderedBox)
            *renderedBox = BOX;
        if (surfaceLocal)
            *surfaceLocal = (point - BOX.pos()) * (1.F / std::max(0.01F, sc<float>(MONITOR->m_scale)));
        return WINDOW;
    }

    // Popups first: menus hang outside their window, drawn above everything,
    // and must get the pointer there too. Hyprland's hit tester then picks
    // the popup surface from the window-relative point.
    for (auto it = WINDOWS.rbegin(); it != WINDOWS.rend(); ++it) {
        const auto WINDOW = getOverviewWindowToShow(*it);
        if (!shouldShowOverviewWindow(WINDOW) || windowIsPinned(WINDOW) || WINDOW->backend().isX11() || !WINDOW->popupHead())
            continue;
        const auto BOX = canvasDesktopWindowBox(WINDOW);
        if (BOX.empty())
            continue;
        const Vector2D LOCAL = (point - BOX.pos()) * (1.F / FACTOR);
        if (!WINDOW->popupHead()->at(WINDOW->geometricBox(Desktop::View::IGeometric::GEOMETRIC_CURRENT).pos() + LOCAL))
            continue;
        if (renderedBox)
            *renderedBox = BOX;
        if (surfaceLocal)
            *surfaceLocal = LOCAL;
        return WINDOW;
    }

    std::unordered_set<const void*> visited;
    for (auto it = WINDOWS.rbegin(); it != WINDOWS.rend(); ++it) {
        const auto WINDOW = getOverviewWindowToShow(*it);
        if (!shouldShowOverviewWindow(WINDOW) || windowIsPinned(WINDOW) || !visited.emplace(WINDOW.get()).second)
            continue;

        const auto BOX = canvasDesktopWindowBox(WINDOW);
        if (!BOX.containsPoint(point))
            continue;

        if (renderedBox)
            *renderedBox = BOX;
        if (surfaceLocal)
            *surfaceLocal = (point - BOX.pos()) * (1.F / FACTOR);
        return WINDOW;
    }

    return {};
}

// All edges on the grid. With a target its size too, unless the app can't have
// that size; grow makes it no smaller than it was.
CBox CCanvas::snapCanvasWindowBox(const CBox& box, PHLMONITOR monitor, const SP<Layout::ITarget>& target, bool grow) const {
    if (!Hyprhome::Config::getCanvasSnapEnabled() || !monitor)
        return box;

    const float SNAP   = sc<float>(Hyprhome::Config::getCanvasSnapSize());
    auto        result = box;
    // The infinite canvas has one world lattice. Anchoring at an output's
    // origin would shift the snap points whenever monitor positions are not an
    // exact multiple of the grid interval.
    result.x = std::round(result.x / SNAP) * SNAP;
    result.y = std::round(result.y / SNAP) * SNAP;
    if (!target)
        return result;

    const auto MIN = target->minSize(), MAX = target->maxSize();
    const auto snap = [SNAP, grow](double size, double min, double max) {
        if (max > 0 && max - min < 1)
            return size;
        double cells = std::max(1.0, grow ? std::ceil(size / SNAP - 0.01) : std::round(size / SNAP));
        if (cells * SNAP < min)
            cells = std::ceil(min / SNAP);
        if (max > 0 && cells * SNAP > max)
            cells = std::floor(max / SNAP);
        return cells >= 1 && cells * SNAP >= min ? cells * SNAP : size;
    };
    result.width  = snap(result.width, MIN ? MIN->x : 0, MAX ? MAX->x : 0);
    result.height = snap(result.height, MIN ? MIN->y : 0, MAX ? MAX->y : 0);
    return result;
}

Vector2D CCanvas::overviewPointToGlobal(const Vector2D& pointLocal) const {
    const auto MONITOR = pMonitor.lock();
    if (!MONITOR)
        return pointLocal;

    const auto SAFE_SCALE              = std::max(scale->value(), 0.01F);
    const auto SAFE_MON_SCALE          = std::max(MONITOR->m_scale, 0.01F);
    const auto VIEWPORT_CENTER         = CBox{{}, MONITOR->m_size * MONITOR->m_scale}.middle();
    const auto VIEWPORT_CENTER_LOGICAL = CBox{{}, MONITOR->m_size}.middle();

    return ((pointLocal + viewOffset->value() * scale->value() * SAFE_MON_SCALE - VIEWPORT_CENTER) * (1.F / (SAFE_SCALE * SAFE_MON_SCALE))) + VIEWPORT_CENTER_LOGICAL +
        MONITOR->m_position;
}
