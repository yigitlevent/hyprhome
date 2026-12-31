#include "canvas/Internal.hpp"

// SUPER + arrows: the nearest window that way, on the canvas and from one
// screen to the next.

bool CCanvas::moveSelection(const std::string& direction) {
    const bool MOVINGLEFT  = direction == "left";
    const bool MOVINGRIGHT = direction == "right";
    const bool MOVINGUP    = direction == "up";
    const bool MOVINGDOWN  = direction == "down";

    if (!MOVINGLEFT && !MOVINGRIGHT && !MOVINGUP && !MOVINGDOWN)
        return false;

    const auto MONITOR = pMonitor.lock();
    if (!MONITOR)
        return false;

    auto CURRENT = canvasWholeWindow(getOverviewWindowToShow(Desktop::focusState()->window()));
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
    const auto                      CURRENTBOX = CURRENT ? CURRENT->geometricBox(Desktop::View::IGeometric::GEOMETRIC_CURRENT) : CBox{};
    const auto                      FROM       = along(CURRENTBOX);

    // Which of two windows the arrow means (the rules Android uses for
    // arrow keys): one in line with the current window (their spans
    // across the arrow overlap) wins over one that is not, unless, going
    // up or down, that one is wholly nearer; otherwise the nearer, with
    // an offset sideways counting less than distance along the arrow.
    const auto better = [&](const SCandidate& a, const SCandidate& b) {
        if (a.inLine != b.inLine) {
            const auto& IN     = a.inLine ? a : b;
            const auto& OUT    = a.inLine ? b : a;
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
        if (!shouldShowOverviewWindow(WINDOW) || windowIsPinned(WINDOW) || WINDOW == CURRENT || canvasEmbedHost(WINDOW) || !visited.emplace(WINDOW.get()).second)
            continue;
        // While searching, arrows move between the windows that match.
        if (!Hyprhome::Navigator::isMatch(WINDOW))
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
        const double REACH = TO.farEdge - FROM.farEdge;
        const double ASIDE = std::max({0.0, TO.acrossMin - FROM.acrossMax, FROM.acrossMin - TO.acrossMax});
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
    Hyprhome::Navigator::selectWindow(bestCandidate);
    markBlurDirty();

    damage();
    return true;
}

// The next screen that way.
static PHLMONITOR screenBeside(const PHLMONITOR& from, const std::string& direction) {
    const bool HORIZONTAL = direction == "left" || direction == "right", FORWARD = direction == "right" || direction == "down";
    const auto FROM = from->logicalBox();
    PHLMONITOR best;
    double     nearest = 0;
    for (const auto& monitor : State::monitorState()->monitors()) {
        if (!monitor || monitor == from || !monitor->m_activeWorkspace)
            continue;
        const auto   TO     = monitor->logicalBox();
        const double GAP    = HORIZONTAL ? (FORWARD ? TO.x - FROM.x - FROM.w : FROM.x - TO.x - TO.w) : (FORWARD ? TO.y - FROM.y - FROM.h : FROM.y - TO.y - TO.h);
        const double SHARED = HORIZONTAL ? std::min(FROM.y + FROM.h, TO.y + TO.h) - std::max(FROM.y, TO.y) : std::min(FROM.x + FROM.w, TO.x + TO.w) - std::max(FROM.x, TO.x);
        if (GAP < -1 || SHARED <= 0 || (best && GAP >= nearest))
            continue;
        best    = monitor;
        nearest = GAP;
    }
    return best;
}

// Where a window is seen: on a canvas that is not where Hyprland has it.
static CBox seenBox(const PHLWINDOW& window, CCanvas* canvas) {
    return canvas ? canvas->canvasDrawnGlobalBox(window) : window->geometricBox(Desktop::View::IGeometric::GEOMETRIC_GOAL);
}

// To the window on the next screen that is nearest as you see it, or to the
// screen itself when it is empty.
static bool crossTo(const PHLMONITOR& target, const CBox& from, const std::string& direction) {
    auto*      canvas = canvasOf(canvasForMonitor(target));
    const auto SCREEN = target->logicalBox();
    PHLWINDOW  best;
    double     least = 0;
    for (const auto& windowRef : Desktop::windowState()->windows()) {
        const auto WINDOW = getOverviewWindowToShow(windowRef);
        if (!validMapped(WINDOW) || WINDOW != windowRef || WINDOW->isHidden() || isRestoreSpot(WINDOW) || WINDOW->m_monitor != target || isX11Menu(WINDOW) ||
            canvasEmbedHost(WINDOW))
            continue;
        if (canvas ? !canvas->shouldShowOverviewWindow(WINDOW) : WINDOW->m_workspace != target->m_activeWorkspace)
            continue;
        const auto BOX = seenBox(WINDOW, canvas);
        if (BOX.empty())
            continue;
        const double GAP    = direction == "left" ? SCREEN.x + SCREEN.w - BOX.x - BOX.w :
            direction == "right"                  ? BOX.x - SCREEN.x :
            direction == "up"                     ? SCREEN.y + SCREEN.h - BOX.y - BOX.h :
                                                    BOX.y - SCREEN.y;
        const auto   APART  = BOX.middle() - from.middle();
        const double OFFSET = direction == "left" || direction == "right" ? APART.y : APART.x;
        // Those out of view only count when nothing else is there.
        const double COST = 13 * GAP * GAP + OFFSET * OFFSET + (BOX.overlaps(SCREEN) ? 0 : 1e12);
        if (!best || COST < least) {
            best  = WINDOW;
            least = COST;
        }
    }

    Desktop::focusState()->rawMonitorFocus(target);
    if (canvas) {
        if (best)
            canvas->followCanvasWindow(best, true);
    } else if (best)
        Desktop::focusState()->fullWindowFocus(best, Desktop::FOCUS_REASON_KEYBIND);
    return true;
}

// Sends the window in use to the next screen that way, for good. On a canvas it
// lands in view, at its own size; on a normal screen it is tiled. Fails where no
// canvas is involved: the key then does Hyprland's own move.
bool canvasSend(const std::string& direction) {
    const auto MONITOR = Desktop::focusState()->monitor();
    if (!MONITOR || canvases().empty())
        return false;
    const auto TARGET = screenBeside(MONITOR, direction);
    auto*      from   = canvasOf(canvasForMonitor(MONITOR));
    auto*      to     = TARGET ? canvasOf(canvasForMonitor(TARGET)) : nullptr;
    if ((from && from->isClosing()) || (to && to->isClosing()) || (!from && !to))
        return false;
    const auto WINDOW = canvasWholeWindow(getOverviewWindowToShow(Desktop::focusState()->window()));
    if (!TARGET || !validMapped(WINDOW) || !WINDOW->layoutTarget() || WINDOW->m_monitor != MONITOR || (from && !from->shouldShowOverviewWindow(WINDOW)))
        return true; // nothing to send, or nowhere

    (from ? from : to)->checkpointCanvas();
    const auto SIZE = canvasBoxBeforeFill(WINDOW).value_or(WINDOW->layoutTarget()->position()).size();
    if (!canvasRehome(WINDOW, TARGET->m_activeWorkspace, false))
        return true;
    Desktop::focusState()->rawMonitorFocus(TARGET);
    if (to) {
        if (from)
            to->placeInView(WINDOW, SIZE);
        to->followCanvasWindow(WINDOW, true);
    } else
        Desktop::focusState()->fullWindowFocus(WINDOW, Desktop::FOCUS_REASON_KEYBIND);
    return true;
}

// Fails where no canvas is involved: the key then does Hyprland's own focus
// move.
bool canvasNavigate(const std::string& direction) {
    const auto MONITOR = Desktop::focusState()->monitor();
    if (!MONITOR || canvases().empty())
        return false;
    auto* canvas = canvasOf(canvasForMonitor(MONITOR));
    if (canvas && canvas->isClosing())
        return false;
    if (canvas && canvas->moveSelection(direction))
        return true;

    auto       window = getOverviewWindowToShow(Desktop::focusState()->window());
    const bool HERE   = validMapped(window) && window->m_monitor == MONITOR;
    if (!canvas && HERE) {
        // Hyprland finds its way on a normal screen.
        static const std::unordered_map<std::string, Math::eDirection> DIRECTIONS = {
            {"left", Math::DIRECTION_LEFT}, {"right", Math::DIRECTION_RIGHT}, {"up", Math::DIRECTION_UP}, {"down", Math::DIRECTION_DOWN}};
        const auto NEXT = Desktop::windowState()->query().inDirection(window, DIRECTIONS.at(direction));
        if (NEXT && NEXT->m_monitor == MONITOR)
            return false;
    }
    const auto TARGET = screenBeside(MONITOR, direction);
    if (!TARGET || (!canvas && !canvasForMonitor(TARGET)))
        return canvas; // nothing that way, or two normal screens
    const auto FROM = HERE ? seenBox(window, canvas) : CBox{};
    return crossTo(TARGET, FROM.empty() ? MONITOR->logicalBox() : FROM, direction);
}
