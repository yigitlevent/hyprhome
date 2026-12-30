#include "canvas/Internal.hpp"

// Where each screen looks on the canvas: panning, zooming and following a window.

float CScrollOverview::canvasZoom() const {
    return scale->value();
}

bool CScrollOverview::canvasAtRestZoom() const {
    return std::abs(scale->value() - 1.F) < 0.001F;
}

void CScrollOverview::zoomCanvasAt(const Vector2D& point, float requestedZoom, bool animate) {
    const auto MONITOR = pMonitor.lock();
    if (!MONITOR)
        return;

    const float OLDZOOM      = std::max(scale->value(), 0.01F);
    const float NEWZOOM      = std::clamp(requestedZoom, ScrollOverview::Config::getCanvasMinZoom(), ScrollOverview::Config::getCanvasMaxZoom());
    const float MONITORSCALE = std::max(MONITOR->m_scale, 0.01F);
    const auto  CENTERPX     = CBox{{}, MONITOR->m_size * MONITORSCALE}.middle();
    const auto  WORLDLOCAL   = ((point + viewOffset->value() * OLDZOOM * MONITORSCALE - CENTERPX) * (1.F / (OLDZOOM * MONITORSCALE))) + CBox{{}, MONITOR->m_size}.middle();
    const auto  NEWOFFSET    = WORLDLOCAL - CBox{{}, MONITOR->m_size}.middle() - (point - CENTERPX) * (1.F / (NEWZOOM * MONITORSCALE));

    if (animate) {
        *viewOffset = NEWOFFSET;
        *scale      = NEWZOOM;
    } else {
        viewOffset->setValueAndWarp(NEWOFFSET);
        *viewOffset = NEWOFFSET;
        scale->setValueAndWarp(NEWZOOM);
        *scale = NEWZOOM;
    }

    markBlurDirty();
    damage();
}

bool CScrollOverview::followCanvasWindow(PHLWINDOW window, bool syncFocus, bool animate) {
    if (animate)
        syncAnimationConfig();
    window = getOverviewWindowToShow(window);
    if (auto* other = otherCanvasOf(window))
        return other->followCanvasWindow(window, syncFocus, animate);
    const auto MONITOR = pMonitor.lock();
    if (!MONITOR || !shouldShowOverviewWindow(window) || closing)
        return false;

    markCanvasCameraActive(MONITOR);
    // The window you go to is the one you see: in front of the others.
    if (syncFocus)
        (void)Config::Actions::alterZOrder("top", window);

    selectOverviewWindow(window, syncFocus);
    if (syncFocus && Desktop::focusState()->monitor() != MONITOR)
        Desktop::focusState()->rawMonitorFocus(MONITOR);

    const auto CAMERAOFFSET = canvasCameraOffsetFor(window, scale->goal(), true);
    if (animate)
        *viewOffset = CAMERAOFFSET;
    else {
        viewOffset->setValueAndWarp(CAMERAOFFSET);
        *viewOffset = CAMERAOFFSET;
    }

    if (Desktop::focusState()->window() == window)
        ensureCanvasKeyboardFocus(window);
    markBlurDirty();
    damage();
    return true;
}

bool CScrollOverview::setCanvasViewport(int x, int y) {
    canvasPlacementFailure.clear();
    if (!pMonitor) {
        canvasPlacementFailure = "continuous grid canvas is not active";
        return false;
    }

    viewOffset->setValueAndWarp(Vector2D{sc<float>(x), sc<float>(y)});
    *viewOffset = Vector2D{sc<float>(x), sc<float>(y)};
    markBlurDirty();
    damage();
    return true;
}

void CScrollOverview::updateScrollingPan() {
    const auto MONITOR = pMonitor.lock();
    if (!MONITOR)
        return;

    const auto DELTALOCAL = lastMousePosLocal - scrollingPanLastMouseLocal;
    const auto SAFEFACTOR = std::max(scale->value(), 0.01F) * std::max(MONITOR->m_scale, 0.01F);
    viewOffset->setValueAndWarp(viewOffset->value() - DELTALOCAL * (ScrollOverview::Config::getPanSensitivity() / SAFEFACTOR));
    scrollingPanLastMouseLocal = lastMousePosLocal;
    markBlurDirty();
    damage();
}

void CScrollOverview::beginScrollingPan() {
    scrollingPanPointerDown    = true;
    scrollingPanLastMouseLocal = lastMousePosLocal;
}

void CScrollOverview::endScrollingPan() {
    scrollingPanPointerDown    = false;
    scrollingPanLastMouseLocal = Vector2D{};
}

Vector2D CScrollOverview::restingCameraOffset() const {
    return viewOffset ? viewOffset->goal() : Vector2D{};
}

void CScrollOverview::warpCameraOffset(const Vector2D& offset) {
    if (viewOffset) {
        viewOffset->setValueAndWarp(offset);
        *viewOffset = offset;
    }
}

CBox CScrollOverview::currentCanvasViewportWorld() const {
    const auto MONITOR = pMonitor.lock();
    if (!MONITOR)
        return {};

    const float ZOOM   = std::max(scale->value(), 0.01F);
    const auto  CENTER = MONITOR->m_size / 2.F;
    return CBox{MONITOR->m_position + viewOffset->value() + CENTER - CENTER * (1.F / ZOOM), MONITOR->m_size * (1.F / ZOOM)};
}

Vector2D CScrollOverview::canvasCameraOffsetFor(const PHLWINDOW& window, float zoom, bool navigating) const {
    const auto MONITOR = pMonitor.lock();
    if (!MONITOR || !window)
        return viewOffset->goal();

    const auto BOX    = window->geometricBox(Desktop::View::IGeometric::GEOMETRIC_CURRENT);
    auto       target = BOX.middle();
    if (navigating) {
        // Keep the selection clear of the search palette above it.
        if (showsNavigatorHud())
            target.y -= (SpatialOverview::Hud::selectionFocusY(MONITOR->m_size) - MONITOR->m_size.y * 0.5) / std::max(zoom, 0.01F);
    } else {
        // At 100% an oversized window keeps its top-left corner on screen,
        // where title bars, tabs and menus live.
        if (BOX.width > MONITOR->m_size.x)
            target.x = BOX.x + MONITOR->m_size.x * 0.5;
        if (BOX.height > MONITOR->m_size.y)
            target.y = BOX.y + MONITOR->m_size.y * 0.5;
    }
    return target - MONITOR->m_position - MONITOR->m_size * 0.5F;
}

void CScrollOverview::fitAllWindows() {
    const auto MONITOR = pMonitor.lock();
    if (!MONITOR || closing)
        return;

    // With a search running, "everything" means everything that matches.
    std::optional<CBox>             bounds;
    std::unordered_set<const void*> visited;
    for (const auto& windowRef : Desktop::windowState()->windows()) {
        const auto WINDOW = getOverviewWindowToShow(windowRef);
        if (!shouldShowOverviewWindow(WINDOW) || windowIsPinned(WINDOW) || !visited.emplace(WINDOW.get()).second || !SpatialOverview::Navigator::isMatch(WINDOW))
            continue;
        const auto BOX = WINDOW->geometricBox(Desktop::View::IGeometric::GEOMETRIC_CURRENT);
        if (!bounds)
            bounds = BOX;
        else {
            const double LEFT   = std::min(bounds->x, BOX.x);
            const double TOP    = std::min(bounds->y, BOX.y);
            const double RIGHT  = std::max(bounds->x + bounds->width, BOX.x + BOX.width);
            const double BOTTOM = std::max(bounds->y + bounds->height, BOX.y + BOX.height);
            bounds              = CBox{LEFT, TOP, RIGHT - LEFT, BOTTOM - TOP};
        }
    }
    if (!bounds || bounds->empty())
        return;

    const bool  HUD     = showsNavigatorHud();
    const float USABLEH = MONITOR->m_size.y * (HUD ? 0.74F : 0.9F);
    const float ZOOM    = std::clamp(std::min(sc<float>(MONITOR->m_size.x * 0.9F / bounds->width), sc<float>(USABLEH / bounds->height)), ScrollOverview::Config::getCanvasMinZoom(),
                                     std::min(0.9F, ScrollOverview::Config::getCanvasMaxZoom()));
    auto        target  = bounds->middle();
    if (HUD)
        target.y -= (SpatialOverview::Hud::selectionFocusY(MONITOR->m_size) - MONITOR->m_size.y * 0.5) / ZOOM;
    *viewOffset = target - MONITOR->m_position - MONITOR->m_size * 0.5F;
    *scale      = ZOOM;
    markBlurDirty();
    damage();
}

void CScrollOverview::panCamera(const Vector2D& direction) {
    const auto MONITOR = pMonitor.lock();
    if (!MONITOR)
        return;
    const float ZOOM = std::max(scale->goal(), 0.01F);
    *viewOffset      = viewOffset->goal() + Vector2D{direction.x * MONITOR->m_size.x, direction.y * MONITOR->m_size.y} * (0.22F / ZOOM);
    markCanvasCameraActive(MONITOR);
    markBlurDirty();
    damage();
}

void CScrollOverview::zoomCameraBy(float factor) {
    const auto MONITOR = pMonitor.lock();
    if (!MONITOR)
        return;
    const float ZOOM = std::clamp(scale->goal() * factor, ScrollOverview::Config::getCanvasMinZoom(), ScrollOverview::Config::getCanvasMaxZoom());
    *scale           = ZOOM;
    markBlurDirty();
    damage();
}
