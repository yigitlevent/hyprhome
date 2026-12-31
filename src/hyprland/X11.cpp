#include "canvas/Internal.hpp"

// X11 apps position their own windows and menus, so they have to be told where
// the canvas draws them.

static std::unordered_map<const Desktop::View::CWindow*, SX11Sync> g_x11Sync;

// A menu that is shown somewhere else than its app put it.
struct SX11Menu {
    PHLWINDOWREF        window;
    Vector2D            shift;
    CHyprSignalListener moved;
};
static std::vector<SX11Menu> g_x11Menus;

SP<CXWaylandSurface> x11SurfaceOf(const PHLWINDOW& window) {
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

PHLWINDOW canvasX11WindowOf(const SP<CXWaylandSurface>& surface) {
    if (!surface)
        return nullptr;
    const auto& WINDOWS = Desktop::windowState()->windows();
    const auto  IT      = std::ranges::find_if(WINDOWS, [&surface](const auto& window) { return x11SurfaceOf(window) == surface; });
    return IT != WINDOWS.end() ? *IT : nullptr;
}

// Menus, tooltips and the like, which X11 apps place on the screen themselves.
bool isX11Menu(const PHLWINDOW& window) {
    return window && window->backend().isX11() && window->backend().traits().overrideRedirect;
}

static bool canvasManagesX11(const PHLWINDOW& window) {
    return window && window->backend().isX11() && !isX11Menu(window) && x11SurfaceOf(window) && shouldShowOverviewWindow(window) && !windowIsPinned(window);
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
    auto fixed = canvasEmbeddedPosition(window);
    if (!fixed)
        fixed = canvasHostPosition(window);
    if (fixed) {
        const auto POS = g_pXWaylandManager->waylandToXWaylandCoords(*fixed);
        return Vector2D{std::round(POS.x), std::round(POS.y)};
    }
    const auto* SYNC   = x11Sync(window, false);
    const auto  OWNER  = SYNC ? SYNC->owner.lock() : nullptr;
    CCanvas*    chosen = nullptr;
    double      best   = 0.0;
    for (const auto& overview : canvases()) {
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

void CCanvas::canvasClaimX11Window(const PHLWINDOW& window) {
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
    // A menu is told the place its app gave it.
    if (window && std::ranges::any_of(g_x11Menus, [&window](const auto& entry) { return entry.window == window; }))
        return CBox{x11SurfaceOf(window)->m_geometry.pos(), box.size()};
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
    if (WINDOW) {
        if (const auto INSIDE = canvasEmbeddedRequest(WINDOW->m_self.lock(), box))
            return *INSIDE;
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

// ---- menus and tooltips

// An app places its menus itself, relative to where it thinks its window is.
// That is wrong while the canvas is zoomed out, or the window is not where the
// app was last told, so the menu is shown next to the window as it is drawn.
static std::optional<Vector2D> canvasX11MenuShift(const PHLWINDOW& menu) {
    const int PID = menu->backend().pid();
    // A submenu goes along with the menu it belongs to.
    for (const auto& other : g_x11Menus) {
        if (const auto WINDOW = other.window.lock(); validMapped(WINDOW) && WINDOW != menu && WINDOW->backend().pid() == PID)
            return other.shift;
    }

    const auto AT      = g_pXWaylandManager->xwaylandToWaylandCoords(x11SurfaceOf(menu)->m_geometry.pos());
    const auto FOCUSED = Desktop::focusState()->window();
    PHLWINDOW  app;
    CBox       known; // where the app thinks its window is
    double     nearest = 0;
    for (const auto& window : Desktop::windowState()->windows()) {
        if (!validMapped(window) || window->backend().pid() != PID || !canvasManagesX11(window))
            continue;
        const auto* SYNC = x11Sync(window, false);
        const auto  BOX  = window->geometricBox(Desktop::View::IGeometric::GEOMETRIC_CURRENT);
        const CBox  HERE{SYNC && SYNC->valid ? g_pXWaylandManager->xwaylandToWaylandCoords(SYNC->sent) : BOX.pos(), BOX.size()};
        const auto  DISTANCE = HERE.closestPoint(AT).distance(AT) + (window == FOCUSED ? 0 : 1);
        if (!app || DISTANCE < nearest) {
            app     = window;
            known   = HERE;
            nearest = DISTANCE;
        }
    }
    if (!app)
        return std::nullopt;

    // The canvas it is used on, else the one it belongs to.
    const auto* SYNC   = x11Sync(app, false);
    const auto  OWNER  = SYNC ? SYNC->owner.lock() : nullptr;
    auto*       canvas = canvasOf(canvasForMonitor(OWNER ? OWNER : app->m_monitor.lock()));
    const auto  DRAWN  = canvas ? canvas->canvasDrawnGlobalBox(app) : CBox{};
    if (DRAWN.empty() || known.w < 1)
        return std::nullopt;

    const auto SCREEN = canvas->canvasMonitor()->logicalBox();
    const auto SIZE   = menu->geometricBox(Desktop::View::IGeometric::GEOMETRIC_GOAL).size();
    auto       target = DRAWN.pos() + (AT - known.pos()) * (DRAWN.w / known.w);
    target.x          = std::clamp(target.x, SCREEN.x, std::max(SCREEN.x, SCREEN.x + SCREEN.w - SIZE.x));
    target.y          = std::clamp(target.y, SCREEN.y, std::max(SCREEN.y, SCREEN.y + SCREEN.h - SIZE.y));
    return target - AT;
}

static void showX11Menu(const SX11Menu& entry) {
    const auto MENU = entry.window.lock();
    const auto SURF = x11SurfaceOf(MENU);
    if (!validMapped(MENU) || !SURF || !MENU->layoutTarget())
        return;
    // In the layout too, or Hyprland puts it back when it is focused.
    const CBox BOX{g_pXWaylandManager->xwaylandToWaylandCoords(SURF->m_geometry.pos()) + entry.shift, MENU->sizeAnimation()->goal()};
    MENU->layoutTarget()->setPositionGlobal(BOX, Layout::TARGET_UPDATE_NO_CLIENT_CONFIGURE);
    MENU->layoutTarget()->warpPositionSize();
    if (const auto MONITOR = MENU->m_monitor.lock())
        g_pHyprRenderer->damageMonitor(MONITOR);
}

void canvasPlaceX11Menu(const PHLWINDOW& window) {
    std::erase_if(g_x11Menus, [](const auto& entry) { return !validMapped(entry.window.lock()); });
    const auto SURF = x11SurfaceOf(window);
    if (canvases().empty() || !SURF || !isX11Menu(window))
        return;
    const auto SHIFT = canvasX11MenuShift(window);
    if (!SHIFT || SHIFT->distanceSq({}) < 1)
        return;
    auto& entry = g_x11Menus.emplace_back(SX11Menu{.window = window, .shift = *SHIFT});
    // Hyprland puts it back whenever the app moves it.
    entry.moved = SURF->m_events.setGeometry.listen([window = PHLWINDOWREF{window}] {
        const auto IT = std::ranges::find_if(g_x11Menus, [&window](const auto& e) { return e.window == window; });
        if (IT != g_x11Menus.end())
            showX11Menu(*IT);
    });
    showX11Menu(entry);
}

// With the canvas gone, X11 windows report their real positions again.
void canvasReleaseX11Windows() {
    std::vector<PHLWINDOW> windows;
    for (const auto& [_, sync] : g_x11Sync) {
        if (const auto WINDOW = sync.window.lock(); validMapped(WINDOW))
            windows.push_back(WINDOW);
    }
    g_x11Sync.clear();
    canvasForgetEmbedded();
    g_x11Menus.clear();
    for (const auto& window : windows)
        window->sendWindowSize(true);
}
