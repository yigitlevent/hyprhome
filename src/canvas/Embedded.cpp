#include "canvas/Internal.hpp"

#include <csignal>
#include <hyprland/src/xwayland/XWayland.hpp>

// An X11 app can show another app inside its window: Godot does it with the game
// you run from its editor. The game is a window of its own that the editor keeps
// moving to the right spot, and cuts off where the X server has no screen. So on a
// canvas the two are one: the inner window stays where the outer one put it, goes
// where that goes, and the outer one is told a place that is entirely on a screen
// and doesn't change as the camera moves.

struct SEmbedded {
    PHLWINDOWREF window;
    PHLWINDOWREF host;
    Vector2D     offset; // from the host's corner
};
static std::vector<SEmbedded> g_embedded;

// Hosts stay hosts while the inner app runs: they unmap its window for a moment
// when they think it doesn't fit.
struct SEmbedHost {
    PHLWINDOWREF window;
    pid_t        app = 0;
    Vector2D     told; // where it is told it is, as if there were no canvas
};
static std::vector<SEmbedHost> g_hosts;

static Vector2D knownPosition(const PHLWINDOW& window) {
    const auto SURF = x11SurfaceOf(window);
    return SURF ? g_pXWaylandManager->xwaylandToWaylandCoords(SURF->m_geometry.pos()) : Vector2D{};
}

// The window this one is embedded in.
PHLWINDOW canvasEmbedHost(const PHLWINDOW& window) {
    const auto SURF = x11SurfaceOf(window);
    if (!SURF || isX11Menu(window) || !SURF->m_parent || !std::ranges::contains(SURF->m_atoms, HYPRATOMS["_NET_WM_WINDOW_TYPE_UTILITY"]))
        return nullptr;
    const auto HOST = canvasX11WindowOf(SURF->m_parent.lock());
    // A palette or dialog of the app itself is a window like any other.
    return validMapped(HOST) && HOST != window && HOST->backend().pid() != window->backend().pid() ? HOST : nullptr;
}

PHLWINDOW canvasWholeWindow(const PHLWINDOW& window) {
    const auto HOST = canvasEmbedHost(window);
    return HOST ? HOST : window;
}

static CBox screensBox() {
    CBox all;
    for (const auto& monitor : State::monitorState()->monitors()) {
        const auto BOX = monitor->logicalBox();
        if (all.empty()) {
            all = BOX;
            continue;
        }
        const Vector2D END{std::max(all.x + all.w, BOX.x + BOX.w), std::max(all.y + all.h, BOX.y + BOX.h)};
        all.x = std::min(all.x, BOX.x);
        all.y = std::min(all.y, BOX.y);
        all.w = END.x - all.x;
        all.h = END.y - all.y;
    }
    return all;
}

// Where a host is told it is.
std::optional<Vector2D> canvasHostPosition(const PHLWINDOW& window) {
    std::erase_if(g_hosts, [](const auto& host) { return !validMapped(host.window.lock()) || (host.app > 0 && kill(host.app, 0) != 0); });
    const auto IT = std::ranges::find_if(g_hosts, [&window](const auto& host) { return host.window == window; });
    if (IT == g_hosts.end())
        return std::nullopt;
    const auto SIZE    = window->sizeAnimation()->goal();
    const auto MONITOR = window->m_monitor.lock();
    auto       screen  = MONITOR ? MONITOR->logicalBox() : screensBox();
    if (SIZE.x > screen.w || SIZE.y > screen.h)
        screen = screensBox();
    return Vector2D{std::clamp(IT->told.x, screen.x, std::max(screen.x, screen.x + screen.w - SIZE.x)),
                    std::clamp(IT->told.y, screen.y, std::max(screen.y, screen.y + screen.h - SIZE.y))};
}

static SEmbedded* embedded(const PHLWINDOW& window) {
    const auto IT = std::ranges::find_if(g_embedded, [&window](const auto& entry) { return entry.window == window; });
    return IT != g_embedded.end() ? &*IT : nullptr;
}

// Takes note of an embedded window; false if it isn't one.
bool canvasNoteEmbedded(const PHLWINDOW& window) {
    const auto HOST = canvasEmbedHost(window);
    if (!HOST)
        return false;
    if (std::ranges::none_of(g_hosts, [&HOST](const auto& host) { return host.window == HOST; }))
        g_hosts.push_back({.window = HOST, .app = window->backend().pid(), .told = knownPosition(HOST)});
    if (auto* entry = embedded(window)) {
        entry->host = HOST;
        return true;
    }
    // Both know their place from the X server, so it is right between them.
    g_embedded.push_back({.window = window, .host = HOST, .offset = knownPosition(window) - knownPosition(HOST)});
    if (shouldShowOverviewWindow(HOST))
        HOST->sendWindowSize(true);
    canvasPlaceEmbedded();
    return true;
}

// The host puts the inner window somewhere: where that is from its own corner.
std::optional<CBox> canvasEmbeddedRequest(const PHLWINDOW& window, const CBox& box) {
    if (canvases().empty() || !validMapped(window) || !canvasNoteEmbedded(window))
        return std::nullopt;
    auto*      entry = embedded(window);
    const auto HOST  = entry ? entry->host.lock() : nullptr;
    if (!shouldShowOverviewWindow(HOST))
        return std::nullopt;
    entry->offset = box.pos() - knownPosition(HOST);
    return CBox{HOST->positionAnimation()->value() + entry->offset, box.size()};
}

// Where an embedded window is told it is.
std::optional<Vector2D> canvasEmbeddedPosition(const PHLWINDOW& window) {
    const auto* ENTRY = embedded(window);
    const auto  HOST  = ENTRY ? ENTRY->host.lock() : nullptr;
    if (!shouldShowOverviewWindow(HOST))
        return std::nullopt;
    return knownPosition(HOST) + ENTRY->offset;
}

// Before every frame: the inner windows go where the outer ones are.
void canvasPlaceEmbedded() {
    std::erase_if(g_embedded, [](const auto& entry) { return !validMapped(entry.window.lock()) || !validMapped(entry.host.lock()); });
    if (canvases().empty())
        return;
    for (const auto& entry : std::vector<SEmbedded>{g_embedded}) {
        const auto WINDOW = entry.window.lock(), HOST = entry.host.lock();
        if (!validMapped(WINDOW) || !shouldShowOverviewWindow(HOST) || !valid(HOST->m_workspace) || Fullscreen::controller()->isFullscreen(WINDOW))
            continue;
        if (WINDOW->m_workspace != HOST->m_workspace)
            moveCanvasWindowToWorkspace(WINDOW, HOST->m_workspace);
        if (!WINDOW->layoutTarget() || (!WINDOW->layoutTarget()->floating() && !setCanvasFloating(WINDOW, true)))
            continue;
        const auto     TARGET = WINDOW->layoutTarget();
        const Vector2D PLACE  = HOST->positionAnimation()->value() + entry.offset;
        if (TARGET->position().pos().distanceSq(PLACE) > 0.01) {
            TARGET->setPositionGlobal(CBox{PLACE, TARGET->position().size()});
            TARGET->warpPositionSize();
        }
        const auto& WINDOWS = Desktop::windowState()->windows();
        if (std::ranges::find(WINDOWS, WINDOW) < std::ranges::find(WINDOWS, HOST))
            Desktop::windowState()->raise(WINDOW);
    }
}

// The windows inside this one, each with its box in the host's drawn box.
std::vector<std::pair<PHLWINDOW, CBox>> canvasEmbeddedIn(const PHLWINDOW& host, const CBox& drawn) {
    std::vector<std::pair<PHLWINDOW, CBox>> inside;
    const auto                              SIZE = host ? host->sizeAnimation()->value() : Vector2D{};
    if (SIZE.x < 1)
        return inside;
    for (const auto& entry : g_embedded) {
        const auto WINDOW = entry.window.lock();
        if (entry.host.lock() == host && shouldShowOverviewWindow(WINDOW))
            inside.emplace_back(WINDOW, CBox{drawn.pos() + entry.offset * (drawn.w / SIZE.x), WINDOW->sizeAnimation()->value() * (drawn.w / SIZE.x)});
    }
    return inside;
}

void canvasForgetEmbedded() {
    g_embedded.clear();
    g_hosts.clear();
}
