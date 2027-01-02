#include "canvas/Internal.hpp"

// Games that capture the mouse to look around (a locked pointer). Hyprland holds
// the pointer at the window's real position, which on a canvas is not where the
// window is drawn, so the canvas says where it is held. Movement reaches the game
// as usual, and nothing on the canvas reacts to the mouse meanwhile.

static PHLWINDOWREF            g_captor; // whose point this is
static std::optional<Vector2D> g_point;  // where the pointer was when it was captured
static bool                    g_taken = false;

// While searching and dragging the mouse is the canvas's.
static bool canvasNeedsMouse() {
    return Hyprhome::Navigator::isOpen() || g_pointerGrabOverview;
}

PHLWINDOW canvasCaptor() {
    if (canvases().empty() || !g_pInputManager->isLocked() || sessionLocked())
        return nullptr;
    // A lock only holds for the window with the keyboard focus.
    const auto WINDOW = getOverviewWindowToShow(Desktop::focusState()->window());
    if (!shouldShowOverviewWindow(WINDOW))
        return nullptr;
    if (canvasNeedsMouse()) {
        canvasTakeMouse(); // a change of focus locked it again
        return nullptr;
    }
    return WINDOW;
}

void canvasCaptureEnded() {
    g_point.reset();
}

// Where the pointer is held: where it was, on the part of the window in view.
static Vector2D capturePoint(const PHLWINDOW& window) {
    if (!g_point || g_captor.lock() != window) {
        g_captor = window;
        g_point  = g_pInputManager->getMouseCoordsInternal();
        setCanvasCursor("");
    }
    for (const auto& overview : canvases()) {
        const auto* CANVAS  = canvasOf(overview);
        const auto  MONITOR = CANVAS ? CANVAS->canvasMonitor() : nullptr;
        if (!MONITOR || !CANVAS->shouldShowOverviewWindow(window))
            continue;
        const auto SHOWN = CANVAS->canvasDrawnGlobalBox(window).intersection(MONITOR->logicalBox());
        if (SHOWN.width > 4 && SHOWN.height > 4)
            return Vector2D{std::clamp(g_point->x, SHOWN.x + 1, SHOWN.x + SHOWN.width - 2), std::clamp(g_point->y, SHOWN.y + 1, SHOWN.y + SHOWN.height - 2)};
    }
    return *g_point;
}

// Hyprland asks where a lock holds the pointer (hooked).
std::optional<Vector2D> canvasLockPosition(void* constraintPtr) {
    if (canvases().empty())
        return std::nullopt;
    const auto SURFACE = sc<CPointerConstraint*>(constraintPtr)->owner();
    const auto OWNER   = SURFACE && SURFACE->view() ? Desktop::View::CWindow::fromView(SURFACE->view()) : nullptr;
    const auto WINDOW  = getOverviewWindowToShow(OWNER ? OWNER : Desktop::focusState()->window());
    if (!shouldShowOverviewWindow(WINDOW))
        return std::nullopt;
    return canvasNeedsMouse() ? g_pInputManager->getMouseCoordsInternal() : capturePoint(WINDOW);
}

// A window the canvas doesn't draw, like a fullscreen game on a screen of its
// own, may keep the pointer to itself. Hyprland puts the pointer back after we
// have seen the movement, which is too late: for a moment it is over a canvas or
// another window, and that would get it. So it is put back here, first.
bool canvasKeepPointerConfined() {
    if (canvases().empty() || sessionLocked() || canvasNeedsMouse())
        return false;
    const auto SURFACE = Desktop::View::CWLSurface::fromResource(g_pSeatManager->m_state.pointerFocus.lock());
    const auto OWNER   = SURFACE && SURFACE->view() ? Desktop::View::CWindow::fromView(SURFACE->view()) : nullptr;
    if (!OWNER || shouldShowOverviewWindow(OWNER))
        return false;
    return g_pInputManager->pointerConstraints().apply(Time::millis(Time::steadyNow()), g_pInputManager->getMouseCoordsInternal());
}

void canvasTakeMouse() {
    if (!g_pInputManager->isLocked())
        return;
    g_taken = true;
    g_pInputManager->unconstrainMouse();
}

void canvasGiveMouseBack() {
    if (std::exchange(g_taken, false))
        g_pInputManager->pointerConstraints().refresh(true);
}
