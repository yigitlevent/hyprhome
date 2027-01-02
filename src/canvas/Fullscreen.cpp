#include "canvas/Internal.hpp"

int                                                                   g_userFollowMouse = 1; // input:follow_mouse as set before the canvas turned it off
std::vector<SCanvasFullscreen>                                        g_canvasFullscreen;
std::unordered_map<const Desktop::View::CWindow*, SCanvasWindowedBox> g_canvasWindowedBox;
// A finger tap on a window in the zoomed-out view lands on it and then makes
// it fullscreen, as SUPER + F would. Done from an idle callback: going
// fullscreen makes the canvas step aside, which must not happen inside the
// touch listener that asked for it.
static PHLWINDOWREF                   g_touchFullscreenWindow;
static std::vector<SCanvasFullscreen> g_canvasFullscreenPending;
static wl_event_source*               g_canvasFullscreenIdle     = nullptr;
static bool                           g_canvasFullscreenApplying = false;
static void                           canvasPlaceAfterFullscreen(const SCanvasFullscreen& entry, CCanvas* canvas, const PHLWINDOW& WINDOW, const PHLMONITOR& MONITOR);

bool canvasFullscreenWindow(const PHLWINDOW& window) {
    return window && std::ranges::any_of(g_canvasFullscreen, [&window](const auto& entry) { return entry.window.lock() == window; });
}

void requestTouchFullscreen(const PHLWINDOW& window) {
    g_touchFullscreenWindow = window;
    wl_event_loop_add_idle(
        g_pCompositor->m_wlEventLoop,
        [](void*) {
            const auto WINDOW = g_touchFullscreenWindow.lock();
            g_touchFullscreenWindow.reset();
            if (validMapped(WINDOW))
                Fullscreen::controller()->setFullscreenMode(WINDOW, Fullscreen::FSMODE_FULLSCREEN, Fullscreen::FSMODE_FULLSCREEN);
        },
        nullptr);
}

PHLMONITOR monitorAt(const Vector2D& point) {
    PHLMONITOR nearest;
    double     best = INFINITY;
    for (const auto& monitor : State::monitorState()->monitors()) {
        if (!monitor || !monitor->m_enabled)
            continue;
        const auto BOX = monitor->logicalBox();
        if (BOX.containsPoint(point))
            return monitor;
        const double D = BOX.closestPoint(point).distanceSq(point);
        if (D < best) {
            best    = D;
            nearest = monitor;
        }
    }
    return nearest;
}

// The screen a window is shown on. An X11 app means the monitor it asked to
// cover, else the one it was told it is on; otherwise the canvas under the pointer if it shows the
// window, else the one showing most of it.
PHLMONITOR canvasScreenOf(const PHLWINDOW& window) {
    if (window->backend().isX11()) {
        if (const auto* SYNC = x11Sync(window, false); SYNC && SYNC->valid) {
            if (const auto COVERS = SYNC->covers.lock(); COVERS && canvasOf(canvasForMonitor(COVERS)))
                return COVERS;
            const auto MONITOR = monitorAt(g_pXWaylandManager->xwaylandToWaylandCoords(SYNC->sent) + window->sizeAnimation()->goal() / 2.0);
            if (MONITOR && canvasOf(canvasForMonitor(MONITOR)))
                return MONITOR;
        }
    }
    const auto CURSOR = g_pInputManager->getMouseCoordsInternal();
    PHLMONITOR chosen;
    double     best = 0.0;
    for (const auto& overview : canvases()) {
        const auto* CANVAS  = canvasOf(overview);
        const auto  MONITOR = CANVAS ? CANVAS->canvasMonitor() : nullptr;
        if (!MONITOR)
            continue;
        const auto VISIBLE = CANVAS->canvasDrawnGlobalBox(window).intersection(MONITOR->logicalBox());
        const auto AREA    = VISIBLE.width * VISIBLE.height;
        if (AREA <= 0.0)
            continue;
        if (MONITOR->logicalBox().containsPoint(CURSOR))
            return MONITOR;
        if (AREA > best) {
            best   = AREA;
            chosen = MONITOR;
        }
    }
    if (chosen)
        return chosen;
    const auto OWN = window->m_monitor.lock();
    return OWN && canvasOf(canvasForMonitor(OWN)) ? OWN : nullptr;
}

// Restart a window's move and resize from `from` (in the coordinates its box
// is in) to where it is going.
static void animateWindowFrom(const PHLWINDOW& window, const CBox& from) {
    const auto POS  = window->positionAnimation()->goal();
    const auto SIZE = window->sizeAnimation()->goal();
    window->positionAnimation()->setValueAndWarp(from.pos());
    window->sizeAnimation()->setValueAndWarp(from.size());
    *window->positionAnimation() = POS;
    *window->sizeAnimation()     = SIZE;
}

static void canvasFullscreenStepAside(const PHLWINDOW& window, const PHLMONITOR& monitor) {
    auto* canvas = canvasOf(canvasForMonitor(monitor));
    if (!canvas || canvas->isClosing())
        return;

    g_canvasFullscreenApplying = true;
    // It grows out of where the canvas drew it (zoomed out or not), not out of
    // its place on the canvas, which Hyprland would take for screen coordinates.
    std::optional<CBox> before, from;
    if (const auto IT = g_canvasWindowedBox.find(window.get()); IT != g_canvasWindowedBox.end() && IT->second.window.lock() == window) {
        before = IT->second.box;
        from   = canvas->canvasWorldToScreen(*before);
    }
    // Fullscreen happens on the window's own workspace and monitor; bring it
    // to the screen it was shown on first. (When an X11 app moves itself onto
    // another screen's workspace, Hyprland can leave its monitor behind.)
    if (const auto WORKSPACE = monitor->m_activeWorkspace; WORKSPACE && (window->m_workspace != WORKSPACE || window->m_monitor != monitor)) {
        const auto MODES = Fullscreen::controller()->getFullscreenModes(window);
        Fullscreen::controller()->setFullscreenMode(window, Fullscreen::FSMODE_NONE, Fullscreen::FSMODE_NONE);
        moveCanvasWindowToWorkspace(window, WORKSPACE);
        window->m_monitor = monitor;
        Fullscreen::controller()->setFullscreenMode(window, MODES.internal, MODES.client);
    }
    g_canvasFullscreen.push_back({.window = window, .monitor = monitor, .before = before, .savedCamera = canvas->restingCameraOffset()});
    removeOverview(canvas);
    g_canvasFullscreenApplying = false;
    if (from)
        animateWindowFrom(window, *from);

    Desktop::focusState()->fullWindowFocus(window, Desktop::FOCUS_REASON_DESKTOP_STATE_CHANGE);
    window->sendWindowSize(true);
}

static void canvasFullscreenComeBack(const SCanvasFullscreen& entry) {
    const auto WINDOW  = entry.window.lock();
    const auto MONITOR = entry.monitor.lock();
    const bool FOCUSED = WINDOW && Desktop::focusState()->window() == WINDOW;
    if (!MONITOR || canvasForMonitor(MONITOR) || !openCanvasOverview(MONITOR))
        return;
    auto* canvas = canvasOf(canvasForMonitor(MONITOR));
    if (!canvas)
        return;
    const auto TARGET = validMapped(WINDOW) ? WINDOW->layoutTarget() : nullptr;
    if (!TARGET || WINDOW->m_workspace != MONITOR->m_activeWorkspace || Fullscreen::controller()->isFullscreen(WINDOW)) {
        if (!validMapped(WINDOW)) {
            auto current = getOverviewWindowToShow(Desktop::focusState()->window());
            if (!current || current->m_monitor != MONITOR || !shouldShowOverviewWindow(current))
                current = MONITOR->m_activeWorkspace ? getOverviewWindowToShow(MONITOR->m_activeWorkspace->getLastFocusedWindow()) : nullptr;
            if (validMapped(current) && shouldShowOverviewWindow(current)) {
                canvas->canvasAdoptFocus(current);
                canvas->followCanvasWindow(current, true, false);
            } else if (entry.savedCamera) {
                canvas->warpCameraOffset(*entry.savedCamera);
            }
        }
        return;
    }
    // The keyboard stays with the window that left fullscreen, not with
    // whatever the reopened canvas had selected.
    auto       keepFocus  = Hyprutils::Utils::CScopeGuard([canvas, WINDOW, FOCUSED] {
        if (!FOCUSED)
            return;
        if (Desktop::focusState()->window() != WINDOW)
            Desktop::focusState()->fullWindowFocus(WINDOW, Desktop::FOCUS_REASON_DESKTOP_STATE_CHANGE);
        canvas->canvasAdoptFocus(WINDOW);
    });
    const auto FULLSCREEN = canvas->canvasScreenToWorld(MONITOR->logicalBox());
    canvasPlaceAfterFullscreen(entry, canvas, WINDOW, MONITOR);
    // It shrinks back from the full screen into its place.
    if (FULLSCREEN)
        animateWindowFrom(WINDOW, *FULLSCREEN);
}

// Where a window that left fullscreen goes on its screen's canvas.
static void canvasPlaceAfterFullscreen(const SCanvasFullscreen& entry, CCanvas* canvas, const PHLWINDOW& WINDOW, const PHLMONITOR& MONITOR) {
    const auto TARGET = WINDOW->layoutTarget();
    if (!TARGET)
        return;
    // Back from fullscreen: an X11 app gets what it asked for meanwhile, on
    // the screen as the canvas shows it.
    if (entry.request) {
        const CBox SCREEN = WINDOW->backend().clientToLogical(*entry.request, MONITOR);
        if (const auto WORLD = canvas->canvasScreenToWorld(SCREEN)) {
            TARGET->rememberFloatingSize(SCREEN.size());
            TARGET->setPositionGlobal(CBox{WORLD->pos(), SCREEN.size()});
            WINDOW->sendWindowSize(true);
        }
        return;
    }
    // Everything else goes back where it was.
    if (entry.before) {
        TARGET->rememberFloatingSize(entry.before->size());
        TARGET->setPositionGlobal(*entry.before);
        WINDOW->sendWindowSize(true);
        return;
    }
    if (canvas->canvasDrawsWindow(WINDOW))
        return;
    // Never drawn before: if it put itself at a screen position meanwhile,
    // while nothing translated it, show it there.
    const auto SCREEN = MONITOR->logicalBox();
    auto       box    = WINDOW->getWindowMainSurfaceBox();
    box.x             = std::clamp(box.x, SCREEN.x, std::max(SCREEN.x, SCREEN.x + SCREEN.width - box.width));
    box.y             = std::clamp(box.y, SCREEN.y, std::max(SCREEN.y, SCREEN.y + SCREEN.height - box.height));
    if (const auto WORLD = canvas->canvasScreenToWorld(box)) {
        TARGET->setPositionGlobal(CBox{WORLD->pos(), box.size()});
        TARGET->warpPositionSize();
    }
}

static void canvasFullscreenCheck(void*) {
    g_canvasFullscreenIdle = nullptr;
    if (g_canvasRestoring)
        return;

    auto pending = std::move(g_canvasFullscreenPending);
    g_canvasFullscreenPending.clear();
    for (const auto& request : pending) {
        const auto WINDOW  = request.window.lock();
        const auto MONITOR = request.monitor.lock();
        if (validMapped(WINDOW) && MONITOR && Fullscreen::controller()->isFullscreen(WINDOW) && !canvasFullscreenWindow(WINDOW))
            canvasFullscreenStepAside(WINDOW, MONITOR);
    }

    std::vector<SCanvasFullscreen> done;
    std::erase_if(g_canvasFullscreen, [&done](const auto& entry) {
        const auto WINDOW  = entry.window.lock();
        const auto MONITOR = entry.monitor.lock();
        const bool OVER    = !validMapped(WINDOW) || !MONITOR || !Fullscreen::controller()->isFullscreen(WINDOW) || WINDOW->m_workspace != MONITOR->m_activeWorkspace;
        if (OVER)
            done.push_back(entry);
        return OVER;
    });
    for (const auto& entry : done)
        canvasFullscreenComeBack(entry);
}

// The canvas turns Hyprland's focus-follows-mouse off (it focuses on its own
// terms). A screen whose canvas stepped aside for a fullscreen window gets it
// back, as your follow_mouse setting says: the pointer moving onto it focuses
// that window. Only coming onto it does, so focus moved by keyboard stays put.
// True: the pointer is on such a screen.
static PHLWINDOWREF g_lastHovered;

static bool canvasFollowMouseOntoFullscreen() {
    if (g_canvasFullscreen.empty() || g_userFollowMouse != 1 || canvases().empty())
        return false;
    const auto POS = g_pInputManager->getMouseCoordsInternal();
    for (const auto& entry : g_canvasFullscreen) {
        const auto WINDOW  = entry.window.lock();
        const auto MONITOR = entry.monitor.lock();
        if (!validMapped(WINDOW) || !MONITOR || !MONITOR->logicalBox().containsPoint(POS))
            continue;
        if (g_lastHovered.lock() != WINDOW) {
            g_lastHovered = WINDOW;
            if (Desktop::focusState()->window() != WINDOW)
                Desktop::focusState()->fullWindowFocus(WINDOW, Desktop::FOCUS_REASON_FFM);
        }
        return true;
    }
    return false;
}

// The same for a screen that has no canvas while another one does. Only when
// the pointer comes onto a window, so focus moved by keyboard stays put.
static void canvasFollowMouseBesideCanvas() {
    if (canvases().empty() || g_userFollowMouse != 1)
        return;
    const auto POS     = g_pInputManager->getMouseCoordsInternal();
    const auto MONITOR = State::monitorState()->query().vec(POS).run();
    if (!MONITOR || canvasForMonitor(MONITOR) || canvasSteppedAside(MONITOR) || g_layoutManager->dragController()->target()) {
        g_lastHovered.reset();
        return;
    }
    // Not a window under a panel or menu, nor while one holds the keyboard.
    Vector2D    local;
    PHLLS       layer;
    const auto& HIT     = Desktop::viewState()->hitTest();
    const bool  COVERED = !g_pInputManager->m_exclusiveKeyboardLSes.empty() || g_pSeatManager->m_seatGrab || HIT.layerPopupSurfaceAt(POS, MONITOR, &local, &layer) ||
        HIT.layerSurfaceAt(POS, &MONITOR->m_layerSurfaceLayers[ZWLR_LAYER_SHELL_V1_LAYER_OVERLAY], &local, &layer) ||
        HIT.layerSurfaceAt(POS, &MONITOR->m_layerSurfaceLayers[ZWLR_LAYER_SHELL_V1_LAYER_TOP], &local, &layer);
    const auto WINDOW = COVERED ? nullptr : HIT.windowAt(POS, Desktop::View::RESERVED_EXTENTS | Desktop::View::INPUT_EXTENTS | Desktop::View::ALLOW_FLOATING);
    if (!validMapped(WINDOW) || g_lastHovered.lock() == WINDOW)
        return;
    g_lastHovered = WINDOW;
    if (Desktop::focusState()->window() != WINDOW)
        Desktop::focusState()->fullWindowFocus(WINDOW, Desktop::FOCUS_REASON_FFM);
}

// Pointer moves, from main.cpp's listener; true: the move is undone.
bool canvasPointerMoved() {
    if (canvasCaptor())
        return false;
    canvasCaptureEnded();
    if (canvasKeepPointerConfined() || canvasKeepPointerOnFullscreen()) {
        g_lastHovered = getOverviewWindowToShow(Desktop::focusState()->window()); // it is on that one
        return true;
    }
    if (!canvasFollowMouseOntoFullscreen())
        canvasFollowMouseBesideCanvas();
    return false;
}

bool canvasKeepPointerOnFullscreen() {
    const auto WINDOW  = getOverviewWindowToShow(Desktop::focusState()->window());
    const auto ENTRY   = std::ranges::find_if(g_canvasFullscreen, [&WINDOW](const auto& entry) { return WINDOW && entry.window.lock() == WINDOW; });
    const auto MONITOR = ENTRY != g_canvasFullscreen.end() ? ENTRY->monitor.lock() : nullptr;
    if (!MONITOR)
        return false;
    if (!canvasCursorHidden())
        return false;
    const auto BOX = MONITOR->logicalBox();
    const auto POS = g_pInputManager->getMouseCoordsInternal();
    if (BOX.containsPoint(POS))
        return false;
    Pointer::pointerController()->warpTo(Vector2D{std::clamp(POS.x, BOX.x, BOX.x + BOX.width - 1.0), std::clamp(POS.y, BOX.y, BOX.y + BOX.height - 1.0)}, true);
    return true;
}

// Opening the canvas on a screen a fullscreen window has to itself (Super+
// Ctrl+G) takes the screen back: the window leaves fullscreen and is on the
// canvas where it was, where it can be seen and picked. Called by main.cpp once that screen's canvas is open.
void canvasReclaimScreen(const PHLMONITOR& monitor) {
    const auto IT = std::ranges::find_if(g_canvasFullscreen, [&monitor](const auto& entry) { return entry.monitor.lock() == monitor; });
    if (IT == g_canvasFullscreen.end())
        return;
    const auto ENTRY  = *IT;
    const auto WINDOW = ENTRY.window.lock();
    g_canvasFullscreen.erase(IT);
    auto* canvas = canvasOf(canvasForMonitor(monitor));
    if (!canvas || !validMapped(WINDOW) || !Fullscreen::controller()->isFullscreen(WINDOW))
        return;
    g_canvasFullscreenApplying = true;
    Fullscreen::controller()->setFullscreenMode(WINDOW, Fullscreen::FSMODE_NONE, Fullscreen::FSMODE_NONE);
    g_canvasFullscreenApplying = false;
    canvasPlaceAfterFullscreen(ENTRY, canvas, WINDOW, monitor);
}

// While the focused screen's canvas has stepped aside, no canvas is the
// active one: focus and keys there are the fullscreen window's.
bool canvasSteppedAside(const PHLMONITOR& monitor) {
    return monitor && std::ranges::any_of(g_canvasFullscreen, [&monitor](const auto& entry) { return entry.monitor.lock() == monitor; });
}

// Window and workspace events, from main.cpp.
void canvasFullscreenEvent(PHLWINDOW window) {
    if (g_canvasFullscreenApplying || g_canvasRestoring)
        return;
    window = getOverviewWindowToShow(window);
    if (window && Fullscreen::controller()->isFullscreen(window) && shouldShowOverviewWindow(window)) {
        if (const auto MONITOR = canvasScreenOf(window))
            g_canvasFullscreenPending.push_back({window, MONITOR});
    }
    if (g_canvasFullscreenPending.empty() && g_canvasFullscreen.empty())
        return;
    if (!g_canvasFullscreenIdle && g_pCompositor)
        g_canvasFullscreenIdle = wl_event_loop_add_idle(g_pCompositor->m_wlEventLoop, canvasFullscreenCheck, nullptr);
}

void canvasFullscreenReset() {
    if (g_canvasFullscreenIdle)
        wl_event_source_remove(g_canvasFullscreenIdle);
    g_canvasFullscreenIdle = nullptr;
    g_canvasFullscreenPending.clear();
    g_canvasFullscreen.clear();
    g_canvasWindowedBox.clear();
}
