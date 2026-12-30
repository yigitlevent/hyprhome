#include "canvas/Internal.hpp"

// Mouse movement, buttons and scrolling.

// Hyprland does this as the pointer moves, but never sees it move on a canvas.
// Without it, apps started over an empty canvas open on the screen before.
void CScrollOverview::focusScreen() {
    if (const auto MONITOR = pMonitor.lock(); MONITOR && Desktop::focusState()->monitor() != MONITOR)
        Desktop::focusState()->rawMonitorFocus(MONITOR);
}

void CScrollOverview::onMouseMove(Event::SCallbackInfo& info) {
    if (sessionLocked())
        return;
    const auto INPUTOVERVIEW = scrollOverviewAt(g_pInputManager->getMouseCoordsInternal());

    if (closing || (g_pointerGrabOverview && g_pointerGrabOverview != this) || (!g_pointerGrabOverview && INPUTOVERVIEW.get() != this))
        return;

    if (!g_pointerGrabOverview && takeOverNativeDrag()) {
        info.cancelled = true;
        return;
    }
    if (dragActiveWindow && handOffWindowDrag())
        return;

    const bool  INVERT_DRAG_MODE = ScrollOverview::Config::getDragMode() == 1;
    const float DRAGTHRESHOLD    = ScrollOverview::Config::getDragThreshold() * (pMonitor ? pMonitor->m_scale : 1.F);
    const float DRAGTHRESHOLDSQ  = std::pow(DRAGTHRESHOLD, 2);

    lastMousePosLocal                   = getOverviewMousePosLocal(pMonitor.lock());
    const auto beginScrollingPanAtPoint = [&](const Vector2D& point) {
        beginScrollingPan();
        scrollingPanLastMouseLocal = point;
        updateScrollingPan();
        return true;
    };

    if (!dragPendingPrimary && !resizePointerDown && !scrollingPanPointerDown && !dragActiveWindow && !resizeActiveWindow && isPointerOnTopLayer(pMonitor.lock()))
        return;

    if (canvasArrangeButtonPressed) {
        info.cancelled = true;
        requestInputFrame();
        return;
    }

    info.cancelled = true;
    requestInputFrame();
    if (!g_pointerGrabOverview && !SpatialOverview::Navigator::isOpen() && ScrollOverview::Config::getValue<bool>("misc:mouse_move_focuses_monitor"))
        focusScreen();

    if (dragPendingPrimary) {
        if (!dragActiveWindow && !scrollingPanPointerDown && dragStartMouseLocal.distanceSq(lastMousePosLocal) > DRAGTHRESHOLDSQ) {
            if (spacePanHeld)
                beginScrollingPanAtPoint(dragStartMouseLocal);
            else if (!INVERT_DRAG_MODE) {
                // Zoomed out, empty canvas is something you grab and
                // throw around, like a map.
                const auto WINDOW = windowAtOverviewPoint(dragStartMouseLocal);
                if (!WINDOW)
                    beginScrollingPanAtPoint(dragStartMouseLocal);
                else
                    beginWindowDrag(WINDOW);
            } else
                beginScrollingPanAtPoint(dragStartMouseLocal);
        }
    }

    if (dragActiveWindow)
        updateWindowDrag();

    if (resizePointerDown && resizePendingWindow) {
        if (!resizeActiveWindow && resizeStartMouseLocal.distanceSq(lastMousePosLocal) > DRAGTHRESHOLDSQ)
            beginWindowResize();

        if (resizeActiveWindow)
            updateWindowResize();
    }

    if (scrollingPanPointerDown)
        updateScrollingPan();

    if (navigatorOwnsPointer())
        updateNavigatorHover();
    else if (!dragPendingPrimary && !resizePointerDown && !scrollingPanPointerDown && !dragActiveWindow && !resizeActiveWindow)
        forwardCanvasPointerMotion();
}

void CScrollOverview::onMouseButton(const IPointer::SButtonEvent& event, Event::SCallbackInfo& info) {
    if (info.cancelled || sessionLocked())
        return;

    if (g_canvasHandedDrag && event.state == WL_POINTER_BUTTON_STATE_RELEASED && event.button == g_canvasHandedDrag->button) {
        info.cancelled = true;
        finishCanvasHandedDrag();
        return;
    }

    const bool FORWARDEDTOPLAYERRELEASE = event.state == WL_POINTER_BUTTON_STATE_RELEASED && g_topLayerPointerButtons.contains(event.button);
    const auto INPUTOVERVIEW            = scrollOverviewAt(g_pInputManager->getMouseCoordsInternal());
    if (closing || (g_pointerGrabOverview && g_pointerGrabOverview != this) || (!g_pointerGrabOverview && INPUTOVERVIEW.get() != this && !FORWARDEDTOPLAYERRELEASE))
        return;

    const bool RELEASESPOINTERGRAB = event.state == WL_POINTER_BUTTON_STATE_RELEASED;
    auto       releasePointerGrab  = Hyprutils::Utils::CScopeGuard([this, RELEASESPOINTERGRAB] {
        if (RELEASESPOINTERGRAB && g_pointerGrabOverview == this)
            g_pointerGrabOverview = nullptr;
    });

    const bool POINTERONTOPLAYER =
        !dragPendingPrimary && !resizePointerDown && !scrollingPanPointerDown && !dragActiveWindow && !resizeActiveWindow && isPointerOnTopLayer(pMonitor.lock());

    if (FORWARDEDTOPLAYERRELEASE) {

        info.cancelled = true;
        g_topLayerPointerButtons.erase(event.button);
        g_pSeatManager->sendPointerButton(event.timeMs, event.button, event.state);
        g_pSeatManager->sendPointerFrame();
        return;
    }

    if (POINTERONTOPLAYER)
        return;

    lastMousePosLocal          = getOverviewMousePosLocal(pMonitor.lock());
    const bool     LEFT_HANDED = ScrollOverview::Config::getLeftHanded();
    const uint32_t MAIN        = LEFT_HANDED ? BTN_RIGHT : BTN_LEFT;
    const uint32_t SECONDARY   = BTN_MIDDLE;
    const auto     MODS        = g_pInputManager->getModsFromAllKBs();
    const bool     WINDOWGESTURE{MODS & (Input::HL_MODIFIER_META | Input::HL_MODIFIER_ALT)};

    const auto MONITOR       = pMonitor.lock();
    const auto RAWLOCAL      = MONITOR ? (g_pInputManager->getMouseCoordsInternal() - MONITOR->m_position) * MONITOR->m_scale : lastMousePosLocal;
    const auto ARRANGEBUTTON = canvasArrangeButtonBox();
    // The minimap chrome is composed after the barrel lens, so its hit
    // target must use raw screen coordinates rather than the inverse-
    // warped point used for application windows beneath it.
    const bool ARRANGEBUTTONHIT = !ARRANGEBUTTON.empty() && ARRANGEBUTTON.containsPoint(RAWLOCAL);

    if ((event.state == WL_POINTER_BUTTON_STATE_PRESSED && event.button == MAIN && ARRANGEBUTTONHIT) ||
        (event.state == WL_POINTER_BUTTON_STATE_RELEASED && event.button == MAIN && canvasArrangeButtonPressed)) {
        info.cancelled = true;
        if (event.state == WL_POINTER_BUTTON_STATE_PRESSED) {
            canvasArrangeButtonPressed = true;
            g_pointerGrabOverview      = this;
        } else {
            canvasArrangeButtonPressed = false;
            if (ARRANGEBUTTONHIT)
                arrangeCanvasWindows();
        }
        requestInputFrame();
        return;
    }

    if (event.button == MAIN && ScrollOverview::Config::getCanvasSpacePan() && spacePanHeld) {
        info.cancelled = true;
        if (event.state == WL_POINTER_BUTTON_STATE_PRESSED) {
            g_pointerGrabOverview = this;
            beginScrollingPan();
        } else if (scrollingPanPointerDown)
            endScrollingPan();
        return;
    }

    if (event.state == WL_POINTER_BUTTON_STATE_RELEASED && swallowedButtons.erase(event.button)) {
        info.cancelled = true;
        return;
    }

    if (event.button == MAIN && event.state == WL_POINTER_BUTTON_STATE_PRESSED && jumpCanvasMinimap(RAWLOCAL)) {
        info.cancelled        = true;
        g_pointerGrabOverview = this;
        swallowedButtons.emplace(event.button);
        requestInputFrame();
        return;
    }

    if (event.button == MAIN && event.state == WL_POINTER_BUTTON_STATE_PRESSED && showsNavigatorHud()) {
        PHLWINDOW ROWWINDOW;
        const int HIT = SpatialOverview::Hud::paletteHit(RAWLOCAL, &ROWWINDOW);
        if (HIT != SpatialOverview::Hud::PALETTE_MISS) {
            info.cancelled = true;
            swallowedButtons.emplace(event.button);
            if (HIT >= 0 && ROWWINDOW)
                landOnWindow(ROWWINDOW);
            requestInputFrame();
            return;
        }
    }

    if (clientGestureButton) {
        // A move/resize the app asked for owns the pointer until its
        // button comes back up.
        info.cancelled = true;
        if (event.state == WL_POINTER_BUTTON_STATE_RELEASED && event.button == clientGestureButton) {
            clientGestureButton = 0;
            if (dragActiveWindow)
                endWindowDrag();
            if (resizeActiveWindow)
                endWindowResize();
            resizePointerDown = false;
            resizePendingWindow.reset();
            g_pInputManager->releaseAllMouseButtons();
        }
        requestInputFrame();
        return;
    }

    if (event.button != SECONDARY && !WINDOWGESTURE && !navigatorOwnsPointer() &&
        (event.state == WL_POINTER_BUTTON_STATE_PRESSED || canvasForwardedPointerButtons.contains(event.button))) {
        info.cancelled = forwardCanvasPointerButton(event);
        if (info.cancelled)
            return;
    }

    if (event.state == WL_POINTER_BUTTON_STATE_PRESSED) {
        g_pointerGrabOverview = this;
        focusScreen();
    }

    info.cancelled                            = true;
    Config::Actions::state()->m_lastMouseCode = event.button;
    Config::Actions::state()->m_lastCode      = 0;
    Config::Actions::state()->m_timeLastMs    = event.timeMs;
    // Without releasing buttons, mouse-triggered overview consumes release
    // events
    // before they reach Hyprland's input manager, leaving it stuck thinking
    // buttons are still pressed, which locks focus.
    releaseTopLayerPointerButtons(event.timeMs);
    g_pInputManager->releaseAllMouseButtons();

    onCanvasButton(event);
}

// Dragging, resizing and panning.
void CScrollOverview::onCanvasButton(const IPointer::SButtonEvent& event) {
    const bool     LEFT_HANDED           = ScrollOverview::Config::getLeftHanded();
    const uint32_t MAIN_BUTTON           = LEFT_HANDED ? BTN_RIGHT : BTN_LEFT;
    const uint32_t RESIZE_BUTTON         = LEFT_HANDED ? BTN_LEFT : BTN_RIGHT;
    const bool     INVERT_DRAG_MODE      = ScrollOverview::Config::getDragMode() == 1;
    const uint32_t SECONDARY_DRAG_BUTTON = BTN_MIDDLE;
    lastMousePosLocal                    = getOverviewMousePosLocal(pMonitor.lock());

    const auto performClickAction = [&](uint32_t button) {
        const auto WINDOW = windowAtOverviewCursor();
        if (WINDOW && navigatorOwnsPointer() && button == MAIN_BUTTON)
            landOnWindow(WINDOW);
        else if (WINDOW)
            selectOverviewWindow(WINDOW, false);
    };
    const auto finishWindowDragOrClick = [&](uint32_t button, bool allowClick) {
        const float CLICK_MAX_DRAG_DISTANCE = 10.F * (pMonitor ? pMonitor->m_scale : 1.F);

        if (dragActiveWindow) {
            if (dragStartMouseLocal.distanceSq(lastMousePosLocal) < CLICK_MAX_DRAG_DISTANCE * CLICK_MAX_DRAG_DISTANCE) {
                clearDragPending();

                if (allowClick)
                    performClickAction(button);
                return;
            }

            endWindowDrag();
            return;
        }

        clearDragPending();

        if (allowClick)
            performClickAction(button);
    };
    if (event.button == MAIN_BUTTON) {
        if (event.state == WL_POINTER_BUTTON_STATE_PRESSED) {
            dragPendingPrimary  = true;
            dragStartMouseLocal = lastMousePosLocal;
            return;
        }

        const bool WASPANNING = scrollingPanPointerDown;
        if (scrollingPanPointerDown)
            endScrollingPan();

        finishWindowDragOrClick(event.button, !WASPANNING);
        return;
    }

    if (event.button == SECONDARY_DRAG_BUTTON && !INVERT_DRAG_MODE) {
        if (event.state == WL_POINTER_BUTTON_STATE_PRESSED) {
            beginScrollingPan();
            return;
        }

        if (scrollingPanPointerDown)
            endScrollingPan();
        return;
    }

    if (event.button == RESIZE_BUTTON) {
        if (event.state == WL_POINTER_BUTTON_STATE_PRESSED) {
            const auto window = windowAtOverviewCursor();
            if (!shouldShowOverviewWindow(window) || shouldShowPinnedFloatingOverviewWindow(window)) {
                resizePointerDown = false;
                resizePendingWindow.reset();
                return;
            }

            const auto MONITOR = pMonitor.lock();
            if (!MONITOR)
                return;

            const auto WINDOWBOX = getOverviewWindowBox(window, MONITOR, scale->value(), viewOffset->value());

            resizePointerDown     = true;
            resizeStartMouseLocal = lastMousePosLocal;
            resizePendingWindow   = window;
            resizeCorner          = Layout::cornerFromBox(WINDOWBOX, lastMousePosLocal);
            return;
        }

        if (resizeActiveWindow) {
            endWindowResize();
            return;
        }

        resizePointerDown = false;
        resizePendingWindow.reset();
        return;
    }

    if (event.button != SECONDARY_DRAG_BUTTON || !INVERT_DRAG_MODE)
        return;

    if (event.state == WL_POINTER_BUTTON_STATE_PRESSED) {
        dragStartMouseLocal = lastMousePosLocal;
        beginWindowDrag(windowAtOverviewCursor());
        return;
    }

    finishWindowDragOrClick(event.button, true);
}

void CScrollOverview::onMouseAxis(const IPointer::SAxisEvent& e, Event::SCallbackInfo& info) {
    if (info.cancelled || closing || sessionLocked() || scrollOverviewAt(g_pInputManager->getMouseCoordsInternal()).get() != this)
        return;

    info.cancelled       = true;
    const auto MODS      = g_pInputManager->getModsFromAllKBs();
    const bool NAVIGATOR = navigatorOwnsPointer() || canvasTakesScroll();
    const bool WHEEL     = e.source == WL_POINTER_AXIS_SOURCE_WHEEL || e.source == WL_POINTER_AXIS_SOURCE_WHEEL_TILT;
    const bool ZOOM      = (MODS & Input::HL_MODIFIER_CTRL) || (NAVIGATOR && WHEEL);
    if (ZOOM && e.axis == WL_POINTER_AXIS_VERTICAL_SCROLL && e.delta != 0.0) {
        const float DIRECTION = e.delta > 0.0 ? -1.F : 1.F;
        const float FACTOR    = std::exp(DIRECTION * ScrollOverview::Config::getCanvasZoomStep());
        zoomCanvasAt(getOverviewMousePosLocal(pMonitor.lock()), scale->value() * FACTOR);
        updateNavigatorHover();
    } else if (NAVIGATOR) {
        // Two-finger scrolling slides the map, Figma-style.
        const float ZOOMNOW = std::max(scale->value(), 0.01F);
        const float DELTA   = sc<float>(e.delta) * ScrollOverview::Config::getTouchpadScrollFactor() / ZOOMNOW;
        const auto  MOVE    = e.axis == WL_POINTER_AXIS_VERTICAL_SCROLL ? Vector2D{0.F, DELTA} : Vector2D{DELTA, 0.F};
        viewOffset->setValueAndWarp(viewOffset->value() + MOVE);
        markBlurDirty();
        damage();
        updateNavigatorHover();
    } else
        forwardCanvasPointerAxis(e);
}
