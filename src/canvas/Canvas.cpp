#include "canvas/Internal.hpp"

// One canvas, for one screen: opening, closing and what it keeps between the two.

CScrollOverview*                                 g_pointerGrabOverview = nullptr;
PHLMONITORREF                                    g_canvasKeyboardNavigationMonitor;
static PHLMONITORREF                             g_canvasActiveCameraMonitor;
static std::unordered_map<std::string, Vector2D> g_canvasCameraBookmarks;
// The first canvas of a compositor session restores remembered homes for a
// short while, so apps started at login find their places as they appear.
static bool             g_canvasMemoryStarted = false;
static wl_event_source* g_canvasMemoryTimer   = nullptr;

void removeOverview(CScrollOverview* overview) {
    const auto PMONITOR = overview ? overview->pMonitor.lock() : PHLMONITOR{};
    unregisterScrollOverview(overview);
    if (scrollOverviews().empty())
        disableScrollOverviewHooks();

    if (PMONITOR) {
        PMONITOR->recheckSolitary();
        g_pHyprRenderer->damageMonitor(PMONITOR);
    }
}

void markCanvasCameraActive(PHLMONITOR monitor) {
    if (monitor && scrollOverviewForMonitor(monitor))
        g_canvasActiveCameraMonitor = monitor;
}

SP<IOverview> canvasNavigationOverview() {
    const bool METAHELD = g_pInputManager && (g_pInputManager->getModsFromAllKBs() & Input::HL_MODIFIER_META);
    if (!METAHELD)
        g_canvasKeyboardNavigationMonitor.reset();

    if (METAHELD) {
        if (const auto LOCKEDMONITOR = g_canvasKeyboardNavigationMonitor.lock()) {
            if (const auto LOCKEDOVERVIEW = scrollOverviewForMonitor(LOCKEDMONITOR))
                return LOCKEDOVERVIEW;
            g_canvasKeyboardNavigationMonitor.reset();
        }
    }

    SP<IOverview> overview;
    if (const auto ACTIVECAMERA = g_canvasActiveCameraMonitor.lock())
        overview = scrollOverviewForMonitor(ACTIVECAMERA);

    if (!overview && g_pInputManager)
        overview = scrollOverviewAt(g_pInputManager->getMouseCoordsInternal());

    if (!overview)
        overview = activeScrollOverview();

    if (METAHELD && overview)
        g_canvasKeyboardNavigationMonitor = overview->pMonitor;
    return overview;
}

CScrollOverview* canvasOf(const SP<IOverview>& overview) {
    return overview ? dynamic_cast<CScrollOverview*>(overview.get()) : nullptr;
}

CScrollOverview* activeCanvasOverview() {
    return canvasOf(activeScrollOverview());
}

CScrollOverview::~CScrollOverview() {
    if (g_pointerGrabOverview == this)
        g_pointerGrabOverview = nullptr;
    transferSharedStateOwnership();
    if (const auto OPENGL = g_pHyprRenderer ? g_pHyprRenderer->glBackend() : WP<Render::GL::CHyprOpenGLImpl>{})
        OPENGL->makeEGLCurrent();
    if (realtimePreviewTimer) {
        wl_event_source_remove(realtimePreviewTimer);
        realtimePreviewTimer = nullptr;
    }
    if (backdropBlurFB)
        backdropBlurFB->release();
    backdropBlurFB.reset();
    if (backdropSharpFB)
        backdropSharpFB->release();
    backdropSharpFB.reset();
    const auto MONITOR = pMonitor.lock();
    if (g_canvasKeyboardNavigationMonitor.lock() == MONITOR)
        g_canvasKeyboardNavigationMonitor.reset();
    if (g_canvasActiveCameraMonitor.lock() == MONITOR)
        g_canvasActiveCameraMonitor.reset();
    const auto WORKSPACE = MONITOR ? MONITOR->m_activeWorkspace : PHLWORKSPACE{};
    emitFullscreenVisibilityState(getOverviewFullscreenVisibilityWindow(WORKSPACE, Desktop::focusState()->window()), false);
    restoreWorkspaceAnimationOverrides();
    restoreInputConfigOverrides();
    restoreForcedSurfaceVisibility();
    restoreForcedWindowVisibility();
    restoreForcedLayerVisibility();
    images.clear(); // otherwise we get a vram leak
    // Where the camera was heading: a canvas can close mid-glide (a window going
    // fullscreen right after landing on it).
    if (MONITOR)
        g_canvasCameraBookmarks[MONITOR->m_name] = viewOffset->goal();
    endNavigatorSessionIfIdle();
    if (scrollOverviews().empty()) {
        if (!g_overviewMonitorTeardown)
            finishCanvasHandedDrag(); // nobody is left to see the button come up
        // Re-tiling while an output is being torn down trips the layout's
        // invariants. The windows stay floating; reopening the canvas or
        // closing it normally later restores them as usual.
        if (!g_overviewMonitorTeardown && g_canvasFullscreen.empty())
            restoreCanvasNativeLayout();
        canvasReleaseX11Windows();
        restoreActiveWorkspaceVisibility();
        Pointer::Cursor::overrideController->unsetOverride(Pointer::Cursor::CURSOR_OVERRIDE_SPECIAL_ACTION);
        g_canvasCursorShape.clear();
    } else {
        // Only this screen's canvas closed: its windows go back to their places
        // now, not when the last canvas closes.
        if (MONITOR && !g_overviewMonitorTeardown && !canvasSteppedAside(MONITOR)) {
            restoreCanvasNativeLayout(MONITOR);
            for (const auto& overview : scrollOverviews()) {
                if (auto* canvas = canvasOf(overview); canvas && !canvas->isClosing()) {
                    canvas->rebuildPending = true;
                    canvas->damage();
                }
            }
        }
        setCanvasCursor(""); // the canvases still open set theirs again as they need it
    }
    if (const auto MONITOR = pMonitor.lock())
        MONITOR->m_blurFBDirty = true;
    SpatialOverview::BarrelShader::disable();
}

CScrollOverview::CScrollOverview(PHLWORKSPACE startedOn_, bool swipe_, PHLMONITOR monitor_) : startedOn(startedOn_), swipe(swipe_) {
    const auto PMONITOR = monitor_ ? monitor_ : (startedOn_ && startedOn_->m_monitor ? startedOn_->m_monitor.lock() : Desktop::focusState()->monitor());
    pMonitor            = PMONITOR;
    if (!g_canvasActiveCameraMonitor) {
        const bool POINTERONTHIS = PMONITOR && g_pInputManager && PMONITOR->logicalBox().containsPoint(g_pInputManager->getMouseCoordsInternal());
        if (POINTERONTHIS || Desktop::focusState()->monitor() == PMONITOR)
            g_canvasActiveCameraMonitor = PMONITOR;
    }
    SpatialOverview::BarrelShader::enable();
    sharedStateOwner = scrollOverviews().empty();

    applyWorkspaceAnimationOverrides();
    if (sharedStateOwner)
        forceWorkspaceAlphaVisible();
    applyInputConfigOverrides();
    unconstrainCanvasWindows();
    realtimePreviewTimer = wl_event_loop_add_timer(g_pCompositor->m_wlEventLoop, realtimePreviewTimerCallback, this);
    scheduleMinimumPreviewFrame();

    const auto WINDOWSMOVECONFIG = Config::animationTree()->getAnimationPropertyConfig("windowsMove");
    const auto WINDOWSMOVEVALUES = WINDOWSMOVECONFIG && WINDOWSMOVECONFIG->pValues ? WINDOWSMOVECONFIG->pValues.lock() : WINDOWSMOVECONFIG;
    auto       overviewBezier    = ScrollOverview::Config::getAnimationBezier();
    if (!Animation::mgr()->bezierExists(overviewBezier))
        overviewBezier = WINDOWSMOVEVALUES && Animation::mgr()->bezierExists(WINDOWSMOVEVALUES->internalBezier) ? WINDOWSMOVEVALUES->internalBezier : "default";

    overviewAnimationConfig                  = makeShared<Hyprutils::Animation::SAnimationPropertyConfig>();
    overviewAnimationConfig->overridden      = true;
    overviewAnimationConfig->internalBezier  = overviewBezier;
    overviewAnimationConfig->internalSpeed   = ScrollOverview::Config::getAnimationSpeed();
    overviewAnimationConfig->internalEnabled = ScrollOverview::Config::getAnimationEnabled();
    overviewAnimationConfig->internalStyle   = "";
    overviewAnimationConfig->pValues         = overviewAnimationConfig;

    Animation::mgr()->createAnimation(1.F, scale, overviewAnimationConfig, AVARDAMAGE_NONE);
    Animation::mgr()->createAnimation(0.F, transitionProgress, overviewAnimationConfig, AVARDAMAGE_NONE);
    Animation::mgr()->createAnimation({}, viewOffset, overviewAnimationConfig, AVARDAMAGE_NONE);

    if (pMonitor && g_canvasCameraBookmarks.contains(pMonitor->m_name))
        viewOffset->setValueAndWarp(g_canvasCameraBookmarks.at(pMonitor->m_name));
    else if (pMonitor && ScrollOverview::Config::getCanvasRememberLayout()) {
        if (const auto CAMERA = SpatialOverview::Memory::camera(pMonitor->m_name))
            viewOffset->setValueAndWarp(*CAMERA);
    }

    scale->setUpdateCallback([this](auto) { damage(); });
    transitionProgress->setUpdateCallback([this](auto) { damage(); });
    viewOffset->setUpdateCallback([this](auto) { damage(); });

    if (!swipe) {
        *scale              = ScrollOverview::Config::getCanvasInitialZoom();
        *transitionProgress = 1.F;
    }

    const auto initialFullscreenWindow =
        PMONITOR && PMONITOR->m_activeWorkspace ? getOverviewWindowToShow(Fullscreen::controller()->getFullscreenWindow(PMONITOR->m_activeWorkspace)) : PHLWINDOW{};
    emitFullscreenVisibilityState(initialFullscreenWindow ? initialFullscreenWindow : Desktop::focusState()->window(), true);

    lastMousePosLocal = getOverviewMousePosLocal(pMonitor.lock());

    auto& input     = Event::bus()->m_events.input;
    auto& pinch     = Event::bus()->m_events.gesture.pinch;
    auto& windows   = Event::bus()->m_events.window;
    auto& workspace = Event::bus()->m_events.workspace;

    mouseMoveHook   = input.mouse.move.listen([this](Vector2D, Event::SCallbackInfo& info) { onMouseMove(info); });
    mouseButtonHook = input.mouse.button.listen([this](IPointer::SButtonEvent event, Event::SCallbackInfo& info) { onMouseButton(event, info); });
    mouseAxisHook   = input.mouse.axis.listen([this](IPointer::SAxisEvent event, Event::SCallbackInfo& info) { onMouseAxis(event, info); });
    touchDownHook   = input.touch.down.listen([this](ITouch::SDownEvent event, Event::SCallbackInfo& info) { onTouchDown(event, info); });
    touchMoveHook   = input.touch.motion.listen([this](ITouch::SMotionEvent event, Event::SCallbackInfo& info) { onTouchMove(event, info); });
    touchUpHook     = input.touch.up.listen([this](ITouch::SUpEvent event, Event::SCallbackInfo& info) { onTouchEnd(event.touchID, true, info); });
    touchCancelHook = input.touch.cancel.listen([this](ITouch::SCancelEvent event, Event::SCallbackInfo& info) { onTouchEnd(event.touchID, false, info); });
    keyboardKeyHook = input.keyboard.key.listen([this](IKeyboard::SKeyEvent event, Event::SCallbackInfo& info) { onKeyboardKey(event, info); });
    pinchBeginHook  = pinch.begin.listen([this](IPointer::SPinchBeginEvent, Event::SCallbackInfo& info) { onPinchBegin(info); });
    pinchUpdateHook = pinch.update.listen([this](IPointer::SPinchUpdateEvent event, Event::SCallbackInfo& info) { onPinchUpdate(event, info); });
    pinchEndHook    = pinch.end.listen([this](IPointer::SPinchEndEvent, Event::SCallbackInfo& info) { onPinchEnd(info); });

    windowOpenHook       = windows.open.listen([this](PHLWINDOW window) { onWindowOpen(window); });
    windowCloseHook      = windows.close.listen([this](PHLWINDOW window) { onWindowClose(window); });
    windowMoveHook       = windows.moveToWorkspace.listen([this](PHLWINDOW, PHLWORKSPACE) { scheduleRebuild(); });
    windowActiveHook     = windows.active.listen([this](PHLWINDOW window, Desktop::eFocusReason) { onWindowActive(window); });
    workspaceCreatedHook = workspace.createdLate.listen([this](auto) { scheduleRebuild(); });
    workspaceRemovedHook = workspace.removed.listen([this](auto) { scheduleRebuild(); });

    // The canvas desktop at 100% leaves the cursor to the apps under it.
    setCanvasCursor("left_ptr");

    redrawAll();

    if (sharedStateOwner && !g_canvasMemoryStarted) {
        g_canvasMemoryStarted      = true;
        g_canvasMemoryRestoreUntil = Time::steadyNow() + std::chrono::seconds(45);
    }
    // Every canvas takes in the windows of its own screen.
    seedCanvasWindows();

    rememberSelection(Desktop::focusState()->window());
    viewportCurrentWorkspace = activeWorkspaceIndex();
    syncSelectionToViewport();
}

void CScrollOverview::refreshCanvasSettings() {
    syncAnimationConfig();
    const auto MONITOR = pMonitor.lock();
    if (!MONITOR || closing)
        return;

    const auto CENTER = CBox{{}, MONITOR->m_size * MONITOR->m_scale}.middle();
    zoomCanvasAt(CENTER, ScrollOverview::Config::getCanvasInitialZoom(), true);
    markBlurDirty();
    damage();
}

// ---- State for scripts and tests (hyprctl spatialoverview) --------------------------
std::string jsonString(const std::string& text) {
    std::string out = "\"";
    for (const char c : text) {
        if (c == '"' || c == '\\')
            out += '\\';
        if (sc<unsigned char>(c) < 0x20)
            out += ' ';
        else
            out += c;
    }
    return out + "\"";
}

void CScrollOverview::transferSharedStateOwnership() {
    if (!sharedStateOwner)
        return;

    CScrollOverview* successor = nullptr;
    for (const auto& overview : scrollOverviews()) {
        auto* candidate = overview ? dynamic_cast<CScrollOverview*>(overview.get()) : nullptr;
        if (candidate && candidate != this && !candidate->closing) {
            successor = candidate;
            break;
        }
    }

    if (!successor)
        return;

    successor->sharedStateOwner = true;

    successor->savedWorkspaceAnimationConfigs = std::move(savedWorkspaceAnimationConfigs);
    successor->workspaceAnimationsOverridden  = workspaceAnimationsOverridden;
    savedWorkspaceAnimationConfigs.clear();
    workspaceAnimationsOverridden = false;

    successor->previousNoWarps                    = previousNoWarps;
    successor->previousWarpOnChangeWorkspace      = previousWarpOnChangeWorkspace;
    successor->previousWarpOnToggleSpecial        = previousWarpOnToggleSpecial;
    successor->previousWarpBackAfterNonMouseInput = previousWarpBackAfterNonMouseInput;
    successor->previousFollowMouse                = previousFollowMouse;
    successor->inputConfigOverridden              = inputConfigOverridden;
    inputConfigOverridden                         = false;

    sharedStateOwner = false;
}

void CScrollOverview::close() {
    if (closeApplied)
        return;

    const auto MONITOR = pMonitor.lock();
    if (!MONITOR) {
        removeOverview(this);
        return;
    }

    closeApplied = true;

    const bool ACTIVATESELECTION = activeScrollOverview().get() == this;
    setClosing(true);
    endNavigatorSessionIfIdle();

    const auto SELECTEDWORKSPACE = viewportCurrentWorkspace < images.size() && images[viewportCurrentWorkspace] ? images[viewportCurrentWorkspace]->pWorkspace : PHLWORKSPACE{};

    const auto finishClose = [&](const PHLWORKSPACE& finalWorkspace, const PHLWINDOW& finalWindow) {
        emitFullscreenVisibilityState(getOverviewFullscreenVisibilityWindow(finalWorkspace, finalWindow), false);

        if (!ScrollOverview::Config::getValue<int>("animations:enabled")) {
            forceWorkspaceWindowsDecoRecalc(finalWorkspace ? finalWorkspace : MONITOR->m_activeWorkspace);
            damage();
        }

        if (transitionProgress->value() <= 0.001F && !transitionProgress->isBeingAnimated()) {
            *scale = 1.F;
            removeOverview(this);
            return;
        }

        transitionProgress->setCallbackOnEnd([this](auto) { removeOverview(this); });
        *scale              = 1.F;
        *transitionProgress = 0.F;
    };

    if (!closeOnWindow && (!SELECTEDWORKSPACE || SELECTEDWORKSPACE == MONITOR->m_activeWorkspace)) {
        const auto FOCUSEDWINDOW = getOverviewWindowToShow(Desktop::focusState()->window());
        if (!SELECTEDWORKSPACE || (FOCUSEDWINDOW && FOCUSEDWINDOW->m_workspace == SELECTEDWORKSPACE))
            closeOnWindow = FOCUSEDWINDOW;
    }

    closeOnWindow = getOverviewWindowToShow(closeOnWindow.lock());

    if (!closeOnWindow) {
        if (SELECTEDWORKSPACE && SELECTEDWORKSPACE != MONITOR->m_activeWorkspace)
            showWorkspaceOn(MONITOR, SELECTEDWORKSPACE);
    } else if (closeOnWindow != Desktop::focusState()->window() || closeOnWindow->m_workspace != MONITOR->m_activeWorkspace) {
        if (closeOnWindow->m_workspace != MONITOR->m_activeWorkspace)
            showWorkspaceOn(MONITOR, closeOnWindow->m_workspace);

        if (ACTIVATESELECTION)
            Desktop::focusState()->fullWindowFocus(closeOnWindow.lock(), Desktop::FOCUS_REASON_DESKTOP_STATE_CHANGE);
    }
    *viewOffset = Vector2D{};

    const auto FINALWINDOW    = getOverviewWindowToShow(closeOnWindow.lock());
    const auto FINALWORKSPACE = FINALWINDOW ? FINALWINDOW->m_workspace : SELECTEDWORKSPACE;
    finishClose(FINALWORKSPACE, FINALWINDOW);
}

bool CScrollOverview::isClosing() const {
    return closing;
}

float CScrollOverview::overviewProgress() const {
    return transitionProgress ? std::clamp(transitionProgress->value(), 0.F, 1.F) : 0.F;
}

float CScrollOverview::distortionProgress() const {
    return std::pow(overviewProgress(), ScrollOverview::Config::getBarrelTransitionPower());
}

void CScrollOverview::reopen() {
    if (!closing)
        return;

    scale->setCallbackOnEnd({});
    transitionProgress->setCallbackOnEnd({});
    closeApplied = false;
    setClosing(false);
    emitFullscreenVisibilityState(Desktop::focusState()->window(), true);
    *scale              = ScrollOverview::Config::getCanvasInitialZoom();
    *transitionProgress = 1.F;
    damage();
}

void CScrollOverview::onPreRender() {
    if (pMonitor)
        pMonitor->m_solitaryClient.reset();

    forceLayersAboveFullscreen();

    if (closing)
        return;

    if (pMonitor && pMonitor->m_activeWorkspace && pMonitor->m_activeWorkspace != startedOn) {
        startedOn      = pMonitor->m_activeWorkspace;
        rebuildPending = true;
    }

    if (rebuildPending) {
        rebuildPending = false;
        adoptStrayWindows();
        markBlurDirty();
        redrawAll();
        syncSelectionToViewport();
        damage();
        return;
    }
}

void CScrollOverview::fullRender() {
    return;
}

void CScrollOverview::syncAnimationConfig() {
    if (!overviewAnimationConfig)
        return;

    const auto WINDOWSMOVECONFIG = Config::animationTree()->getAnimationPropertyConfig("windowsMove");
    const auto WINDOWSMOVEVALUES = WINDOWSMOVECONFIG && WINDOWSMOVECONFIG->pValues ? WINDOWSMOVECONFIG->pValues.lock() : WINDOWSMOVECONFIG;
    auto       overviewBezier    = ScrollOverview::Config::getAnimationBezier();
    if (!Animation::mgr()->bezierExists(overviewBezier))
        overviewBezier = WINDOWSMOVEVALUES && Animation::mgr()->bezierExists(WINDOWSMOVEVALUES->internalBezier) ? WINDOWSMOVEVALUES->internalBezier : "default";

    overviewAnimationConfig->internalSpeed   = ScrollOverview::Config::getAnimationSpeed();
    overviewAnimationConfig->internalEnabled = ScrollOverview::Config::getAnimationEnabled();
    if (Animation::mgr()->bezierExists(overviewBezier))
        overviewAnimationConfig->internalBezier = overviewBezier;
}

static float hyprlerp(const float& from, const float& to, const float perc) {
    return (to - from) * perc + from;
}

void CScrollOverview::setClosing(bool closing_) {
    closing = closing_;
    if (closing) {
        transferSharedStateOwnership();
        inputFramePending = false;
        if (scrollingPanPointerDown)
            endScrollingPan();
        endTouchPan();
        releaseTopLayerPointerButtons(Time::millis(Time::steadyNow()));
        clearDragPending();
        canvasArrangeButtonPressed = false;
    } else
        applyWorkspaceAnimationOverrides();
}

void CScrollOverview::resetSwipe() {
    if (closing) {
        close();
        return;
    }

    (*scale)            = ScrollOverview::Config::getCanvasInitialZoom();
    *transitionProgress = 1.F;
    m_isSwiping         = false;
}

void CScrollOverview::onSwipeUpdate(double delta) {
    const int DISTANCE = ScrollOverview::Config::getGestureDistance();

    m_isSwiping = true;

    const float PERC = closing ? 1.0 - std::clamp(delta / sc<double>(DISTANCE), 0.0, 1.0) : std::clamp(delta / sc<double>(DISTANCE), 0.0, 1.0);

    const float TARGET = ScrollOverview::Config::getCanvasInitialZoom();
    scale->setValueAndWarp(hyprlerp(1.F, TARGET, PERC));
    transitionProgress->setValueAndWarp(PERC);
}

void CScrollOverview::onSwipeEnd() {
    if (closing) {
        close();
        return;
    }

    (*scale)            = ScrollOverview::Config::getCanvasInitialZoom();
    *transitionProgress = 1.F;
    m_isSwiping         = false;
}

static int saveCanvasMemory(void*) {
    if (scrollOverviews().empty() || !ScrollOverview::Config::getCanvasRememberLayout())
        return 0;

    std::vector<SpatialOverview::Memory::SWindowPlacement> placements;
    std::unordered_set<const void*>                        visited;
    for (const auto& windowRef : Desktop::windowState()->windows()) {
        const auto WINDOW = getOverviewWindowToShow(windowRef);
        if (!shouldShowOverviewWindow(WINDOW) || windowIsPinned(WINDOW) || !WINDOW->layoutTarget() || !WINDOW->layoutTarget()->floating() || !visited.emplace(WINDOW.get()).second)
            continue;
        placements.push_back({.window = WINDOW, .box = WINDOW->layoutTarget()->position()});
    }

    // Cameras are remembered where they are heading, not mid-flight.
    std::unordered_map<std::string, Vector2D> cameras;
    for (const auto& overview : scrollOverviews()) {
        const auto* canvas  = canvasOf(overview);
        const auto  MONITOR = overview ? overview->pMonitor.lock() : PHLMONITOR{};
        if (!canvas || !MONITOR || canvas->isClosing())
            continue;
        cameras[MONITOR->m_name] = canvas->restingCameraOffset();
    }
    SpatialOverview::Memory::save(placements, cameras);
    return 0;
}

void disarmCanvasTimers() {
    disarmCanvasSwitcher();
    if (g_popupFadeTimer)
        wl_event_source_remove(g_popupFadeTimer);
    g_popupFadeTimer = nullptr;
    if (g_canvasMemoryTimer)
        wl_event_source_remove(g_canvasMemoryTimer);
    g_canvasMemoryTimer = nullptr;
}

void CScrollOverview::noteCanvasLayoutChanged() {
    if (!ScrollOverview::Config::getCanvasRememberLayout() || !g_pCompositor)
        return;
    if (!g_canvasMemoryTimer)
        g_canvasMemoryTimer = wl_event_loop_add_timer(g_pCompositor->m_wlEventLoop, saveCanvasMemory, nullptr);
    if (g_canvasMemoryTimer)
        wl_event_source_timer_update(g_canvasMemoryTimer, 600);
}

bool CScrollOverview::flightDeckAction(const std::string& action) {
    if (closing || !pMonitor)
        return false;
    const auto m = pMonitor.lock();
    if (action == "back") {
        if (SpatialOverview::Navigator::isOpen())
            revertAllNavigation();
        return true;
    }
    if (action == "land") {
        landOnWindow(getOverviewWindowToShow(Desktop::focusState()->window()));
        return true;
    }
    if (action == "frame") {
        const auto w = getOverviewWindowToShow(Desktop::focusState()->window());
        if (!shouldShowOverviewWindow(w))
            return false;
        const auto  size   = w->geometricBox(Desktop::View::IGeometric::GEOMETRIC_CURRENT).size();
        const float usable = showsNavigatorHud() ? 0.72F : 0.86F;
        const float zoom   = std::min(m->m_size.x * 0.86 / std::max(1.0, size.x), m->m_size.y * usable / std::max(1.0, size.y));
        *scale             = std::clamp(zoom, ScrollOverview::Config::getCanvasMinZoom(), ScrollOverview::Config::getCanvasMaxZoom());
        followCanvasWindow(w, true, true);
        return true;
    }
    if (action == "undo") {
        if (g_canvasUndo.empty())
            return false;
        auto snapshot = std::move(g_canvasUndo.back());
        g_canvasUndo.pop_back();
        g_canvasRedo.push_back(captureCanvasSnapshot());
        applyCanvasSnapshot(snapshot);
        redrawAll();
        noteCanvasLayoutChanged();
        damage();
        return true;
    }
    if (action == "redo")
        return canvasRedo();
    if (action == "fit") {
        fitAllWindows();
        return true;
    }
    if (action == "summon")
        return summonWindow(Desktop::focusState()->window()), true;
    if (action == "search" || action.starts_with("search "))
        return openNavigator(action.size() > 7 ? action.substr(7) : std::string{});
    if (action == "tune") {
        if (!SpatialOverview::Navigator::isOpen() && !openNavigator(std::string{}))
            return false;
        if (!SpatialOverview::Navigator::state().tuner)
            SpatialOverview::Navigator::openTuner();
        damage();
        return true;
    }
    if (action == "zoom in" || action == "zoom out") {
        zoomCameraBy(action == "zoom in" ? 1.25F : 0.8F);
        return true;
    }
    if (action.starts_with("pan ") || action.starts_with("nudge ")) {
        const auto     DIRECTION = action.substr(action.find(' ') + 1);
        const Vector2D VECTOR    = DIRECTION == "left" ? Vector2D{-1, 0} : DIRECTION == "right" ? Vector2D{1, 0} : DIRECTION == "up" ? Vector2D{0, -1} : Vector2D{0, 1};
        if (action.starts_with("pan ")) {
            panCamera(VECTOR);
            return true;
        }
        return nudgeWindow(Desktop::focusState()->window(), VECTOR, true);
    }
    if (action.starts_with("area ")) {
        int id = 0;
        try {
            id = std::stoi(action.substr(5));
        } catch (...) { return false; }
        const auto ws = State::workspaceState()->query().numbered(Workspace::SWorkspaceNumberedID{sc<uint32_t>(id)}).run();
        if (!ws || workspaceIsSpecial(ws))
            return false;
        for (const auto& w : Desktop::windowState()->windows())
            if (shouldShowOverviewWindow(w) && w->m_workspace == ws)
                return followCanvasWindow(w, true, true);
        return false;
    }
    // The workspace keys do nothing on the canvas (and succeed, so bindings skip
    // their fallback).
    if (action.starts_with("go ") || action.starts_with("send "))
        return true;
    return false;
}
