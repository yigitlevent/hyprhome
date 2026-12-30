#include "canvas/Internal.hpp"

// Windows opening, closing and getting focus while the canvas is open.

void CScrollOverview::scheduleRebuild() {
    if (closing)
        return;

    rebuildPending = true;
    damage();
}

void CScrollOverview::onWindowOpen(const PHLWINDOW& window) {
    if (closing)
        return;

    if (window && window->m_monitor == pMonitor) {
        if (!isScreensaverWindow(window) && !Fullscreen::controller()->isFullscreen(window)) {
            manageCanvasWindow(window, true);
            followCanvasWindow(window, false);
            noteCanvasLayoutChanged();
        }
    }

    if (sharedStateOwner && SpatialOverview::Navigator::isOpen())
        SpatialOverview::Navigator::rebuildResults(false);

    scheduleRebuild();
}

void CScrollOverview::onWindowClose(const PHLWINDOW& window) {
    if (closing)
        return;

    if (window) {
        g_canvasNativeLayout.erase(window->metadata().stableID());
        g_canvasSpatialLayout.erase(window->metadata().stableID());
        if (window->layoutTarget())
            g_canvasManagedTargets.erase(window->layoutTarget().get());
        if (navigatorHoverWindow.lock() == window)
            navigatorHoverWindow.reset();
    }

    scheduleRebuild();
}

void CScrollOverview::onWindowActive(const PHLWINDOW& window) {
    if (closing)
        return;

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
        auto cameraOverview = scrollOverviewForMonitor(overviewWindow->m_monitor.lock());
        if (g_pInputManager) {
            const auto pointerOverview = scrollOverviewAt(g_pInputManager->getMouseCoordsInternal());
            const auto pointerMonitor  = pointerOverview ? pointerOverview->pMonitor.lock() : PHLMONITOR{};
            if (pointerMonitor && isPointerOnTopLayer(pointerMonitor))
                cameraOverview = pointerOverview;
        }

        // A window already on screen stays where you see it.
        if (cameraOverview.get() == this && !canvasWindowOnScreen(overviewWindow))
            followCanvasWindow(overviewWindow, false);
    }

    damage();
}
