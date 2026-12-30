#include "canvas/Internal.hpp"

// Opening and closing search and Alt+Tab, and moving the camera to the result.

int g_canvasInternalFocusDepth = 0;
// A quick Alt+Tab switches straight away; holding Alt past this delay opens
// the navigator so you can see where you are going.
static constexpr int    SWITCHER_REVEAL_MS = 170;
static wl_event_source* g_switcherTimer    = nullptr;

static void beginNavigatorSession() {
    if (SpatialOverview::Navigator::isOpen() || !ScrollOverview::Config::getNavigatorEnabled())
        return;
    SpatialOverview::Navigator::begin(getOverviewWindowToShow(Desktop::focusState()->window()));
    for (const auto& window : Desktop::windowState()->windows())
        SpatialOverview::Icons::resolve(getOverviewWindowToShow(window));
}

// Ends the search once no canvas is open any more.
void endNavigatorSessionIfIdle() {
    if (!SpatialOverview::Navigator::isOpen())
        return;
    for (const auto& overview : scrollOverviews()) {
        const auto* canvas = canvasOf(overview);
        if (canvas && !canvas->isClosing())
            return;
    }
    SpatialOverview::Navigator::end();
}

static int switcherTimerCallback(void*) {
    auto* canvas = activeCanvasOverview();
    if (!canvas || !SpatialOverview::Navigator::isOpen() || !SpatialOverview::Navigator::state().switcher)
        return 0;
    if (!altHeld()) {
        canvas->finishSwitcher();
        return 0;
    }
    canvas->revealSwitcher();
    // Keep watching the modifier: a release can be missed while a panel
    // holds keyboard focus, and the switcher must never be left hanging.
    if (g_switcherTimer)
        wl_event_source_timer_update(g_switcherTimer, 90);
    return 0;
}

void disarmCanvasSwitcher() {
    if (g_switcherTimer)
        wl_event_source_remove(g_switcherTimer);
    g_switcherTimer = nullptr;
}

bool CScrollOverview::showsNavigatorHud() const {
    return !closing && SpatialOverview::Navigator::isOpen() && !SpatialOverview::Navigator::state().waiting && ScrollOverview::Config::getNavigatorEnabled() &&
        activeScrollOverview().get() == static_cast<const IOverview*>(this);
}

bool CScrollOverview::navigatorOwnsPointer() const {
    return ScrollOverview::Config::getNavigatorPointer();
}

void CScrollOverview::followNavigatorSelection() {
    if (const auto WINDOW = SpatialOverview::Navigator::selectedWindow())
        followCanvasWindow(WINDOW, true, true);
    damage();
}

// Opens the search bar. From then on keys go to it instead of to the focused
// window, until a window is picked or Escape puts everything back.
bool CScrollOverview::openNavigator(const std::string& query) {
    if (closing)
        return false;

    if (!SpatialOverview::Navigator::isOpen()) {
        beginNavigatorSession();
        rememberCamera();
    }
    if (!SpatialOverview::Navigator::isOpen())
        return false;

    if (!query.empty()) {
        SpatialOverview::Navigator::clearQuery();
        SpatialOverview::Navigator::appendText(query);
        SpatialOverview::Navigator::rebuildResults(true);
        followNavigatorSelection();
    }
    damage();
    return true;
}

// Where Escape goes back to.
void CScrollOverview::rememberCamera() {
    returnCamera = {.offset = viewOffset->goal(), .zoom = scale->goal()};
}

void CScrollOverview::endSearch() {
    SpatialOverview::Navigator::end();
    returnCamera.reset();
    leaveNavigatorPointer();
    damage();
}

bool CScrollOverview::switchWindow(int direction) {
    namespace Navigator = SpatialOverview::Navigator;
    if (closing || !ScrollOverview::Config::getNavigatorEnabled())
        return false;

    if (!Navigator::isOpen()) {
        if (!altHeld()) {
            // Invoked from a script or a non-Alt binding: nothing will ever
            // be released, so show the recent list and let the user choose.
            if (!openNavigator())
                return false;
            Navigator::state().listRevealed = true;
            Navigator::moveSelection(direction);
            followNavigatorSelection();
            return true;
        }

        Navigator::begin(getOverviewWindowToShow(Desktop::focusState()->window()));
        rememberCamera();
        Navigator::state().waiting      = true;
        Navigator::state().switcher     = true;
        Navigator::state().listRevealed = true;
        if (!g_switcherTimer && g_pCompositor)
            g_switcherTimer = wl_event_loop_add_timer(g_pCompositor->m_wlEventLoop, switcherTimerCallback, nullptr);
        if (g_switcherTimer)
            wl_event_source_timer_update(g_switcherTimer, SWITCHER_REVEAL_MS);
    }

    Navigator::moveSelection(direction);
    if (!Navigator::state().waiting)
        followNavigatorSelection();
    damage();
    return true;
}

void CScrollOverview::revealSwitcher() {
    namespace Navigator = SpatialOverview::Navigator;
    if (!Navigator::isOpen() || !Navigator::state().waiting)
        return;
    Navigator::state().waiting = false;
    for (const auto& window : Desktop::windowState()->windows())
        SpatialOverview::Icons::resolve(getOverviewWindowToShow(window));
    Navigator::touch();
    followNavigatorSelection();
}

void CScrollOverview::finishSwitcher(bool cancel) {
    namespace Navigator = SpatialOverview::Navigator;
    if (g_switcherTimer)
        wl_event_source_timer_update(g_switcherTimer, 0);
    if (!Navigator::isOpen() || !Navigator::state().switcher)
        return;

    if (cancel)
        revertAllNavigation();
    else if (const auto WINDOW = Navigator::selectedWindow())
        landOnWindow(WINDOW);
    else
        endSearch();
}

// Pick a window: on top, focused and in view. The zoom stays as it is.
void CScrollOverview::landOnWindow(PHLWINDOW window) {
    syncAnimationConfig();
    window = getOverviewWindowToShow(window);
    if (!pMonitor || closing)
        return;
    if (auto* other = otherCanvasOf(window); other && !windowIsPinned(window)) {
        other->landOnWindow(window);
        return;
    }

    const bool SEARCHING = SpatialOverview::Navigator::isOpen();
    if (shouldShowOverviewWindow(window) && !windowIsPinned(window)) {
        Desktop::windowState()->raise(window);
        selectOverviewWindow(window, SEARCHING);
        if (SEARCHING) {
            followCanvasWindow(window, true, true);
            SpatialOverview::Navigator::noteFocus(window, true);
        }
    }
    if (SEARCHING)
        endSearch();
    damage();
}

void CScrollOverview::summonWindow(PHLWINDOW window) {
    const auto MONITOR = pMonitor.lock();
    window             = getOverviewWindowToShow(window);
    if (otherCanvasOf(window))
        moveCanvasWindowHome(window, MONITOR ? MONITOR->m_activeWorkspace : nullptr);
    if (!MONITOR || closing || !shouldShowOverviewWindow(window) || windowIsPinned(window) || !window->layoutTarget())
        return;

    checkpointCanvas();
    if (!window->layoutTarget()->floating() && !setCanvasFloating(window, true))
        return;
    const auto TARGET = window->layoutTarget();
    if (!TARGET)
        return;

    // The window travels to the middle of the view the search started from,
    // and the camera returns there to meet it.
    const Vector2D ORIGIN = returnCamera ? returnCamera->offset : viewOffset->goal();
    const auto     CENTER = MONITOR->m_position + ORIGIN + MONITOR->m_size * 0.5F;
    auto           BOX    = TARGET->position();
    BOX.x                 = CENTER.x - BOX.width * 0.5;
    BOX.y                 = CENTER.y - BOX.height * 0.5;
    BOX                   = snapCanvasWindowBox(BOX, MONITOR);
    TARGET->rememberFloatingSize(BOX.size());
    TARGET->setPositionGlobal(BOX);
    TARGET->damageEntire();
    Desktop::windowState()->raise(window);

    selectOverviewWindow(window, true);

    *viewOffset = ORIGIN;
    if (returnCamera)
        *scale = returnCamera->zoom;
    SpatialOverview::Navigator::noteFocus(window, true);
    endSearch();
    ensureCanvasKeyboardFocus(window);
    redrawAll();
    markBlurDirty();
    noteCanvasLayoutChanged();
    damage();
}

void CScrollOverview::revertAllNavigation() {
    const auto MONITOR = pMonitor.lock();
    const auto RETURN  = getOverviewWindowToShow(SpatialOverview::Navigator::state().returnWindow.lock());

    if (::shouldShowOverviewWindow(RETURN) && Desktop::focusState()->window() != RETURN) {
        ++g_canvasInternalFocusDepth;
        auto restoreInternalFocusDepth = Hyprutils::Utils::CScopeGuard([] { --g_canvasInternalFocusDepth; });
        Desktop::focusState()->fullWindowFocus(RETURN, Desktop::FOCUS_REASON_KEYBIND);
        closeOnWindow = RETURN;
        if (MONITOR && Desktop::focusState()->monitor() != MONITOR)
            Desktop::focusState()->rawMonitorFocus(MONITOR);
    }

    if (returnCamera) {
        *viewOffset = returnCamera->offset;
        *scale      = returnCamera->zoom;
    }
    endSearch();
}

void CScrollOverview::updateNavigatorHover() {
    if (!navigatorOwnsPointer()) {
        if (navigatorHoverWindow) {
            navigatorHoverWindow.reset();
            damage();
        }
        setCanvasCursor("");
        return;
    }

    const auto MONITOR = pMonitor.lock();
    const auto RAW     = MONITOR ? (g_pInputManager->getMouseCoordsInternal() - MONITOR->m_position) * MONITOR->m_scale : Vector2D{};
    const bool OVERHUD = showsNavigatorHud() && SpatialOverview::Hud::paletteHit(RAW) != SpatialOverview::Hud::PALETTE_MISS;
    const auto WINDOW  = OVERHUD ? PHLWINDOW{} : canvasDesktopWindowAtPoint(lastMousePosLocal);
    if (WINDOW != navigatorHoverWindow.lock()) {
        navigatorHoverWindow = WINDOW;
        damage();
    }

    if (dragActiveWindow || scrollingPanPointerDown)
        setCanvasCursor("grabbing");
    else if (OVERHUD && SpatialOverview::Hud::paletteHit(RAW) >= 0)
        setCanvasCursor("pointer");
    else if (WINDOW)
        setCanvasCursor("pointer");
    else
        setCanvasCursor("left_ptr");
}

void CScrollOverview::leaveNavigatorPointer() {
    hoverFocusSettling   = true;
    hoverFocusSettleSeen = false;
    hoverFocusSettleWindow.reset();
    navigatorHoverWindow.reset();
    setCanvasCursor("");
}
