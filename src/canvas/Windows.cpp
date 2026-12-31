#include "canvas/Internal.hpp"

// Taking windows onto the canvas and moving them between screens and workspaces.

std::unordered_set<const void*>                  g_canvasManagedTargets;
std::unordered_map<uint64_t, SCanvasSavedWindow> g_canvasNativeLayout;
std::unordered_map<uint64_t, CBox>               g_canvasSpatialLayout;
bool                                             g_canvasRestoring          = false;
Time::steady_tp                                  g_canvasMemoryRestoreUntil = {};
// The screen whose canvas is taking in its windows but is not on the list yet.
static const void* g_canvasBuildingFor = nullptr;

// Canvas windows are real windows at real coordinates, so they can lie over a
// screen that has no canvas. They don't belong there: not drawn, not clickable.
bool canvasWindowBleedsOnto(const PHLWINDOW& window, const PHLMONITOR& monitor) {
    if (!window || !monitor || canvases().empty() || g_canvasRestoring || canvasForMonitor(monitor))
        return false;
    if (const auto HOST = canvasEmbedHost(window))
        return canvasWindowBleedsOnto(HOST, monitor);
    // Never hide a window on its own screen, whatever the canvas remembers.
    const auto OWN = window->m_monitor.lock();
    return OWN && OWN != monitor && canvasForMonitor(OWN) && g_canvasNativeLayout.contains(window->metadata().stableID()) && !canvasFullscreenWindow(window) &&
        !windowIsPinned(window);
}

bool isScreensaverWindow(const PHLWINDOW& window) {
    if (!window)
        return false;
    const auto APPID = window->metadata().appID().empty() ? window->metadata().initialAppID() : window->metadata().appID();
    return APPID == "org.omarchy.screensaver" || APPID.ends_with(".screensaver");
}

void noteCanvasWindowedBox(const PHLWINDOW& window) {
    if (Fullscreen::controller()->isFullscreen(window))
        return;
    if (g_canvasWindowedBox.size() > 256)
        std::erase_if(g_canvasWindowedBox, [](const auto& entry) { return !entry.second.window.lock(); });
    g_canvasWindowedBox[window.get()] = {.window = window, .box = CBox{window->positionAnimation()->goal(), window->sizeAnimation()->goal()}};
}

// A window and its layout target can disagree about where they live: the
// window holds its workspace, the target holds a space that only weakly holds
// its workspace. If they drift apart and the old workspace is destroyed,
// tiling the window makes Hyprland's layout dereference a null workspace and
// the compositor dies. Re-home such a target before touching its mode.
static bool attachCanvasLayoutTarget(const PHLWINDOW& w) {
    const auto TARGET    = w ? w->layoutTarget() : nullptr;
    const auto WORKSPACE = w ? w->m_workspace : nullptr;
    if (!TARGET || !valid(WORKSPACE) || !WORKSPACE->space())
        return false;
    if (TARGET->space() != WORKSPACE->space() || !TARGET->space()->workspace()) {
        Log::logger->log(Log::WARN, std::format("[hyprhome] re-attaching window {:x} to the layout of workspace {}", rc<uintptr_t>(w.get()), workspaceIdOf(WORKSPACE)));
        g_layoutManager->newTarget(TARGET, WORKSPACE->space());
    }
    const auto SPACE = TARGET->space();
    return SPACE == WORKSPACE->space() && SPACE->workspace() == WORKSPACE;
}

// Every floating/tiling change the canvas makes goes through here. Tiling
// additionally needs a monitor to tile on; without one the window stays put.
Config::Actions::ActionResult setCanvasFloating(const PHLWINDOW& w, bool floating) {
    if (!attachCanvasLayoutTarget(w))
        return Config::Actions::actionError("window is not attached to a live workspace");
    if (!floating && (!w->m_workspace->m_monitor || !Desktop::focusState()->monitor()))
        return Config::Actions::actionError("no monitor to tile the window on");
    return Config::Actions::floatWindow(floating ? Config::Actions::TOGGLE_ACTION_ENABLE : Config::Actions::TOGGLE_ACTION_DISABLE, w);
}

// CWindow::moveToWorkspace alone leaves the layout target behind (see above);
// this is the path Hyprland's own movetoworkspace takes.
void moveCanvasWindowToWorkspace(const PHLWINDOW& w, const PHLWORKSPACE& ws) {
    if (w && valid(ws) && w->m_workspace != ws)
        Desktop::globalWindowController()->moveWindowToWorkspace(w, ws);
    attachCanvasLayoutTarget(w);
}

// A screen shows its own workspaces only. Given another screen's, Hyprland shows
// it on both, and the windows of the one that was there are gone from sight.
void showWorkspaceOn(const PHLMONITOR& monitor, const PHLWORKSPACE& workspace) {
    if (monitor && valid(workspace) && workspace->m_monitor == monitor)
        monitor->changeWorkspace(workspace, false, true, true);
}

// Give a canvas window to another workspace for good, at the same place on the
// canvas: that is where it goes when the canvas closes.
void moveCanvasWindowHome(const PHLWINDOW& window, const PHLWORKSPACE& workspace) {
    if (!validMapped(window) || !window->layoutTarget() || !valid(workspace) || Fullscreen::controller()->isFullscreen(window))
        return;
    const auto KEEP = window->layoutTarget()->position();
    moveCanvasWindowToWorkspace(window, workspace);
    if (const auto TARGET = window->layoutTarget()) {
        TARGET->setPositionGlobal(KEEP);
        TARGET->warpPositionSize();
    }
    if (const auto SAVED = g_canvasNativeLayout.find(window->metadata().stableID()); SAVED != g_canvasNativeLayout.end())
        SAVED->second.workspace = window->m_workspace;
}

PHLWINDOW getOverviewWindowToShow(const PHLWINDOW& window) {
    if (!window)
        return nullptr;

    if (window->grouping().group())
        return window->grouping().group()->current();

    return window;
}

bool shouldShowOverviewWindow(const PHLWINDOW& window) {
    const auto WINDOW = getOverviewWindowToShow(window);

    if (!validMapped(WINDOW))
        return false;

    if (WINDOW->m_workspace && workspaceIsSpecial(WINDOW->m_workspace))
        return false;

    if (windowIsPinned(WINDOW) && WINDOW->isFloating())
        return false;

    if (isRestoreSpot(WINDOW))
        return false;

    // X11 menus and tooltips belong to the screen, not the canvas.
    if (isX11Menu(WINDOW))
        return false;

    // Fullscreen on a screen of its own: Hyprland shows it there, natively.
    if (canvasFullscreenWindow(WINDOW))
        return false;

    // A canvas holds the windows of the screens it is open on. The other
    // screens keep their windows where they are.
    if (!canvases().empty() && WINDOW->m_monitor.lock().get() != g_canvasBuildingFor && !canvasForMonitor(WINDOW->m_monitor.lock()))
        return false;

    return true;
}

bool canvasHoldsWindow(const PHLWINDOW& window) {
    return shouldShowOverviewWindow(window);
}

// X11 menus and tooltips (override-redirect windows): the app places them
// itself, in screen coordinates, so they are drawn and hit fixed to the
// screen rather than moved with the camera.
// Pinned floating windows too: they stay put on the screen while the canvas
// moves under them (SUPER + O).
bool canvasScreenFixedWindow(const PHLWINDOW& window) {
    if (!validMapped(window) || window->isHidden())
        return false;
    if (isX11Menu(window))
        return true;
    return windowIsPinned(window) && window->isFloating() && !(window->m_workspace && workspaceIsSpecial(window->m_workspace));
}

bool shouldShowPinnedFloatingOverviewWindow(const PHLWINDOW& window) {
    const auto WINDOW = getOverviewWindowToShow(window);

    if (!validMapped(WINDOW))
        return false;

    if (!windowIsPinned(WINDOW) || !WINDOW->isFloating())
        return false;

    return true;
}

// Unless screens are linked, each has a canvas of its own: a window is on the
// one of its workspace's screen and no other.
static PHLMONITOR canvasHomeScreen(const PHLWINDOW& window) {
    const auto WINDOW = getOverviewWindowToShow(window);
    if (!WINDOW)
        return nullptr;
    const auto MONITOR = WINDOW->m_workspace ? WINDOW->m_workspace->m_monitor.lock() : nullptr;
    return MONITOR ? MONITOR : WINDOW->m_monitor.lock();
}

bool CCanvas::shouldShowOverviewWindow(const PHLWINDOW& window) const {
    return ::shouldShowOverviewWindow(window) && (canvasHomeScreen(window) == pMonitor.lock());
}

// The canvas a window is on, when that is another screen's than this one.
CCanvas* CCanvas::otherCanvasOf(const PHLWINDOW& window) const {
    if (!::shouldShowOverviewWindow(window) || shouldShowOverviewWindow(window))
        return nullptr;
    auto* canvas = canvasOf(canvasForMonitor(canvasHomeScreen(window)));
    return canvas && canvas != this && !canvas->isClosing() ? canvas : nullptr;
}

// Hyprland keeps a pointer confinement in the window's real coordinates, which
// on the canvas are not where it is drawn: the pointer would be trapped
// somewhere invisible. Release those, but not a game capturing the mouse, which
// the canvas holds where it is drawn (input/Capture.cpp). A window the canvas does not draw (a
// fullscreen game on a screen of its own) keeps its own, so its mouse-look
// stays on it.
void unconstrainCanvasWindows() {
    const auto CONSTRAINTS = g_pInputManager->m_constraints; // deactivating a one-shot one removes it
    for (const auto& ref : CONSTRAINTS) {
        const auto CONSTRAINT = ref.lock();
        if (!CONSTRAINT || !CONSTRAINT->isActive() || CONSTRAINT->isLocked())
            continue;
        const auto OWNER  = CONSTRAINT->owner();
        const auto WINDOW = OWNER && OWNER->view() ? Desktop::View::CWindow::fromView(OWNER->view()) : nullptr;
        if (WINDOW && !shouldShowOverviewWindow(WINDOW))
            continue;
        CONSTRAINT->deactivate();
    }
}

// placeNew gives it a place: its old one if it may go home, else a free one in
// view.
bool CCanvas::manageCanvasWindow(PHLWINDOW window, bool placeNew, bool mayGoHome) {

    window = getOverviewWindowToShow(window);
    if (canvasNoteEmbedded(window))
        return false;
    auto TARGET = window ? window->layoutTarget() : nullptr;
    if (!shouldShowOverviewWindow(window) || !TARGET || windowIsPinned(window) || isScreensaverWindow(window))
        return false;

    if (window->m_workspace && workspaceIsSpecial(window->m_workspace))
        return false;
    // Only this screen's windows, or those of another screen with a canvas. A
    // canvas that is still being built is not on the list yet, so the check in
    // shouldShowOverviewWindow cannot do this alone.
    if (window->m_monitor != pMonitor && !canvasForMonitor(window->m_monitor.lock()))
        return false;
    if (!g_canvasNativeLayout.contains(window->metadata().stableID())) {
        captureCanvasTiling(window->m_workspace);
        g_canvasNativeLayout.emplace(window->metadata().stableID(), saveCanvasWindow(window));
    }

    if (Hyprhome::Config::getCanvasAutoFloat() && !TARGET->floating()) {
        const auto RESULT = setCanvasFloating(window, true);
        if (!RESULT)
            return false;
        TARGET = window->layoutTarget();
        if (!TARGET)
            return false;
    }

    if (!g_canvasManagedTargets.emplace(TARGET.get()).second)
        return true;

    if (const auto saved = g_canvasSpatialLayout.find(window->metadata().stableID()); saved != g_canvasSpatialLayout.end()) {
        TARGET->rememberFloatingSize(saved->second.size());
        TARGET->setPositionGlobal(saved->second);
        TARGET->warpPositionSize();
        return true;
    }
    const auto MONITOR    = pMonitor.lock();
    const bool AFTERLOGIN = Time::steadyNow() < g_canvasMemoryRestoreUntil;
    if (placeNew && MONITOR && (mayGoHome || AFTERLOGIN) && Hyprhome::Config::getCanvasRememberLayout()) {
        if (const auto CLAIMED = Hyprhome::Memory::claim(window, MONITOR->m_name, AFTERLOGIN)) {
            const auto HOME = snapCanvasWindowBox(*CLAIMED, MONITOR, TARGET);
            TARGET->rememberFloatingSize(HOME.size());
            TARGET->setPositionGlobal(HOME);
            TARGET->warpPositionSize();
            TARGET->damageEntire();
            return true;
        }
    }
    if (!placeNew || !Hyprhome::Config::getCanvasAutoPlace()) {
        TARGET->warpPositionSize();
        return true;
    }

    if (!MONITOR)
        return false;

    auto SIZE = TARGET->lastFloatingSize();
    if (SIZE.x <= 1.F || SIZE.y <= 1.F || SIZE.x > MONITOR->m_size.x * 0.9F || SIZE.y > MONITOR->m_size.y * 0.9F)
        SIZE = MONITOR->m_size * 0.42F;
    if (Hyprhome::Config::getCanvasRememberLayout())
        SIZE = Hyprhome::Memory::appSize(window).value_or(SIZE);
    placeInView(window, SIZE);
    return true;
}

void CCanvas::placeInView(const PHLWINDOW& window, const Vector2D& size) {
    const auto MONITOR = pMonitor.lock();
    const auto TARGET  = window ? window->layoutTarget() : nullptr;
    if (!MONITOR || !TARGET)
        return;
    // A dialog that is cut short can hide its buttons.
    const auto SIZE = snapCanvasWindowBox(CBox{{}, size}, MONITOR, TARGET, Hyprhome::Memory::isDialog(window)).size();
    const auto BOX  = snapCanvasWindowBox(freeSpotInView(window, SIZE), MONITOR);
    TARGET->rememberFloatingSize(BOX.size());
    TARGET->setPositionGlobal(BOX);
    TARGET->warpPositionSize();
    TARGET->damageEntire();
}

// The middle of the view, or the nearest place to it that is free.
CBox CCanvas::freeSpotInView(const PHLWINDOW& window, const Vector2D& SIZE) const {
    const auto MONITOR = pMonitor.lock();
    if (!MONITOR)
        return CBox{{}, SIZE};
    const auto  CENTERPX    = CBox{{}, MONITOR->m_size * MONITOR->m_scale}.middle();
    const auto  WORLDCENTER = overviewPointToGlobal(CENTERPX);
    const float GAP         = sc<float>(Hyprhome::Config::getCanvasPlacementGap());
    const float STEPX       = SIZE.x + GAP;
    const float STEPY       = SIZE.y + GAP;
    CBox        PLACEMENT{WORLDCENTER - SIZE / 2.F, SIZE};

    const auto occupied = [&](const CBox& candidate) {
        for (const auto& existingRef : Desktop::windowState()->windows()) {
            const auto EXISTING = getOverviewWindowToShow(existingRef);
            if (!shouldShowOverviewWindow(EXISTING) || EXISTING == window || !EXISTING->layoutTarget() || isScreensaverWindow(EXISTING))
                continue;
            auto BOX = EXISTING->layoutTarget()->position();
            BOX.expand(GAP * 0.5F);
            if (BOX.overlaps(candidate))
                return true;
        }
        return false;
    };

    bool found = !occupied(PLACEMENT);
    for (int ring = 1; !found && ring <= 16; ++ring) {
        std::vector<Vector2D> OFFSETS{
            {sc<float>(ring), 0.F},
            {-sc<float>(ring), 0.F},
            {0.F, sc<float>(ring)},
            {0.F, -sc<float>(ring)},
            {sc<float>(ring), sc<float>(ring)},
            {-sc<float>(ring), sc<float>(ring)},
            {sc<float>(ring), -sc<float>(ring)},
            {-sc<float>(ring), -sc<float>(ring)},
        };
        for (const auto& offset : OFFSETS) {
            PLACEMENT = CBox{WORLDCENTER - SIZE / 2.F + Vector2D{offset.x * STEPX, offset.y * STEPY}, SIZE};
            if (!occupied(PLACEMENT)) {
                found = true;
                break;
            }
        }
    }
    return PLACEMENT;
}

// Everything on the canvas is on the grid. This is for what got off it without
// the canvas doing it: moved by a script or by the app itself, or to a screen
// that starts between two grid lines.
void CCanvas::settleWindowsOnGrid() {
    const auto MONITOR = pMonitor.lock();
    if (closing || !MONITOR || g_canvasRestoring || g_canvasHandedDrag || g_pointerGrabOverview || !Hyprhome::Config::getCanvasSnapEnabled() ||
        !Hyprhome::Config::getCanvasAllowWindowOverflow() || g_layoutManager->dragController()->target())
        return;
    for (const auto& window : Desktop::windowState()->windows()) {
        const auto TARGET = window ? window->layoutTarget() : nullptr;
        if (!TARGET || getOverviewWindowToShow(window) != window || !shouldShowOverviewWindow(window) || !TARGET->floating() || !g_canvasManagedTargets.contains(TARGET.get()) ||
            windowIsPinned(window) || isScreensaverWindow(window) || Fullscreen::controller()->isFullscreen(window) || canvasBoxBeforeFill(window))
            continue;
        const auto NOW = TARGET->position(), BOX = snapCanvasWindowBox(NOW, MONITOR, TARGET, Hyprhome::Memory::isDialog(window));
        if (NOW.pos().distanceSq(BOX.pos()) < 0.01 && NOW.size().distanceSq(BOX.size()) < 0.01)
            continue;
        TARGET->rememberFloatingSize(BOX.size());
        TARGET->setPositionGlobal(BOX);
        TARGET->warpPositionSize();
        noteCanvasLayoutChanged();
    }
}

// A window that something else moved onto this screen (a keybind, a script)
// is still tiled under the canvas, where nobody sees it. Take it in.
void CCanvas::adoptStrayWindows() {
    const auto MONITOR = pMonitor.lock();
    if (closing || g_canvasRestoring || g_canvasHandedDrag || !MONITOR || g_layoutManager->dragController()->target())
        return;
    const std::vector<PHLWINDOW> WINDOWS{Desktop::windowState()->windows().begin(), Desktop::windowState()->windows().end()};
    for (const auto& window : WINDOWS) {
        if (!shouldShowOverviewWindow(window) || !window->layoutTarget() || window->m_workspace != MONITOR->m_activeWorkspace || Fullscreen::controller()->isFullscreen(window) ||
            g_canvasNativeLayout.contains(getOverviewWindowToShow(window)->metadata().stableID()))
            continue;
        manageCanvasWindow(window, true, false);
    }
}

void CCanvas::seedCanvasWindows() {

    const std::vector<PHLWINDOW> WINDOWS{Desktop::windowState()->windows().begin(), Desktop::windowState()->windows().end()};
    g_canvasBuildingFor = pMonitor.lock().get();
    for (const auto& window : WINDOWS)
        manageCanvasWindow(window, true);
    g_canvasBuildingFor = nullptr;
}

bool CCanvas::placeWindowOnCanvasCell(int x, int y) {
    checkpointCanvas();
    canvasPlacementFailure.clear();
    auto WINDOW = getOverviewWindowToShow(closeOnWindow.lock());
    if (!shouldShowOverviewWindow(WINDOW))
        WINDOW = getOverviewWindowToShow(Desktop::focusState()->window());
    if (!shouldShowOverviewWindow(WINDOW)) {
        for (const auto& candidate : Desktop::windowState()->windows()) {
            WINDOW = getOverviewWindowToShow(candidate);
            if (WINDOW && WINDOW->layoutTarget())
                break;
        }
    }

    const auto MONITOR = pMonitor.lock();
    const auto TARGET  = WINDOW ? WINDOW->layoutTarget() : nullptr;
    if (!WINDOW || !TARGET || !MONITOR || !valid(WINDOW->m_workspace)) {
        canvasPlacementFailure = "selected window is no longer attached to a live workspace";
        return false;
    }

    const bool WASTILED = !TARGET->floating();
    if (WASTILED) {
        const auto FLOAT = setCanvasFloating(WINDOW, true);
        if (!FLOAT || !valid(WINDOW->m_workspace)) {
            canvasPlacementFailure = !FLOAT ? FLOAT.error().message : "window lost its workspace while becoming floating";
            return false;
        }
    }

    if (!valid(WINDOW->m_workspace)) {
        canvasPlacementFailure = "source workspace expired before the canvas placement";
        return false;
    }

    auto SIZE = TARGET->lastFloatingSize();
    if (WASTILED || SIZE.x <= 1.F || SIZE.y <= 1.F || SIZE.x > MONITOR->m_size.x * 0.9F || SIZE.y > MONITOR->m_size.y * 0.9F)
        SIZE = MONITOR->m_size * 0.55F;

    const float GRID = sc<float>(Hyprhome::Config::getCanvasGridSize());
    auto        BOX  = snapCanvasWindowBox(CBox{MONITOR->m_position + Vector2D{sc<float>(x) * GRID, sc<float>(y) * GRID}, SIZE}, MONITOR, TARGET);
    TARGET->rememberFloatingSize(BOX.size());
    TARGET->setPositionGlobal(BOX);
    TARGET->warpPositionSize();

    redrawAll();
    closeOnWindow = WINDOW;
    damage();
    return true;
}

const std::string& CCanvas::canvasPlacementError() const {
    return canvasPlacementFailure;
}

void syncWorkspaceGeometry(const PHLWORKSPACE& workspace) {
    if (!workspace || !workspace->space())
        return;

    for (const auto& targetRef : workspace->space()->targets()) {
        const auto TARGET = targetRef.lock();
        if (TARGET)
            TARGET->warpPositionSize();
    }
}

void CCanvas::noteWindowMovedHere(const PHLWINDOW& window, bool mayGoHome) {
    if (window)
        manageCanvasWindow(window, true, mayGoHome);
    noteCanvasLayoutChanged();
    rebuildPending = true;
    damage();
}

// "rehome <address> <workspace>": the window belongs on that workspace from now
// on, also once the canvas closes. A plain move leaves the canvas thinking it
// belongs where it was. For scripts that put windows back after a login.
bool canvasRehomeWindow(const std::string& args) {
    std::istringstream stream{args};
    std::string        address;
    int                id = 0;
    if (!(stream >> address >> id) || id <= 0 || g_canvasRestoring || g_pointerGrabOverview || g_canvasHandedDrag || g_layoutManager->dragController()->target())
        return false;
    const auto& WINDOWS = Desktop::windowState()->windows();
    const auto  IT      = std::ranges::find_if(WINDOWS, [&address](const auto& w) { return w && std::format("0x{:x}", rc<uintptr_t>(w.get())) == address; });
    return IT != WINDOWS.end() && canvasRehome(*IT, State::workspaceState()->query().numbered(Workspace::SWorkspaceNumberedID{sc<uint32_t>(id)}).run());
}

bool canvasRehome(const PHLWINDOW& window, const PHLWORKSPACE& workspace, bool mayGoHome) {
    if (canvasEmbedHost(window))
        return true; // goes along with its host
    const auto MONITOR = valid(workspace) ? workspace->m_monitor.lock() : nullptr;
    if (!validMapped(window) || !window->layoutTarget() || !MONITOR || windowIsPinned(window) || window->grouping().group() || Fullscreen::controller()->isFullscreen(window))
        return false;

    const auto ID    = window->metadata().stableID();
    const auto SAVED = g_canvasNativeLayout.find(ID);
    const bool HOME  = SAVED != g_canvasNativeLayout.end() ? SAVED->second.workspace.lock() == workspace : window->m_workspace == workspace;
    if (HOME && window->m_workspace == workspace)
        return true;
    const bool FLOATING = SAVED != g_canvasNativeLayout.end() ? SAVED->second.floating : window->layoutTarget()->floating();

    g_canvasManagedTargets.erase(window->layoutTarget().get());
    g_canvasNativeLayout.erase(ID);
    g_canvasSpatialLayout.erase(ID);
    moveCanvasWindowToWorkspace(window, workspace);
    if (!setCanvasFloating(window, FLOATING))
        return false;
    for (const auto& overview : canvases()) {
        if (auto* canvas = canvasOf(overview); canvas && !canvas->isClosing())
            canvas->noteWindowMovedHere(overview == canvasForMonitor(MONITOR) ? window : nullptr, mayGoHome);
    }
    return true;
}
