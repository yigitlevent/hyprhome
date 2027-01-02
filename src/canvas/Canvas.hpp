#pragma once

#define WLR_USE_UNSTABLE

#include "globals.hpp"
#include <hyprland/src/desktop/DesktopTypes.hpp>
#include <hyprland/src/helpers/AnimatedVariable.hpp>
#include <hyprland/src/helpers/signal/Signal.hpp>
#include <hyprland/src/event/EventBus.hpp>
#include <hyprland/src/helpers/time/Time.hpp>
#include <hyprland/src/layout/LayoutManager.hpp>
#include <hyprland/src/render/Framebuffer.hpp>
#include <hyprland/src/render/types.hpp>
#include <chrono>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <vector>

#include "settings/Config.hpp"
#include "canvas/IOverview.hpp"

class CMonitor;
struct wl_event_source;

class CCanvas : public IOverview {
  public:
    CCanvas(PHLWORKSPACE startedOn_, bool swipe = false, PHLMONITOR monitor = {});
    ~CCanvas() override;

    void render() override;
    void damage() override;
    void requestInputFrame() override;
    void markBlurDirty();
    void markBackdropBlurDirty();
    void onDamageReported() override;
    bool shouldHandleSurfaceDamage(SP<CWLSurfaceResource> surface) override;
    bool shouldAllowSurfaceFrame(SP<CWLSurfaceResource> surface, const Time::steady_tp& now) override;
    bool shouldAllowRealtimePreviewSchedule() override;
    bool shouldSuppressRenderDamage() const override;
    void onPreRender() override;

    void setClosing(bool closing) override;

    void resetSwipe() override;
    void onSwipeUpdate(double delta) override;
    void onSwipeEnd() override;

    // close without a selection
    void               close() override;
    bool               isClosing() const override;
    void               reopen() override;
    bool               moveSelection(const std::string& direction) override;
    bool               windowDispatcherAction(const std::string& action) override;
    bool               placeWindowOnCanvasCell(int x, int y);
    bool               setCanvasViewport(int x, int y);
    bool               arrangeCanvasWindows();
    bool               scatterCanvasWindows();
    const std::string& canvasPlacementError() const;
    float              overviewProgress() const;
    float              distortionProgress() const;
    void               refreshCanvasSettings();
    bool               flightDeckAction(const std::string& action);
    bool               tunerKeyAction(uint32_t keysym, Input::ModifierMask mods, const std::string& text);
    bool               navigatorKeyAction(uint32_t keysym, Input::ModifierMask mods, const std::string& text, bool repeat);
    bool               openNavigator(const std::string& query = {});
    void               rememberCamera();
    void               endSearch();
    void               landOnWindow(PHLWINDOW window);
    void               summonWindow(PHLWINDOW window);
    void               revertAllNavigation();
    void               fitAllWindows();
    void               panCamera(const Vector2D& direction);
    void               zoomCameraBy(float factor);
    bool               nudgeWindow(PHLWINDOW window, const Vector2D& direction, bool checkpoint);
    bool               canvasRedo();
    bool               switchWindow(int direction);
    void               revealSwitcher();
    void               finishSwitcher(bool cancel = false);
    void               noteCanvasLayoutChanged();
    void               noteWindowMovedHere(const PHLWINDOW& window, bool mayGoHome = true); // null: one moved elsewhere
    Vector2D           restingCameraOffset() const;
    float              restingZoom() const;
    void               warpCameraOffset(const Vector2D& offset);
    void               placeInView(const PHLWINDOW& window, const Vector2D& size);
    CBox               snapCanvasWindowBox(const CBox& box, PHLMONITOR monitor, const SP<Layout::ITarget>& target = nullptr, bool grow = false) const;
    bool               followCanvasWindow(PHLWINDOW window, bool syncFocus, bool animate = true);
    void               checkpointCanvas();

    void fullRender() override;
    void syncAnimationConfig() override;

    // Popups: Hyprland places and fades them in the window's real
    // coordinates, which on the canvas are not where the window is drawn.
    // The screen box (global logical) as this canvas shows it, in those
    // real coordinates; nullopt when this is not a canvas desktop.
    std::optional<CBox> canvasScreenToWorld(const CBox& screenGlobal, bool atGoal = false) const;
    CBox                canvasWorldToScreen(const CBox& world) const;
    bool                canvasDrawsWindow(const PHLWINDOW& window) const;
    // Shadows the free function on purpose: everything a canvas does with "its"
    // windows (draw, hit, map, place, search) goes through this one check.
    bool                  shouldShowOverviewWindow(const PHLWINDOW& window) const;
    CCanvas*              otherCanvasOf(const PHLWINDOW& window) const;
    static const CCanvas* canvasFrameOwner(const PHLWINDOW& window);
    bool                  canvasPopupFading() const;
    // X11 windows: where this canvas draws a window (global logical), and
    // making this canvas the one an X11 window reports its position from.
    CBox        canvasDrawnGlobalBox(const PHLWINDOW& window, bool atGoal = false) const; // atGoal: once the camera has arrived
    static bool canvasWindowOnScreen(const PHLWINDOW& window, double share = 0.9);
    // Make a window this canvas's selection and focus it, camera untouched.
    void canvasAdoptFocus(const PHLWINDOW& window);
    // At 100%, where windows are drawn 1:1.
    bool  canvasAtRestZoom() const;
    float canvasZoom() const;
    void  canvasClaimX11Window(const PHLWINDOW& window);
    // A client asked to be moved (or resized from an edge) by its own
    // title bar; run the canvas's drag with the button the app was pressed with.
    bool       takeOverNativeDrag();
    bool       handOffWindowDrag();
    bool       beginClientWindowGesture(PHLWINDOW window, std::optional<Layout::eRectCorner> resizeEdge);
    PHLMONITOR canvasMonitor() const {
        return pMonitor.lock();
    }

  private:
    // Input (input/)
    void onMouseMove(Event::SCallbackInfo& info);
    void onMouseButton(const IPointer::SButtonEvent& event, Event::SCallbackInfo& info);
    void onCanvasButton(const IPointer::SButtonEvent& event);
    void focusScreen();
    void onMouseAxis(const IPointer::SAxisEvent& event, Event::SCallbackInfo& info);
    void onTouchDown(const ITouch::SDownEvent& event, Event::SCallbackInfo& info);
    void onTouchMove(const ITouch::SMotionEvent& event, Event::SCallbackInfo& info);
    void onTouchEnd(int32_t finger, bool lifted, Event::SCallbackInfo& info);
    void onTouchSelect(Event::SCallbackInfo& info);
    void onPinchBegin(Event::SCallbackInfo& info);
    void onPinchUpdate(const IPointer::SPinchUpdateEvent& event, Event::SCallbackInfo& info);
    void onPinchEnd(Event::SCallbackInfo& info);
    void onKeyboardKey(const IKeyboard::SKeyEvent& event, Event::SCallbackInfo& info);

    void onWindowOpen(const PHLWINDOW& window);
    void onWindowClose(const PHLWINDOW& window);
    void onWindowActive(const PHLWINDOW& window, Desktop::eFocusReason reason);
    void focusAfterClose();
    void scheduleRebuild();

    void rebuildWorkspaceImages();
    void seedRememberedSelections();
    void redrawAll(bool forcelowres = false);
    void renderGlobalWallpaper(PHLMONITOR monitor, const Time::steady_tp& now);
    // Parallax: the wallpaper as a far layer, shifted by a fraction of the
    // camera's movement and scaled with the zoom. Inactive leaves it untouched.
    struct SBackdropTransform {
        Vector2D offset; // device px
        float    scale  = 1.F;
        bool     active = false;
    };
    SBackdropTransform canvasBackdropTransform(PHLMONITOR monitor, float renderScale) const;
    bool               updateBackdropSharpCache(PHLMONITOR monitor, const Time::steady_tp& now);
    void               renderBackdropTiled(PHLMONITOR monitor, const SP<Render::ITexture>& texture, float alpha, const SBackdropTransform& transform);
    void               updateBackdropBlurCache(PHLMONITOR monitor, int wallpaperMode, const Time::steady_tp& now);
    void               renderBackdropBlurCache(PHLMONITOR monitor, float alpha, const SBackdropTransform& transform);
    void               renderCanvasBackgroundDim(PHLMONITOR monitor);
    void               renderCanvasGrid(PHLMONITOR monitor, float renderScale);
    void               renderCanvasMinimap(PHLMONITOR monitor);
    CBox               currentCanvasViewportWorld() const;
    bool               handleNavigatorKey(const IKeyboard::SKeyEvent& event, uint32_t keysym, Input::ModifierMask mods);
    void               followNavigatorSelection();
    bool               navigatorOwnsPointer() const;
    bool               canvasTakesScroll();
    Time::steady_tp    lastCanvasScroll = {};
    bool               canvasOwnsScroll = false;
    bool               showsNavigatorHud() const;
    void               updateNavigatorHover();
    void               updateCanvasCursor();
    void               pointerLeft();
    void               leaveNavigatorPointer();
    Vector2D           canvasCameraOffsetFor(const PHLWINDOW& window, float zoom, bool navigating) const;
    void               renderNavigatorWindowOverlay(PHLMONITOR monitor, PHLWINDOW window, const CBox& windowBox);
    void               renderNavigatorReticle(PHLMONITOR monitor, const Time::steady_tp& now);
    void               renderNavigatorHud(PHLMONITOR monitor);
    bool               jumpCanvasMinimap(const Vector2D& rawLocal);
    CBox               canvasArrangeButtonBox() const;
    void               renderCanvasViewport(PHLMONITOR monitor, float renderScale);
    void               renderCanvasDesktopScene(PHLMONITOR monitor, float renderScale, const Time::steady_tp& now);
    void               renderChromeLayers(PHLMONITOR monitor, const Time::steady_tp& now);
    void       renderWindowLive(PHLMONITOR monitor, PHLWINDOW window, const CBox& windowBox, float renderScale, const Time::steady_tp& now, const CBox* workspaceBox = nullptr,
                                bool dragged = false);
    void       renderDraggedWindow(PHLMONITOR monitor, float renderScale, const Time::steady_tp& now);
    bool       selectOverviewWindow(PHLWINDOW window, bool syncFocus = false);
    bool       selectWindowAtOverviewCursor(bool syncFocus = false);
    PHLWINDOW  windowClosestToWorkspaceCenter(size_t workspaceIdx) const;
    void       rememberSelection(PHLWINDOW window);
    void       syncSelectionToViewport();
    void       syncFocusedSelection();
    PHLWINDOW  windowAtOverviewPoint(const Vector2D& point) const;
    PHLWINDOW  windowAtOverviewCursor();
    void       viewWorkspaceOf(const PHLWINDOW& window);
    CBox       canvasDesktopWindowBox(const PHLWINDOW& window, bool atGoal = false) const;
    PHLWINDOW  canvasDesktopWindowAtPoint(const Vector2D& point, CBox* renderedBox = nullptr, Vector2D* surfaceLocal = nullptr) const;
    void       zoomCanvasAt(const Vector2D& point, float requestedZoom, bool animate = false);
    bool       manageCanvasWindow(PHLWINDOW window, bool placeNew, bool mayGoHome = true);
    void       adoptStrayWindows();
    void       ensureCanvasKeyboardFocus(PHLWINDOW window = {});
    void       seedCanvasWindows();
    void       forwardCanvasPointerMotion(uint32_t timeMs = 0);
    bool       forwardCanvasPointerButton(const IPointer::SButtonEvent& event);
    bool       forwardCanvasPointerAxis(const IPointer::SAxisEvent& event);
    CBox       freeSpotInView(const PHLWINDOW& window, const Vector2D& size) const;
    void       settleWindowsOnGrid();
    void       rememberView();
    void       noteViewChanged();
    Vector2D   overviewPointToGlobal(const Vector2D& pointLocal) const;
    CBox       draggedWindowBox() const;
    CBox       draggedWindowBoxFor(PHLWINDOW window, const Vector2D& pointLocal, const Vector2D& grabRatio) const;
    CBox       draggedWindowGlobalBox() const;
    float      dragPreviewScale() const;
    void       clearDragPending();
    void       beginWindowDrag(PHLWINDOW window);
    void       updateWindowDrag();
    void       endWindowDrag();
    CBox       resizedWindowBox() const;
    void       beginWindowResize();
    void       updateWindowResize();
    void       endWindowResize();
    void       updateScrollingPan();
    void       beginScrollingPan();
    void       endScrollingPan();
    void       endTouchPan();
    void       forceSurfaceVisibility(SP<CWLSurfaceResource> surface);
    void       forceWindowSurfaceVisibility(PHLWINDOW window);
    void       forceWindowVisible(PHLWINDOW window);
    void       forceLayersAboveFullscreen();
    void       restoreForcedSurfaceVisibility();
    void       restoreForcedWindowVisibility();
    void       restoreForcedLayerVisibility();
    void       applyWorkspaceAnimationOverrides();
    void       restoreWorkspaceAnimationOverrides();
    void       forceWorkspaceAlphaVisible();
    void       forceWorkspaceWindowsDecoRecalc(const PHLWORKSPACE& workspace);
    void       emitFullscreenVisibilityState(PHLWINDOW window, bool hideFullscreen);
    void       applyInputConfigOverrides();
    void       restoreInputConfigOverrides();
    void       transferSharedStateOwnership();
    size_t     activeWorkspaceIndex() const;
    void       sendOverviewFrameCallbacks(const Time::steady_tp& now);
    bool       shouldAllowRealtimePreviewFrame() const;
    void       scheduleMinimumPreviewFrame();
    void       schedulePreviewFrameAfter(std::chrono::milliseconds delay);
    void       scheduleRealtimePreviewFrame();
    static int realtimePreviewTimerCallback(void* data);

    size_t                   viewportCurrentWorkspace = 0;
    std::string              canvasPlacementFailure;
    bool                     rebuildPending             = false;
    bool                     refocusAfterClose          = false; // Hyprland chose a window because one closed
    bool                     closedDialog               = false;
    bool                     leftUnfocused              = false; // no window in view to focus: until one is chosen
    bool                     overviewBlurDirty          = true;
    bool                     backdropBlurDirty          = true;
    bool                     overviewBlurStateValid     = false;
    float                    lastOverviewBlurScale      = 1.F;
    int                      lastBackdropWallpaperMode  = -1;
    float                    lastBackdropBlurStrength   = -1.F;
    bool                     lastBackdropBlurEnabled    = false;
    Vector2D                 lastOverviewBlurViewOffset = Vector2D{};
    SP<Render::IFramebuffer> backdropBlurFB;
    SP<Render::IFramebuffer> backdropSharpFB;
    bool                     backdropSharpDirty = true;

    struct SWorkspaceImage {
        PHLWORKSPACE              pWorkspace;
        std::vector<PHLWINDOWREF> windows;
    };

    Vector2D lastMousePosLocal = Vector2D{}; // monitor-local pixel space

    PHLWINDOWREF closeOnWindow;
    PHLWINDOWREF dragActiveWindow;
    PHLWINDOWREF resizePendingWindow;
    PHLWINDOWREF resizeActiveWindow;

    Vector2D            dragStartMouseLocal                = Vector2D{};
    Vector2D            dragGrabOffsetLocal                = Vector2D{};
    Vector2D            dragGrabRatio                      = Vector2D{0.5, 0.5};
    Vector2D            resizeStartMouseLocal              = Vector2D{};
    Vector2D            resizeLastMouseLocal               = Vector2D{};
    Vector2D            scrollingPanLastMouseLocal         = Vector2D{};
    CBox                resizeOriginalBox                  = CBox{};
    Layout::eRectCorner resizeCorner                       = Layout::CORNER_NONE;
    bool                dragPendingPrimary                 = false;
    bool                resizePointerDown                  = false;
    bool                scrollingPanPointerDown            = false;
    bool                emittingFullscreenVisibilityState  = false;
    bool                inputConfigOverridden              = false;
    bool                realtimePreviewTimerArmed          = false;
    bool                realtimePreviewFrameQueued         = false;
    bool                selectedWorkspaceFramePending      = false;
    bool                inputFramePending                  = false;
    bool                sendingOverviewFrameCallbacks      = false;
    int                 previousNoWarps                    = 0;
    int                 previousWarpOnChangeWorkspace      = 0;
    int                 previousWarpOnToggleSpecial        = 0;
    int                 previousWarpBackAfterNonMouseInput = 0;
    int                 previousFollowMouse                = 0;
    int                 previousFloatSwitch                = 0;

    std::vector<SP<SWorkspaceImage>>              images;
    std::vector<PHLWINDOWREF>                     pinnedFloatingWindows;
    std::unordered_map<WORKSPACEID, PHLWINDOWREF> rememberedSelection;

    struct SForcedSurfaceVisibility {
        WP<CWLSurfaceResource> surface;
        CRegion                visibleRegion;
    };
    std::vector<SForcedSurfaceVisibility> forcedSurfaceVisibility;

    struct SForcedWindowVisibility {
        PHLWINDOWREF window;
        bool         hidden = false;
    };
    std::vector<SForcedWindowVisibility> forcedWindowVisibility;

    struct SForcedLayerVisibility {
        PHLLSREF layer;
        bool     aboveFullscreen = true;
        float    alpha           = 1.F;
    };
    std::vector<SForcedLayerVisibility> forcedLayerVisibility;

    struct SWorkspaceAnimationConfig {
        std::string                                    name;
        Hyprutils::Animation::SAnimationPropertyConfig config;
    };
    std::vector<SWorkspaceAnimationConfig> savedWorkspaceAnimationConfigs;
    bool                                   workspaceAnimationsOverridden = false;
    bool                                   sharedStateOwner              = false;

    PHLWORKSPACE startedOn;

    PHLANIMVAR<float>    scale;
    PHLANIMVAR<float>    transitionProgress;
    PHLANIMVAR<Vector2D> viewOffset;
    struct SCamera {
        Vector2D offset;
        float    zoom = 1.F;
    };
    std::optional<SCamera>                             returnCamera;         // before the search, for Escape
    float                                              openZoom     = 1.F;   // the zoom this canvas opens with
    bool                                               minimapShown = false; // the lens shader was last given a visible minimap
    SP<Hyprutils::Animation::SAnimationPropertyConfig> overviewAnimationConfig;
    Time::steady_tp                                    lastRealtimePreviewFrame = {};
    Time::steady_tp                                    realtimePreviewTimerDue  = {};
    wl_event_source*                                   realtimePreviewTimer     = nullptr;

    bool                         closing                    = false;
    bool                         closeApplied               = false; // close() has run its teardown; guards against double-invocation
    bool                         spacePanHeld               = false;
    bool                         ctrlPan                    = false; // CTRL + main button is down: a pan, or a click for the app
    bool                         canvasPinching             = false;
    bool                         canvasArrangeButtonPressed = false;
    float                        canvasPinchStartZoom       = 1.F;
    PHLWINDOWREF                 navigatorHoverWindow;
    std::unordered_set<uint32_t> swallowedButtons;
    // After a keyboard jump the pointer is usually resting on some other
    // window; hover focus waits until it actually enters a different one.
    bool                         hoverFocusSettling   = false;
    bool                         hoverFocusSettleSeen = false;
    PHLWINDOWREF                 hoverFocusSettleWindow;
    PHLWINDOWREF                 canvasForwardedPointerWindow;
    WP<CWLSurfaceResource>       canvasForwardedPointerSurface;
    std::unordered_set<uint32_t> canvasForwardedPointerButtons;
    uint32_t                     clientGestureButton = 0; // held button of a move/resize the app asked for
    // Leftover high-resolution wheel units, in 1/120 of a notch.
    int32_t         canvasWheelValue120Accum = 0;
    wl_pointer_axis canvasWheelAccumAxis     = WL_POINTER_AXIS_VERTICAL_SCROLL;
    uint32_t        canvasWheelAccumTimeMs   = 0;

    CHyprSignalListener mouseMoveHook;
    CHyprSignalListener mouseButtonHook;
    CHyprSignalListener touchMoveHook;
    CHyprSignalListener touchDownHook;
    CHyprSignalListener touchUpHook;
    CHyprSignalListener touchCancelHook;
    // Touchscreen pan of the empty canvas: the finger doing it, where it last
    // was, and any extra fingers being ignored until they lift.
    int32_t  touchPanId        = -1;
    Vector2D touchPanLastLocal = Vector2D{};
    // Set while that finger sits on a window in the zoomed-out view and has
    // not moved yet: lifting it there lands on the window.
    PHLWINDOWREF                touchTapWindow;
    Vector2D                    touchTapStartLocal = Vector2D{};
    std::unordered_set<int32_t> touchSwallowed;
    CHyprSignalListener         mouseAxisHook;
    CHyprSignalListener         pinchBeginHook;
    CHyprSignalListener         pinchUpdateHook;
    CHyprSignalListener         pinchEndHook;
    CHyprSignalListener         windowOpenHook;
    CHyprSignalListener         windowCloseHook;
    CHyprSignalListener         windowMoveHook;
    CHyprSignalListener         windowActiveHook;
    CHyprSignalListener         keyboardKeyHook;
    CHyprSignalListener         workspaceCreatedHook;
    CHyprSignalListener         workspaceRemovedHook;

    bool swipe = false;

    friend class CCanvasPassElement;
};

// The shared canvas decouples a window's Hyprland owner from the output whose
// camera the user is operating. Directional key dispatch must resolve through
// this interaction camera before looking at ordinary window focus.
void disarmCanvasSwitcher();
void disarmCanvasTimers();
