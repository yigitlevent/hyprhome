#include "search/Draw.hpp"

#include <algorithm>
#include <cairo/cairo.h>
#include <cmath>
#include <format>
#include <pango/pangocairo.h>
#include <unordered_map>

#include <hyprland/src/desktop/view/window/Window.hpp>
#include <hyprland/src/render/Texture.hpp>

#include "search/Icons.hpp"
#include "settings/Tuning.hpp"

// Window labels, the screen corners and the grid tile.
namespace Hyprhome::Hud {
    namespace {
        struct SCachedLabel {
            SLabel   label;
            uint64_t lastUsed = 0;
        };

        std::unordered_map<std::string, SCachedLabel> g_labels;

        std::unordered_map<std::string, double> g_labelWidths; // measuring is the per-frame cost of a label

        std::string homeRelative(const std::string& path) {
            const char* HOME = std::getenv("HOME");
            if (HOME && *HOME && path.starts_with(std::string{HOME} + "/"))
                return "~" + path.substr(std::string_view{HOME}.size());
            return path;
        }

        struct SCachedChrome {
            std::string key;
            SChrome     chrome;
        } g_chrome;

        SP<Render::ITexture> g_gridTile;

        std::string g_gridTileKey;
    }

    bool chrome(const SPaletteView& view, SChrome& out) {
        const auto& STATE = Navigator::state();
        if (!STATE.open || view.monitorSize.x <= 0 || view.monitorSize.y <= 0)
            return false;

        const auto& THEME = theme();
        if (!THEME.corners)
            return false;
        const int  TOTAL  = Navigator::candidateCount();
        const int  COUNT  = sc<int>(STATE.results.size());
        const bool LIST   = Navigator::listVisible() && !STATE.tuner;
        const auto ACCENT = hex(THEME.accent);
        const auto K      = [&ACCENT](const char* key, const char* what) { return std::format("<span foreground=\"{}\">{}</span> {}", ACCENT, ui(key), ui(what)); };

        struct SBlock {
            std::vector<std::pair<std::string, CHyprColor>> lines; // markup, color
            bool                                            right = false;
        };
        std::vector<SBlock> blocks(3);

        blocks[0].lines.push_back({ui("hyprhome  //  Canvas"), THEME.textDim});

        blocks[1].right = true;
        blocks[1].lines.push_back(
            {ui(std::format("Zoom {:03d}%  //  {:02d} windows  //  ", sc<int>(std::round(view.zoom * 100.F)), TOTAL)) + caseMarkup(view.monitorName), THEME.textDim});
        if (LIST && COUNT > 0)
            blocks[1].lines.push_back({std::format("[ {:02d} / {:02d} ]", STATE.selected + 1, COUNT), THEME.accent});
        else if (Navigator::queryActive())
            blocks[1].lines.push_back({"[ 00 / 00 ]", THEME.accent});
        blocks[1].lines.push_back({"&gt;_" + ui(STATE.tuner ? "Tuning" : STATE.switcher ? "Release Alt" : LIST ? "Enter" : "Type to search"), THEME.accent});

        if (!STATE.notice.empty())
            blocks[2].lines.push_back({caseMarkup(STATE.notice), THEME.accent});
        else if (STATE.tuner) {
            blocks[2].lines.push_back({ui("Saved as you go to ") + escape(homeRelative(Tuning::filePath())), THEME.textFaint});
            blocks[2].lines.push_back(
                {K("↑↓", "Pick") + "   " + K("←→", "Adjust") + "   " + K("⇧", "Fine") + "   " + K("⌃", "×10") + "   " + K("Del", "Revert") + "   " + K("Esc", "Done"),
                 THEME.textDim});
        } else if (STATE.switcher)
            blocks[2].lines.push_back({K("⇥", "Next") + "   " + K("⇧⇥", "Back") + "   " + K("Esc", "Cancel"), THEME.textDim});
        else
            blocks[2].lines.push_back({K("↵", "Go") + "   " + K("⇥", "Next") + "   " + K("⇧↵", "Bring here") + "   " + K("⌃0", "Fit all") + "   " + K("⌃,", "Tune") + "   " +
                                           K("F1", "Keys") + "   " + K("Esc", "Back"),
                                       THEME.textDim});

        const double     s = view.scale * THEME.hudScale;
        const STextStyle STYLE{.px = THEME.cornerSize * s, .weight = PANGO_WEIGHT_MEDIUM, .spacing = 2.2 * s};
        const double     LINE = THEME.cornerSize * 1.83 * s;

        std::string key = std::format("{}x{}@{:.3f}|{}", view.monitorSize.x, view.monitorSize.y, view.scale, THEME.signature);
        for (const auto& block : blocks) {
            for (const auto& [markup, color] : block.lines)
                key += "|" + markup + hex(color);
        }
        if (g_chrome.chrome.texture && g_chrome.key == key) {
            out = g_chrome.chrome;
            return true;
        }

        std::vector<Vector2D> sizes;
        double                atlasW = 1.0, atlasH = 0.0;
        for (const auto& block : blocks) {
            double w = 0.0;
            for (const auto& line : block.lines)
                w = std::max(w, measureText(STYLE, line.first));
            const Vector2D SIZE{std::ceil(w + 4.0 * s), std::ceil(block.lines.size() * LINE)};
            sizes.push_back(SIZE);
            atlasW = std::max(atlasW, SIZE.x);
            atlasH += SIZE.y + 2.0;
        }
        atlasH = std::max(1.0, std::ceil(atlasH));

        auto* surface = cairo_image_surface_create(CAIRO_FORMAT_ARGB32, sc<int>(atlasW), sc<int>(atlasH));
        auto* cr      = cairo_create(surface);
        cairo_set_antialias(cr, CAIRO_ANTIALIAS_BEST);

        const Vector2D FULL   = view.monitorSize * view.scale;
        const double   MARGIN = 38.0 * s;
        SChrome        result;
        double         ay = 0.0;
        for (size_t i = 0; i < blocks.size(); ++i) {
            const auto& BLOCK = blocks[i];
            const auto  SIZE  = sizes[i];
            for (size_t line = 0; line < BLOCK.lines.size(); ++line) {
                const auto& [markup, color] = BLOCK.lines[line];
                const double LX             = BLOCK.right ? SIZE.x - 2.0 * s - measureText(STYLE, markup) : 2.0 * s;
                drawText(cr, STYLE, markup, LX, ay + line * LINE + LINE / 2.0, color);
            }
            CBox screen;
            if (i == 0)
                screen = CBox{MARGIN, MARGIN * 0.8, SIZE.x, SIZE.y};
            else if (i == 1)
                screen = CBox{FULL.x - MARGIN - SIZE.x, MARGIN * 0.8, SIZE.x, SIZE.y};
            else
                screen = CBox{MARGIN, FULL.y - MARGIN * 0.8 - SIZE.y, SIZE.x, SIZE.y};
            result.regions.push_back({.screen = screen.round(), .uv = {0.F, sc<float>(ay / atlasH), sc<float>(SIZE.x / atlasW), sc<float>(SIZE.y / atlasH)}});
            ay += SIZE.y + 2.0;
        }

        cairo_destroy(cr);
        result.texture = upload(surface);
        cairo_surface_destroy(surface);
        if (!result.texture)
            return false;

        g_chrome = SCachedChrome{.key = key, .chrome = result};
        out      = result;
        return true;
    }

    SP<Render::ITexture> gridTile(double cell, double mark, double fine, int style) {
        // Quantize so a zoom animation re-renders the (tiny) tile at most once
        // per visible change.
        cell = std::round(cell * 8.0) / 8.0;
        mark = std::round(mark * 4.0) / 4.0;
        fine = std::round(std::clamp(fine, 0.0, 1.0) * 32.0) / 32.0;
        if (cell < 2.0)
            return nullptr;

        const auto KEY = std::format("{}|{}|{}|{}", cell, mark, fine, style);
        if (g_gridTile && g_gridTileKey == KEY)
            return g_gridTile;

        const double SPAN    = cell * 2.0;
        const int    PIXELS  = std::max(2, sc<int>(std::round(SPAN)));
        auto*        surface = cairo_image_surface_create(CAIRO_FORMAT_ARGB32, PIXELS, PIXELS);
        auto*        cr      = cairo_create(surface);
        cairo_set_antialias(cr, CAIRO_ANTIALIAS_BEST);
        cairo_scale(cr, PIXELS / SPAN, PIXELS / SPAN);

        for (int row = 0; row < 2; ++row) {
            for (int column = 0; column < 2; ++column) {
                const double ALPHA = row == 0 && column == 0 ? 1.0 : fine;
                if (ALPHA <= 0.001)
                    continue;
                const double X = cell * 0.5 + column * cell;
                const double Y = cell * 0.5 + row * cell;
                cairo_set_source_rgba(cr, 1.0, 1.0, 1.0, ALPHA);
                if (style == 1) {
                    cairo_new_sub_path(cr);
                    cairo_arc(cr, X, Y, mark * 0.5, 0, 2 * M_PI);
                    cairo_fill(cr);
                    continue;
                }
                // Lines: each drawn once, through its own mark.
                if (row == 0) {
                    cairo_rectangle(cr, X - mark * 0.5, 0, mark, SPAN);
                    cairo_fill(cr);
                }
                if (column == 0) {
                    cairo_set_source_rgba(cr, 1.0, 1.0, 1.0, row == 0 ? 1.0 : fine);
                    cairo_rectangle(cr, 0, Y - mark * 0.5, SPAN, mark);
                    cairo_fill(cr);
                }
            }
        }

        cairo_destroy(cr);
        g_gridTile    = upload(surface);
        g_gridTileKey = g_gridTile ? KEY : std::string{};
        cairo_surface_destroy(surface);
        return g_gridTile;
    }

    SLabel label(const PHLWINDOW& window, bool selected, float scale, float maxWidthPx) {
        if (!window || maxWidthPx < 84.F * scale * theme().labelSize / 10.5)
            return {};

        const auto&      THEME = theme();
        const double     s     = scale;
        const double     U     = THEME.labelSize / 10.5;
        const double     H     = 22.0 * U * s;
        const double     ICON  = 14.0 * U * s;
        const double     PADL  = 7.0 * s + ICON + 8.0 * s;
        const double     PADR  = 9.0 * s;
        const STextStyle STYLE{.px = THEME.labelSize * s, .weight = selected ? PANGO_WEIGHT_BOLD : PANGO_WEIGHT_MEDIUM, .spacing = 1.3 * s};
        const auto       TITLE = caseMarkup(Navigator::displayTitle(window));

        const auto WIDTHKEY = std::format("{}\x1f{}\x1f{:.2f}\x1f{}", TITLE, selected, s, THEME.signature);
        auto       measured = g_labelWidths.find(WIDTHKEY);
        if (measured == g_labelWidths.end()) {
            if (g_labelWidths.size() > 2048)
                g_labelWidths.clear();
            measured = g_labelWidths.emplace(WIDTHKEY, measureText(STYLE, TITLE)).first;
        }
        const double NATURAL = measured->second + PADL + PADR;
        const double LIMIT   = std::min<double>(maxWidthPx, 460.0 * s);
        // Width buckets keep zoom animations from re-rendering every frame.
        const double WIDTH = NATURAL <= LIMIT ? NATURAL : std::max(48.0 * s, std::floor(LIMIT / (24.0 * s)) * 24.0 * s);

        const auto KEY = std::format("{}\x1f{}\x1f{:.2f}\x1f{}\x1f{}\x1f{}", TITLE, window->metadata().appID(), s, sc<int>(WIDTH), selected, THEME.signature);
        if (const auto IT = g_labels.find(KEY); IT != g_labels.end()) {
            IT->second.lastUsed = g_frame;
            return IT->second.label;
        }

        const int TEXW    = sc<int>(std::ceil(WIDTH));
        const int TEXH    = sc<int>(std::ceil(H));
        auto*     surface = cairo_image_surface_create(CAIRO_FORMAT_ARGB32, TEXW, TEXH);
        auto*     cr      = cairo_create(surface);
        cairo_set_antialias(cr, CAIRO_ANTIALIAS_BEST);

        roundedRect(cr, 0.5, 0.5, TEXW - 1.0, TEXH - 1.0, THEME.smallRounding(4.0) * s);
        setColor(cr, selected ? THEME.accent : withAlpha(THEME.panel, 0.9F));
        cairo_fill_preserve(cr);
        setColor(cr, selected ? THEME.accent : THEME.edge);
        cairo_set_line_width(cr, 1.0);
        cairo_stroke(cr);

        const double ICONY = (H - ICON) / 2.0;
        if (auto* icon = Icons::forWindow(window, sc<int>(std::round(ICON))))
            drawIcon(cr, icon, 7.0 * s, ICONY, ICON);
        else {
            cairo_rectangle(cr, 7.0 * s + ICON * 0.3, ICONY + ICON * 0.3, ICON * 0.4, ICON * 0.4);
            setColor(cr, selected ? THEME.onAccent : THEME.textDim);
            cairo_fill(cr);
        }

        drawText(cr, STYLE, TITLE, PADL, H / 2.0, selected ? THEME.onAccent : THEME.text, WIDTH - PADL - PADR);

        cairo_destroy(cr);
        SLabel result{.texture = upload(surface), .size = {sc<double>(TEXW), sc<double>(TEXH)}};
        cairo_surface_destroy(surface);
        if (!result.texture)
            return {};

        g_labels[KEY] = SCachedLabel{.label = result, .lastUsed = g_frame};
        return result;
    }

    void trimLabels() {
        constexpr size_t LABEL_CAP = 256;
        if (g_frame % 120 != 0 && g_labels.size() <= LABEL_CAP)
            return;
        std::erase_if(g_labels, [](const auto& entry) { return g_frame - entry.second.lastUsed > 600; });
        if (g_labels.size() <= LABEL_CAP)
            return;
        // Still over the cap (zooming across many width buckets, or titles that
        // tick): keep only the most recently used labels.
        std::vector<uint64_t> stamps;
        stamps.reserve(g_labels.size());
        for (const auto& [key, entry] : g_labels)
            stamps.push_back(entry.lastUsed);
        std::ranges::nth_element(stamps, stamps.begin() + (stamps.size() - LABEL_CAP / 2));
        const uint64_t CUTOFF = stamps[stamps.size() - LABEL_CAP / 2];
        std::erase_if(g_labels, [CUTOFF](const auto& entry) { return entry.second.lastUsed < CUTOFF; });
    }

    void dropLabels() {
        g_labels.clear();
        g_labelWidths.clear();
        g_gridTile.reset();
        g_gridTileKey.clear();
        g_chrome = SCachedChrome{};
    }
}
