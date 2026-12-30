#include "canvas/Internal.hpp"

// Which window is selected, and keeping the keyboard focus on it.

static Layout::Tiled::CScrollingAlgorithm* overviewScrollingAlgorithmForWorkspace(const PHLWORKSPACE& workspace) {
    if (!workspace || !workspace->space() || !workspace->space()->algorithm())
        return nullptr;

    return dc<Layout::Tiled::CScrollingAlgorithm*>(workspace->space()->algorithm()->m_tiled.get());
}

static bool isWorkspaceScrolling(const PHLWORKSPACE& workspace) {
    return overviewScrollingAlgorithmForWorkspace(workspace) != nullptr;
}

size_t CScrollOverview::activeWorkspaceIndex() const {
    for (size_t i = 0; i < images.size(); ++i) {
        if (images[i]->pWorkspace && images[i]->pWorkspace == startedOn)
            return i;
    }

    return 0;
}

void CScrollOverview::rebuildWorkspaceImages() {
    const auto selectedWorkspace = closeOnWindow ? closeOnWindow->m_workspace : startedOn;
    const auto selectedWindow    = closeOnWindow;
    const auto viewportWorkspace = viewportCurrentWorkspace < images.size() ? images[viewportCurrentWorkspace]->pWorkspace : startedOn;

    images.clear();

    for (const auto& w : State::workspaceState()->workspaces()) {
        const auto WORKSPACE = w.lock();
        if (!valid(WORKSPACE) || workspaceIsSpecial(WORKSPACE))
            continue;

        images.emplace_back(makeShared<SWorkspaceImage>(WORKSPACE));
    }

    std::sort(images.begin(), images.end(), [](const auto& a, const auto& b) { return workspaceIdOf(a->pWorkspace) < workspaceIdOf(b->pWorkspace); });

    if (images.empty()) {
        viewportCurrentWorkspace = 0;
        closeOnWindow.reset();
        return;
    }

    viewportCurrentWorkspace = 0;
    for (size_t i = 0; i < images.size(); ++i) {
        if (images[i]->pWorkspace == viewportWorkspace) {
            viewportCurrentWorkspace = i;
            break;
        }
    }
    if (images[viewportCurrentWorkspace]->pWorkspace != viewportWorkspace) {
        for (size_t i = 0; i < images.size(); ++i) {
            if (images[i]->pWorkspace == selectedWorkspace) {
                viewportCurrentWorkspace = i;
                break;
            }
        }
    }

    closeOnWindow = selectedWindow;
}

void CScrollOverview::seedRememberedSelections() {
    for (const auto& img : images) {
        if (!img->pWorkspace)
            continue;

        const auto WORKSPACEID = workspaceIdOf(img->pWorkspace);

        if (const auto it = rememberedSelection.find(WORKSPACEID); it != rememberedSelection.end()) {
            const auto rememberedWindow = getOverviewWindowToShow(it->second.lock());
            if (rememberedWindow && rememberedWindow->m_workspace == img->pWorkspace && shouldShowOverviewWindow(rememberedWindow))
                continue;
        }

        const auto lastFocusedWindow = getOverviewWindowToShow(img->pWorkspace->getLastFocusedWindow());
        if (!lastFocusedWindow || lastFocusedWindow->m_workspace != img->pWorkspace || !shouldShowOverviewWindow(lastFocusedWindow))
            continue;

        rememberedSelection[WORKSPACEID] = lastFocusedWindow;
    }
}

void CScrollOverview::rememberSelection(PHLWINDOW window) {
    window = getOverviewWindowToShow(window);

    if (!window || !window->m_workspace)
        return;

    rememberedSelection[workspaceIdOf(window->m_workspace)] = window;
}

void CScrollOverview::viewWorkspaceOf(const PHLWINDOW& window) {
    const auto IT = std::ranges::find_if(images, [&window](const auto& image) { return image && image->pWorkspace == window->m_workspace; });
    if (IT != images.end())
        viewportCurrentWorkspace = IT - images.begin();
}

PHLWINDOW CScrollOverview::windowClosestToWorkspaceCenter(size_t workspaceIdx) const {
    const auto MONITOR = pMonitor.lock();
    if (!MONITOR || workspaceIdx >= images.size() || !images[workspaceIdx] || !images[workspaceIdx]->pWorkspace)
        return {};

    const auto& WORKSPACEIMAGE   = images[workspaceIdx];
    const auto  SCALE            = scale->value();
    const auto  WORKSPACEBOX     = getOverviewWorkspaceBox(MONITOR, SCALE, viewOffset->value());
    const auto  FULLSCREENWINDOW = getOverviewWindowToShow(Fullscreen::controller()->getFullscreenWindow(WORKSPACEIMAGE->pWorkspace));
    const bool  HASFULLSCREENPATH =
        !isWorkspaceScrolling(WORKSPACEIMAGE->pWorkspace) && shouldShowOverviewWindow(FULLSCREENWINDOW) && FULLSCREENWINDOW->m_workspace == WORKSPACEIMAGE->pWorkspace;

    PHLWINDOW bestWindow;
    double    bestDistance = std::numeric_limits<double>::max();

    for (const auto& windowRef : WORKSPACEIMAGE->windows) {
        const auto WINDOW = getOverviewWindowToShow(windowRef.lock());
        if (!shouldShowOverviewWindow(WINDOW))
            continue;
        if (HASFULLSCREENPATH && WINDOW != FULLSCREENWINDOW && !WINDOW->isFloating())
            continue;

        const auto WINDOWBOX = getOverviewWindowBox(WINDOW, MONITOR, SCALE, viewOffset->value());
        const auto DISTANCE  = overviewBoxCenterDistanceSquared(WINDOWBOX, WORKSPACEBOX);
        if (DISTANCE >= bestDistance)
            continue;

        bestWindow   = WINDOW;
        bestDistance = DISTANCE;
    }

    return bestWindow;
}

void CScrollOverview::ensureCanvasKeyboardFocus(PHLWINDOW window) {
    if (closing || activeScrollOverview().get() != this || !g_pSeatManager)
        return;

    window = getOverviewWindowToShow(window ? window : Desktop::focusState()->window());
    if (!shouldShowOverviewWindow(window))
        window = getOverviewWindowToShow(closeOnWindow.lock());
    if (!shouldShowOverviewWindow(window) || !window->wlSurface() || !window->wlSurface()->resource())
        return;

    const auto SURFACE = window->wlSurface()->resource();
    if (g_pSeatManager->m_state.keyboardFocus.lock() != SURFACE)
        g_pSeatManager->setKeyboardFocus(SURFACE);
}

bool CScrollOverview::selectOverviewWindow(PHLWINDOW window, bool syncFocus) {
    if (!window)
        return false;

    closeOnWindow = window;
    viewWorkspaceOf(window);
    rememberSelection(window);
    if (syncFocus) {
        if (const auto MONITOR = pMonitor.lock(); MONITOR && Desktop::focusState()->monitor() != MONITOR)
            Desktop::focusState()->rawMonitorFocus(MONITOR);
        syncFocusedSelection();
    }
    damage();
    return true;
}

bool CScrollOverview::selectWindowAtOverviewCursor(bool syncFocus) {
    lastMousePosLocal = getOverviewMousePosLocal(pMonitor.lock());

    PHLWINDOW window = windowAtOverviewCursor();

    return selectOverviewWindow(window, syncFocus);
}

bool CScrollOverview::windowDispatcherAction(const std::string& action) {
    lastMousePosLocal = getOverviewMousePosLocal(pMonitor.lock());

    PHLWINDOW WINDOW = windowAtOverviewCursor();

    if (!WINDOW)
        return false;

    if (action == "select")
        return selectOverviewWindow(WINDOW, true);

    if (action == "close") {
        WINDOW->sendClose();
        damage();
        return true;
    }

    return false;
}

void CScrollOverview::syncSelectionToViewport() {
    // On the canvas desktop at 100% the selection follows focus; rebuilding
    // (a window changed workspace, a monitor changed) never moves focus.

    if (images.empty() || viewportCurrentWorkspace >= images.size()) {
        closeOnWindow.reset();
        return;
    }

    const auto& WSPACE = images[viewportCurrentWorkspace];

    if (closeOnWindow && closeOnWindow->m_workspace == WSPACE->pWorkspace) {
        const auto selectedWindow = getOverviewWindowToShow(closeOnWindow.lock());
        for (const auto& windowRef : WSPACE->windows) {
            if (getOverviewWindowToShow(windowRef.lock()) == selectedWindow) {
                closeOnWindow = selectedWindow;
                rememberSelection(selectedWindow);
                syncFocusedSelection();
                return;
            }
        }
    }

    if (const auto it = rememberedSelection.find(workspaceIdOf(WSPACE->pWorkspace)); it != rememberedSelection.end()) {
        const auto rememberedWindow = getOverviewWindowToShow(it->second.lock());
        if (rememberedWindow && rememberedWindow->m_workspace == WSPACE->pWorkspace && shouldShowOverviewWindow(rememberedWindow)) {
            for (const auto& windowRef : WSPACE->windows) {
                if (getOverviewWindowToShow(windowRef.lock()) == rememberedWindow) {
                    closeOnWindow = rememberedWindow;
                    syncFocusedSelection();
                    return;
                }
            }
        }
    }

    const auto focusedWindow = Desktop::focusState()->window();
    if (shouldShowOverviewWindow(focusedWindow) && focusedWindow->m_workspace == WSPACE->pWorkspace) {
        closeOnWindow = focusedWindow;
        rememberSelection(focusedWindow);
        syncFocusedSelection();
        return;
    }

    if (const auto window = windowClosestToWorkspaceCenter(viewportCurrentWorkspace)) {
        closeOnWindow = window;
        rememberSelection(window);
        syncFocusedSelection();
        return;
    }

    closeOnWindow.reset();
    if (activeScrollOverview().get() == this)
        Desktop::focusState()->fullWindowFocus(nullptr, Desktop::FOCUS_REASON_DESKTOP_STATE_CHANGE);
}

void CScrollOverview::canvasAdoptFocus(const PHLWINDOW& window) {
    if (!shouldShowOverviewWindow(window))
        return;
    closeOnWindow = window;
    rememberSelection(window);
    syncFocusedSelection();
}

void CScrollOverview::syncFocusedSelection() {
    const auto window = getOverviewWindowToShow(closeOnWindow.lock());
    if (!shouldShowOverviewWindow(window))
        return;

    closeOnWindow = window;

    if (activeScrollOverview().get() != this)
        return;

    if (Desktop::focusState()->window() == window && window->m_workspace == pMonitor->m_activeWorkspace) {
        ensureCanvasKeyboardFocus(window);
        return;
    }

    const auto PREVIOUSWORKSPACE = pMonitor ? pMonitor->m_activeWorkspace : PHLWORKSPACE{};

    ++g_canvasInternalFocusDepth;
    auto restoreInternalFocusDepth = Hyprutils::Utils::CScopeGuard([] { --g_canvasInternalFocusDepth; });
    Desktop::focusState()->fullWindowFocus(window, Desktop::FOCUS_REASON_KEYBIND);
    ensureCanvasKeyboardFocus(window);
}

bool CScrollOverview::moveSelection(const std::string& direction) {
    const bool MOVINGLEFT  = direction == "left";
    const bool MOVINGRIGHT = direction == "right";
    const bool MOVINGUP    = direction == "up";
    const bool MOVINGDOWN  = direction == "down";

    if (!MOVINGLEFT && !MOVINGRIGHT && !MOVINGUP && !MOVINGDOWN)
        return false;

    markCanvasCameraActive(pMonitor.lock());
    const bool METAHELD = g_pInputManager && (g_pInputManager->getModsFromAllKBs() & Input::HL_MODIFIER_META);
    if (!METAHELD)
        g_canvasKeyboardNavigationMonitor.reset();
    else if (const auto LOCKEDMONITOR = g_canvasKeyboardNavigationMonitor.lock()) {
        if (LOCKEDMONITOR != pMonitor) {
            const auto LOCKEDOVERVIEW = scrollOverviewForMonitor(LOCKEDMONITOR);
            auto*      LOCKEDCANVAS   = LOCKEDOVERVIEW ? dynamic_cast<CScrollOverview*>(LOCKEDOVERVIEW.get()) : nullptr;
            return LOCKEDCANVAS && LOCKEDCANVAS != this ? LOCKEDCANVAS->moveSelection(direction) : false;
        }
    } else
        g_canvasKeyboardNavigationMonitor = pMonitor;

    const auto MONITOR = pMonitor.lock();
    if (!MONITOR)
        return false;

    auto CURRENT = getOverviewWindowToShow(Desktop::focusState()->window());
    if (!shouldShowOverviewWindow(CURRENT))
        CURRENT = getOverviewWindowToShow(closeOnWindow.lock());
    if (!shouldShowOverviewWindow(CURRENT))
        CURRENT.reset();

    // Where a window is, seen along the arrow: its near and far edge
    // along it (flipped so the arrow points to larger values) and its span
    // across it. Always from where the windows are now.
    struct SAlong {
        double nearEdge = 0, farEdge = 0, acrossMin = 0, acrossMax = 0;
    };
    const bool HORIZONTAL = MOVINGLEFT || MOVINGRIGHT;
    const bool FORWARD    = MOVINGRIGHT || MOVINGDOWN;
    const auto along      = [&](const CBox& box) {
        const double MIN = HORIZONTAL ? box.x : box.y, MAX = MIN + (HORIZONTAL ? box.width : box.height);
        const double ACROSS = HORIZONTAL ? box.y : box.x, ACROSSMAX = ACROSS + (HORIZONTAL ? box.height : box.width);
        return FORWARD ? SAlong{MIN, MAX, ACROSS, ACROSSMAX} : SAlong{-MAX, -MIN, ACROSS, ACROSSMAX};
    };

    struct SCandidate {
        PHLWINDOW window;
        double    gap = 0, reach = 0, weighted = 0;
        bool      inLine = false, beyond = false;
    };
    std::unordered_set<const void*> visited;
    std::optional<SCandidate>       best;
    PHLWINDOW                       bestCandidate;
    const auto                      CURRENTBOX = CURRENT ? CURRENT->geometricBox(Desktop::View::IGeometric::GEOMETRIC_CURRENT) : CBox{};
    const auto                      FROM       = along(CURRENTBOX);

    // Which of two windows the arrow means (the rules Android uses for
    // arrow keys): one in line with the current window (their spans
    // across the arrow overlap) wins over one that is not, unless, going
    // up or down, that one is wholly nearer; otherwise the nearer, with
    // an offset sideways counting less than distance along the arrow.
    const auto better = [&](const SCandidate& a, const SCandidate& b) {
        if (a.inLine != b.inLine) {
            const auto& IN     = a.inLine ? a : b;
            const auto& OUT    = a.inLine ? b : a;
            const bool  INWINS = !OUT.beyond || HORIZONTAL || IN.gap < OUT.reach;
            return a.inLine ? INWINS : !INWINS;
        }
        return a.weighted < b.weighted;
    };

    for (const auto& windowRef : Desktop::windowState()->windows()) {
        const auto WINDOW = getOverviewWindowToShow(windowRef);
        // A window's Hyprland monitor is only its surface owner in desktop
        // canvas mode. It must not partition the shared spatial world or
        // an adjacent window can become unreachable from this camera.
        if (!shouldShowOverviewWindow(WINDOW) || windowIsPinned(WINDOW) || WINDOW == CURRENT || !visited.emplace(WINDOW.get()).second)
            continue;
        // While searching, arrows move between the windows that match.
        if (!SpatialOverview::Navigator::isMatch(WINDOW))
            continue;

        if (!CURRENT) {
            bestCandidate = WINDOW;
            break;
        }

        // It has to reach further that way than the current window, with
        // both edges: a wide window's neighbour below is not to its left
        // just because its middle is. And some of it has to be within 45°
        // of that side, or it is beside the window, not beyond it.
        const auto TO = along(WINDOW->geometricBox(Desktop::View::IGeometric::GEOMETRIC_CURRENT));
        if (TO.nearEdge <= FROM.nearEdge || TO.farEdge <= FROM.farEdge)
            continue;
        const double REACH = TO.farEdge - FROM.farEdge;
        const double ASIDE = std::max({0.0, TO.acrossMin - FROM.acrossMax, FROM.acrossMin - TO.acrossMax});
        if (ASIDE >= REACH)
            continue;

        const double GAP    = std::max(0.0, TO.nearEdge - FROM.farEdge);
        const double OFFSET = (TO.acrossMin + TO.acrossMax - FROM.acrossMin - FROM.acrossMax) / 2.0;
        SCandidate   candidate{
            .window   = WINDOW,
            .gap      = GAP,
            .reach    = REACH,
            .weighted = 13.0 * GAP * GAP + OFFSET * OFFSET,
            .inLine   = TO.acrossMax > FROM.acrossMin && TO.acrossMin < FROM.acrossMax,
            .beyond   = TO.nearEdge >= FROM.farEdge,
        };
        if (!best || better(candidate, *best))
            best = candidate;
    }

    if (best)
        bestCandidate = best->window;
    if (!bestCandidate)
        return false;

    selectOverviewWindow(bestCandidate, true);

    // Focusing a surface may temporarily switch Hyprland to the monitor
    // that owns it. Keep the original output as the keyboard camera even
    // though the selected surface can live anywhere in the shared world.
    if (Desktop::focusState()->monitor() != MONITOR)
        Desktop::focusState()->rawMonitorFocus(MONITOR);

    *viewOffset = canvasCameraOffsetFor(bestCandidate, scale->goal(), true);
    SpatialOverview::Navigator::selectWindow(bestCandidate);
    markBlurDirty();

    damage();
    return true;
}

void CScrollOverview::redrawAll(bool forcelowres) {
    rebuildWorkspaceImages();
    seedRememberedSelections();

    for (const auto& img : images) {
        img->windows.clear();
    }
    pinnedFloatingWindows.clear();

    std::unordered_map<WORKSPACEID, SP<SWorkspaceImage>> imagesByWorkspace;
    imagesByWorkspace.reserve(images.size());

    for (const auto& img : images) {
        if (img && img->pWorkspace)
            imagesByWorkspace.emplace(workspaceIdOf(img->pWorkspace), img);
    }

    std::vector<PHLWINDOW> addedWindows;
    addedWindows.reserve(Desktop::windowState()->windows().size());

    std::vector<PHLWINDOW> addedPinnedFloatingWindows;
    addedPinnedFloatingWindows.reserve(Desktop::windowState()->windows().size());

    const auto addOverviewWindow = [&](const PHLWINDOW& window) {
        const auto overviewWindow = getOverviewWindowToShow(window);
        if (!shouldShowOverviewWindow(overviewWindow) || !overviewWindow->m_workspace)
            return;

        if (std::ranges::find(addedWindows, overviewWindow) != addedWindows.end())
            return;

        const auto imageIt = imagesByWorkspace.find(workspaceIdOf(overviewWindow->m_workspace));
        if (imageIt == imagesByWorkspace.end())
            return;

        addedWindows.emplace_back(overviewWindow);
        imageIt->second->windows.emplace_back(overviewWindow);
    };

    const auto addPinnedFloatingWindow = [&](const PHLWINDOW& window) {
        const auto overviewWindow = getOverviewWindowToShow(window);
        if (!shouldShowPinnedFloatingOverviewWindow(overviewWindow))
            return;

        if (std::ranges::find(addedPinnedFloatingWindows, overviewWindow) != addedPinnedFloatingWindows.end())
            return;

        addedPinnedFloatingWindows.emplace_back(overviewWindow);
        pinnedFloatingWindows.emplace_back(overviewWindow);
    };

    for (const auto& window : Desktop::windowState()->windows()) {
        if (getOverviewWindowToShow(window) != window)
            continue;

        addOverviewWindow(window);
        addPinnedFloatingWindow(window);
    }

    for (const auto& window : Desktop::windowState()->windows()) {
        if (getOverviewWindowToShow(window) == window)
            continue;

        addOverviewWindow(window);
        addPinnedFloatingWindow(window);
    }
}
