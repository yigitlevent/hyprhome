#include "canvas/Internal.hpp"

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
static std::string                                                    canvasFillJson();

static std::string canvasStateJson() {
    std::string screens, fullscreen;
    for (const auto& overview : canvases()) {
        const auto* CANVAS  = canvasOf(overview);
        const auto  MONITOR = CANVAS ? CANVAS->canvasMonitor() : nullptr;
        if (!MONITOR)
            continue;
        const auto CAMERA = CANVAS->canvasScreenToWorld(MONITOR->logicalBox());
        screens += std::format("{}{{\"monitor\": {}, \"zoom\": {:.3f}, \"closing\": {}, \"view\": [{:.0f}, {:.0f}, {:.0f}, {:.0f}]}}", screens.empty() ? "" : ", ",
                               jsonString(MONITOR->m_name), CANVAS->canvasZoom(), CANVAS->isClosing() ? "true" : "false", CAMERA ? CAMERA->x : 0.0, CAMERA ? CAMERA->y : 0.0,
                               CAMERA ? CAMERA->width : 0.0, CAMERA ? CAMERA->height : 0.0);
    }
    for (const auto& entry : g_canvasFullscreen) {
        const auto WINDOW  = entry.window.lock();
        const auto MONITOR = entry.monitor.lock();
        fullscreen += std::format("{}{{\"window\": {}, \"monitor\": {}}}", fullscreen.empty() ? "" : ", ", jsonString(WINDOW ? WINDOW->metadata().title() : ""),
                                  jsonString(MONITOR ? MONITOR->m_name : ""));
    }
    const auto SELECTED = Hyprhome::Navigator::isOpen() ? Hyprhome::Navigator::selectedWindow() : PHLWINDOW{};
    return std::format("{{\"screens\": [{}], \"fullscreen\": [{}], \"filled\": [{}], \"selected\": {}}}\n", screens, fullscreen, canvasFillJson(),
                       jsonString(SELECTED ? SELECTED->metadata().title() : ""));
}

// What follows hyprctl: hyprhome, hyprhome settings, or hyprhome set KEY VALUE.
std::string canvasCommand(const std::string& request) {
    std::istringstream stream{request};
    std::string        name, action, key, value, more;
    stream >> name >> action >> key >> value >> more;
    if (name == "hyprhome" && action.empty())
        return canvasStateJson();
    if (action == "settings" && key.empty())
        return Hyprhome::Tuning::json();
    if (action != "set" || value.empty() || !more.empty())
        return "expected: hyprhome [settings | set KEY VALUE]\n";
    if (const auto ERROR = Hyprhome::Tuning::setFromText(key, value); !ERROR.empty())
        return ERROR + "\n";
    Hyprhome::Navigator::touch();
    for (const auto& overview : canvases()) {
        if (auto* canvas = canvasOf(overview)) {
            canvas->markBlurDirty();
            canvas->damage();
        }
    }
    return "ok\n";
}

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
    if (std::ranges::none_of(canvases(), [](const auto& overview) {
            const auto* CANVAS = canvasOf(overview);
            return CANVAS && !CANVAS->isClosing();
        }))
        return false;

    window            = getOverviewWindowToShow(window);
    const auto TARGET = validMapped(window) ? window->layoutTarget() : nullptr;
    if (!TARGET || !window->isFloating() || Fullscreen::controller()->isFullscreen(window) || (window->m_workspace && workspaceIsSpecial(window->m_workspace)))
        return true;

    if (windowIsPinned(window)) {
        const auto BOX    = CBox{window->positionAnimation()->goal(), window->sizeAnimation()->goal()};
        auto*      canvas = canvasOf(canvasForMonitor(monitorAt(BOX.middle())));
        (void)Config::Actions::pinWindow(Config::Actions::TOGGLE_ACTION_DISABLE, window);
        if (const auto WORLD = canvas ? canvas->canvasScreenToWorld(CBox{BOX.pos(), BOX.size() * canvas->canvasZoom()}) : std::nullopt) {
            TARGET->setPositionGlobal(canvas->snapCanvasWindowBox(CBox{WORLD->pos(), BOX.size()}, monitorAt(BOX.middle()), TARGET));
            TARGET->warpPositionSize();
            window->sendWindowSize(true);
        }
        return true;
    }

    const auto MONITOR = canvasScreenOf(window);
    auto*      canvas  = MONITOR ? canvasOf(canvasForMonitor(MONITOR)) : nullptr;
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
    if (const auto* GAPS = sc<Config::CCssGapData*>(Hyprhome::Config::valueRef<Config::IComplexConfigValue>("general:gaps_out").ptr())) {
        box.x += GAPS->m_left;
        box.y += GAPS->m_top;
        box.width -= GAPS->m_left + GAPS->m_right;
        box.height -= GAPS->m_top + GAPS->m_bottom;
    }
    const double BORDER = window ? window->presentation().borderSize() : 0;
    return CBox{box.x + BORDER, box.y + BORDER, box.width - 2 * BORDER, box.height - 2 * BORDER};
}

std::optional<CBox> canvasBoxBeforeFill(const PHLWINDOW& window) {
    const auto IT = g_canvasFill.find(window.get());
    if (IT == g_canvasFill.end() || IT->second.window.lock() != window || window->sizeAnimation()->goal().distanceSq(IT->second.filled.size()) >= 1.0)
        return std::nullopt;
    return IT->second.before;
}

bool canvasToggleFill(PHLWINDOW window) {
    if (std::ranges::none_of(canvases(), [](const auto& overview) {
            const auto* CANVAS = canvasOf(overview);
            return CANVAS && !CANVAS->isClosing();
        }))
        return false;

    window            = getOverviewWindowToShow(window);
    const auto TARGET = window ? window->layoutTarget() : nullptr;
    if (!shouldShowOverviewWindow(window) || !TARGET || !TARGET->floating() || windowIsPinned(window) || Fullscreen::controller()->isFullscreen(window))
        return true;

    const auto MONITOR = canvasScreenOf(window);
    auto*      canvas  = MONITOR ? canvasOf(canvasForMonitor(MONITOR)) : nullptr;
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
                apply(canvas->snapCanvasWindowBox(CBox{NOW.middle() - ENTRY.before.size() / 2.0, ENTRY.before.size()}, MONITOR, TARGET));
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
