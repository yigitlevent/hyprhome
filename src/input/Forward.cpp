#include "canvas/Internal.hpp"

// Passes the pointer on to the app under it, as if the window were really there.

std::unordered_set<uint32_t> g_topLayerPointerButtons;
std::string                  g_canvasCursorShape; // the cursor override the canvases set; empty: none

void releaseTopLayerPointerButtons(uint32_t timeMs) {
    if (g_topLayerPointerButtons.empty())
        return;

    for (const auto button : g_topLayerPointerButtons)
        g_pSeatManager->sendPointerButton(timeMs, button, WL_POINTER_BUTTON_STATE_RELEASED);

    g_topLayerPointerButtons.clear();
    g_pSeatManager->sendPointerFrame();
}

bool isPointOnTopLayer(PHLMONITOR monitor, const Vector2D& MOUSECOORDS) {
    if (!monitor)
        return false;

    Vector2D surfaceCoords;
    PHLLS    layerSurface;

    const auto isAnimatedChrome = [&monitor](const PHLLS& surface) {
        const auto overview = canvasForMonitor(monitor);
        const auto spatial  = overview ? dynamic_cast<CCanvas*>(overview.get()) : nullptr;
        if (!surface || !spatial || !Hyprhome::Config::getChromeAnimationEnabled() || spatial->overviewProgress() <= 0.001F)
            return false;

        const auto TOPNS    = Hyprhome::Config::getChromeTopNamespace();
        const auto BOTTOMNS = Hyprhome::Config::getChromeBottomNamespace();
        return (!TOPNS.empty() && surface->m_namespace == TOPNS) || (!BOTTOMNS.empty() && surface->m_namespace == BOTTOMNS);
    };

    if (Desktop::viewState()->hitTest().layerSurfaceAt(MOUSECOORDS, &monitor->m_layerSurfaceLayers[ZWLR_LAYER_SHELL_V1_LAYER_OVERLAY], &surfaceCoords, &layerSurface) &&
        !isAnimatedChrome(layerSurface))
        return true;

    layerSurface.reset();
    return Desktop::viewState()->hitTest().layerSurfaceAt(MOUSECOORDS, &monitor->m_layerSurfaceLayers[ZWLR_LAYER_SHELL_V1_LAYER_TOP], &surfaceCoords, &layerSurface) &&
        !isAnimatedChrome(layerSurface);
}

bool isPointerOnTopLayer(PHLMONITOR monitor) {
    return isPointOnTopLayer(monitor, g_pInputManager->getMouseCoordsInternal());
}

// Whether the app under the pointer has hidden its cursor: none at all, or
// Wine's way of hiding it, an empty 1x1 image.
bool canvasCursorHidden() {
    const auto& CURSOR = g_pInputManager->m_cursorSurfaceInfo;
    if (CURSOR.hidden)
        return true;
    const auto SURFACE = CURSOR.wlSurface ? CURSOR.wlSurface->resource() : nullptr;
    return SURFACE && SURFACE->m_current.size.x <= 1.0 && SURFACE->m_current.size.y <= 1.0;
}

// While the session is locked every key and pointer event belongs to the
// lock screen; the canvas must neither read nor redirect them.
bool sessionLocked() {
    return g_pSessionLockManager && g_pSessionLockManager->isSessionLocked();
}

void CCanvas::forwardCanvasPointerMotion(uint32_t timeMs) {
    if (!Hyprhome::Config::getCanvasDirectInput() || spacePanHeld || scrollingPanPointerDown || dragActiveWindow || resizeActiveWindow)
        return;

    if (const auto CAPTOR = canvasCaptor()) {
        canvasForwardedPointerWindow  = CAPTOR;
        canvasForwardedPointerSurface = g_pSeatManager->m_state.pointerFocus;
        return;
    }

    CBox       BOX;
    Vector2D   WINDOWLOCAL;
    Vector2D   SURFACELOCAL;
    const auto PREVIOUSWINDOW = canvasForwardedPointerWindow.lock();
    auto       WINDOW         = PREVIOUSWINDOW;
    auto       SURFACE        = canvasForwardedPointerSurface.lock();
    if (canvasForwardedPointerButtons.empty())
        WINDOW = canvasDesktopWindowAtPoint(lastMousePosLocal, &BOX, &WINDOWLOCAL);
    else if (WINDOW) {
        BOX                 = canvasDesktopWindowBox(WINDOW);
        const auto  MONITOR = pMonitor.lock();
        const float FACTOR  = MONITOR ? std::max(0.01F, (canvasScreenFixedWindow(WINDOW) ? 1.F : scale->value()) * MONITOR->m_scale) : 1.F;
        WINDOWLOCAL         = (lastMousePosLocal - BOX.pos()) * (1.F / FACTOR);
    }

    // The X server has to agree about where this window is on the monitor
    // the pointer is using it on.
    if (WINDOW && WINDOW->backend().isX11())
        canvasClaimX11Window(WINDOW);

    if (WINDOW && WINDOW->wlSurface() && WINDOW->wlSurface()->resource()) {
        const auto WORLDPOINT = WINDOW->geometricBox(Desktop::View::IGeometric::GEOMETRIC_CURRENT).pos() + WINDOWLOCAL;
        // windowSurfaceAt is Wayland-only and aborts for XWayland windows.
        // X11 clients expose one surface; convert the canvas-local position to
        // its native coordinates, including Hyprland's force-zero scaling.
        if (WINDOW->backend().isX11()) {
            SURFACE      = WINDOW->wlSurface()->resource();
            SURFACELOCAL = WINDOW->backend().surfaceLocalToBuffer(WINDOWLOCAL);
        } else if (canvasForwardedPointerButtons.empty())
            SURFACE = Desktop::viewState()->hitTest().windowSurfaceAt(WORLDPOINT, WINDOW, SURFACELOCAL);
        else if (SURFACE)
            SURFACELOCAL = Desktop::viewState()->hitTest().surfaceLocalAt(WORLDPOINT, WINDOW, SURFACE);

        // Keep a top-level fallback for clients with an unusual or temporarily
        // empty input region, but prefer the exact popup/subsurface returned by
        // Hyprland's normal window hit tester. Chromium's web content commonly
        // lives on one of those child surfaces rather than on the xdg_toplevel.
        if (!SURFACE) {
            SURFACE      = WINDOW->wlSurface()->resource();
            SURFACELOCAL = Desktop::viewState()->hitTest().surfaceLocalAt(WORLDPOINT, WINDOW, SURFACE);
        }
    }

    if (hoverFocusSettling) {
        if (!hoverFocusSettleSeen) {
            hoverFocusSettleSeen   = true;
            hoverFocusSettleWindow = WINDOW;
        } else if (WINDOW != hoverFocusSettleWindow.lock())
            hoverFocusSettling = false;
    }

    if (!WINDOW || !SURFACE) {
        if (canvasForwardedPointerButtons.empty()) {
            canvasForwardedPointerWindow.reset();
            canvasForwardedPointerSurface.reset();
            g_pSeatManager->setPointerFocus(nullptr, {});
        }
        return;
    }

    canvasForwardedPointerWindow  = WINDOW;
    canvasForwardedPointerSurface = SURFACE;
    g_pSeatManager->setPointerFocus(SURFACE, SURFACELOCAL);
    g_pSeatManager->sendPointerMotion(timeMs ? timeMs : Time::millis(Time::steadyNow()), SURFACELOCAL);
    g_pSeatManager->sendPointerFrame();

    if (Hyprhome::Config::getCanvasHoverFocus() && !(Hyprhome::Navigator::isOpen()) && !hoverFocusSettling && canvasForwardedPointerButtons.empty() && WINDOW != PREVIOUSWINDOW &&
        !isX11Menu(WINDOW)) {
        selectOverviewWindow(WINDOW, true);
    }
}

bool CCanvas::forwardCanvasPointerButton(const IPointer::SButtonEvent& event) {
    if (!Hyprhome::Config::getCanvasDirectInput())
        return false;

    if (event.state == WL_POINTER_BUTTON_STATE_PRESSED)
        forwardCanvasPointerMotion(event.timeMs);

    const auto WINDOW = canvasForwardedPointerWindow.lock();
    if (!WINDOW || !WINDOW->wlSurface() || !WINDOW->wlSurface()->resource())
        return false;

    if (event.state == WL_POINTER_BUTTON_STATE_PRESSED) {
        canvasForwardedPointerButtons.emplace(event.button);
        // Focusing raises the app's window over its menu, which then never sees
        // the click.
        if (!isX11Menu(WINDOW)) {
            selectOverviewWindow(WINDOW, true);
            ensureCanvasKeyboardFocus(WINDOW);
        }
    } else
        canvasForwardedPointerButtons.erase(event.button);

    g_pSeatManager->sendPointerButton(event.timeMs, event.button, event.state);
    g_pSeatManager->sendPointerFrame();
    return true;
}

bool CCanvas::forwardCanvasPointerAxis(const IPointer::SAxisEvent& event) {
    if (!Hyprhome::Config::getCanvasDirectInput())
        return false;

    forwardCanvasPointerMotion(event.timeMs);
    if (!canvasForwardedPointerWindow || !canvasForwardedPointerSurface)
        return false;

    // Libinput already reports the wheel in v120 units (120 = one notch).
    // Passing that number through as a discrete step, then multiplying it by
    // 120 again for the v120 axis, makes every notch scroll about 120 lines.
    const bool wheel = event.source == WL_POINTER_AXIS_SOURCE_WHEEL || event.source == WL_POINTER_AXIS_SOURCE_WHEEL_TILT;
    if (!wheel) {
        g_pSeatManager->sendPointerAxis(event.timeMs, event.axis, event.delta, event.deltaDiscrete, 0, event.source, event.relativeDirection);
        g_pSeatManager->sendPointerFrame();
        return true;
    }

    const double  factor           = std::max(0.0, sc<double>(Hyprhome::Config::getMouseScrollFactor()));
    const double  scaledV120       = sc<double>(event.deltaDiscrete) * factor;
    const int32_t value120         = sc<int32_t>(scaledV120 >= 0.0 ? scaledV120 + 0.5 : scaledV120 - 0.5);
    const bool    directionChanged = value120 != 0 && canvasWheelValue120Accum != 0 && ((value120 > 0) != (canvasWheelValue120Accum > 0));
    if (event.axis != canvasWheelAccumAxis || directionChanged || event.timeMs - canvasWheelAccumTimeMs > 500)
        canvasWheelValue120Accum = 0;

    canvasWheelAccumAxis   = event.axis;
    canvasWheelAccumTimeMs = event.timeMs;
    canvasWheelValue120Accum += value120;

    const int32_t discreteSteps = canvasWheelValue120Accum / 120;
    canvasWheelValue120Accum -= discreteSteps * 120;

    g_pSeatManager->sendPointerAxis(event.timeMs, event.axis, event.delta * factor, discreteSteps, value120, event.source, event.relativeDirection);
    g_pSeatManager->sendPointerFrame();
    return true;
}

void CCanvas::requestInputFrame() {
    if (closing)
        return;

    const auto MONITOR = pMonitor.lock();
    if (!MONITOR)
        return;

    inputFramePending = true;
    MONITOR->scheduleFrame(Aquamarine::IOutput::AQ_SCHEDULE_CURSOR_MOVE);
}

// With navigator.pointer off, what is under the pointer decides: scrolling over
// a window is for its app, over empty canvas it zooms or pans. One continuous
// scroll keeps its meaning, even if a window slides under the pointer.
bool CCanvas::canvasTakesScroll() {
    const auto NOW = Time::steadyNow();
    if (NOW - lastCanvasScroll > std::chrono::milliseconds(250))
        canvasOwnsScroll = !windowAtOverviewPoint(getOverviewMousePosLocal(pMonitor.lock()));
    lastCanvasScroll = NOW;
    return canvasOwnsScroll;
}

// Empty: no override, the app under the pointer picks the cursor (a game's
// own, a text beam). The override is global, as is what the canvases last
// set (g_canvasCursorShape), so the canvas only sets one while it is using
// the pointer itself.
void setCanvasCursor(const std::string& shape) {
    if (shape == g_canvasCursorShape)
        return;
    g_canvasCursorShape = shape;
    if (shape.empty())
        Pointer::Cursor::overrideController->unsetOverride(Pointer::Cursor::CURSOR_OVERRIDE_SPECIAL_ACTION);
    else
        Pointer::Cursor::overrideController->setOverride(shape, Pointer::Cursor::CURSOR_OVERRIDE_SPECIAL_ACTION);
}

// An arrow over empty canvas and a hand while something is dragged. Over a
// window its app picks the cursor, or hides it.
void CCanvas::updateCanvasCursor() {
    if (dragActiveWindow || scrollingPanPointerDown)
        setCanvasCursor("grabbing");
    else if (canvasCaptor() || canvasForwardedPointerWindow || isPointerOnTopLayer(pMonitor.lock()))
        setCanvasCursor("");
    else
        setCanvasCursor("left_ptr");
}
