#include "canvas/Internal.hpp"

// Popups fade in and out on Hyprland's animation timer, which asks for a
// redraw of the popup's real box; on the canvas that box may be on no monitor
// at all, and the fade would freeze part-way. While a popup this canvas draws
// is fading, keep asking for frames. (A timer rather than a callback on the
// popup, so nothing of the plugin is left inside Hyprland's objects.)
wl_event_source* g_popupFadeTimer = nullptr;

// Where a canvas window's popups must stay: the screen as the canvas that
// shows the window draws it (minus bars), in the real coordinates the popup
// positioner works in. That canvas is the one under the pointer when it draws
// the window (a right click happens there), else any that draws it.
std::optional<CBox> canvasPopupConstraint(const PHLWINDOW& window) {
    const auto       CURSOR = g_pInputManager->getMouseCoordsInternal();
    CScrollOverview* chosen = nullptr;
    for (const auto& overview : scrollOverviews()) {
        auto* canvas = canvasOf(overview);
        if (!canvas || !canvas->canvasDrawsWindow(window))
            continue;
        if (const auto MONITOR = canvas->canvasMonitor(); MONITOR && MONITOR->logicalBox().containsPoint(CURSOR)) {
            chosen = canvas;
            break;
        }
        if (!chosen)
            chosen = canvas;
    }
    const auto MONITOR = chosen ? chosen->canvasMonitor() : nullptr;
    return MONITOR ? chosen->canvasScreenToWorld(MONITOR->logicalBoxMinusReserved()) : std::nullopt;
}

// Hyprland keeps a popup inside the monitor that holds its window's real
// position, but the canvas draws the window somewhere else. Keep it inside the
// screen as the canvas shows it.
bool canvasRepositionPopup(Desktop::View::CPopup* popup) {
    if (!popup || !popup->m_backend || popup->m_windowOwner.expired())
        return false;
    const auto CONSTRAINT = canvasPopupConstraint(popup->m_windowOwner.lock());
    if (!CONSTRAINT)
        return false;
    popup->m_backend->applyPositioning(*CONSTRAINT, popup->t1ParentCoords());
    return true;
}

// Whether any popup of the window is fading in or out.
static bool popupTreeFading(const PHLWINDOW& window) {
    if (!window || window->backend().isX11() || !window->popupHead())
        return false;
    bool fading = false;
    window->popupHead()->breadthfirst(
        [&fading](SP<Desktop::View::CPopup> popup, void*) {
            if (popup && popup->m_alpha.get(Desktop::View::POPUP_ALPHA_FADE)->isBeingAnimated())
                fading = true;
        },
        nullptr);
    return fading;
}

static int popupFadeTick(void*) {
    for (const auto& overview : scrollOverviews()) {
        if (auto* canvas = canvasOf(overview))
            canvas->damage();
    }
    return 0;
}

bool CScrollOverview::canvasPopupFading() const {
    for (const auto& window : Desktop::windowState()->windows()) {
        if (window && canvasDrawsWindow(window) && popupTreeFading(window))
            return true;
    }
    return false;
}

void schedulePopupFadeFrame() {
    if (!g_popupFadeTimer && g_pCompositor)
        g_popupFadeTimer = wl_event_loop_add_timer(g_pCompositor->m_wlEventLoop, popupFadeTick, nullptr);
    if (g_popupFadeTimer)
        wl_event_source_timer_update(g_popupFadeTimer, 4);
}
