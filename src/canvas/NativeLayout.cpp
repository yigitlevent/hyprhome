#include "canvas/Internal.hpp"

// Remembers how the windows were tiled before the canvas opened, and puts them
// back that way when it closes.

struct SCanvasTiling {
    PHLWORKSPACEREF workspace;
    SCanvasTile     root;
};

static std::vector<SCanvasTiling> g_canvasNativeTiling;

SCanvasSavedWindow saveCanvasWindow(PHLWINDOW w) {
    return {w, w->m_workspace, w->layoutTarget()->position(), w->layoutTarget()->floating(), Fullscreen::controller()->getFullscreenModes(w)};
}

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
void captureCanvasTiling(const PHLWORKSPACE& workspace) {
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
        const auto SPLIT = splits.back();
        splits.pop_back();
        SPLIT->children   = {first, second};
        SPLIT->splitTop   = splitTop;
        SPLIT->splitRatio = std::clamp(ratio, 0.1F, 1.9F);
        first->pParent    = SPLIT;
        second->pParent   = SPLIT;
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

// How a workspace is split, or was before the canvas opened there. Nothing for
// layouts other than dwindle.
std::optional<SCanvasTile> canvasTilingOf(const PHLWORKSPACE& workspace) {
    const auto IT = std::ranges::find_if(g_canvasNativeTiling, [&workspace](const auto& entry) { return entry.workspace.lock() == workspace; });
    if (IT != g_canvasNativeTiling.end())
        return IT->root;
    auto* const DWINDLE = canvasDwindleOf(workspace);
    const auto  ROOT    = DWINDLE ? canvasTilingRoot(DWINDLE) : nullptr;
    return ROOT ? std::optional{captureCanvasTile(ROOT)} : std::nullopt;
}

// Splits a workspace that way: now, or when the canvas there closes.
void setCanvasTiling(const PHLWORKSPACE& workspace, const SCanvasTile& tiling) {
    std::erase_if(g_canvasNativeTiling, [](const auto& entry) { return !entry.workspace; });
    const auto IT      = std::ranges::find_if(g_canvasNativeTiling, [&workspace](const auto& entry) { return entry.workspace.lock() == workspace; });
    const auto MONITOR = workspace->m_monitor.lock();
    if (IT != g_canvasNativeTiling.end())
        IT->root = tiling;
    else if (MONITOR && (scrollOverviewForMonitor(MONITOR) || canvasSteppedAside(MONITOR)))
        g_canvasNativeTiling.push_back({workspace, tiling});
    else
        restoreCanvasTiling(workspace, tiling);
}

// Puts windows back as they were before the canvas: all of them, or only those
// that belong on one screen when the canvas stays open on others.
void restoreCanvasNativeLayout(const PHLMONITOR& only) {
    if (g_canvasNativeLayout.empty())
        return;
    g_canvasRestoring = true;
    // Tiling places windows in the order they return to it, so bring them back
    // left to right, then top to bottom, as they were.
    std::vector<typename std::decay_t<decltype(g_canvasNativeLayout)>::value_type*> order;
    const auto                                                                      stillOnCanvas = [&only](const PHLWORKSPACE& workspace) {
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
    std::ranges::sort(order,
                      [](const auto* a, const auto* b) { return a->second.box.x != b->second.box.x ? a->second.box.x < b->second.box.x : a->second.box.y < b->second.box.y; });
    for (auto* entry : order) {
        auto& [id, saved] = *entry;
        const auto w      = saved.window.lock();
        if (!validMapped(w) || !w->layoutTarget())
            continue;
        g_canvasSpatialLayout[id] = w->layoutTarget()->position();
        Fullscreen::controller()->setFullscreenMode(w, Fullscreen::FSMODE_NONE, Fullscreen::FSMODE_NONE);
        if (const auto ws = saved.workspace.lock(); ws && w->m_workspace != ws)
            moveCanvasWindowToWorkspace(w, ws);
        if (!setCanvasFloating(w, saved.floating))
            continue;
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

void restoreActiveWorkspaceVisibility() {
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
