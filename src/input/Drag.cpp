#include "canvas/Internal.hpp"

// Moving windows with the mouse, also off the canvas and onto other screens.

static constexpr auto            POST_DROP_PSEUDO_FOCUS_DURATION = std::chrono::milliseconds(100);
PHLWINDOWREF                     g_pseudoFocusedWindow;
Time::steady_tp                  g_pseudoFocusUntil = {};
std::optional<SCanvasHandedDrag> g_canvasHandedDrag;

void finishCanvasHandedDrag() {
    if (!g_canvasHandedDrag)
        return;
    const auto DRAG   = *std::exchange(g_canvasHandedDrag, std::nullopt);
    const auto WINDOW = DRAG.window.lock();
    if (const auto TARGET = g_layoutManager->dragController()->target(); TARGET && TARGET->window() == WINDOW)
        g_layoutManager->endDragTarget();
    if (DRAG.tile && validMapped(WINDOW) && WINDOW->layoutTarget() && WINDOW->layoutTarget()->floating())
        (void)setCanvasFloating(WINDOW, false); // splits the tile under the pointer
    g_pInputManager->releaseAllMouseButtons();
    if (validMapped(WINDOW))
        Desktop::focusState()->fullWindowFocus(WINDOW, Desktop::FOCUS_REASON_DESKTOP_STATE_CHANGE);
}

CBox CCanvas::draggedWindowBox() const {
    const auto WINDOW  = getOverviewWindowToShow(dragActiveWindow.lock());
    const auto MONITOR = pMonitor.lock();
    if (!WINDOW || !MONITOR)
        return {};

    auto box = getOverviewDragWindowBox(WINDOW, MONITOR, scale->value(), viewOffset->value());
    box.x    = lastMousePosLocal.x - dragGrabOffsetLocal.x;
    box.y    = lastMousePosLocal.y - dragGrabOffsetLocal.y;

    return box;
}

CBox CCanvas::draggedWindowBoxFor(PHLWINDOW window, const Vector2D& pointLocal, const Vector2D& grabRatio) const {
    window             = getOverviewWindowToShow(window);
    const auto MONITOR = pMonitor.lock();
    if (!window || !MONITOR)
        return {};

    auto box = getOverviewDragWindowBox(window, MONITOR, scale->value(), viewOffset->value());
    box.x    = pointLocal.x - box.width * std::clamp(grabRatio.x, 0.0, 1.0);
    box.y    = pointLocal.y - box.height * std::clamp(grabRatio.y, 0.0, 1.0);
    return box;
}

// With a camera per screen, a dragged window takes the zoom of the screen the
// pointer is on, so it is drawn at the size it will have once dropped there.
float CCanvas::dragPreviewScale() const {
    const auto  OVERVIEW = canvasAt(g_pInputManager->getMouseCoordsInternal());
    const auto* TARGET   = OVERVIEW ? dynamic_cast<const CCanvas*>(OVERVIEW.get()) : nullptr;
    const auto* SOURCE   = TARGET ? TARGET : this;
    return std::max(SOURCE->scale->value(), 0.01F);
}

CBox CCanvas::draggedWindowGlobalBox() const {
    const auto WINDOW  = getOverviewWindowToShow(dragActiveWindow.lock());
    const auto MONITOR = pMonitor.lock();
    if (!WINDOW || !MONITOR)
        return {};

    const auto SOURCEBOX  = getOverviewDragWindowBox(WINDOW, MONITOR, scale->value(), viewOffset->value(), false);
    const auto GLOBALSIZE = SOURCEBOX.size() * (dragPreviewScale() / (std::max(scale->value(), 0.01F) * std::max(MONITOR->m_scale, 0.01F)));
    const auto CURSOR     = g_pInputManager->getMouseCoordsInternal();

    return {
        CURSOR.x - GLOBALSIZE.x * std::clamp(dragGrabRatio.x, 0.0, 1.0),
        CURSOR.y - GLOBALSIZE.y * std::clamp(dragGrabRatio.y, 0.0, 1.0),
        GLOBALSIZE.x,
        GLOBALSIZE.y,
    };
}

// Apps that draw their own title bar (Chromium, GTK header bars) ask the
// compositor to move or resize them when dragged there. Hyprland's drag works
// in real coordinates and ends on a button release it never sees here (the
// canvas forwards the pointer itself), which left a stuck grab. The canvas's
// own drag takes over instead, with the button the app was pressed with.
bool CCanvas::beginClientWindowGesture(PHLWINDOW window, std::optional<Layout::eRectCorner> resizeEdge) {
    window = getOverviewWindowToShow(window);
    if (closing || !shouldShowOverviewWindow(window) || shouldShowPinnedFloatingOverviewWindow(window) || dragActiveWindow || resizeActiveWindow ||
        canvasForwardedPointerButtons.empty() || getOverviewWindowToShow(canvasForwardedPointerWindow.lock()) != window)
        return false;

    const uint32_t BUTTON = *canvasForwardedPointerButtons.begin();
    canvasForwardedPointerButtons.clear();
    canvasForwardedPointerWindow.reset();
    canvasForwardedPointerSurface.reset();
    // The app sees the pointer leave, as it would under a compositor grab.
    g_pSeatManager->setPointerFocus(nullptr, {});
    g_pointerGrabOverview = this;
    lastMousePosLocal     = getOverviewMousePosLocal(pMonitor.lock());

    if (resizeEdge && *resizeEdge != Layout::CORNER_NONE) {
        resizePendingWindow   = window;
        resizePointerDown     = true;
        resizeStartMouseLocal = lastMousePosLocal;
        resizeCorner          = *resizeEdge;
        beginWindowResize();
        resizeCorner = *resizeEdge; // beginWindowResize must not re-derive it
        if (!resizeActiveWindow) {
            resizePointerDown = false;
            resizePendingWindow.reset();
            return false;
        }
    } else {
        dragStartMouseLocal = lastMousePosLocal;
        beginWindowDrag(window);
        if (!dragActiveWindow)
            return false;
    }
    clientGestureButton = BUTTON;
    requestInputFrame();
    return true;
}

// Hyprland is dragging a window and the pointer came onto this canvas: the
// window joins the canvas and the drag goes on as a canvas drag.
bool CCanvas::takeOverNativeDrag() {
    const auto& DRAG    = g_layoutManager->dragController();
    const auto  MONITOR = pMonitor.lock();
    auto        target  = DRAG->target();
    const auto  WINDOW  = target ? target->window() : nullptr;
    if (closing || !MONITOR || !MONITOR->m_activeWorkspace || DRAG->mode() != MBIND_MOVE || dragActiveWindow || resizeActiveWindow || !validMapped(WINDOW) ||
        windowIsPinned(WINDOW) || isScreensaverWindow(WINDOW) || WINDOW->grouping().group() || g_canvasNativeLayout.contains(WINDOW->metadata().stableID()))
        return false;

    const bool     HANDED = g_canvasHandedDrag && g_canvasHandedDrag->window.lock() == WINDOW;
    const bool     TILE   = HANDED ? g_canvasHandedDrag->tile : DRAG->draggingTiled();
    const uint32_t BUTTON = HANDED ? g_canvasHandedDrag->button : (Hyprhome::Config::getLeftHanded() ? BTN_RIGHT : BTN_LEFT);
    const auto     BOX    = target->position();
    const auto     MOUSE  = g_pInputManager->getMouseCoordsInternal();
    const Vector2D RATIO{std::clamp((MOUSE.x - BOX.x) / std::max(BOX.w, 1.0), 0.0, 1.0), std::clamp((MOUSE.y - BOX.y) / std::max(BOX.h, 1.0), 0.0, 1.0)};

    g_canvasHandedDrag.reset();
    g_layoutManager->endDragTarget();
    g_pInputManager->releaseAllMouseButtons();
    if (!validMapped(WINDOW))
        return false;

    // Its place without the canvas is on this screen from now on.
    moveCanvasWindowToWorkspace(WINDOW, MONITOR->m_activeWorkspace);
    (void)setCanvasFloating(WINDOW, !TILE);
    g_canvasSpatialLayout.erase(WINDOW->metadata().stableID());
    if (!manageCanvasWindow(WINDOW, false))
        return true;
    target = WINDOW->layoutTarget();

    lastMousePosLocal = getOverviewMousePosLocal(MONITOR);
    // New here, so it gets the size its app has on the canvas. One that was only
    // dragged across another screen keeps its own.
    const auto SIZE = HANDED || !Hyprhome::Config::getCanvasRememberLayout() ? BOX.size() : Hyprhome::Memory::appSize(WINDOW).value_or(BOX.size());
    target->rememberFloatingSize(SIZE);
    target->setPositionGlobal(CBox{overviewPointToGlobal(lastMousePosLocal) - SIZE * RATIO, SIZE});
    target->warpPositionSize();

    g_pSeatManager->setPointerFocus(nullptr, {});
    g_pointerGrabOverview = this;
    dragStartMouseLocal   = lastMousePosLocal;
    redrawAll();
    beginWindowDrag(WINDOW);
    if (dragActiveWindow)
        clientGestureButton = BUTTON;
    else
        g_pointerGrabOverview = nullptr;
    requestInputFrame();
    return true;
}

// The other way: a canvas window was dragged onto a screen without a canvas.
// It leaves the canvas and Hyprland goes on with the drag.
bool CCanvas::handOffWindowDrag() {
    const auto WINDOW  = dragActiveWindow.lock();
    const auto MOUSE   = g_pInputManager->getMouseCoordsInternal();
    const auto MONITOR = State::monitorState()->query().vec(MOUSE).run();
    if (!validMapped(WINDOW) || !MONITOR || !MONITOR->m_activeWorkspace || canvasForMonitor(MONITOR) || canvasSteppedAside(MONITOR) || !MONITOR->logicalBox().containsPoint(MOUSE))
        return false;

    const auto     ID     = WINDOW->metadata().stableID();
    const auto     SAVED  = g_canvasNativeLayout.find(ID);
    const bool     TILE   = SAVED == g_canvasNativeLayout.end() || !SAVED->second.floating;
    const auto     RATIO  = dragGrabRatio;
    const uint32_t BUTTON = clientGestureButton ? clientGestureButton : (Hyprhome::Config::getLeftHanded() ? BTN_RIGHT : BTN_LEFT);

    clearDragPending();
    setCanvasCursor(""); // Hyprland sets its own for the rest of the drag
    clientGestureButton   = 0;
    g_pointerGrabOverview = nullptr;
    if (WINDOW->layoutTarget())
        g_canvasManagedTargets.erase(WINDOW->layoutTarget().get());
    g_canvasNativeLayout.erase(ID);
    g_canvasSpatialLayout.erase(ID);

    moveCanvasWindowToWorkspace(WINDOW, MONITOR->m_activeWorkspace);
    if (const auto TARGET = WINDOW->layoutTarget()) {
        const Vector2D SIZE{std::min(TARGET->position().w, MONITOR->m_size.x * 0.8), std::min(TARGET->position().h, MONITOR->m_size.y * 0.8)};
        TARGET->rememberFloatingSize(SIZE);
        TARGET->setPositionGlobal(CBox{MOUSE - SIZE * RATIO, SIZE});
        TARGET->warpPositionSize();
        g_canvasHandedDrag = SCanvasHandedDrag{.window = WINDOW, .tile = TILE, .button = BUTTON};
        g_layoutManager->beginDragTarget(TARGET, MBIND_MOVE);
    }
    noteCanvasLayoutChanged();
    rebuildPending = true;
    damage();
    return true;
}

bool canvasTakeClientWindowGesture(const PHLWINDOW& window, std::optional<Layout::eRectCorner> resizeEdge) {
    for (const auto& overview : canvases()) {
        if (auto* canvas = canvasOf(overview); canvas && canvas->beginClientWindowGesture(window, resizeEdge))
            return true;
    }
    return false;
}

void CCanvas::beginWindowDrag(PHLWINDOW window) {
    checkpointCanvas();
    const auto WINDOW = canvasWholeWindow(getOverviewWindowToShow(window));
    if (!shouldShowOverviewWindow(WINDOW) || !WINDOW->layoutTarget())
        return;

    g_pseudoFocusedWindow.reset();
    g_pseudoFocusUntil = {};

    closeOnWindow = WINDOW;
    rememberSelection(WINDOW);

    viewWorkspaceOf(WINDOW);

    const auto TARGET = WINDOW->layoutTarget();
    if (Hyprhome::Config::getCanvasFloatOnDrag() && !TARGET->floating()) {
        const auto SPACE = TARGET->space();
        if (const auto ALGO = SPACE ? SPACE->algorithm() : nullptr)
            ALGO->setFloating(TARGET, true, true);
    }
    dragActiveWindow    = WINDOW;
    dragGrabOffsetLocal = Vector2D{};
    dragGrabRatio       = Vector2D{0.5, 0.5};

    if (const auto MONITOR = pMonitor.lock()) {
        const auto WINDOWBOX = getOverviewDragWindowBox(WINDOW, MONITOR, scale->value(), viewOffset->value());
        dragGrabOffsetLocal  = dragStartMouseLocal - WINDOWBOX.pos();
        dragGrabRatio        = Vector2D{
            WINDOWBOX.width > 0.0 ? dragGrabOffsetLocal.x / WINDOWBOX.width : 0.5,
            WINDOWBOX.height > 0.0 ? dragGrabOffsetLocal.y / WINDOWBOX.height : 0.5,
        };
    }

    updateWindowDrag();
}

void CCanvas::updateWindowDrag() {
    if (!dragActiveWindow)
        return;

    for (const auto& overview : canvases()) {
        if (!overview)
            continue;

        overview->requestInputFrame();
        overview->damage();
    }
}

void CCanvas::clearDragPending() {
    dragPendingPrimary = false;
    dragActiveWindow.reset();
    dragGrabOffsetLocal = Vector2D{};
    dragGrabRatio       = Vector2D{0.5, 0.5};
}

void CCanvas::endWindowDrag() {
    const auto WINDOW  = getOverviewWindowToShow(dragActiveWindow.lock());
    const auto TARGET  = WINDOW ? WINDOW->layoutTarget() : nullptr;
    const auto MONITOR = pMonitor.lock();

    const auto OVERVIEW    = canvasAt(g_pInputManager->getMouseCoordsInternal());
    auto*      drop        = canvasOf(OVERVIEW);
    const auto DROPMONITOR = drop ? drop->pMonitor.lock() : PHLMONITOR{};

    if (!TARGET || !MONITOR || !DROPMONITOR) {
        clearDragPending();
        damage();
        if (drop && drop != this)
            drop->damage();
        return;
    }

    drop->lastMousePosLocal = getOverviewMousePosLocal(DROPMONITOR);

    // Dropped on another screen's canvas, that screen's camera says which spot
    // is under the pointer.
    const bool OTHERSCREEN = drop != this;
    const auto DRAGBOX     = OTHERSCREEN ? drop->draggedWindowBoxFor(WINDOW, drop->lastMousePosLocal, dragGrabRatio) : draggedWindowBox();
    const auto FACTOR      = std::max(drop->scale->value(), 0.01F) * std::max(DROPMONITOR->m_scale, 0.01F);
    auto       box         = CBox{drop->overviewPointToGlobal(DRAGBOX.pos()), DRAGBOX.size() * (1.F / FACTOR)};
    const auto WORKSPACE   = OTHERSCREEN ? DROPMONITOR->m_activeWorkspace : WINDOW->m_workspace;
    if (Hyprhome::Config::getCanvasAllowWindowOverflow())
        box = drop->snapCanvasWindowBox(box, DROPMONITOR, TARGET);
    else
        box = clampBoxToWorkspace(box, WORKSPACE, DROPMONITOR, WINDOW->presentation().borderSize());

    TARGET->damageEntire();
    TARGET->rememberFloatingSize(box.size());
    TARGET->setPositionGlobal(box);
    TARGET->warpPositionSize();
    TARGET->damageEntire();

    if (WINDOW->m_workspace == DROPMONITOR->m_activeWorkspace) {
        const auto FULLSCREENWINDOW = getOverviewWindowToShow(Fullscreen::controller()->getFullscreenWindow(WINDOW->m_workspace));
        if (shouldShowOverviewWindow(FULLSCREENWINDOW) && FULLSCREENWINDOW->m_workspace == WINDOW->m_workspace)
            drop->emitFullscreenVisibilityState(FULLSCREENWINDOW, true);

        drop->selectOverviewWindow(WINDOW, true);
        g_pseudoFocusedWindow = WINDOW;
        g_pseudoFocusUntil    = Time::steadyNow() + POST_DROP_PSEUDO_FOCUS_DURATION;
    }

    // It belongs to that screen from now on, and is tiled there when the canvas
    // closes.
    if (OTHERSCREEN && valid(DROPMONITOR->m_activeWorkspace))
        moveCanvasWindowHome(WINDOW, DROPMONITOR->m_activeWorkspace);

    clearDragPending();
    rebuildPending = true;
    noteCanvasLayoutChanged();
    damage();
    if (OTHERSCREEN) {
        drop->rebuildPending = true;
        drop->damage();
    }
}
