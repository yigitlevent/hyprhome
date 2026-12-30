#include "canvas/Internal.hpp"

// Decides when the canvas is redrawn and which apps are asked for new frames.

static constexpr std::chrono::milliseconds OVERVIEW_WINDOW_FRAME_INTERVAL = std::chrono::milliseconds(33);

static bool surfaceTreeHasFrameCallbacks(SP<CWLSurfaceResource> surface) {
    if (!surface)
        return false;

    bool hasCallbacks = false;
    surface->breadthfirst(
        [&hasCallbacks](SP<CWLSurfaceResource> child, const Vector2D&, void*) {
            if (!child || child->m_current.callbacks.empty())
                return;

            hasCallbacks = true;
        },
        nullptr);

    return hasCallbacks;
}

static void surfaceTreePresent(SP<CWLSurfaceResource> surface, PHLMONITOR monitor, const Time::steady_tp& now) {
    if (!surface)
        return;

    std::pair<PHLMONITOR, Time::steady_tp> data = {monitor, now};
    surface->breadthfirst(
        [](SP<CWLSurfaceResource> child, const Vector2D&, void* data) {
            if (!child)
                return;

            const auto [MONITOR, NOW] = *sc<std::pair<PHLMONITOR, Time::steady_tp>*>(data);
            child->presentFeedback(NOW, MONITOR, false);
        },
        &data);
}

// Popups are surfaces of their own, outside the window's surface tree. Apps
// animate menus on frame callbacks (Chromium fades them in step by step), so
// a popup that never gets frames stays stuck at its first, faint step.
static void popupTreePresent(const PHLWINDOW& window, PHLMONITOR monitor, const Time::steady_tp& now) {
    if (!window || window->backend().isX11() || !window->popupHead())
        return;
    window->popupHead()->breadthfirst(
        [&monitor, &now](WP<Desktop::View::CPopup> popup, void*) {
            if (popup && popup->mapped() && !popup->inert() && popup->wlSurface() && popup->wlSurface()->resource())
                surfaceTreePresent(popup->wlSurface()->resource(), monitor, now);
        },
        nullptr);
}

static bool windowHasOverviewAnimation(const PHLWINDOW& window) {
    if (!window)
        return false;

    const auto& pres       = window->presentation();
    const bool  borderAnim = pres.m_borderDecoration &&
        ((pres.m_borderDecoration->m_gradient.m_fadeProgress && pres.m_borderDecoration->m_gradient.m_fadeProgress->isBeingAnimated()) ||
         (pres.m_borderDecoration->m_gradient.m_angleProgress && pres.m_borderDecoration->m_gradient.m_angleProgress->isBeingAnimated()));
    const bool shadowAnim = pres.m_shadowDecoration && pres.m_shadowDecoration->m_gradient.m_fadeProgress && pres.m_shadowDecoration->m_gradient.m_fadeProgress->isBeingAnimated();

    return window->positionAnimation()->isBeingAnimated() || window->sizeAnimation()->isBeingAnimated() || window->alpha().isBeingAnimated() || borderAnim ||
        pres.m_dimPercent->isBeingAnimated() || shadowAnim;
}

static bool layerHasOverviewAnimation(const PHLLS& layer) {
    if (!Desktop::View::validMapped(layer))
        return false;

    return layer->positionAnimation()->isBeingAnimated() || layer->sizeAnimation()->isBeingAnimated() || layer->m_alpha.isBeingAnimated();
}

static std::chrono::milliseconds getOverviewIdleFrameInterval() {
    const int fps = std::clamp<int>(ScrollOverview::Config::getValue<int>("misc:render_unfocused_fps"), 1, 240);
    return std::chrono::milliseconds(std::max(1, 1000 / fps));
}

// The canvas that paces a window's frames: the one on the window's own
// monitor if it shows the window, else the first that does. One pacer, so a
// window spanning two monitors isn't asked for frames twice per refresh.
const CScrollOverview* CScrollOverview::canvasFrameOwner(const PHLWINDOW& window) {
    const CScrollOverview* owner = nullptr;
    for (const auto& overview : scrollOverviews()) {
        const auto* CANVAS = canvasOf(overview);
        if (!CANVAS || !CANVAS->canvasDrawsWindow(window))
            continue;
        if (CANVAS->pMonitor.lock() == window->m_monitor.lock())
            return CANVAS;
        if (!owner)
            owner = CANVAS;
    }
    return owner;
}

bool CScrollOverview::canvasDrawsWindow(const PHLWINDOW& window) const {
    const auto MONITOR = pMonitor.lock();
    if (!MONITOR || closing)
        return false;
    const auto BOX = canvasDesktopWindowBox(getOverviewWindowToShow(window));
    return !BOX.empty() && overviewBoxIntersectsMonitor(BOX, MONITOR);
}

bool CScrollOverview::shouldAllowRealtimePreviewFrame() const {
    if (lastRealtimePreviewFrame.time_since_epoch().count() == 0)
        return true;

    return Time::steadyNow() - lastRealtimePreviewFrame >= OVERVIEW_WINDOW_FRAME_INTERVAL;
}

bool CScrollOverview::shouldAllowRealtimePreviewSchedule() {
    if (inputFramePending) {
        inputFramePending = false;
        return true;
    }

    if (selectedWorkspaceFramePending) {
        selectedWorkspaceFramePending = false;
        return true;
    }

    if (closing)
        return true;

    if (scale->isBeingAnimated() || viewOffset->isBeingAnimated())
        return true;

    if (realtimePreviewFrameQueued) {
        scheduleRealtimePreviewFrame();
        return false;
    }

    if (shouldAllowRealtimePreviewFrame()) {
        realtimePreviewFrameQueued = true;
        return true;
    }

    scheduleRealtimePreviewFrame();
    return false;
}

void CScrollOverview::schedulePreviewFrameAfter(std::chrono::milliseconds delay) {
    if (!realtimePreviewTimer)
        return;

    const auto DELAY = std::max<int>(1, sc<int>(delay.count()));
    const auto DUE   = Time::steadyNow() + std::chrono::milliseconds(DELAY);

    if (realtimePreviewTimerArmed && realtimePreviewTimerDue <= DUE)
        return;

    realtimePreviewTimerArmed = true;
    realtimePreviewTimerDue   = DUE;
    wl_event_source_timer_update(realtimePreviewTimer, DELAY);
}

void CScrollOverview::scheduleMinimumPreviewFrame() {
    schedulePreviewFrameAfter(getOverviewIdleFrameInterval());
}

void CScrollOverview::scheduleRealtimePreviewFrame() {
    const auto NOW     = Time::steadyNow();
    const auto ELAPSED = lastRealtimePreviewFrame.time_since_epoch().count() == 0 ? OVERVIEW_WINDOW_FRAME_INTERVAL :
                                                                                    std::chrono::duration_cast<std::chrono::milliseconds>(NOW - lastRealtimePreviewFrame);
    const auto DELAY   = OVERVIEW_WINDOW_FRAME_INTERVAL - std::min(ELAPSED, OVERVIEW_WINDOW_FRAME_INTERVAL);
    schedulePreviewFrameAfter(DELAY);
}

int CScrollOverview::realtimePreviewTimerCallback(void* data) {
    const auto OVERVIEW = sc<CScrollOverview*>(data);
    if (!OVERVIEW)
        return 0;

    OVERVIEW->realtimePreviewTimerArmed  = false;
    OVERVIEW->realtimePreviewTimerDue    = {};
    OVERVIEW->realtimePreviewFrameQueued = false;
    OVERVIEW->damage();
    OVERVIEW->scheduleMinimumPreviewFrame();
    return 0;
}

bool CScrollOverview::shouldSuppressRenderDamage() const {
    const auto MONITOR = pMonitor.lock();
    if (!MONITOR || closing)
        return false;

    if (scale->isBeingAnimated() || viewOffset->isBeingAnimated())
        return false;

    const auto SCALE   = scale->value();
    const auto DRAGGED = getOverviewWindowToShow(dragActiveWindow.lock());

    const auto isVisibleAnimatedWindow = [&](const PHLWINDOW& window) {
        if (!shouldShowOverviewWindow(window) || window == DRAGGED)
            return false;

        const auto WINDOWBOX = getOverviewWindowBox(window, MONITOR, SCALE, viewOffset->value());
        return overviewBoxIntersectsMonitor(WINDOWBOX, MONITOR) && windowHasOverviewAnimation(window);
    };

    for (const auto& windowRef : pinnedFloatingWindows) {
        const auto window = getOverviewWindowToShow(windowRef.lock());
        if (!shouldShowPinnedFloatingOverviewWindow(window) || window->m_monitor != MONITOR)
            continue;

        if (windowHasOverviewAnimation(window))
            return false;
    }

    for (const auto& window : Desktop::windowState()->windows()) {
        if (isVisibleAnimatedWindow(getOverviewWindowToShow(window)))
            return false;
    }

    for (const auto LAYER : {ZWLR_LAYER_SHELL_V1_LAYER_BACKGROUND, ZWLR_LAYER_SHELL_V1_LAYER_BOTTOM}) {
        for (const auto& layerRef : MONITOR->m_layerSurfaceLayers[LAYER]) {
            if (layerHasOverviewAnimation(layerRef.lock()))
                return false;
        }
    }

    return true;
}

void CScrollOverview::sendOverviewFrameCallbacks(const Time::steady_tp& now) {
    const auto MONITOR = pMonitor.lock();
    if (!MONITOR)
        return;

    const auto DRAGGED                  = getOverviewWindowToShow(dragActiveWindow.lock());
    const bool CANFRAMETHROTTLEDWINDOWS = closing || shouldAllowRealtimePreviewFrame();
    bool       sentThrottledWindowFrame = false;

    const bool PREVSENDINGFRAMECALLBACKS = sendingOverviewFrameCallbacks;
    sendingOverviewFrameCallbacks        = CANFRAMETHROTTLEDWINDOWS;
    auto resetSendingFrameCallbacks      = Hyprutils::Utils::CScopeGuard([this, PREVSENDINGFRAMECALLBACKS] { sendingOverviewFrameCallbacks = PREVSENDINGFRAMECALLBACKS; });

    for (const auto& windowRef : pinnedFloatingWindows) {
        const auto window = getOverviewWindowToShow(windowRef.lock());
        if (!shouldShowPinnedFloatingOverviewWindow(window) || window->m_monitor != MONITOR)
            continue;

        if (!CANFRAMETHROTTLEDWINDOWS) {
            scheduleRealtimePreviewFrame();
            continue;
        }

        surfaceTreePresent(window->wlSurface() ? window->wlSurface()->resource() : nullptr, MONITOR, now);
        popupTreePresent(window, MONITOR, now);
        sentThrottledWindowFrame = true;
    }

    // The canvas desktop: every window this canvas draws gets a frame on
    // every refresh, as on a plain desktop (video pacing and audio/video sync
    // depend on it). Windows no canvas shows are throttled, by the canvas of
    // the monitor they belong to.
    for (const auto& windowRef : Desktop::windowState()->windows()) {
        const auto window = getOverviewWindowToShow(windowRef);
        if (!shouldShowOverviewWindow(window) || windowIsPinned(window))
            continue;
        const auto* OWNER = canvasFrameOwner(window);
        if (OWNER != this && window != DRAGGED) {
            if (OWNER || window->m_monitor != MONITOR)
                continue;
            if (!CANFRAMETHROTTLEDWINDOWS) {
                scheduleRealtimePreviewFrame();
                continue;
            }
            sentThrottledWindowFrame = true;
        }
        surfaceTreePresent(window->wlSurface() ? window->wlSurface()->resource() : nullptr, MONITOR, now);
        popupTreePresent(window, MONITOR, now);
    }

    if (sentThrottledWindowFrame)
        lastRealtimePreviewFrame = now;

    for (const auto& window : Desktop::windowState()->windows()) {
        if (canvasScreenFixedWindow(window) && overviewBoxIntersectsMonitor(canvasDesktopWindowBox(window), MONITOR))
            surfaceTreePresent(window->wlSurface() ? window->wlSurface()->resource() : nullptr, MONITOR, now);
    }

    realtimePreviewFrameQueued = false;

    for (const auto LAYER : {ZWLR_LAYER_SHELL_V1_LAYER_BACKGROUND, ZWLR_LAYER_SHELL_V1_LAYER_BOTTOM, ZWLR_LAYER_SHELL_V1_LAYER_TOP, ZWLR_LAYER_SHELL_V1_LAYER_OVERLAY}) {
        for (const auto& layerRef : MONITOR->m_layerSurfaceLayers[LAYER]) {
            const auto layer = layerRef.lock();
            if (Desktop::View::validMapped(layer) && surfaceTreeHasFrameCallbacks(layer->wlSurface() ? layer->wlSurface()->resource() : nullptr))
                surfaceTreePresent(layer->wlSurface() ? layer->wlSurface()->resource() : nullptr, MONITOR, now);
        }
    }
}

bool CScrollOverview::shouldAllowSurfaceFrame(SP<CWLSurfaceResource> surface, const Time::steady_tp& now) {
    const auto MONITOR = pMonitor.lock();
    if (!MONITOR || closing || !surface)
        return true;

    const auto HLSURFACE = Desktop::View::CWLSurface::fromResource(surface);
    if (!HLSURFACE)
        return true;

    auto view = HLSURFACE->view();
    if (!view)
        return true;

    auto layerOwner  = Desktop::View::CLayerSurface::fromView(view);
    auto windowOwner = Desktop::View::CWindow::fromView(view);

    if (!layerOwner && !windowOwner) {
        if (const auto POPUP = Desktop::View::CPopup::fromView(view)) {
            if (const auto T1OWNER = POPUP->getT1Owner(); T1OWNER && T1OWNER->view()) {
                layerOwner  = Desktop::View::CLayerSurface::fromView(T1OWNER->view());
                windowOwner = Desktop::View::CWindow::fromView(T1OWNER->view());
            }
        }
    }

    if (layerOwner)
        return true;

    auto window = getOverviewWindowToShow(windowOwner);
    if (g_pointerGrabOverview && g_pointerGrabOverview->dragActiveWindow && window == getOverviewWindowToShow(g_pointerGrabOverview->dragActiveWindow.lock()))
        return true;

    // Fixed to the screen (pinned, X11 menus): drawn every frame where they are.
    if (canvasScreenFixedWindow(window))
        return true;

    // The canvas desktop: whatever a canvas draws gets its frames at that
    // monitor's refresh (see sendOverviewFrameCallbacks). Windows no canvas
    // shows only get the throttled ones.
    if (shouldShowOverviewWindow(window) && !windowIsPinned(window)) {
        if (canvasFrameOwner(window))
            return true;
        return std::ranges::any_of(scrollOverviews(), [](const auto& overview) {
            const auto* CANVAS = canvasOf(overview);
            return CANVAS && CANVAS->sendingOverviewFrameCallbacks;
        });
    }

    if (!window || window->m_monitor != MONITOR)
        return true;

    if (shouldShowPinnedFloatingOverviewWindow(window)) {
        if (sendingOverviewFrameCallbacks)
            return true;

        scheduleRealtimePreviewFrame();
        return false;
    }

    return true;
}

bool CScrollOverview::shouldHandleSurfaceDamage(SP<CWLSurfaceResource> surface) {
    const auto MONITOR = pMonitor.lock();
    if (!MONITOR || closing || !surface)
        return true;

    // A subsurface (where browsers such as Firefox draw the page) belongs to the
    // window of its top-level surface. Without this it is only repainted by the
    // idle timer. From upstream issue 21.
    if (surface->m_role && surface->m_role->role() == SURFACE_ROLE_SUBSURFACE) {
        const auto ROLE = dynamic_cast<CSubsurfaceRole*>(surface->m_role.get());
        const auto SUB  = ROLE ? ROLE->m_subsurface.lock() : nullptr;
        if (const auto T1 = SUB ? SUB->t1Parent() : nullptr; T1 && T1 != surface)
            surface = T1;
    }

    const auto HLSURFACE = Desktop::View::CWLSurface::fromResource(surface);
    if (!HLSURFACE)
        return true;

    auto view = HLSURFACE->view();
    if (!view)
        return true;

    auto layerOwner  = Desktop::View::CLayerSurface::fromView(view);
    auto windowOwner = Desktop::View::CWindow::fromView(view);

    if (!layerOwner && !windowOwner) {
        if (const auto POPUP = Desktop::View::CPopup::fromView(view)) {
            if (const auto T1OWNER = POPUP->getT1Owner(); T1OWNER && T1OWNER->view()) {
                layerOwner  = Desktop::View::CLayerSurface::fromView(T1OWNER->view());
                windowOwner = Desktop::View::CWindow::fromView(T1OWNER->view());
            }
        }
    }

    if (layerOwner) {
        if (layerOwner->m_monitor != MONITOR)
            return true;

        if (layerOwner->m_layer > ZWLR_LAYER_SHELL_V1_LAYER_BOTTOM)
            return false;

        markBlurDirty();
        if (layerOwner->m_layer == ZWLR_LAYER_SHELL_V1_LAYER_BACKGROUND)
            markBackdropBlurDirty();
        return true;
    }

    if (!windowOwner)
        return true;

    auto window = getOverviewWindowToShow(windowOwner);
    if (g_pointerGrabOverview && g_pointerGrabOverview->dragActiveWindow && window == getOverviewWindowToShow(g_pointerGrabOverview->dragActiveWindow.lock())) {
        const auto DRAGBOX = g_pointerGrabOverview->draggedWindowGlobalBox();
        if (!DRAGBOX.empty() && !DRAGBOX.intersection(MONITOR->logicalBox()).empty())
            damage();
        return true;
    }

    // Fixed to the screen: damage where it is, as Hyprland reports it.
    if (canvasScreenFixedWindow(window))
        return true;

    // The canvas desktop draws windows away from their real position, so the
    // damage Hyprland would report lands where nothing shows the window.
    // Instead every canvas showing it repaints, right away: a new frame from
    // a video must reach the screen on the next refresh, also when it comes
    // in while the previous one is still being shown (the redraw is then
    // asked for again at the flip, which the frame pending flag lets
    // through). This runs for the first canvas asked (the caller stops at the
    // first false), so it does the work for all of them.
    if (shouldShowOverviewWindow(window) && !windowIsPinned(window) && canvasFrameOwner(window)) {
        for (const auto& overview : scrollOverviews()) {
            if (auto* canvas = canvasOf(overview); canvas && canvas->canvasDrawsWindow(window)) {
                canvas->selectedWorkspaceFramePending = true;
                canvas->damage();
            }
        }
        return false;
    }

    if (shouldShowPinnedFloatingOverviewWindow(window)) {
        if (window->m_monitor != MONITOR)
            return true;

        if (!realtimePreviewFrameQueued && shouldAllowRealtimePreviewFrame())
            return true;

        scheduleRealtimePreviewFrame();
        return false;
    }

    if (window && window->m_monitor != MONITOR)
        return true;

    return false;
}
