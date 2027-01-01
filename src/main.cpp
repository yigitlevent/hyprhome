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
    HYPRHOME_HANDLE = handle;

    const std::string HASH        = __hyprland_api_get_hash();
    const std::string CLIENT_HASH = __hyprland_api_get_client_hash();

    if (HASH != CLIENT_HASH) {
        // The usual cause: Hyprland was updated after this build.
        notifyFailure("this build is for a different Hyprland version (Hyprland was probably updated). Run install.sh in the hyprhome "
                      "folder again");
        throw std::runtime_error("[he] Version mismatch");
    }

    createHooks();

    static auto P                   = Event::bus()->m_events.render.pre.listen([](PHLMONITOR monitor) {
        if (const auto overview = canvasForMonitor(monitor))
            overview->onPreRender();
    });
    static auto HUDSTAGE            = Event::bus()->m_events.render.stage.listen([](Event::SRenderStageEvent event) {
        if (event.stage == RENDER_LAST_MOMENT)
            Hyprhome::BarrelShader::applyPendingHud();
    });
    const auto  dropMonitorOverview = [](PHLMONITOR monitor) {
        g_overviewMonitorTeardown = true;
        unregisterCanvasForMonitor(monitor);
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
    static auto NAVIGATORFOCUS = Event::bus()->m_events.window.active.listen([](PHLWINDOW window, Desktop::eFocusReason) { Hyprhome::Navigator::noteFocus(window); });
    static auto NAVIGATORCLOSE = Event::bus()->m_events.window.close.listen([](PHLWINDOW window) { Hyprhome::Navigator::forget(window); });
    Hyprhome::Navigator::noteFocus(Desktop::focusState()->window());
    Hyprhome::Navigator::setDamageCallback([] {
        if (const auto overview = activeCanvas())
            overview->damage();
    });

    // hyprctl hyprhome: the canvases' state as JSON, for scripts and tests, and
    // the settings for a bar.
    g_stateCommand = HyprlandAPI::registerHyprCtlCommand(HYPRHOME_HANDLE,
                                                         IPC::Socket1::SCommand{
                                                             .name    = "hyprhome",
                                                             .match   = IPC::Socket1::COMMAND_MATCH_PREFIX,
                                                             .handler = [](const IPC::Socket1::SRequest& request) -> IPC::Socket1::SResponse { return canvasCommand(request.command); },
                                                         });

    registerActions();
    registerGestures();
    Hyprhome::Config::registerConfig();

    return {"hyprhome", "A zoomable canvas for every monitor, and your windows back after login", "yigitlevent, Kaolti, yayuuu, Vaxry", HYPRHOME_VERSION};
}

APICALL EXPORT void PLUGIN_EXIT() {
    cancelPendingActions();
    cancelRestoreStart();
    cancelParkedRescue();
    if (g_pHyprRenderer)
        Render::IHyprRenderer::currentPass(g_pHyprRenderer->context()).removeAllOfType("CCanvasPassElement");

    g_unloading = true;
    if (g_stateCommand)
        HyprlandAPI::unregisterHyprCtlCommand(HYPRHOME_HANDLE, g_stateCommand);
    g_stateCommand.reset();
    canvasFullscreenReset();
    clearCanvases();
    disableCanvasHooks();
    canvasReleaseX11Windows();

    disarmCanvasTimers();
    Hyprhome::Navigator::shutdown();
    if (const auto OPENGL = g_pHyprRenderer ? g_pHyprRenderer->glBackend() : WP<Render::GL::CHyprOpenGLImpl>{})
        OPENGL->makeEGLCurrent();
    Hyprhome::BarrelShader::discardPendingHud();
    Hyprhome::Hud::shutdown();

    if (g_pTrackpadGestures)
        g_pTrackpadGestures->clearGestures();

    HyprlandAPI::reloadConfig(); // re-adds built-in gestures cleared above
}
