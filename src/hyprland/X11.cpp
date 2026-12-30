#include "canvas/Internal.hpp"

// X11 apps position their own windows and menus, so they have to be told where
// the canvas draws them.

static std::unordered_map<const Desktop::View::CWindow*, SX11Sync> g_x11Sync;

static SP<CXWaylandSurface> x11SurfaceOf(const PHLWINDOW& window) {
    if (!window || !window->backend().isX11())
        return nullptr;
    const auto* x11 = dynamic_cast<const Desktop::View::CX11Backend*>(&window->backend());
    return x11 ? x11->m_xwaylandSurface.lock() : nullptr;
}

SP<CXWaylandSurface> canvasX11SurfaceForXID(uint32_t xid) {
    for (const auto& window : Desktop::windowState()->windows()) {
        if (const auto SURF = x11SurfaceOf(window); SURF && SURF->m_xID == xid)
            return SURF;
    }
    return nullptr;
}

static bool canvasManagesX11(const PHLWINDOW& window) {
    return window && window->backend().isX11() && !window->backend().traits().overrideRedirect && x11SurfaceOf(window) && shouldShowOverviewWindow(window) &&
        !windowIsPinned(window);
}

SX11Sync* x11Sync(const PHLWINDOW& window, bool create) {
    auto it = g_x11Sync.find(window.get());
    if (it != g_x11Sync.end() && it->second.window.lock() != window) {
        g_x11Sync.erase(it); // a new window at a reused address
        it = g_x11Sync.end();
    }
    if (it == g_x11Sync.end()) {
        if (!create)
            return nullptr;
        it = g_x11Sync.emplace(window.get(), SX11Sync{.window = window}).first;
    }
    return &it->second;
}

static std::optional<Vector2D> canvasX11DrawnPosition(const PHLWINDOW& window) {
    const auto*      SYNC   = x11Sync(window, false);
    const auto       OWNER  = SYNC ? SYNC->owner.lock() : nullptr;
    CScrollOverview* chosen = nullptr;
    double           best   = 0.0;
    for (const auto& overview : scrollOverviews()) {
        auto* canvas = canvasOf(overview);
        if (!canvas || !canvas->canvasAtRestZoom())
            continue;
        const auto BOX = canvas->canvasDrawnGlobalBox(window);
        if (BOX.empty())
            continue;
        if (OWNER && canvas->canvasMonitor() == OWNER) {
            chosen = canvas;
            break;
        }
        const auto VISIBLE = BOX.intersection(canvas->canvasMonitor()->logicalBox());
        if (VISIBLE.width * VISIBLE.height > best) {
            best   = VISIBLE.width * VISIBLE.height;
            chosen = canvas;
        }
    }
    if (!chosen)
        return std::nullopt;
    const auto POS = g_pXWaylandManager->waylandToXWaylandCoords(chosen->canvasDrawnGlobalBox(window).pos(), chosen->canvasMonitor());
    return Vector2D{std::round(POS.x), std::round(POS.y)};
}

void CScrollOverview::canvasClaimX11Window(const PHLWINDOW& window) {
    const auto MONITOR = pMonitor.lock();
    if (!MONITOR || !canvasManagesX11(window))
        return;
    auto* sync = x11Sync(window, true);
    if (sync->owner.lock() == MONITOR)
        return;
    sync->owner = MONITOR;
    window->sendWindowSize(true);
}

// Hyprland is about to tell an X11 window where it is (hooked).
CBox canvasX11Configure(void* surface, const CBox& box) {
    PHLWINDOW window;
    for (const auto& w : Desktop::windowState()->windows()) {
        if (x11SurfaceOf(w).get() == surface) {
            window = w;
            break;
        }
    }
    if (!canvasManagesX11(window))
        return box;
    const auto DRAWN = canvasX11DrawnPosition(window);
    if (!DRAWN) {
        // Not shown 1:1 anywhere (zoomed out, or off screen): the app keeps
        // the position it last had. Jumping to the real one, which is often
        // on no monitor, or to a zoomed-out spot would have it change
        // monitors, and a game its resolution, as the camera moves.
        auto* sync = x11Sync(window, false);
        if (!sync || !sync->valid)
            return box;
        sync->offset = sync->sent - box.pos();
        return CBox{sync->sent, box.size()};
    }
    auto* sync   = x11Sync(window, true);
    sync->sent   = *DRAWN;
    sync->offset = *DRAWN - box.pos();
    sync->valid  = true;
    return CBox{*DRAWN, box.size()};
}

// An X11 app asks to be put somewhere, in the coordinates it was given (hooked).
CBox canvasX11Request(void* windowPtr, CBox box) {
    const auto* WINDOW = sc<Desktop::View::CWindow*>(windowPtr);
    // Hyprland ignores what a fullscreen window asks for, and a game leaving
    // fullscreen asks for its windowed size before it is out. Keep it for
    // when its screen's canvas is back.
    for (auto& entry : g_canvasFullscreen) {
        if (entry.window.lock().get() == WINDOW) {
            entry.request = box;
            return box;
        }
    }
    const auto IT = WINDOW ? g_x11Sync.find(WINDOW) : g_x11Sync.end();
    if (IT == g_x11Sync.end() || !IT->second.valid || IT->second.window.lock().get() != WINDOW || !canvasManagesX11(IT->second.window.lock()))
        return box;
    // A game going borderless fullscreen first asks to cover its monitor
    // exactly: that is the screen it means (see canvasScreenOf).
    const auto SYNCED = IT->second.window.lock();
    const CBox SCREEN = SYNCED->backend().clientToLogical(box, SYNCED->m_monitor.lock());
    IT->second.covers.reset();
    for (const auto& monitor : State::monitorState()->monitors()) {
        const auto MONITORBOX = monitor ? monitor->logicalBox() : CBox{};
        if (monitor && std::abs(SCREEN.x - MONITORBOX.x) < 1.5 && std::abs(SCREEN.y - MONITORBOX.y) < 1.5 && std::abs(SCREEN.width - MONITORBOX.width) < 1.5 &&
            std::abs(SCREEN.height - MONITORBOX.height) < 1.5)
            IT->second.covers = monitor;
    }
    box.x -= IT->second.offset.x;
    box.y -= IT->second.offset.y;
    return box;
}

// After the camera moves, X11 windows are told where they now are.
void canvasResyncX11Windows() {
    for (const auto& window : Desktop::windowState()->windows()) {
        if (!canvasManagesX11(window))
            continue;
        const auto DRAWN = canvasX11DrawnPosition(window);
        if (!DRAWN)
            continue;
        const auto* SYNC = x11Sync(window, false);
        if (SYNC && SYNC->valid && SYNC->sent.distanceSq(*DRAWN) < 0.25)
            continue;
        window->sendWindowSize(true);
    }
}

// With the canvas gone, X11 windows report their real positions again.
void canvasReleaseX11Windows() {
    std::vector<PHLWINDOW> windows;
    for (const auto& [_, sync] : g_x11Sync) {
        if (const auto WINDOW = sync.window.lock(); validMapped(WINDOW))
            windows.push_back(WINDOW);
    }
    g_x11Sync.clear();
    for (const auto& window : windows)
        window->sendWindowSize(true);
}
