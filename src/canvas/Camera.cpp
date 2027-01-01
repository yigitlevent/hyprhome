#include "canvas/Internal.hpp"

// Where each screen looks on the canvas: panning, zooming and following a window.

float CCanvas::canvasZoom() const {
    return scale->value();
}

bool CCanvas::canvasAtRestZoom() const {
    return std::abs(scale->value() - 1.F) < 0.001F;
}

void CCanvas::zoomCanvasAt(const Vector2D& point, float requestedZoom, bool animate) {
    const auto MONITOR = pMonitor.lock();
    if (!MONITOR)
        return;

    const float OLDZOOM      = std::max(scale->value(), 0.01F);
    const float NEWZOOM      = std::clamp(requestedZoom, Hyprhome::Config::getCanvasMinZoom(), Hyprhome::Config::getCanvasMaxZoom());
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

bool CCanvas::followCanvasWindow(PHLWINDOW window, bool syncFocus, bool animate) {
    if (animate)
        syncAnimationConfig();
    window = getOverviewWindowToShow(window);
    if (auto* other = otherCanvasOf(window))
        return other->followCanvasWindow(window, syncFocus, animate);
    const auto MONITOR = pMonitor.lock();
    if (!MONITOR || !shouldShowOverviewWindow(window) || closing)
        return false;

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

bool CCanvas::setCanvasViewport(int x, int y) {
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

void CCanvas::updateScrollingPan() {
    const auto MONITOR = pMonitor.lock();
    if (!MONITOR)
        return;

    const auto DELTALOCAL = lastMousePosLocal - scrollingPanLastMouseLocal;
    const auto SAFEFACTOR = std::max(scale->value(), 0.01F) * std::max(MONITOR->m_scale, 0.01F);
    viewOffset->setValueAndWarp(viewOffset->value() - DELTALOCAL * (Hyprhome::Config::getPanSensitivity() / SAFEFACTOR));
    scrollingPanLastMouseLocal = lastMousePosLocal;
    markBlurDirty();
    damage();
}

void CCanvas::beginScrollingPan() {
    scrollingPanPointerDown    = true;
    scrollingPanLastMouseLocal = lastMousePosLocal;
}

void CCanvas::endScrollingPan() {
    scrollingPanPointerDown    = false;
    scrollingPanLastMouseLocal = Vector2D{};
    updateNavigatorHover();
}

// Where the camera is heading, or will return to after a search.
Vector2D CCanvas::restingCameraOffset() const {
    return returnCamera ? returnCamera->offset : viewOffset ? viewOffset->goal() : Vector2D{};
}

float CCanvas::restingZoom() const {
    return returnCamera ? returnCamera->zoom : scale ? scale->goal() : 1.F;
}

void CCanvas::warpCameraOffset(const Vector2D& offset) {
    if (viewOffset) {
        viewOffset->setValueAndWarp(offset);
        *viewOffset = offset;
    }
}

CBox CCanvas::currentCanvasViewportWorld() const {
    const auto MONITOR = pMonitor.lock();
    if (!MONITOR)
        return {};

    const float ZOOM   = std::max(scale->value(), 0.01F);
    const auto  CENTER = MONITOR->m_size / 2.F;
    return CBox{MONITOR->m_position + viewOffset->value() + CENTER - CENTER * (1.F / ZOOM), MONITOR->m_size * (1.F / ZOOM)};
}

Vector2D CCanvas::canvasCameraOffsetFor(const PHLWINDOW& window, float zoom, bool navigating) const {
    const auto MONITOR = pMonitor.lock();
    if (!MONITOR || !window)
        return viewOffset->goal();

    const auto BOX    = window->geometricBox(Desktop::View::IGeometric::GEOMETRIC_CURRENT);
    auto       target = BOX.middle();
    if (navigating) {
        // Keep the selection clear of the search palette above it.
        if (showsNavigatorHud())
            target.y -= (Hyprhome::Hud::selectionFocusY(MONITOR->m_size) - MONITOR->m_size.y * 0.5) / std::max(zoom, 0.01F);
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

void CCanvas::fitAllWindows() {
    const auto MONITOR = pMonitor.lock();
    if (!MONITOR || closing)
        return;

    // With a search running, "everything" means everything that matches.
    std::optional<CBox>             bounds;
    std::unordered_set<const void*> visited;
    for (const auto& windowRef : Desktop::windowState()->windows()) {
        const auto WINDOW = getOverviewWindowToShow(windowRef);
        if (!shouldShowOverviewWindow(WINDOW) || windowIsPinned(WINDOW) || !visited.emplace(WINDOW.get()).second || !Hyprhome::Navigator::isMatch(WINDOW))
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
    const float ZOOM    = std::clamp(std::min(sc<float>(MONITOR->m_size.x * 0.9F / bounds->width), sc<float>(USABLEH / bounds->height)), Hyprhome::Config::getCanvasMinZoom(),
                                     std::min(0.9F, Hyprhome::Config::getCanvasMaxZoom()));
    auto        target  = bounds->middle();
    if (HUD)
        target.y -= (Hyprhome::Hud::selectionFocusY(MONITOR->m_size) - MONITOR->m_size.y * 0.5) / ZOOM;
    *viewOffset = target - MONITOR->m_position - MONITOR->m_size * 0.5F;
    *scale      = ZOOM;
    markBlurDirty();
    damage();
}

void CCanvas::panCamera(const Vector2D& direction) {
    const auto MONITOR = pMonitor.lock();
    if (!MONITOR)
        return;
    const float ZOOM = std::max(scale->goal(), 0.01F);
    *viewOffset      = viewOffset->goal() + Vector2D{direction.x * MONITOR->m_size.x, direction.y * MONITOR->m_size.y} * (0.22F / ZOOM);
    markBlurDirty();
    damage();
}

void CCanvas::zoomCameraBy(float factor) {
    const auto MONITOR = pMonitor.lock();
    if (!MONITOR)
        return;
    const float ZOOM = std::clamp(scale->goal() * factor, Hyprhome::Config::getCanvasMinZoom(), Hyprhome::Config::getCanvasMaxZoom());
    *scale           = ZOOM;
    markBlurDirty();
    damage();
}
