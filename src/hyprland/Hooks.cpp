#include "canvas/Internal.hpp"
#include "hyprland/Hooks.hpp"

#include <hyprland/src/desktop/state/ViewHitTester.hpp>
#include <hyprland/src/render/ElementRenderer.hpp>
#include <hyprland/src/xwayland/XWayland.hpp>

// The places where the canvas steps into Hyprland. They are only active while
// a canvas is open, except where noted.

static CFunctionHook* g_pScrollRenderWorkspaceHook = nullptr;
static CFunctionHook* g_pScrollAddDamageHookA      = nullptr;
static CFunctionHook* g_pScrollAddDamageHookB      = nullptr;
static CFunctionHook* g_pScrollDamageSurfaceHook   = nullptr;
static CFunctionHook* g_pScrollScheduleFrameHook   = nullptr;
static CFunctionHook* g_pScrollSendFrameEventsHook = nullptr;
static CFunctionHook* g_pScrollSurfaceFrameHook    = nullptr;
static CFunctionHook* g_pScrollDrawTexHook         = nullptr;
static CFunctionHook* g_pScrollElementDrawTexHook  = nullptr;
static CFunctionHook* g_pPopupRepositionHook       = nullptr;
static CFunctionHook* g_pBeginDragTargetHook       = nullptr;
static CFunctionHook* g_pVisibleOnMonitorHook      = nullptr;
static CFunctionHook* g_pWindowAtHook              = nullptr;
static CFunctionHook* g_pX11ConfigureHook          = nullptr;
static CFunctionHook* g_pWarpCursorHook            = nullptr;
static CFunctionHook* g_pX11ConfigureRequestHook   = nullptr;
static CFunctionHook* g_pLockPositionHook          = nullptr;
static CFunctionHook* g_pX11ClientMessageHook      = nullptr;

typedef void (*origRenderWorkspace)(void*, Render::CRenderContext&, PHLMONITOR, PHLWORKSPACE, const Time::steady_tp&, const CBox&);
typedef void (*origAddDamageA)(void*, const CBox&);
typedef void (*origAddDamageB)(void*, const pixman_region32_t*);
typedef void (*origDamageSurface)(void*, SP<CWLSurfaceResource>, double, double, double);
typedef void (*origScheduleFrame)(void*, Aquamarine::IOutput::scheduleFrameReason);
typedef void (*origSendFrameEventsToWorkspace)(void*, PHLMONITOR, PHLWORKSPACE, const Time::steady_tp&);
typedef void (*origSurfaceFrame)(void*, const Time::steady_tp&);
typedef void (*origDrawTex)(void*, Render::CRenderContext&, WP<CTexPassElement>, const CRegion&);
typedef void (*origElementDrawTex)(void*, Render::CRenderContext&, WP<CTexPassElement>, const CRegion&);

bool                 renderingOverview = false;
static bool          damageFromSurface = false;
static PHLMONITORREF renderingOverviewMonitor;
static bool          g_canvasHooksActive = false;

void notifyFailure(const std::string& reason) {
    HyprlandAPI::addNotification(HYPRHOME_HANDLE, "[hyprhome] Failure in initialization: " + reason, CHyprColor{1.0, 0.2, 0.2, 1.0}, 5000);
}

bool ensureCanvasHooks() {
    if (g_canvasHooksActive)
        return true;

    bool success = g_pScrollRenderWorkspaceHook->hook();
    success      = success && g_pScrollScheduleFrameHook->hook();
    success      = success && g_pScrollDamageSurfaceHook->hook();
    success      = success && g_pScrollSendFrameEventsHook->hook();
    success      = success && g_pScrollSurfaceFrameHook->hook();
    success      = success && g_pScrollAddDamageHookA->hook();
    success      = success && g_pScrollAddDamageHookB->hook();
    success      = success && g_pScrollDrawTexHook->hook();
    success      = success && g_pScrollElementDrawTexHook->hook();
    success      = success && g_pPopupRepositionHook->hook();
    success      = success && g_pBeginDragTargetHook->hook();
    success      = success && g_pVisibleOnMonitorHook->hook();
    success      = success && g_pWindowAtHook->hook();
    success      = success && g_pX11ConfigureHook->hook();
    success      = success && g_pWarpCursorHook->hook();
    success      = success && g_pX11ConfigureRequestHook->hook();
    success      = success && g_pLockPositionHook->hook();

    if (!success) {
        disableCanvasHooks();
        notifyFailure("Failed enabling overview hooks (is other overview plugin enabled?)");
        return false;
    }

    g_canvasHooksActive = true;
    return true;
}

void disableCanvasHooks() {
    if (g_pLockPositionHook)
        g_pLockPositionHook->unhook();
    if (g_pX11ConfigureRequestHook)
        g_pX11ConfigureRequestHook->unhook();
    if (g_pWarpCursorHook)
        g_pWarpCursorHook->unhook();
    if (g_pX11ConfigureHook)
        g_pX11ConfigureHook->unhook();
    if (g_pBeginDragTargetHook)
        g_pBeginDragTargetHook->unhook();
    if (g_pVisibleOnMonitorHook)
        g_pVisibleOnMonitorHook->unhook();
    if (g_pWindowAtHook)
        g_pWindowAtHook->unhook();
    if (g_pPopupRepositionHook)
        g_pPopupRepositionHook->unhook();
    if (g_pScrollElementDrawTexHook)
        g_pScrollElementDrawTexHook->unhook();
    if (g_pScrollDrawTexHook)
        g_pScrollDrawTexHook->unhook();
    if (g_pScrollAddDamageHookB)
        g_pScrollAddDamageHookB->unhook();
    if (g_pScrollAddDamageHookA)
        g_pScrollAddDamageHookA->unhook();
    if (g_pScrollSurfaceFrameHook)
        g_pScrollSurfaceFrameHook->unhook();
    if (g_pScrollSendFrameEventsHook)
        g_pScrollSendFrameEventsHook->unhook();
    if (g_pScrollDamageSurfaceHook)
        g_pScrollDamageSurfaceHook->unhook();
    if (g_pScrollScheduleFrameHook)
        g_pScrollScheduleFrameHook->unhook();
    if (g_pScrollRenderWorkspaceHook)
        g_pScrollRenderWorkspaceHook->unhook();

    g_canvasHooksActive = false;
}

static void hkScheduleFrame(void* thisptr, Aquamarine::IOutput::scheduleFrameReason reason) {
    const auto OVERVIEW = canvasForMonitor(sc<Monitor::CMonitor*>(thisptr)->m_self.lock());
    if (OVERVIEW) {
        using enum Aquamarine::IOutput::scheduleFrameReason;

        const bool THROTTLEDREASON = reason == AQ_SCHEDULE_UNKNOWN || reason == AQ_SCHEDULE_CLIENT_UNKNOWN || reason == AQ_SCHEDULE_NEEDS_FRAME ||
            reason == AQ_SCHEDULE_RENDER_MONITOR || reason == AQ_SCHEDULE_DAMAGE;

        if (THROTTLEDREASON && !OVERVIEW->blockDamageReporting && !OVERVIEW->shouldAllowRealtimePreviewSchedule())
            return;
    }

    rc<origScheduleFrame>(g_pScrollScheduleFrameHook->m_original)(thisptr, reason);
}

//
static void hkRenderWorkspace(void* thisptr, Render::CRenderContext& ctx, PHLMONITOR pMonitor, PHLWORKSPACE pWorkspace, const Time::steady_tp& now, const CBox& geometry) {
    const auto OVERVIEW = canvasForMonitor(pMonitor);
    if (!OVERVIEW || renderingOverview)
        rc<origRenderWorkspace>(g_pScrollRenderWorkspaceHook->m_original)(thisptr, ctx, pMonitor, pWorkspace, now, geometry);
    else {
        const bool PREVRENDERINGOVERVIEW = renderingOverview;
        const auto PREVRENDERINGMONITOR  = renderingOverviewMonitor;
        const auto PREVOVERVIEW          = g_activeCanvas;
        renderingOverview                = true;
        renderingOverviewMonitor         = pMonitor;
        g_activeCanvas                   = OVERVIEW;
        OVERVIEW->render();
        g_activeCanvas           = PREVOVERVIEW;
        renderingOverviewMonitor = PREVRENDERINGMONITOR;
        renderingOverview        = PREVRENDERINGOVERVIEW;
    }
}

static void hkDamageSurface(void* thisptr, SP<CWLSurfaceResource> surface, double x, double y, double scale) {
    const bool HANDLED = canvases().empty() || std::ranges::any_of(canvases(), [](const auto& overview) { return overview && overview->blockDamageReporting; }) ||
        std::ranges::all_of(canvases(), [&surface](const auto& overview) { return !overview || overview->shouldHandleSurfaceDamage(surface); });
    if (HANDLED) {
        const bool PREVDAMAGEFROMSURFACE = damageFromSurface;
        damageFromSurface                = !canvases().empty();
        rc<origDamageSurface>(g_pScrollDamageSurfaceHook->m_original)(thisptr, surface, x, y, scale);
        damageFromSurface = PREVDAMAGEFROMSURFACE;
    }
}

static void hkSendFrameEventsToWorkspace(void* thisptr, PHLMONITOR monitor, PHLWORKSPACE workspace, const Time::steady_tp& now) {
    if (canvasForMonitor(monitor))
        return;

    rc<origSendFrameEventsToWorkspace>(g_pScrollSendFrameEventsHook->m_original)(thisptr, monitor, workspace, now);
}

static void hkSurfaceFrame(void* thisptr, const Time::steady_tp& now) {
    const auto SURFACE = sc<CWLSurfaceResource*>(thisptr)->m_self.lock();

    if (std::ranges::any_of(canvases(), [&SURFACE, &now](const auto& overview) { return overview && !overview->shouldAllowSurfaceFrame(SURFACE, now); }))
        return;

    rc<origSurfaceFrame>(g_pScrollSurfaceFrameHook->m_original)(thisptr, now);
}

static void hkDrawTex(void* thisptr, Render::CRenderContext& ctx, WP<CTexPassElement> element, const CRegion& damage) {
    if (!renderingOverview || !element || !g_pHyprRenderer) {
        rc<origDrawTex>(g_pScrollDrawTexHook->m_original)(thisptr, ctx, element, damage);
        return;
    }

    auto& renderModif = ctx.m_data.renderModif;
    if (!renderModif.enabled || renderModif.modifs.empty()) {
        rc<origDrawTex>(g_pScrollDrawTexHook->m_original)(thisptr, ctx, element, damage);
        return;
    }

    // Hyprland applies renderModif to the texture box, but its texture path
    // consumes clipRegion and clipBox as already-transformed framebuffer
    // coordinates. Keep those masks attached to camera-transformed surfaces.
    const auto previousElementClipRegion = element->m_data.clipRegion.copy();
    const auto previousElementClipBox    = element->m_data.clipBox;

    auto transformedDamage = damage.copy();
    if (ctx.m_data.currentWindow && element->m_data.surface) {
        // The backing workspace's visibility calculation may expose only the
        // part of a window that intersected its original monitor. Canvas mode
        // deliberately renders that window elsewhere, so use the complete
        // transformed surface as its authoritative clip and damage region.
        auto transformedSurfaceBox = element->m_data.box;
        renderModif.applyToBox(transformedSurfaceBox);
        transformedSurfaceBox.round();
        element->m_data.clipRegion = CRegion{transformedSurfaceBox};
        element->m_data.clipBox    = {};
        ctx.m_data.clipBox         = {};
        transformedDamage          = CRegion{transformedSurfaceBox};
    } else {
        if (!element->m_data.clipRegion.empty())
            renderModif.applyToRegion(element->m_data.clipRegion);
        if (!element->m_data.clipBox.empty())
            renderModif.applyToBox(element->m_data.clipBox);
        else if (!ctx.m_data.clipBox.empty())
            renderModif.applyToBox(ctx.m_data.clipBox);
    }

    rc<origDrawTex>(g_pScrollDrawTexHook->m_original)(thisptr, ctx, element, transformedDamage);

    element->m_data.clipRegion = previousElementClipRegion;
    element->m_data.clipBox    = previousElementClipBox;
}

static void hkElementDrawTex(void* thisptr, Render::CRenderContext& ctx, WP<CTexPassElement> element, const CRegion& damage) {
    if (!renderingOverview || !element || !g_pHyprRenderer) {
        rc<origElementDrawTex>(g_pScrollElementDrawTexHook->m_original)(thisptr, ctx, element, damage);
        return;
    }

    auto& renderModif = ctx.m_data.renderModif;
    if (!renderModif.enabled || renderModif.modifs.empty() || !ctx.m_data.currentWindow || !element->m_data.surface) {
        rc<origElementDrawTex>(g_pScrollElementDrawTexHook->m_original)(thisptr, ctx, element, damage);
        return;
    }

    // SurfacePassElement and the blur path both inspect the texture box before
    // CGLElementRenderer::draw (and therefore hkDrawTex) is reached. A window
    // shown through another monitor's canvas camera can otherwise be rejected
    // at its source coordinates, leaving only plugin-rendered decorations.
    // Materialize the camera transform for this texture while it passes through
    // that early stage, then suppress the later transform to avoid applying it
    // twice. All queued element state is restored synchronously afterwards.
    const auto previousRenderModif       = renderModif;
    const auto previousElementBox        = element->m_data.box;
    const auto previousElementClipRegion = element->m_data.clipRegion.copy();
    const auto previousElementClipBox    = element->m_data.clipBox;
    const auto previousRendererClipBox   = ctx.m_data.clipBox;

    renderModif.applyToBox(element->m_data.box);
    element->m_data.box.round();
    if (!element->m_data.clipRegion.empty())
        renderModif.applyToRegion(element->m_data.clipRegion);
    if (!element->m_data.clipBox.empty())
        renderModif.applyToBox(element->m_data.clipBox);

    const CRegion transformedDamage{element->m_data.box};
    ctx.m_data.clipBox = {};
    renderModif        = {};

    rc<origElementDrawTex>(g_pScrollElementDrawTexHook->m_original)(thisptr, ctx, element, transformedDamage);

    renderModif                = previousRenderModif;
    element->m_data.box        = previousElementBox;
    element->m_data.clipRegion = previousElementClipRegion;
    element->m_data.clipBox    = previousElementClipBox;
    ctx.m_data.clipBox         = previousRendererClipBox;
}

// Title-bar drags of apps that draw their own (xdg move/resize requests) run
// as canvas drags; see CCanvas::beginClientWindowGesture. Hyprland
// inlines the request handlers, so the drag start is where to catch them.
typedef void (*origBeginDragTarget)(void*, SP<Layout::ITarget>, eMouseBindMode, std::optional<Layout::eRectCorner>, bool);
static void hkBeginDragTarget(void* thisptr, SP<Layout::ITarget> target, eMouseBindMode mode, std::optional<Layout::eRectCorner> edge, bool exclusiveGrab) {
    if (target && target->window()) {
        const bool MOVE   = mode == MBIND_MOVE;
        const bool RESIZE = mode == MBIND_RESIZE && edge && *edge != Layout::CORNER_NONE;
        if ((MOVE || RESIZE) && canvasTakeClientWindowGesture(target->window(), RESIZE ? edge : std::nullopt))
            return;
    }
    rc<origBeginDragTarget>(g_pBeginDragTargetHook->m_original)(thisptr, target, mode, edge, exclusiveGrab);
}

// Canvas windows stay off screens that have no canvas: see
// canvasWindowBleedsOnto.
typedef bool (*origVisibleOnMonitor)(Desktop::View::CWindowPresentation*, PHLMONITOR);
static bool hkVisibleOnMonitor(Desktop::View::CWindowPresentation* thisptr, PHLMONITOR monitor) {
    if (!canvases().empty() && canvasWindowBleedsOnto(thisptr->m_window.m_self.lock(), monitor))
        return false;
    return rc<origVisibleOnMonitor>(g_pVisibleOnMonitorHook->m_original)(thisptr, monitor);
}

typedef PHLWINDOW (*origWindowAt)(const Desktop::CViewHitTester*, const Vector2D&, uint16_t, PHLWINDOW);
static PHLWINDOW hkWindowAt(const Desktop::CViewHitTester* thisptr, const Vector2D& pos, uint16_t properties, PHLWINDOW ignore) {
    const auto WINDOW = rc<origWindowAt>(g_pWindowAtHook->m_original)(thisptr, pos, properties, ignore);
    if (!WINDOW || canvases().empty())
        return WINDOW;
    const auto MONITOR = State::monitorState()->query().vec(pos).run();
    if (!canvasWindowBleedsOnto(WINDOW, MONITOR) || !MONITOR->m_activeWorkspace)
        return WINDOW;
    // What is really there: only windows of the screen's own workspace.
    return thisptr->windowAtWorkspace(pos, MONITOR->m_activeWorkspace, properties, ignore);
}

// X11 windows report where the canvas draws them; see canvasX11Configure.
typedef void (*origX11Configure)(void*, const CBox&);
static void hkX11Configure(void* thisptr, const CBox& box) {
    rc<origX11Configure>(g_pX11ConfigureHook->m_original)(thisptr, canvasX11Configure(thisptr, box));
}

// Focusing a window moves the pointer to it, and gives the monitor there the
// focus even with that turned off. A canvas window is often seen on another
// monitor than the one its position is on.
typedef void (*origWarpCursor)(void*, bool);
static void hkWarpCursor(void* thisptr, bool force) {
    const auto WINDOW = sc<Desktop::View::CWindow*>(thisptr)->m_self.lock();
    for (const auto& overview : canvases()) {
        if (const auto* CANVAS = canvasOf(overview); CANVAS && !CANVAS->isClosing() && CANVAS->shouldShowOverviewWindow(WINDOW))
            return;
    }
    rc<origWarpCursor>(g_pWarpCursorHook->m_original)(thisptr, force);
}

typedef void (*origX11ConfigureRequest)(void*, const CBox&);
static void hkX11ConfigureRequest(void* thisptr, const CBox& box) {
    rc<origX11ConfigureRequest>(g_pX11ConfigureRequestHook->m_original)(thisptr, canvasX11Request(thisptr, box));
}

// A captured pointer is held where the canvas draws the window; see
// input/Capture.cpp.
typedef Vector2D (*origLockPosition)(void*);
static Vector2D hkLockPosition(void* thisptr) {
    const auto POSITION = canvasLockPosition(thisptr);
    return POSITION ? *POSITION : rc<origLockPosition>(g_pLockPositionHook->m_original)(thisptr);
}

// Hyprland re-applies an X11 app's last fullscreen request on every
// _NET_WM_STATE message, including ones about something else: a game
// flashing for attention when combat starts would drop out of the fullscreen
// the user chose with SUPER + F. Only messages about fullscreen may change it.
// (Not tied to the canvas: always hooked.)
typedef void (*origX11ClientMessage)(void*, xcb_client_message_event_t*);
static void hkX11ClientMessage(void* thisptr, xcb_client_message_event_t* e) {
    const auto CALL       = [&] { rc<origX11ClientMessage>(g_pX11ClientMessageHook->m_original)(thisptr, e); };
    const auto NETWMSTATE = HYPRATOMS.find("_NET_WM_STATE");
    const auto FULLSCREEN = HYPRATOMS.find("_NET_WM_STATE_FULLSCREEN");
    if (!e || e->format != 32 || NETWMSTATE == HYPRATOMS.end() || FULLSCREEN == HYPRATOMS.end() || !FULLSCREEN->second || e->type != NETWMSTATE->second ||
        e->data.data32[1] == FULLSCREEN->second || e->data.data32[2] == FULLSCREEN->second)
        return CALL();

    SP<CXWaylandSurface> surface = canvasX11SurfaceForXID(e->window);
    if (!surface)
        return CALL();

    const auto REQUESTED = surface->m_state.requestsFullscreen;
    surface->m_state.requestsFullscreen.reset();
    CALL();
    surface->m_state.requestsFullscreen = REQUESTED;
}

typedef void (*origPopupReposition)(void*);
static void hkPopupReposition(void* thisptr) {
    if (!canvasRepositionPopup(rc<Desktop::View::CPopup*>(thisptr)))
        rc<origPopupReposition>(g_pPopupRepositionHook->m_original)(thisptr);
}

static void hkAddDamageA(void* thisptr, const CBox& box) {
    const auto PMONITOR = sc<Monitor::CMonitor*>(thisptr);
    const auto OVERVIEW = canvasForMonitor(PMONITOR->m_self.lock());

    if (OVERVIEW && renderingOverviewMonitor.lock() == PMONITOR->m_self.lock() && !damageFromSurface && OVERVIEW->shouldSuppressRenderDamage()) {
        return;
    }

    if (!OVERVIEW || OVERVIEW->blockDamageReporting || damageFromSurface) {
        rc<origAddDamageA>(g_pScrollAddDamageHookA->m_original)(thisptr, box);
        return;
    }

    OVERVIEW->onDamageReported();
    rc<origAddDamageA>(g_pScrollAddDamageHookA->m_original)(thisptr, box);
}

static void hkAddDamageB(void* thisptr, const pixman_region32_t* rg) {
    const auto PMONITOR = sc<Monitor::CMonitor*>(thisptr);
    const auto OVERVIEW = canvasForMonitor(PMONITOR->m_self.lock());

    if (OVERVIEW && renderingOverviewMonitor.lock() == PMONITOR->m_self.lock() && !damageFromSurface && OVERVIEW->shouldSuppressRenderDamage()) {
        return;
    }

    if (!OVERVIEW || OVERVIEW->blockDamageReporting || damageFromSurface) {
        rc<origAddDamageB>(g_pScrollAddDamageHookB->m_original)(thisptr, rg);
        return;
    }

    OVERVIEW->onDamageReported();
    rc<origAddDamageB>(g_pScrollAddDamageHookB->m_original)(thisptr, rg);
}

// Helper function to find a function by name and ensure it contains one of the requested substrings in its demangled name (to disambiguate overloads).
static void* findFnOrThrow(const std::string& name, std::initializer_list<std::string_view> demangledNeedles) {
    auto fns = HyprlandAPI::findFunctionsByName(HYPRHOME_HANDLE, name);
    if (fns.empty()) {
        notifyFailure(std::format("no fns for hook {}", name));
        throw std::runtime_error(std::format("[hyprhome] No fns for hook {}", name));
    }

    if (demangledNeedles.size() == 0 || (demangledNeedles.size() == 1 && demangledNeedles.begin()->empty()))
        return fns[0].address;

    std::vector<SFunctionMatch> matches;
    matches.reserve(fns.size());
    for (const auto& fn : fns) {
        for (const auto& needle : demangledNeedles) {
            if (needle.empty() || fn.demangled.find(needle) != std::string::npos) {
                matches.push_back(fn);
                break;
            }
        }
    }

    if (matches.empty()) {
        notifyFailure(std::format("no matching overload for hook {}", name));
        throw std::runtime_error(std::format("[hyprhome] No matching overload for hook {}", name));
    }

    if (matches.size() > 1) {
        notifyFailure(std::format("ambiguous overload for hook {} ({} matches)", name, matches.size()));
        throw std::runtime_error(std::format("[hyprhome] Ambiguous overload for hook {}", name));
    }

    return matches[0].address;
}

void createHooks() {
    g_pScrollRenderWorkspaceHook = HyprlandAPI::createFunctionHook(
        HYPRHOME_HANDLE, findFnOrThrow("renderWorkspace", {"IHyprRenderer::renderWorkspace(Render::CRenderContext&, Hyprutils::Memory::CSharedPointer<Monitor::CMonitor>"}),
        rc<void*>(hkRenderWorkspace));

    g_pScrollScheduleFrameHook = HyprlandAPI::createFunctionHook(
        HYPRHOME_HANDLE, findFnOrThrow("_ZN7Monitor8CMonitor13scheduleFrameEN10Aquamarine7IOutput19scheduleFrameReasonE", {""}), rc<void*>(hkScheduleFrame));

    g_pScrollDamageSurfaceHook = HyprlandAPI::createFunctionHook(
        HYPRHOME_HANDLE, findFnOrThrow("damageSurface", {"CHyprRenderer::damageSurface(", "IHyprRenderer::damageSurface("}), rc<void*>(hkDamageSurface));

    g_pScrollSendFrameEventsHook = HyprlandAPI::createFunctionHook(
        HYPRHOME_HANDLE, findFnOrThrow("sendFrameEventsToWorkspace", {"CHyprRenderer::sendFrameEventsToWorkspace(", "IHyprRenderer::sendFrameEventsToWorkspace("}),
        rc<void*>(hkSendFrameEventsToWorkspace));

    g_pScrollSurfaceFrameHook = HyprlandAPI::createFunctionHook(
        HYPRHOME_HANDLE, findFnOrThrow("_ZN18CWLSurfaceResource5frameERKNSt6chrono10time_pointINS0_3_V212steady_clockENS0_8durationIlSt5ratioILl1ELl1000000000EEEEEE", {""}),
        rc<void*>(hkSurfaceFrame));

    g_pScrollAddDamageHookB = HyprlandAPI::createFunctionHook(HYPRHOME_HANDLE, findFnOrThrow("addDamageEPK15pixman_region32", {"CMonitor::addDamage"}), rc<void*>(hkAddDamageB));

    g_pScrollAddDamageHookA =
        HyprlandAPI::createFunctionHook(HYPRHOME_HANDLE, findFnOrThrow("_ZN7Monitor8CMonitor9addDamageERKN9Hyprutils4Math4CBoxE", {""}), rc<void*>(hkAddDamageA));

    g_pScrollDrawTexHook = HyprlandAPI::createFunctionHook(
        HYPRHOME_HANDLE, findFnOrThrow("draw", {"CGLElementRenderer::draw(Render::CRenderContext&, Hyprutils::Memory::CWeakPointer<CTexPassElement>"}), rc<void*>(hkDrawTex));

    g_pScrollElementDrawTexHook = HyprlandAPI::createFunctionHook(
        HYPRHOME_HANDLE, findFnOrThrow("drawTex", {"IElementRenderer::drawTex(Render::CRenderContext&, Hyprutils::Memory::CWeakPointer<CTexPassElement>"}),
        rc<void*>(hkElementDrawTex));

    g_pBeginDragTargetHook = HyprlandAPI::createFunctionHook(HYPRHOME_HANDLE, findFnOrThrow("beginDragTarget", {"CLayoutManager::beginDragTarget("}), rc<void*>(hkBeginDragTarget));

    g_pVisibleOnMonitorHook =
        HyprlandAPI::createFunctionHook(HYPRHOME_HANDLE, findFnOrThrow("visibleOnMonitor", {"CWindowPresentation::visibleOnMonitor("}), rc<void*>(hkVisibleOnMonitor));
    g_pWindowAtHook = HyprlandAPI::createFunctionHook(HYPRHOME_HANDLE, findFnOrThrow("windowAt", {"CViewHitTester::windowAt("}), rc<void*>(hkWindowAt));

    g_pX11ConfigureHook = HyprlandAPI::createFunctionHook(HYPRHOME_HANDLE, findFnOrThrow("configure", {"CXWaylandSurface::configure("}), rc<void*>(hkX11Configure));
    g_pWarpCursorHook   = HyprlandAPI::createFunctionHook(HYPRHOME_HANDLE, findFnOrThrow("warpCursor", {"CWindow::warpCursor("}), rc<void*>(hkWarpCursor));
    g_pX11ConfigureRequestHook =
        HyprlandAPI::createFunctionHook(HYPRHOME_HANDLE, findFnOrThrow("onConfigureRequest", {"CWindow::onConfigureRequest("}), rc<void*>(hkX11ConfigureRequest));

    g_pLockPositionHook =
        HyprlandAPI::createFunctionHook(HYPRHOME_HANDLE, findFnOrThrow("logicPositionHint", {"CPointerConstraint::logicPositionHint("}), rc<void*>(hkLockPosition));

    g_pX11ClientMessageHook = HyprlandAPI::createFunctionHook(HYPRHOME_HANDLE, findFnOrThrow("handleClientMessage", {"CXWM::handleClientMessage("}), rc<void*>(hkX11ClientMessage));
    if (!g_pX11ClientMessageHook || !g_pX11ClientMessageHook->hook())
        Log::logger->log(Log::WARN, "[hyprhome] could not hook X11 client messages; X11 apps flashing for attention may leave fullscreen");

    // Popups of canvas windows are kept on screen as the canvas shows them.
    g_pPopupRepositionHook = HyprlandAPI::createFunctionHook(HYPRHOME_HANDLE, findFnOrThrow("reposition", {"Desktop::View::CPopup::reposition()"}), rc<void*>(hkPopupReposition));
}
