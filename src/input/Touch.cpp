#include "canvas/Internal.hpp"

// Touchscreens and trackpad pinches.

// Touchscreen: a finger that lands on empty canvas (no window, bar or
// minimap under it) pans the camera until it lifts. Anything else keeps
// the behaviour touches had before.
void CScrollOverview::onTouchDown(const ITouch::SDownEvent& e, Event::SCallbackInfo& info) {
    if (sessionLocked() || closing)
        return;

    const auto MONITOR = pMonitor.lock();
    if (MONITOR) {
        // Hyprland maps a touch to the screen its device is bound to, else the focused one.
        PHLMONITOR touchMonitor;
        if (e.device && !e.device->m_boundOutput.empty()) {
            for (const auto& monitor : State::monitorState()->monitors()) {
                if (monitor && monitor->m_name == e.device->m_boundOutput)
                    touchMonitor = monitor;
            }
        }
        if (!touchMonitor)
            touchMonitor = Desktop::focusState()->monitor();

        if (touchMonitor == MONITOR) {
            // More fingers while one is panning do nothing.
            if (touchPanId >= 0) {
                touchSwallowed.insert(e.touchID);
                info.cancelled = true;
                return;
            }

            const auto GLOBAL   = MONITOR->m_position + e.pos * MONITOR->m_size;
            const auto RAWLOCAL = e.pos * MONITOR->m_size * MONITOR->m_scale;
            bool       onChrome = isPointOnTopLayer(MONITOR, GLOBAL);
            if (!onChrome && ScrollOverview::Config::getCanvasMinimapEnabled() && overviewProgress() > 0.001F) {
                const float MSCALE = std::max(MONITOR->m_scale, 0.01F);
                const float WIDTH  = ScrollOverview::Config::getCanvasMinimapWidth() * MSCALE;
                const float HEIGHT = ScrollOverview::Config::getCanvasMinimapHeight() * MSCALE;
                const float MARGIN = ScrollOverview::Config::getCanvasMinimapMargin() * MSCALE;
                const auto  FULL   = MONITOR->m_size * MSCALE;
                const auto  BUTTON = canvasArrangeButtonBox();
                onChrome = CBox{FULL.x - MARGIN - WIDTH, FULL.y - MARGIN - HEIGHT, WIDTH, HEIGHT}.containsPoint(RAWLOCAL) || (!BUTTON.empty() && BUTTON.containsPoint(RAWLOCAL));
            }

            const bool BUSY = dragPendingPrimary || resizePointerDown || scrollingPanPointerDown || dragActiveWindow || resizeActiveWindow;
            if (!onChrome && !BUSY) {
                const auto LOCAL  = getOverviewPointLocal(MONITOR, GLOBAL);
                const auto WINDOW = windowAtOverviewPoint(LOCAL);
                // Zoomed out, a finger on a window is a tap until it moves:
                // lifting it goes to that window as a click does, dragging pans.
                if (!WINDOW || navigatorOwnsPointer()) {
                    touchPanId         = e.touchID;
                    touchPanLastLocal  = LOCAL;
                    touchTapStartLocal = LOCAL;
                    touchTapWindow     = WINDOW;
                    markCanvasCameraActive(MONITOR);
                    info.cancelled = true;
                    return;
                }
            }
        }
    }

    onTouchSelect(info);
}

void CScrollOverview::onTouchSelect(Event::SCallbackInfo& info) {
    if (sessionLocked())
        return;
    if (closing || scrollOverviewAt(g_pInputManager->getMouseCoordsInternal()).get() != this)
        return;

    if (isPointerOnTopLayer(pMonitor.lock()))
        return;

    info.cancelled = true;

    selectWindowAtOverviewCursor(true);

    closeAll();
}

void CScrollOverview::onTouchMove(const ITouch::SMotionEvent& e, Event::SCallbackInfo& info) {
    if (sessionLocked())
        return;

    // A finger dragging the empty canvas moves the camera 1:1 under it.
    if (touchPanId >= 0 || touchSwallowed.contains(e.touchID)) {
        info.cancelled     = true;
        const auto MONITOR = pMonitor.lock();
        if (e.touchID != touchPanId || !MONITOR || closing)
            return;

        const auto LOCAL = getOverviewPointLocal(MONITOR, MONITOR->m_position + e.pos * MONITOR->m_size);
        if (touchTapWindow) {
            const float THRESHOLD = std::max(10.F, sc<float>(ScrollOverview::Config::getDragThreshold())) * std::max(MONITOR->m_scale, 1.F);
            if (touchTapStartLocal.distanceSq(LOCAL) <= THRESHOLD * THRESHOLD)
                return;
            // Moved too far to be a tap: pan from here, without a jump.
            touchTapWindow.reset();
            touchPanLastLocal = LOCAL;
        }
        const auto SAFEFACTOR = std::max(scale->value(), 0.01F) * std::max(MONITOR->m_scale, 0.01F);
        viewOffset->setValueAndWarp(viewOffset->value() - (LOCAL - touchPanLastLocal) * (1.F / SAFEFACTOR));
        touchPanLastLocal = LOCAL;
        markCanvasCameraActive(MONITOR);
        markBlurDirty();
        damage();
        requestInputFrame();
        return;
    }

    if (closing || scrollOverviewAt(g_pInputManager->getMouseCoordsInternal()).get() != this)
        return;

    markCanvasCameraActive(pMonitor.lock());
    info.cancelled    = true;
    lastMousePosLocal = getOverviewMousePosLocal(pMonitor.lock());
    requestInputFrame();
}

void CScrollOverview::onTouchEnd(int32_t finger, bool lifted, Event::SCallbackInfo& info) {
    if (finger == touchPanId) {
        const auto TAPPED = touchTapWindow.lock();
        endTouchPan();
        info.cancelled = true;
        if (lifted && validMapped(TAPPED) && !closing && !sessionLocked() && navigatorOwnsPointer()) {
            // The camera goes to the window first, so leaving fullscreen
            // later shows the canvas right where that window sits.
            landOnWindow(TAPPED);
            requestTouchFullscreen(TAPPED);
        }
    } else if (touchSwallowed.erase(finger) > 0)
        info.cancelled = true;
}

// The finger lifted (or the canvas is going away): settle like a mouse pan.
// Fingers that were ignored meanwhile stay ignored until they lift too.
void CScrollOverview::endTouchPan() {
    if (touchPanId < 0)
        return;

    touchPanId        = -1;
    touchPanLastLocal = Vector2D{};
    touchTapWindow.reset();
}

void CScrollOverview::onPinchBegin(Event::SCallbackInfo& info) {
    if (sessionLocked())
        return;
    if (closing || scrollOverviewAt(g_pInputManager->getMouseCoordsInternal()).get() != this)
        return;

    canvasPinching       = true;
    canvasPinchStartZoom = scale->value();
    info.cancelled       = true;
}

void CScrollOverview::onPinchUpdate(const IPointer::SPinchUpdateEvent& event, Event::SCallbackInfo& info) {
    if (closing || !canvasPinching || scrollOverviewAt(g_pInputManager->getMouseCoordsInternal()).get() != this)
        return;

    info.cancelled = true;
    zoomCanvasAt(getOverviewMousePosLocal(pMonitor.lock()), canvasPinchStartZoom * sc<float>(event.scale));
}

void CScrollOverview::onPinchEnd(Event::SCallbackInfo& info) {
    if (!canvasPinching)
        return;

    canvasPinching = false;
    info.cancelled = true;
}
