#include "canvas/Internal.hpp"
#include "hyprland/Hooks.hpp"
#include "input/Gesture.hpp"
#include "PluginVersion.hpp"

#include <hyprland/src/ipc/s1/S1.hpp>
#include <hyprland/src/managers/input/trackpad/TrackpadGestures.hpp>

static SP<IPC::Socket1::SCommand> g_stateCommand;

// Do NOT change this function.
APICALL EXPORT std::string PLUGIN_API_VERSION() {
    return HYPRLAND_API_VERSION;
}

APICALL EXPORT PLUGIN_DESCRIPTION_INFO PLUGIN_INIT(HANDLE handle) {
    SCROLLOVERVIEW_HANDLE = handle;

    const std::string HASH        = __hyprland_api_get_hash();
    const std::string CLIENT_HASH = __hyprland_api_get_client_hash();

    if (HASH != CLIENT_HASH) {
        // The usual cause: Hyprland was updated after this build.
        notifyFailure("this build is for a different Hyprland version (Hyprland was probably updated). Rebuild it: run scripts/install.sh in the "
                      "Phantomat source folder");
        throw std::runtime_error("[he] Version mismatch");
    }

    createHooks();

    static auto P                   = Event::bus()->m_events.render.pre.listen([](PHLMONITOR monitor) {
        if (const auto overview = scrollOverviewForMonitor(monitor))
            overview->onPreRender();
    });
    static auto HUDSTAGE            = Event::bus()->m_events.render.stage.listen([](Event::SRenderStageEvent event) {
        if (event.stage == RENDER_LAST_MOMENT)
            SpatialOverview::BarrelShader::applyPendingHud();
    });
    const auto  dropMonitorOverview = [](PHLMONITOR monitor) {
        g_overviewMonitorTeardown = true;
        unregisterScrollOverviewForMonitor(monitor);
        g_overviewMonitorTeardown = false;
    };
    static auto MONITORREMOVED   = Event::bus()->m_events.monitor.removed.listen(dropMonitorOverview);
    static auto MONITORDESTROYED = Event::bus()->m_events.monitor.destroyMon.listen(dropMonitorOverview);

    static auto RESTOREDWINDOW = Event::bus()->m_events.window.open.listen([](PHLWINDOW window) {
        if (g_unloading)
            return;
        scheduleParkedRescue();
        canvasPlaceX11Menu(window);
    });

    // Fullscreen on the canvas: only the screen showing the window steps
    // aside, and comes back after (canvas/Fullscreen.cpp).
    static auto CANVASFULLSCREEN          = Event::bus()->m_events.window.fullscreen.listen([](PHLWINDOW window) {
        if (!g_unloading)
            canvasFullscreenEvent(window);
    });
    static auto CANVASFULLSCREENCLOSE     = Event::bus()->m_events.window.close.listen([](PHLWINDOW window) {
        if (!g_unloading) {
            canvasRefillSpot(window);
            scheduleParkedRescue();
            canvasFullscreenEvent(nullptr);
        }
    });
    static auto CANVASFULLSCREENMOVE      = Event::bus()->m_events.window.moveToWorkspace.listen([](PHLWINDOW, PHLWORKSPACE) {
        if (!g_unloading)
            canvasFullscreenEvent(nullptr);
    });
    static auto CANVASFULLSCREENWORKSPACE = Event::bus()->m_events.workspace.active.listen([](PHLWORKSPACE) {
        if (!g_unloading)
            canvasFullscreenEvent(nullptr);
    });
    // Screens given to a fullscreen window: a game hiding its cursor keeps
    // the pointer on its screen, and the pointer moving onto one focuses its
    // window. Registered before any canvas, so the canvases see the pointer
    // where it stays.
    static auto CANVASFULLSCREENPOINTER = Event::bus()->m_events.input.mouse.move.listen([](Vector2D, Event::SCallbackInfo& info) {
        if (!g_unloading && canvasPointerMoved())
            info.cancelled = true;
    });

    // Recency for the navigator is tracked for the whole session, not only
    // while the canvas is open, so "recent first" means what it says.
    static auto NAVIGATORFOCUS = Event::bus()->m_events.window.active.listen([](PHLWINDOW window, Desktop::eFocusReason) { SpatialOverview::Navigator::noteFocus(window); });
    static auto NAVIGATORCLOSE = Event::bus()->m_events.window.close.listen([](PHLWINDOW window) { SpatialOverview::Navigator::forget(window); });
    SpatialOverview::Navigator::noteFocus(Desktop::focusState()->window());
    SpatialOverview::Navigator::setDamageCallback([] {
        if (const auto overview = activeScrollOverview())
            overview->damage();
    });

    // hyprctl spatialoverview: the canvases' state as JSON, for scripts and tests.
    g_stateCommand = HyprlandAPI::registerHyprCtlCommand(SCROLLOVERVIEW_HANDLE,
                                                         IPC::Socket1::SCommand{
                                                             .name    = "spatialoverview",
                                                             .match   = IPC::Socket1::COMMAND_MATCH_EXACT,
                                                             .handler = [](const IPC::Socket1::SRequest&) -> IPC::Socket1::SResponse { return canvasStateJson(); },
                                                         });

    registerActions();
    registerGestures();
    ScrollOverview::Config::registerConfig();

    return {"spatialoverview", "Phantomat: a zoomable, infinite-canvas window manager for Hyprland", "Kaolti, yayuuu, Vaxry", SCROLLOVERVIEW_VERSION};
}

APICALL EXPORT void PLUGIN_EXIT() {
    cancelPendingActions();
    cancelRestoreStart();
    cancelParkedRescue();
    if (g_pHyprRenderer)
        Render::IHyprRenderer::currentPass(g_pHyprRenderer->context()).removeAllOfType("CScrollOverviewPassElement");

    g_unloading = true;
    if (g_stateCommand)
        HyprlandAPI::unregisterHyprCtlCommand(SCROLLOVERVIEW_HANDLE, g_stateCommand);
    g_stateCommand.reset();
    canvasFullscreenReset();
    clearScrollOverviews();
    disableScrollOverviewHooks();
    canvasReleaseX11Windows();

    disarmCanvasTimers();
    SpatialOverview::Navigator::shutdown();
    if (const auto OPENGL = g_pHyprRenderer ? g_pHyprRenderer->glBackend() : WP<Render::GL::CHyprOpenGLImpl>{})
        OPENGL->makeEGLCurrent();
    SpatialOverview::BarrelShader::discardPendingHud();
    SpatialOverview::Hud::shutdown();

    if (g_pTrackpadGestures)
        g_pTrackpadGestures->clearGestures();

    HyprlandAPI::reloadConfig(); // re-adds built-in gestures cleared above
}
