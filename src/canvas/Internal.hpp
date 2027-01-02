#pragma once

// What the files of the canvas share with each other.

#include "hyprland/Hyprland.hpp"
#include "canvas/Canvas.hpp"
#include "settings/Config.hpp"
#include "render/BarrelShader.hpp"
#include "search/Hud.hpp"
#include "search/Icons.hpp"
#include "settings/Memory.hpp"
#include "search/Navigator.hpp"
#include "settings/Tuning.hpp"
#include "render/CanvasPassElement.hpp"
#include "render/OverviewRender.hpp"
#include "render/Window.hpp"

// Native and spatial geometry are distinct, session-scoped representations.
// Weak references prevent a closed client from being resurrected by restore.
struct SCanvasSavedWindow {
    PHLWINDOWREF                window;
    PHLWORKSPACEREF             workspace;
    CBox                        box;
    bool                        floating;
    Fullscreen::SFullscreenMode fullscreen;
};

// Windows fullscreen on a screen whose canvas stepped aside for them (see
// "Fullscreen on the canvas").
struct SCanvasFullscreen {
    PHLWINDOWREF            window;
    PHLMONITORREF           monitor;
    std::optional<CBox>     request; // what an X11 app last asked for meanwhile (X11 coordinates)
    std::optional<CBox>     before;  // where it was before, as the canvas last drew it
    std::optional<Vector2D> savedCamera;
};

// A window dragged off the canvas onto a screen without one. Hyprland moves it
// from there; the canvas still sees the button and ends the drag.
struct SCanvasHandedDrag {
    PHLWINDOWREF window;
    bool         tile   = false;
    uint32_t     button = 0;
};

// Each window's box when the canvas last drew it outside fullscreen. After
// fullscreen Hyprland centers a floating window on its monitor; the canvas
// puts it back there instead.
struct SCanvasWindowedBox {
    PHLWINDOWREF window;
    CBox         box;
};

// How a workspace was split before the canvas floated its windows. Floating
// them destroys Hyprland's own tree, and tiling them again one by one makes a
// new one of a different shape.
struct SCanvasTile {
    uint64_t                 window   = 0; // stable id; 0 for a split
    bool                     splitTop = false;
    float                    ratio    = 1.F;
    std::vector<SCanvasTile> children;
};

// An X11 app knows its window only by the position the X server holds, and
// the X server delivers pointer input only inside its screen. A canvas
// window's real position can be anywhere in the world, so each X11 window
// reports where it is drawn instead: by the canvas the pointer last used it
// on, else the one showing most of it. Clicks then land, and menus the app
// places itself open next to it (see canvasScreenFixedWindow). Positions the
// app asks for are translated back.
struct SX11Sync {
    PHLWINDOWREF  window;
    PHLMONITORREF owner;
    Vector2D      sent;   // X11 position last reported
    Vector2D      offset; // reported minus real, in X11 coordinates
    bool          valid = false;
    PHLMONITORREF covers; // the monitor the app last asked to cover exactly
};

extern CCanvas*                                                              g_pointerGrabOverview;
extern std::unordered_set<uint32_t>                                          g_topLayerPointerButtons;
extern PHLWINDOWREF                                                          g_pseudoFocusedWindow;
extern Time::steady_tp                                                       g_pseudoFocusUntil;
extern std::unordered_set<const void*>                                       g_canvasManagedTargets;
extern int                                                                   g_canvasInternalFocusDepth;
extern std::unordered_map<uint64_t, SCanvasSavedWindow>                      g_canvasNativeLayout;
extern std::unordered_map<uint64_t, CBox>                                    g_canvasSpatialLayout;
extern std::vector<std::vector<SCanvasSavedWindow>>                          g_canvasUndo;
extern std::vector<std::vector<SCanvasSavedWindow>>                          g_canvasRedo;
extern bool                                                                  g_canvasRestoring;
extern std::string                                                           g_canvasCursorShape; // the cursor override the canvases set; empty: none
extern int                                                                   g_userFollowMouse;
extern std::vector<SCanvasFullscreen>                                        g_canvasFullscreen;
extern std::optional<SCanvasHandedDrag>                                      g_canvasHandedDrag;
extern std::unordered_map<const Desktop::View::CWindow*, SCanvasWindowedBox> g_canvasWindowedBox;
extern Time::steady_tp                                                       g_canvasMemoryRestoreUntil;
extern wl_event_source*                                                      g_popupFadeTimer;

// canvas/Fullscreen.cpp
bool       canvasFullscreenWindow(const PHLWINDOW& window);
void       requestTouchFullscreen(const PHLWINDOW& window);
PHLMONITOR monitorAt(const Vector2D& point);
PHLMONITOR canvasScreenOf(const PHLWINDOW& window);
bool       canvasPointerMoved();
bool       canvasKeepPointerOnFullscreen();
void       canvasReclaimScreen(const PHLMONITOR& monitor);
bool       canvasSteppedAside(const PHLMONITOR& monitor);
void       canvasFullscreenEvent(PHLWINDOW window);
void       canvasFullscreenReset();

// canvas/Windows.cpp
bool                          canvasWindowBleedsOnto(const PHLWINDOW& window, const PHLMONITOR& monitor);
bool                          isScreensaverWindow(const PHLWINDOW& window);
void                          noteCanvasWindowedBox(const PHLWINDOW& window);
Config::Actions::ActionResult setCanvasFloating(const PHLWINDOW& w, bool floating);
void                          moveCanvasWindowToWorkspace(const PHLWINDOW& w, const PHLWORKSPACE& ws);
void                          showWorkspaceOn(const PHLMONITOR& monitor, const PHLWORKSPACE& workspace);
void                          moveCanvasWindowHome(const PHLWINDOW& window, const PHLWORKSPACE& workspace);
PHLWINDOW                     getOverviewWindowToShow(const PHLWINDOW& window);
bool                          shouldShowOverviewWindow(const PHLWINDOW& window);
bool                          canvasHoldsWindow(const PHLWINDOW& window);
bool                          canvasScreenFixedWindow(const PHLWINDOW& window);
bool                          shouldShowPinnedFloatingOverviewWindow(const PHLWINDOW& window);
void                          unconstrainCanvasWindows();
void                          syncWorkspaceGeometry(const PHLWORKSPACE& workspace);
bool                          canvasRehomeWindow(const std::string& args);
bool                          canvasRehome(const PHLWINDOW& window, const PHLWORKSPACE& workspace, bool mayGoHome = true);

// canvas/Embedded.cpp
PHLWINDOW                               canvasEmbedHost(const PHLWINDOW& window);
PHLWINDOW                               canvasWholeWindow(const PHLWINDOW& window); // the host of an embedded one
std::optional<Vector2D>                 canvasHostPosition(const PHLWINDOW& window);
bool                                    canvasNoteEmbedded(const PHLWINDOW& window);
std::optional<CBox>                     canvasEmbeddedRequest(const PHLWINDOW& window, const CBox& box);
std::optional<Vector2D>                 canvasEmbeddedPosition(const PHLWINDOW& window);
void                                    canvasPlaceEmbedded();
std::vector<std::pair<PHLWINDOW, CBox>> canvasEmbeddedIn(const PHLWINDOW& host, const CBox& drawn);
void                                    canvasForgetEmbedded();

// canvas/NativeLayout.cpp
SCanvasSavedWindow         saveCanvasWindow(PHLWINDOW w);
void                       captureCanvasTiling(const PHLWORKSPACE& workspace);
std::optional<SCanvasTile> canvasTilingOf(const PHLWORKSPACE& workspace);
void                       setCanvasTiling(const PHLWORKSPACE& workspace, const SCanvasTile& tiling);
void                       restoreCanvasNativeLayout(const PHLMONITOR& only = {});
void                       restoreActiveWorkspaceVisibility();

// input/Drag.cpp
void finishCanvasHandedDrag();
bool canvasTakeClientWindowGesture(const PHLWINDOW& window, std::optional<Layout::eRectCorner> resizeEdge);

// input/Forward.cpp
void releaseTopLayerPointerButtons(uint32_t timeMs);
bool isPointOnTopLayer(PHLMONITOR monitor, const Vector2D& MOUSECOORDS);
bool isPointerOnTopLayer(PHLMONITOR monitor);
bool sessionLocked();
bool canvasCursorHidden();
void setCanvasCursor(const std::string& shape);

// input/Capture.cpp
PHLWINDOW               canvasCaptor(); // the window that has captured the mouse
void                    canvasCaptureEnded();
std::optional<Vector2D> canvasLockPosition(void* constraint);
bool                    canvasKeepPointerConfined();
void                    canvasTakeMouse();
void                    canvasGiveMouseBack();

// canvas/Canvas.cpp
void        removeOverview(CCanvas* overview);
CCanvas*    canvasOf(const SP<IOverview>& overview);
CCanvas*    activeCanvasOverview();
std::string jsonString(const std::string& text);
void        disarmCanvasTimers();

// input/Keys.cpp
xkb_keysym_t getOverviewKeysym(const IKeyboard::SKeyEvent& event);
bool         panelHoldsKeyboard();
bool         isTopLayerFocused(PHLMONITOR monitor);
bool         altHeld();

// canvas/Geometry.cpp
CBox     getOverviewGlobalBox(CBox globalBox, PHLMONITOR monitor, float scale, const Vector2D& viewOffset, bool round = true);
CBox     getOverviewWindowBox(const PHLWINDOW& window, PHLMONITOR monitor, float scale, const Vector2D& viewOffset, bool round = true);
CBox     getOverviewDragWindowBox(const PHLWINDOW& window, PHLMONITOR monitor, float scale, const Vector2D& viewOffset, bool round = true);
Vector2D getOverviewMousePosLocal(PHLMONITOR monitor);
Vector2D getOverviewPointLocal(PHLMONITOR monitor, const Vector2D& global);
bool     isOverviewPointerOnMonitor(PHLMONITOR monitor);
CBox     getOverviewWorkspaceBox(PHLMONITOR monitor, float scale, const Vector2D& viewOffset);
CBox     clampBoxToWorkspace(CBox box, PHLWORKSPACE workspace, PHLMONITOR fallbackMonitor, float margin = 0.F);
bool     overviewBoxIntersectsMonitor(const CBox& box, PHLMONITOR monitor);
double   overviewBoxCenterDistanceSquared(const CBox& a, const CBox& b);

// search/Search.cpp
void endNavigatorSessionIfIdle();
void disarmCanvasSwitcher();

// hyprland/X11.cpp
SP<CXWaylandSurface> canvasX11SurfaceForXID(uint32_t xid);
SP<CXWaylandSurface> x11SurfaceOf(const PHLWINDOW& window);
PHLWINDOW            canvasX11WindowOf(const SP<CXWaylandSurface>& surface);
SX11Sync*            x11Sync(const PHLWINDOW& window, bool create);
CBox                 canvasX11Configure(void* surface, const CBox& box);
CBox                 canvasX11Request(void* windowPtr, CBox box);
void                 canvasResyncX11Windows();
bool                 isX11Menu(const PHLWINDOW& window);
void                 canvasReleaseX11Windows();
void                 canvasPlaceX11Menu(const PHLWINDOW& window);

// canvas/Fill.cpp
std::string         canvasCommand(const std::string& request);
bool                canvasTogglePin(PHLWINDOW window);
bool                canvasToggleFill(PHLWINDOW window);
std::optional<CBox> canvasBoxBeforeFill(const PHLWINDOW& window); // only while it fills the screen

// hyprland/Popups.cpp
std::optional<CBox> canvasPopupConstraint(const PHLWINDOW& window);
bool                canvasRepositionPopup(Desktop::View::CPopup* popup);
void                schedulePopupFadeFrame();

// hyprland/Overrides.cpp
PHLWINDOW getOverviewFullscreenVisibilityWindow(const PHLWORKSPACE& workspace, const PHLWINDOW& fallback);

// canvas/Undo.cpp
std::vector<SCanvasSavedWindow> captureCanvasSnapshot();
void                            applyCanvasSnapshot(const std::vector<SCanvasSavedWindow>& snapshot);

// canvas/Actions.cpp
void registerActions();
void cancelPendingActions();
bool openCanvasOverview(PHLMONITOR monitor);
void requestFlightDeckNative(PHLWINDOW window, Fullscreen::eFullscreenMode mode);

// restore/Spots.cpp
bool isRestoreSpot(const PHLWINDOW& window);
bool canvasTile(const std::string& args);
bool canvasTrade(const std::string& args);
void canvasRefillSpot(const PHLWINDOW& closing);
void scheduleParkedRescue();
void cancelParkedRescue();
void scheduleParkedRescue();

// restore/Start.cpp
void cancelRestoreStart();

// canvas/Arrows.cpp
bool canvasNavigate(const std::string& direction);
bool canvasSend(const std::string& direction);
