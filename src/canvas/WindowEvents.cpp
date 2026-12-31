#include "canvas/Internal.hpp"

#include <hyprland/src/desktop/history/WindowHistoryTracker.hpp>

// Windows opening, closing and getting focus while the canvas is open.

void CCanvas::scheduleRebuild() {
    if (closing)
        return;

    rebuildPending = true;
    damage();
}

void CCanvas::onWindowOpen(const PHLWINDOW& window) {
    if (closing)
        return;

    if (window && window->m_monitor == pMonitor) {
        if (!isScreensaverWindow(window) && !Fullscreen::controller()->isFullscreen(window)) {
            manageCanvasWindow(window, true);
            if (!canvasEmbedHost(window))
                followCanvasWindow(window, false);
            noteCanvasLayoutChanged();
        }
    }

    if (sharedStateOwner && Hyprhome::Navigator::isOpen())
        Hyprhome::Navigator::rebuildResults(false);

    scheduleRebuild();
}

void CCanvas::onWindowClose(const PHLWINDOW& window) {
    if (closing)
        return;

    if (window) {
        closedDialog = Hyprhome::Memory::isDialog(window);
        Hyprhome::Memory::closed(window);
        noteCanvasLayoutChanged();
        g_canvasNativeLayout.erase(window->metadata().stableID());
        g_canvasSpatialLayout.erase(window->metadata().stableID());
        if (window->layoutTarget())
            g_canvasManagedTargets.erase(window->layoutTarget().get());
        if (navigatorHoverWindow.lock() == window)
            navigatorHoverWindow.reset();
    }

    scheduleRebuild();
}

// Which window gets the keyboard once one closed, with the view staying put: the
// one under the pointer, else the last used one in view, else none. Typing never
// goes to a window out of sight.
void CCanvas::focusAfterClose() {
    if (!std::exchange(refocusAfterClose, false) || focusedCanvas().get() != this)
        return;

    // Closing a dialog goes back to its app, wherever the pointer is.
    const auto CHOSEN = getOverviewWindowToShow(Desktop::focusState()->window());
    if (closedDialog && shouldShowOverviewWindow(CHOSEN) && canvasWindowOnScreen(CHOSEN, 0.25))
        return;

    const auto POINTER = g_pInputManager->getMouseCoordsInternal();
    if (Hyprhome::Config::getCanvasHoverFocus() && canvasAt(POINTER).get() == this && !isPointerOnTopLayer(pMonitor.lock())) {
        lastMousePosLocal = getOverviewMousePosLocal(pMonitor.lock());
        if (const auto WINDOW = getOverviewWindowToShow(windowAtOverviewCursor()); shouldShowOverviewWindow(WINDOW)) {
            canvasAdoptFocus(WINDOW);
            return;
        }
    }

    for (const auto& ref : Desktop::History::windowTracker()->fullHistory() | std::views::reverse) {
        const auto WINDOW = getOverviewWindowToShow(ref.lock());
        if (shouldShowOverviewWindow(WINDOW) && canvasWindowOnScreen(WINDOW, 0.25)) {
            canvasAdoptFocus(WINDOW);
            return;
        }
    }

    closeOnWindow.reset();
    Desktop::focusState()->fullWindowFocus(nullptr, Desktop::FOCUS_REASON_DESKTOP_STATE_CHANGE);
    leftUnfocused = true;
}

void CCanvas::onWindowActive(const PHLWINDOW& window, Desktop::eFocusReason reason) {
    if (closing)
        return;

    if (window)
        leftUnfocused = false;

    unconstrainCanvasWindows();

    const auto overviewWindow = getOverviewWindowToShow(window);
    const auto fullscreenWindow =
        overviewWindow && overviewWindow->m_workspace ? getOverviewWindowToShow(Fullscreen::controller()->getFullscreenWindow(overviewWindow->m_workspace)) : PHLWINDOW{};

    if (shouldShowOverviewWindow(fullscreenWindow) && fullscreenWindow->m_workspace == overviewWindow->m_workspace && overviewWindow->isFloating())
        emitFullscreenVisibilityState(fullscreenWindow, true);
    else
        emitFullscreenVisibilityState(overviewWindow, true);

    if (shouldShowOverviewWindow(overviewWindow) && overviewWindow->m_monitor == pMonitor) {
        rebuildPending = true;
        closeOnWindow  = overviewWindow;
        rememberSelection(overviewWindow);

        viewWorkspaceOf(overviewWindow);
    }

    // Focus changes initiated by the canvas already move the intended
    // camera explicitly. External activation (dock instance selection,
    // launcher focus, task switchers) follows the selected window with the
    // camera under the top-layer pointer, falling back to the window's
    // owning output when no dock/menu is involved.
    if (shouldShowOverviewWindow(overviewWindow) && g_canvasInternalFocusDepth == 0) {
        auto cameraOverview = canvasForMonitor(overviewWindow->m_monitor.lock());
        if (g_pInputManager) {
            const auto pointerOverview = canvasAt(g_pInputManager->getMouseCoordsInternal());
            const auto pointerMonitor  = pointerOverview ? pointerOverview->pMonitor.lock() : PHLMONITOR{};
            if (pointerMonitor && isPointerOnTopLayer(pointerMonitor))
                cameraOverview = pointerOverview;
        }

        // A window already on screen stays where you see it.
        const bool AFTERCLOSE =
            reason == Desktop::FOCUS_REASON_UNMAP_WINDOW_TILING || reason == Desktop::FOCUS_REASON_UNMAP_WINDOW_FLOATING || reason == Desktop::FOCUS_REASON_UNMAP_GROUPED_WINDOW;
        if (AFTERCLOSE && !Hyprhome::Config::getCanvasFollowOnClose()) {
            if (shouldShowOverviewWindow(overviewWindow))
                refocusAfterClose = rebuildPending = true;
        } else if (cameraOverview.get() == this && !canvasWindowOnScreen(overviewWindow))
            followCanvasWindow(overviewWindow, false);
    }

    damage();
}
