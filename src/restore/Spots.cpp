#include "canvas/Internal.hpp"

// What the login restore needs from the layout. While an app is still
// starting, an invisible window of the restore program keeps its place (a
// spot). Once the app's window opens the two trade places, so nothing else
// moves. Should the program quit, its spots close like any other window.

// Windows that took a spot's place. One that closes again soon was a startup
// window: the spot then takes the place back until the real window comes.
struct SFilledSpot {
    PHLWINDOWREF window, spot;
};
static std::vector<SFilledSpot> g_filledSpots;

bool isRestoreSpot(const PHLWINDOW& window) {
    return window && window->metadata().appID() == "hyprhome-spot";
}

static PHLWINDOW windowAt(const std::string& address) {
    const auto& WINDOWS = Desktop::windowState()->windows();
    const auto  IT      = std::ranges::find_if(WINDOWS, [&address](const auto& w) { return w && std::format("0x{:x}", rc<uintptr_t>(w.get())) == address; });
    return IT == WINDOWS.end() || !validMapped(*IT) || !(*IT)->layoutTarget() ? nullptr : *IT;
}

// Where a window belongs: a canvas can show it elsewhere.
static PHLWORKSPACE homeOf(const PHLWINDOW& window) {
    const auto SAVED = g_canvasNativeLayout.find(window->metadata().stableID());
    return SAVED != g_canvasNativeLayout.end() ? SAVED->second.workspace.lock() : window->m_workspace;
}

static bool layoutIsBusy() {
    return g_canvasRestoring || g_pointerGrabOverview || g_canvasHandedDrag || g_layoutManager->dragController()->target();
}

// "(r 1.2 0xaddress (d 1 0xaddress 0xaddress))": r puts the second beside the
// first, d below it.
static std::optional<SCanvasTile> readTile(std::istringstream& in, std::vector<PHLWINDOW>& windows, int depth = 0) {
    std::string word;
    if (depth > 64 || !(in >> word))
        return {};
    if (!word.starts_with('(')) {
        const auto WINDOW = windowAt(word);
        if (!WINDOW)
            return {};
        windows.push_back(WINDOW);
        return SCanvasTile{.window = WINDOW->metadata().stableID()};
    }
    SCanvasTile tile{.splitTop = word == "(d"};
    if (!(in >> tile.ratio) || !std::isfinite(tile.ratio))
        return {};
    for (int i = 0; i < 2; ++i) {
        auto child = readTile(in, windows, depth + 1);
        if (!child)
            return {};
        tile.children.push_back(std::move(*child));
    }
    return in >> word && word == ")" ? std::optional{tile} : std::nullopt;
}

// Splits the workspace of these windows the given way.
bool canvasTile(const std::string& args) {
    if (layoutIsBusy())
        return false;
    std::istringstream     in{args};
    std::vector<PHLWINDOW> windows;
    const auto             TILE = readTile(in, windows);
    if (!TILE)
        return false;
    const auto WORKSPACE = homeOf(windows.front());
    if (std::ranges::any_of(windows, [&WORKSPACE](const auto& w) { return homeOf(w) != WORKSPACE; }) || !canvasTilingOf(WORKSPACE))
        return false;
    setCanvasTiling(WORKSPACE, *TILE);
    return true;
}

static void exchange(SCanvasTile& tile, uint64_t a, uint64_t b) {
    tile.window = tile.window == a ? b : tile.window == b ? a : tile.window;
    for (auto& child : tile.children)
        exchange(child, a, b);
}

static bool trade(const PHLWINDOW& window, const PHLWINDOW& other) {
    if (window == other || layoutIsBusy() || Fullscreen::controller()->isFullscreen(window) || Fullscreen::controller()->isFullscreen(other))
        return false;
    const auto FROM = homeOf(window), TO = homeOf(other);
    if (!valid(FROM) || !valid(TO))
        return false;
    auto tilingFrom = canvasTilingOf(FROM), tilingTo = canvasTilingOf(TO);
    if (!tilingTo)
        return false;

    const auto FOCUSED = Desktop::focusState()->window();
    const auto A = window->metadata().stableID(), B = other->metadata().stableID();
    if (FROM != TO && (!canvasRehome(window, TO) || !canvasRehome(other, FROM)))
        return false;
    exchange(*tilingTo, A, B);
    setCanvasTiling(TO, *tilingTo);
    if (FROM != TO && tilingFrom) {
        exchange(*tilingFrom, A, B);
        setCanvasTiling(FROM, *tilingFrom);
    }
    for (const auto& w : {window, other}) {
        if (const auto TARGET = w->layoutTarget())
            TARGET->warpPositionSize();
    }
    if (validMapped(FOCUSED) && Desktop::focusState()->window() != FOCUSED && !isRestoreSpot(FOCUSED))
        Desktop::focusState()->fullWindowFocus(FOCUSED, Desktop::FOCUS_REASON_DESKTOP_STATE_CHANGE);
    return true;
}

// "<window> <window>": each gets the place of the other.
bool canvasTrade(const std::string& args) {
    std::istringstream in{args};
    std::string        a, b;
    in >> a >> b;
    const auto WINDOW = windowAt(a), OTHER = windowAt(b);
    if (!WINDOW || !OTHER || !trade(WINDOW, OTHER))
        return false;
    if (isRestoreSpot(OTHER)) {
        std::erase_if(g_filledSpots, [&](const auto& entry) { return !entry.window || !entry.spot || entry.window == WINDOW || entry.spot == OTHER; });
        g_filledSpots.push_back({WINDOW, OTHER});
    }
    return true;
}

void canvasRefillSpot(const PHLWINDOW& closing) {
    const auto IT = std::ranges::find_if(g_filledSpots, [&closing](const auto& entry) { return entry.window == closing; });
    if (IT == g_filledSpots.end())
        return;
    const auto SPOT = IT->spot.lock();
    g_filledSpots.erase(IT);
    if (validMapped(SPOT) && SPOT->layoutTarget() && closing->layoutTarget())
        trade(closing, SPOT);
}

// Apps started by the restore open their window out of sight, and the program
// brings it to its place at once. Without the program (it quit, or crashed)
// nobody would, so such a window comes to the workspace you are looking at.
static wl_event_source* g_rescueIdle = nullptr;

static void rescueParked(void*) {
    g_rescueIdle = nullptr;
    const std::vector<PHLWINDOW> WINDOWS{Desktop::windowState()->windows().begin(), Desktop::windowState()->windows().end()};
    if (std::ranges::any_of(WINDOWS, [](const auto& w) { return validMapped(w) && isRestoreSpot(w); }))
        return;
    for (const auto& window : WINDOWS) {
        if (!validMapped(window) || !window->m_workspace || window->m_workspace->m_name != "special:hyprhome-restore")
            continue;
        const auto FOCUSED = Desktop::focusState()->monitor();
        const auto MONITOR = FOCUSED ? FOCUSED : window->m_monitor.lock();
        if (MONITOR && MONITOR->m_activeWorkspace)
            moveCanvasWindowToWorkspace(window, MONITOR->m_activeWorkspace);
    }
}

void scheduleParkedRescue() {
    if (!g_rescueIdle)
        g_rescueIdle = wl_event_loop_add_idle(g_pCompositor->m_wlEventLoop, rescueParked, nullptr);
}

void cancelParkedRescue() {
    if (g_rescueIdle)
        wl_event_source_remove(g_rescueIdle);
    g_rescueIdle = nullptr;
}
