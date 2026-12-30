#include "canvas/Internal.hpp"
#include "hyprland/Hooks.hpp"

// The actions keys and scripts can run: hl.plugin.<name>.overview, navigate,
// window and canvas.

static std::pair<std::string, std::string> splitOverviewArg(const std::string& arg) {
    const auto FIRST = arg.find_first_not_of(" \t");
    if (FIRST == std::string::npos)
        return {"on", ""};

    const auto SEPARATOR = arg.find_first_of(" \t", FIRST);
    if (SEPARATOR == std::string::npos)
        return {arg.substr(FIRST), ""};

    const auto TARGET = arg.find_first_not_of(" \t", SEPARATOR);
    if (TARGET == std::string::npos)
        return {arg.substr(FIRST, SEPARATOR - FIRST), ""};

    const auto LAST = arg.find_last_not_of(" \t");
    return {arg.substr(FIRST, SEPARATOR - FIRST), arg.substr(TARGET, LAST - TARGET + 1)};
}

static std::vector<PHLMONITOR> overviewTargetMonitors(const std::string& target) {
    if (target == "all")
        return State::monitorState()->monitors();

    if (!target.empty()) {
        const auto& MONITORS = State::monitorState()->monitors();
        const auto  IT       = std::ranges::find_if(MONITORS, [&target](const auto& monitor) { return monitor && monitor->m_name == target; });
        return IT == MONITORS.end() ? std::vector<PHLMONITOR>{} : std::vector<PHLMONITOR>{*IT};
    }

    const auto MONITOR = Desktop::focusState()->monitor();
    return MONITOR ? std::vector<PHLMONITOR>{MONITOR} : std::vector<PHLMONITOR>{};
}

static SP<IOverview> dispatcherOverview() {
    if (Config::Actions::state() && Config::Actions::state()->m_lastMouseCode != 0)
        return g_pInputManager ? scrollOverviewAt(g_pInputManager->getMouseCoordsInternal()) : SP<IOverview>{};

    return activeScrollOverview();
}

bool openCanvasOverview(PHLMONITOR monitor) {
    if (!monitor || scrollOverviewForMonitor(monitor))
        return true;

    if (!ensureScrollOverviewHooks())
        return false;

    const bool PREVRENDERINGOVERVIEW = renderingOverview;
    renderingOverview                = true;
    auto overview                    = makeShared<CScrollOverview>(monitor->m_activeWorkspace, false, monitor);
    registerScrollOverview(overview);
    renderingOverview = PREVRENDERINGOVERVIEW;
    canvasReclaimScreen(monitor);
    return true;
}

static SDispatchResult onOverviewDispatcher(std::string arg) {
    const auto [ACTION, TARGET] = splitOverviewArg(arg);

    const auto ACTIVE = dispatcherOverview();

    if (ACTIVE && ACTIVE->m_isSwiping)
        return {.success = false, .error = "already swiping"};

    if (ACTION == "off" || ACTION == "close" || ACTION == "disable") {
        if (TARGET.empty() || TARGET == "all") {
            closeAll();
            return {};
        }

        const auto MONITORS = overviewTargetMonitors(TARGET);
        if (MONITORS.empty())
            return {.success = false, .error = "monitor not found: " + TARGET};
        if (const auto overview = scrollOverviewForMonitor(MONITORS.front()))
            overview->close();
        return {};
    }

    if (ACTION != "toggle" && ACTION != "on" && ACTION != "open" && ACTION != "enable")
        return {.success = false, .error = "invalid arg. expected toggle|open|close [monitor|all]"};

    const auto MONITORS = overviewTargetMonitors(TARGET);
    if (MONITORS.empty())
        return {.success = false, .error = TARGET.empty() ? "no active monitor" : "monitor not found: " + TARGET};

    const bool ALL_OPEN = std::ranges::all_of(MONITORS, [](const auto& monitor) { return !!scrollOverviewForMonitor(monitor); });
    if (ACTION == "toggle" && ALL_OPEN) {
        for (const auto& monitor : MONITORS) {
            if (const auto overview = scrollOverviewForMonitor(monitor)) {
                if (overview->isClosing())
                    overview->reopen();
                else
                    overview->close();
            }
        }
        return {};
    }

    for (const auto& monitor : MONITORS) {
        if (!openCanvasOverview(monitor))
            return {.success = false, .error = "failed enabling overview hooks (is other overview plugin enabled?)"};
    }

    return {};
}

// Moves the focus to the nearest window that way. Fails when the focused screen
// has no canvas, or its canvas has nothing further that way: the key then does
// Hyprland's own focus move, which also crosses to the next screen.
static SDispatchResult onNavigateDispatcher(std::string arg) {
    if (arg != "left" && arg != "right" && arg != "up" && arg != "down")
        return {.success = false, .error = "invalid arg. expected left|right|up|down"};

    const auto OVERVIEW = scrollOverviewForMonitor(Desktop::focusState()->monitor());
    if (!OVERVIEW || OVERVIEW->isClosing())
        return {.success = false, .error = "Open the canvas before using this action"};

    return OVERVIEW->moveSelection(arg) ? SDispatchResult{} : SDispatchResult{.success = false, .error = "No window that way"};
}

static SDispatchResult onWindowDispatcher(std::string arg) {
    const auto OVERVIEW = scrollOverviewAt(g_pInputManager->getMouseCoordsInternal());
    if (!OVERVIEW)
        return {};

    if (arg != "select" && arg != "close")
        return {.success = false, .error = "invalid arg. expected select|close"};

    OVERVIEW->windowDispatcherAction(arg);
    return {};
}

static PHLWINDOWREF                g_flightDeckNativeWindow;
static Fullscreen::SFullscreenMode g_flightDeckPreviousModes;
static bool                        g_flightDeckNativePending = false;
struct SFlightDeckRequest {
    PHLWINDOWREF                window;
    Fullscreen::eFullscreenMode mode;
};
static wl_event_source*                    g_flightDeckIdle = nullptr;
static std::unique_ptr<SFlightDeckRequest> g_flightDeckRequest;

void requestFlightDeckNative(PHLWINDOW window, Fullscreen::eFullscreenMode mode) {
    if (g_flightDeckNativePending)
        return;
    g_flightDeckNativePending = true;
    g_flightDeckRequest       = std::make_unique<SFlightDeckRequest>(window, mode);
    g_flightDeckIdle          = wl_event_loop_add_idle(
        g_pCompositor->m_wlEventLoop,
        [](void*) {
            g_flightDeckIdle   = nullptr;
            const auto request = std::move(g_flightDeckRequest);
            clearScrollOverviews();
            disableScrollOverviewHooks();
            const auto w = request->window.lock();
            if (validMapped(w)) {
                g_flightDeckNativeWindow  = w;
                g_flightDeckPreviousModes = Fullscreen::controller()->getFullscreenModes(w);
                Desktop::focusState()->fullWindowFocus(w, Desktop::FOCUS_REASON_DESKTOP_STATE_CHANGE);
                if (request->mode != Fullscreen::FSMODE_NONE)
                    Fullscreen::controller()->setFullscreenMode(w, request->mode, request->mode);
            }
            g_flightDeckNativePending = false;
        },
        nullptr);
    if (!g_flightDeckIdle) {
        g_flightDeckRequest.reset();
        g_flightDeckNativePending = false;
    }
}

static SDispatchResult onCanvasDispatcher(std::string arg) {
    if (arg == "switch next" || arg == "switch prev") {
        auto* CANVAS = dynamic_cast<CScrollOverview*>(dispatcherOverview().get());
        if (!CANVAS)
            return {.success = false, .error = "Open the canvas before using this action"};
        return CANVAS->switchWindow(arg == "switch next" ? 1 : -1) ? SDispatchResult{} : SDispatchResult{.success = false, .error = "No window to switch to"};
    }
    const auto OVERVIEW = dispatcherOverview();
    auto*      CANVAS   = OVERVIEW ? dynamic_cast<CScrollOverview*>(OVERVIEW.get()) : nullptr;
    if (arg == "restore") {
        if (const auto w = g_flightDeckNativeWindow.lock(); validMapped(w))
            Fullscreen::controller()->setFullscreenMode(w, g_flightDeckPreviousModes.internal, g_flightDeckPreviousModes.client);
        return {};
    }
    if (arg == "native" || arg == "maximize" || arg == "fullscreen") {
        requestFlightDeckNative(Desktop::focusState()->window(),
                                arg == "fullscreen"   ? Fullscreen::FSMODE_FULLSCREEN :
                                    arg == "maximize" ? Fullscreen::FSMODE_MAXIMIZED :
                                                        Fullscreen::FSMODE_NONE);
        return {};
    }
    if (arg == "fill")
        return canvasToggleFill(Desktop::focusState()->window()) ? SDispatchResult{} : SDispatchResult{.success = false, .error = "Open the canvas before using this action"};
    if (arg == "pin")
        return canvasTogglePin(Desktop::focusState()->window()) ? SDispatchResult{} : SDispatchResult{.success = false, .error = "Open the canvas before using this action"};
    // For keys that have nothing to do on the canvas (tiling): succeeds, so
    // canvas_or() bindings skip their fallback, only while a canvas is open.
    if (arg == "noop")
        return std::ranges::any_of(scrollOverviews(), [](const auto& overview) { return overview && !overview->isClosing(); }) ?
            SDispatchResult{} :
            SDispatchResult{.success = false, .error = "Open the canvas before using this action"};
    if (arg.starts_with("tile "))
        return canvasTile(arg.substr(5)) ? SDispatchResult{} : SDispatchResult{.success = false, .error = "tile: these windows can't be split that way"};
    if (arg.starts_with("trade "))
        return canvasTrade(arg.substr(6)) ? SDispatchResult{} : SDispatchResult{.success = false, .error = "trade: <window address> <window address>"};
    if (arg.starts_with("rehome "))
        return canvasRehomeWindow(arg.substr(7)) ? SDispatchResult{} : SDispatchResult{.success = false, .error = "rehome: <window address> <workspace number>"};
    if (!CANVAS)
        return arg == "refresh" ? SDispatchResult{} : SDispatchResult{.success = false, .error = "Open the canvas before using this action"};
    if (arg == "back" || arg == "land" || arg == "frame" || arg == "undo" || arg == "redo" || arg == "fit" || arg == "summon" || arg == "search" || arg == "tune" ||
        arg.starts_with("search ") || arg.starts_with("zoom ") || arg.starts_with("pan ") || arg.starts_with("nudge ") || arg.starts_with("area ") || arg.starts_with("go ") ||
        arg.starts_with("send "))
        return CANVAS->flightDeckAction(arg) ? SDispatchResult{} : SDispatchResult{.success = false, .error = "No matching window, area or undo state"};

    std::istringstream stream{arg};
    std::string        action;
    stream >> action;

    if (action == "refresh") {
        CANVAS->refreshCanvasSettings();
        return {};
    }

    if (action == "scatter") {
        if (!CANVAS->scatterCanvasWindows())
            return {.success = false, .error = CANVAS->canvasPlacementError().empty() ? "canvas scatter failed" : CANVAS->canvasPlacementError()};
        return {};
    }

    if (action == "arrange") {
        if (!CANVAS->arrangeCanvasWindows())
            return {.success = false, .error = CANVAS->canvasPlacementError().empty() ? "canvas arrangement failed" : CANVAS->canvasPlacementError()};
        return {};
    }

    int column = 0;
    int row    = 0;
    stream >> column >> row;
    if ((action != "place" && action != "viewport") || stream.fail())
        return {.success = false, .error = "expected: place <column> <row> | viewport <x> <y> | refresh | arrange | scatter"};

    const bool SUCCESS = action == "place" ? CANVAS->placeWindowOnCanvasCell(column, row) : CANVAS->setCanvasViewport(column, row);
    if (!SUCCESS)
        return {.success = false, .error = CANVAS->canvasPlacementError().empty() ? "canvas action failed" : CANVAS->canvasPlacementError()};

    return {};
}

void registerActions() {
    ScrollOverview::Config::registerDispatcher("overview", ::onOverviewDispatcher);
    ScrollOverview::Config::registerDispatcher("navigate", ::onNavigateDispatcher);
    ScrollOverview::Config::registerDispatcher("window", ::onWindowDispatcher);
    ScrollOverview::Config::registerDispatcher("canvas", ::onCanvasDispatcher);
}

void cancelPendingActions() {
    if (g_flightDeckIdle)
        wl_event_source_remove(g_flightDeckIdle);
    g_flightDeckIdle = nullptr;
    g_flightDeckRequest.reset();
    g_flightDeckNativePending = false;
}
