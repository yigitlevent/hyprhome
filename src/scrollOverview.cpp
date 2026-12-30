#include "scrollOverview.hpp"
#include <algorithm>
#include <any>
#include <array>
#include <chrono>
#include <cctype>
#include <dlfcn.h>
#include <unistd.h>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <functional>
#include <limits>
#include <map>
#include <optional>
#include <random>
#include <set>
#include <string_view>
#include <unordered_set>
#include <linux/input-event-codes.h>
#include <state/MonitorState.hpp>
#include <state/WorkspaceState.hpp>
#define private public
#define protected public
#include <hyprland/src/render/Renderer.hpp>
#include <hyprland/src/Compositor.hpp>
#include <hyprland/src/config/ConfigValue.hpp>
#include <hyprland/src/config/ConfigManager.hpp>
#include <hyprland/src/config/shared/actions/ConfigActions.hpp>
#include <hyprland/src/config/shared/animation/AnimationTree.hpp>
#include <hyprland/src/config/shared/complex/ComplexDataTypes.hpp>
#include <hyprland/src/protocols/PointerConstraints.hpp>
#include <hyprland/src/protocols/core/Subcompositor.hpp>
#include <hyprland/src/pointer/PointerController.hpp>
#include <hyprland/src/event/EventBus.hpp>
#include <hyprland/src/animation/AnimationManager.hpp>
#include <hyprland/src/ipc/s2/S2.hpp>
#include <hyprland/src/managers/input/InputManager.hpp>
#include <hyprland/src/keybinds/Manager.hpp>
#include <hyprland/src/managers/SeatManager.hpp>
#include <hyprland/src/managers/SessionLockManager.hpp>
#include <hyprland/src/layout/LayoutManager.hpp>
#include <hyprland/src/layout/algorithm/Algorithm.hpp>
#include <hyprland/src/layout/space/Space.hpp>
#include <hyprland/src/layout/target/Target.hpp>
#include <hyprland/src/layout/algorithm/tiled/dwindle/DwindleAlgorithm.hpp>
#include <hyprland/src/layout/algorithm/tiled/scrolling/ScrollingAlgorithm.hpp>
#include <hyprland/src/desktop/state/GlobalWindowController.hpp>
#include <hyprland/src/pointer/cursor/CursorShapeOverrideController.hpp>
#include <hyprland/src/desktop/state/FocusState.hpp>
#include <hyprland/src/desktop/view/Group.hpp>
#include <hyprland/src/desktop/view/window/Window.hpp>
#include <hyprland/src/desktop/view/window/WindowPresentation.hpp>
#include <hyprland/src/desktop/view/window/WindowGroupMembership.hpp>
#include <hyprland/src/desktop/view/window/WindowBackend.hpp>
#include <hyprland/src/desktop/view/window/X11Backend.hpp>
#include <hyprland/src/desktop/view/WLSurface.hpp>
#include <hyprland/src/desktop/view/LayerSurface.hpp>
#include <hyprland/src/desktop/view/Popup.hpp>
#include <hyprland/src/xwayland/XSurface.hpp>
#include <hyprland/src/managers/XWaylandManager.hpp>
#include <hyprland/src/desktop/state/WindowState.hpp>
#include <hyprland/src/desktop/state/ViewState.hpp>
#include <hyprland/src/workspace/RegularWorkspace.hpp>
#include <hyprland/src/managers/fullscreen/FullscreenController.hpp>
#include <hyprland/src/protocols/LayerShell.hpp>
#include <hyprland/src/devices/IKeyboard.hpp>
#include <hyprland/src/input/Keys.hpp>
#include <hyprland/src/keybinds/Resolver.hpp>
#include <hyprland/src/helpers/math/Math.hpp>
#include <hyprland/src/helpers/time/Time.hpp>
#include <hyprland/src/plugins/PluginSystem.hpp>
#include <hyprland/src/render/pass/BorderPassElement.hpp>
#include <hyprland/src/render/pass/Pass.hpp>
#include <hyprland/src/render/pass/ClearPassElement.hpp>
#include <hyprland/src/render/pass/PreBlurElement.hpp>
#include <hyprland/src/render/pass/RectPassElement.hpp>
#include <hyprland/src/render/pass/RendererHintsPassElement.hpp>
#include <hyprland/src/render/pass/SurfacePassElement.hpp>
#include <hyprland/src/render/pass/TexPassElement.hpp>
#include <hyprland/src/render/types.hpp>
#include <hyprland/src/render/decorations/CHyprBorderDecoration.hpp>
#include <hyprland/src/render/decorations/CHyprDropShadowDecoration.hpp>
#include <hyprland/src/render/decorations/CHyprInnerGlowDecoration.hpp>
#include <hyprland/src/render/decorations/CHyprGroupBarDecoration.hpp>
#include <hyprland/src/render/decorations/DecorationPositioner.hpp>
#include <hyprutils/utils/ScopeGuard.hpp>
#undef protected
#undef private
#include "Config.hpp"
#include "BarrelShader.hpp"
#include "Hud.hpp"
#include "Icons.hpp"
#include "Memory.hpp"
#include "Navigator.hpp"
#include "Tuning.hpp"
#include "OverviewPassElement.hpp"
#include "OverviewRender.hpp"
#include "Window.hpp"

static PHLWINDOW getOverviewFullscreenVisibilityWindow(const PHLWORKSPACE& workspace, const PHLWINDOW& fallback = {});
static constexpr auto        POST_DROP_PSEUDO_FOCUS_DURATION = std::chrono::milliseconds(100);
static CScrollOverview*             g_pointerGrabOverview = nullptr;
static std::unordered_set<uint32_t> g_topLayerPointerButtons;
static PHLWINDOWREF                 g_pseudoFocusedWindow;
static Time::steady_tp              g_pseudoFocusUntil = {};
static std::unordered_set<const void*> g_canvasManagedTargets;
static PHLMONITORREF                g_canvasKeyboardNavigationMonitor;
static PHLMONITORREF                g_canvasActiveCameraMonitor;
static int                          g_canvasInternalFocusDepth = 0;
// Native and spatial geometry are distinct, session-scoped representations.
// Weak references prevent a closed client from being resurrected by restore.
struct SCanvasSavedWindow {
    PHLWINDOWREF window;
    PHLWORKSPACEREF workspace;
    CBox box;
    bool floating;
    Fullscreen::SFullscreenMode fullscreen;
};
static std::unordered_map<uint64_t, SCanvasSavedWindow> g_canvasNativeLayout;
static std::unordered_map<uint64_t, CBox> g_canvasSpatialLayout;
static std::vector<std::vector<SCanvasSavedWindow>> g_canvasUndo;
static std::vector<std::vector<SCanvasSavedWindow>> g_canvasRedo;
static bool g_canvasRestoring = false;
static std::unordered_map<std::string, Vector2D> g_canvasCameraBookmarks;
static std::string g_canvasCursorShape; // the cursor override the canvases set; empty: none
static int g_userFollowMouse = 1; // input:follow_mouse as set before the canvas turned it off
// Windows fullscreen on a screen whose canvas stepped aside for them (see
// "Fullscreen on the canvas").
struct SCanvasFullscreen {
    PHLWINDOWREF            window;
    PHLMONITORREF           monitor;
    std::optional<CBox>     request; // what an X11 app last asked for meanwhile (X11 coordinates)
    std::optional<CBox>     before;  // where it was before, as the canvas last drew it
    std::optional<Vector2D> savedCamera;
};
static std::vector<SCanvasFullscreen> g_canvasFullscreen;
void unconstrainCanvasWindows();
bool canvasSteppedAside(const PHLMONITOR& monitor);
static bool canvasFullscreenWindow(const PHLWINDOW& window) {
    return window && std::ranges::any_of(g_canvasFullscreen, [&window](const auto& entry) { return entry.window.lock() == window; });
}
// Canvas windows are real windows at real coordinates, so they can lie over a
// screen that has no canvas. They don't belong there: not drawn, not clickable.
bool canvasWindowBleedsOnto(const PHLWINDOW& window, const PHLMONITOR& monitor) {
    if (!window || !monitor || scrollOverviews().empty() || g_canvasRestoring || scrollOverviewForMonitor(monitor))
        return false;
    // Never hide a window on its own screen, whatever the canvas remembers.
    const auto OWN = window->m_monitor.lock();
    return OWN && OWN != monitor && scrollOverviewForMonitor(OWN) && g_canvasNativeLayout.contains(window->metadata().stableID()) && !canvasFullscreenWindow(window) &&
        !windowIsPinned(window);
}
// A window dragged off the canvas onto a screen without one. Hyprland moves it
// from there; the canvas still sees the button and ends the drag.
struct SCanvasHandedDrag {
    PHLWINDOWREF window;
    bool         tile   = false;
    uint32_t     button = 0;
};
static std::optional<SCanvasHandedDrag> g_canvasHandedDrag;
static bool isScreensaverWindow(const PHLWINDOW& window) {
    if (!window)
        return false;
    const auto APPID = window->metadata().appID().empty() ? window->metadata().initialAppID() : window->metadata().appID();
    return APPID == "org.omarchy.screensaver" || APPID.ends_with(".screensaver");
}
// Each window's box when the canvas last drew it outside fullscreen. After
// fullscreen Hyprland centers a floating window on its monitor; the canvas
// puts it back there instead.
struct SCanvasWindowedBox {
    PHLWINDOWREF window;
    CBox         box;
};
static std::unordered_map<const Desktop::View::CWindow*, SCanvasWindowedBox> g_canvasWindowedBox;
static void noteCanvasWindowedBox(const PHLWINDOW& window) {
    if (Fullscreen::controller()->isFullscreen(window))
        return;
    if (g_canvasWindowedBox.size() > 256)
        std::erase_if(g_canvasWindowedBox, [](const auto& entry) { return !entry.second.window.lock(); });
    g_canvasWindowedBox[window.get()] = {.window = window, .box = CBox{window->positionAnimation()->goal(), window->sizeAnimation()->goal()}};
}
// The first canvas of a compositor session restores remembered homes for a
// short while, so apps started at login find their places as they appear.
static bool            g_canvasMemoryStarted     = false;
static Time::steady_tp g_canvasMemoryRestoreUntil = {};
static wl_event_source* g_canvasMemoryTimer       = nullptr;
extern void requestFlightDeckNative(PHLWINDOW window, Fullscreen::eFullscreenMode mode);
void        canvasReleaseX11Windows();

static SCanvasSavedWindow saveCanvasWindow(PHLWINDOW w) {
    return {w, w->m_workspace, w->layoutTarget()->position(), w->layoutTarget()->floating(), Fullscreen::controller()->getFullscreenModes(w)};
}

// A window and its layout target can disagree about where they live: the
// window holds its workspace, the target holds a space that only weakly holds
// its workspace. If they drift apart and the old workspace is destroyed,
// tiling the window makes Hyprland's layout dereference a null workspace and
// the compositor dies. Re-home such a target before touching its mode.
static bool attachCanvasLayoutTarget(const PHLWINDOW& w) {
    const auto TARGET    = w ? w->layoutTarget() : nullptr;
    const auto WORKSPACE = w ? w->m_workspace : nullptr;
    if (!TARGET || !valid(WORKSPACE) || !WORKSPACE->space())
        return false;
    if (TARGET->space() != WORKSPACE->space() || !TARGET->space()->workspace()) {
        Log::logger->log(Log::WARN, std::format("[spatialoverview] re-attaching window {:x} to the layout of workspace {}", rc<uintptr_t>(w.get()), workspaceIdOf(WORKSPACE)));
        g_layoutManager->newTarget(TARGET, WORKSPACE->space());
    }
    const auto SPACE = TARGET->space();
    return SPACE == WORKSPACE->space() && SPACE->workspace() == WORKSPACE;
}

// Every floating/tiling change the canvas makes goes through here. Tiling
// additionally needs a monitor to tile on; without one the window stays put.
static Config::Actions::ActionResult setCanvasFloating(const PHLWINDOW& w, bool floating) {
    if (!attachCanvasLayoutTarget(w))
        return Config::Actions::actionError("window is not attached to a live workspace");
    if (!floating && (!w->m_workspace->m_monitor || !Desktop::focusState()->monitor()))
        return Config::Actions::actionError("no monitor to tile the window on");
    return Config::Actions::floatWindow(floating ? Config::Actions::TOGGLE_ACTION_ENABLE : Config::Actions::TOGGLE_ACTION_DISABLE, w);
}

// CWindow::moveToWorkspace alone leaves the layout target behind (see above);
// this is the path Hyprland's own movetoworkspace takes.
static void moveCanvasWindowToWorkspace(const PHLWINDOW& w, const PHLWORKSPACE& ws) {
    if (w && valid(ws) && w->m_workspace != ws)
        Desktop::globalWindowController()->moveWindowToWorkspace(w, ws);
    attachCanvasLayoutTarget(w);
}

// A screen shows its own workspaces only. Given another screen's, Hyprland shows
// it on both, and the windows of the one that was there are gone from sight.
static void showWorkspaceOn(const PHLMONITOR& monitor, const PHLWORKSPACE& workspace) {
    if (monitor && valid(workspace) && workspace->m_monitor == monitor)
        monitor->changeWorkspace(workspace, false, true, true);
}

// Give a canvas window to another workspace for good, at the same place on the
// canvas: that is where it goes when the canvas closes.
static void moveCanvasWindowHome(const PHLWINDOW& window, const PHLWORKSPACE& workspace) {
    if (!validMapped(window) || !window->layoutTarget() || !valid(workspace) || Fullscreen::controller()->isFullscreen(window))
        return;
    const auto KEEP = window->layoutTarget()->position();
    moveCanvasWindowToWorkspace(window, workspace);
    if (const auto TARGET = window->layoutTarget()) {
        TARGET->setPositionGlobal(KEEP);
        TARGET->warpPositionSize();
    }
    if (const auto SAVED = g_canvasNativeLayout.find(window->metadata().stableID()); SAVED != g_canvasNativeLayout.end())
        SAVED->second.workspace = window->m_workspace;
}

static void finishCanvasHandedDrag() {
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

// How a workspace was split before the canvas floated its windows. Floating
// them destroys Hyprland's own tree, and tiling them again one by one makes a
// new one of a different shape.
struct SCanvasTile {
    uint64_t                 window   = 0; // stable id; 0 for a split
    bool                     splitTop = false;
    float                    ratio    = 1.F;
    std::vector<SCanvasTile> children;
};
struct SCanvasTiling {
    PHLWORKSPACEREF workspace;
    SCanvasTile     root;
};
static std::vector<SCanvasTiling> g_canvasNativeTiling;

static Layout::Tiled::CDwindleAlgorithm* canvasDwindleOf(const PHLWORKSPACE& workspace) {
    if (!valid(workspace) || !workspace->space() || !workspace->space()->algorithm())
        return nullptr;
    return dc<Layout::Tiled::CDwindleAlgorithm*>(workspace->space()->algorithm()->m_tiled.get());
}

static SP<Layout::Tiled::SDwindleNodeData> canvasTilingRoot(Layout::Tiled::CDwindleAlgorithm* dwindle) {
    const auto IT = std::ranges::find_if(dwindle->m_dwindleNodesData, [](const auto& node) { return node && !node->pParent; });
    return IT == dwindle->m_dwindleNodesData.end() ? nullptr : *IT;
}

static uint64_t canvasTileWindow(const SP<Layout::Tiled::SDwindleNodeData>& node) {
    const auto TARGET = node ? node->pTarget.lock() : nullptr;
    const auto WINDOW = TARGET ? TARGET->window() : nullptr;
    return WINDOW ? WINDOW->metadata().stableID() : 0;
}

static SCanvasTile captureCanvasTile(const SP<Layout::Tiled::SDwindleNodeData>& node) {
    const auto FIRST = node->children[0].lock(), SECOND = node->children[1].lock();
    if (!FIRST || !SECOND)
        return {.window = canvasTileWindow(node)};
    return {.splitTop = node->splitTop, .ratio = node->splitRatio, .children = {captureCanvasTile(FIRST), captureCanvasTile(SECOND)}};
}

// Call before floating the first window of a workspace.
static void captureCanvasTiling(const PHLWORKSPACE& workspace) {
    auto* const DWINDLE = canvasDwindleOf(workspace);
    if (!DWINDLE || std::ranges::any_of(g_canvasNativeTiling, [&workspace](const auto& entry) { return entry.workspace.lock() == workspace; }))
        return;
    if (const auto ROOT = canvasTilingRoot(DWINDLE))
        g_canvasNativeTiling.push_back({workspace, captureCanvasTile(ROOT)});
}

// Splits the workspace as it was. The windows are tiled again by now, so the
// tree has the right windows and number of splits: only the way they hang
// together changes. Windows that have closed are left out, and ones opened on
// the canvas share the last tile, as if opened there.
static void restoreCanvasTiling(const PHLWORKSPACE& workspace, const SCanvasTile& saved) {
    using Node          = SP<Layout::Tiled::SDwindleNodeData>;
    auto* const DWINDLE = canvasDwindleOf(workspace);
    if (!DWINDLE)
        return;

    std::vector<Node> leaves, splits;
    for (const auto& node : DWINDLE->m_dwindleNodesData)
        (node->children[0] ? splits : leaves).push_back(node);
    if (leaves.size() < 2 || splits.size() != leaves.size() - 1)
        return;

    const auto known = [&leaves](this const auto& self, const SCanvasTile& tile) -> bool {
        if (!tile.children.empty())
            return std::ranges::any_of(tile.children, self);
        return tile.window && std::ranges::any_of(leaves, [&tile](const Node& leaf) { return canvasTileWindow(leaf) == tile.window; });
    };
    if (!known(saved))
        return;

    const auto join = [&splits](const Node& first, const Node& second, bool splitTop, float ratio) {
        const auto SPLIT   = splits.back();
        splits.pop_back();
        SPLIT->children    = {first, second};
        SPLIT->splitTop    = splitTop;
        SPLIT->splitRatio  = std::clamp(ratio, 0.1F, 1.9F);
        first->pParent     = SPLIT;
        second->pParent    = SPLIT;
        return SPLIT;
    };
    const auto build = [&](this const auto& self, const SCanvasTile& tile) -> Node {
        if (tile.children.empty()) {
            const auto IT = std::ranges::find_if(leaves, [&tile](const Node& leaf) { return tile.window && canvasTileWindow(leaf) == tile.window; });
            if (IT == leaves.end())
                return nullptr;
            const auto LEAF = *IT;
            leaves.erase(IT);
            return LEAF;
        }
        const auto FIRST = self(tile.children[0]), SECOND = self(tile.children[1]);
        if (!FIRST || !SECOND)
            return FIRST ? FIRST : SECOND;
        return join(FIRST, SECOND, tile.splitTop, tile.ratio);
    };

    auto root = build(saved);
    root->pParent.reset();
    root->box = workspace->space()->workArea();
    root->recalcSizePosRecursive();
    for (const auto& leaf : leaves) {
        auto last = root;
        while (last->children[1])
            last = last->children[1].lock();
        const auto BOX    = last->box;
        const auto PARENT = last->pParent.lock();
        const auto SPLIT  = join(last, leaf, BOX.h > BOX.w, 1.F);
        SPLIT->box        = BOX;
        if (PARENT) {
            SPLIT->pParent      = PARENT;
            PARENT->children[1] = SPLIT;
        } else {
            SPLIT->pParent.reset();
            root = SPLIT;
        }
        SPLIT->recalcSizePosRecursive();
    }
    DWINDLE->recalculate();
}

// Puts windows back as they were before the canvas: all of them, or only those
// that belong on one screen when the canvas stays open on others.
static void restoreCanvasNativeLayout(const PHLMONITOR& only = {}) {
    if (g_canvasNativeLayout.empty()) return;
    g_canvasRestoring = true;
    // Tiling places windows in the order they return to it, so bring them back
    // left to right, then top to bottom, as they were.
    std::vector<typename std::decay_t<decltype(g_canvasNativeLayout)>::value_type*> order;
    const auto stillOnCanvas = [&only](const PHLWORKSPACE& workspace) {
        const auto MONITOR = workspace ? workspace->m_monitor.lock() : nullptr;
        return only && MONITOR && MONITOR != only && (scrollOverviewForMonitor(MONITOR) || canvasSteppedAside(MONITOR));
    };
    for (auto& entry : g_canvasNativeLayout) {
        const auto HOME = entry.second.workspace.lock();
        if (!stillOnCanvas(HOME)) {
            order.push_back(&entry);
            continue;
        }
        // It belongs to a canvas that stays open, so it can't stay behind on
        // the screen that closes.
        if (const auto w = entry.second.window.lock(); validMapped(w) && w->layoutTarget() && w->m_monitor == only && !Fullscreen::controller()->isFullscreen(w)) {
            const auto KEEP = w->layoutTarget()->position();
            moveCanvasWindowToWorkspace(w, HOME);
            w->layoutTarget()->setPositionGlobal(KEEP);
            w->layoutTarget()->warpPositionSize();
        }
    }
    std::ranges::sort(order, [](const auto* a, const auto* b) {
        return a->second.box.x != b->second.box.x ? a->second.box.x < b->second.box.x : a->second.box.y < b->second.box.y;
    });
    for (auto* entry : order) {
        auto& [id, saved] = *entry;
        const auto w = saved.window.lock();
        if (!validMapped(w) || !w->layoutTarget()) continue;
        g_canvasSpatialLayout[id] = w->layoutTarget()->position();
        Fullscreen::controller()->setFullscreenMode(w, Fullscreen::FSMODE_NONE, Fullscreen::FSMODE_NONE);
        if (const auto ws = saved.workspace.lock(); ws && w->m_workspace != ws) moveCanvasWindowToWorkspace(w, ws);
        if (!setCanvasFloating(w, saved.floating)) continue;
        if (saved.floating && w->layoutTarget()) {
            // Clamp recovery geometry to its current output if topology changed.
            auto box = saved.box;
            if (const auto m = w->m_monitor.lock()) {
                box.w = std::min(box.w, m->m_size.x);
                box.h = std::min(box.h, m->m_size.y);
                box.x = std::clamp(box.x, m->m_position.x, m->m_position.x + m->m_size.x - box.w);
                box.y = std::clamp(box.y, m->m_position.y, m->m_position.y + m->m_size.y - box.h);
            }
            w->layoutTarget()->rememberFloatingSize(box.size());
            w->layoutTarget()->setPositionGlobal(box);
            w->layoutTarget()->warpPositionSize();
        }
        Fullscreen::controller()->setFullscreenMode(w, saved.fullscreen.internal, saved.fullscreen.client);
    }
    std::erase_if(g_canvasNativeTiling, [&stillOnCanvas](const auto& entry) {
        const auto WORKSPACE = entry.workspace.lock();
        if (stillOnCanvas(WORKSPACE))
            return false;
        restoreCanvasTiling(WORKSPACE, entry.root);
        return true;
    });
    // Other layouts can bring tiled windows back with neighbours swapped.
    // Trade places until each is where it was.
    const auto samePlace = [](const CBox& a, const CBox& b) { return std::abs(a.x - b.x) < 4 && std::abs(a.y - b.y) < 4; };
    for (auto* entry : order) {
        const auto& saved = entry->second;
        const auto  w     = saved.window.lock();
        if (saved.floating || !validMapped(w) || !w->layoutTarget() || canvasDwindleOf(w->m_workspace) || samePlace(w->layoutTarget()->position(), saved.box))
            continue;
        for (auto* other : order) {
            const auto o = other->second.window.lock();
            if (other == entry || other->second.floating || !validMapped(o) || !o->layoutTarget() || o->m_workspace != w->m_workspace ||
                !samePlace(o->layoutTarget()->position(), saved.box))
                continue;
            g_layoutManager->switchTargets(w->layoutTarget(), o->layoutTarget(), false);
            break;
        }
    }
    if (only) {
        std::vector<uint64_t> restored;
        for (const auto* entry : order) {
            restored.push_back(entry->first);
            if (const auto w = entry->second.window.lock(); w && w->layoutTarget())
                g_canvasManagedTargets.erase(w->layoutTarget().get());
        }
        for (const auto ID : restored)
            g_canvasNativeLayout.erase(ID);
    } else {
        g_canvasNativeLayout.clear();
        g_canvasManagedTargets.clear();
    }
    g_canvasRestoring = false;
}

static std::string canvasLowercase(std::string value) {
    std::ranges::transform(value, value.begin(), [](unsigned char c) { return sc<char>(std::tolower(c)); });
    return value;
}

static std::string canvasCategoryKey(ECanvasWindowCategory category) {
    switch (category) {
        case ECanvasWindowCategory::TERMINAL: return "10-terminals";
        case ECanvasWindowCategory::BROWSER: return "20-browsers";
        case ECanvasWindowCategory::COMMUNICATION: return "30-communication";
        case ECanvasWindowCategory::DEVELOPMENT: return "40-development";
        case ECanvasWindowCategory::FILES_NOTES: return "50-files-notes";
        case ECanvasWindowCategory::MEDIA: return "60-media";
        default: return "90-other";
    }
}

static std::set<std::string> canvasContextTokens(const PHLWINDOW& window) {
    // Words that say nothing about what a window is for, including the user
    // and host names every terminal title carries ("user@host: ~").
    static const std::unordered_set<std::string> STOPWORDS = [] {
        std::unordered_set<std::string> words{
            "about", "agent", "application", "browser", "chrome", "chromium", "claude", "codex", "default", "desktop", "file", "files", "firefox", "foot",
            "google", "home", "https", "inbox", "manager", "mozilla", "new", "notes", "omarchy", "project", "terminal", "untitled", "window", "with",
        };
        if (const char* user = std::getenv("USER"); user && *user)
            words.emplace(canvasLowercase(user));
        if (char host[256] = {}; gethostname(host, sizeof(host) - 1) == 0 && *host)
            words.emplace(canvasLowercase(host));
        return words;
    }();

    std::set<std::string> result;
    const auto TEXT = canvasLowercase(window ? window->metadata().title() + " " + window->metadata().appID() : std::string{});
    std::string token;
    const auto commit = [&] {
        if (token.size() >= 4 && !STOPWORDS.contains(token))
            result.emplace(token);
        token.clear();
    };

    for (const auto c : TEXT) {
        if (std::isalnum(sc<unsigned char>(c)))
            token += c;
        else
            commit();
    }
    commit();
    return result;
}

static void restoreActiveWorkspaceVisibility() {
    for (const auto& monitor : State::monitorState()->monitors()) {
        if (!monitor)
            continue;

        for (const auto& workspace : {monitor->m_activeWorkspace, monitor->m_activeSpecialWorkspace}) {
            if (!workspace)
                continue;

            workspace->setVisible(true);
            workspace->m_alpha->setValueAndWarp(1.F);
            workspace->m_renderOffset->setValueAndWarp(Vector2D{});
        }

        g_pHyprRenderer->damageMonitor(monitor);
    }
}

static void releaseTopLayerPointerButtons(uint32_t timeMs) {
    if (g_topLayerPointerButtons.empty())
        return;

    for (const auto button : g_topLayerPointerButtons)
        g_pSeatManager->sendPointerButton(timeMs, button, WL_POINTER_BUTTON_STATE_RELEASED);

    g_topLayerPointerButtons.clear();
    g_pSeatManager->sendPointerFrame();
}

static void removeOverview(CScrollOverview* overview) {
    const auto PMONITOR = overview ? overview->pMonitor.lock() : PHLMONITOR{};
    unregisterScrollOverview(overview);
    if (scrollOverviews().empty())
        disableScrollOverviewHooks();

    if (PMONITOR) {
        PMONITOR->recheckSolitary();
        g_pHyprRenderer->damageMonitor(PMONITOR);
    }
}

static xkb_keysym_t getOverviewKeysym(const IKeyboard::SKeyEvent& event) {
    const auto PKEYBOARD = g_pSeatManager->m_keyboard.lock();

    if (!PKEYBOARD)
        return XKB_KEY_NoSymbol;

    xkb_state* const STATE = PKEYBOARD->m_resolveBindsBySym && PKEYBOARD->m_xkbSymState ? PKEYBOARD->m_xkbSymState : PKEYBOARD->m_xkbState;

    if (!STATE)
        return XKB_KEY_NoSymbol;

    return xkb_state_key_get_one_sym(STATE, event.keycode + 8);
}

static bool isTopLayerFocused(PHLMONITOR monitor) {
    const auto FOCUSEDSURFACE = g_pSeatManager->m_state.keyboardFocus.lock();

    if (!FOCUSEDSURFACE)
        return false;

    const auto HLSURFACE = Desktop::View::CWLSurface::fromResource(FOCUSEDSURFACE);
    if (!HLSURFACE)
        return false;

    const auto VIEW = HLSURFACE->view();
    if (!VIEW)
        return false;

    auto layerOwner = Desktop::View::CLayerSurface::fromView(VIEW);

    if (!layerOwner) {
        const auto POPUP = Desktop::View::CPopup::fromView(VIEW);
        if (POPUP) {
            const auto T1OWNER = POPUP->getT1Owner();
            if (T1OWNER)
                layerOwner = Desktop::View::CLayerSurface::fromView(T1OWNER->view());
        }
    }

    return layerOwner && Desktop::View::validMapped(layerOwner) && layerOwner->m_monitor == monitor && layerOwner->m_layer >= ZWLR_LAYER_SHELL_V1_LAYER_TOP;
}


// A finger tap on a window in the zoomed-out view lands on it and then makes
// it fullscreen, as SUPER + F would. Done from an idle callback: going
// fullscreen makes the canvas step aside, which must not happen inside the
// touch listener that asked for it.
static PHLWINDOWREF g_touchFullscreenWindow;
static void requestTouchFullscreen(const PHLWINDOW& window) {
    g_touchFullscreenWindow = window;
    wl_event_loop_add_idle(g_pCompositor->m_wlEventLoop, [](void*) {
        const auto WINDOW = g_touchFullscreenWindow.lock();
        g_touchFullscreenWindow.reset();
        if (validMapped(WINDOW))
            Fullscreen::controller()->setFullscreenMode(WINDOW, Fullscreen::FSMODE_FULLSCREEN, Fullscreen::FSMODE_FULLSCREEN);
    }, nullptr);
}

static bool isPointOnTopLayer(PHLMONITOR monitor, const Vector2D& MOUSECOORDS) {
    if (!monitor)
        return false;

    Vector2D   surfaceCoords;
    PHLLS      layerSurface;

    const auto isAnimatedChrome = [&monitor](const PHLLS& surface) {
        const auto overview = scrollOverviewForMonitor(monitor);
        const auto spatial  = overview ? dynamic_cast<CScrollOverview*>(overview.get()) : nullptr;
        if (!surface || !spatial || !ScrollOverview::Config::getChromeAnimationEnabled() || spatial->overviewProgress() <= 0.001F)
            return false;

        const auto TOPNS    = ScrollOverview::Config::getChromeTopNamespace();
        const auto BOTTOMNS = ScrollOverview::Config::getChromeBottomNamespace();
        return (!TOPNS.empty() && surface->m_namespace == TOPNS) || (!BOTTOMNS.empty() && surface->m_namespace == BOTTOMNS);
    };

    if (Desktop::viewState()->hitTest().layerSurfaceAt(MOUSECOORDS, &monitor->m_layerSurfaceLayers[ZWLR_LAYER_SHELL_V1_LAYER_OVERLAY], &surfaceCoords, &layerSurface) &&
        !isAnimatedChrome(layerSurface))
        return true;

    layerSurface.reset();
    return Desktop::viewState()->hitTest().layerSurfaceAt(MOUSECOORDS, &monitor->m_layerSurfaceLayers[ZWLR_LAYER_SHELL_V1_LAYER_TOP], &surfaceCoords, &layerSurface) &&
        !isAnimatedChrome(layerSurface);
}

static bool isPointerOnTopLayer(PHLMONITOR monitor) {
    return isPointOnTopLayer(monitor, g_pInputManager->getMouseCoordsInternal());
}

static PHLWINDOW getOverviewWindowToShow(const PHLWINDOW& window) {
    if (!window)
        return nullptr;

    if (window->grouping().group())
        return window->grouping().group()->current();

    return window;
}

// The screen whose canvas is taking in its windows but is not on the list yet.
static const void* g_canvasBuildingFor = nullptr;

static bool shouldShowOverviewWindow(const PHLWINDOW& window) {
    const auto WINDOW = getOverviewWindowToShow(window);

    if (!validMapped(WINDOW))
        return false;

    if (WINDOW->m_workspace && workspaceIsSpecial(WINDOW->m_workspace))
        return false;

    if (windowIsPinned(WINDOW) && WINDOW->isFloating())
        return false;

    // X11 menus and tooltips belong to the screen, not the canvas.
    if (WINDOW->backend().isX11() && WINDOW->backend().traits().overrideRedirect)
        return false;

    // Fullscreen on a screen of its own: Hyprland shows it there, natively.
    if (canvasFullscreenWindow(WINDOW))
        return false;

    // A canvas holds the windows of the screens it is open on. The other
    // screens keep their windows where they are.
    if (!scrollOverviews().empty() && WINDOW->m_monitor.lock().get() != g_canvasBuildingFor &&
        !scrollOverviewForMonitor(WINDOW->m_monitor.lock()))
        return false;

    return true;
}

bool canvasHoldsWindow(const PHLWINDOW& window) {
    return shouldShowOverviewWindow(window);
}

// X11 menus and tooltips (override-redirect windows): the app places them
// itself, in screen coordinates, so they are drawn and hit fixed to the
// screen rather than moved with the camera.
// Pinned floating windows too: they stay put on the screen while the canvas
// moves under them (SUPER + O).
static bool canvasScreenFixedWindow(const PHLWINDOW& window) {
    if (!validMapped(window) || window->isHidden())
        return false;
    if (window->backend().isX11() && window->backend().traits().overrideRedirect)
        return true;
    return windowIsPinned(window) && window->isFloating() && !(window->m_workspace && workspaceIsSpecial(window->m_workspace));
}

static bool shouldShowPinnedFloatingOverviewWindow(const PHLWINDOW& window) {
    const auto WINDOW = getOverviewWindowToShow(window);

    if (!validMapped(WINDOW))
        return false;

    if (!windowIsPinned(WINDOW) || !WINDOW->isFloating())
        return false;

    return true;
}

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
    surface->breadthfirst([](SP<CWLSurfaceResource> child, const Vector2D&, void* data) {
        if (!child)
            return;

        const auto [MONITOR, NOW] = *sc<std::pair<PHLMONITOR, Time::steady_tp>*>(data);
        child->presentFeedback(NOW, MONITOR, false);
    }, &data);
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

    const auto& pres        = window->presentation();
    const bool  borderAnim  = pres.m_borderDecoration &&
        ((pres.m_borderDecoration->m_gradient.m_fadeProgress && pres.m_borderDecoration->m_gradient.m_fadeProgress->isBeingAnimated()) ||
         (pres.m_borderDecoration->m_gradient.m_angleProgress && pres.m_borderDecoration->m_gradient.m_angleProgress->isBeingAnimated()));
    const bool  shadowAnim  = pres.m_shadowDecoration && pres.m_shadowDecoration->m_gradient.m_fadeProgress &&
        pres.m_shadowDecoration->m_gradient.m_fadeProgress->isBeingAnimated();

    return window->positionAnimation()->isBeingAnimated() || window->sizeAnimation()->isBeingAnimated() || window->alpha().isBeingAnimated() ||
        borderAnim || pres.m_dimPercent->isBeingAnimated() || shadowAnim;
}

static bool layerHasOverviewAnimation(const PHLLS& layer) {
    if (!Desktop::View::validMapped(layer))
        return false;

    return layer->positionAnimation()->isBeingAnimated() || layer->sizeAnimation()->isBeingAnimated() || layer->m_alpha.isBeingAnimated();
}

static CBox getOverviewBox(CBox box, PHLMONITOR monitor, float scale, const Vector2D& viewOffset, bool round = true) {
    const auto MONITORSCALE    = monitor->m_scale;
    const auto VIEWPORT_CENTER = CBox{{}, monitor->m_size * MONITORSCALE}.middle();

    box = {box.pos() * MONITORSCALE, box.size() * MONITORSCALE};
    box.translate(-VIEWPORT_CENTER).scale(scale).translate(VIEWPORT_CENTER).translate(-viewOffset * scale * MONITORSCALE);
    if (round)
        box.round();

    return box;
}

static CBox getOverviewGlobalBox(CBox globalBox, PHLMONITOR monitor, float scale, const Vector2D& viewOffset, bool round = true) {
    return getOverviewBox({globalBox.pos() - monitor->m_position, globalBox.size()}, monitor, scale, viewOffset, round);
}

static CBox getOverviewWindowBox(const PHLWINDOW& window, PHLMONITOR monitor, float scale, const Vector2D& viewOffset, bool round = true) {
    if (!window)
        return {};

    return getOverviewGlobalBox(window->geometricBox(Desktop::View::IGeometric::GEOMETRIC_CURRENT), monitor, scale, viewOffset, round);
}

static CBox getOverviewDragWindowBox(const PHLWINDOW& window, PHLMONITOR monitor, float scale, const Vector2D& viewOffset, bool round = true) {
    if (!window)
        return {};

    const auto TARGET = window->layoutTarget();
    if (window->grouping().group() && TARGET)
        return getOverviewGlobalBox(TARGET->position(), monitor, scale, viewOffset, round);

    return getOverviewWindowBox(window, monitor, scale, viewOffset, round);
}

static Vector2D getOverviewPointLocal(PHLMONITOR monitor, const Vector2D& global);

static Vector2D getOverviewMousePosLocal(PHLMONITOR monitor) {
    return getOverviewPointLocal(monitor, g_pInputManager->getMouseCoordsInternal());
}

// A point in layout coordinates as the overview sees it: monitor pixels, with
// the lens undone so it lines up with the windows drawn beneath it.
static Vector2D getOverviewPointLocal(PHLMONITOR monitor, const Vector2D& global) {
    if (!monitor)
        return {};

    auto point = (global - monitor->m_position) * monitor->m_scale;
    const auto OVERVIEW = scrollOverviewForMonitor(monitor);
    const auto SPATIAL  = OVERVIEW ? dc<CScrollOverview*>(OVERVIEW.get()) : nullptr;
    const float PROGRESS = SPATIAL ? SPATIAL->distortionProgress() : 0.F;
    if (!ScrollOverview::Config::getBarrelEnabled() || SpatialOverview::BarrelShader::shaderPath().empty() || PROGRESS <= 0.F)
        return point;

    const auto SIZE = monitor->m_size * monitor->m_scale;
    if (SIZE.x <= 0.F || SIZE.y <= 0.F)
        return point;

    Vector2D centered{point.x / SIZE.x * 2.F - 1.F, point.y / SIZE.y * 2.F - 1.F};
    const float RADIUS2 = centered.x * centered.x + centered.y * centered.y;
    const float STRENGTH  = ScrollOverview::Config::getBarrelStrength() * PROGRESS;
    const float EDGESCALE = 1.F + (ScrollOverview::Config::getBarrelEdgeScale() - 1.F) * PROGRESS;
    const float FACTOR    = (1.F + STRENGTH * RADIUS2) / EDGESCALE;
    centered = centered * FACTOR;
    return {(centered.x * 0.5F + 0.5F) * SIZE.x, (centered.y * 0.5F + 0.5F) * SIZE.y};
}

static bool isOverviewPointerOnMonitor(PHLMONITOR monitor) {
    const auto overview = monitor ? scrollOverviewAt(g_pInputManager->getMouseCoordsInternal()) : SP<IOverview>{};
    return overview && overview->pMonitor.lock() == monitor;
}

static void markCanvasCameraActive(PHLMONITOR monitor) {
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

static CScrollOverview* canvasOf(const SP<IOverview>& overview) {
    return overview ? dynamic_cast<CScrollOverview*>(overview.get()) : nullptr;
}

static CScrollOverview* activeCanvasOverview() {
    return canvasOf(activeScrollOverview());
}

static void beginNavigatorSession() {
    if (SpatialOverview::Navigator::isOpen() || !ScrollOverview::Config::getNavigatorEnabled())
        return;
    SpatialOverview::Navigator::begin(getOverviewWindowToShow(Desktop::focusState()->window()));
    for (const auto& window : Desktop::windowState()->windows())
        SpatialOverview::Icons::resolve(getOverviewWindowToShow(window));
}

// Ends the search once no canvas is open any more.
static void endNavigatorSessionIfIdle() {
    if (!SpatialOverview::Navigator::isOpen())
        return;
    for (const auto& overview : scrollOverviews()) {
        const auto* canvas = canvasOf(overview);
        if (canvas && !canvas->isClosing())
            return;
    }
    SpatialOverview::Navigator::end();
}

// A quick Alt+Tab switches straight away; holding Alt past this delay opens
// the navigator so you can see where you are going.
static constexpr int SWITCHER_REVEAL_MS = 170;
static wl_event_source* g_switcherTimer = nullptr;

static bool altHeld() {
    return g_pInputManager && (g_pInputManager->getModsFromAllKBs() & Input::HL_MODIFIER_ALT);
}

static int switcherTimerCallback(void*) {
    auto* canvas = activeCanvasOverview();
    if (!canvas || !SpatialOverview::Navigator::isOpen() || !SpatialOverview::Navigator::state().switcher)
        return 0;
    if (!altHeld()) {
        canvas->finishSwitcher();
        return 0;
    }
    canvas->revealSwitcher();
    // Keep watching the modifier: a release can be missed while a panel
    // holds keyboard focus, and the switcher must never be left hanging.
    if (g_switcherTimer)
        wl_event_source_timer_update(g_switcherTimer, 90);
    return 0;
}

void disarmCanvasSwitcher() {
    if (g_switcherTimer)
        wl_event_source_remove(g_switcherTimer);
    g_switcherTimer = nullptr;
}

// While the session is locked every key and pointer event belongs to the
// lock screen; the canvas must neither read nor redirect them.
static bool sessionLocked() {
    return g_pSessionLockManager && g_pSessionLockManager->isSessionLocked();
}

static bool keyStillHeld(uint32_t keycode) {
    return g_pInputManager && std::ranges::any_of(g_pInputManager->m_keyboards, [keycode](const auto& keyboard) { return keyboard && keyboard->getPressed(keycode); });
}

// Keys the palette has no use for still stay away from the window it has
// selected (Delete or Ctrl+D would act on whatever the search landed on).
// Media and function keys, and Alt+Tab, keep working.
static bool navigatorPassesThrough(uint32_t keysym, Input::ModifierMask mods) {
    if (keysym >= 0x1008FF00 && keysym <= 0x1008FFFF)
        return true;
    if (keysym == XKB_KEY_Print || keysym == XKB_KEY_Sys_Req || (keysym >= XKB_KEY_F2 && keysym <= XKB_KEY_F35))
        return true;
    if ((mods & Input::HL_MODIFIER_ALT) && (keysym == XKB_KEY_Tab || keysym == XKB_KEY_ISO_Left_Tab))
        return true;
    return (mods & Input::HL_MODIFIER_CTRL) && (mods & Input::HL_MODIFIER_ALT);
}

static bool isModifierKeysym(uint32_t keysym) {
    return (keysym >= XKB_KEY_Shift_L && keysym <= XKB_KEY_Hyper_R) || keysym == XKB_KEY_ISO_Level3_Shift || keysym == XKB_KEY_ISO_Level5_Shift ||
        keysym == XKB_KEY_Mode_switch || keysym == XKB_KEY_Num_Lock || keysym == XKB_KEY_ISO_Next_Group || keysym == XKB_KEY_ISO_Prev_Group ||
        (keysym >= XKB_KEY_dead_grave && keysym <= XKB_KEY_dead_greek);
}

static std::string navigatorKeyText(const IKeyboard::SKeyEvent& event) {
    const auto KEYBOARD = g_pSeatManager->m_keyboard.lock();
    if (!KEYBOARD || !KEYBOARD->m_xkbState)
        return {};

    char      buffer[64];
    const int LENGTH = xkb_state_key_get_utf8(KEYBOARD->m_xkbState, event.keycode + 8, buffer, sizeof(buffer));
    if (LENGTH <= 0 || LENGTH >= sc<int>(sizeof(buffer)))
        return {};

    std::string text{buffer, sc<size_t>(LENGTH)};
    if (std::ranges::any_of(text, [](unsigned char c) { return c < 0x20 || c == 0x7f; }))
        return {};
    return text;
}

static CBox getOverviewWorkspaceBox(PHLMONITOR monitor, float scale, const Vector2D& viewOffset) {
    return getOverviewBox({{}, monitor->m_size}, monitor, scale, viewOffset);
}

static CBox getWorkspaceGlobalBox(PHLWORKSPACE workspace, PHLMONITOR fallbackMonitor) {
    const auto MONITOR = workspace && workspace->m_monitor ? workspace->m_monitor.lock() : fallbackMonitor;
    if (!MONITOR)
        return {};

    return {MONITOR->m_position, MONITOR->m_size};
}

static CBox clampBoxToWorkspace(CBox box, PHLWORKSPACE workspace, PHLMONITOR fallbackMonitor, float margin = 0.F) {
    const auto WORKSPACEBOX = getWorkspaceGlobalBox(workspace, fallbackMonitor);
    if (WORKSPACEBOX.width <= 0 || WORKSPACEBOX.height <= 0)
        return box;

    const float CLAMPMARGIN = std::max(0.F, margin);
    const float MINX        = WORKSPACEBOX.x + CLAMPMARGIN;
    const float MINY        = WORKSPACEBOX.y + CLAMPMARGIN;
    const float MAXX        = WORKSPACEBOX.x + std::max(0.F, sc<float>(WORKSPACEBOX.width - box.width - 2.F * CLAMPMARGIN)) + CLAMPMARGIN;
    const float MAXY        = WORKSPACEBOX.y + std::max(0.F, sc<float>(WORKSPACEBOX.height - box.height - 2.F * CLAMPMARGIN)) + CLAMPMARGIN;

    box.x = std::clamp(sc<float>(box.x), MINX, std::max(MINX, MAXX));
    box.y = std::clamp(sc<float>(box.y), MINY, std::max(MINY, MAXY));

    return box;
}

static CBox resizedOverviewBoxFromCorner(const CBox& originalBox, const Vector2D& delta, Layout::eRectCorner corner, const Vector2D& minSizePx,
                                         const std::optional<Vector2D>& maxSizePx) {
    float left   = originalBox.x;
    float top    = originalBox.y;
    float right  = originalBox.x + originalBox.width;
    float bottom = originalBox.y + originalBox.height;

    switch (corner) {
        case Layout::CORNER_TOPLEFT:
            left += delta.x;
            top += delta.y;
            break;
        case Layout::CORNER_TOPRIGHT:
            right += delta.x;
            top += delta.y;
            break;
        case Layout::CORNER_BOTTOMLEFT:
            left += delta.x;
            bottom += delta.y;
            break;
        case Layout::CORNER_BOTTOMRIGHT:
        default:
            right += delta.x;
            bottom += delta.y;
            break;
    }

    float width  = right - left;
    float height = bottom - top;

    const float minWidth  = sc<float>(std::max(1.0, minSizePx.x));
    const float minHeight = sc<float>(std::max(1.0, minSizePx.y));
    const float maxWidth  = maxSizePx ? sc<float>(std::max(sc<double>(minWidth), maxSizePx->x)) : std::numeric_limits<float>::max();
    const float maxHeight = maxSizePx ? sc<float>(std::max(sc<double>(minHeight), maxSizePx->y)) : std::numeric_limits<float>::max();

    width  = std::clamp(width, minWidth, maxWidth);
    height = std::clamp(height, minHeight, maxHeight);

    switch (corner) {
        case Layout::CORNER_TOPLEFT:
            left = right - width;
            top  = bottom - height;
            break;
        case Layout::CORNER_TOPRIGHT:
            right = left + width;
            top   = bottom - height;
            break;
        case Layout::CORNER_BOTTOMLEFT:
            left   = right - width;
            bottom = top + height;
            break;
        case Layout::CORNER_BOTTOMRIGHT:
        default:
            right  = left + width;
            bottom = top + height;
            break;
    }

    return CBox{{left, top}, {right - left, bottom - top}};
}

static CBox clampResizedOverviewBoxToWorkspace(const CBox& box, const CBox& workspaceBox, Layout::eRectCorner corner, float marginPx) {
    if (workspaceBox.width <= 0 || workspaceBox.height <= 0)
        return box;

    const float minX = workspaceBox.x + std::max(0.F, marginPx);
    const float minY = workspaceBox.y + std::max(0.F, marginPx);
    const float maxX = workspaceBox.x + workspaceBox.width - std::max(0.F, marginPx);
    const float maxY = workspaceBox.y + workspaceBox.height - std::max(0.F, marginPx);

    float left   = box.x;
    float top    = box.y;
    float right  = box.x + box.width;
    float bottom = box.y + box.height;

    switch (corner) {
        case Layout::CORNER_TOPLEFT:
            left = std::max(left, minX);
            top  = std::max(top, minY);
            break;
        case Layout::CORNER_TOPRIGHT:
            right = std::min(right, maxX);
            top   = std::max(top, minY);
            break;
        case Layout::CORNER_BOTTOMLEFT:
            left   = std::max(left, minX);
            bottom = std::min(bottom, maxY);
            break;
        case Layout::CORNER_BOTTOMRIGHT:
        default:
            right  = std::min(right, maxX);
            bottom = std::min(bottom, maxY);
            break;
    }

    return CBox{{left, top}, {right - left, bottom - top}};
}

static bool overviewBoxIntersectsMonitor(const CBox& box, PHLMONITOR monitor) {
    if (!monitor || box.width <= 0 || box.height <= 0)
        return false;

    const auto RENDERSIZE = monitor->m_size * monitor->m_scale;

    return box.x < RENDERSIZE.x && box.x + box.width > 0 && box.y < RENDERSIZE.y && box.y + box.height > 0;
}

static double overviewBoxCenterDistanceSquared(const CBox& a, const CBox& b) {
    const auto ACENTER = a.middle();
    const auto BCENTER = b.middle();
    const auto DX      = ACENTER.x - BCENTER.x;
    const auto DY      = ACENTER.y - BCENTER.y;

    return DX * DX + DY * DY;
}

static std::chrono::milliseconds getOverviewIdleFrameInterval() {
    const int fps = std::clamp<int>(ScrollOverview::Config::getValue<int>("misc:render_unfocused_fps"), 1, 240);
    return std::chrono::milliseconds(std::max(1, 1000 / fps));
}

static constexpr std::chrono::milliseconds OVERVIEW_WINDOW_FRAME_INTERVAL = std::chrono::milliseconds(33);

static Layout::Tiled::CScrollingAlgorithm* overviewScrollingAlgorithmForWorkspace(const PHLWORKSPACE& workspace) {
    if (!workspace || !workspace->space() || !workspace->space()->algorithm())
        return nullptr;

    return dc<Layout::Tiled::CScrollingAlgorithm*>(workspace->space()->algorithm()->m_tiled.get());
}

static bool isWorkspaceScrolling(const PHLWORKSPACE& workspace) {
    return overviewScrollingAlgorithmForWorkspace(workspace) != nullptr;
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
    if (MONITOR) g_canvasCameraBookmarks[MONITOR->m_name] = viewOffset->goal();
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
    const auto          PMONITOR = monitor_ ? monitor_ : (startedOn_ && startedOn_->m_monitor ? startedOn_->m_monitor.lock() : Desktop::focusState()->monitor());
    pMonitor                     = PMONITOR;
    if (!g_canvasActiveCameraMonitor) {
        const bool POINTERONTHIS = PMONITOR && g_pInputManager && PMONITOR->logicalBox().containsPoint(g_pInputManager->getMouseCoordsInternal());
        if (POINTERONTHIS || Desktop::focusState()->monitor() == PMONITOR)
            g_canvasActiveCameraMonitor = PMONITOR;
    }
    SpatialOverview::BarrelShader::enable();
    sharedStateOwner             = scrollOverviews().empty();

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
        *scale = ScrollOverview::Config::getCanvasInitialZoom();
        *transitionProgress = 1.F;
    }

    const auto initialFullscreenWindow =
        PMONITOR && PMONITOR->m_activeWorkspace ? getOverviewWindowToShow(Fullscreen::controller()->getFullscreenWindow(PMONITOR->m_activeWorkspace)) : PHLWINDOW{};
    emitFullscreenVisibilityState(initialFullscreenWindow ? initialFullscreenWindow : Desktop::focusState()->window(), true);

    lastMousePosLocal = getOverviewMousePosLocal(pMonitor.lock());

    auto onMouseMove = [this](Vector2D, Event::SCallbackInfo& info) {
        if (sessionLocked())
            return;
        const auto INPUTOVERVIEW = scrollOverviewAt(g_pInputManager->getMouseCoordsInternal());

        if (closing || (g_pointerGrabOverview && g_pointerGrabOverview != this) || (!g_pointerGrabOverview && INPUTOVERVIEW.get() != this))
            return;

        if (!g_pointerGrabOverview && takeOverNativeDrag()) {
            info.cancelled = true;
            return;
        }
        if (dragActiveWindow && handOffWindowDrag())
            return;

        markCanvasCameraActive(pMonitor.lock());

        const bool     INVERT_DRAG_MODE      = ScrollOverview::Config::getDragMode() == 1;
        const float    DRAGTHRESHOLD         = ScrollOverview::Config::getDragThreshold() * (pMonitor ? pMonitor->m_scale : 1.F);
        const float    DRAGTHRESHOLDSQ       = std::pow(DRAGTHRESHOLD, 2);

        lastMousePosLocal = getOverviewMousePosLocal(pMonitor.lock());
        const auto beginScrollingPanAtPoint = [&](const Vector2D& point) {
            beginScrollingPan();
            scrollingPanLastMouseLocal = point;
            updateScrollingPan();
            return true;
        };

        if (!dragPendingPrimary && !resizePointerDown && !scrollingPanPointerDown && !dragActiveWindow && !resizeActiveWindow && isPointerOnTopLayer(pMonitor.lock()))
            return;

        if (canvasArrangeButtonPressed) {
            info.cancelled = true;
            requestInputFrame();
            return;
        }

        info.cancelled = true;
        requestInputFrame();

        if (dragPendingPrimary) {
            if (!dragActiveWindow && !scrollingPanPointerDown && dragStartMouseLocal.distanceSq(lastMousePosLocal) > DRAGTHRESHOLDSQ) {
                if (spacePanHeld)
                    beginScrollingPanAtPoint(dragStartMouseLocal);
                else if (!INVERT_DRAG_MODE) {
                    // Zoomed out, empty canvas is something you grab and
                    // throw around, like a map.
                    const auto WINDOW = windowAtOverviewPoint(dragStartMouseLocal);
                    if (!WINDOW)
                        beginScrollingPanAtPoint(dragStartMouseLocal);
                    else
                        beginWindowDrag(WINDOW);
                } else
                    beginScrollingPanAtPoint(dragStartMouseLocal);
            }
        }

        if (dragActiveWindow)
            updateWindowDrag();

        if (resizePointerDown && resizePendingWindow) {
            if (!resizeActiveWindow && resizeStartMouseLocal.distanceSq(lastMousePosLocal) > DRAGTHRESHOLDSQ)
                beginWindowResize();

            if (resizeActiveWindow)
                updateWindowResize();
        }

        if (scrollingPanPointerDown)
            updateScrollingPan();

        if (navigatorOwnsPointer())
            updateNavigatorHover();
        else if (!dragPendingPrimary && !resizePointerDown && !scrollingPanPointerDown && !dragActiveWindow && !resizeActiveWindow)
            forwardCanvasPointerMotion();

        //  highlightHoverDebug();
    };

    auto onTouchMove = [this](ITouch::SMotionEvent e, Event::SCallbackInfo& info) {
        if (sessionLocked())
            return;

        // A finger dragging the empty canvas moves the camera 1:1 under it.
        if (touchPanId >= 0 || touchSwallowed.contains(e.touchID)) {
            info.cancelled = true;
            const auto MONITOR = pMonitor.lock();
            if (e.touchID != touchPanId || !MONITOR || closing)
                return;

            const auto LOCAL      = getOverviewPointLocal(MONITOR, MONITOR->m_position + e.pos * MONITOR->m_size);
            if (touchTapWindow) {
                const float THRESHOLD = std::max(10.F, sc<float>(ScrollOverview::Config::getDragThreshold())) * std::max(MONITOR->m_scale, 1.F);
                if (touchTapStartLocal.distanceSq(LOCAL) <= THRESHOLD * THRESHOLD)
                    return;
                // Moved too far to be a tap: pan from here, without a jump.
                touchTapWindow.reset();
                touchPanLastLocal = LOCAL;
            }
            const auto SAFEFACTOR = std::max(scale->value(), 0.01F) * std::max(MONITOR->m_scale, 0.01F);
            viewOffset->setValueAndWarp(viewOffset->value() - (LOCAL - touchPanLastLocal) * (1.F / SAFEFACTOR));
            touchPanLastLocal = LOCAL;
            markCanvasCameraActive(MONITOR);
            markBlurDirty();
            damage();
            requestInputFrame();
            return;
        }

        if (closing || scrollOverviewAt(g_pInputManager->getMouseCoordsInternal()).get() != this)
            return;

        markCanvasCameraActive(pMonitor.lock());
        info.cancelled    = true;
        lastMousePosLocal = getOverviewMousePosLocal(pMonitor.lock());
        requestInputFrame();
    };

    auto onMouseButton = [this](IPointer::SButtonEvent event, Event::SCallbackInfo& info) {
        if (info.cancelled || sessionLocked())
            return;

        if (g_canvasHandedDrag && event.state == WL_POINTER_BUTTON_STATE_RELEASED && event.button == g_canvasHandedDrag->button) {
            info.cancelled = true;
            finishCanvasHandedDrag();
            return;
        }

        const bool FORWARDEDTOPLAYERRELEASE =
            event.state == WL_POINTER_BUTTON_STATE_RELEASED && g_topLayerPointerButtons.contains(event.button);
        const auto INPUTOVERVIEW = scrollOverviewAt(g_pInputManager->getMouseCoordsInternal());
        if (closing || (g_pointerGrabOverview && g_pointerGrabOverview != this) ||
            (!g_pointerGrabOverview && INPUTOVERVIEW.get() != this && !FORWARDEDTOPLAYERRELEASE))
            return;

        markCanvasCameraActive(pMonitor.lock());

        const bool RELEASESPOINTERGRAB = event.state == WL_POINTER_BUTTON_STATE_RELEASED;
        auto       releasePointerGrab  = Hyprutils::Utils::CScopeGuard([this, RELEASESPOINTERGRAB] {
            if (RELEASESPOINTERGRAB && g_pointerGrabOverview == this)
                g_pointerGrabOverview = nullptr;
        });

        const bool POINTERONTOPLAYER =
            !dragPendingPrimary && !resizePointerDown && !scrollingPanPointerDown && !dragActiveWindow && !resizeActiveWindow && isPointerOnTopLayer(pMonitor.lock());

        if (FORWARDEDTOPLAYERRELEASE) {

            info.cancelled = true;
            g_topLayerPointerButtons.erase(event.button);
            g_pSeatManager->sendPointerButton(event.timeMs, event.button, event.state);
            g_pSeatManager->sendPointerFrame();
            return;
        }

        if (POINTERONTOPLAYER)
            return;

        lastMousePosLocal         = getOverviewMousePosLocal(pMonitor.lock());
        const bool LEFT_HANDED    = ScrollOverview::Config::getLeftHanded();
        const uint32_t MAIN       = LEFT_HANDED ? BTN_RIGHT : BTN_LEFT;
        const uint32_t SECONDARY  = BTN_MIDDLE;
        const auto MODS           = g_pInputManager->getModsFromAllKBs();
        const bool WINDOWGESTURE{MODS & (Input::HL_MODIFIER_META | Input::HL_MODIFIER_ALT)};

        const auto MONITOR = pMonitor.lock();
        const auto RAWLOCAL = MONITOR ? (g_pInputManager->getMouseCoordsInternal() - MONITOR->m_position) * MONITOR->m_scale : lastMousePosLocal;
        const auto ARRANGEBUTTON = canvasArrangeButtonBox();
        // The minimap chrome is composed after the barrel lens, so its hit
        // target must use raw screen coordinates rather than the inverse-
        // warped point used for application windows beneath it.
        const bool ARRANGEBUTTONHIT = !ARRANGEBUTTON.empty() && ARRANGEBUTTON.containsPoint(RAWLOCAL);

        if ((event.state == WL_POINTER_BUTTON_STATE_PRESSED && event.button == MAIN && ARRANGEBUTTONHIT) ||
            (event.state == WL_POINTER_BUTTON_STATE_RELEASED && event.button == MAIN && canvasArrangeButtonPressed)) {
            info.cancelled = true;
            if (event.state == WL_POINTER_BUTTON_STATE_PRESSED) {
                canvasArrangeButtonPressed = true;
                g_pointerGrabOverview      = this;
            } else {
                canvasArrangeButtonPressed = false;
                if (ARRANGEBUTTONHIT)
                    arrangeCanvasWindows();
            }
            requestInputFrame();
            return;
        }

        if (event.button == MAIN && ScrollOverview::Config::getCanvasSpacePan() && spacePanHeld) {
            info.cancelled = true;
            if (event.state == WL_POINTER_BUTTON_STATE_PRESSED) {
                g_pointerGrabOverview = this;
                beginScrollingPan();
            } else if (scrollingPanPointerDown)
                endScrollingPan();
            return;
        }

        if (event.state == WL_POINTER_BUTTON_STATE_RELEASED && swallowedButtons.erase(event.button)) {
            info.cancelled = true;
            return;
        }

        if (event.button == MAIN && event.state == WL_POINTER_BUTTON_STATE_PRESSED && jumpCanvasMinimap(RAWLOCAL)) {
            info.cancelled        = true;
            g_pointerGrabOverview = this;
            swallowedButtons.emplace(event.button);
            requestInputFrame();
            return;
        }

        if (event.button == MAIN && event.state == WL_POINTER_BUTTON_STATE_PRESSED && showsNavigatorHud()) {
            PHLWINDOW ROWWINDOW;
            const int HIT = SpatialOverview::Hud::paletteHit(RAWLOCAL, &ROWWINDOW);
            if (HIT != SpatialOverview::Hud::PALETTE_MISS) {
                info.cancelled = true;
                swallowedButtons.emplace(event.button);
                if (HIT >= 0 && ROWWINDOW)
                    landOnWindow(ROWWINDOW);
                requestInputFrame();
                return;
            }
        }

        if (clientGestureButton) {
            // A move/resize the app asked for owns the pointer until its
            // button comes back up.
            info.cancelled = true;
            if (event.state == WL_POINTER_BUTTON_STATE_RELEASED && event.button == clientGestureButton) {
                clientGestureButton = 0;
                if (dragActiveWindow)
                    endWindowDrag();
                if (resizeActiveWindow)
                    endWindowResize();
                resizePointerDown = false;
                resizePendingWindow.reset();
                g_pInputManager->releaseAllMouseButtons();
            }
            requestInputFrame();
            return;
        }

        if (event.button != SECONDARY && !WINDOWGESTURE && !navigatorOwnsPointer() &&
            (event.state == WL_POINTER_BUTTON_STATE_PRESSED || canvasForwardedPointerButtons.contains(event.button))) {
            info.cancelled = forwardCanvasPointerButton(event);
            if (info.cancelled)
                return;
        }

        if (event.state == WL_POINTER_BUTTON_STATE_PRESSED)
            g_pointerGrabOverview = this;

        info.cancelled = true;
        Config::Actions::state()->m_lastMouseCode = event.button;
        Config::Actions::state()->m_lastCode      = 0;
        Config::Actions::state()->m_timeLastMs    = event.timeMs;
        // Without releasing buttons, mouse-triggered overview consumes release
        // events
        // before they reach Hyprland's input manager, leaving it stuck thinking
        // buttons are still pressed, which locks focus.
        releaseTopLayerPointerButtons(event.timeMs);
        g_pInputManager->releaseAllMouseButtons();

        const uint32_t MAIN_BUTTON        = MAIN;
        const uint32_t RESIZE_BUTTON      = LEFT_HANDED ? BTN_LEFT : BTN_RIGHT;
        const bool     INVERT_DRAG_MODE   = ScrollOverview::Config::getDragMode() == 1;
        const uint32_t SECONDARY_DRAG_BUTTON = BTN_MIDDLE;
        const auto     performClickAction = [&](uint32_t button) {
            const auto WINDOW = windowAtOverviewCursor();
            if (WINDOW && navigatorOwnsPointer() && button == MAIN_BUTTON)
                landOnWindow(WINDOW);
            else if (WINDOW)
                selectOverviewWindow(WINDOW, false);
            return;
        };
        const auto     finishWindowDragOrClick = [&](uint32_t button, bool allowClick) {
            const float CLICK_MAX_DRAG_DISTANCE = 10.F * (pMonitor ? pMonitor->m_scale : 1.F);

            if (dragActiveWindow) {
                if (dragStartMouseLocal.distanceSq(lastMousePosLocal) < CLICK_MAX_DRAG_DISTANCE * CLICK_MAX_DRAG_DISTANCE) {
                    clearDragPending();

                    if (allowClick)
                        performClickAction(button);
                    return;
                }

                endWindowDrag();
                return;
            }

            clearDragPending();

            if (allowClick)
                performClickAction(button);
        };
        if (event.button == MAIN_BUTTON) {
            lastMousePosLocal = getOverviewMousePosLocal(pMonitor.lock());

            if (event.state == WL_POINTER_BUTTON_STATE_PRESSED) {
                dragPendingPrimary  = true;
                dragStartMouseLocal = lastMousePosLocal;
                return;
            }

            const bool WASPANNING = scrollingPanPointerDown;
            if (scrollingPanPointerDown)
                endScrollingPan();

            finishWindowDragOrClick(event.button, !WASPANNING);
            return;
        }

        if (event.button == SECONDARY_DRAG_BUTTON && !INVERT_DRAG_MODE) {
            lastMousePosLocal = getOverviewMousePosLocal(pMonitor.lock());

            if (event.state == WL_POINTER_BUTTON_STATE_PRESSED) {
                beginScrollingPan();
                return;
            }

            if (scrollingPanPointerDown)
                endScrollingPan();
            return;
        }

        if (event.button == RESIZE_BUTTON) {
            lastMousePosLocal = getOverviewMousePosLocal(pMonitor.lock());

            if (event.state == WL_POINTER_BUTTON_STATE_PRESSED) {
                const auto window      = windowAtOverviewCursor();
                if (!shouldShowOverviewWindow(window) || shouldShowPinnedFloatingOverviewWindow(window)) {
                    resizePointerDown = false;
                    resizePendingWindow.reset();
                    return;
                }

                const auto MONITOR = pMonitor.lock();
                if (!MONITOR)
                    return;

                const auto WINDOWBOX = getOverviewWindowBox(window, MONITOR, scale->value(), viewOffset->value());

                resizePointerDown    = true;
                resizeStartMouseLocal = lastMousePosLocal;
                resizePendingWindow   = window;
                resizeCorner          = Layout::cornerFromBox(WINDOWBOX, lastMousePosLocal);
                return;
            }

            if (resizeActiveWindow) {
                endWindowResize();
                return;
            }

            resizePointerDown = false;
            resizePendingWindow.reset();
            return;
        }

        if (event.button != SECONDARY_DRAG_BUTTON || !INVERT_DRAG_MODE)
            return;

        lastMousePosLocal = getOverviewMousePosLocal(pMonitor.lock());

        if (event.state == WL_POINTER_BUTTON_STATE_PRESSED) {
            dragStartMouseLocal = lastMousePosLocal;
            beginWindowDrag(windowAtOverviewCursor());
            return;
        }

        finishWindowDragOrClick(event.button, true);
    };

    auto onCursorSelect = [this](auto, Event::SCallbackInfo& info) {
        if (sessionLocked())
            return;
        if (closing || scrollOverviewAt(g_pInputManager->getMouseCoordsInternal()).get() != this)
            return;

        if (isPointerOnTopLayer(pMonitor.lock()))
            return;

        info.cancelled = true;

        selectWindowAtOverviewCursor(true);

        closeAll();
    };

    // Touchscreen: a finger that lands on empty canvas (no window, bar or
    // minimap under it) pans the camera until it lifts. Anything else keeps
    // the behaviour touches had before.
    auto onTouchDown = [this, onCursorSelect](ITouch::SDownEvent e, Event::SCallbackInfo& info) {
        if (sessionLocked() || closing)
            return;

        const auto MONITOR = pMonitor.lock();
        if (MONITOR) {
            // Hyprland maps a touch to the screen its device is bound to, else the focused one.
            PHLMONITOR touchMonitor;
            if (e.device && !e.device->m_boundOutput.empty()) {
                for (const auto& monitor : State::monitorState()->monitors()) {
                    if (monitor && monitor->m_name == e.device->m_boundOutput)
                        touchMonitor = monitor;
                }
            }
            if (!touchMonitor)
                touchMonitor = Desktop::focusState()->monitor();

            if (touchMonitor == MONITOR) {
                // More fingers while one is panning do nothing.
                if (touchPanId >= 0) {
                    touchSwallowed.insert(e.touchID);
                    info.cancelled = true;
                    return;
                }

                const auto GLOBAL   = MONITOR->m_position + e.pos * MONITOR->m_size;
                const auto RAWLOCAL = e.pos * MONITOR->m_size * MONITOR->m_scale;
                bool       onChrome = isPointOnTopLayer(MONITOR, GLOBAL);
                if (!onChrome && ScrollOverview::Config::getCanvasMinimapEnabled() && overviewProgress() > 0.001F) {
                    const float MSCALE = std::max(MONITOR->m_scale, 0.01F);
                    const float WIDTH  = ScrollOverview::Config::getCanvasMinimapWidth() * MSCALE;
                    const float HEIGHT = ScrollOverview::Config::getCanvasMinimapHeight() * MSCALE;
                    const float MARGIN = ScrollOverview::Config::getCanvasMinimapMargin() * MSCALE;
                    const auto  FULL   = MONITOR->m_size * MSCALE;
                    const auto  BUTTON = canvasArrangeButtonBox();
                    onChrome = CBox{FULL.x - MARGIN - WIDTH, FULL.y - MARGIN - HEIGHT, WIDTH, HEIGHT}.containsPoint(RAWLOCAL) ||
                        (!BUTTON.empty() && BUTTON.containsPoint(RAWLOCAL));
                }

                const bool BUSY = dragPendingPrimary || resizePointerDown || scrollingPanPointerDown || dragActiveWindow || resizeActiveWindow;
                if (!onChrome && !BUSY) {
                    const auto LOCAL  = getOverviewPointLocal(MONITOR, GLOBAL);
                    const auto WINDOW = windowAtOverviewPoint(LOCAL);
                    // Zoomed out, a finger on a window is a tap until it moves:
                    // lifting it goes to that window as a click does, dragging pans.
                    if (!WINDOW || navigatorOwnsPointer()) {
                        touchPanId         = e.touchID;
                        touchPanLastLocal  = LOCAL;
                        touchTapStartLocal = LOCAL;
                        touchTapWindow     = WINDOW;
                        markCanvasCameraActive(MONITOR);
                        info.cancelled = true;
                        return;
                    }
                }
            }
        }

        onCursorSelect(e, info);
    };

    auto onTouchUp = [this](ITouch::SUpEvent e, Event::SCallbackInfo& info) {
        if (e.touchID == touchPanId) {
            const auto TAPPED = touchTapWindow.lock();
            endTouchPan();
            info.cancelled = true;
            if (TAPPED && validMapped(TAPPED) && !closing && !sessionLocked() && navigatorOwnsPointer()) {
                // The camera goes to the window first, so leaving fullscreen
                // later shows the canvas right where that window sits.
                landOnWindow(TAPPED);
                requestTouchFullscreen(TAPPED);
            }
        } else if (touchSwallowed.erase(e.touchID) > 0)
            info.cancelled = true;
    };

    auto onTouchCancel = [this](ITouch::SCancelEvent e, Event::SCallbackInfo& info) {
        if (e.touchID == touchPanId) {
            endTouchPan();
            info.cancelled = true;
        } else if (touchSwallowed.erase(e.touchID) > 0)
            info.cancelled = true;
    };

    auto onMouseAxis = [this](IPointer::SAxisEvent e, Event::SCallbackInfo& info) {
        if (info.cancelled || closing || sessionLocked() || scrollOverviewAt(g_pInputManager->getMouseCoordsInternal()).get() != this)
            return;

        markCanvasCameraActive(pMonitor.lock());

        info.cancelled = true;
        const auto MODS      = g_pInputManager->getModsFromAllKBs();
        const bool NAVIGATOR = navigatorOwnsPointer() || canvasTakesScroll();
        const bool WHEEL     = e.source == WL_POINTER_AXIS_SOURCE_WHEEL || e.source == WL_POINTER_AXIS_SOURCE_WHEEL_TILT;
        const bool ZOOM      = (MODS & Input::HL_MODIFIER_CTRL) || (NAVIGATOR && WHEEL);
        if (ZOOM && e.axis == WL_POINTER_AXIS_VERTICAL_SCROLL && e.delta != 0.0) {
            const float DIRECTION = e.delta > 0.0 ? -1.F : 1.F;
            const float FACTOR    = std::exp(DIRECTION * ScrollOverview::Config::getCanvasZoomStep());
            zoomCanvasAt(getOverviewMousePosLocal(pMonitor.lock()), scale->value() * FACTOR);
            updateNavigatorHover();
        } else if (NAVIGATOR) {
            // Two-finger scrolling slides the map, Figma-style.
            const float ZOOMNOW = std::max(scale->value(), 0.01F);
            const float DELTA   = sc<float>(e.delta) * ScrollOverview::Config::getTouchpadScrollFactor() / ZOOMNOW;
            const auto  MOVE    = e.axis == WL_POINTER_AXIS_VERTICAL_SCROLL ? Vector2D{0.F, DELTA} : Vector2D{DELTA, 0.F};
            viewOffset->setValueAndWarp(viewOffset->value() + MOVE);
            markBlurDirty();
            damage();
            updateNavigatorHover();
        } else
            forwardCanvasPointerAxis(e);
        return;
    };

    auto onWindowOpen = [this](PHLWINDOW window) {
        if (closing)
            return;

        if (window && window->m_monitor == pMonitor) {
            if (!isScreensaverWindow(window) && !Fullscreen::controller()->isFullscreen(window)) {
                manageCanvasWindow(window, true);
                followCanvasWindow(window, false);
                noteCanvasLayoutChanged();
            }
        }

        if (sharedStateOwner && SpatialOverview::Navigator::isOpen())
            SpatialOverview::Navigator::rebuildResults(false);

        rebuildPending = true;
        damage();
    };

    auto onWindowClose = [this](PHLWINDOW window) {
        if (closing)
            return;

        if (window) {
            g_canvasNativeLayout.erase(window->metadata().stableID());
            g_canvasSpatialLayout.erase(window->metadata().stableID());
            if (window->layoutTarget()) g_canvasManagedTargets.erase(window->layoutTarget().get());
            if (navigatorHoverWindow.lock() == window)
                navigatorHoverWindow.reset();
        }

        rebuildPending = true;
        damage();
    };

    auto onWindowMove = [this](PHLWINDOW, PHLWORKSPACE) {
        if (closing)
            return;

        rebuildPending = true;
        damage();
    };

    auto onWindowActive = [this](PHLWINDOW window, Desktop::eFocusReason) {
        if (closing)
            return;

        unconstrainCanvasWindows();

        const auto overviewWindow = getOverviewWindowToShow(window);
        const auto fullscreenWindow = overviewWindow && overviewWindow->m_workspace ? getOverviewWindowToShow(Fullscreen::controller()->getFullscreenWindow(overviewWindow->m_workspace)) : PHLWINDOW{};

        if (shouldShowOverviewWindow(fullscreenWindow) && fullscreenWindow->m_workspace == overviewWindow->m_workspace && overviewWindow->isFloating())
            emitFullscreenVisibilityState(fullscreenWindow, true);
        else
            emitFullscreenVisibilityState(overviewWindow, true);

        if (shouldShowOverviewWindow(overviewWindow) && overviewWindow->m_monitor == pMonitor) {
            rebuildPending = true;
            closeOnWindow  = overviewWindow;
            rememberSelection(overviewWindow);

            viewWorkspaceOf(overviewWindow);
        }

        // Focus changes initiated by the canvas already move the intended
        // camera explicitly. External activation (dock instance selection,
        // launcher focus, task switchers) follows the selected window with the
        // camera under the top-layer pointer, falling back to the window's
        // owning output when no dock/menu is involved.
        if (shouldShowOverviewWindow(overviewWindow) && g_canvasInternalFocusDepth == 0) {
            auto cameraOverview = scrollOverviewForMonitor(overviewWindow->m_monitor.lock());
            if (g_pInputManager) {
                const auto pointerOverview = scrollOverviewAt(g_pInputManager->getMouseCoordsInternal());
                const auto pointerMonitor  = pointerOverview ? pointerOverview->pMonitor.lock() : PHLMONITOR{};
                if (pointerMonitor && isPointerOnTopLayer(pointerMonitor))
                    cameraOverview = pointerOverview;
            }

            // A window already on screen stays where you see it.
            if (cameraOverview.get() == this && !canvasWindowOnScreen(overviewWindow))
                followCanvasWindow(overviewWindow, false);
        }

        damage();
    };

    auto onWindowFullscreen = [this](PHLWINDOW window) {
        if (closing || emittingFullscreenVisibilityState || g_canvasRestoring)
            return;

        window = getOverviewWindowToShow(window);
        if (!window || window->m_monitor != pMonitor || !Fullscreen::controller()->isFullscreen(window))
            return;

        return;
    };

    auto onWorkspaceLifecycle = [this](auto) {
        if (closing)
            return;

        rebuildPending = true;
        damage();
    };

    auto onKeyboardKey = [this](IKeyboard::SKeyEvent event, Event::SCallbackInfo& info) {
        const auto KEYSYM = getOverviewKeysym(event);
        if (event.state == WL_KEYBOARD_KEY_STATE_RELEASED &&
            (KEYSYM == XKB_KEY_Super_L || KEYSYM == XKB_KEY_Super_R || KEYSYM == XKB_KEY_Meta_L || KEYSYM == XKB_KEY_Meta_R))
            g_canvasKeyboardNavigationMonitor.reset();

        if (sessionLocked()) {
            SpatialOverview::Navigator::stopRepeat();
            return;
        }

        // Release bookkeeping is global: it must happen even if the press was
        // handled by another output's canvas or a panel has taken focus since.
        if (event.state == WL_KEYBOARD_KEY_STATE_RELEASED) {
            SpatialOverview::Navigator::stopRepeat(event.keycode);
            if ((KEYSYM == XKB_KEY_Alt_L || KEYSYM == XKB_KEY_Alt_R || KEYSYM == XKB_KEY_Meta_L || KEYSYM == XKB_KEY_Meta_R) && SpatialOverview::Navigator::isOpen() &&
                SpatialOverview::Navigator::state().switcher) {
                if (auto* canvas = activeCanvasOverview())
                    canvas->finishSwitcher();
            }
            if (SpatialOverview::Navigator::takeConsumed(event.keycode)) {
                info.cancelled = true;
                return;
            }
        } else if (event.state == WL_KEYBOARD_KEY_STATE_PRESSED)
            SpatialOverview::Navigator::takeConsumed(event.keycode); // a fresh press means its old release was lost

        if (closing || activeScrollOverview().get() != this)
            return;

        if (isTopLayerFocused(pMonitor.lock()))
            return;

        // A panel can disappear while the seat still references its now-
        // unmapped layer surface. Reconcile that split before Hyprland forwards
        // this key, so the very first keystroke after returning to a terminal
        // reaches the active application instead of being dropped.
        ensureCanvasKeyboardFocus();

        const Input::ModifierMask MODS = g_pInputManager->getModsFromAllKBs() & ~(Input::HL_MODIFIER_CAPS | Input::HL_MODIFIER_MOD2);

        if (handleNavigatorKey(event, KEYSYM, MODS)) {
            info.cancelled = true;
            return;
        }

        if (ScrollOverview::Config::getCanvasSpacePan() && KEYSYM == XKB_KEY_space) {
            spacePanHeld = event.state == WL_KEYBOARD_KEY_STATE_PRESSED;
            info.cancelled = true;
            if (!spacePanHeld && scrollingPanPointerDown)
                endScrollingPan();
            return;
        }

    };

    auto onPinchBegin = [this](IPointer::SPinchBeginEvent, Event::SCallbackInfo& info) {
        if (sessionLocked())
            return;
        if (closing || scrollOverviewAt(g_pInputManager->getMouseCoordsInternal()).get() != this)
            return;

        canvasPinching       = true;
        canvasPinchStartZoom = scale->value();
        info.cancelled       = true;
    };

    auto onPinchUpdate = [this](IPointer::SPinchUpdateEvent event, Event::SCallbackInfo& info) {
        if (closing || !canvasPinching || scrollOverviewAt(g_pInputManager->getMouseCoordsInternal()).get() != this)
            return;

        info.cancelled = true;
        zoomCanvasAt(getOverviewMousePosLocal(pMonitor.lock()), canvasPinchStartZoom * sc<float>(event.scale));
    };

    auto onPinchEnd = [this](IPointer::SPinchEndEvent, Event::SCallbackInfo& info) {
        if (!canvasPinching)
            return;

        canvasPinching = false;
        info.cancelled = true;
    };

    mouseMoveHook = Event::bus()->m_events.input.mouse.move.listen(onMouseMove);
    touchMoveHook = Event::bus()->m_events.input.touch.motion.listen(onTouchMove);
    mouseAxisHook = Event::bus()->m_events.input.mouse.axis.listen(onMouseAxis);
    pinchBeginHook = Event::bus()->m_events.gesture.pinch.begin.listen(onPinchBegin);
    pinchUpdateHook = Event::bus()->m_events.gesture.pinch.update.listen(onPinchUpdate);
    pinchEndHook = Event::bus()->m_events.gesture.pinch.end.listen(onPinchEnd);

    mouseButtonHook = Event::bus()->m_events.input.mouse.button.listen(onMouseButton);
    touchDownHook   = Event::bus()->m_events.input.touch.down.listen(onTouchDown);
    touchUpHook     = Event::bus()->m_events.input.touch.up.listen(onTouchUp);
    touchCancelHook = Event::bus()->m_events.input.touch.cancel.listen(onTouchCancel);

    windowOpenHook      = Event::bus()->m_events.window.open.listen(onWindowOpen);
    windowCloseHook     = Event::bus()->m_events.window.close.listen(onWindowClose);
    windowMoveHook      = Event::bus()->m_events.window.moveToWorkspace.listen(onWindowMove);
    windowActiveHook    = Event::bus()->m_events.window.active.listen(onWindowActive);
    windowFullscreenHook = Event::bus()->m_events.window.fullscreen.listen(onWindowFullscreen);
    workspaceCreatedHook = Event::bus()->m_events.workspace.createdLate.listen(onWorkspaceLifecycle);
    workspaceRemovedHook = Event::bus()->m_events.workspace.removed.listen(onWorkspaceLifecycle);
    keyboardKeyHook = Event::bus()->m_events.input.keyboard.key.listen(onKeyboardKey);

    // The canvas desktop at 100% leaves the cursor to the apps under it.
    setCanvasCursor("left_ptr");

    redrawAll();

    if (sharedStateOwner) {
        if (!g_canvasMemoryStarted) {
            g_canvasMemoryStarted     = true;
            g_canvasMemoryRestoreUntil = Time::steadyNow() + std::chrono::seconds(45);
        }
    }
    // Every canvas takes in the windows of its own screen.
    seedCanvasWindows();

    rememberSelection(Desktop::focusState()->window());
    viewportCurrentWorkspace = activeWorkspaceIndex();
    syncSelectionToViewport();
}

void CScrollOverview::renderGlobalWallpaper(PHLMONITOR monitor, const Time::steady_tp& now) {
    if (!monitor)
        return;

    auto& ctx = g_pHyprRenderer->context();
    g_pHyprRenderer->renderBackground(ctx, monitor);

    for (auto const& ls : monitor->m_layerSurfaceLayers[ZWLR_LAYER_SHELL_V1_LAYER_BACKGROUND]) {
        if (!Desktop::View::validMapped(ls.lock()))
            continue;

        g_pHyprRenderer->renderLayer(ctx, ls.lock(), monitor, now);
    }
}

void CScrollOverview::updateBackdropBlurCache(PHLMONITOR monitor, int wallpaperMode, const Time::steady_tp& now) {
    if (!monitor || wallpaperMode == 1 || !ScrollOverview::Config::getBlur())
        return;

    const float BLURSTRENGTH = ScrollOverview::Config::getBlurStrength();
    const bool  BLURENABLED  = ScrollOverview::Config::getBlur();
    if (lastBackdropWallpaperMode != wallpaperMode) {
        backdropBlurDirty         = true;
        lastBackdropWallpaperMode = wallpaperMode;
    }
    if (std::abs(lastBackdropBlurStrength - BLURSTRENGTH) > 0.001F) {
        backdropBlurDirty         = true;
        lastBackdropBlurStrength  = BLURSTRENGTH;
    }
    if (lastBackdropBlurEnabled != BLURENABLED) {
        backdropBlurDirty       = true;
        lastBackdropBlurEnabled = BLURENABLED;
    }

    auto&      ctx        = g_pHyprRenderer->context();
    const auto FBSIZE     = monitor->m_pixelSize;
    const auto RENDERSIZE = monitor->m_transformedSize;
    const auto FBFORMAT   = ctx.m_data.currentFB ? ctx.m_data.currentFB->m_drmFormat : DRM_FORMAT_ARGB8888;
    if (!backdropBlurFB)
        backdropBlurFB = g_pHyprRenderer->createFB("spatialoverview_backdrop_blur");

    if (!backdropBlurFB || !backdropBlurFB->isAllocated() || backdropBlurFB->m_size != FBSIZE || backdropBlurFB->m_drmFormat != FBFORMAT) {
        if (backdropBlurFB)
            backdropBlurFB->release();
        if (!backdropBlurFB || !backdropBlurFB->alloc(sc<int>(FBSIZE.x), sc<int>(FBSIZE.y), FBFORMAT))
            return;
        backdropBlurDirty = true;
    }

    if (!backdropBlurDirty)
        return;

    if (ctx.m_data.currentFB)
        backdropBlurFB->setImageDescription(ctx.m_data.currentFB->imageDescription());

    const CRegion fullDamage{CBox{0, 0, RENDERSIZE.x, RENDERSIZE.y}};

    {
        auto bindBackdrop = g_pHyprRenderer->bindTempFB(ctx, backdropBlurFB);
        g_pHyprRenderer->draw(ctx, CClearPassElement::SClearData{CHyprColor{0.F, 0.F, 0.F, 1.F}}, fullDamage);
        renderGlobalWallpaper(monitor, now);
        OverviewRender::flushPass(monitor);
    }

    // The blend controls transition timing; repeated cached passes give the
    // upper end of the slider a materially larger blur radius as well. The
    // wallpaper cache is static, so this cost is paid only when it is dirty.
    const int ITERATIONS = 1 + sc<int>(std::round(BLURSTRENGTH * 3.F));
    for (int iteration = 0; iteration < ITERATIONS; ++iteration) {
        const auto BLURREDFB  = g_pHyprRenderer->blurFramebuffer(ctx, backdropBlurFB, 1.F, fullDamage);
        const auto BLURREDTEX = BLURREDFB ? BLURREDFB->getTexture() : nullptr;
        if (!BLURREDTEX || !BLURREDTEX->m_size.x || !BLURREDTEX->m_size.y)
            return;

        auto bindBackdrop = g_pHyprRenderer->bindTempFB(ctx, backdropBlurFB);
        g_pHyprRenderer->draw(ctx, CClearPassElement::SClearData{CHyprColor{0.F, 0.F, 0.F, 0.F}}, fullDamage);

        const auto SAVEDTRANSFORM = BLURREDTEX->m_transform;
        BLURREDTEX->m_transform   = Math::wlTransformToHyprutils(Math::invertTransform(monitor->m_transform));
        auto restoreTransform     = Hyprutils::Utils::CScopeGuard([BLURREDTEX, SAVEDTRANSFORM] { BLURREDTEX->m_transform = SAVEDTRANSFORM; });

        const auto SAVEDPROJECTION = ctx.m_data.projectionType;
        g_pHyprRenderer->setProjectionType(ctx, Render::RPT_OUTPUT);
        auto restoreProjection = Hyprutils::Utils::CScopeGuard([&ctx, SAVEDPROJECTION] { g_pHyprRenderer->setProjectionType(ctx, SAVEDPROJECTION); });

        g_pHyprRenderer->draw(
            ctx,
            CTexPassElement::SRenderData{
                .tex    = BLURREDTEX,
                .box    = CBox{0, 0, RENDERSIZE.x, RENDERSIZE.y},
                .damage = fullDamage,
            },
            fullDamage);
    }

    backdropBlurDirty = false;
}

CScrollOverview::SBackdropTransform CScrollOverview::canvasBackdropTransform(PHLMONITOR monitor, float renderScale) const {
    SBackdropTransform result;
    if (!monitor || !SpatialOverview::Tuning::flag("parallax:enabled"))
        return result;
    // At rest the wallpaper stays exactly where the desktop has it, unless
    // parallax is wanted there too; the zoom-out eases it into its layer.
    const float PROGRESS = SpatialOverview::Tuning::flag("parallax:desktop") ? 1.F : overviewProgress();
    if (PROGRESS <= 0.001F)
        return result;

    const double STRENGTH = SpatialOverview::Tuning::number("parallax:strength");
    const double DEPTH    = SpatialOverview::Tuning::number("parallax:depth");
    const double ZOOM     = std::clamp<double>(renderScale, 0.01, 4.0);
    // The camera is viewOffset from the monitor's home; windows move by that
    // times the zoom, the wallpaper by a fraction of it.
    result.offset = -viewOffset->value() * ZOOM * monitor->m_scale * STRENGTH * PROGRESS;
    result.scale  = sc<float>(std::max(0.3, 1.0 + (std::pow(ZOOM, DEPTH) - 1.0) * PROGRESS));
    result.active = result.offset.size() > 0.25 || std::abs(result.scale - 1.F) > 0.0005F;
    return result;
}

bool CScrollOverview::updateBackdropSharpCache(PHLMONITOR monitor, const Time::steady_tp& now) {
    auto& ctx = g_pHyprRenderer->context();
    if (!monitor || !ctx.m_data.currentFB)
        return false;

    const auto FBSIZE     = monitor->m_pixelSize;
    const auto RENDERSIZE = monitor->m_transformedSize;
    const auto FBFORMAT   = ctx.m_data.currentFB->m_drmFormat;
    if (!backdropSharpFB)
        backdropSharpFB = g_pHyprRenderer->createFB("spatialoverview_backdrop_sharp");
    if (!backdropSharpFB)
        return false;
    if (!backdropSharpFB->isAllocated() || backdropSharpFB->m_size != FBSIZE || backdropSharpFB->m_drmFormat != FBFORMAT) {
        backdropSharpFB->release();
        if (!backdropSharpFB->alloc(sc<int>(FBSIZE.x), sc<int>(FBSIZE.y), FBFORMAT))
            return false;
        backdropSharpDirty = true;
    }

    if (backdropSharpDirty) {
        backdropSharpFB->setImageDescription(ctx.m_data.currentFB->imageDescription());
        const CRegion fullDamage{CBox{0, 0, RENDERSIZE.x, RENDERSIZE.y}};
        auto          bindBackdrop = g_pHyprRenderer->bindTempFB(ctx, backdropSharpFB);
        g_pHyprRenderer->draw(ctx, CClearPassElement::SClearData{CHyprColor{0.F, 0.F, 0.F, 1.F}}, fullDamage);
        renderGlobalWallpaper(monitor, now);
        OverviewRender::flushPass(monitor);
        backdropSharpDirty = false;
    }
    return backdropSharpFB->getTexture() != nullptr;
}

// The wallpaper, scaled and shifted, repeated with every other copy mirrored
// so the canvas can pan forever without a seam.
void CScrollOverview::renderBackdropTiled(PHLMONITOR monitor, const SP<Render::ITexture>& texture, float alpha, const SBackdropTransform& transform) {
    if (!monitor || !texture || alpha <= 0.001F)
        return;

    const Vector2D FULL   = monitor->m_transformedSize;
    const Vector2D TILE   = FULL * transform.scale;
    const Vector2D ORIGIN = (FULL - TILE) / 2.0 + transform.offset;
    if (TILE.x < 1.0 || TILE.y < 1.0)
        return;
    const int I0 = sc<int>(std::floor(-ORIGIN.x / TILE.x)), I1 = sc<int>(std::ceil((FULL.x - ORIGIN.x) / TILE.x)) - 1;
    const int J0 = sc<int>(std::floor(-ORIGIN.y / TILE.y)), J1 = sc<int>(std::ceil((FULL.y - ORIGIN.y) / TILE.y)) - 1;

    auto&      ctx        = g_pHyprRenderer->context();
    auto&      RENDERDATA = ctx.m_data;
    const auto PREVIOUSTL = RENDERDATA.primarySurfaceUVTopLeft;
    const auto PREVIOUSBR = RENDERDATA.primarySurfaceUVBottomRight;
    auto       restoreUV  = Hyprutils::Utils::CScopeGuard([&RENDERDATA, PREVIOUSTL, PREVIOUSBR] {
        RENDERDATA.primarySurfaceUVTopLeft     = PREVIOUSTL;
        RENDERDATA.primarySurfaceUVBottomRight = PREVIOUSBR;
    });

    const CRegion DAMAGE{CBox{0, 0, FULL.x, FULL.y}};
    for (int j = J0; j <= J1 && j - J0 < 8; ++j) {
        for (int i = I0; i <= I1 && i - I0 < 8; ++i) {
            // Shared rounded edges, so neighbours meet without a hairline.
            const double X0 = std::round(ORIGIN.x + i * TILE.x), X1 = std::round(ORIGIN.x + (i + 1) * TILE.x);
            const double Y0 = std::round(ORIGIN.y + j * TILE.y), Y1 = std::round(ORIGIN.y + (j + 1) * TILE.y);
            const bool   FLIPX = (i % 2 + 2) % 2 == 1, FLIPY = (j % 2 + 2) % 2 == 1;
            RENDERDATA.primarySurfaceUVTopLeft     = Vector2D{FLIPX ? 1.0 : 0.0, FLIPY ? 1.0 : 0.0};
            RENDERDATA.primarySurfaceUVBottomRight = Vector2D{FLIPX ? 0.0 : 1.0, FLIPY ? 0.0 : 1.0};
            g_pHyprRenderer->draw(
                ctx,
                CTexPassElement::SRenderData{
                    .tex           = texture,
                    .box           = CBox{X0, Y0, X1 - X0, Y1 - Y0},
                    .a             = std::clamp(alpha, 0.F, 1.F),
                    .damage        = DAMAGE,
                    .allowCustomUV = true,
                },
                DAMAGE);
        }
    }
}

void CScrollOverview::renderBackdropBlurCache(PHLMONITOR monitor, float alpha, const SBackdropTransform& transform) {
    if (!monitor || alpha <= 0.001F || !backdropBlurFB || !backdropBlurFB->isAllocated() || !backdropBlurFB->getTexture())
        return;

    const auto TEX = backdropBlurFB->getTexture();
    if (transform.active) {
        renderBackdropTiled(monitor, TEX, alpha, transform);
        return;
    }
    const CRegion fullDamage{CBox{0, 0, monitor->m_transformedSize.x, monitor->m_transformedSize.y}};

    g_pHyprRenderer->draw(
        g_pHyprRenderer->context(),
        CTexPassElement::SRenderData{
            .tex      = TEX,
            .box      = CBox{0, 0, monitor->m_transformedSize.x, monitor->m_transformedSize.y},
            .a        = std::clamp(alpha, 0.F, 1.F),
            .damage   = fullDamage,
        },
        fullDamage);
}

size_t CScrollOverview::activeWorkspaceIndex() const {
    for (size_t i = 0; i < images.size(); ++i) {
        if (images[i]->pWorkspace && images[i]->pWorkspace == startedOn)
            return i;
    }

    return 0;
}

void CScrollOverview::rebuildWorkspaceImages() {
    const auto selectedWorkspace = closeOnWindow ? closeOnWindow->m_workspace : startedOn;
    const auto selectedWindow    = closeOnWindow;
    const auto viewportWorkspace = viewportCurrentWorkspace < images.size() ? images[viewportCurrentWorkspace]->pWorkspace : startedOn;

    images.clear();

    for (const auto& w : State::workspaceState()->workspaces()) {
        const auto WORKSPACE = w.lock();
        if (!valid(WORKSPACE) || workspaceIsSpecial(WORKSPACE))
            continue;

        images.emplace_back(makeShared<SWorkspaceImage>(WORKSPACE));
    }

    std::sort(images.begin(), images.end(), [](const auto& a, const auto& b) { return workspaceIdOf(a->pWorkspace) < workspaceIdOf(b->pWorkspace); });

    if (images.empty()) {
        viewportCurrentWorkspace = 0;
        closeOnWindow.reset();
        return;
    }

    viewportCurrentWorkspace = 0;
    for (size_t i = 0; i < images.size(); ++i) {
        if (images[i]->pWorkspace == viewportWorkspace) {
            viewportCurrentWorkspace = i;
            break;
        }
    }
    if (images[viewportCurrentWorkspace]->pWorkspace != viewportWorkspace) {
        for (size_t i = 0; i < images.size(); ++i) {
            if (images[i]->pWorkspace == selectedWorkspace) {
                viewportCurrentWorkspace = i;
                break;
            }
        }
    }

    closeOnWindow = selectedWindow;
}

void CScrollOverview::seedRememberedSelections() {
    for (const auto& img : images) {
        if (!img->pWorkspace)
            continue;

        const auto WORKSPACEID = workspaceIdOf(img->pWorkspace);

        if (const auto it = rememberedSelection.find(WORKSPACEID); it != rememberedSelection.end()) {
            const auto rememberedWindow = getOverviewWindowToShow(it->second.lock());
            if (rememberedWindow && rememberedWindow->m_workspace == img->pWorkspace && shouldShowOverviewWindow(rememberedWindow))
                continue;
        }

        const auto lastFocusedWindow = getOverviewWindowToShow(img->pWorkspace->getLastFocusedWindow());
        if (!lastFocusedWindow || lastFocusedWindow->m_workspace != img->pWorkspace || !shouldShowOverviewWindow(lastFocusedWindow))
            continue;

        rememberedSelection[WORKSPACEID] = lastFocusedWindow;
    }
}

void CScrollOverview::rememberSelection(PHLWINDOW window) {
    window = getOverviewWindowToShow(window);

    if (!window || !window->m_workspace)
        return;

    rememberedSelection[workspaceIdOf(window->m_workspace)] = window;
}

PHLWINDOW CScrollOverview::windowAtOverviewPoint(const Vector2D& point) const {
    return canvasDesktopWindowAtPoint(point);
}

PHLWINDOW CScrollOverview::windowAtOverviewCursor() {
    return windowAtOverviewPoint(lastMousePosLocal);
}

void CScrollOverview::viewWorkspaceOf(const PHLWINDOW& window) {
    const auto IT = std::ranges::find_if(images, [&window](const auto& image) { return image && image->pWorkspace == window->m_workspace; });
    if (IT != images.end())
        viewportCurrentWorkspace = IT - images.begin();
}

PHLWINDOW CScrollOverview::windowClosestToWorkspaceCenter(size_t workspaceIdx) const {
    const auto MONITOR = pMonitor.lock();
    if (!MONITOR || workspaceIdx >= images.size() || !images[workspaceIdx] || !images[workspaceIdx]->pWorkspace)
        return {};

    const auto& WORKSPACEIMAGE  = images[workspaceIdx];
    const auto  SCALE           = scale->value();
    const auto WORKSPACEBOX = getOverviewWorkspaceBox(MONITOR, SCALE, viewOffset->value());
    const auto FULLSCREENWINDOW = getOverviewWindowToShow(Fullscreen::controller()->getFullscreenWindow(WORKSPACEIMAGE->pWorkspace));
    const bool HASFULLSCREENPATH = !isWorkspaceScrolling(WORKSPACEIMAGE->pWorkspace) && shouldShowOverviewWindow(FULLSCREENWINDOW) &&
        FULLSCREENWINDOW->m_workspace == WORKSPACEIMAGE->pWorkspace;

    PHLWINDOW bestWindow;
    double    bestDistance = std::numeric_limits<double>::max();

    for (const auto& windowRef : WORKSPACEIMAGE->windows) {
        const auto WINDOW = getOverviewWindowToShow(windowRef.lock());
        if (!shouldShowOverviewWindow(WINDOW))
            continue;
        if (HASFULLSCREENPATH && WINDOW != FULLSCREENWINDOW && !WINDOW->isFloating())
            continue;

        const auto WINDOWBOX = getOverviewWindowBox(WINDOW, MONITOR, SCALE, viewOffset->value());
        const auto DISTANCE  = overviewBoxCenterDistanceSquared(WINDOWBOX, WORKSPACEBOX);
        if (DISTANCE >= bestDistance)
            continue;

        bestWindow   = WINDOW;
        bestDistance = DISTANCE;
    }

    return bestWindow;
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

// Unless screens are linked, each has a canvas of its own: a window is on the
// one of its workspace's screen and no other.
static PHLMONITOR canvasHomeScreen(const PHLWINDOW& window) {
    const auto WINDOW = getOverviewWindowToShow(window);
    if (!WINDOW)
        return nullptr;
    const auto MONITOR = WINDOW->m_workspace ? WINDOW->m_workspace->m_monitor.lock() : nullptr;
    return MONITOR ? MONITOR : WINDOW->m_monitor.lock();
}

bool CScrollOverview::shouldShowOverviewWindow(const PHLWINDOW& window) const {
    return ::shouldShowOverviewWindow(window) && (canvasHomeScreen(window) == pMonitor.lock());
}

// The canvas a window is on, when that is another screen's than this one.
CScrollOverview* CScrollOverview::otherCanvasOf(const PHLWINDOW& window) const {
    if (!::shouldShowOverviewWindow(window) || shouldShowOverviewWindow(window))
        return nullptr;
    auto* canvas = canvasOf(scrollOverviewForMonitor(canvasHomeScreen(window)));
    return canvas && canvas != this && !canvas->isClosing() ? canvas : nullptr;
}

CBox CScrollOverview::canvasDesktopWindowBox(const PHLWINDOW& window) const {
    const auto MONITOR = pMonitor.lock();
    if (MONITOR && canvasScreenFixedWindow(window))
        return getOverviewGlobalBox(window->geometricBox(Desktop::View::IGeometric::GEOMETRIC_CURRENT), MONITOR, 1.F, Vector2D{}, false);
    if (!MONITOR || !shouldShowOverviewWindow(window))
        return {};

    return getOverviewGlobalBox(window->geometricBox(Desktop::View::IGeometric::GEOMETRIC_CURRENT), MONITOR, scale->value(), viewOffset->value(), false);
}

CBox CScrollOverview::canvasWorldToScreen(const CBox& world) const {
    const auto MONITOR = pMonitor.lock();
    if (!MONITOR)
        return world;
    const float    ZOOM = std::max(scale->value(), 0.01F);
    const Vector2D HALF = MONITOR->m_size / 2.0;
    return CBox{MONITOR->m_position + HALF + (world.pos() - MONITOR->m_position - HALF - viewOffset->value()) * ZOOM, world.size() * ZOOM};
}

std::optional<CBox> CScrollOverview::canvasScreenToWorld(const CBox& screenGlobal, bool atGoal) const {
    const auto MONITOR = pMonitor.lock();
    if (!MONITOR || closing)
        return std::nullopt;
    // The inverse of getOverviewBox: a monitor-local point p shows the real
    // point  position + half + camera + (p - half) / zoom. atGoal: as it will
    // be once the camera has arrived.
    const float    ZOOM   = std::max(atGoal ? scale->goal() : scale->value(), 0.01F);
    const Vector2D CAMERA = atGoal ? viewOffset->goal() : viewOffset->value();
    const Vector2D HALF   = MONITOR->m_size / 2.0;
    const Vector2D P0     = screenGlobal.pos() - MONITOR->m_position;
    return CBox{MONITOR->m_position + HALF + CAMERA + (P0 - HALF) / ZOOM, screenGlobal.size() / ZOOM};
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

// ---- X11 windows ------------------------------------------------------------------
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
static std::unordered_map<const Desktop::View::CWindow*, SX11Sync> g_x11Sync;

static SP<CXWaylandSurface> x11SurfaceOf(const PHLWINDOW& window) {
    if (!window || !window->backend().isX11())
        return nullptr;
    const auto* x11 = dynamic_cast<const Desktop::View::CX11Backend*>(&window->backend());
    return x11 ? x11->m_xwaylandSurface.lock() : nullptr;
}

SP<CXWaylandSurface> canvasX11SurfaceForXID(uint32_t xid) {
    for (const auto& window : Desktop::windowState()->windows()) {
        if (const auto SURF = x11SurfaceOf(window); SURF && SURF->m_xID == xid)
            return SURF;
    }
    return nullptr;
}

static bool canvasManagesX11(const PHLWINDOW& window) {
    return window && window->backend().isX11() && !window->backend().traits().overrideRedirect && x11SurfaceOf(window) && shouldShowOverviewWindow(window) && !windowIsPinned(window);
}

static SX11Sync* x11Sync(const PHLWINDOW& window, bool create) {
    auto it = g_x11Sync.find(window.get());
    if (it != g_x11Sync.end() && it->second.window.lock() != window) {
        g_x11Sync.erase(it); // a new window at a reused address
        it = g_x11Sync.end();
    }
    if (it == g_x11Sync.end()) {
        if (!create)
            return nullptr;
        it = g_x11Sync.emplace(window.get(), SX11Sync{.window = window}).first;
    }
    return &it->second;
}

static std::optional<Vector2D> canvasX11DrawnPosition(const PHLWINDOW& window) {
    const auto*      SYNC   = x11Sync(window, false);
    const auto       OWNER  = SYNC ? SYNC->owner.lock() : nullptr;
    CScrollOverview* chosen = nullptr;
    double           best   = 0.0;
    for (const auto& overview : scrollOverviews()) {
        auto* canvas = canvasOf(overview);
        if (!canvas || !canvas->canvasAtRestZoom())
            continue;
        const auto BOX = canvas->canvasDrawnGlobalBox(window);
        if (BOX.empty())
            continue;
        if (OWNER && canvas->canvasMonitor() == OWNER) {
            chosen = canvas;
            break;
        }
        const auto VISIBLE = BOX.intersection(canvas->canvasMonitor()->logicalBox());
        if (VISIBLE.width * VISIBLE.height > best) {
            best   = VISIBLE.width * VISIBLE.height;
            chosen = canvas;
        }
    }
    if (!chosen)
        return std::nullopt;
    const auto POS = g_pXWaylandManager->waylandToXWaylandCoords(chosen->canvasDrawnGlobalBox(window).pos(), chosen->canvasMonitor());
    return Vector2D{std::round(POS.x), std::round(POS.y)};
}

float CScrollOverview::canvasZoom() const {
    return scale->value();
}

bool CScrollOverview::canvasAtRestZoom() const {
    return std::abs(scale->value() - 1.F) < 0.001F;
}

// Whether (nearly) all of a window is on the screens as the canvases draw it
// now, one screen or across several.
bool CScrollOverview::canvasWindowOnScreen(const PHLWINDOW& window) {
    double visible = 0.0, area = 0.0;
    for (const auto& overview : scrollOverviews()) {
        const auto* CANVAS  = canvasOf(overview);
        const auto  MONITOR = CANVAS ? CANVAS->canvasMonitor() : nullptr;
        if (!MONITOR)
            continue;
        const auto BOX = CANVAS->canvasDrawnGlobalBox(window);
        if (BOX.empty())
            continue;
        area = std::max(area, BOX.width * BOX.height);
        const auto PART = BOX.intersection(MONITOR->logicalBox());
        visible += PART.width * PART.height;
    }
    return area > 0.0 && visible >= area * 0.9;
}

CBox CScrollOverview::canvasDrawnGlobalBox(const PHLWINDOW& window) const {
    const auto MONITOR = pMonitor.lock();
    if (!MONITOR || closing)
        return {};
    const auto BOX = canvasDesktopWindowBox(window);
    if (BOX.empty())
        return {};
    const double SCALE = std::max(0.01, sc<double>(MONITOR->m_scale));
    return CBox{MONITOR->m_position + BOX.pos() / SCALE, BOX.size() / SCALE};
}

void CScrollOverview::canvasClaimX11Window(const PHLWINDOW& window) {
    const auto MONITOR = pMonitor.lock();
    if (!MONITOR || !canvasManagesX11(window))
        return;
    auto* sync = x11Sync(window, true);
    if (sync->owner.lock() == MONITOR)
        return;
    sync->owner = MONITOR;
    window->sendWindowSize(true);
}

// Hyprland is about to tell an X11 window where it is (hooked).
CBox canvasX11Configure(void* surface, const CBox& box) {
    PHLWINDOW window;
    for (const auto& w : Desktop::windowState()->windows()) {
        if (x11SurfaceOf(w).get() == surface) {
            window = w;
            break;
        }
    }
    if (!canvasManagesX11(window))
        return box;
    const auto DRAWN = canvasX11DrawnPosition(window);
    if (!DRAWN) {
        // Not shown 1:1 anywhere (zoomed out, or off screen): the app keeps
        // the position it last had. Jumping to the real one, which is often
        // on no monitor, or to a zoomed-out spot would have it change
        // monitors, and a game its resolution, as the camera moves.
        auto* sync = x11Sync(window, false);
        if (!sync || !sync->valid)
            return box;
        sync->offset = sync->sent - box.pos();
        return CBox{sync->sent, box.size()};
    }
    auto* sync   = x11Sync(window, true);
    sync->sent   = *DRAWN;
    sync->offset = *DRAWN - box.pos();
    sync->valid  = true;
    return CBox{*DRAWN, box.size()};
}

// An X11 app asks to be put somewhere, in the coordinates it was given (hooked).
CBox canvasX11Request(void* windowPtr, CBox box) {
    const auto* WINDOW = sc<Desktop::View::CWindow*>(windowPtr);
    // Hyprland ignores what a fullscreen window asks for, and a game leaving
    // fullscreen asks for its windowed size before it is out. Keep it for
    // when its screen's canvas is back.
    for (auto& entry : g_canvasFullscreen) {
        if (entry.window.lock().get() == WINDOW) {
            entry.request = box;
            return box;
        }
    }
    const auto  IT     = WINDOW ? g_x11Sync.find(WINDOW) : g_x11Sync.end();
    if (IT == g_x11Sync.end() || !IT->second.valid || IT->second.window.lock().get() != WINDOW || !canvasManagesX11(IT->second.window.lock()))
        return box;
    // A game going borderless fullscreen first asks to cover its monitor
    // exactly: that is the screen it means (see canvasScreenOf).
    const auto SYNCED = IT->second.window.lock();
    const CBox SCREEN = SYNCED->backend().clientToLogical(box, SYNCED->m_monitor.lock());
    IT->second.covers.reset();
    for (const auto& monitor : State::monitorState()->monitors()) {
        const auto MONITORBOX = monitor ? monitor->logicalBox() : CBox{};
        if (monitor && std::abs(SCREEN.x - MONITORBOX.x) < 1.5 && std::abs(SCREEN.y - MONITORBOX.y) < 1.5 && std::abs(SCREEN.width - MONITORBOX.width) < 1.5 &&
            std::abs(SCREEN.height - MONITORBOX.height) < 1.5)
            IT->second.covers = monitor;
    }
    box.x -= IT->second.offset.x;
    box.y -= IT->second.offset.y;
    return box;
}

// After the camera moves, X11 windows are told where they now are.
static void canvasResyncX11Windows() {
    for (const auto& window : Desktop::windowState()->windows()) {
        if (!canvasManagesX11(window))
            continue;
        const auto DRAWN = canvasX11DrawnPosition(window);
        if (!DRAWN)
            continue;
        const auto* SYNC = x11Sync(window, false);
        if (SYNC && SYNC->valid && SYNC->sent.distanceSq(*DRAWN) < 0.25)
            continue;
        window->sendWindowSize(true);
    }
}

// With the canvas gone, X11 windows report their real positions again.
void canvasReleaseX11Windows() {
    std::vector<PHLWINDOW> windows;
    for (const auto& [_, sync] : g_x11Sync) {
        if (const auto WINDOW = sync.window.lock(); validMapped(WINDOW))
            windows.push_back(WINDOW);
    }
    g_x11Sync.clear();
    for (const auto& window : windows)
        window->sendWindowSize(true);
}

// ---- Fullscreen on the canvas -----------------------------------------------------
// A window that goes fullscreen (a game, a video, Super+F) fills the screen
// the canvas shows it on. Only that screen's canvas steps aside, nothing is
// re-tiled, and it comes back with its camera when the window leaves
// fullscreen, closes, or its workspace leaves that screen. Other screens keep
// their canvas. Wine games in borderless "windowed fullscreen" ask for
// fullscreen themselves once they cover a monitor.
bool openCanvasOverview(PHLMONITOR monitor); // main.cpp

static std::vector<SCanvasFullscreen> g_canvasFullscreenPending;
static wl_event_source*               g_canvasFullscreenIdle     = nullptr;
static bool                           g_canvasFullscreenApplying = false;

static PHLMONITOR monitorAt(const Vector2D& point) {
    PHLMONITOR nearest;
    double     best = INFINITY;
    for (const auto& monitor : State::monitorState()->monitors()) {
        if (!monitor || !monitor->m_enabled)
            continue;
        const auto BOX = monitor->logicalBox();
        if (BOX.containsPoint(point))
            return monitor;
        const double D = BOX.closestPoint(point).distanceSq(point);
        if (D < best) {
            best    = D;
            nearest = monitor;
        }
    }
    return nearest;
}

// The screen a window is shown on. An X11 app means the monitor it asked to
// cover, else the one it was told it is on; otherwise the canvas under the pointer if it shows the
// window, else the one showing most of it.
static PHLMONITOR canvasScreenOf(const PHLWINDOW& window) {
    if (window->backend().isX11()) {
        if (const auto* SYNC = x11Sync(window, false); SYNC && SYNC->valid) {
            if (const auto COVERS = SYNC->covers.lock(); COVERS && canvasOf(scrollOverviewForMonitor(COVERS)))
                return COVERS;
            const auto MONITOR = monitorAt(g_pXWaylandManager->xwaylandToWaylandCoords(SYNC->sent) + window->sizeAnimation()->goal() / 2.0);
            if (MONITOR && canvasOf(scrollOverviewForMonitor(MONITOR)))
                return MONITOR;
        }
    }
    const auto CURSOR = g_pInputManager->getMouseCoordsInternal();
    PHLMONITOR chosen;
    double     best = 0.0;
    for (const auto& overview : scrollOverviews()) {
        const auto* CANVAS  = canvasOf(overview);
        const auto  MONITOR = CANVAS ? CANVAS->canvasMonitor() : nullptr;
        if (!MONITOR)
            continue;
        const auto VISIBLE = CANVAS->canvasDrawnGlobalBox(window).intersection(MONITOR->logicalBox());
        const auto AREA    = VISIBLE.width * VISIBLE.height;
        if (AREA <= 0.0)
            continue;
        if (MONITOR->logicalBox().containsPoint(CURSOR))
            return MONITOR;
        if (AREA > best) {
            best   = AREA;
            chosen = MONITOR;
        }
    }
    if (chosen)
        return chosen;
    const auto OWN = window->m_monitor.lock();
    return OWN && canvasOf(scrollOverviewForMonitor(OWN)) ? OWN : nullptr;
}

// Restart a window's move and resize from `from` (in the coordinates its box
// is in) to where it is going.
static void animateWindowFrom(const PHLWINDOW& window, const CBox& from) {
    const auto POS  = window->positionAnimation()->goal();
    const auto SIZE = window->sizeAnimation()->goal();
    window->positionAnimation()->setValueAndWarp(from.pos());
    window->sizeAnimation()->setValueAndWarp(from.size());
    *window->positionAnimation() = POS;
    *window->sizeAnimation()     = SIZE;
}

static void canvasFullscreenStepAside(const PHLWINDOW& window, const PHLMONITOR& monitor) {
    auto* canvas = canvasOf(scrollOverviewForMonitor(monitor));
    if (!canvas || canvas->isClosing())
        return;

    g_canvasFullscreenApplying = true;
    // It grows out of where the canvas drew it (zoomed out or not), not out of
    // its place on the canvas, which Hyprland would take for screen coordinates.
    std::optional<CBox> before, from;
    if (const auto IT = g_canvasWindowedBox.find(window.get()); IT != g_canvasWindowedBox.end() && IT->second.window.lock() == window) {
        before = IT->second.box;
        from   = canvas->canvasWorldToScreen(*before);
    }
    // Fullscreen happens on the window's own workspace and monitor; bring it
    // to the screen it was shown on first. (When an X11 app moves itself onto
    // another screen's workspace, Hyprland can leave its monitor behind.)
    if (const auto WORKSPACE = monitor->m_activeWorkspace; WORKSPACE && (window->m_workspace != WORKSPACE || window->m_monitor != monitor)) {
        const auto MODES = Fullscreen::controller()->getFullscreenModes(window);
        Fullscreen::controller()->setFullscreenMode(window, Fullscreen::FSMODE_NONE, Fullscreen::FSMODE_NONE);
        moveCanvasWindowToWorkspace(window, WORKSPACE);
        window->m_monitor = monitor;
        Fullscreen::controller()->setFullscreenMode(window, MODES.internal, MODES.client);
    }
    g_canvasFullscreen.push_back({.window = window, .monitor = monitor, .before = before, .savedCamera = canvas->restingCameraOffset()});
    removeOverview(canvas);
    g_canvasFullscreenApplying = false;
    if (from)
        animateWindowFrom(window, *from);

    Desktop::focusState()->fullWindowFocus(window, Desktop::FOCUS_REASON_DESKTOP_STATE_CHANGE);
    window->sendWindowSize(true);
}

static void canvasPlaceAfterFullscreen(const SCanvasFullscreen& entry, CScrollOverview* canvas, const PHLWINDOW& WINDOW, const PHLMONITOR& MONITOR);


static void canvasFullscreenComeBack(const SCanvasFullscreen& entry) {
    const auto WINDOW  = entry.window.lock();
    const auto MONITOR = entry.monitor.lock();
    const bool FOCUSED = WINDOW && Desktop::focusState()->window() == WINDOW;
    if (!MONITOR || scrollOverviewForMonitor(MONITOR) || !openCanvasOverview(MONITOR))
        return;
    auto* canvas = canvasOf(scrollOverviewForMonitor(MONITOR));
    if (!canvas)
        return;
    const auto TARGET = validMapped(WINDOW) ? WINDOW->layoutTarget() : nullptr;
    if (!TARGET || WINDOW->m_workspace != MONITOR->m_activeWorkspace || Fullscreen::controller()->isFullscreen(WINDOW)) {
        if (!validMapped(WINDOW)) {
            auto current = getOverviewWindowToShow(Desktop::focusState()->window());
            if (!current || current->m_monitor != MONITOR || !shouldShowOverviewWindow(current))
                current = MONITOR->m_activeWorkspace ? getOverviewWindowToShow(MONITOR->m_activeWorkspace->getLastFocusedWindow()) : nullptr;
            if (validMapped(current) && shouldShowOverviewWindow(current)) {
                canvas->canvasAdoptFocus(current);
                canvas->followCanvasWindow(current, true, false);
            } else if (entry.savedCamera) {
                canvas->warpCameraOffset(*entry.savedCamera);
            }
        }
        return;
    }
    // The keyboard stays with the window that left fullscreen, not with
    // whatever the reopened canvas had selected.
    auto keepFocus = Hyprutils::Utils::CScopeGuard([canvas, WINDOW, FOCUSED] {
        if (!FOCUSED)
            return;
        if (Desktop::focusState()->window() != WINDOW)
            Desktop::focusState()->fullWindowFocus(WINDOW, Desktop::FOCUS_REASON_DESKTOP_STATE_CHANGE);
        canvas->canvasAdoptFocus(WINDOW);
    });
    const auto FULLSCREEN = canvas->canvasScreenToWorld(MONITOR->logicalBox());
    canvasPlaceAfterFullscreen(entry, canvas, WINDOW, MONITOR);
    // It shrinks back from the full screen into its place.
    if (FULLSCREEN)
        animateWindowFrom(WINDOW, *FULLSCREEN);
}

// Where a window that left fullscreen goes on its screen's canvas.
static void canvasPlaceAfterFullscreen(const SCanvasFullscreen& entry, CScrollOverview* canvas, const PHLWINDOW& WINDOW, const PHLMONITOR& MONITOR) {
    const auto TARGET = WINDOW->layoutTarget();
    if (!TARGET)
        return;
    // Back from fullscreen: an X11 app gets what it asked for meanwhile, on
    // the screen as the canvas shows it.
    if (entry.request) {
        const CBox SCREEN = WINDOW->backend().clientToLogical(*entry.request, MONITOR);
        if (const auto WORLD = canvas->canvasScreenToWorld(SCREEN)) {
            TARGET->rememberFloatingSize(SCREEN.size());
            TARGET->setPositionGlobal(CBox{WORLD->pos(), SCREEN.size()});
            WINDOW->sendWindowSize(true);
        }
        return;
    }
    // Everything else goes back where it was.
    if (entry.before) {
        TARGET->rememberFloatingSize(entry.before->size());
        TARGET->setPositionGlobal(*entry.before);
        WINDOW->sendWindowSize(true);
        return;
    }
    if (canvas->canvasDrawsWindow(WINDOW))
        return;
    // Never drawn before: if it put itself at a screen position meanwhile,
    // while nothing translated it, show it there.
    const auto SCREEN = MONITOR->logicalBox();
    auto       box    = WINDOW->getWindowMainSurfaceBox();
    box.x             = std::clamp(box.x, SCREEN.x, std::max(SCREEN.x, SCREEN.x + SCREEN.width - box.width));
    box.y             = std::clamp(box.y, SCREEN.y, std::max(SCREEN.y, SCREEN.y + SCREEN.height - box.height));
    if (const auto WORLD = canvas->canvasScreenToWorld(box)) {
        TARGET->setPositionGlobal(CBox{WORLD->pos(), box.size()});
        TARGET->warpPositionSize();
    }
}

static void canvasFullscreenCheck(void*) {
    g_canvasFullscreenIdle = nullptr;
    if (g_canvasRestoring)
        return;

    auto pending = std::move(g_canvasFullscreenPending);
    g_canvasFullscreenPending.clear();
    for (const auto& request : pending) {
        const auto WINDOW  = request.window.lock();
        const auto MONITOR = request.monitor.lock();
        if (validMapped(WINDOW) && MONITOR && Fullscreen::controller()->isFullscreen(WINDOW) && !canvasFullscreenWindow(WINDOW))
            canvasFullscreenStepAside(WINDOW, MONITOR);
    }

    std::vector<SCanvasFullscreen> done;
    std::erase_if(g_canvasFullscreen, [&done](const auto& entry) {
        const auto WINDOW  = entry.window.lock();
        const auto MONITOR = entry.monitor.lock();
        const bool OVER    = !validMapped(WINDOW) || !MONITOR || !Fullscreen::controller()->isFullscreen(WINDOW) || WINDOW->m_workspace != MONITOR->m_activeWorkspace;
        if (OVER)
            done.push_back(entry);
        return OVER;
    });
    for (const auto& entry : done)
        canvasFullscreenComeBack(entry);
}

// Hyprland keeps a pointer confinement in the window's real coordinates, which
// on the canvas are not where it is drawn: the pointer would be trapped
// somewhere invisible. Release those; a window the canvas does not draw (a
// fullscreen game on a screen of its own) keeps its own, so its mouse-look
// stays on it.
void unconstrainCanvasWindows() {
    const auto CONSTRAINTS = g_pInputManager->m_constraints; // deactivating a one-shot one removes it
    for (const auto& ref : CONSTRAINTS) {
        const auto CONSTRAINT = ref.lock();
        if (!CONSTRAINT || !CONSTRAINT->isActive())
            continue;
        const auto OWNER  = CONSTRAINT->owner();
        const auto WINDOW = OWNER && OWNER->view() ? Desktop::View::CWindow::fromView(OWNER->view()) : nullptr;
        if (WINDOW && !shouldShowOverviewWindow(WINDOW))
            continue;
        CONSTRAINT->deactivate();
    }
}

bool canvasCursorHidden(); // Cursor.cpp

// A fullscreen game with its cursor hidden (mouse-look) keeps the pointer on
// its screen: a pointer you cannot see must not wander onto the next screen
// and give focus to a window there. Games often do not confine it. Wine hides
// the cursor with an empty 1x1 image rather than none. From main.cpp's
// mouse-move listener; true: the move is undone.
bool canvasKeepPointerOnFullscreen();

// The canvas turns Hyprland's focus-follows-mouse off (it focuses on its own
// terms). A screen whose canvas stepped aside for a fullscreen window gets it
// back, as your follow_mouse setting says: the pointer moving onto it focuses
// that window.
static void canvasFollowMouseOntoFullscreen() {
    if (g_canvasFullscreen.empty() || g_userFollowMouse != 1 || scrollOverviews().empty())
        return;
    const auto POS = g_pInputManager->getMouseCoordsInternal();
    for (const auto& entry : g_canvasFullscreen) {
        const auto WINDOW  = entry.window.lock();
        const auto MONITOR = entry.monitor.lock();
        if (validMapped(WINDOW) && MONITOR && MONITOR->logicalBox().containsPoint(POS) && Desktop::focusState()->window() != WINDOW) {
            Desktop::focusState()->fullWindowFocus(WINDOW, Desktop::FOCUS_REASON_FFM);
            return;
        }
    }
}

// The same for a screen that has no canvas while another one does. Only when
// the pointer comes onto a window, so focus moved by keyboard stays put.
static void canvasFollowMouseBesideCanvas() {
    static PHLWINDOWREF lastHovered;
    if (scrollOverviews().empty() || g_userFollowMouse != 1)
        return;
    const auto POS     = g_pInputManager->getMouseCoordsInternal();
    const auto MONITOR = State::monitorState()->query().vec(POS).run();
    if (!MONITOR || scrollOverviewForMonitor(MONITOR) || canvasSteppedAside(MONITOR) || g_layoutManager->dragController()->target()) {
        lastHovered.reset();
        return;
    }
    // Not a window under a panel or menu, nor while one holds the keyboard.
    Vector2D   local;
    PHLLS      layer;
    const auto& HIT    = Desktop::viewState()->hitTest();
    const bool COVERED = !g_pInputManager->m_exclusiveKeyboardLSes.empty() || g_pSeatManager->m_seatGrab || HIT.layerPopupSurfaceAt(POS, MONITOR, &local, &layer) ||
        HIT.layerSurfaceAt(POS, &MONITOR->m_layerSurfaceLayers[ZWLR_LAYER_SHELL_V1_LAYER_OVERLAY], &local, &layer) ||
        HIT.layerSurfaceAt(POS, &MONITOR->m_layerSurfaceLayers[ZWLR_LAYER_SHELL_V1_LAYER_TOP], &local, &layer);
    const auto WINDOW = COVERED ? nullptr : HIT.windowAt(POS, Desktop::View::RESERVED_EXTENTS | Desktop::View::INPUT_EXTENTS | Desktop::View::ALLOW_FLOATING);
    if (!validMapped(WINDOW) || lastHovered.lock() == WINDOW)
        return;
    lastHovered = WINDOW;
    if (Desktop::focusState()->window() != WINDOW)
        Desktop::focusState()->fullWindowFocus(WINDOW, Desktop::FOCUS_REASON_FFM);
}

// Pointer moves, from main.cpp's listener; true: the move is undone.
bool canvasPointerMoved() {
    if (canvasKeepPointerOnFullscreen())
        return true;
    canvasFollowMouseOntoFullscreen();
    canvasFollowMouseBesideCanvas();
    return false;
}

bool canvasKeepPointerOnFullscreen() {
    const auto WINDOW = getOverviewWindowToShow(Desktop::focusState()->window());
    const auto ENTRY  = std::ranges::find_if(g_canvasFullscreen, [&WINDOW](const auto& entry) { return WINDOW && entry.window.lock() == WINDOW; });
    const auto MONITOR = ENTRY != g_canvasFullscreen.end() ? ENTRY->monitor.lock() : nullptr;
    if (!MONITOR)
        return false;
    if (!canvasCursorHidden())
        return false;
    const auto BOX = MONITOR->logicalBox();
    const auto POS = g_pInputManager->getMouseCoordsInternal();
    if (BOX.containsPoint(POS))
        return false;
    Pointer::pointerController()->warpTo(Vector2D{std::clamp(POS.x, BOX.x, BOX.x + BOX.width - 1.0), std::clamp(POS.y, BOX.y, BOX.y + BOX.height - 1.0)}, true);
    return true;
}

// Opening the canvas on a screen a fullscreen window has to itself (Super+
// Ctrl+G) takes the screen back: the window leaves fullscreen and is on the
// canvas where it was, where it can be seen and picked. Called by main.cpp once that screen's canvas is open.
void canvasReclaimScreen(const PHLMONITOR& monitor) {
    const auto IT = std::ranges::find_if(g_canvasFullscreen, [&monitor](const auto& entry) { return entry.monitor.lock() == monitor; });
    if (IT == g_canvasFullscreen.end())
        return;
    const auto ENTRY  = *IT;
    const auto WINDOW = ENTRY.window.lock();
    g_canvasFullscreen.erase(IT);
    auto* canvas = canvasOf(scrollOverviewForMonitor(monitor));
    if (!canvas || !validMapped(WINDOW) || !Fullscreen::controller()->isFullscreen(WINDOW))
        return;
    g_canvasFullscreenApplying = true;
    Fullscreen::controller()->setFullscreenMode(WINDOW, Fullscreen::FSMODE_NONE, Fullscreen::FSMODE_NONE);
    g_canvasFullscreenApplying = false;
    canvasPlaceAfterFullscreen(ENTRY, canvas, WINDOW, monitor);
}

// While the focused screen's canvas has stepped aside, no canvas is the
// active one: focus and keys there are the fullscreen window's.
bool canvasSteppedAside(const PHLMONITOR& monitor) {
    return monitor && std::ranges::any_of(g_canvasFullscreen, [&monitor](const auto& entry) { return entry.monitor.lock() == monitor; });
}

// Window and workspace events, from main.cpp.
void canvasFullscreenEvent(PHLWINDOW window) {
    if (g_canvasFullscreenApplying || g_canvasRestoring)
        return;
    window = getOverviewWindowToShow(window);
    if (window && Fullscreen::controller()->isFullscreen(window) && shouldShowOverviewWindow(window)) {
        if (const auto MONITOR = canvasScreenOf(window))
            g_canvasFullscreenPending.push_back({window, MONITOR});
    }
    if (g_canvasFullscreenPending.empty() && g_canvasFullscreen.empty())
        return;
    if (!g_canvasFullscreenIdle && g_pCompositor)
        g_canvasFullscreenIdle = wl_event_loop_add_idle(g_pCompositor->m_wlEventLoop, canvasFullscreenCheck, nullptr);
}

void canvasFullscreenReset() {
    if (g_canvasFullscreenIdle)
        wl_event_source_remove(g_canvasFullscreenIdle);
    g_canvasFullscreenIdle = nullptr;
    g_canvasFullscreenPending.clear();
    g_canvasFullscreen.clear();
    g_canvasWindowedBox.clear();
}

// ---- State for scripts and tests (hyprctl spatialoverview) --------------------------
static std::string jsonString(const std::string& text) {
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

static std::string canvasFillJson(); // below

std::string canvasStateJson() {
    std::string screens, fullscreen;
    for (const auto& overview : scrollOverviews()) {
        const auto* CANVAS  = canvasOf(overview);
        const auto  MONITOR = CANVAS ? CANVAS->canvasMonitor() : nullptr;
        if (!MONITOR)
            continue;
        const auto CAMERA = CANVAS->canvasScreenToWorld(MONITOR->logicalBox());
        screens += std::format("{}{{\"monitor\": {}, \"zoom\": {:.3f}, \"closing\": {}, \"view\": [{:.0f}, {:.0f}, {:.0f}, {:.0f}]}}", screens.empty() ? "" : ", ",
                               jsonString(MONITOR->m_name), CANVAS->canvasZoom(), CANVAS->isClosing() ? "true" : "false",
                               CAMERA ? CAMERA->x : 0.0, CAMERA ? CAMERA->y : 0.0, CAMERA ? CAMERA->width : 0.0, CAMERA ? CAMERA->height : 0.0);
    }
    for (const auto& entry : g_canvasFullscreen) {
        const auto WINDOW  = entry.window.lock();
        const auto MONITOR = entry.monitor.lock();
        fullscreen += std::format("{}{{\"window\": {}, \"monitor\": {}}}", fullscreen.empty() ? "" : ", ", jsonString(WINDOW ? WINDOW->metadata().title() : ""), jsonString(MONITOR ? MONITOR->m_name : ""));
    }
    const auto SELECTED = SpatialOverview::Navigator::isOpen() ? SpatialOverview::Navigator::selectedWindow() : PHLWINDOW{};
    return std::format("{{\"screens\": [{}], \"fullscreen\": [{}], \"filled\": [{}], \"selected\": {}}}\n", screens, fullscreen, canvasFillJson(),
                       jsonString(SELECTED ? SELECTED->metadata().title() : ""));
}

// ---- Fill the screen (Super+T on the canvas) ---------------------------------------
// Everything floats on the canvas, so the float/tile toggle has nothing to
// do there. Instead the window fills the screen it is shown on, 1:1 and
// minus bars; again puts it back where and how big it was.
struct SCanvasFill {
    PHLWINDOWREF window;
    CBox         before;
    CBox         filled;
};
static std::unordered_map<const Desktop::View::CWindow*, SCanvasFill> g_canvasFill;

// False only when no canvas desktop is running (the key then does what it
// does without the canvas); a window it can't fill is left as it is.
static std::string canvasFillJson() {
    std::string out;
    for (const auto& [_, entry] : g_canvasFill) {
        if (const auto WINDOW = entry.window.lock())
            out += (out.empty() ? "" : ", ") + jsonString(WINDOW->metadata().title());
    }
    return out;
}

// SUPER + O on the canvas: the window stays where it is on the screen while
// the canvas moves under it (pinned); again puts it back on the canvas right
// where it then is. 
bool canvasTogglePin(PHLWINDOW window) {
    if (std::ranges::none_of(scrollOverviews(), [](const auto& overview) {
            const auto* CANVAS = canvasOf(overview);
            return CANVAS && !CANVAS->isClosing();
        }))
        return false;

    window            = getOverviewWindowToShow(window);
    const auto TARGET = validMapped(window) ? window->layoutTarget() : nullptr;
    if (!TARGET || !window->isFloating() || Fullscreen::controller()->isFullscreen(window) || (window->m_workspace && workspaceIsSpecial(window->m_workspace)))
        return true;

    if (windowIsPinned(window)) {
        const auto BOX     = CBox{window->positionAnimation()->goal(), window->sizeAnimation()->goal()};
        auto*      canvas  = canvasOf(scrollOverviewForMonitor(monitorAt(BOX.middle())));
        (void)Config::Actions::pinWindow(Config::Actions::TOGGLE_ACTION_DISABLE, window);
        if (const auto WORLD = canvas ? canvas->canvasScreenToWorld(CBox{BOX.pos(), BOX.size() * canvas->canvasZoom()}) : std::nullopt) {
            TARGET->setPositionGlobal(CBox{WORLD->pos(), BOX.size()});
            TARGET->warpPositionSize();
            window->sendWindowSize(true);
        }
        return true;
    }

    const auto MONITOR = canvasScreenOf(window);
    auto*      canvas  = MONITOR ? canvasOf(scrollOverviewForMonitor(MONITOR)) : nullptr;
    if (!canvas || !shouldShowOverviewWindow(window))
        return true;
    canvas->canvasAdoptFocus(window);
    // Where it is drawn once the camera has arrived, at its own size.
    const auto REAL   = CBox{window->positionAnimation()->goal(), window->sizeAnimation()->goal()};
    const auto ORIGIN = canvas->canvasScreenToWorld(MONITOR->logicalBox(), true);
    if (!ORIGIN)
        return true;
    const Vector2D SCREENPOS = MONITOR->m_position + (REAL.pos() - ORIGIN->pos()) * (MONITOR->m_size.x / std::max(1.0, ORIGIN->width));
    TARGET->setPositionGlobal(CBox{SCREENPOS, REAL.size()});
    TARGET->warpPositionSize();
    (void)Config::Actions::pinWindow(Config::Actions::TOGGLE_ACTION_ENABLE, window);
    window->sendWindowSize(true);
    return true;
}

// The area Super+T fills: the screen minus what bars and docks reserve, with
// the gap tiled windows keep (general:gaps_out) all around it, and the
// window's border inside that gap, as for a tiled window.
static CBox canvasFillArea(const PHLMONITOR& monitor, const PHLWINDOW& window) {
    auto box = monitor->logicalBoxMinusReserved();
    if (const auto* GAPS = sc<Config::CCssGapData*>(ScrollOverview::Config::valueRef<Config::IComplexConfigValue>("general:gaps_out").ptr())) {
        box.x += GAPS->m_left;
        box.y += GAPS->m_top;
        box.width -= GAPS->m_left + GAPS->m_right;
        box.height -= GAPS->m_top + GAPS->m_bottom;
    }
    const double BORDER = window ? window->presentation().borderSize() : 0;
    return CBox{box.x + BORDER, box.y + BORDER, box.width - 2 * BORDER, box.height - 2 * BORDER};
}

bool canvasToggleFill(PHLWINDOW window) {
    if (std::ranges::none_of(scrollOverviews(), [](const auto& overview) {
            const auto* CANVAS = canvasOf(overview);
            return CANVAS && !CANVAS->isClosing();
        }))
        return false;

    window            = getOverviewWindowToShow(window);
    const auto TARGET = window ? window->layoutTarget() : nullptr;
    if (!shouldShowOverviewWindow(window) || !TARGET || !TARGET->floating() || windowIsPinned(window) || Fullscreen::controller()->isFullscreen(window))
        return true;

    const auto MONITOR = canvasScreenOf(window);
    auto*      canvas  = MONITOR ? canvasOf(scrollOverviewForMonitor(MONITOR)) : nullptr;
    if (!canvas)
        return true;

    canvas->canvasAdoptFocus(window);
    // A filled window is the one you are looking at: on top of the others.
    (void)Config::Actions::alterZOrder("top", window);

    const auto apply = [&](const CBox& box) {
        TARGET->rememberFloatingSize(box.size());
        TARGET->setPositionGlobal(box);
        window->sendWindowSize(true);
    };

    const auto NOW = CBox{window->positionAnimation()->goal(), window->sizeAnimation()->goal()};
    if (const auto IT = g_canvasFill.find(window.get()); IT != g_canvasFill.end()) {
        const auto ENTRY = IT->second;
        g_canvasFill.erase(IT);
        if (ENTRY.window.lock() == window) {
            // Untouched since: back exactly where and how big it was.
            if (NOW.pos().distanceSq(ENTRY.filled.pos()) < 1.0 && NOW.size().distanceSq(ENTRY.filled.size()) < 1.0) {
                apply(ENTRY.before);
                return true;
            }
            // Moved since: its old size, around where it is now.
            if (NOW.size().distanceSq(ENTRY.filled.size()) < 1.0) {
                apply(CBox{NOW.middle() - ENTRY.before.size() / 2.0, ENTRY.before.size()});
                return true;
            }
            // Resized since: it is not filling anything any more; fill again.
        }
    }

    const auto AREA  = canvasFillArea(MONITOR, window);
    const auto WORLD = canvas->canvasScreenToWorld(AREA, true);
    if (!WORLD)
        return true;
    const CBox FILLED{WORLD->pos(), AREA.size()};
    g_canvasFill[window.get()] = {.window = window, .before = NOW, .filled = FILLED};
    apply(FILLED);
    return true;
}

// Where a canvas window's popups must stay: the screen as the canvas that
// shows the window draws it (minus bars), in the real coordinates the popup
// positioner works in. That canvas is the one under the pointer when it draws
// the window (a right click happens there), else any that draws it.
std::optional<CBox> canvasPopupConstraint(const PHLWINDOW& window) {
    const auto       CURSOR = g_pInputManager->getMouseCoordsInternal();
    CScrollOverview* chosen = nullptr;
    for (const auto& overview : scrollOverviews()) {
        auto* canvas = canvasOf(overview);
        if (!canvas || !canvas->canvasDrawsWindow(window))
            continue;
        if (const auto MONITOR = canvas->canvasMonitor(); MONITOR && MONITOR->logicalBox().containsPoint(CURSOR)) {
            chosen = canvas;
            break;
        }
        if (!chosen)
            chosen = canvas;
    }
    const auto MONITOR = chosen ? chosen->canvasMonitor() : nullptr;
    return MONITOR ? chosen->canvasScreenToWorld(MONITOR->logicalBoxMinusReserved()) : std::nullopt;
}

// Popups fade in and out on Hyprland's animation timer, which asks for a
// redraw of the popup's real box; on the canvas that box may be on no monitor
// at all, and the fade would freeze part-way. While a popup this canvas draws
// is fading, keep asking for frames. (A timer rather than a callback on the
// popup, so nothing of the plugin is left inside Hyprland's objects.)
static wl_event_source* g_popupFadeTimer = nullptr;
bool                    popupTreeFading(const PHLWINDOW& window); // Popups.cpp

static int popupFadeTick(void*) {
    for (const auto& overview : scrollOverviews()) {
        if (auto* canvas = canvasOf(overview))
            canvas->damage();
    }
    return 0;
}

bool CScrollOverview::canvasPopupFading() const {
    for (const auto& window : Desktop::windowState()->windows()) {
        if (window && canvasDrawsWindow(window) && popupTreeFading(window))
            return true;
    }
    return false;
}

static void schedulePopupFadeFrame() {
    if (!g_popupFadeTimer && g_pCompositor)
        g_popupFadeTimer = wl_event_loop_add_timer(g_pCompositor->m_wlEventLoop, popupFadeTick, nullptr);
    if (g_popupFadeTimer)
        wl_event_source_timer_update(g_popupFadeTimer, 4);
}

PHLWINDOW CScrollOverview::canvasDesktopWindowAtPoint(const Vector2D& point, CBox* renderedBox, Vector2D* surfaceLocal) const {

    const auto MONITOR = pMonitor.lock();
    if (!MONITOR)
        return {};

    const float FACTOR  = std::max(0.01F, scale->value() * MONITOR->m_scale);
    const auto& WINDOWS = Desktop::windowState()->windows();

    // X11 menus and tooltips first: they are on top, at their screen spot.
    for (auto it = WINDOWS.rbegin(); it != WINDOWS.rend(); ++it) {
        const auto& WINDOW = *it;
        if (!canvasScreenFixedWindow(WINDOW))
            continue;
        const auto BOX = canvasDesktopWindowBox(WINDOW);
        if (!BOX.containsPoint(point))
            continue;
        if (renderedBox)
            *renderedBox = BOX;
        if (surfaceLocal)
            *surfaceLocal = (point - BOX.pos()) * (1.F / std::max(0.01F, sc<float>(MONITOR->m_scale)));
        return WINDOW;
    }

    // Popups first: menus hang outside their window, drawn above everything,
    // and must get the pointer there too. Hyprland's hit tester then picks
    // the popup surface from the window-relative point.
    for (auto it = WINDOWS.rbegin(); it != WINDOWS.rend(); ++it) {
        const auto WINDOW = getOverviewWindowToShow(*it);
        if (!shouldShowOverviewWindow(WINDOW) || windowIsPinned(WINDOW) || WINDOW->backend().isX11() || !WINDOW->popupHead())
            continue;
        const auto BOX = canvasDesktopWindowBox(WINDOW);
        if (BOX.empty())
            continue;
        const Vector2D LOCAL = (point - BOX.pos()) * (1.F / FACTOR);
        if (!WINDOW->popupHead()->at(WINDOW->geometricBox(Desktop::View::IGeometric::GEOMETRIC_CURRENT).pos() + LOCAL))
            continue;
        if (renderedBox)
            *renderedBox = BOX;
        if (surfaceLocal)
            *surfaceLocal = LOCAL;
        return WINDOW;
    }

    std::unordered_set<const void*> visited;
    for (auto it = WINDOWS.rbegin(); it != WINDOWS.rend(); ++it) {
        const auto WINDOW = getOverviewWindowToShow(*it);
        if (!shouldShowOverviewWindow(WINDOW) || windowIsPinned(WINDOW) || !visited.emplace(WINDOW.get()).second)
            continue;

        const auto BOX = canvasDesktopWindowBox(WINDOW);
        if (!BOX.containsPoint(point))
            continue;

        if (renderedBox)
            *renderedBox = BOX;
        if (surfaceLocal)
            *surfaceLocal = (point - BOX.pos()) * (1.F / FACTOR);
        return WINDOW;
    }

    return {};
}

void CScrollOverview::zoomCanvasAt(const Vector2D& point, float requestedZoom, bool animate) {
    const auto MONITOR = pMonitor.lock();
    if (!MONITOR)
        return;

    const float OLDZOOM     = std::max(scale->value(), 0.01F);
    const float NEWZOOM     = std::clamp(requestedZoom, ScrollOverview::Config::getCanvasMinZoom(), ScrollOverview::Config::getCanvasMaxZoom());
    const float MONITORSCALE = std::max(MONITOR->m_scale, 0.01F);
    const auto  CENTERPX    = CBox{{}, MONITOR->m_size * MONITORSCALE}.middle();
    const auto  WORLDLOCAL  = ((point + viewOffset->value() * OLDZOOM * MONITORSCALE - CENTERPX) * (1.F / (OLDZOOM * MONITORSCALE))) +
        CBox{{}, MONITOR->m_size}.middle();
    const auto NEWOFFSET = WORLDLOCAL - CBox{{}, MONITOR->m_size}.middle() - (point - CENTERPX) * (1.F / (NEWZOOM * MONITORSCALE));

    if (animate) {
        *viewOffset = NEWOFFSET;
        *scale      = NEWZOOM;
    } else {
        viewOffset->setValueAndWarp(NEWOFFSET);
        *viewOffset = NEWOFFSET;
        scale->setValueAndWarp(NEWZOOM);
        *scale = NEWZOOM;
    }

    markBlurDirty();
    damage();
}

void CScrollOverview::ensureCanvasKeyboardFocus(PHLWINDOW window) {
    if (closing || activeScrollOverview().get() != this || !g_pSeatManager)
        return;

    window = getOverviewWindowToShow(window ? window : Desktop::focusState()->window());
    if (!shouldShowOverviewWindow(window))
        window = getOverviewWindowToShow(closeOnWindow.lock());
    if (!shouldShowOverviewWindow(window) || !window->wlSurface() || !window->wlSurface()->resource())
        return;

    const auto SURFACE = window->wlSurface()->resource();
    if (g_pSeatManager->m_state.keyboardFocus.lock() != SURFACE)
        g_pSeatManager->setKeyboardFocus(SURFACE);
}

bool CScrollOverview::followCanvasWindow(PHLWINDOW window, bool syncFocus, bool animate) {
    if (animate)
        syncAnimationConfig();
    window = getOverviewWindowToShow(window);
    if (auto* other = otherCanvasOf(window))
        return other->followCanvasWindow(window, syncFocus, animate);
    const auto MONITOR = pMonitor.lock();
    if (!MONITOR || !shouldShowOverviewWindow(window) || closing)
        return false;

    markCanvasCameraActive(MONITOR);
    // The window you go to is the one you see: in front of the others.
    if (syncFocus)
        (void)Config::Actions::alterZOrder("top", window);


    selectOverviewWindow(window, syncFocus);
    if (syncFocus && Desktop::focusState()->monitor() != MONITOR)
        Desktop::focusState()->rawMonitorFocus(MONITOR);

    const auto CAMERAOFFSET = canvasCameraOffsetFor(window, scale->goal(), true);
    if (animate)
        *viewOffset = CAMERAOFFSET;
    else {
        viewOffset->setValueAndWarp(CAMERAOFFSET);
        *viewOffset = CAMERAOFFSET;
    }

    if (Desktop::focusState()->window() == window)
        ensureCanvasKeyboardFocus(window);
    markBlurDirty();
    damage();
    return true;
}

bool CScrollOverview::manageCanvasWindow(PHLWINDOW window, bool placeNew) {

    window = getOverviewWindowToShow(window);
    auto TARGET = window ? window->layoutTarget() : nullptr;
    if (!shouldShowOverviewWindow(window) || !TARGET || windowIsPinned(window) || isScreensaverWindow(window))
        return false;

    if (window->m_workspace && workspaceIsSpecial(window->m_workspace)) return false;
    // Only this screen's windows, or those of another screen with a canvas. A
    // canvas that is still being built is not on the list yet, so the check in
    // shouldShowOverviewWindow cannot do this alone.
    if (window->m_monitor != pMonitor && !scrollOverviewForMonitor(window->m_monitor.lock())) return false;
    if (!g_canvasNativeLayout.contains(window->metadata().stableID())) {
        captureCanvasTiling(window->m_workspace);
        g_canvasNativeLayout.emplace(window->metadata().stableID(), saveCanvasWindow(window));
    }

    if (ScrollOverview::Config::getCanvasAutoFloat() && !TARGET->floating()) {
        const auto RESULT = setCanvasFloating(window, true);
        if (!RESULT)
            return false;
        TARGET = window->layoutTarget();
        if (!TARGET)
            return false;
    }

    if (!g_canvasManagedTargets.emplace(TARGET.get()).second)
        return true;

    if (const auto saved = g_canvasSpatialLayout.find(window->metadata().stableID()); saved != g_canvasSpatialLayout.end()) {
        TARGET->rememberFloatingSize(saved->second.size());
        TARGET->setPositionGlobal(saved->second);
        TARGET->warpPositionSize();
        return true;
    }
    if (placeNew && ScrollOverview::Config::getCanvasRememberLayout()) {
        if (const auto HOME = SpatialOverview::Memory::claim(window, Time::steadyNow() < g_canvasMemoryRestoreUntil)) {
            TARGET->rememberFloatingSize(HOME->size());
            TARGET->setPositionGlobal(*HOME);
            TARGET->warpPositionSize();
            TARGET->damageEntire();
            return true;
        }
    }
    if (!placeNew || !ScrollOverview::Config::getCanvasAutoPlace()) {
        TARGET->warpPositionSize();
        return true;
    }

    const auto MONITOR = pMonitor.lock();
    if (!MONITOR)
        return false;

    auto SIZE = TARGET->lastFloatingSize();
    if (SIZE.x <= 1.F || SIZE.y <= 1.F || SIZE.x > MONITOR->m_size.x * 0.9F || SIZE.y > MONITOR->m_size.y * 0.9F)
        SIZE = MONITOR->m_size * 0.42F;

    const auto CENTERPX    = CBox{{}, MONITOR->m_size * MONITOR->m_scale}.middle();
    const auto WORLDCENTER = overviewPointToGlobal(CENTERPX);
    const float GAP        = sc<float>(ScrollOverview::Config::getCanvasPlacementGap());
    const float STEPX      = SIZE.x + GAP;
    const float STEPY      = SIZE.y + GAP;
    CBox       PLACEMENT{WORLDCENTER - SIZE / 2.F, SIZE};

    const auto occupied = [&](const CBox& candidate) {
        for (const auto& existingRef : Desktop::windowState()->windows()) {
            const auto EXISTING = getOverviewWindowToShow(existingRef);
            if (!shouldShowOverviewWindow(EXISTING) || EXISTING == window || !EXISTING->layoutTarget() || isScreensaverWindow(EXISTING))
                continue;
            auto BOX = EXISTING->layoutTarget()->position();
            BOX.expand(GAP * 0.5F);
            if (BOX.overlaps(candidate))
                return true;
        }
        return false;
    };

    bool found = !occupied(PLACEMENT);
    for (int ring = 1; !found && ring <= 16; ++ring) {
        std::vector<Vector2D> OFFSETS{
            {sc<float>(ring), 0.F}, {-sc<float>(ring), 0.F}, {0.F, sc<float>(ring)}, {0.F, -sc<float>(ring)},
            {sc<float>(ring), sc<float>(ring)}, {-sc<float>(ring), sc<float>(ring)}, {sc<float>(ring), -sc<float>(ring)}, {-sc<float>(ring), -sc<float>(ring)},
        };
        for (const auto& offset : OFFSETS) {
            PLACEMENT = CBox{WORLDCENTER - SIZE / 2.F + Vector2D{offset.x * STEPX, offset.y * STEPY}, SIZE};
            if (!occupied(PLACEMENT)) {
                found = true;
                break;
            }
        }
    }

    PLACEMENT = snapCanvasWindowBox(PLACEMENT, MONITOR);
    TARGET->rememberFloatingSize(PLACEMENT.size());
    TARGET->setPositionGlobal(PLACEMENT);
    TARGET->warpPositionSize();
    TARGET->damageEntire();
    return true;
}

bool CScrollOverview::arrangeCanvasWindows() {
    checkpointCanvas();
    canvasPlacementFailure.clear();
    const auto MONITOR = pMonitor.lock();
    if (!MONITOR || closing) {
        canvasPlacementFailure = "continuous canvas mode is not active";
        return false;
    }

    struct SArrangeItem {
        PHLWINDOW                 window;
        SP<Layout::ITarget>       target;
        CBox                      originalBox;
        Vector2D                  arrangedSize;
        ECanvasWindowCategory     category = ECanvasWindowCategory::OTHER;
        std::set<std::string>     tokens;
        std::string               groupKey;
    };

    std::vector<SArrangeItem> items;
    std::unordered_set<const void*> visited;
    const std::vector<PHLWINDOW> windows{Desktop::windowState()->windows().begin(), Desktop::windowState()->windows().end()};
    items.reserve(windows.size());

    for (const auto& windowRef : windows) {
        auto WINDOW = getOverviewWindowToShow(windowRef);
        if (!shouldShowOverviewWindow(WINDOW) || windowIsPinned(WINDOW) || isScreensaverWindow(WINDOW) || !visited.emplace(WINDOW.get()).second)
            continue;

        manageCanvasWindow(WINDOW, false);
        const auto TARGET = WINDOW->layoutTarget();
        if (!TARGET)
            continue;

        auto BOX = WINDOW->geometricBox(Desktop::View::IGeometric::GEOMETRIC_CURRENT);
        if (BOX.width <= 1.F || BOX.height <= 1.F)
            BOX = CBox{BOX.pos(), TARGET->lastFloatingSize()};
        if (BOX.width <= 1.F || BOX.height <= 1.F)
            continue;

        items.emplace_back(SArrangeItem{
            .window       = WINDOW,
            .target       = TARGET,
            .originalBox  = BOX,
            .arrangedSize = BOX.size(),
            .category     = canvasWindowCategory(WINDOW),
            .tokens       = canvasContextTokens(WINDOW),
        });
    }

    if (items.empty()) {
        canvasPlacementFailure = "there are no canvas windows to arrange";
        return false;
    }

    if (ScrollOverview::Config::getCanvasArrangeContextGrouping()) {
        std::map<std::string, std::vector<size_t>> tokenWindows;
        for (size_t i = 0; i < items.size(); ++i) {
            for (const auto& token : items[i].tokens)
                tokenWindows[token].emplace_back(i);
        }

        for (size_t i = 0; i < items.size(); ++i) {
            std::string bestToken;
            int         bestScore = -1;
            for (const auto& token : items[i].tokens) {
                const auto IT = tokenWindows.find(token);
                if (IT == tokenWindows.end() || IT->second.size() < 2)
                    continue;

                std::set<ECanvasWindowCategory> categories;
                for (const auto index : IT->second)
                    categories.emplace(items[index].category);
                if (categories.size() < 2)
                    continue;

                // Longer shared words tend to be project/product names; a
                // small rarity bonus prevents generic title fragments from
                // swallowing a more precise local context.
                const int SCORE = sc<int>(token.size() * 100) - sc<int>(IT->second.size());
                if (SCORE > bestScore) {
                    bestScore = SCORE;
                    bestToken = token;
                }
            }

            if (!bestToken.empty())
                items[i].groupKey = "00-context-" + bestToken;
        }
    }

    for (auto& item : items) {
        if (item.groupKey.empty())
            item.groupKey = canvasCategoryKey(item.category);
    }

    const float GRID            = sc<float>(ScrollOverview::Config::getCanvasGridSize());
    const float SIMILARITY      = ScrollOverview::Config::getCanvasArrangeSizeSimilarity();
    const float RESIZELIMIT     = ScrollOverview::Config::getCanvasArrangeResizeLimit();
    const auto relativeChange = [](const Vector2D& from, const Vector2D& to) {
        return std::max(std::abs(to.x - from.x) / std::max(1.0, from.x), std::abs(to.y - from.y) / std::max(1.0, from.y));
    };
    const auto snappedSize = [&](const Vector2D& size) {
        return Vector2D{
            std::max(sc<double>(GRID * 2.F), std::round(size.x / GRID) * GRID),
            std::max(sc<double>(GRID * 2.F), std::round(size.y / GRID) * GRID),
        };
    };

    // Every window first receives the nearest grid-sized geometry when that is
    // within the resize safety limit. Similar windows in the same semantic
    // group are then normalized to one shared size only when every member can
    // reach it without exceeding that same limit.
    for (auto& item : items) {
        const auto CANDIDATE = snappedSize(item.originalBox.size());
        if (relativeChange(item.originalBox.size(), CANDIDATE) <= RESIZELIMIT)
            item.arrangedSize = CANDIDATE;
    }

    std::map<std::string, std::vector<size_t>> groupedIndices;
    for (size_t i = 0; i < items.size(); ++i)
        groupedIndices[items[i].groupKey].emplace_back(i);

    for (const auto& [key, indices] : groupedIndices) {
        std::unordered_set<size_t> matched;
        for (const auto seed : indices) {
            if (matched.contains(seed))
                continue;

            std::vector<size_t> cluster{seed};
            matched.emplace(seed);
            const auto SEEDSIZE = items[seed].originalBox.size();
            for (const auto candidate : indices) {
                if (matched.contains(candidate))
                    continue;
                const auto SIZE = items[candidate].originalBox.size();
                const float DW  = std::abs(SIZE.x - SEEDSIZE.x) / std::max({1.0, SIZE.x, SEEDSIZE.x});
                const float DH  = std::abs(SIZE.y - SEEDSIZE.y) / std::max({1.0, SIZE.y, SEEDSIZE.y});
                if (DW <= SIMILARITY && DH <= SIMILARITY) {
                    cluster.emplace_back(candidate);
                    matched.emplace(candidate);
                }
            }

            if (cluster.size() < 2)
                continue;

            Vector2D average;
            for (const auto index : cluster)
                average += items[index].originalBox.size();
            average /= sc<float>(cluster.size());
            const auto COMMONSIZE = snappedSize(average);
            if (!std::all_of(cluster.begin(), cluster.end(), [&](size_t index) {
                    return relativeChange(items[index].originalBox.size(), COMMONSIZE) <= RESIZELIMIT;
                }))
                continue;

            for (const auto index : cluster)
                items[index].arrangedSize = COMMONSIZE;
        }
    }

    struct SGroupLayout {
        std::string           key;
        std::vector<size_t>   items;
        std::vector<Vector2D> localPositions;
        Vector2D              size;
        Vector2D              packedPosition;
    };

    std::vector<SGroupLayout> groups;
    groups.reserve(groupedIndices.size());
    const float WINDOWGAP = GRID;
    for (const auto& [key, indices] : groupedIndices) {
        SGroupLayout group{.key = key, .items = indices};
        const size_t COUNT = indices.size();
        double averageAspect = 0.0;
        for (const auto index : indices)
            averageAspect += items[index].arrangedSize.x / std::max(1.0, items[index].arrangedSize.y);
        averageAspect /= std::max<size_t>(1, COUNT);

        size_t columns = COUNT <= 1 ? 1 : sc<size_t>(std::ceil(std::sqrt(sc<double>(COUNT))));
        if (COUNT <= 3 && averageAspect >= 1.35)
            columns = 1; // compact landscape sets read better as a column
        const size_t rows = (COUNT + columns - 1) / columns;

        std::vector<float> columnWidths(columns, 0.F);
        std::vector<float> rowHeights(rows, 0.F);
        for (size_t i = 0; i < COUNT; ++i) {
            const auto SIZE = items[indices[i]].arrangedSize;
            columnWidths[i % columns] = std::max(columnWidths[i % columns], sc<float>(SIZE.x));
            rowHeights[i / columns]   = std::max(rowHeights[i / columns], sc<float>(SIZE.y));
        }

        std::vector<float> columnX(columns, 0.F);
        std::vector<float> rowY(rows, 0.F);
        for (size_t i = 1; i < columns; ++i)
            columnX[i] = columnX[i - 1] + columnWidths[i - 1] + WINDOWGAP;
        for (size_t i = 1; i < rows; ++i)
            rowY[i] = rowY[i - 1] + rowHeights[i - 1] + WINDOWGAP;

        group.localPositions.reserve(COUNT);
        for (size_t i = 0; i < COUNT; ++i)
            group.localPositions.emplace_back(columnX[i % columns], rowY[i / columns]);
        group.size = Vector2D{
            columnX.back() + columnWidths.back(),
            rowY.back() + rowHeights.back(),
        };
        groups.emplace_back(std::move(group));
    }

    const float GROUPGAP    = GRID * 2.F;
    float       maxRowWidth = MONITOR->m_size.x * 1.9F;
    for (const auto& group : groups)
        maxRowWidth = std::max(maxRowWidth, sc<float>(group.size.x));

    float cursorX = 0.F;
    float cursorY = 0.F;
    float rowHeight = 0.F;
    float packedWidth = 0.F;
    for (auto& group : groups) {
        if (cursorX > 0.F && cursorX + group.size.x > maxRowWidth) {
            cursorX = 0.F;
            cursorY += rowHeight + GROUPGAP;
            rowHeight = 0.F;
        }
        group.packedPosition = Vector2D{cursorX, cursorY};
        cursorX += group.size.x + GROUPGAP;
        rowHeight = std::max(rowHeight, sc<float>(group.size.y));
        packedWidth = std::max(packedWidth, cursorX - GROUPGAP);
    }
    const float packedHeight = cursorY + rowHeight;

    const auto CAMERA_CENTER = MONITOR->m_position + viewOffset->value() + MONITOR->m_size * 0.5F;
    Vector2D   worldOrigin   = CAMERA_CENTER - Vector2D{packedWidth, packedHeight} * 0.5F;
    worldOrigin.x            = std::round(worldOrigin.x / GRID) * GRID;
    worldOrigin.y            = std::round(worldOrigin.y / GRID) * GRID;

    for (const auto& group : groups) {
        for (size_t i = 0; i < group.items.size(); ++i) {
            auto& item = items[group.items[i]];
            const CBox BOX{worldOrigin + group.packedPosition + group.localPositions[i], item.arrangedSize};
            item.target->rememberFloatingSize(BOX.size());
            item.target->setPositionGlobal(BOX);
            item.target->warpPositionSize();
            item.target->damageEntire();
        }
    }

    redrawAll();
    markBlurDirty();
    for (const auto& overview : scrollOverviews()) {
        if (overview)
            overview->damage();
    }
    ensureCanvasKeyboardFocus();
    noteCanvasLayoutChanged();
    return true;
}

// Loose, slightly random layout of every window from every workspace: each
// window gets its own cell of a grid sized to the largest window, then drifts
// randomly inside that cell, so nothing overlaps but nothing lines up either.
bool CScrollOverview::scatterCanvasWindows() {
    checkpointCanvas();
    canvasPlacementFailure.clear();
    const auto MONITOR = pMonitor.lock();
    if (!MONITOR || closing) {
        canvasPlacementFailure = "continuous canvas mode is not active";
        return false;
    }

    struct SScatterItem {
        SP<Layout::ITarget> target;
        Vector2D            size;
    };

    std::vector<SScatterItem>       items;
    std::unordered_set<const void*> visited;
    const std::vector<PHLWINDOW>    windows{Desktop::windowState()->windows().begin(), Desktop::windowState()->windows().end()};
    for (const auto& windowRef : windows) {
        auto WINDOW = getOverviewWindowToShow(windowRef);
        if (!shouldShowOverviewWindow(WINDOW) || windowIsPinned(WINDOW) || isScreensaverWindow(WINDOW) || !visited.emplace(WINDOW.get()).second)
            continue;
        if (workspaceIsSpecial(WINDOW->m_workspace))
            continue;

        manageCanvasWindow(WINDOW, false);
        const auto TARGET = WINDOW->layoutTarget();
        if (!TARGET)
            continue;

        auto BOX = WINDOW->geometricBox(Desktop::View::IGeometric::GEOMETRIC_CURRENT);
        if (BOX.width <= 1.F || BOX.height <= 1.F)
            BOX = CBox{BOX.pos(), TARGET->lastFloatingSize()};
        if (BOX.width <= 1.F || BOX.height <= 1.F)
            continue;
        items.emplace_back(SScatterItem{.target = TARGET, .size = BOX.size()});
    }

    if (items.empty()) {
        canvasPlacementFailure = "there are no canvas windows to scatter";
        return false;
    }

    static std::mt19937 rng{std::random_device{}()};
    std::shuffle(items.begin(), items.end(), rng);

    Vector2D largest;
    for (const auto& item : items)
        largest = Vector2D{std::max(largest.x, item.size.x), std::max(largest.y, item.size.y)};

    const float  GAP     = sc<float>(ScrollOverview::Config::getCanvasPlacementGap());
    const size_t COUNT   = items.size();
    // A little wider than tall, like the screen it is viewed on.
    const size_t COLUMNS = std::max<size_t>(1, sc<size_t>(std::ceil(std::sqrt(sc<double>(COUNT) * 1.3))));
    const size_t ROWS    = (COUNT + COLUMNS - 1) / COLUMNS;
    // Cells leave room for the drift: about a third of a window of slack.
    const Vector2D CELL{largest.x * 1.32 + GAP, largest.y * 1.38 + GAP};

    const auto CAMERA_CENTER = MONITOR->m_position + viewOffset->value() + MONITOR->m_size * 0.5F;
    const auto ORIGIN        = CAMERA_CENTER - Vector2D{CELL.x * COLUMNS, CELL.y * ROWS} * 0.5;

    std::uniform_real_distribution<double> unit(0.0, 1.0);
    for (size_t i = 0; i < COUNT; ++i) {
        auto&      item  = items[i];
        const auto COL   = i % COLUMNS;
        const auto ROW   = i / COLUMNS;
        // The last row is centred rather than hanging off the left.
        const auto INROW = ROW + 1 == ROWS ? COUNT - ROW * COLUMNS : COLUMNS;
        const double ROWSHIFT = (COLUMNS - INROW) * CELL.x * 0.5;
        const Vector2D SLACK{std::max(0.0, CELL.x - GAP - item.size.x), std::max(0.0, CELL.y - GAP - item.size.y)};
        const Vector2D POS = ORIGIN + Vector2D{COL * CELL.x + ROWSHIFT, ROW * CELL.y} + Vector2D{GAP * 0.5, GAP * 0.5} +
            Vector2D{SLACK.x * unit(rng), SLACK.y * unit(rng)};
        const CBox BOX{Vector2D{std::round(POS.x), std::round(POS.y)}, item.size};
        item.target->rememberFloatingSize(BOX.size());
        item.target->setPositionGlobal(BOX);
        item.target->warpPositionSize();
        item.target->damageEntire();
    }

    redrawAll();
    markBlurDirty();
    for (const auto& overview : scrollOverviews()) {
        if (overview)
            overview->damage();
    }
    ensureCanvasKeyboardFocus();
    noteCanvasLayoutChanged();
    return true;
}

// A window that something else moved onto this screen (a keybind, a script)
// is still tiled under the canvas, where nobody sees it. Take it in.
void CScrollOverview::adoptStrayWindows() {
    const auto MONITOR = pMonitor.lock();
    if (closing || g_canvasRestoring || g_canvasHandedDrag || !MONITOR || g_layoutManager->dragController()->target())
        return;
    const std::vector<PHLWINDOW> WINDOWS{Desktop::windowState()->windows().begin(), Desktop::windowState()->windows().end()};
    for (const auto& window : WINDOWS) {
        if (!shouldShowOverviewWindow(window) || !window->layoutTarget() || window->m_workspace != MONITOR->m_activeWorkspace || Fullscreen::controller()->isFullscreen(window) ||
            g_canvasNativeLayout.contains(getOverviewWindowToShow(window)->metadata().stableID()))
            continue;
        manageCanvasWindow(window, true);
    }
}

void CScrollOverview::seedCanvasWindows() {

    const std::vector<PHLWINDOW> WINDOWS{Desktop::windowState()->windows().begin(), Desktop::windowState()->windows().end()};
    g_canvasBuildingFor = pMonitor.lock().get();
    for (const auto& window : WINDOWS)
        manageCanvasWindow(window, true);
    g_canvasBuildingFor = nullptr;
}

void CScrollOverview::forwardCanvasPointerMotion(uint32_t timeMs) {
    if (!ScrollOverview::Config::getCanvasDirectInput() || spacePanHeld || scrollingPanPointerDown || dragActiveWindow || resizeActiveWindow)
        return;

    CBox       BOX;
    Vector2D   WINDOWLOCAL;
    Vector2D   SURFACELOCAL;
    const auto PREVIOUSWINDOW  = canvasForwardedPointerWindow.lock();
    auto       WINDOW          = PREVIOUSWINDOW;
    auto       SURFACE         = canvasForwardedPointerSurface.lock();
    if (canvasForwardedPointerButtons.empty())
        WINDOW = canvasDesktopWindowAtPoint(lastMousePosLocal, &BOX, &WINDOWLOCAL);
    else if (WINDOW) {
        BOX = canvasDesktopWindowBox(WINDOW);
        const auto MONITOR = pMonitor.lock();
        const float FACTOR = MONITOR ? std::max(0.01F, (canvasScreenFixedWindow(WINDOW) ? 1.F : scale->value()) * MONITOR->m_scale) : 1.F;
        WINDOWLOCAL        = (lastMousePosLocal - BOX.pos()) * (1.F / FACTOR);
    }

    // The X server has to agree about where this window is on the monitor
    // the pointer is using it on.
    if (WINDOW && WINDOW->backend().isX11())
        canvasClaimX11Window(WINDOW);

    if (WINDOW && WINDOW->wlSurface() && WINDOW->wlSurface()->resource()) {
        const auto WORLDPOINT = WINDOW->geometricBox(Desktop::View::IGeometric::GEOMETRIC_CURRENT).pos() + WINDOWLOCAL;
        // windowSurfaceAt is Wayland-only and aborts for XWayland windows.
        // X11 clients expose one surface; convert the canvas-local position to
        // its native coordinates, including Hyprland's force-zero scaling.
        if (WINDOW->backend().isX11()) {
            SURFACE      = WINDOW->wlSurface()->resource();
            SURFACELOCAL = WINDOW->backend().surfaceLocalToBuffer(WINDOWLOCAL);
        } else if (canvasForwardedPointerButtons.empty())
            SURFACE = Desktop::viewState()->hitTest().windowSurfaceAt(WORLDPOINT, WINDOW, SURFACELOCAL);
        else if (SURFACE)
            SURFACELOCAL = Desktop::viewState()->hitTest().surfaceLocalAt(WORLDPOINT, WINDOW, SURFACE);

        // Keep a top-level fallback for clients with an unusual or temporarily
        // empty input region, but prefer the exact popup/subsurface returned by
        // Hyprland's normal window hit tester. Chromium's web content commonly
        // lives on one of those child surfaces rather than on the xdg_toplevel.
        if (!SURFACE) {
            SURFACE      = WINDOW->wlSurface()->resource();
            SURFACELOCAL = Desktop::viewState()->hitTest().surfaceLocalAt(WORLDPOINT, WINDOW, SURFACE);
        }
    }

    if (hoverFocusSettling) {
        if (!hoverFocusSettleSeen) {
            hoverFocusSettleSeen   = true;
            hoverFocusSettleWindow = WINDOW;
        } else if (WINDOW != hoverFocusSettleWindow.lock())
            hoverFocusSettling = false;
    }

    if (!WINDOW || !SURFACE) {
        if (canvasForwardedPointerButtons.empty()) {
            canvasForwardedPointerWindow.reset();
            canvasForwardedPointerSurface.reset();
            g_pSeatManager->setPointerFocus(nullptr, {});
        }
        return;
    }

    canvasForwardedPointerWindow  = WINDOW;
    canvasForwardedPointerSurface = SURFACE;
    g_pSeatManager->setPointerFocus(SURFACE, SURFACELOCAL);
    g_pSeatManager->sendPointerMotion(timeMs ? timeMs : Time::millis(Time::steadyNow()), SURFACELOCAL);
    g_pSeatManager->sendPointerFrame();

    if (ScrollOverview::Config::getCanvasHoverFocus() && !(SpatialOverview::Navigator::isOpen()) && !hoverFocusSettling &&
        canvasForwardedPointerButtons.empty() && WINDOW != PREVIOUSWINDOW) {
        selectOverviewWindow(WINDOW, true);
    }
}

bool CScrollOverview::forwardCanvasPointerButton(const IPointer::SButtonEvent& event) {
    if (!ScrollOverview::Config::getCanvasDirectInput())
        return false;

    if (event.state == WL_POINTER_BUTTON_STATE_PRESSED)
        forwardCanvasPointerMotion(event.timeMs);

    const auto WINDOW = canvasForwardedPointerWindow.lock();
    if (!WINDOW || !WINDOW->wlSurface() || !WINDOW->wlSurface()->resource())
        return false;

    if (event.state == WL_POINTER_BUTTON_STATE_PRESSED) {
        canvasForwardedPointerButtons.emplace(event.button);
        selectOverviewWindow(WINDOW, true);
        ensureCanvasKeyboardFocus(WINDOW);
    } else
        canvasForwardedPointerButtons.erase(event.button);

    g_pSeatManager->sendPointerButton(event.timeMs, event.button, event.state);
    g_pSeatManager->sendPointerFrame();
    return true;
}

bool CScrollOverview::forwardCanvasPointerAxis(const IPointer::SAxisEvent& event) {
    if (!ScrollOverview::Config::getCanvasDirectInput())
        return false;

    forwardCanvasPointerMotion(event.timeMs);
    if (!canvasForwardedPointerWindow || !canvasForwardedPointerSurface)
        return false;

    // Libinput already reports the wheel in v120 units (120 = one notch).
    // Passing that number through as a discrete step, then multiplying it by
    // 120 again for the v120 axis, makes every notch scroll about 120 lines.
    const bool wheel = event.source == WL_POINTER_AXIS_SOURCE_WHEEL || event.source == WL_POINTER_AXIS_SOURCE_WHEEL_TILT;
    if (!wheel) {
        g_pSeatManager->sendPointerAxis(event.timeMs, event.axis, event.delta, event.deltaDiscrete, 0, event.source, event.relativeDirection);
        g_pSeatManager->sendPointerFrame();
        return true;
    }

    const double factor   = std::max(0.0, sc<double>(ScrollOverview::Config::getMouseScrollFactor()));
    const double scaledV120 = sc<double>(event.deltaDiscrete) * factor;
    const int32_t value120  = sc<int32_t>(scaledV120 >= 0.0 ? scaledV120 + 0.5 : scaledV120 - 0.5);
    const bool    directionChanged =
        value120 != 0 && canvasWheelValue120Accum != 0 && ((value120 > 0) != (canvasWheelValue120Accum > 0));
    if (event.axis != canvasWheelAccumAxis || directionChanged || event.timeMs - canvasWheelAccumTimeMs > 500)
        canvasWheelValue120Accum = 0;

    canvasWheelAccumAxis   = event.axis;
    canvasWheelAccumTimeMs = event.timeMs;
    canvasWheelValue120Accum += value120;

    const int32_t discreteSteps = canvasWheelValue120Accum / 120;
    canvasWheelValue120Accum -= discreteSteps * 120;

    g_pSeatManager->sendPointerAxis(event.timeMs, event.axis, event.delta * factor, discreteSteps, value120, event.source, event.relativeDirection);
    g_pSeatManager->sendPointerFrame();
    return true;
}

CBox CScrollOverview::snapCanvasWindowBox(const CBox& box, PHLMONITOR monitor) const {
    if (!ScrollOverview::Config::getCanvasSnapEnabled() || !monitor)
        return box;

    const float SNAP = sc<float>(ScrollOverview::Config::getCanvasSnapSize());
    auto        result = box;
    // The infinite canvas has one world lattice. Anchoring at an output's
    // origin would shift the snap points whenever monitor positions are not an
    // exact multiple of the grid interval.
    result.x = std::round(result.x / SNAP) * SNAP;
    result.y = std::round(result.y / SNAP) * SNAP;
    return result;
}

bool CScrollOverview::placeWindowOnCanvasCell(int x, int y) {
    checkpointCanvas();
    canvasPlacementFailure.clear();
    auto WINDOW = getOverviewWindowToShow(closeOnWindow.lock());
    if (!shouldShowOverviewWindow(WINDOW))
        WINDOW = getOverviewWindowToShow(Desktop::focusState()->window());
    if (!shouldShowOverviewWindow(WINDOW)) {
        for (const auto& candidate : Desktop::windowState()->windows()) {
            WINDOW = getOverviewWindowToShow(candidate);
            if (WINDOW && WINDOW->layoutTarget())
                break;
        }
    }

    const auto MONITOR = pMonitor.lock();
    const auto TARGET  = WINDOW ? WINDOW->layoutTarget() : nullptr;
    if (!WINDOW || !TARGET || !MONITOR || !valid(WINDOW->m_workspace)) {
        canvasPlacementFailure = "selected window is no longer attached to a live workspace";
        return false;
    }

    const bool WASTILED = !TARGET->floating();
    if (WASTILED) {
        const auto FLOAT = setCanvasFloating(WINDOW, true);
        if (!FLOAT || !valid(WINDOW->m_workspace)) {
            canvasPlacementFailure = !FLOAT ? FLOAT.error().message : "window lost its workspace while becoming floating";
            return false;
        }
    }

    if (!valid(WINDOW->m_workspace)) {
        canvasPlacementFailure = "source workspace expired before the canvas placement";
        return false;
    }

    auto SIZE = TARGET->lastFloatingSize();
    if (WASTILED || SIZE.x <= 1.F || SIZE.y <= 1.F || SIZE.x > MONITOR->m_size.x * 0.9F || SIZE.y > MONITOR->m_size.y * 0.9F)
        SIZE = MONITOR->m_size * 0.55F;

    const float GRID = sc<float>(ScrollOverview::Config::getCanvasGridSize());
    auto BOX = snapCanvasWindowBox(CBox{MONITOR->m_position + Vector2D{sc<float>(x) * GRID, sc<float>(y) * GRID}, SIZE}, MONITOR);
    TARGET->rememberFloatingSize(BOX.size());
    TARGET->setPositionGlobal(BOX);
    TARGET->warpPositionSize();

    redrawAll();
    closeOnWindow = WINDOW;
    damage();
    return true;
}

bool CScrollOverview::setCanvasViewport(int x, int y) {
    canvasPlacementFailure.clear();
    if (!pMonitor) {
        canvasPlacementFailure = "continuous grid canvas is not active";
        return false;
    }

    viewOffset->setValueAndWarp(Vector2D{sc<float>(x), sc<float>(y)});
    *viewOffset = Vector2D{sc<float>(x), sc<float>(y)};
    markBlurDirty();
    damage();
    return true;
}

const std::string& CScrollOverview::canvasPlacementError() const {
    return canvasPlacementFailure;
}

static void syncWorkspaceGeometry(const PHLWORKSPACE& workspace) {
    if (!workspace || !workspace->space())
        return;

    for (const auto& targetRef : workspace->space()->targets()) {
        const auto TARGET = targetRef.lock();
        if (TARGET)
            TARGET->warpPositionSize();
    }
}

bool CScrollOverview::selectOverviewWindow(PHLWINDOW window, bool syncFocus) {
    if (!window)
        return false;

    closeOnWindow = window;
    viewWorkspaceOf(window);
    rememberSelection(window);
    if (syncFocus) {
        if (const auto MONITOR = pMonitor.lock(); MONITOR && Desktop::focusState()->monitor() != MONITOR)
            Desktop::focusState()->rawMonitorFocus(MONITOR);
        syncFocusedSelection();
    }
    damage();
    return true;
}

bool CScrollOverview::selectWindowAtOverviewCursor(bool syncFocus) {
    lastMousePosLocal = getOverviewMousePosLocal(pMonitor.lock());

    PHLWINDOW window       = windowAtOverviewCursor();

    return selectOverviewWindow(window, syncFocus);
}

bool CScrollOverview::windowDispatcherAction(const std::string& action) {
    lastMousePosLocal = getOverviewMousePosLocal(pMonitor.lock());

    PHLWINDOW WINDOW       = windowAtOverviewCursor();

    if (!WINDOW)
        return false;

    if (action == "select")
        return selectOverviewWindow(WINDOW, true);

    if (action == "close") {
        WINDOW->sendClose();
        damage();
        return true;
    }

    return false;
}

Vector2D CScrollOverview::overviewPointToGlobal(const Vector2D& pointLocal) const {
    const auto MONITOR = pMonitor.lock();
    if (!MONITOR)
        return pointLocal;

    const auto  SAFE_SCALE       = std::max(scale->value(), 0.01F);
    const auto  SAFE_MON_SCALE   = std::max(MONITOR->m_scale, 0.01F);
    const auto  VIEWPORT_CENTER  = CBox{{}, MONITOR->m_size * MONITOR->m_scale}.middle();
    const auto  VIEWPORT_CENTER_LOGICAL = CBox{{}, MONITOR->m_size}.middle();

    return ((pointLocal + viewOffset->value() * scale->value() * SAFE_MON_SCALE - VIEWPORT_CENTER) * (1.F / (SAFE_SCALE * SAFE_MON_SCALE))) +
        VIEWPORT_CENTER_LOGICAL + MONITOR->m_position;
}

CBox CScrollOverview::draggedWindowBox() const {
    const auto WINDOW  = getOverviewWindowToShow(dragActiveWindow.lock());
    const auto MONITOR = pMonitor.lock();
    if (!WINDOW || !MONITOR)
        return {};

    auto       box               = getOverviewDragWindowBox(WINDOW, MONITOR, scale->value(), viewOffset->value());
    box.x = lastMousePosLocal.x - dragGrabOffsetLocal.x;
    box.y = lastMousePosLocal.y - dragGrabOffsetLocal.y;

    return box;
}

CBox CScrollOverview::draggedWindowBoxFor(PHLWINDOW window, const Vector2D& pointLocal, const Vector2D& grabRatio) const {
    window             = getOverviewWindowToShow(window);
    const auto MONITOR = pMonitor.lock();
    if (!window || !MONITOR)
        return {};

    auto       box             = getOverviewDragWindowBox(window, MONITOR, scale->value(), viewOffset->value());
    box.x = pointLocal.x - box.width * std::clamp(grabRatio.x, 0.0, 1.0);
    box.y = pointLocal.y - box.height * std::clamp(grabRatio.y, 0.0, 1.0);
    return box;
}

// With a camera per screen, a dragged window takes the zoom of the screen the
// pointer is on, so it is drawn at the size it will have once dropped there.
float CScrollOverview::dragPreviewScale() const {
    const auto  OVERVIEW = scrollOverviewAt(g_pInputManager->getMouseCoordsInternal());
    const auto* TARGET   = OVERVIEW ? dynamic_cast<const CScrollOverview*>(OVERVIEW.get()) : nullptr;
    const auto* SOURCE   = TARGET ? TARGET : this;
    return std::max(SOURCE->scale->value(), 0.01F);
}

CBox CScrollOverview::draggedWindowGlobalBox() const {
    const auto WINDOW  = getOverviewWindowToShow(dragActiveWindow.lock());
    const auto MONITOR = pMonitor.lock();
    if (!WINDOW || !MONITOR)
        return {};

    const auto SOURCEBOX =
        getOverviewDragWindowBox(WINDOW, MONITOR, scale->value(), viewOffset->value(), false);
    const auto GLOBALSIZE = SOURCEBOX.size() * (dragPreviewScale() / (std::max(scale->value(), 0.01F) * std::max(MONITOR->m_scale, 0.01F)));
    const auto CURSOR     = g_pInputManager->getMouseCoordsInternal();

    return {
        CURSOR.x - GLOBALSIZE.x * std::clamp(dragGrabRatio.x, 0.0, 1.0),
        CURSOR.y - GLOBALSIZE.y * std::clamp(dragGrabRatio.y, 0.0, 1.0),
        GLOBALSIZE.x,
        GLOBALSIZE.y,
    };
}

CBox CScrollOverview::resizedWindowBox() const {
    const auto WINDOW  = getOverviewWindowToShow(resizeActiveWindow.lock());
    const auto MONITOR = pMonitor.lock();
    if (!WINDOW || !MONITOR || !WINDOW->isFloating())
        return {};

    const float SCALEFACTOR = std::max(scale->value(), 0.01F) * std::max(MONITOR->m_scale, 0.01F);
    const auto  TARGET      = WINDOW->layoutTarget();
    const auto  DELTA       = lastMousePosLocal - resizeStartMouseLocal;

    Vector2D    minSizePx   = Vector2D{1.F, 1.F};
    if (TARGET) {
        if (const auto MINSIZE = TARGET->minSize(); MINSIZE.has_value())
            minSizePx = Vector2D{std::max(1.F, sc<float>(MINSIZE->x * SCALEFACTOR)), std::max(1.F, sc<float>(MINSIZE->y * SCALEFACTOR))};
    }

    std::optional<Vector2D> maxSizePx;
    if (TARGET) {
        if (const auto MAXSIZE = TARGET->maxSize(); MAXSIZE.has_value() && MAXSIZE->x > 0.F && MAXSIZE->y > 0.F)
            maxSizePx = Vector2D{std::max(minSizePx.x, sc<double>(MAXSIZE->x * SCALEFACTOR)), std::max(minSizePx.y, sc<double>(MAXSIZE->y * SCALEFACTOR))};
    }

    auto box = resizedOverviewBoxFromCorner(resizeOriginalBox, DELTA, resizeCorner, minSizePx, maxSizePx);

    const auto WORKSPACEBOX = getOverviewWorkspaceBox(MONITOR, scale->value(), viewOffset->value());
    const auto BORDERMARGIN = WINDOW->presentation().borderSize() * MONITOR->m_scale * scale->value();

    if (ScrollOverview::Config::getCanvasAllowWindowOverflow())
        return box;

    return clampResizedOverviewBoxToWorkspace(box, WORKSPACEBOX, resizeCorner, BORDERMARGIN);
}

// Apps that draw their own title bar (Chromium, GTK header bars) ask the
// compositor to move or resize them when dragged there. Hyprland's drag works
// in real coordinates and ends on a button release it never sees here (the
// canvas forwards the pointer itself), which left a stuck grab. The canvas's
// own drag takes over instead, with the button the app was pressed with.
bool CScrollOverview::beginClientWindowGesture(PHLWINDOW window, std::optional<Layout::eRectCorner> resizeEdge) {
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
bool CScrollOverview::takeOverNativeDrag() {
    const auto& DRAG    = g_layoutManager->dragController();
    const auto  MONITOR = pMonitor.lock();
    auto        target  = DRAG->target();
    const auto  WINDOW  = target ? target->window() : nullptr;
    if (closing || !MONITOR || !MONITOR->m_activeWorkspace || DRAG->mode() != MBIND_MOVE || dragActiveWindow || resizeActiveWindow || !validMapped(WINDOW) ||
        windowIsPinned(WINDOW) || isScreensaverWindow(WINDOW) || WINDOW->grouping().group() || g_canvasNativeLayout.contains(WINDOW->metadata().stableID()))
        return false;

    const bool     HANDED = g_canvasHandedDrag && g_canvasHandedDrag->window.lock() == WINDOW;
    const bool     TILE   = HANDED ? g_canvasHandedDrag->tile : DRAG->draggingTiled();
    const uint32_t BUTTON = HANDED ? g_canvasHandedDrag->button : (ScrollOverview::Config::getLeftHanded() ? BTN_RIGHT : BTN_LEFT);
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
    const auto SIZE   = BOX.size();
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
bool CScrollOverview::handOffWindowDrag() {
    const auto WINDOW  = dragActiveWindow.lock();
    const auto MOUSE   = g_pInputManager->getMouseCoordsInternal();
    const auto MONITOR = State::monitorState()->query().vec(MOUSE).run();
    if (!validMapped(WINDOW) || !MONITOR || !MONITOR->m_activeWorkspace || scrollOverviewForMonitor(MONITOR) || canvasSteppedAside(MONITOR) ||
        !MONITOR->logicalBox().containsPoint(MOUSE))
        return false;

    const auto     ID     = WINDOW->metadata().stableID();
    const auto     SAVED  = g_canvasNativeLayout.find(ID);
    const bool     TILE   = SAVED == g_canvasNativeLayout.end() || !SAVED->second.floating;
    const auto     RATIO  = dragGrabRatio;
    const uint32_t BUTTON = clientGestureButton ? clientGestureButton : (ScrollOverview::Config::getLeftHanded() ? BTN_RIGHT : BTN_LEFT);

    clearDragPending();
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

void CScrollOverview::noteWindowMovedHere(const PHLWINDOW& window) {
    if (window)
        manageCanvasWindow(window, true);
    noteCanvasLayoutChanged();
    rebuildPending = true;
    damage();
}

// "rehome <address> <workspace>": the window belongs on that workspace from now
// on, also once the canvas closes. A plain move leaves the canvas thinking it
// belongs where it was. For scripts that put windows back after a login.
bool canvasRehomeWindow(const std::string& args) {
    std::istringstream stream{args};
    std::string        address;
    int                id = 0;
    if (!(stream >> address >> id) || id <= 0 || g_canvasRestoring || g_pointerGrabOverview || g_canvasHandedDrag || g_layoutManager->dragController()->target())
        return false;
    const auto& WINDOWS = Desktop::windowState()->windows();
    const auto  IT      = std::ranges::find_if(WINDOWS, [&address](const auto& w) { return w && std::format("0x{:x}", rc<uintptr_t>(w.get())) == address; });
    const auto  WINDOW  = IT == WINDOWS.end() ? nullptr : *IT;
    const auto  WS      = State::workspaceState()->query().numbered(Workspace::SWorkspaceNumberedID{sc<uint32_t>(id)}).run();
    const auto  MONITOR = valid(WS) ? WS->m_monitor.lock() : nullptr;
    if (!validMapped(WINDOW) || !WINDOW->layoutTarget() || !MONITOR || windowIsPinned(WINDOW) || WINDOW->grouping().group() || Fullscreen::controller()->isFullscreen(WINDOW))
        return false;

    const auto ID    = WINDOW->metadata().stableID();
    const auto SAVED = g_canvasNativeLayout.find(ID);
    const bool HOME  = SAVED != g_canvasNativeLayout.end() ? SAVED->second.workspace.lock() == WS : WINDOW->m_workspace == WS;
    if (HOME && WINDOW->m_workspace == WS)
        return true;
    const bool FLOATING = SAVED != g_canvasNativeLayout.end() ? SAVED->second.floating : WINDOW->layoutTarget()->floating();

    g_canvasManagedTargets.erase(WINDOW->layoutTarget().get());
    g_canvasNativeLayout.erase(ID);
    g_canvasSpatialLayout.erase(ID);
    moveCanvasWindowToWorkspace(WINDOW, WS);
    if (!setCanvasFloating(WINDOW, FLOATING))
        return false;
    for (const auto& overview : scrollOverviews()) {
        if (auto* canvas = canvasOf(overview); canvas && !canvas->isClosing())
            canvas->noteWindowMovedHere(overview == scrollOverviewForMonitor(MONITOR) ? WINDOW : nullptr);
    }
    return true;
}

bool canvasTakeClientWindowGesture(const PHLWINDOW& window, std::optional<Layout::eRectCorner> resizeEdge) {
    for (const auto& overview : scrollOverviews()) {
        if (auto* canvas = canvasOf(overview); canvas && canvas->beginClientWindowGesture(window, resizeEdge))
            return true;
    }
    return false;
}

void CScrollOverview::beginWindowDrag(PHLWINDOW window) {
    checkpointCanvas();
    const auto WINDOW = getOverviewWindowToShow(window);
    if (!shouldShowOverviewWindow(WINDOW) || !WINDOW->layoutTarget())
        return;

    g_pseudoFocusedWindow.reset();
    g_pseudoFocusUntil = {};

    closeOnWindow = WINDOW;
    rememberSelection(WINDOW);

    viewWorkspaceOf(WINDOW);

    const auto TARGET = WINDOW->layoutTarget();
    if (ScrollOverview::Config::getCanvasFloatOnDrag() && !TARGET->floating()) {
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

void CScrollOverview::beginWindowResize() {
    checkpointCanvas();
    const auto WINDOW  = getOverviewWindowToShow(resizePendingWindow.lock());
    const auto MONITOR = pMonitor.lock();
    if (!shouldShowOverviewWindow(WINDOW) || shouldShowPinnedFloatingOverviewWindow(WINDOW) || !WINDOW->layoutTarget() || !MONITOR)
        return;

    closeOnWindow = WINDOW;
    rememberSelection(WINDOW);

    viewWorkspaceOf(WINDOW);

    resizeOriginalBox   = getOverviewWindowBox(WINDOW, MONITOR, scale->value(), viewOffset->value());
    resizeActiveWindow  = WINDOW;
    resizeLastMouseLocal = lastMousePosLocal;

    updateWindowResize();
}

void CScrollOverview::updateWindowDrag() {
    if (!dragActiveWindow)
        return;

    for (const auto& overview : scrollOverviews()) {
        if (!overview)
            continue;

        overview->requestInputFrame();
        overview->damage();
    }
}

void CScrollOverview::updateWindowResize() {
    const auto WINDOW  = getOverviewWindowToShow(resizeActiveWindow.lock());
    const auto TARGET  = WINDOW ? WINDOW->layoutTarget() : nullptr;
    const auto MONITOR = pMonitor.lock();

    if (!WINDOW || !TARGET || !MONITOR)
        return;

    TARGET->damageEntire();

    if (WINDOW->isFloating()) {
        const auto RESIZEDBOX  = resizedWindowBox();
        const auto SCALEFACTOR = std::max(scale->value(), 0.01F) * std::max(MONITOR->m_scale, 0.01F);
        const auto GLOBALBOX   = CBox{overviewPointToGlobal(RESIZEDBOX.pos()), RESIZEDBOX.size() * (1.F / SCALEFACTOR)};

        TARGET->rememberFloatingSize(GLOBALBOX.size());
        TARGET->setPositionGlobal(GLOBALBOX);
        TARGET->warpPositionSize();
    } else {
        const auto DELTALOCAL = lastMousePosLocal - resizeLastMouseLocal;
        const auto SAFEFACTOR = std::max(scale->value(), 0.01F) * std::max(MONITOR->m_scale, 0.01F);
        const auto DELTAGLOBAL = DELTALOCAL * (1.F / SAFEFACTOR);

        if (std::abs(DELTAGLOBAL.x) > 0.01F || std::abs(DELTAGLOBAL.y) > 0.01F) {
            g_layoutManager->resizeTarget(DELTAGLOBAL, TARGET, resizeCorner);
            syncWorkspaceGeometry(TARGET->workspace());
            resizeLastMouseLocal = lastMousePosLocal;
        }
    }

    TARGET->damageEntire();
    damage();
}

void CScrollOverview::clearDragPending() {
    dragPendingPrimary  = false;
    dragActiveWindow.reset();
    dragGrabOffsetLocal = Vector2D{};
    dragGrabRatio       = Vector2D{0.5, 0.5};
}

void CScrollOverview::updateScrollingPan() {
    const auto MONITOR = pMonitor.lock();
    if (!MONITOR)
        return;

    const auto DELTALOCAL = lastMousePosLocal - scrollingPanLastMouseLocal;
    const auto SAFEFACTOR = std::max(scale->value(), 0.01F) * std::max(MONITOR->m_scale, 0.01F);
    viewOffset->setValueAndWarp(viewOffset->value() - DELTALOCAL * (ScrollOverview::Config::getPanSensitivity() / SAFEFACTOR));
    scrollingPanLastMouseLocal = lastMousePosLocal;
    markBlurDirty();
    damage();
}

void CScrollOverview::beginScrollingPan() {
    scrollingPanPointerDown    = true;
    scrollingPanLastMouseLocal = lastMousePosLocal;
}

void CScrollOverview::endScrollingPan() {
    scrollingPanPointerDown    = false;
    scrollingPanLastMouseLocal = Vector2D{};
}

// The finger lifted (or the canvas is going away): settle like a mouse pan.
// Fingers that were ignored meanwhile stay ignored until they lift too.
void CScrollOverview::endTouchPan() {
    if (touchPanId < 0)
        return;

    touchPanId        = -1;
    touchPanLastLocal = Vector2D{};
    touchTapWindow.reset();
}

void CScrollOverview::endWindowDrag() {
    const auto WINDOW  = getOverviewWindowToShow(dragActiveWindow.lock());
    const auto TARGET  = WINDOW ? WINDOW->layoutTarget() : nullptr;
    const auto MONITOR = pMonitor.lock();

    const auto OVERVIEW    = scrollOverviewAt(g_pInputManager->getMouseCoordsInternal());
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
    if (ScrollOverview::Config::getCanvasAllowWindowOverflow())
        box = drop->snapCanvasWindowBox(box, DROPMONITOR);
    else
        box = clampBoxToWorkspace(box, WORKSPACE, DROPMONITOR, WINDOW->presentation().borderSize());

    TARGET->damageEntire();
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

void CScrollOverview::endWindowResize() {
    const auto WINDOW  = getOverviewWindowToShow(resizeActiveWindow.lock());
    const auto TARGET  = WINDOW ? WINDOW->layoutTarget() : nullptr;
    const auto MONITOR = pMonitor.lock();

    if (WINDOW && TARGET && WINDOW->isFloating()) {
        const auto RESIZEDBOX  = resizedWindowBox();
        const auto SCALEFACTOR = std::max(scale->value(), 0.01F) * std::max(MONITOR ? MONITOR->m_scale : 1.F, 0.01F);
        auto       GLOBALBOX   = CBox{overviewPointToGlobal(RESIZEDBOX.pos()), RESIZEDBOX.size() * (1.F / SCALEFACTOR)};

        TARGET->damageEntire();
        TARGET->rememberFloatingSize(GLOBALBOX.size());
        TARGET->setPositionGlobal(GLOBALBOX);
        TARGET->warpPositionSize();
        TARGET->damageEntire();
    }

    resizePointerDown = false;
    resizePendingWindow.reset();
    resizeActiveWindow.reset();
    resizeOriginalBox  = CBox{};
    resizeLastMouseLocal = Vector2D{};
    resizeCorner       = Layout::CORNER_NONE;
    rebuildPending     = true;
    noteCanvasLayoutChanged();
    damage();
}

void CScrollOverview::syncSelectionToViewport() {
    // On the canvas desktop at 100% the selection follows focus; rebuilding
    // (a window changed workspace, a monitor changed) never moves focus.

    if (images.empty() || viewportCurrentWorkspace >= images.size()) {
        closeOnWindow.reset();
        return;
    }

    const auto& WSPACE = images[viewportCurrentWorkspace];

    if (closeOnWindow && closeOnWindow->m_workspace == WSPACE->pWorkspace) {
        const auto selectedWindow = getOverviewWindowToShow(closeOnWindow.lock());
        for (const auto& windowRef : WSPACE->windows) {
            if (getOverviewWindowToShow(windowRef.lock()) == selectedWindow) {
                closeOnWindow = selectedWindow;
                rememberSelection(selectedWindow);
                syncFocusedSelection();
                return;
            }
        }
    }

    if (const auto it = rememberedSelection.find(workspaceIdOf(WSPACE->pWorkspace)); it != rememberedSelection.end()) {
        const auto rememberedWindow = getOverviewWindowToShow(it->second.lock());
        if (rememberedWindow && rememberedWindow->m_workspace == WSPACE->pWorkspace && shouldShowOverviewWindow(rememberedWindow)) {
            for (const auto& windowRef : WSPACE->windows) {
                if (getOverviewWindowToShow(windowRef.lock()) == rememberedWindow) {
                    closeOnWindow = rememberedWindow;
                    syncFocusedSelection();
                    return;
                }
            }
        }
    }

    const auto focusedWindow = Desktop::focusState()->window();
    if (shouldShowOverviewWindow(focusedWindow) && focusedWindow->m_workspace == WSPACE->pWorkspace) {
        closeOnWindow = focusedWindow;
        rememberSelection(focusedWindow);
        syncFocusedSelection();
        return;
    }

    if (const auto window = windowClosestToWorkspaceCenter(viewportCurrentWorkspace)) {
        closeOnWindow = window;
        rememberSelection(window);
        syncFocusedSelection();
        return;
    }

    closeOnWindow.reset();
    if (activeScrollOverview().get() == this)
        Desktop::focusState()->fullWindowFocus(nullptr, Desktop::FOCUS_REASON_DESKTOP_STATE_CHANGE);
}

void CScrollOverview::canvasAdoptFocus(const PHLWINDOW& window) {
    if (!shouldShowOverviewWindow(window))
        return;
    closeOnWindow = window;
    rememberSelection(window);
    syncFocusedSelection();
}

void CScrollOverview::syncFocusedSelection() {
    const auto window = getOverviewWindowToShow(closeOnWindow.lock());
    if (!shouldShowOverviewWindow(window))
        return;

    closeOnWindow = window;

    if (activeScrollOverview().get() != this)
        return;

    if (Desktop::focusState()->window() == window && window->m_workspace == pMonitor->m_activeWorkspace) {
        ensureCanvasKeyboardFocus(window);
        return;
    }

    const auto PREVIOUSWORKSPACE = pMonitor ? pMonitor->m_activeWorkspace : PHLWORKSPACE{};

    ++g_canvasInternalFocusDepth;
    auto restoreInternalFocusDepth = Hyprutils::Utils::CScopeGuard([] { --g_canvasInternalFocusDepth; });
    Desktop::focusState()->fullWindowFocus(window, Desktop::FOCUS_REASON_KEYBIND);
    ensureCanvasKeyboardFocus(window);

}

bool CScrollOverview::moveSelection(const std::string& direction) {
    const bool MOVINGLEFT  = direction == "left";
    const bool MOVINGRIGHT = direction == "right";
    const bool MOVINGUP    = direction == "up";
    const bool MOVINGDOWN  = direction == "down";

    if (!MOVINGLEFT && !MOVINGRIGHT && !MOVINGUP && !MOVINGDOWN)
        return false;

    markCanvasCameraActive(pMonitor.lock());
    const bool METAHELD = g_pInputManager && (g_pInputManager->getModsFromAllKBs() & Input::HL_MODIFIER_META);
    if (!METAHELD)
        g_canvasKeyboardNavigationMonitor.reset();
    else if (const auto LOCKEDMONITOR = g_canvasKeyboardNavigationMonitor.lock()) {
        if (LOCKEDMONITOR != pMonitor) {
            const auto LOCKEDOVERVIEW = scrollOverviewForMonitor(LOCKEDMONITOR);
            auto*      LOCKEDCANVAS   = LOCKEDOVERVIEW ? dynamic_cast<CScrollOverview*>(LOCKEDOVERVIEW.get()) : nullptr;
            return LOCKEDCANVAS && LOCKEDCANVAS != this ? LOCKEDCANVAS->moveSelection(direction) : false;
        }
    } else
        g_canvasKeyboardNavigationMonitor = pMonitor;

    const auto MONITOR = pMonitor.lock();
    if (!MONITOR)
        return false;

    auto CURRENT = getOverviewWindowToShow(Desktop::focusState()->window());
    if (!shouldShowOverviewWindow(CURRENT))
        CURRENT = getOverviewWindowToShow(closeOnWindow.lock());
    if (!shouldShowOverviewWindow(CURRENT))
        CURRENT.reset();

    // Where a window is, seen along the arrow: its near and far edge
    // along it (flipped so the arrow points to larger values) and its span
    // across it. Always from where the windows are now.
    struct SAlong {
        double nearEdge = 0, farEdge = 0, acrossMin = 0, acrossMax = 0;
    };
    const bool HORIZONTAL = MOVINGLEFT || MOVINGRIGHT;
    const bool FORWARD    = MOVINGRIGHT || MOVINGDOWN;
    const auto along      = [&](const CBox& box) {
        const double MIN = HORIZONTAL ? box.x : box.y, MAX = MIN + (HORIZONTAL ? box.width : box.height);
        const double ACROSS = HORIZONTAL ? box.y : box.x, ACROSSMAX = ACROSS + (HORIZONTAL ? box.height : box.width);
        return FORWARD ? SAlong{MIN, MAX, ACROSS, ACROSSMAX} : SAlong{-MAX, -MIN, ACROSS, ACROSSMAX};
    };

    struct SCandidate {
        PHLWINDOW window;
        double    gap = 0, reach = 0, weighted = 0;
        bool      inLine = false, beyond = false;
    };
    std::unordered_set<const void*> visited;
    std::optional<SCandidate>       best;
    PHLWINDOW                       bestCandidate;
    const auto CURRENTBOX = CURRENT ? CURRENT->geometricBox(Desktop::View::IGeometric::GEOMETRIC_CURRENT) : CBox{};
    const auto FROM       = along(CURRENTBOX);

    // Which of two windows the arrow means (the rules Android uses for
    // arrow keys): one in line with the current window (their spans
    // across the arrow overlap) wins over one that is not, unless, going
    // up or down, that one is wholly nearer; otherwise the nearer, with
    // an offset sideways counting less than distance along the arrow.
    const auto better = [&](const SCandidate& a, const SCandidate& b) {
        if (a.inLine != b.inLine) {
            const auto& IN = a.inLine ? a : b;
            const auto& OUT = a.inLine ? b : a;
            const bool  INWINS = !OUT.beyond || HORIZONTAL || IN.gap < OUT.reach;
            return a.inLine ? INWINS : !INWINS;
        }
        return a.weighted < b.weighted;
    };

    for (const auto& windowRef : Desktop::windowState()->windows()) {
        const auto WINDOW = getOverviewWindowToShow(windowRef);
        // A window's Hyprland monitor is only its surface owner in desktop
        // canvas mode. It must not partition the shared spatial world or
        // an adjacent window can become unreachable from this camera.
        if (!shouldShowOverviewWindow(WINDOW) || windowIsPinned(WINDOW) || WINDOW == CURRENT || !visited.emplace(WINDOW.get()).second)
            continue;
        // While searching, arrows move between the windows that match.
        if (!SpatialOverview::Navigator::isMatch(WINDOW))
            continue;

        if (!CURRENT) {
            bestCandidate = WINDOW;
            break;
        }

        // It has to reach further that way than the current window, with
        // both edges: a wide window's neighbour below is not to its left
        // just because its middle is. And some of it has to be within 45°
        // of that side, or it is beside the window, not beyond it.
        const auto TO = along(WINDOW->geometricBox(Desktop::View::IGeometric::GEOMETRIC_CURRENT));
        if (TO.nearEdge <= FROM.nearEdge || TO.farEdge <= FROM.farEdge)
            continue;
        const double REACH  = TO.farEdge - FROM.farEdge;
        const double ASIDE  = std::max({0.0, TO.acrossMin - FROM.acrossMax, FROM.acrossMin - TO.acrossMax});
        if (ASIDE >= REACH)
            continue;

        const double GAP    = std::max(0.0, TO.nearEdge - FROM.farEdge);
        const double OFFSET = (TO.acrossMin + TO.acrossMax - FROM.acrossMin - FROM.acrossMax) / 2.0;
        SCandidate   candidate{
              .window   = WINDOW,
              .gap      = GAP,
              .reach    = REACH,
              .weighted = 13.0 * GAP * GAP + OFFSET * OFFSET,
              .inLine   = TO.acrossMax > FROM.acrossMin && TO.acrossMin < FROM.acrossMax,
              .beyond   = TO.nearEdge >= FROM.farEdge,
        };
        if (!best || better(candidate, *best))
            best = candidate;
    }

    if (best)
        bestCandidate = best->window;
    if (!bestCandidate)
        return false;


    selectOverviewWindow(bestCandidate, true);

    // Focusing a surface may temporarily switch Hyprland to the monitor
    // that owns it. Keep the original output as the keyboard camera even
    // though the selected surface can live anywhere in the shared world.
    if (Desktop::focusState()->monitor() != MONITOR)
        Desktop::focusState()->rawMonitorFocus(MONITOR);

    *viewOffset = canvasCameraOffsetFor(bestCandidate, scale->goal(), true);
    SpatialOverview::Navigator::selectWindow(bestCandidate);
    markBlurDirty();

    damage();
    return true;
}

void CScrollOverview::forceSurfaceVisibility(SP<CWLSurfaceResource> surface) {
    if (!surface)
        return;

    const auto HLSURFACE = Desktop::View::CWLSurface::fromResource(surface);
    if (!HLSURFACE)
        return;

    for (auto& entry : forcedSurfaceVisibility) {
        if (entry.surface.lock() == surface) {
            HLSURFACE->m_visibleRegion = {};
            return;
        }
    }

    forcedSurfaceVisibility.push_back({surface, HLSURFACE->m_visibleRegion});
    HLSURFACE->m_visibleRegion = {};
}

void CScrollOverview::forceWindowSurfaceVisibility(PHLWINDOW window) {
    if (!window || !window->wlSurface() || !window->wlSurface()->resource())
        return;

    window->wlSurface()->resource()->breadthfirst([this](SP<CWLSurfaceResource> surface, const Vector2D&, void*) { forceSurfaceVisibility(surface); }, nullptr);

    if (window->backend().isX11() || !window->popupHead())
        return;

    window->popupHead()->breadthfirst([this](WP<Desktop::View::CPopup> popup, void*) {
        if (!popup || !popup->mapped() || popup->inert() || !popup->wlSurface() || !popup->wlSurface()->resource())
            return;

        popup->wlSurface()->resource()->breadthfirst([this](SP<CWLSurfaceResource> surface, const Vector2D&, void*) { forceSurfaceVisibility(surface); }, nullptr);
    }, nullptr);
}

void CScrollOverview::forceWindowVisible(PHLWINDOW window) {
    if (!window)
        return;

    constexpr auto FULLSCREENALPHA = Desktop::View::WINDOW_ALPHA_FULLSCREEN;

    for (auto& entry : forcedWindowVisibility) {
        if (entry.window == window) {
            window->setHidden(false);
            window->presentation().alpha(FULLSCREENALPHA)->setValueAndWarp(1.F);
            return;
        }
    }

    auto& entry                  = forcedWindowVisibility.emplace_back();
    entry.window                 = window;
    entry.hidden                 = window->isHidden();

    window->setHidden(false);
    window->presentation().alpha(FULLSCREENALPHA)->setValueAndWarp(1.F);
}

void CScrollOverview::forceLayersAboveFullscreen() {
    if (!pMonitor)
        return;

    for (const auto LAYER : {ZWLR_LAYER_SHELL_V1_LAYER_TOP, ZWLR_LAYER_SHELL_V1_LAYER_OVERLAY}) {
        for (const auto& ls : pMonitor->m_layerSurfaceLayers[LAYER]) {
            if (!ls)
                continue;

            bool known = false;
            for (auto& entry : forcedLayerVisibility) {
                if (entry.layer == ls) {
                    known = true;
                    break;
                }
            }

            auto& lsAlpha = ls->alpha()[Desktop::View::LS_ALPHA_FADE];
            const bool aboveFullscreen{ls->m_flags & Desktop::View::LAYER_FLAG_ABOVE_FULLSCREEN};
            if (!known)
                forcedLayerVisibility.push_back({ls, aboveFullscreen, lsAlpha->value()});

            if (!aboveFullscreen)
                ls->m_flags |= Desktop::View::LAYER_FLAG_ABOVE_FULLSCREEN;

            if (lsAlpha->value() != 1.F || lsAlpha->goal() != 1.F || lsAlpha->isBeingAnimated())
                lsAlpha->setValueAndWarp(1.F);
        }
    }
}

void CScrollOverview::restoreForcedSurfaceVisibility() {
    for (auto& entry : forcedSurfaceVisibility) {
        const auto SURFACE = entry.surface.lock();
        if (!SURFACE)
            continue;

        const auto HLSURFACE = Desktop::View::CWLSurface::fromResource(SURFACE);
        if (!HLSURFACE)
            continue;

        HLSURFACE->m_visibleRegion = entry.visibleRegion;
    }

    forcedSurfaceVisibility.clear();
}

void CScrollOverview::restoreForcedWindowVisibility() {
    std::vector<SP<Desktop::View::CGroup>> groupsToRefresh;

    for (auto& entry : forcedWindowVisibility) {
        const auto WINDOW = entry.window.lock();
        if (!WINDOW)
            continue;

        constexpr auto FULLSCREENALPHA = Desktop::View::WINDOW_ALPHA_FULLSCREEN;
        WINDOW->updateFullscreenInputState();
        *WINDOW->presentation().alpha(FULLSCREENALPHA) = WINDOW->isBlockedByFullscreen() ? 0.F : 1.F;

        if (WINDOW->grouping().group()) {
            if (std::ranges::find(groupsToRefresh, WINDOW->grouping().group()) == groupsToRefresh.end())
                groupsToRefresh.emplace_back(WINDOW->grouping().group());
            continue;
        }

        WINDOW->setHidden(entry.hidden);
    }

    for (const auto& group : groupsToRefresh) {
        if (group)
            group->updateWindowVisibility();
    }

    forcedWindowVisibility.clear();
}

void CScrollOverview::restoreForcedLayerVisibility() {
    for (auto& entry : forcedLayerVisibility) {
        if (!entry.layer)
            continue;

        auto& entryLsAlpha = entry.layer->alpha()[Desktop::View::LS_ALPHA_FADE];
        const auto MONITOR = entry.layer->m_monitor.lock();
        if (!MONITOR) {
            if (entry.aboveFullscreen)
                entry.layer->m_flags |= Desktop::View::LAYER_FLAG_ABOVE_FULLSCREEN;
            else
                entry.layer->m_flags &= ~Desktop::View::LAYER_FLAG_ABOVE_FULLSCREEN;
            entryLsAlpha->setValueAndWarp(entry.alpha);
            continue;
        }

        // What Hyprland sets when a window goes fullscreen (the canvas held
        // it off while it drew): layers stay above windows only while the
        // screen has no fullscreen window. The value saved when the canvas
        // opened may predate a fullscreen window, and would keep the bar on
        // top of it.
        const bool shouldBeAboveFullscreen = !Fullscreen::controller()->hasFullscreen(MONITOR->m_activeWorkspace);
        if (shouldBeAboveFullscreen)
            entry.layer->m_flags |= Desktop::View::LAYER_FLAG_ABOVE_FULLSCREEN;
        else
            entry.layer->m_flags &= ~Desktop::View::LAYER_FLAG_ABOVE_FULLSCREEN;

        const bool fullscreen = Fullscreen::controller()->hasFullscreen(MONITOR);
        const bool visible    = !fullscreen || entry.layer->m_layer >= ZWLR_LAYER_SHELL_V1_LAYER_OVERLAY || shouldBeAboveFullscreen;
        entryLsAlpha->setValueAndWarp(visible ? 1.F : 0.F);
    }

    forcedLayerVisibility.clear();
}

void CScrollOverview::applyWorkspaceAnimationOverrides() {
    if (!sharedStateOwner || workspaceAnimationsOverridden)
        return;

    savedWorkspaceAnimationConfigs.clear();

    for (const std::string name : {"workspaces", "workspacesIn", "workspacesOut"}) {
        const auto CONFIG = Config::animationTree()->getAnimationPropertyConfig(name);
        if (!CONFIG)
            continue;

        auto& saved   = savedWorkspaceAnimationConfigs.emplace_back();
        saved.name    = name;
        saved.config  = *CONFIG;
    }

    for (const auto& saved : savedWorkspaceAnimationConfigs)
        Config::animationTree()->setConfigForNode(saved.name, false, 1.F, "default", "");

    workspaceAnimationsOverridden = true;
}

void CScrollOverview::restoreWorkspaceAnimationOverrides() {
    if (!workspaceAnimationsOverridden)
        return;

    const auto propagateAnimationValues = [](const SP<Hyprutils::Animation::SAnimationPropertyConfig>& parent, auto&& self) -> void {
        if (!parent)
            return;

        for (const auto& [name, animation] : Config::animationTree()->getAnimationConfig()) {
            if (!animation || animation->overridden || animation->pParentAnimation != parent)
                continue;

            animation->pValues = parent->pValues;
            self(animation, self);
        }
    };

    for (const auto& saved : savedWorkspaceAnimationConfigs) {
        const auto CONFIG = Config::animationTree()->getAnimationPropertyConfig(saved.name);
        if (!CONFIG)
            continue;

        *CONFIG = saved.config;
        propagateAnimationValues(CONFIG, propagateAnimationValues);
    }

    savedWorkspaceAnimationConfigs.clear();
    workspaceAnimationsOverridden = false;
}

void CScrollOverview::forceWorkspaceAlphaVisible() {
    for (const auto& workspace : State::workspaceState()->workspaces()) {
        if (!workspace || !workspace->m_alpha)
            continue;

        workspace->m_alpha->setValueAndWarp(1.F);
        *workspace->m_alpha = 1.F;
    }
}

void CScrollOverview::forceWorkspaceWindowsDecoRecalc(const PHLWORKSPACE& workspace) {
    if (!workspace)
        return;

    const auto workspaceImage = std::ranges::find_if(images, [&workspace](const auto& image) { return image && image->pWorkspace == workspace; });
    if (workspaceImage == images.end())
        return;

    for (const auto& windowRef : (*workspaceImage)->windows)
        OverviewWindow::forceDecoRecalc(windowRef.lock());
}

void CScrollOverview::applyInputConfigOverrides() {
    if (!sharedStateOwner || inputConfigOverridden)
        return;

    previousNoWarps                    = ScrollOverview::Config::getValue<int>("cursor:no_warps");
    previousWarpOnChangeWorkspace      = ScrollOverview::Config::getValue<int>("cursor:warp_on_change_workspace");
    previousWarpOnToggleSpecial        = ScrollOverview::Config::getValue<int>("cursor:warp_on_toggle_special");
    previousWarpBackAfterNonMouseInput = ScrollOverview::Config::getValue<int>("cursor:warp_back_after_non_mouse_input");
    previousFollowMouse                = ScrollOverview::Config::getValue<int>("input:follow_mouse");
    g_userFollowMouse                  = previousFollowMouse;
    inputConfigOverridden = true;

    ScrollOverview::Config::setValue("cursor:no_warps", 1);
    ScrollOverview::Config::setValue("cursor:warp_on_change_workspace", 0);
    ScrollOverview::Config::setValue("cursor:warp_on_toggle_special", 0);
    ScrollOverview::Config::setValue("cursor:warp_back_after_non_mouse_input", 0);
    ScrollOverview::Config::setValue("input:follow_mouse", 0);
}

void CScrollOverview::restoreInputConfigOverrides() {
    if (!inputConfigOverridden)
        return;

    ScrollOverview::Config::setValue("cursor:no_warps", previousNoWarps);
    ScrollOverview::Config::setValue("cursor:warp_on_change_workspace", previousWarpOnChangeWorkspace);
    ScrollOverview::Config::setValue("cursor:warp_on_toggle_special", previousWarpOnToggleSpecial);
    ScrollOverview::Config::setValue("cursor:warp_back_after_non_mouse_input", previousWarpBackAfterNonMouseInput);
    ScrollOverview::Config::setValue("input:follow_mouse", previousFollowMouse);

    inputConfigOverridden = false;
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
    inputConfigOverridden = false;

    sharedStateOwner   = false;
}

void CScrollOverview::emitFullscreenVisibilityState(PHLWINDOW window, bool hideFullscreen) {
    if (emittingFullscreenVisibilityState)
        return;

    emittingFullscreenVisibilityState = true;
    auto resetEmittingFullscreenVisibilityState = Hyprutils::Utils::CScopeGuard([this] { emittingFullscreenVisibilityState = false; });

    window = getOverviewWindowToShow(window);

    if (!validMapped(window) || !window->m_workspace || window->m_monitor != pMonitor) {
        if (IPC::Socket2::sock())
            IPC::Socket2::sock()->postEvent(IPC::Socket2::SEvent{.event = "fullscreen", .data = "0"});
        return;
    }

    if (!hideFullscreen || !Fullscreen::controller()->isFullscreen(window)) {
        Event::bus()->m_events.window.fullscreen.emit(window);

        if (IPC::Socket2::sock())
            IPC::Socket2::sock()->postEvent(IPC::Socket2::SEvent{.event = "fullscreen", .data = Fullscreen::controller()->isFullscreen(window) ? "1" : "0"});

        return;
    }

    const auto SAVEDMODES = Fullscreen::controller()->getFullscreenModes(window);

    Fullscreen::controller()->setFullscreenMode(window, Fullscreen::FSMODE_NONE, Fullscreen::FSMODE_NONE);

    Event::bus()->m_events.window.fullscreen.emit(window);

    if (IPC::Socket2::sock())
        IPC::Socket2::sock()->postEvent(IPC::Socket2::SEvent{.event = "fullscreen", .data = "0"});

    Fullscreen::controller()->setFullscreenMode(window, SAVEDMODES.internal, SAVEDMODES.client);
}

static PHLWINDOW getOverviewFullscreenVisibilityWindow(const PHLWORKSPACE& workspace, const PHLWINDOW& fallback) {
    const auto FULLSCREENWINDOW = workspace ? getOverviewWindowToShow(Fullscreen::controller()->getFullscreenWindow(workspace)) : PHLWINDOW{};

    if (shouldShowOverviewWindow(FULLSCREENWINDOW) && FULLSCREENWINDOW->m_workspace == workspace)
        return FULLSCREENWINDOW;

    return getOverviewWindowToShow(fallback);
}

void CScrollOverview::renderCanvasBackgroundDim(PHLMONITOR monitor) {
    if (!monitor)
        return;

    float ALPHA = ScrollOverview::Config::getCanvasBackgroundDim() * overviewProgress();
    if (ALPHA <= 0.001F)
        return;

    CRectPassElement::SRectData overlay;
    overlay.box   = CBox{{}, monitor->m_size * monitor->m_scale}.round();
    overlay.color = CHyprColor{0.F, 0.F, 0.F, ALPHA};
    Render::IHyprRenderer::currentPass(g_pHyprRenderer->context()).add(makeUnique<CRectPassElement>(overlay));
}

void CScrollOverview::renderCanvasGrid(PHLMONITOR monitor, float renderScale) {
    if (!ScrollOverview::Config::getCanvasGridEnabled() || !monitor)
        return;

    const float TRANSITION = overviewProgress();
    float OPACITY = ScrollOverview::Config::getCanvasGridOpacity() * TRANSITION;
    const float SPACING    = ScrollOverview::Config::getCanvasGridSize() * std::max(renderScale, 0.01F) * std::max(monitor->m_scale, 0.01F);
    const float LINEWIDTH  = std::max(1.F, sc<float>(ScrollOverview::Config::getCanvasGridWidth()) * monitor->m_scale);
    if (OPACITY <= 0.001F || SPACING <= 0.01F)
        return;

    const auto FULLSIZE = monitor->m_size * monitor->m_scale;
    const auto ORIGIN   = getOverviewGlobalBox(CBox{{}, {1.F, 1.F}}, monitor, renderScale, viewOffset->value(), false).pos();

    // Level of detail: once marks would crowd closer than this, show every
    // other one and cross-fade the in-between level, as map apps do. Every
    // level stays anchored to the world origin, so marks never jump.
    const bool  DOTS    = ScrollOverview::Config::getCanvasGridStyle() == 1;
    const float MINCELL = (DOTS ? 14.F : 12.F) * std::max(monitor->m_scale, 1.F);
    float       cell    = SPACING;
    while (cell < MINCELL)
        cell *= 2.F;
    const float T    = std::clamp((cell - MINCELL) / (MINCELL * 0.5F), 0.F, 1.F);
    const float FINE = T * T * (3.F - 2.F * T);

    // Sub-two-logical-pixel dots are unstable when the camera and barrel
    // shader both resample them; keep a 3-device-pixel floor.
    const float MARK = DOTS ? std::max(3.F, std::round(std::max(0.01F, ScrollOverview::Config::getCanvasGridDotSize() * monitor->m_scale))) : LINEWIDTH;
    const auto  TILE = SpatialOverview::Hud::gridTile(cell, MARK, FINE, DOTS ? 1 : 0);
    if (!TILE)
        return;

    // The whole grid is one quad sampling a repeating 2x2-cell tile, instead
    // of one draw per mark (tens of thousands on a zoomed-out 4K output).
    // Whatever was queued before it (the dim) has to land first.
    OverviewRender::flushPass(monitor);

    const double SPAN = cell * 2.0;
    auto&        ctx        = g_pHyprRenderer->context();
    auto&        RENDERDATA = ctx.m_data;
    const auto   PREVIOUSTL = RENDERDATA.primarySurfaceUVTopLeft;
    const auto   PREVIOUSBR = RENDERDATA.primarySurfaceUVBottomRight;
    auto         restoreUV  = Hyprutils::Utils::CScopeGuard([&RENDERDATA, PREVIOUSTL, PREVIOUSBR] {
        RENDERDATA.primarySurfaceUVTopLeft     = PREVIOUSTL;
        RENDERDATA.primarySurfaceUVBottomRight = PREVIOUSBR;
    });
    // The tile's first mark sits at half a cell; map it onto the world origin.
    RENDERDATA.primarySurfaceUVTopLeft     = Vector2D{(cell * 0.5 - ORIGIN.x) / SPAN, (cell * 0.5 - ORIGIN.y) / SPAN};
    RENDERDATA.primarySurfaceUVBottomRight = Vector2D{(FULLSIZE.x + cell * 0.5 - ORIGIN.x) / SPAN, (FULLSIZE.y + cell * 0.5 - ORIGIN.y) / SPAN};

    const CRegion DAMAGE{CBox{{}, monitor->m_transformedSize}};
    g_pHyprRenderer->draw(
        ctx,
        CTexPassElement::SRenderData{
            .tex           = TILE,
            .box           = CBox{{}, FULLSIZE},
            .a             = OPACITY,
            .damage        = DAMAGE,
            .allowCustomUV = true,
            .wrapX         = WRAP_REPEAT,
            .wrapY         = WRAP_REPEAT,
        },
        DAMAGE);
}

CBox CScrollOverview::canvasArrangeButtonBox() const {
    const auto MONITOR = pMonitor.lock();
    if (!ScrollOverview::Config::getCanvasMinimapEnabled() || !MONITOR || overviewProgress() <= 0.001F)
        return {};

    const float SCALE  = std::max(MONITOR->m_scale, 0.01F);
    const float WIDTH  = ScrollOverview::Config::getCanvasMinimapWidth() * SCALE;
    const float HEIGHT = ScrollOverview::Config::getCanvasMinimapHeight() * SCALE;
    const float MARGIN = ScrollOverview::Config::getCanvasMinimapMargin() * SCALE;
    const float SIZE   = 46.F * SCALE;
    const float GAP    = 10.F * SCALE;
    const auto  FULL   = MONITOR->m_size * SCALE;
    const CBox  PANEL{FULL.x - MARGIN - WIDTH, FULL.y - MARGIN - HEIGHT, WIDTH, HEIGHT};
    return CBox{PANEL.x - GAP - SIZE, PANEL.y + PANEL.height - SIZE, SIZE, SIZE}.round();
}

void CScrollOverview::renderCanvasMinimap(PHLMONITOR monitor) {
    const float PROGRESS   = overviewProgress();
    const float TRANSITION = PROGRESS;
    if (!ScrollOverview::Config::getCanvasMinimapEnabled() || !monitor || TRANSITION <= 0.001F) {
        // The lens shader keeps the last minimap it was given: hide it once.
        if (minimapShown) {
            minimapShown = false;
            SpatialOverview::BarrelShader::updateMinimap(SpatialOverview::BarrelShader::SMinimapData{});
        }
        return;
    }
    minimapShown = true;

    const float ZOOM = std::max(scale->value(), 0.01F);
    const auto  CENTERLOGICAL = monitor->m_size / 2.F;
    const CBox  VIEWPORTWORLD{
        monitor->m_position + viewOffset->value() + CENTERLOGICAL - CENTERLOGICAL * (1.F / ZOOM),
        monitor->m_size * (1.F / ZOOM),
    };

    std::optional<CBox> worldBounds;
    const auto includeWorldBox = [&worldBounds](const CBox& box) {
        if (box.empty())
            return;
        if (!worldBounds) {
            worldBounds = box;
            return;
        }

        const float LEFT   = std::min(sc<float>(worldBounds->x), sc<float>(box.x));
        const float TOP    = std::min(sc<float>(worldBounds->y), sc<float>(box.y));
        const float RIGHT  = std::max(sc<float>(worldBounds->x + worldBounds->width), sc<float>(box.x + box.width));
        const float BOTTOM = std::max(sc<float>(worldBounds->y + worldBounds->height), sc<float>(box.y + box.height));
        *worldBounds       = CBox{LEFT, TOP, RIGHT - LEFT, BOTTOM - TOP};
    };

    includeWorldBox(VIEWPORTWORLD);
    std::unordered_set<const void*> visited;
    for (const auto& windowRef : Desktop::windowState()->windows()) {
        const auto WINDOW = getOverviewWindowToShow(windowRef);
        if (!shouldShowOverviewWindow(WINDOW) || windowIsPinned(WINDOW) || !visited.emplace(WINDOW.get()).second)
            continue;
        includeWorldBox(WINDOW->geometricBox(Desktop::View::IGeometric::GEOMETRIC_CURRENT));
    }

    if (!worldBounds || worldBounds->empty())
        return;

    const float WORLDPADDING = std::max(80.F, sc<float>(std::max(worldBounds->width, worldBounds->height)) * 0.06F);
    worldBounds->expand(WORLDPADDING);

    const float MONITORSCALE = std::max(monitor->m_scale, 0.01F);
    const float WIDTH        = ScrollOverview::Config::getCanvasMinimapWidth() * MONITORSCALE;
    const float HEIGHT       = ScrollOverview::Config::getCanvasMinimapHeight() * MONITORSCALE;
    const float MARGIN       = ScrollOverview::Config::getCanvasMinimapMargin() * MONITORSCALE;
    const float INSET        = 12.F * MONITORSCALE;
    const auto  FULLSIZE     = monitor->m_size * MONITORSCALE;
    const CBox  PANEL{FULLSIZE.x - MARGIN - WIDTH, FULLSIZE.y - MARGIN - HEIGHT, WIDTH, HEIGHT};
    const CBox  CONTENT{PANEL.x + INSET, PANEL.y + INSET, std::max(1.F, sc<float>(PANEL.width - INSET * 2.F)),
                       std::max(1.F, sc<float>(PANEL.height - INSET * 2.F))};

    const float FIT = std::min(sc<float>(CONTENT.width / std::max(worldBounds->width, 1.0)), sc<float>(CONTENT.height / std::max(worldBounds->height, 1.0)));
    const Vector2D DRAWORIGIN{
        CONTENT.x + (CONTENT.width - worldBounds->width * FIT) / 2.F,
        CONTENT.y + (CONTENT.height - worldBounds->height * FIT) / 2.F,
    };
    const auto mapWorldBox = [&](const CBox& box) {
        auto mapped = CBox{DRAWORIGIN + (box.pos() - worldBounds->pos()) * FIT, box.size() * FIT};
        mapped.width  = std::max(2.F * MONITORSCALE, sc<float>(mapped.width));
        mapped.height = std::max(2.F * MONITORSCALE, sc<float>(mapped.height));
        return mapped.round();
    };

    auto gradientFor = [](const std::string& name, const CHyprColor& fallback) {
        auto& REF = ScrollOverview::Config::valueRef<Config::IComplexConfigValue>(name);
        if (REF.good()) {
            if (const auto VALUE = dc<Config::CGradientValueData*>(REF.ptr()); VALUE && !VALUE->m_colors.empty())
                return *VALUE;
        }
        return Config::CGradientValueData{fallback};
    };

    // With the navigator the minimap wears the HUD's colors; otherwise the
    // theme's borders.
    const bool NAVIGATOR        = ScrollOverview::Config::getNavigatorEnabled();
    const auto ACTIVEGRADIENT   = NAVIGATOR ? Config::CGradientValueData{SpatialOverview::Hud::theme().accent} : gradientFor("general:col.active_border", Colors::WHITE);
    const auto INACTIVEGRADIENT = NAVIGATOR ? Config::CGradientValueData{CHyprColor{0.5F, 0.5F, 0.51F, 1.F}} :
                                              gradientFor("general:col.inactive_border", CHyprColor{0.45F, 0.48F, 0.55F, 1.F});
    CHyprColor activeColor      = ACTIVEGRADIENT.m_colors.empty() ? Colors::WHITE : ACTIVEGRADIENT.m_colors.front();
    CHyprColor inactiveColor    = INACTIVEGRADIENT.m_colors.empty() ? CHyprColor{0.45F, 0.48F, 0.55F, 1.F} : INACTIVEGRADIENT.m_colors.front();

    const auto FOCUSED = getOverviewWindowToShow(Desktop::focusState()->window());
    SpatialOverview::BarrelShader::SMinimapData shaderMinimap;
    const auto toArray = [](const CBox& box) {
        return std::array<float, 4>{sc<float>(box.x), sc<float>(box.y), sc<float>(box.width), sc<float>(box.height)};
    };
    shaderMinimap.panel         = toArray(PANEL.copy().round());
    // The tidy button belongs to the zoomed-out view, not to a passing glance.
    shaderMinimap.arrangeButton = PROGRESS > 0.001F ? toArray(canvasArrangeButtonBox()) : std::array<float, 4>{0.F, 0.F, 0.F, 0.F};
    shaderMinimap.viewport      = toArray(mapWorldBox(VIEWPORTWORLD));
    shaderMinimap.activeColor   = {activeColor.r, activeColor.g, activeColor.b};
    shaderMinimap.inactiveColor = {inactiveColor.r, inactiveColor.g, inactiveColor.b};
    shaderMinimap.opacity       = ScrollOverview::Config::getCanvasMinimapOpacity();
    shaderMinimap.transition    = TRANSITION;

    visited.clear();
    for (const auto& windowRef : Desktop::windowState()->windows()) {
        const auto WINDOW = getOverviewWindowToShow(windowRef);
        if (!shouldShowOverviewWindow(WINDOW) || windowIsPinned(WINDOW) || !visited.emplace(WINDOW.get()).second)
            continue;

        if (WINDOW == FOCUSED)
            shaderMinimap.focusedIndex = sc<int>(shaderMinimap.windows.size());
        shaderMinimap.windows.emplace_back(toArray(mapWorldBox(WINDOW->geometricBox(Desktop::View::IGeometric::GEOMETRIC_CURRENT))));
        shaderMinimap.windowAlpha.emplace_back(SpatialOverview::Navigator::isMatch(WINDOW) ? 1.F : 0.22F);
    }

    // With the barrel shader installed, compose the minimap after the world
    // lens inside the final pass. The render-pass version remains as a flat
    // fallback when distortion is disabled or no screen shader is available.
    if (SpatialOverview::BarrelShader::updateMinimap(shaderMinimap))
        return;

    CRectPassElement::SRectData background;
    background.box           = PANEL.copy().round();
    background.color         = CHyprColor{0.025F, 0.03F, 0.045F, ScrollOverview::Config::getCanvasMinimapOpacity() * TRANSITION};
    background.round         = sc<int>(std::round(14.F * MONITORSCALE));
    background.roundingPower = 2.F;
    Render::IHyprRenderer::currentPass(g_pHyprRenderer->context()).add(makeUnique<CRectPassElement>(background));

    visited.clear();
    for (const auto& windowRef : Desktop::windowState()->windows()) {
        const auto WINDOW = getOverviewWindowToShow(windowRef);
        if (!shouldShowOverviewWindow(WINDOW) || windowIsPinned(WINDOW) || !visited.emplace(WINDOW.get()).second)
            continue;

        auto color = WINDOW == FOCUSED ? activeColor : inactiveColor;
        color.a    = (WINDOW == FOCUSED ? 0.92F : 0.58F) * TRANSITION;
        CRectPassElement::SRectData marker;
        marker.box           = mapWorldBox(WINDOW->geometricBox(Desktop::View::IGeometric::GEOMETRIC_CURRENT));
        marker.color         = color;
        marker.round         = sc<int>(std::round(3.F * MONITORSCALE));
        marker.roundingPower = 2.F;
        Render::IHyprRenderer::currentPass(g_pHyprRenderer->context()).add(makeUnique<CRectPassElement>(marker));
    }

    auto viewportColor = activeColor;
    viewportColor.a    = 0.12F * TRANSITION;
    CRectPassElement::SRectData viewportFill;
    viewportFill.box           = mapWorldBox(VIEWPORTWORLD);
    viewportFill.color         = viewportColor;
    viewportFill.round         = sc<int>(std::round(5.F * MONITORSCALE));
    viewportFill.roundingPower = 2.F;
    Render::IHyprRenderer::currentPass(g_pHyprRenderer->context()).add(makeUnique<CRectPassElement>(viewportFill));

    CBorderPassElement::SBorderData viewportBorder;
    viewportBorder.box           = viewportFill.box;
    viewportBorder.grad1         = ACTIVEGRADIENT;
    viewportBorder.a             = 0.95F * TRANSITION;
    viewportBorder.borderSize    = sc<int>(std::round(2.F * MONITORSCALE));
    viewportBorder.round         = viewportFill.round;
    viewportBorder.outerRound    = viewportFill.round;
    viewportBorder.roundingPower = 2.F;
    Render::IHyprRenderer::currentPass(g_pHyprRenderer->context()).add(makeUnique<CBorderPassElement>(viewportBorder));

    CBorderPassElement::SBorderData panelBorder;
    panelBorder.box           = PANEL.copy().round();
    panelBorder.grad1         = INACTIVEGRADIENT;
    panelBorder.a             = 0.5F * TRANSITION;
    panelBorder.borderSize    = std::max(1, sc<int>(std::round(MONITORSCALE)));
    panelBorder.round         = background.round;
    panelBorder.outerRound    = background.round;
    panelBorder.roundingPower = 2.F;
    Render::IHyprRenderer::currentPass(g_pHyprRenderer->context()).add(makeUnique<CBorderPassElement>(panelBorder));

    const auto ARRANGEBUTTON = canvasArrangeButtonBox();
    if (!ARRANGEBUTTON.empty()) {
        CRectPassElement::SRectData buttonBackground;
        buttonBackground.box           = ARRANGEBUTTON;
        buttonBackground.color         = CHyprColor{0.025F, 0.03F, 0.045F, ScrollOverview::Config::getCanvasMinimapOpacity() * TRANSITION};
        buttonBackground.round         = sc<int>(std::round(10.F * MONITORSCALE));
        buttonBackground.roundingPower = 2.F;
        Render::IHyprRenderer::currentPass(g_pHyprRenderer->context()).add(makeUnique<CRectPassElement>(buttonBackground));

        CBorderPassElement::SBorderData buttonBorder;
        buttonBorder.box           = ARRANGEBUTTON;
        buttonBorder.grad1         = INACTIVEGRADIENT;
        buttonBorder.a             = 0.65F * TRANSITION;
        buttonBorder.borderSize    = std::max(1, sc<int>(std::round(MONITORSCALE)));
        buttonBorder.round         = buttonBackground.round;
        buttonBorder.outerRound    = buttonBackground.round;
        buttonBorder.roundingPower = 2.F;
        Render::IHyprRenderer::currentPass(g_pHyprRenderer->context()).add(makeUnique<CBorderPassElement>(buttonBorder));

        const float INSET = ARRANGEBUTTON.width * 0.23F;
        const float CELLW = (ARRANGEBUTTON.width - INSET * 2.F) * 0.42F;
        const float CELLH = (ARRANGEBUTTON.height - INSET * 2.F) * 0.25F;
        const float GAPX  = ARRANGEBUTTON.width - INSET * 2.F - CELLW * 2.F;
        const float GAPY  = (ARRANGEBUTTON.height - INSET * 2.F - CELLH * 3.F) * 0.5F;
        auto iconColor    = activeColor;
        iconColor.a       = 0.88F * TRANSITION;
        for (int row = 0; row < 3; ++row) {
            for (int column = 0; column < 2; ++column) {
                CRectPassElement::SRectData cell;
                cell.box = CBox{
                    ARRANGEBUTTON.x + INSET + column * (CELLW + GAPX),
                    ARRANGEBUTTON.y + INSET + row * (CELLH + GAPY),
                    CELLW,
                    CELLH,
                }.round();
                cell.color         = iconColor;
                cell.round         = std::max(1, sc<int>(std::round(1.5F * MONITORSCALE)));
                cell.roundingPower = 2.F;
                Render::IHyprRenderer::currentPass(g_pHyprRenderer->context()).add(makeUnique<CRectPassElement>(cell));
            }
        }
    }
}

void CScrollOverview::renderCanvasViewport(PHLMONITOR monitor, float renderScale) {
    if (!ScrollOverview::Config::getCanvasViewportEnabled() || !monitor)
        return;

    const float TRANSITION = overviewProgress();
    if (TRANSITION <= 0.001F)
        return;

    const auto FULLSIZE = monitor->m_size * monitor->m_scale;
    const CBox FULLBOX  = CBox{{}, FULLSIZE};
    const auto FRAMESIZE = FULLSIZE * std::clamp(renderScale, 0.01F, 1.F);
    const CBox FRAMEBOX = CBox{FULLBOX.middle() - FRAMESIZE / 2.F, FRAMESIZE}.round();

    auto scrimColor = CHyprColor{0.F, 0.F, 0.F, ScrollOverview::Config::getCanvasViewportOutsideOpacity() * TRANSITION};
    const auto drawScrim = [&](const CBox& box) {
        if (box.width <= 0.F || box.height <= 0.F || scrimColor.a <= 0.001F)
            return;
        auto roundedBox = box;
        roundedBox.round();
        CRectPassElement::SRectData scrim;
        scrim.box   = roundedBox;
        scrim.color = scrimColor;
        Render::IHyprRenderer::currentPass(g_pHyprRenderer->context()).add(makeUnique<CRectPassElement>(scrim));
    };

    drawScrim(CBox{0.F, 0.F, FULLSIZE.x, FRAMEBOX.y});
    drawScrim(CBox{0.F, FRAMEBOX.y + FRAMEBOX.height, FULLSIZE.x, FULLSIZE.y - (FRAMEBOX.y + FRAMEBOX.height)});
    drawScrim(CBox{0.F, FRAMEBOX.y, FRAMEBOX.x, FRAMEBOX.height});
    drawScrim(CBox{FRAMEBOX.x + FRAMEBOX.width, FRAMEBOX.y, FULLSIZE.x - (FRAMEBOX.x + FRAMEBOX.width), FRAMEBOX.height});

    auto& COLORREF = ScrollOverview::Config::valueRef<Config::IComplexConfigValue>("general:col.active_border");
    Config::CGradientValueData GRADIENT{Colors::WHITE};
    if (COLORREF.good()) {
        if (const auto COLOR = dc<Config::CGradientValueData*>(COLORREF.ptr()); COLOR && !COLOR->m_colors.empty())
            GRADIENT = *COLOR;
    }

    CBorderPassElement::SBorderData border;
    border.box           = FRAMEBOX;
    border.grad1         = GRADIENT;
    border.a             = ScrollOverview::Config::getCanvasViewportBorderOpacity() * TRANSITION;
    border.borderSize    = sc<int>(std::round(ScrollOverview::Config::getCanvasViewportWidth() * monitor->m_scale));
    border.round         = sc<int>(std::round(ScrollOverview::Config::getCanvasViewportRounding() * monitor->m_scale));
    border.outerRound    = border.round;
    border.roundingPower = 2.F;
    Render::IHyprRenderer::currentPass(g_pHyprRenderer->context()).add(makeUnique<CBorderPassElement>(border));
}

void CScrollOverview::renderCanvasDesktopScene(PHLMONITOR monitor, float renderScale, const Time::steady_tp& now) {
    if (!monitor)
        return;

    std::unordered_set<const void*> rendered;
    const auto renderPass = [&](bool floating) {
        for (const auto& windowRef : Desktop::windowState()->windows()) {
            const auto WINDOW = getOverviewWindowToShow(windowRef);
            if (!shouldShowOverviewWindow(WINDOW) || windowIsPinned(WINDOW) || WINDOW->isFloating() != floating || !rendered.emplace(WINDOW.get()).second)
                continue;
            if (dragActiveWindow && WINDOW == getOverviewWindowToShow(dragActiveWindow.lock()))
                continue;

            const auto WINDOWBOX = canvasDesktopWindowBox(WINDOW);
            if (!overviewBoxIntersectsMonitor(WINDOWBOX, monitor))
                continue;

            noteCanvasWindowedBox(WINDOW);
            renderWindowLive(monitor, WINDOW, WINDOWBOX, renderScale, now);
            renderNavigatorWindowOverlay(monitor, WINDOW, WINDOWBOX);
        }
    };

    renderPass(false);
    renderPass(true);

    for (const auto& window : Desktop::windowState()->windows()) {
        if (!canvasScreenFixedWindow(window))
            continue;
        const auto BOX = canvasDesktopWindowBox(window);
        if (overviewBoxIntersectsMonitor(BOX, monitor))
            renderWindowLive(monitor, window, BOX, 1.F, now);
    }
}

void CScrollOverview::renderChromeLayers(PHLMONITOR monitor, const Time::steady_tp& now) {
    if (!monitor)
        return;

    const bool  ANIMATE  = ScrollOverview::Config::getChromeAnimationEnabled();
    const float PROGRESS = ANIMATE ? overviewProgress() : 0.F;
    const auto  TOPNS    = ScrollOverview::Config::getChromeTopNamespace();
    const auto  BOTTOMNS = ScrollOverview::Config::getChromeBottomNamespace();
    const float FULLHEIGHT = monitor->m_size.y * monitor->m_scale;

    for (const auto LAYER : {ZWLR_LAYER_SHELL_V1_LAYER_TOP, ZWLR_LAYER_SHELL_V1_LAYER_OVERLAY}) {
        for (auto const& ls : monitor->m_layerSurfaceLayers[LAYER]) {
            const auto SURFACE = ls.lock();
            if (!Desktop::View::validMapped(SURFACE))
                continue;

            const bool ISTOP    = !TOPNS.empty() && SURFACE->m_namespace == TOPNS;
            const bool ISBOTTOM = !BOTTOMNS.empty() && SURFACE->m_namespace == BOTTOMNS;
            if (!ANIMATE || PROGRESS <= 0.001F || (!ISTOP && !ISBOTTOM)) {
                g_pHyprRenderer->renderLayer(g_pHyprRenderer->context(), SURFACE, monitor, now);
                continue;
            }

            const float TARGETSCALE = ISTOP ? ScrollOverview::Config::getChromeTopScale() : ScrollOverview::Config::getChromeBottomScale();
            const float LAYERSCALE  = 1.F + (TARGETSCALE - 1.F) * PROGRESS;
            const float TRAVEL      = ISTOP ? ScrollOverview::Config::getChromeTopTravel() : ScrollOverview::Config::getChromeBottomTravel();
            const float EDGEHEIGHT  = std::max(1.F, sc<float>(SURFACE->m_geometry.height) * monitor->m_scale);
            const float CENTERCOMPENSATION = FULLHEIGHT * 0.5F * (1.F - LAYERSCALE);
            const float DISTANCE = EDGEHEIGHT * TRAVEL * PROGRESS + CENTERCOMPENSATION;

            Render::SRenderModifData modif;
            modif.modifs.emplace_back(Render::SRenderModifData::RMOD_TYPE_SCALECENTER, LAYERSCALE);
            modif.modifs.emplace_back(Render::SRenderModifData::RMOD_TYPE_TRANSLATE, Vector2D{0.F, ISTOP ? -DISTANCE : DISTANCE});
            auto& ctx  = g_pHyprRenderer->context();
            auto& pass = Render::IHyprRenderer::currentPass(ctx);
            pass.add(makeUnique<CRendererHintsPassElement>(CRendererHintsPassElement::SData{.renderModif = modif}));

            auto& ALPHA = SURFACE->alpha()[Desktop::View::LS_ALPHA_FADE];
            const float PREVIOUSALPHA = ALPHA->value();
            const float TARGETALPHA   = ScrollOverview::Config::getChromeOpacity();
            ALPHA->setValueAndWarp(PREVIOUSALPHA * (1.F + (TARGETALPHA - 1.F) * PROGRESS));
            g_pHyprRenderer->renderLayer(ctx, SURFACE, monitor, now);
            ALPHA->setValueAndWarp(PREVIOUSALPHA);

            pass.add(makeUnique<CRendererHintsPassElement>(CRendererHintsPassElement::SData{.renderModif = Render::SRenderModifData{}}));
        }
    }
}

void CScrollOverview::renderDraggedWindow(PHLMONITOR monitor, float renderScale, const Time::steady_tp& now) {
    auto*      dragOwner = g_pointerGrabOverview && g_pointerGrabOverview->dragActiveWindow ? g_pointerGrabOverview : this;
    const auto WINDOW    = getOverviewWindowToShow(dragOwner->dragActiveWindow.lock());
    if (!::shouldShowOverviewWindow(WINDOW) || !WINDOW->m_workspace) // drawn on whichever screen it is over
        return;

    const auto GLOBALBOX  = dragOwner->draggedWindowGlobalBox();
    const auto MONITORBOX = monitor ? monitor->logicalBox() : CBox{};
    if (GLOBALBOX.empty() || MONITORBOX.empty() || GLOBALBOX.intersection(MONITORBOX).empty())
        return;

    const auto windowBox = CBox{
        (GLOBALBOX.pos() - monitor->m_position) * monitor->m_scale,
        GLOBALBOX.size() * monitor->m_scale,
    };

    renderWindowLive(monitor, WINDOW, windowBox, dragOwner->dragPreviewScale(), now, nullptr, true);
}

void CScrollOverview::renderWindowLive(PHLMONITOR monitor, PHLWINDOW window, const CBox& windowBox, float renderScale, const Time::steady_tp& now, const CBox* workspaceBox,
                                       bool dragged) {
    if (!window)
        return;

    auto* const DRAGOWNER = g_pointerGrabOverview && g_pointerGrabOverview->dragActiveWindow ? g_pointerGrabOverview : this;
    const auto  DRAGGED   = getOverviewWindowToShow(DRAGOWNER->dragActiveWindow.lock());
    auto        PSEUDOFOCUSED = PHLWINDOW{};
    if (now < g_pseudoFocusUntil)
        PSEUDOFOCUSED = getOverviewWindowToShow(g_pseudoFocusedWindow.lock());
    else {
        g_pseudoFocusedWindow.reset();
        g_pseudoFocusUntil = {};
    }

    if (!shouldShowOverviewWindow(PSEUDOFOCUSED))
        PSEUDOFOCUSED.reset();

    const auto PSEUDOFOCUSWINDOW = DRAGGED ? DRAGGED : PSEUDOFOCUSED;

    forceWindowVisible(window);
    forceWindowSurfaceVisibility(window);


    OverviewWindow::renderOverviewWindow({
        .monitor              = monitor,
        .window               = window,
        .windowBox            = windowBox,
        .renderScale          = renderScale,
        .now                  = now,
        .workspaceBox         = workspaceBox,
        .selected             = closeOnWindow == window,
        .dragged              = dragged,
        .cameraTransform      = !dragged,
        .pseudoFocusWindow    = PSEUDOFOCUSWINDOW,
    });
}

void CScrollOverview::redrawAll(bool forcelowres) {
    rebuildWorkspaceImages();
    seedRememberedSelections();

    for (const auto& img : images) {
        img->windows.clear();
    }
    pinnedFloatingWindows.clear();

    std::unordered_map<WORKSPACEID, SP<SWorkspaceImage>> imagesByWorkspace;
    imagesByWorkspace.reserve(images.size());

    for (const auto& img : images) {
        if (img && img->pWorkspace)
            imagesByWorkspace.emplace(workspaceIdOf(img->pWorkspace), img);
    }

    std::vector<PHLWINDOW> addedWindows;
    addedWindows.reserve(Desktop::windowState()->windows().size());

    std::vector<PHLWINDOW> addedPinnedFloatingWindows;
    addedPinnedFloatingWindows.reserve(Desktop::windowState()->windows().size());

    const auto addOverviewWindow = [&](const PHLWINDOW& window) {
        const auto overviewWindow = getOverviewWindowToShow(window);
        if (!shouldShowOverviewWindow(overviewWindow) || !overviewWindow->m_workspace)
            return;

        if (std::ranges::find(addedWindows, overviewWindow) != addedWindows.end())
            return;

        const auto imageIt = imagesByWorkspace.find(workspaceIdOf(overviewWindow->m_workspace));
        if (imageIt == imagesByWorkspace.end())
            return;

        addedWindows.emplace_back(overviewWindow);
        imageIt->second->windows.emplace_back(overviewWindow);
    };

    const auto addPinnedFloatingWindow = [&](const PHLWINDOW& window) {
        const auto overviewWindow = getOverviewWindowToShow(window);
        if (!shouldShowPinnedFloatingOverviewWindow(overviewWindow))
            return;

        if (std::ranges::find(addedPinnedFloatingWindows, overviewWindow) != addedPinnedFloatingWindows.end())
            return;

        addedPinnedFloatingWindows.emplace_back(overviewWindow);
        pinnedFloatingWindows.emplace_back(overviewWindow);
    };

    for (const auto& window : Desktop::windowState()->windows()) {
        if (getOverviewWindowToShow(window) != window)
            continue;

        addOverviewWindow(window);
        addPinnedFloatingWindow(window);
    }

    for (const auto& window : Desktop::windowState()->windows()) {
        if (getOverviewWindowToShow(window) == window)
            continue;

        addOverviewWindow(window);
        addPinnedFloatingWindow(window);
    }

}

void CScrollOverview::damage() {
    blockDamageReporting = true;
    g_pHyprRenderer->damageMonitor(pMonitor.lock());
    blockDamageReporting = false;
}

void CScrollOverview::requestInputFrame() {
    if (closing)
        return;

    const auto MONITOR = pMonitor.lock();
    if (!MONITOR)
        return;

    inputFramePending = true;
    MONITOR->scheduleFrame(Aquamarine::IOutput::AQ_SCHEDULE_CURSOR_MOVE);
}

void CScrollOverview::markBlurDirty() {
    overviewBlurDirty = true;
}

void CScrollOverview::markBackdropBlurDirty() {
    backdropBlurDirty  = true;
    backdropSharpDirty = true;
}

void CScrollOverview::onDamageReported() {
    return;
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

    const auto SCALE     = scale->value();
    const auto DRAGGED   = getOverviewWindowToShow(dragActiveWindow.lock());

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

    const auto SCALE     = scale->value();
    const auto DRAGGED   = getOverviewWindowToShow(dragActiveWindow.lock());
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

    for (const auto LAYER :
         {ZWLR_LAYER_SHELL_V1_LAYER_BACKGROUND, ZWLR_LAYER_SHELL_V1_LAYER_BOTTOM, ZWLR_LAYER_SHELL_V1_LAYER_TOP, ZWLR_LAYER_SHELL_V1_LAYER_OVERLAY}) {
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
    if (g_pointerGrabOverview && g_pointerGrabOverview->dragActiveWindow &&
        window == getOverviewWindowToShow(g_pointerGrabOverview->dragActiveWindow.lock()))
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

    auto layerOwner = Desktop::View::CLayerSurface::fromView(view);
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
    if (g_pointerGrabOverview && g_pointerGrabOverview->dragActiveWindow &&
        window == getOverviewWindowToShow(g_pointerGrabOverview->dragActiveWindow.lock())) {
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

    const auto SELECTEDWORKSPACE =
        viewportCurrentWorkspace < images.size() && images[viewportCurrentWorkspace] ? images[viewportCurrentWorkspace]->pWorkspace : PHLWORKSPACE{};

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
        *scale = 1.F;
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
    *scale = ScrollOverview::Config::getCanvasInitialZoom();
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

void CScrollOverview::render() {
    const auto MONITOR = pMonitor.lock();
    if (!MONITOR)
        return;


    SpatialOverview::BarrelShader::updateUniforms(distortionProgress());

    if (g_pointerGrabOverview && g_pointerGrabOverview != this && g_pointerGrabOverview->dragActiveWindow && isOverviewPointerOnMonitor(MONITOR))
        lastMousePosLocal = getOverviewMousePosLocal(MONITOR);

    auto&      ctx                            = g_pHyprRenderer->context();
    const bool PREVBLOCKSURFACEFEEDBACK       = ctx.m_blockSurfaceFeedback;
    ctx.m_blockSurfaceFeedback                = true;
    auto restoreSurfaceFeedback               = Hyprutils::Utils::CScopeGuard([&ctx, PREVBLOCKSURFACEFEEDBACK] { ctx.m_blockSurfaceFeedback = PREVBLOCKSURFACEFEEDBACK; });

    const auto NOW       = Time::steadyNow();
    const auto SCALE     = scale->value();

    const auto VIEWOFFSET = viewOffset->value();
    if (!overviewBlurStateValid || std::abs(lastOverviewBlurScale - SCALE) > 0.001F || lastOverviewBlurViewOffset.distanceSq(VIEWOFFSET) > 0.001F) {
        markBlurDirty();
        overviewBlurStateValid     = true;
        lastOverviewBlurScale      = SCALE;
        lastOverviewBlurViewOffset = VIEWOFFSET;
    }

    const auto WALLPAPERMODE = ScrollOverview::Config::getWallpaperMode();

    const float BLURALPHA = ScrollOverview::Config::getBlur() ? ScrollOverview::Config::getBlurStrength() * overviewProgress() : 0.F;
    if (BLURALPHA > 0.001F && WALLPAPERMODE != 1)
        updateBackdropBlurCache(MONITOR, WALLPAPERMODE, NOW);

    // While the canvas opens and closes, blend the cached blurred wallpaper over that sharp source
    // using the same progress that drives zoom, grid, and distortion.
    const auto BACKDROP = WALLPAPERMODE == 1 ? SBackdropTransform{} : canvasBackdropTransform(MONITOR, SCALE);
    if (BACKDROP.active && updateBackdropSharpCache(MONITOR, NOW)) {
        OverviewRender::flushPass(MONITOR);
        g_pHyprRenderer->draw(ctx, CClearPassElement::SClearData{CHyprColor{0.F, 0.F, 0.F, 1.F}}, {});
        renderBackdropTiled(MONITOR, backdropSharpFB->getTexture(), 1.F, BACKDROP);
    } else if (WALLPAPERMODE == 0 || WALLPAPERMODE == 2) {
        renderGlobalWallpaper(MONITOR, NOW);
        OverviewRender::flushPass(MONITOR);
    } else {
        g_pHyprRenderer->draw(ctx, CClearPassElement::SClearData{CHyprColor{0.F, 0.F, 0.F, 1.F}}, {});
        OverviewRender::flushPass(MONITOR);
    }

    if (BLURALPHA > 0.001F && backdropBlurFB && backdropBlurFB->isAllocated() && backdropBlurFB->getTexture())
        renderBackdropBlurCache(MONITOR, BLURALPHA, BACKDROP);

    Event::bus()->m_events.render.stage.emit(Event::SRenderStageEvent{.stage = RENDER_POST_WALLPAPER, .monitor = MONITOR, .context = std::ref(ctx)});

    renderCanvasBackgroundDim(MONITOR);
    renderCanvasGrid(MONITOR, SCALE);
    OverviewRender::flushPass(MONITOR);
    renderCanvasDesktopScene(MONITOR, SCALE, NOW);
    renderNavigatorReticle(MONITOR, NOW);
    renderDraggedWindow(MONITOR, SCALE, NOW);
    renderCanvasViewport(MONITOR, SCALE);
    renderCanvasMinimap(MONITOR);
    renderChromeLayers(MONITOR, NOW);
    renderNavigatorHud(MONITOR);
    SpatialOverview::Hud::endFrame();
    sendOverviewFrameCallbacks(NOW);
    if (canvasPopupFading())
        schedulePopupFadeFrame();
    if (minimapShown)
        damage();
    canvasResyncX11Windows();
    return;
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

    (*scale)    = ScrollOverview::Config::getCanvasInitialZoom();
    *transitionProgress = 1.F;
    m_isSwiping = false;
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

    (*scale)    = ScrollOverview::Config::getCanvasInitialZoom();
    *transitionProgress = 1.F;
    m_isSwiping = false;
}


static int saveCanvasMemory(void*) {
    if (scrollOverviews().empty() || !ScrollOverview::Config::getCanvasRememberLayout())
        return 0;

    std::vector<SpatialOverview::Memory::SWindowPlacement> placements;
    std::unordered_set<const void*>                        visited;
    for (const auto& windowRef : Desktop::windowState()->windows()) {
        const auto WINDOW = getOverviewWindowToShow(windowRef);
        if (!shouldShowOverviewWindow(WINDOW) || windowIsPinned(WINDOW) || !WINDOW->layoutTarget() || !WINDOW->layoutTarget()->floating() ||
            !visited.emplace(WINDOW.get()).second)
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

Vector2D CScrollOverview::restingCameraOffset() const {
    return viewOffset ? viewOffset->goal() : Vector2D{};
}

void CScrollOverview::warpCameraOffset(const Vector2D& offset) {
    if (viewOffset) {
        viewOffset->setValueAndWarp(offset);
        *viewOffset = offset;
    }
}

CBox CScrollOverview::currentCanvasViewportWorld() const {
    const auto MONITOR = pMonitor.lock();
    if (!MONITOR)
        return {};

    const float ZOOM = std::max(scale->value(), 0.01F);
    const auto  CENTER = MONITOR->m_size / 2.F;
    return CBox{MONITOR->m_position + viewOffset->value() + CENTER - CENTER * (1.F / ZOOM), MONITOR->m_size * (1.F / ZOOM)};
}

bool CScrollOverview::showsNavigatorHud() const {
    return !closing && SpatialOverview::Navigator::isOpen() && !SpatialOverview::Navigator::state().waiting && ScrollOverview::Config::getNavigatorEnabled() &&
        activeScrollOverview().get() == static_cast<const IOverview*>(this);
}

bool CScrollOverview::navigatorOwnsPointer() const {
    return ScrollOverview::Config::getNavigatorPointer();
}

Vector2D CScrollOverview::canvasCameraOffsetFor(const PHLWINDOW& window, float zoom, bool navigating) const {
    const auto MONITOR = pMonitor.lock();
    if (!MONITOR || !window)
        return viewOffset->goal();

    const auto BOX    = window->geometricBox(Desktop::View::IGeometric::GEOMETRIC_CURRENT);
    auto       target = BOX.middle();
    if (navigating) {
        // Keep the selection clear of the search palette above it.
        if (showsNavigatorHud())
            target.y -= (SpatialOverview::Hud::selectionFocusY(MONITOR->m_size) - MONITOR->m_size.y * 0.5) / std::max(zoom, 0.01F);
    } else {
        // At 100% an oversized window keeps its top-left corner on screen,
        // where title bars, tabs and menus live.
        if (BOX.width > MONITOR->m_size.x)
            target.x = BOX.x + MONITOR->m_size.x * 0.5;
        if (BOX.height > MONITOR->m_size.y)
            target.y = BOX.y + MONITOR->m_size.y * 0.5;
    }
    return target - MONITOR->m_position - MONITOR->m_size * 0.5F;
}

// With navigator.pointer off, what is under the pointer decides: scrolling over
// a window is for its app, over empty canvas it zooms or pans. One continuous
// scroll keeps its meaning, even if a window slides under the pointer.
bool CScrollOverview::canvasTakesScroll() {
    const auto NOW = Time::steadyNow();
    if (NOW - lastCanvasScroll > std::chrono::milliseconds(250))
        canvasOwnsScroll = !windowAtOverviewPoint(getOverviewMousePosLocal(pMonitor.lock()));
    lastCanvasScroll = NOW;
    return canvasOwnsScroll;
}

void CScrollOverview::followNavigatorSelection() {
    if (const auto WINDOW = SpatialOverview::Navigator::selectedWindow())
        followCanvasWindow(WINDOW, true, true);
    damage();
}

// Opens the search bar. From then on keys go to it instead of to the focused
// window, until a window is picked or Escape puts everything back.
bool CScrollOverview::openNavigator(const std::string& query) {
    if (closing)
        return false;

    if (!SpatialOverview::Navigator::isOpen()) {
        beginNavigatorSession();
        rememberCamera();
    }
    if (!SpatialOverview::Navigator::isOpen())
        return false;

    if (!query.empty()) {
        SpatialOverview::Navigator::clearQuery();
        SpatialOverview::Navigator::appendText(query);
        SpatialOverview::Navigator::rebuildResults(true);
        followNavigatorSelection();
    }
    damage();
    return true;
}

// Where Escape goes back to.
void CScrollOverview::rememberCamera() {
    returnCamera = {.offset = viewOffset->goal(), .zoom = scale->goal()};
}

void CScrollOverview::endSearch() {
    SpatialOverview::Navigator::end();
    returnCamera.reset();
    leaveNavigatorPointer();
    damage();
}

bool CScrollOverview::switchWindow(int direction) {
    namespace Navigator = SpatialOverview::Navigator;
    if (closing || !ScrollOverview::Config::getNavigatorEnabled())
        return false;

    if (!Navigator::isOpen()) {
        if (!altHeld()) {
            // Invoked from a script or a non-Alt binding: nothing will ever
            // be released, so show the recent list and let the user choose.
            if (!openNavigator())
                return false;
            Navigator::state().listRevealed = true;
            Navigator::moveSelection(direction);
            followNavigatorSelection();
            return true;
        }

        Navigator::begin(getOverviewWindowToShow(Desktop::focusState()->window()));
        rememberCamera();
        Navigator::state().waiting      = true;
        Navigator::state().switcher     = true;
        Navigator::state().listRevealed = true;
        if (!g_switcherTimer && g_pCompositor)
            g_switcherTimer = wl_event_loop_add_timer(g_pCompositor->m_wlEventLoop, switcherTimerCallback, nullptr);
        if (g_switcherTimer)
            wl_event_source_timer_update(g_switcherTimer, SWITCHER_REVEAL_MS);
    }

    Navigator::moveSelection(direction);
    if (!Navigator::state().waiting)
        followNavigatorSelection();
    damage();
    return true;
}

void CScrollOverview::revealSwitcher() {
    namespace Navigator = SpatialOverview::Navigator;
    if (!Navigator::isOpen() || !Navigator::state().waiting)
        return;
    Navigator::state().waiting = false;
    for (const auto& window : Desktop::windowState()->windows())
        SpatialOverview::Icons::resolve(getOverviewWindowToShow(window));
    Navigator::touch();
    followNavigatorSelection();
}

void CScrollOverview::finishSwitcher(bool cancel) {
    namespace Navigator = SpatialOverview::Navigator;
    if (g_switcherTimer)
        wl_event_source_timer_update(g_switcherTimer, 0);
    if (!Navigator::isOpen() || !Navigator::state().switcher)
        return;

    if (cancel)
        revertAllNavigation();
    else if (const auto WINDOW = Navigator::selectedWindow())
        landOnWindow(WINDOW);
    else
        endSearch();
}

// Pick a window: on top, focused and in view. The zoom stays as it is.
void CScrollOverview::landOnWindow(PHLWINDOW window) {
    syncAnimationConfig();
    window = getOverviewWindowToShow(window);
    if (!pMonitor || closing)
        return;
    if (auto* other = otherCanvasOf(window); other && !windowIsPinned(window)) {
        other->landOnWindow(window);
        return;
    }

    const bool SEARCHING = SpatialOverview::Navigator::isOpen();
    if (shouldShowOverviewWindow(window) && !windowIsPinned(window)) {
        Desktop::windowState()->raise(window);
        selectOverviewWindow(window, SEARCHING);
        if (SEARCHING) {
            followCanvasWindow(window, true, true);
            SpatialOverview::Navigator::noteFocus(window, true);
        }
    }
    if (SEARCHING)
        endSearch();
    damage();
}

void CScrollOverview::summonWindow(PHLWINDOW window) {
    const auto MONITOR = pMonitor.lock();
    window             = getOverviewWindowToShow(window);
    if (otherCanvasOf(window))
        moveCanvasWindowHome(window, MONITOR ? MONITOR->m_activeWorkspace : nullptr);
    if (!MONITOR || closing || !shouldShowOverviewWindow(window) || windowIsPinned(window) || !window->layoutTarget())
        return;

    checkpointCanvas();
    if (!window->layoutTarget()->floating() && !setCanvasFloating(window, true))
        return;
    const auto TARGET = window->layoutTarget();
    if (!TARGET)
        return;

    // The window travels to the middle of the view the search started from,
    // and the camera returns there to meet it.
    const Vector2D ORIGIN = returnCamera ? returnCamera->offset : viewOffset->goal();
    const auto     CENTER = MONITOR->m_position + ORIGIN + MONITOR->m_size * 0.5F;
    auto           BOX    = TARGET->position();
    BOX.x                 = CENTER.x - BOX.width * 0.5;
    BOX.y                 = CENTER.y - BOX.height * 0.5;
    BOX                   = snapCanvasWindowBox(BOX, MONITOR);
    TARGET->rememberFloatingSize(BOX.size());
    TARGET->setPositionGlobal(BOX);
    TARGET->damageEntire();
    Desktop::windowState()->raise(window);

    selectOverviewWindow(window, true);

    *viewOffset = ORIGIN;
    if (returnCamera)
        *scale = returnCamera->zoom;
    SpatialOverview::Navigator::noteFocus(window, true);
    endSearch();
    ensureCanvasKeyboardFocus(window);
    redrawAll();
    markBlurDirty();
    noteCanvasLayoutChanged();
    damage();
}

void CScrollOverview::revertAllNavigation() {
    const auto MONITOR = pMonitor.lock();
    const auto RETURN  = getOverviewWindowToShow(SpatialOverview::Navigator::state().returnWindow.lock());

    if (::shouldShowOverviewWindow(RETURN) && Desktop::focusState()->window() != RETURN) {
        ++g_canvasInternalFocusDepth;
        auto restoreInternalFocusDepth = Hyprutils::Utils::CScopeGuard([] { --g_canvasInternalFocusDepth; });
        Desktop::focusState()->fullWindowFocus(RETURN, Desktop::FOCUS_REASON_KEYBIND);
        closeOnWindow = RETURN;
        if (MONITOR && Desktop::focusState()->monitor() != MONITOR)
            Desktop::focusState()->rawMonitorFocus(MONITOR);
    }

    if (returnCamera) {
        *viewOffset = returnCamera->offset;
        *scale      = returnCamera->zoom;
    }
    endSearch();
}

void CScrollOverview::fitAllWindows() {
    const auto MONITOR = pMonitor.lock();
    if (!MONITOR || closing)
        return;

    // With a search running, "everything" means everything that matches.
    std::optional<CBox>             bounds;
    std::unordered_set<const void*> visited;
    for (const auto& windowRef : Desktop::windowState()->windows()) {
        const auto WINDOW = getOverviewWindowToShow(windowRef);
        if (!shouldShowOverviewWindow(WINDOW) || windowIsPinned(WINDOW) || !visited.emplace(WINDOW.get()).second || !SpatialOverview::Navigator::isMatch(WINDOW))
            continue;
        const auto BOX = WINDOW->geometricBox(Desktop::View::IGeometric::GEOMETRIC_CURRENT);
        if (!bounds)
            bounds = BOX;
        else {
            const double LEFT   = std::min(bounds->x, BOX.x);
            const double TOP    = std::min(bounds->y, BOX.y);
            const double RIGHT  = std::max(bounds->x + bounds->width, BOX.x + BOX.width);
            const double BOTTOM = std::max(bounds->y + bounds->height, BOX.y + BOX.height);
            bounds              = CBox{LEFT, TOP, RIGHT - LEFT, BOTTOM - TOP};
        }
    }
    if (!bounds || bounds->empty())
        return;


    const bool  HUD       = showsNavigatorHud();
    const float USABLEH   = MONITOR->m_size.y * (HUD ? 0.74F : 0.9F);
    const float ZOOM      = std::clamp(std::min(sc<float>(MONITOR->m_size.x * 0.9F / bounds->width), sc<float>(USABLEH / bounds->height)),
                                       ScrollOverview::Config::getCanvasMinZoom(), std::min(0.9F, ScrollOverview::Config::getCanvasMaxZoom()));
    auto        target    = bounds->middle();
    if (HUD)
        target.y -= (SpatialOverview::Hud::selectionFocusY(MONITOR->m_size) - MONITOR->m_size.y * 0.5) / ZOOM;
    *viewOffset = target - MONITOR->m_position - MONITOR->m_size * 0.5F;
    *scale      = ZOOM;
    markBlurDirty();
    damage();
}

void CScrollOverview::panCamera(const Vector2D& direction) {
    const auto MONITOR = pMonitor.lock();
    if (!MONITOR)
        return;
    const float ZOOM = std::max(scale->goal(), 0.01F);
    *viewOffset      = viewOffset->goal() + Vector2D{direction.x * MONITOR->m_size.x, direction.y * MONITOR->m_size.y} * (0.22F / ZOOM);
    markCanvasCameraActive(MONITOR);
    markBlurDirty();
    damage();
}

void CScrollOverview::zoomCameraBy(float factor) {
    const auto MONITOR = pMonitor.lock();
    if (!MONITOR)
        return;
    const float ZOOM = std::clamp(scale->goal() * factor, ScrollOverview::Config::getCanvasMinZoom(), ScrollOverview::Config::getCanvasMaxZoom());
    *scale           = ZOOM;
    markBlurDirty();
    damage();
}

bool CScrollOverview::nudgeWindow(PHLWINDOW window, const Vector2D& direction, bool checkpoint) {
    const auto MONITOR = pMonitor.lock();
    window             = getOverviewWindowToShow(window);
    const auto TARGET  = window ? window->layoutTarget() : nullptr;
    if (!MONITOR || !shouldShowOverviewWindow(window) || !TARGET || !TARGET->floating())
        return false;

    if (checkpoint)
        checkpointCanvas();
    const float STEP = std::max(8, ScrollOverview::Config::getCanvasGridSize());
    auto        BOX  = TARGET->position();
    BOX.translate(direction * STEP);
    TARGET->setPositionGlobal(BOX);
    TARGET->warpPositionSize();
    TARGET->damageEntire();

    // Only chase the window once it starts to leave the view; otherwise the
    // world would appear to slide under a window that stands still.
    auto VIEW = currentCanvasViewportWorld();
    VIEW.expand(-STEP);
    if (!VIEW.containsPoint(BOX.middle()))
        *viewOffset = viewOffset->goal() + direction * STEP;
    markBlurDirty();
    noteCanvasLayoutChanged();
    damage();
    return true;
}

bool CScrollOverview::handleNavigatorKey(const IKeyboard::SKeyEvent& event, uint32_t keysym, Input::ModifierMask mods) {
    namespace Navigator = SpatialOverview::Navigator;

    if (event.state != WL_KEYBOARD_KEY_STATE_PRESSED)
        return false;
    if (Navigator::isOpen() && Navigator::state().waiting) {
        // The switcher has not surfaced yet; only Escape means anything.
        if (keysym != XKB_KEY_Escape)
            return false;
        finishSwitcher(true);
        Navigator::markConsumed(event.keycode);
        return true;
    }
    if (event.state != WL_KEYBOARD_KEY_STATE_PRESSED || !Navigator::isOpen() || !ScrollOverview::Config::getNavigatorEnabled())
        return false;
    if (isModifierKeysym(keysym))
        return false;

    Navigator::stopRepeat();
    // Super chords stay with Hyprland, so the canvas toggle, window
    // management and launcher bindings keep working while searching.
    if (mods & Input::HL_MODIFIER_META)
        return false;

    const bool TEXTINPUT = !(mods & (Input::HL_MODIFIER_CTRL | Input::HL_MODIFIER_ALT));
    const auto TEXT      = TEXTINPUT ? navigatorKeyText(event) : std::string{};
    if (!navigatorKeyAction(keysym, mods, TEXT, false)) {
        if (navigatorPassesThrough(keysym, mods) || !Navigator::isOpen())
            return false;
        Navigator::markConsumed(event.keycode);
        return true;
    }

    Navigator::markConsumed(event.keycode);

    const bool REPEATS = keysym != XKB_KEY_Escape && keysym != XKB_KEY_Return && keysym != XKB_KEY_KP_Enter && keysym != XKB_KEY_F1 &&
        !((mods & Input::HL_MODIFIER_CTRL) && (keysym == XKB_KEY_a || keysym == XKB_KEY_A || keysym == XKB_KEY_0 || keysym == XKB_KEY_f || keysym == XKB_KEY_F ||
                                         keysym == XKB_KEY_z || keysym == XKB_KEY_Z || keysym == XKB_KEY_y || keysym == XKB_KEY_Y || keysym == XKB_KEY_slash));
    if (REPEATS) {
        const auto KEYBOARD = g_pSeatManager->m_keyboard.lock();
        Navigator::startRepeat({.keycode = event.keycode, .keysym = keysym, .mods = mods, .text = TEXT}, KEYBOARD ? KEYBOARD->m_repeatDelay : 600,
                               KEYBOARD ? KEYBOARD->m_repeatRate : 25, [](const Navigator::SRepeatKey& key) {
                                   // A release can be lost to a panel grabbing focus; never
                                   // keep repeating a key nobody is holding.
                                   auto* canvas = activeCanvasOverview();
                                   if (!keyStillHeld(key.keycode) || sessionLocked() || !canvas ||
                                       !canvas->navigatorKeyAction(key.keysym, key.mods, key.text, true))
                                       Navigator::stopRepeat();
                               });
    }
    return true;
}

bool CScrollOverview::tunerKeyAction(uint32_t keysym, Input::ModifierMask mods, const std::string& text) {
    namespace Navigator = SpatialOverview::Navigator;
    auto&      STATE = Navigator::state();
    const bool CTRL{mods & Input::HL_MODIFIER_CTRL};
    const bool SHIFT{mods & Input::HL_MODIFIER_SHIFT};

    const auto selected = [&]() -> const SpatialOverview::Tuning::SParam* {
        if (STATE.tunerResults.empty())
            return nullptr;
        return &SpatialOverview::Tuning::params()[STATE.tunerResults[std::clamp(STATE.tunerSelected, 0, sc<int>(STATE.tunerResults.size()) - 1)]];
    };
    // Settings reach every output (the lens, the grid, the wallpaper), so
    // every canvas redraws.
    const auto redraw = [&](bool changed) {
        if (changed) {
            for (const auto& overview : scrollOverviews())
                overview->damage();
            // The zoomed-out level is seen best by going there.
            if (const auto* PARAM = selected(); PARAM && std::string_view{PARAM->key} == "canvas:initial_zoom") {
                *scale = sc<float>(SpatialOverview::Tuning::number("canvas:initial_zoom"));
                markBlurDirty();
            }
        }
        damage();
        return true;
    };
    const double STEPS = CTRL ? 10.0 : SHIFT ? 0.1 : 1.0;

    switch (keysym) {
        case XKB_KEY_Up:
        case XKB_KEY_KP_Up:
        case XKB_KEY_ISO_Left_Tab: return redraw(Navigator::tunerMove(-1)) || true;
        case XKB_KEY_Down:
        case XKB_KEY_KP_Down: return redraw(Navigator::tunerMove(1)) || true;
        case XKB_KEY_Tab: return redraw(Navigator::tunerMove(SHIFT ? -1 : 1)) || true;
        case XKB_KEY_Page_Up: return redraw(Navigator::tunerMove(-Navigator::TUNER_ROWS)) || true;
        case XKB_KEY_Page_Down: return redraw(Navigator::tunerMove(Navigator::TUNER_ROWS)) || true;
        case XKB_KEY_Home: return redraw(Navigator::tunerMove(-STATE.tunerSelected)) || true;
        case XKB_KEY_End: return redraw(Navigator::tunerMove(sc<int>(STATE.tunerResults.size()) - 1 - STATE.tunerSelected)) || true;
        case XKB_KEY_Left:
        case XKB_KEY_KP_Left: return redraw(Navigator::tunerAdjust(-STEPS));
        case XKB_KEY_Right:
        case XKB_KEY_KP_Right: return redraw(Navigator::tunerAdjust(STEPS));
        case XKB_KEY_Delete:
        case XKB_KEY_KP_Delete: return redraw(Navigator::tunerRevert());
        case XKB_KEY_Return:
        case XKB_KEY_KP_Enter: {
            // Switches flip and choices cycle; on anything else Enter is done.
            const auto* PARAM = selected();
            const bool  BOOL  = PARAM && PARAM->kind == SpatialOverview::Tuning::EKind::BOOL;
            if (PARAM && (BOOL || !PARAM->choices.empty()))
                return redraw(Navigator::tunerAdjust(BOOL && SpatialOverview::Tuning::get(*PARAM) >= 0.5 ? -1.0 : 1.0));
            Navigator::closeTuner();
            return redraw(false);
        }
        case XKB_KEY_Escape:
            if (Navigator::tunerClear())
                return redraw(false);
            Navigator::closeTuner();
            return redraw(false);
        case XKB_KEY_BackSpace:
            if (CTRL)
                return redraw(Navigator::tunerClear()) || true;
            return redraw(Navigator::tunerPop()) || true;
        default: break;
    }
    if (CTRL && (keysym == XKB_KEY_u || keysym == XKB_KEY_U || keysym == XKB_KEY_w || keysym == XKB_KEY_W))
        return redraw(Navigator::tunerClear()) || true;
    if (!CTRL && !text.empty() && std::ranges::none_of(text, [](unsigned char c) { return c < 0x20 || c == 0x7F; }))
        return redraw(Navigator::tunerAppend(text)) || true;
    return false;
}

bool CScrollOverview::navigatorKeyAction(uint32_t keysym, Input::ModifierMask mods, const std::string& text, bool repeat) {
    namespace Navigator = SpatialOverview::Navigator;
    if (!Navigator::isOpen() || closing)
        return false;

    auto&      STATE = Navigator::state();
    const bool CTRL{mods & Input::HL_MODIFIER_CTRL};
    const bool SHIFT{mods & Input::HL_MODIFIER_SHIFT};
    const bool ALT{mods & Input::HL_MODIFIER_ALT};

    const auto queryEdited = [&](bool changed) {
        if (!changed)
            return;
        // Clearing the query keeps whatever is selected; a real query
        // always jumps to its best hit.
        if (Navigator::queryActive()) {
            Navigator::rebuildResults(true);
            followNavigatorSelection();
        } else
            Navigator::rebuildResults(false);
        damage();
    };
    const auto selectionMoved = [&](int delta) {
        if (Navigator::moveSelection(delta))
            followNavigatorSelection();
        damage();
        return true;
    };
    const auto direction = [](uint32_t key) -> std::optional<std::pair<std::string, Vector2D>> {
        switch (key) {
            case XKB_KEY_Left:
            case XKB_KEY_KP_Left: return std::pair<std::string, Vector2D>{"left", {-1, 0}};
            case XKB_KEY_Right:
            case XKB_KEY_KP_Right: return std::pair<std::string, Vector2D>{"right", {1, 0}};
            case XKB_KEY_Up:
            case XKB_KEY_KP_Up: return std::pair<std::string, Vector2D>{"up", {0, -1}};
            case XKB_KEY_Down:
            case XKB_KEY_KP_Down: return std::pair<std::string, Vector2D>{"down", {0, 1}};
            default: return std::nullopt;
        }
    };

    if (keysym == XKB_KEY_Escape && STATE.switcher && !CTRL) {
        finishSwitcher(true);
        return true;
    }

    // Ctrl+, opens the live tuner (the usual settings chord); in it the keys
    // pick and adjust settings instead of windows.
    if (CTRL && !ALT && !STATE.switcher && (keysym == XKB_KEY_comma || keysym == XKB_KEY_less)) {
        if (repeat)
            return true;
        if (STATE.tuner)
            Navigator::closeTuner();
        else
            Navigator::openTuner();
        damage();
        return true;
    }
    if (STATE.tuner)
        return tunerKeyAction(keysym, mods, text);

    if (ALT && !CTRL)
        return false;

    if (const auto DIRECTION = direction(keysym)) {
        const auto FOCUSED = getOverviewWindowToShow(Desktop::focusState()->window());
        if (SHIFT && !CTRL) {
            nudgeWindow(FOCUSED, DIRECTION->second, !repeat);
            return true;
        }
        if (CTRL && !SHIFT) {
            panCamera(DIRECTION->second);
            return true;
        }
        if (CTRL || SHIFT)
            return false;
        if (Navigator::listVisible() && (keysym == XKB_KEY_Up || keysym == XKB_KEY_KP_Up || keysym == XKB_KEY_Down || keysym == XKB_KEY_KP_Down))
            return selectionMoved(DIRECTION->second.y < 0 ? -1 : 1);
        if (moveSelection(DIRECTION->first))
            Navigator::selectWindow(Desktop::focusState()->window());
        damage();
        return true;
    }

    switch (keysym) {
        case XKB_KEY_Escape:
            if (CTRL)
                return false;
            if (STATE.helpOpen) {
                STATE.helpOpen = false;
                Navigator::touch();
                damage();
                return true;
            }
            if (Navigator::clearQuery()) {
                queryEdited(true);
                return true;
            }
            if (STATE.listRevealed) {
                STATE.listRevealed = false;
                Navigator::touch();
                damage();
                return true;
            }
            revertAllNavigation();
            return true;
        case XKB_KEY_Return:
        case XKB_KEY_KP_Enter: {
            if (CTRL)
                return false;
            if (Navigator::queryActive() && STATE.results.empty())
                return true;
            auto WINDOW = Navigator::selectedWindow();
            if (!WINDOW || (!Navigator::queryActive() && !STATE.listRevealed))
                WINDOW = getOverviewWindowToShow(Desktop::focusState()->window());
            if (SHIFT)
                summonWindow(WINDOW);
            else
                landOnWindow(WINDOW);
            return true;
        }
        case XKB_KEY_Tab:
        case XKB_KEY_ISO_Left_Tab:
            if (CTRL)
                return false;
            return selectionMoved(SHIFT || keysym == XKB_KEY_ISO_Left_Tab ? -1 : 1);
        case XKB_KEY_F1:
            STATE.helpOpen = !STATE.helpOpen;
            Navigator::touch();
            damage();
            return true;
        case XKB_KEY_BackSpace:
            queryEdited(CTRL ? Navigator::popWord() : Navigator::popChar());
            return true;
        default: break;
    }

    if (CTRL) {
        switch (keysym) {
            case XKB_KEY_u:
            case XKB_KEY_U: queryEdited(Navigator::clearQuery()); return true;
            case XKB_KEY_w:
            case XKB_KEY_W: queryEdited(Navigator::popWord()); return true;
            case XKB_KEY_n:
            case XKB_KEY_N:
            case XKB_KEY_j:
            case XKB_KEY_J: return selectionMoved(1);
            case XKB_KEY_p:
            case XKB_KEY_P:
            case XKB_KEY_k:
            case XKB_KEY_K: return selectionMoved(-1);
            case XKB_KEY_plus:
            case XKB_KEY_equal:
            case XKB_KEY_KP_Add: zoomCameraBy(1.25F); return true;
            case XKB_KEY_minus:
            case XKB_KEY_underscore:
            case XKB_KEY_KP_Subtract: zoomCameraBy(0.8F); return true;
            case XKB_KEY_0:
            case XKB_KEY_KP_0:
            case XKB_KEY_KP_Insert: fitAllWindows(); return true;
            case XKB_KEY_f:
            case XKB_KEY_F: flightDeckAction("frame"); return true;
            case XKB_KEY_a:
            case XKB_KEY_A:
                if (arrangeCanvasWindows())
                    Navigator::showNotice(std::format("Tidied {} windows  ·  ⌃Z undoes", Navigator::candidateCount()));
                damage();
                return true;
            case XKB_KEY_z:
            case XKB_KEY_Z:
                if (SHIFT ? canvasRedo() : flightDeckAction("undo"))
                    Navigator::showNotice(SHIFT ? "Redone" : "Undone  ·  ⌃⇧Z redoes");
                else
                    Navigator::showNotice(SHIFT ? "Nothing to redo" : "Nothing to undo");
                damage();
                return true;
            case XKB_KEY_y:
            case XKB_KEY_Y:
                Navigator::showNotice(canvasRedo() ? "Redone" : "Nothing to redo");
                damage();
                return true;
            case XKB_KEY_slash:
            case XKB_KEY_question:
                STATE.helpOpen = !STATE.helpOpen;
                Navigator::touch();
                damage();
                return true;
            default: break;
        }
        if (keysym >= XKB_KEY_1 && keysym <= XKB_KEY_9) {
            const size_t INDEX = sc<size_t>(STATE.listOffset) + (keysym - XKB_KEY_1);
            if (INDEX < STATE.results.size())
                landOnWindow(STATE.results[INDEX].window.lock());
            return true;
        }
        return false;
    }

    if (!text.empty()) {
        queryEdited(Navigator::appendText(text));
        return true;
    }
    return false;
}

// A click on the minimap centres the camera there.
bool CScrollOverview::jumpCanvasMinimap(const Vector2D& rawLocal) {
    const auto MONITOR = pMonitor.lock();
    if (!MONITOR || !minimapShown)
        return false;

    const float ZOOM = std::max(scale->value(), 0.01F);
    const auto CENTERLOGICAL = MONITOR->m_size / 2.F;
    const CBox VIEWPORTWORLD{MONITOR->m_position + viewOffset->value() + CENTERLOGICAL - CENTERLOGICAL * (1.F / ZOOM), MONITOR->m_size * (1.F / ZOOM)};
    std::optional<CBox> worldBounds;
    const auto includeWorldBox = [&worldBounds](const CBox& box) {
        if (box.empty())
            return;
        if (!worldBounds) {
            worldBounds = box;
            return;
        }
        const float LEFT = std::min(sc<float>(worldBounds->x), sc<float>(box.x));
        const float TOP = std::min(sc<float>(worldBounds->y), sc<float>(box.y));
        const float RIGHT = std::max(sc<float>(worldBounds->x + worldBounds->width), sc<float>(box.x + box.width));
        const float BOTTOM = std::max(sc<float>(worldBounds->y + worldBounds->height), sc<float>(box.y + box.height));
        *worldBounds = CBox{LEFT, TOP, RIGHT - LEFT, BOTTOM - TOP};
    };
    includeWorldBox(VIEWPORTWORLD);
    std::unordered_set<const void*> visited;
    for (const auto& windowRef : Desktop::windowState()->windows()) {
        const auto WINDOW = getOverviewWindowToShow(windowRef);
        if (!shouldShowOverviewWindow(WINDOW) || windowIsPinned(WINDOW) || !visited.emplace(WINDOW.get()).second)
            continue;
        includeWorldBox(WINDOW->geometricBox(Desktop::View::IGeometric::GEOMETRIC_CURRENT));
    }
    if (!worldBounds)
        return false;

    worldBounds->expand(std::max(80.F, sc<float>(std::max(worldBounds->width, worldBounds->height)) * 0.06F));
    const float MONITORSCALE = std::max(MONITOR->m_scale, 0.01F);
    const float WIDTH = ScrollOverview::Config::getCanvasMinimapWidth() * MONITORSCALE;
    const float HEIGHT = ScrollOverview::Config::getCanvasMinimapHeight() * MONITORSCALE;
    const float MARGIN = ScrollOverview::Config::getCanvasMinimapMargin() * MONITORSCALE;
    const float INSET = 12.F * MONITORSCALE;
    const auto FULLSIZE = MONITOR->m_size * MONITORSCALE;
    const CBox PANEL{FULLSIZE.x - MARGIN - WIDTH, FULLSIZE.y - MARGIN - HEIGHT, WIDTH, HEIGHT};
    if (!PANEL.containsPoint(rawLocal) || canvasArrangeButtonBox().containsPoint(rawLocal))
        return false;

    const CBox CONTENT{PANEL.x + INSET, PANEL.y + INSET, std::max(1.F, sc<float>(PANEL.width - INSET * 2.F)), std::max(1.F, sc<float>(PANEL.height - INSET * 2.F))};
    const float FIT = std::min(sc<float>(CONTENT.width / std::max(worldBounds->width, 1.0)), sc<float>(CONTENT.height / std::max(worldBounds->height, 1.0)));
    const Vector2D DRAWORIGIN{CONTENT.x + (CONTENT.width - worldBounds->width * FIT) / 2.F, CONTENT.y + (CONTENT.height - worldBounds->height * FIT) / 2.F};
    const Vector2D WORLD = worldBounds->pos() + (rawLocal - DRAWORIGIN) * (1.F / std::max(FIT, 0.0001F));
    *viewOffset = WORLD - MONITOR->m_position - MONITOR->m_size / 2.F;
    markBlurDirty();
    damage();
    return true;
}

void CScrollOverview::updateNavigatorHover() {
    if (!navigatorOwnsPointer()) {
        if (navigatorHoverWindow) {
            navigatorHoverWindow.reset();
            damage();
        }
        setCanvasCursor("");
        return;
    }

    const auto MONITOR = pMonitor.lock();
    const auto RAW     = MONITOR ? (g_pInputManager->getMouseCoordsInternal() - MONITOR->m_position) * MONITOR->m_scale : Vector2D{};
    const bool OVERHUD = showsNavigatorHud() && SpatialOverview::Hud::paletteHit(RAW) != SpatialOverview::Hud::PALETTE_MISS;
    const auto WINDOW  = OVERHUD ? PHLWINDOW{} : canvasDesktopWindowAtPoint(lastMousePosLocal);
    if (WINDOW != navigatorHoverWindow.lock()) {
        navigatorHoverWindow = WINDOW;
        damage();
    }

    if (dragActiveWindow || scrollingPanPointerDown)
        setCanvasCursor("grabbing");
    else if (OVERHUD && SpatialOverview::Hud::paletteHit(RAW) >= 0)
        setCanvasCursor("pointer");
    else if (WINDOW)
        setCanvasCursor("pointer");
    else
        setCanvasCursor("left_ptr");
}

void CScrollOverview::leaveNavigatorPointer() {
    hoverFocusSettling   = true;
    hoverFocusSettleSeen = false;
    hoverFocusSettleWindow.reset();
    navigatorHoverWindow.reset();
    setCanvasCursor("");
}

// Empty: no override, the app under the pointer picks the cursor (a game's
// own, a text beam). The override is global, as is what the canvases last
// set (g_canvasCursorShape), so the canvas only sets one while it is using
// the pointer itself.
void CScrollOverview::setCanvasCursor(const std::string& shape) {
    if (shape == g_canvasCursorShape)
        return;
    g_canvasCursorShape = shape;
    if (shape.empty())
        Pointer::Cursor::overrideController->unsetOverride(Pointer::Cursor::CURSOR_OVERRIDE_SPECIAL_ACTION);
    else
        Pointer::Cursor::overrideController->setOverride(shape, Pointer::Cursor::CURSOR_OVERRIDE_SPECIAL_ACTION);
}

void CScrollOverview::renderNavigatorWindowOverlay(PHLMONITOR monitor, PHLWINDOW window, const CBox& windowBox) {
    namespace Navigator = SpatialOverview::Navigator;
    if (!monitor || !window || windowBox.empty() || !Navigator::isOpen())
        return;

    const float FADE = overviewProgress();
    if (FADE <= 0.01F)
        return;

    const float SCALE    = std::max(monitor->m_scale, 0.01F);
    const int   ROUNDING = std::max(0, sc<int>(std::round(ScrollOverview::Config::getValue<int>("decoration:rounding") * SCALE * scale->value())));
    const auto& THEME    = SpatialOverview::Hud::theme();
    const bool  MATCH    = Navigator::isMatch(window);
    const bool  FOCUSED  = getOverviewWindowToShow(Desktop::focusState()->window()) == window;
    const bool  HOVERED  = navigatorHoverWindow.lock() == window;

    if (!MATCH) {
        CRectPassElement::SRectData dim;
        dim.box           = windowBox.copy().round();
        dim.color         = CHyprColor{0.01F, 0.015F, 0.02F, ScrollOverview::Config::getNavigatorDimUnmatched() * FADE};
        dim.round         = ROUNDING;
        dim.roundingPower = 2.F;
        Render::IHyprRenderer::currentPass(g_pHyprRenderer->context()).add(makeUnique<CRectPassElement>(dim));
    } else if (Navigator::queryActive() && !FOCUSED) {
        CBorderPassElement::SBorderData border;
        border.box           = windowBox.copy().expand(1.F * SCALE).round();
        border.grad1         = Config::CGradientValueData{THEME.text};
        border.a             = 0.38F * FADE;
        border.borderSize    = std::max(1, sc<int>(std::round(1.25F * SCALE)));
        border.round         = ROUNDING + border.borderSize;
        border.outerRound    = border.round;
        border.roundingPower = 2.F;
        Render::IHyprRenderer::currentPass(g_pHyprRenderer->context()).add(makeUnique<CBorderPassElement>(border));
    }

    if (HOVERED && !FOCUSED) {
        CBorderPassElement::SBorderData border;
        border.box           = windowBox.copy().expand(2.F * SCALE).round();
        border.grad1         = Config::CGradientValueData{CHyprColor{1.F, 1.F, 1.F, 1.F}};
        border.a             = 0.42F * FADE;
        border.borderSize    = std::max(1, sc<int>(std::round(1.5F * SCALE)));
        border.round         = ROUNDING + border.borderSize * 2;
        border.outerRound    = border.round;
        border.roundingPower = 2.F;
        Render::IHyprRenderer::currentPass(g_pHyprRenderer->context()).add(makeUnique<CBorderPassElement>(border));
    }

    if (!ScrollOverview::Config::getNavigatorLabels())
        return;

    const auto LABEL = SpatialOverview::Hud::label(window, FOCUSED && MATCH, SCALE, sc<float>(windowBox.width) - 16.F * SCALE);
    if (!LABEL.texture || windowBox.height < LABEL.size.y + 16.F * SCALE)
        return;

    CTexPassElement::SRenderData data;
    data.tex = LABEL.texture;
    data.box = CBox{windowBox.x + 8.F * SCALE, windowBox.y + 8.F * SCALE, LABEL.size.x, LABEL.size.y}.round();
    data.a   = FADE * (MATCH ? 1.F : 0.4F);
    Render::IHyprRenderer::currentPass(g_pHyprRenderer->context()).add(makeUnique<CTexPassElement>(data));
}

void CScrollOverview::renderNavigatorReticle(PHLMONITOR monitor, const Time::steady_tp& now) {
    if (!monitor || !SpatialOverview::Navigator::isOpen())
        return;

    const float FADE   = overviewProgress();
    const auto  WINDOW = getOverviewWindowToShow(Desktop::focusState()->window());
    if (FADE <= 0.01F || !shouldShowOverviewWindow(WINDOW) || windowIsPinned(WINDOW) || !SpatialOverview::Navigator::isMatch(WINDOW))
        return;

    const auto BOX = canvasDesktopWindowBox(WINDOW);
    if (BOX.empty() || !overviewBoxIntersectsMonitor(BOX.copy().expand(16.F), monitor))
        return;

    // A crisp accent outline standing a few pixels off the window, like the
    // selected card in the palette.
    const float SCALE    = std::max(monitor->m_scale, 0.01F);
    const int   ROUNDING = std::max(0, sc<int>(std::round(ScrollOverview::Config::getValue<int>("decoration:rounding") * SCALE * scale->value())));
    const float GAP      = std::round(4.F * SCALE);

    CBorderPassElement::SBorderData border;
    border.box           = BOX.copy().expand(GAP).round();
    border.grad1         = Config::CGradientValueData{SpatialOverview::Hud::theme().accent};
    border.a             = FADE;
    border.borderSize    = std::max(2, sc<int>(std::round(2.F * SCALE)));
    border.round         = ROUNDING + sc<int>(GAP);
    border.outerRound    = border.round + border.borderSize;
    border.roundingPower = 2.F;
    Render::IHyprRenderer::currentPass(g_pHyprRenderer->context()).add(makeUnique<CBorderPassElement>(border));
}

void CScrollOverview::renderNavigatorHud(PHLMONITOR monitor) {
    if (!monitor || !showsNavigatorHud())
        return;

    const float PROGRESS = overviewProgress();
    if (PROGRESS <= 0.01F)
        return;

    const Vector2D ORIGINOFFSET = returnCamera ? returnCamera->offset : viewOffset->goal();
    const SpatialOverview::Hud::SPaletteView VIEW{
        .monitorSize = monitor->m_size,
        .scale       = monitor->m_scale,
        .zoom        = scale->goal(),
        .origin      = monitor->m_position + ORIGINOFFSET + monitor->m_size * 0.5F,
        .monitorName = monitor->m_name,
    };

    SP<Render::ITexture> texture;
    CBox                 box;
    if (!SpatialOverview::Hud::palette(VIEW, texture, box))
        return;
    SpatialOverview::Hud::SChrome chrome;
    SpatialOverview::Hud::chrome(VIEW, chrome);

    // Ease in with the zoom and settle downward into place.
    const float EASE = PROGRESS * PROGRESS * (3.F - 2.F * PROGRESS);
    box.y -= (1.F - EASE) * 18.F * monitor->m_scale;

    std::vector<SpatialOverview::BarrelShader::SHudRegion> regions;
    for (const auto& region : chrome.regions)
        regions.push_back({.screen = {sc<float>(region.screen.x), sc<float>(region.screen.y), sc<float>(region.screen.width), sc<float>(region.screen.height)},
                           .uv     = region.uv});
    if (SpatialOverview::BarrelShader::updateHud(texture, {sc<float>(box.x), sc<float>(box.y), sc<float>(box.width), sc<float>(box.height)}, EASE, chrome.texture,
                                                 regions))
        return;

    // Without the lens shader, draw the same layers into the frame.
    CTexPassElement::SRenderData data;
    data.tex = texture;
    data.box = box.round();
    data.a   = EASE;
    Render::IHyprRenderer::currentPass(g_pHyprRenderer->context()).add(makeUnique<CTexPassElement>(data));
    if (!chrome.texture)
        return;

    OverviewRender::flushPass(monitor);
    auto&      ctx        = g_pHyprRenderer->context();
    auto&      RENDERDATA = ctx.m_data;
    const auto PREVIOUSTL = RENDERDATA.primarySurfaceUVTopLeft;
    const auto PREVIOUSBR = RENDERDATA.primarySurfaceUVBottomRight;
    const CRegion DAMAGE{CBox{{}, monitor->m_transformedSize}};
    for (const auto& region : chrome.regions) {
        RENDERDATA.primarySurfaceUVTopLeft     = Vector2D{region.uv[0], region.uv[1]};
        RENDERDATA.primarySurfaceUVBottomRight = Vector2D{region.uv[0] + region.uv[2], region.uv[1] + region.uv[3]};
        g_pHyprRenderer->draw(ctx, CTexPassElement::SRenderData{.tex = chrome.texture, .box = region.screen, .a = EASE, .damage = DAMAGE, .allowCustomUV = true}, DAMAGE);
    }
    RENDERDATA.primarySurfaceUVTopLeft     = PREVIOUSTL;
    RENDERDATA.primarySurfaceUVBottomRight = PREVIOUSBR;
}

static std::vector<SCanvasSavedWindow> captureCanvasSnapshot() {
    std::vector<SCanvasSavedWindow> snapshot;
    for (const auto& w : Desktop::windowState()->windows())
        if (shouldShowOverviewWindow(w) && w->layoutTarget()) snapshot.push_back(saveCanvasWindow(w));
    return snapshot;
}

static void applyCanvasSnapshot(const std::vector<SCanvasSavedWindow>& snapshot) {
    g_canvasRestoring = true;
    for (const auto& saved : snapshot) {
        const auto w = saved.window.lock();
        if (!validMapped(w) || !w->layoutTarget()) continue;
        if (const auto ws = saved.workspace.lock(); ws) {
            moveCanvasWindowToWorkspace(w, ws);
            if (g_canvasNativeLayout.contains(w->metadata().stableID())) g_canvasNativeLayout.at(w->metadata().stableID()).workspace = ws;
        }
        const auto TARGET = w->layoutTarget(); // moving workspaces can replace it
        if (!TARGET) continue;
        TARGET->rememberFloatingSize(saved.box.size());
        TARGET->setPositionGlobal(saved.box); TARGET->warpPositionSize();
    }
    g_canvasRestoring = false;
}

void CScrollOverview::checkpointCanvas() {
    if (g_canvasRestoring) return;
    if (g_canvasUndo.size() >= 30) g_canvasUndo.erase(g_canvasUndo.begin());
    g_canvasUndo.push_back(captureCanvasSnapshot());
    g_canvasRedo.clear();
}

bool CScrollOverview::canvasRedo() {
    if (closing || g_canvasRedo.empty()) return false;
    auto snapshot = std::move(g_canvasRedo.back()); g_canvasRedo.pop_back();
    g_canvasUndo.push_back(captureCanvasSnapshot());
    applyCanvasSnapshot(snapshot);
    redrawAll(); noteCanvasLayoutChanged(); damage(); return true;
}

bool CScrollOverview::flightDeckAction(const std::string& action) {
    if (closing || !pMonitor) return false;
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
        if (!shouldShowOverviewWindow(w)) return false;
        const auto size = w->geometricBox(Desktop::View::IGeometric::GEOMETRIC_CURRENT).size();
        const float usable = showsNavigatorHud() ? 0.72F : 0.86F;
        const float zoom = std::min(m->m_size.x * 0.86 / std::max(1.0, size.x), m->m_size.y * usable / std::max(1.0, size.y));
        *scale = std::clamp(zoom, ScrollOverview::Config::getCanvasMinZoom(), ScrollOverview::Config::getCanvasMaxZoom());
        followCanvasWindow(w, true, true);
        return true;
    }
    if (action == "undo") {
        if (g_canvasUndo.empty()) return false;
        auto snapshot = std::move(g_canvasUndo.back()); g_canvasUndo.pop_back();
        g_canvasRedo.push_back(captureCanvasSnapshot());
        applyCanvasSnapshot(snapshot);
        redrawAll(); noteCanvasLayoutChanged(); damage(); return true;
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
        const auto DIRECTION = action.substr(action.find(' ') + 1);
        const Vector2D VECTOR = DIRECTION == "left" ? Vector2D{-1, 0} : DIRECTION == "right" ? Vector2D{1, 0} : DIRECTION == "up" ? Vector2D{0, -1} : Vector2D{0, 1};
        if (action.starts_with("pan ")) {
            panCamera(VECTOR);
            return true;
        }
        return nudgeWindow(Desktop::focusState()->window(), VECTOR, true);
    }
    if (action.starts_with("area ")) {
        int id=0; try { id=std::stoi(action.substr(5)); } catch (...) { return false; }
        const auto ws = State::workspaceState()->query().numbered(Workspace::SWorkspaceNumberedID{sc<uint32_t>(id)}).run();
        if (!ws || workspaceIsSpecial(ws)) return false;
        for (const auto& w : Desktop::windowState()->windows())
            if (shouldShowOverviewWindow(w) && w->m_workspace==ws) return followCanvasWindow(w,true,true);
        return false;
    }
    // The workspace keys do nothing on the canvas (and succeed, so bindings skip
    // their fallback).
    if (action.starts_with("go ") || action.starts_with("send "))
        return true;
    return false;
}
