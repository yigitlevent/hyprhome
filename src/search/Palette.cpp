#include "search/Draw.hpp"

#include <algorithm>
#include <cairo/cairo.h>
#include <cmath>
#include <format>
#include <optional>
#include <pango/pangocairo.h>

#include <hyprland/src/desktop/view/window/Window.hpp>
#include <hyprland/src/render/Texture.hpp>

#include "settings/Tuning.hpp"

// The search box with its results, also used by the tuner.
namespace Hyprhome::Hud {
    namespace {
        struct SCachedPalette {
            std::string          key;
            SP<Render::ITexture> texture;
            CBox                 box;
            struct SRow {
                CBox         box; // texture-local
                int          index = 0;
                PHLWINDOWREF window;
            };
            std::vector<CBox> panels; // texture-local
            std::vector<SRow> rows;
        } g_palette;

        std::string directionHint(const PHLWINDOW& window, const SPaletteView& view) {
            if (!window || view.monitorSize.x <= 0 || view.monitorSize.y <= 0)
                return {};
            const auto   CENTER = window->geometricBox(Desktop::View::IGeometric::GEOMETRIC_CURRENT).middle();
            const double DX     = (CENTER.x - view.origin.x) / view.monitorSize.x;
            const double DY     = (CENTER.y - view.origin.y) / view.monitorSize.y;
            const double DIST   = std::hypot(DX, DY);
            if (DIST < 0.55)
                return "In view";
            static constexpr const char* ARROWS[] = {"→", "↘", "↓", "↙", "←", "↖", "↑", "↗"};
            const double                 ANGLE    = std::atan2(DY, DX);
            const int                    INDEX    = (sc<int>(std::round(ANGLE / (M_PI / 4.0))) + 8) % 8;
            return std::format("{} {:.1f} screens", ARROWS[INDEX], DIST);
        }

        // A footer line under the rows ("+3 more", the tuner's description):
        // one row gap above its text, nothing below it but the padding.
        double footerHeight(const STheme& theme) {
            return GAP + std::ceil(theme.detailSize * 1.3);
        }

        constexpr double TUNER_ROW_H = 40.0;

        std::string paletteKey(const SPaletteView& view, const Navigator::SState& state) {
            std::string key = std::format("{}x{}@{:.3f}|{}|{}|{}|{}|{}|{}|{}|{}", view.monitorSize.x, view.monitorSize.y, view.scale, state.query, state.selected, state.listOffset,
                                          Navigator::listVisible(), state.helpOpen, state.caretVisible, state.switcher, g_theme.signature);
            if (state.tuner) {
                key += std::format("|tune|{}|{}|{}|n{}", state.tunerQuery, state.tunerSelected, state.tunerOffset, state.tunerResults.size());
                const size_t END = std::min(state.tunerResults.size(), sc<size_t>(state.tunerOffset + Navigator::TUNER_ROWS));
                for (size_t i = state.tunerOffset; i < END; ++i) {
                    const auto& PARAM = Tuning::params()[state.tunerResults[i]];
                    key += "|" + Tuning::format(PARAM, Tuning::get(PARAM));
                }
                return key;
            }
            if (Navigator::listVisible() && !state.helpOpen) {
                const size_t END = std::min(state.results.size(), sc<size_t>(state.listOffset + g_theme.rows));
                for (size_t i = state.listOffset; i < END; ++i) {
                    const auto WINDOW = state.results[i].window.lock();
                    if (!WINDOW)
                        continue;
                    key += std::format("|{}:{}:{}", WINDOW->metadata().stableID(), Navigator::displayTitle(WINDOW), directionHint(WINDOW, view));
                }
                key += std::format("|n{}", state.results.size());
            }
            return key;
        }

        // The search field: a card with an optional glow and border, the
        // prompt, the query (or a placeholder), a block cursor and [ Esc ].
        void searchField(cairo_t* cr, double x, double y, double w, double h, double s, const STheme& theme, const std::string& queryMarkup, const std::string& placeholder,
                         bool caret) {
            const double R = theme.rounding * s;
            if (theme.searchGlow > 0.001) {
                constexpr int LAYERS = 12;
                const double  SPREAD = 14.0 * s;
                for (int i = LAYERS; i >= 1; --i) {
                    const double T = sc<double>(i) / LAYERS;
                    const double E = SPREAD * T;
                    roundedRect(cr, x - E, y - E, w + E * 2.0, h + E * 2.0, R + E);
                    setColor(cr, withAlpha(theme.searchEdge, 1.F), theme.searchGlow * 0.2 * std::pow(1.0 - T, 2.0));
                    cairo_set_line_width(cr, SPREAD / LAYERS * 2.2);
                    cairo_stroke(cr);
                }
            }
            card(cr, x, y, w, h, R, theme);
            if (theme.searchBorder > 0.001 && theme.searchEdge.a > 0.001) {
                const double B = theme.searchBorder * s;
                roundedRect(cr, x + B / 2.0, y + B / 2.0, w - B, h - B, std::max(0.0, R - B / 2.0));
                setColor(cr, theme.searchEdge);
                cairo_set_line_width(cr, B);
                cairo_stroke(cr);
            }

            const double     CY = y + h / 2.0;
            const STextStyle PROMPT{.px = theme.querySize * s, .weight = PANGO_WEIGHT_BOLD, .spacing = 0.5 * s};
            const STextStyle QUERY{.px = theme.querySize * s, .weight = PANGO_WEIGHT_MEDIUM, .spacing = 1.8 * s};
            const STextStyle SMALL{.px = (theme.detailSize + 1.0) * s, .weight = PANGO_WEIGHT_NORMAL, .spacing = 1.6 * s};

            const double PROMPTW = drawText(cr, PROMPT, "&gt;_", x + 20.0 * s, CY, theme.accent);
            const double TEXTX   = x + 20.0 * s + PROMPTW + 14.0 * s;
            const auto   ESC     = ui("[ Esc ]");
            const double ESCW    = measureText(SMALL, ESC);
            const double TEXTMAX = x + w - TEXTX - ESCW - 40.0 * s;
            const double CARETW  = theme.querySize * 0.53 * s;
            const double CARETH  = theme.querySize * 1.3 * s;

            double caretX = TEXTX;
            if (queryMarkup.empty())
                drawText(cr, QUERY, placeholder, TEXTX + CARETW + 7.0 * s, CY, theme.textFaint, TEXTMAX);
            else
                caretX = TEXTX + std::min(drawText(cr, QUERY, queryMarkup, TEXTX, CY, theme.text, TEXTMAX, PANGO_ELLIPSIZE_START), TEXTMAX) + 3.0 * s;
            if (caret) {
                cairo_rectangle(cr, caretX, CY - CARETH / 2.0, CARETW, CARETH);
                setColor(cr, theme.accent);
                cairo_fill(cr);
            }
            drawText(cr, SMALL, ESC, x + w - ESCW - 20.0 * s, CY, theme.textFaint);
        }

        // One setting: its section, its name, the value and a control that
        // shows where the value sits in its range.
        void tunerRow(cairo_t* cr, const Tuning::SParam& param, double x, double y, double w, double h, double s, bool selected, const STheme& theme) {
            const double R = theme.rounding * s;
            if (selected) {
                roundedRect(cr, x, y, w, h, R);
                setColor(cr, theme.accent);
                cairo_fill(cr);
            } else
                card(cr, x, y, w, h, R, theme);

            const double     MID = y + h / 2.0;
            const auto       ON  = selected ? theme.onAccent : theme.text;
            const auto       DIM = selected ? withAlpha(theme.onAccent, 0.62F) : theme.textFaint;
            const auto       HOT = selected ? theme.onAccent : theme.accent;
            const STextStyle TAG{.px = theme.detailSize * s, .weight = PANGO_WEIGHT_NORMAL, .spacing = 1.3 * s};
            const STextStyle NAME{.px = theme.titleSize * s, .weight = selected ? PANGO_WEIGHT_BOLD : PANGO_WEIGHT_MEDIUM, .spacing = 1.4 * s};
            const STextStyle VALUE{.px = (theme.detailSize + 1.0) * s, .weight = PANGO_WEIGHT_BOLD, .spacing = 1.2 * s};

            const double VAL   = Tuning::get(param);
            double       right = x + w - 16.0 * s;
            if (param.kind == Tuning::EKind::BOOL) {
                const double PW = 34.0 * s, PH = 18.0 * s, PX = right - PW;
                const bool   YES = VAL >= 0.5;
                roundedRect(cr, PX, MID - PH / 2.0, PW, PH, PH / 2.0);
                if (YES) {
                    setColor(cr, HOT);
                    cairo_fill(cr);
                } else {
                    setColor(cr, DIM);
                    cairo_set_line_width(cr, 1.5 * s);
                    cairo_stroke(cr);
                }
                cairo_new_sub_path(cr);
                cairo_arc(cr, YES ? PX + PW - PH / 2.0 : PX + PH / 2.0, MID, PH / 2.0 - 3.5 * s, 0, 2 * M_PI);
                setColor(cr, YES ? (selected ? theme.accent : theme.onAccent) : DIM);
                cairo_fill(cr);
                right = PX - 12.0 * s;
            } else if (param.kind == Tuning::EKind::COLOR) {
                // The accent is the theme's, already resolved (presets, auto).
                const double SIZE = 18.0 * s, SX = right - SIZE;
                roundedRect(cr, SX, MID - SIZE / 2.0, SIZE, SIZE, theme.smallRounding(4.0) * s);
                setColor(cr, theme.accent);
                cairo_fill_preserve(cr);
                setColor(cr, selected ? theme.onAccent : CHyprColor{1.F, 1.F, 1.F, 0.35F});
                cairo_set_line_width(cr, 1.5 * s);
                cairo_stroke(cr);
                right = SX - 12.0 * s;
            } else if (param.choices.empty()) {
                const double SW = 150.0 * s, SH = 4.0 * s, SX = right - SW;
                const double F = Tuning::fraction(param, VAL);
                roundedRect(cr, SX, MID - SH / 2.0, SW, SH, SH / 2.0);
                setColor(cr, selected ? withAlpha(theme.onAccent, 0.22F) : CHyprColor{1.F, 1.F, 1.F, 0.10F});
                cairo_fill(cr);
                if (F > 0.0) {
                    roundedRect(cr, SX, MID - SH / 2.0, std::max(SH, SW * F), SH, SH / 2.0);
                    setColor(cr, HOT);
                    cairo_fill(cr);
                }
                cairo_rectangle(cr, SX + SW * F - 1.5 * s, MID - 7.0 * s, 3.0 * s, 14.0 * s);
                setColor(cr, HOT);
                cairo_fill(cr);
                right = SX - 14.0 * s;
            }

            auto value = param.kind == Tuning::EKind::COLOR && Tuning::format(param, VAL).starts_with('#') ? escape(Tuning::format(param, VAL)) : ui(Tuning::format(param, VAL));
            if (!param.choices.empty() || param.kind == Tuning::EKind::COLOR)
                value = "‹ " + value + " ›";
            const double VALW = measureText(VALUE, value);
            drawText(cr, VALUE, value, right - VALW, MID, HOT);
            right -= VALW + 14.0 * s;

            const double TAGW  = 112.0 * s * theme.detailSize / 10.5;
            const double NAMEX = x + 16.0 * s + TAGW;
            drawText(cr, TAG, ui(param.section), x + 16.0 * s, MID, DIM, TAGW - 10.0 * s);
            drawText(cr, NAME, ui(param.label), NAMEX, MID, ON, right - NAMEX);
        }
    }

    bool palette(const SPaletteView& view, SP<Render::ITexture>& texture, CBox& box) {
        const auto& STATE = Navigator::state();
        if (!STATE.open || view.monitorSize.x <= 0 || view.monitorSize.y <= 0)
            return false;

        const auto& THEME = theme();
        const auto  KEY   = paletteKey(view, STATE);
        if (g_palette.texture && g_palette.key == KEY) {
            texture = g_palette.texture;
            box     = g_palette.box;
            return true;
        }

        const double s       = view.scale * THEME.hudScale;
        const double PAD     = THEME.panelPad;
        const double M       = std::max(36.0, THEME.panelShadowSize + 6.0) * s; // room for the shadow and glow
        const double W       = std::min(THEME.width * s, view.monitorSize.x * view.scale * 0.94);
        const double INNERW  = W - PAD * 2.0 * s;
        const double FOOTH   = footerHeight(THEME) * s;
        const double R       = THEME.rounding * s;
        const bool   TUNER   = STATE.tuner;
        const bool   LIST    = !TUNER && Navigator::listVisible() && !STATE.helpOpen;
        const int    COUNT   = TUNER ? sc<int>(STATE.tunerResults.size()) : sc<int>(STATE.results.size());
        const int    OFFSET  = TUNER ? STATE.tunerOffset : STATE.listOffset;
        const int    MAXROWS = TUNER ? Navigator::TUNER_ROWS : THEME.rows;
        const double ROWH    = (TUNER ? TUNER_ROW_H : THEME.rowH) * s;
        const int    ROWS    = LIST || TUNER ? std::max(1, std::min(MAXROWS, COUNT - OFFSET)) : 0;
        const bool   MORE    = LIST && COUNT > OFFSET + ROWS;
        const bool   FOOTER  = TUNER || MORE;
        const bool   HELP    = STATE.helpOpen && !TUNER;
        const double HELPH   = HELP ? helpHeight(s) : 0.0;
        const double SEARCHH = THEME.searchH * s;

        double innerH = SEARCHH;
        if (LIST || TUNER)
            innerH += GAP * s + ROWS * ROWH + (ROWS - 1) * GAP * s + (FOOTER ? FOOTH : 0.0);
        if (HELP)
            innerH += GAP * s + HELPH;
        const double CONTAINERH = innerH + PAD * 2.0 * s;

        const int TEXW    = sc<int>(std::ceil(W + M * 2.0));
        const int TEXH    = sc<int>(std::ceil(CONTAINERH + M * 2.0));
        auto*     surface = cairo_image_surface_create(CAIRO_FORMAT_ARGB32, TEXW, TEXH);
        auto*     cr      = cairo_create(surface);
        cairo_set_antialias(cr, CAIRO_ANTIALIAS_BEST);

        std::vector<CBox>                 panels{CBox{M, M, W, CONTAINERH}};
        std::vector<SCachedPalette::SRow> rows;

        // The container: dark glass lifted by a soft shadow.
        if (THEME.panel.a > 0.001F) {
            // Even on every side, so the padding reads the same all round.
            shadow(cr, M, M, W, CONTAINERH, R + 7.0 * s, THEME.panelShadowSize * s, THEME.panelShadow, 0.0);
            roundedRect(cr, M, M, W, CONTAINERH, R + THEME.smallRounding(7.0) * s);
            cairo_pattern_t* fill = cairo_pattern_create_linear(0, M, 0, M + CONTAINERH);
            const auto       TOP  = mix(THEME.panel, CHyprColor{1, 1, 1, THEME.panel.a}, 0.035F);
            cairo_pattern_add_color_stop_rgba(fill, 0, TOP.r, TOP.g, TOP.b, TOP.a);
            cairo_pattern_add_color_stop_rgba(fill, 1, THEME.panel.r, THEME.panel.g, THEME.panel.b, THEME.panel.a);
            cairo_set_source(cr, fill);
            cairo_fill_preserve(cr);
            cairo_pattern_destroy(fill);
            setColor(cr, THEME.edge);
            cairo_set_line_width(cr, 1.0 * s);
            cairo_stroke(cr);
        }

        const double X = M + PAD * s;
        double       y = M + PAD * s;

        if (TUNER)
            searchField(cr, X, y, INNERW, SEARCHH, s, THEME, STATE.tunerQuery.empty() ? "" : caseMarkup(STATE.tunerQuery), ui("Tune the look  //  type to filter"),
                        STATE.caretVisible);
        else
            searchField(cr, X, y, INNERW, SEARCHH, s, THEME, STATE.query.empty() ? "" : caseMarkup(STATE.query), ui(STATE.switcher ? "Recent windows" : "Search windows"),
                        STATE.caretVisible);
        y += SEARCHH;

        if (TUNER) {
            y += GAP * s;
            if (STATE.tunerResults.empty()) {
                card(cr, X, y, INNERW, ROWH, R, THEME);
                const STextStyle NOTE{.px = THEME.titleSize * s, .weight = PANGO_WEIGHT_MEDIUM, .spacing = 1.5 * s};
                drawText(cr, NOTE, ui("No setting matches “") + caseMarkup(STATE.tunerQuery) + "”", X + 22.0 * s, y + ROWH / 2.0, THEME.textDim, INNERW - 44.0 * s);
            }
            for (int row = 0; row < ROWS && OFFSET + row < COUNT; ++row) {
                const int INDEX = OFFSET + row;
                tunerRow(cr, Tuning::params()[STATE.tunerResults[INDEX]], X, y + row * (ROWH + GAP * s), INNERW, ROWH, s, INDEX == STATE.tunerSelected, THEME);
            }
            y += ROWS * ROWH + (ROWS - 1) * GAP * s;

            // What the selected setting does, so no row is a guess.
            const STextStyle FOOT{.px = THEME.detailSize * s, .weight = PANGO_WEIGHT_NORMAL, .spacing = 1.4 * s};
            std::string      about = ui(std::format("{} of {}", COUNT == 0 ? 0 : STATE.tunerSelected + 1, COUNT));
            if (COUNT > 0)
                about += "  //  " + ui(Tuning::params()[STATE.tunerResults[STATE.tunerSelected]].description);
            drawText(cr, FOOT, about, X + 14.0 * s, y + GAP * s + (FOOTH - GAP * s) / 2.0, THEME.textDim, INNERW - 28.0 * s);
            y += FOOTH;
        }

        if (LIST) {
            const STextStyle TITLE{.px = THEME.titleSize * s, .weight = PANGO_WEIGHT_MEDIUM, .spacing = 1.5 * s};
            const STextStyle TITLESEL{.px = THEME.titleSize * s, .weight = PANGO_WEIGHT_BOLD, .spacing = 1.5 * s};
            const STextStyle META{.px = THEME.detailSize * s, .weight = PANGO_WEIGHT_NORMAL, .spacing = 1.3 * s};
            const STextStyle HINT{.px = (THEME.detailSize + 1.0) * s, .weight = PANGO_WEIGHT_NORMAL, .spacing = 1.2 * s};
            const STextStyle BADGE{.px = (THEME.detailSize + 1.0) * s, .weight = PANGO_WEIGHT_BOLD, .spacing = 1.8 * s};
            const double     WELL = std::clamp(THEME.rowH * 0.62, 16.0, 72.0) * s;
            // Title over detail, centered as a pair in the row.
            const double TITLEH = THEME.titleSize * 1.25 * s, DETAILH = THEME.detailSize * 1.25 * s, LINEGAP = 3.5 * s;
            const double TITLEDY  = -(TITLEH + LINEGAP + DETAILH) / 2.0 + TITLEH / 2.0;
            const double DETAILDY = (TITLEH + LINEGAP + DETAILH) / 2.0 - DETAILH / 2.0;

            y += GAP * s;
            if (STATE.results.empty()) {
                card(cr, X, y, INNERW, ROWH, R, THEME);
                const double MID = y + ROWH / 2.0;
                drawText(cr, TITLE, ui("No match for “") + caseMarkup(STATE.query) + "”", X + 22.0 * s, MID + TITLEDY, THEME.text, INNERW - 44.0 * s);
                drawText(cr, META, ui("Backspace edits  //  Esc clears"), X + 22.0 * s, MID + DETAILDY, THEME.textDim);
            }

            for (int row = 0; row < ROWS && OFFSET + row < COUNT; ++row) {
                const int   INDEX  = OFFSET + row;
                const auto& RESULT = STATE.results[INDEX];
                const auto  WINDOW = RESULT.window.lock();
                if (!WINDOW)
                    continue;
                const bool   SELECTED = INDEX == STATE.selected;
                const double RY       = y + row * (ROWH + GAP * s);
                const double MID      = RY + ROWH / 2.0;
                rows.push_back({.box = CBox{X, RY, INNERW, ROWH}, .index = INDEX, .window = WINDOW});

                if (SELECTED) {
                    roundedRect(cr, X, RY, INNERW, ROWH, R);
                    setColor(cr, THEME.accent);
                    cairo_fill(cr);
                } else
                    card(cr, X, RY, INNERW, ROWH, R, THEME);

                iconWell(cr, WINDOW, X + 11.0 * s, MID - WELL / 2.0, WELL, s, SELECTED, THEME);

                // Right edge: the accent row's black badge, or a quick-jump key.
                double rightEdge = X + INNERW - 16.0 * s;
                if (SELECTED) {
                    const auto   TEXT   = ui("Enter");
                    const double BADGEW = measureText(BADGE, TEXT) + 26.0 * s;
                    const double BADGEH = std::min(34.0, THEME.rowH * 0.59) * s;
                    roundedRect(cr, rightEdge - BADGEW + 4.0 * s, MID - BADGEH / 2.0, BADGEW, BADGEH, std::min(THEME.smallRounding(7.0) * s, BADGEH / 2.0));
                    cairo_set_source_rgba(cr, 0.03, 0.03, 0.03, 1.0);
                    cairo_fill(cr);
                    drawText(cr, BADGE, TEXT, rightEdge - BADGEW + 4.0 * s + 13.0 * s, MID, THEME.accent);
                    rightEdge -= BADGEW + 12.0 * s;
                } else if (row < 9) {
                    const auto   TEXT  = std::format("[ ⌃{} ]", row + 1);
                    const double HINTW = measureText(HINT, TEXT);
                    drawText(cr, HINT, TEXT, rightEdge - HINTW, MID, THEME.textFaint);
                    rightEdge -= HINTW + 16.0 * s;
                }

                const double TX          = X + 11.0 * s + WELL + 16.0 * s;
                const double TMAX        = rightEdge - TX;
                const auto   ON          = SELECTED ? THEME.onAccent : THEME.text;
                const auto   TITLEMARKUP = matchedMarkup(Navigator::displayTitle(WINDOW), RESULT.titleMatches, SELECTED ? std::nullopt : std::optional<CHyprColor>{THEME.accent});
                drawText(cr, SELECTED ? TITLESEL : TITLE, TITLEMARKUP, TX, MID + TITLEDY, ON, TMAX);

                auto meta = matchedMarkup(Navigator::displayClass(WINDOW), RESULT.classMatches, SELECTED ? std::nullopt : std::optional<CHyprColor>{THEME.accent});
                if (const auto HINTTEXT = directionHint(WINDOW, view); !HINTTEXT.empty())
                    meta += "  //  " + ui(HINTTEXT);
                drawText(cr, META, meta, TX, MID + DETAILDY, SELECTED ? withAlpha(THEME.onAccent, 0.72F) : THEME.textDim, TMAX);
            }
            y += ROWS * ROWH + (ROWS - 1) * GAP * s;

            if (MORE) {
                const STextStyle MORESTYLE{.px = THEME.detailSize * s, .weight = PANGO_WEIGHT_NORMAL, .spacing = 1.6 * s};
                drawText(cr, MORESTYLE, ui(std::format("+{} more  //  keep typing or ↓", COUNT - OFFSET - ROWS)), X + 14.0 * s, y + GAP * s + (FOOTH - GAP * s) / 2.0,
                         THEME.textFaint);
                y += FOOTH;
            }
        }

        if (HELP) {
            y += GAP * s;
            drawHelp(cr, X, y, INNERW, HELPH, s, THEME);
            y += HELPH;
        }

        cairo_destroy(cr);
        auto uploaded = upload(surface);
        cairo_surface_destroy(surface);
        if (!uploaded)
            return false;

        const Vector2D FULL = view.monitorSize * view.scale;
        g_palette.key       = KEY;
        g_palette.texture   = uploaded;
        g_palette.panels    = std::move(panels);
        g_palette.rows      = std::move(rows);
        g_palette.box       = CBox{std::round((FULL.x - TEXW) / 2.0), std::round(FULL.y * THEME.top - M), sc<double>(TEXW), sc<double>(TEXH)};
        texture             = g_palette.texture;
        box                 = g_palette.box;
        return true;
    }

    double selectionFocusY(const Vector2D& monitorSize) {
        const auto&  THEME  = theme();
        const double TOP    = monitorSize.y * THEME.top;
        const double BOTTOM = TOP + (THEME.panelPad * 2.0 + THEME.searchH + GAP + THEME.rows * THEME.rowH + (THEME.rows - 1) * GAP + footerHeight(THEME)) * THEME.hudScale;
        return std::clamp((BOTTOM + monitorSize.y) / 2.0, monitorSize.y / 2.0, monitorSize.y * 0.66);
    }

    int paletteHit(const Vector2D& point, PHLWINDOW* window) {
        if (!g_palette.texture || !Navigator::isOpen())
            return PALETTE_MISS;
        const auto LOCAL = point - g_palette.box.pos();
        for (const auto& row : g_palette.rows) {
            if (!row.box.containsPoint(LOCAL))
                continue;
            // The row names the window it showed, even if the results have
            // been re-ranked since that frame.
            if (window)
                *window = row.window.lock();
            return row.index;
        }
        for (const auto& panel : g_palette.panels) {
            if (panel.containsPoint(LOCAL))
                return PALETTE_PANEL;
        }
        return PALETTE_MISS;
    }

    void dropPalette() {
        g_palette = SCachedPalette{};
    }
}
