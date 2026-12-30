#include "search/Draw.hpp"

#include <algorithm>
#include <cairo/cairo.h>
#include <pango/pangocairo.h>

// The list of keys under the search box.
namespace SpatialOverview::Hud {
    namespace {
        struct SHelpRow {
            const char* keys;
            const char* action;
        };

        struct SHelpSection {
            const char*           title;
            std::vector<SHelpRow> rows;
        };

        const std::vector<SHelpSection>& helpLeft() {
            static const SHelpSection FIND{"Find",
                                           {{"Type", "Search"},
                                            {"↑ ↓", "Move in results"},
                                            {"⇥ ⇧⇥", "Next / prev"},
                                            {"⌃1-9", "Jump to result"},
                                            {"↵", "Go to window"},
                                            {"⇧↵", "Bring it here"},
                                            {"Esc", "Clear, then back"}}};
            static const SHelpSection PLACES{
                "Places", {{"Super 1-0", "Go to a place"}, {"Super ⇥ ⇧⇥", "Next / prev place"}, {"Super ⇧ 1-0", "Take window along"}, {"Super ⇧ Alt 1-0", "Send window there"}}};
            static const SHelpSection              MOUSE{"Mouse", {{"Click", "Go to window"}, {"Drag", "Move or pan"}, {"Wheel", "Zoom"}, {"Minimap", "Jump"}}};
            static const std::vector<SHelpSection> WITHPLACES{FIND, PLACES, MOUSE};
            static const std::vector<SHelpSection> WITHOUT{FIND, MOUSE};
            return false ? WITHPLACES : WITHOUT;
        }

        const std::vector<SHelpSection>& helpRight() {
            static const std::vector<SHelpSection> SECTIONS{
                {"View", {{"←→↑↓", "Nearest that way"}, {"⌃ ←→↑↓", "Pan"}, {"⌃+ ⌃−", "Zoom"}, {"⌃0", "Fit everything"}, {"⌃F", "Frame selection"}}},
                {"Arrange", {{"⇧ ←→↑↓", "Nudge window"}, {"⌃A", "Tidy all"}, {"⌃Z ⌃⇧Z", "Undo / redo"}, {"Super W", "Close window"}}},
                {"Anywhere", {{"Alt ⇥", "Recent windows"}, {"Super ⇧ ←→", "Move window"}, {"⌃,", "Tune the look"}}},
            };
            return SECTIONS;
        }

        // Help is set relative to the title size.
        double helpUnit() {
            return g_theme.titleSize / 14.0;
        }
    }

    double helpHeight(double s) {
        const double U      = helpUnit();
        const auto   COLUMN = [U](const std::vector<SHelpSection>& sections) {
            double h = 0;
            for (const auto& section : sections)
                h += 30.0 * U + section.rows.size() * 24.0 * U + 10.0;
            return h;
        };
        return (std::max(COLUMN(helpLeft()), COLUMN(helpRight())) + 28.0) * s;
    }

    void drawHelp(cairo_t* cr, double x, double y, double w, double h, double s, const STheme& theme) {
        card(cr, x, y, w, h, theme.rounding * s, theme);

        const double     U = helpUnit();
        const STextStyle HEADER{.px = 11.0 * U * s, .weight = PANGO_WEIGHT_BOLD, .spacing = 2.4 * s};
        const STextStyle KEY{.px = 12.0 * U * s, .weight = PANGO_WEIGHT_MEDIUM, .spacing = 0.8 * s};
        const STextStyle ACTION{.px = 11.0 * U * s, .weight = PANGO_WEIGHT_NORMAL, .spacing = 1.2 * s};

        const auto COLUMN = [&](const std::vector<SHelpSection>& sections, double cx, double width) {
            double keyWidth = 64.0 * U * s;
            for (const auto& section : sections) {
                for (const auto& row : section.rows)
                    keyWidth = std::max(keyWidth, measureText(KEY, ui(row.keys)));
            }
            double cy = y + 26.0 * U * s;
            for (const auto& section : sections) {
                drawText(cr, HEADER, ui(section.title), cx, cy, theme.accent);
                cy += 30.0 * U * s;
                for (const auto& row : section.rows) {
                    drawText(cr, KEY, ui(row.keys), cx, cy, theme.text);
                    drawText(cr, ACTION, ui(row.action), cx + keyWidth + 18.0 * s, cy, theme.textDim, width - keyWidth - 24.0 * s);
                    cy += 24.0 * U * s;
                }
                cy += 10.0 * s;
            }
        };
        COLUMN(helpLeft(), x + 22.0 * s, w / 2.0 - 30.0 * s);
        COLUMN(helpRight(), x + w / 2.0 + 8.0 * s, w / 2.0 - 30.0 * s);
    }
}
