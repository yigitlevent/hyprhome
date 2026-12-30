#include "search/Draw.hpp"

#include <algorithm>
#include <cairo/cairo.h>
#include <cmath>
#include <format>
#include <glib.h>
#include <optional>
#include <pango/pangocairo.h>

#include <hyprland/src/desktop/view/window/Window.hpp>
#include <hyprland/src/render/Renderer.hpp>
#include <hyprland/src/render/Texture.hpp>

#include "search/Icons.hpp"

// Shapes, text and icons drawn with cairo and pango.
namespace Hyprhome::Hud {
    namespace {
        cairo_surface_t* g_measureSurface = nullptr;

        cairo_t* g_measure = nullptr;
    }

    void setColor(cairo_t* cr, const CHyprColor& color, float alphaScale) {
        cairo_set_source_rgba(cr, color.r, color.g, color.b, std::clamp(color.a * alphaScale, 0.0, 1.0));
    }

    void roundedRect(cairo_t* cr, double x, double y, double w, double h, double r) {
        r = std::max(0.0, std::min({r, w / 2.0, h / 2.0}));
        cairo_new_sub_path(cr);
        cairo_arc(cr, x + w - r, y + r, r, -M_PI / 2.0, 0.0);
        cairo_arc(cr, x + w - r, y + h - r, r, 0.0, M_PI / 2.0);
        cairo_arc(cr, x + r, y + h - r, r, M_PI / 2.0, M_PI);
        cairo_arc(cr, x + r, y + r, r, M_PI, 3.0 * M_PI / 2.0);
        cairo_close_path(cr);
    }

    // A soft drop shadow from layered strokes, to lift the container off
    // the canvas without a blur pass.
    void shadow(cairo_t* cr, double x, double y, double w, double h, double r, double spread, double strength, double drop) {
        constexpr int LAYERS = 10;
        for (int i = LAYERS; i >= 1; --i) {
            const double T = sc<double>(i) / LAYERS;
            const double E = spread * T;
            roundedRect(cr, x - E, y - E + spread * drop, w + E * 2.0, h + E * 2.0, r + E);
            cairo_set_source_rgba(cr, 0, 0, 0, std::min(1.0, 0.16 * strength * std::pow(1.0 - T, 1.6)));
            cairo_set_line_width(cr, spread / LAYERS * 2.2);
            cairo_stroke(cr);
        }
    }

    // Rows read as smoky glass: a little lighter toward the top left.
    void card(cairo_t* cr, double x, double y, double w, double h, double r, const STheme& theme) {
        roundedRect(cr, x, y, w, h, r);
        cairo_pattern_t* fill = cairo_pattern_create_linear(x, y, x + w, y + h);
        const auto       LEFT = mix(theme.card, CHyprColor{1, 1, 1, theme.card.a}, 0.045F);
        cairo_pattern_add_color_stop_rgba(fill, 0, LEFT.r, LEFT.g, LEFT.b, LEFT.a);
        cairo_pattern_add_color_stop_rgba(fill, 1, theme.card.r, theme.card.g, theme.card.b, theme.card.a);
        cairo_set_source(cr, fill);
        cairo_fill_preserve(cr);
        cairo_pattern_destroy(fill);
        setColor(cr, theme.edge);
        cairo_set_line_width(cr, 1.0);
        cairo_stroke(cr);
    }

    static PangoLayout* layoutFor(cairo_t* cr, const STextStyle& style, const std::string& markup, double maxWidth = -1, PangoEllipsizeMode ellipsize = PANGO_ELLIPSIZE_END) {
        PangoLayout*          layout = pango_cairo_create_layout(cr);
        PangoFontDescription* desc   = pango_font_description_from_string(g_theme.font.c_str());
        pango_font_description_set_absolute_size(desc, style.px * PANGO_SCALE);
        pango_font_description_set_weight(desc, style.weight);
        pango_layout_set_font_description(layout, desc);
        pango_font_description_free(desc);
        pango_layout_set_single_paragraph_mode(layout, true);
        // pango measures letter spacing in 1/1024 pt; cairo runs at 96 dpi.
        const double SPACING = style.spacing * g_theme.tracking;
        const auto   SPACED  = SPACING > 0 ? std::format("<span letter_spacing=\"{}\">{}</span>", sc<int>(SPACING * 768.0), markup) : markup;
        pango_layout_set_markup(layout, SPACED.c_str(), -1);
        if (maxWidth > 0) {
            pango_layout_set_width(layout, sc<int>(maxWidth * PANGO_SCALE));
            pango_layout_set_ellipsize(layout, ellipsize);
        }
        return layout;
    }

    static Vector2D layoutSize(PangoLayout* layout) {
        PangoRectangle logical;
        pango_layout_get_pixel_extents(layout, nullptr, &logical);
        return {sc<double>(logical.width), sc<double>(logical.height)};
    }

    // Draws markup vertically centered on cy. Returns its advance width.
    double drawText(cairo_t* cr, const STextStyle& style, const std::string& markup, double x, double cy, const CHyprColor& color, double maxWidth, PangoEllipsizeMode ellipsize) {
        if (markup.empty())
            return 0.0;
        PangoLayout* layout = layoutFor(cr, style, markup, maxWidth, ellipsize);
        const auto   SIZE   = layoutSize(layout);
        setColor(cr, color);
        cairo_move_to(cr, x, cy - SIZE.y / 2.0);
        pango_cairo_show_layout(cr, layout);
        g_object_unref(layout);
        return SIZE.x;
    }

    double measureText(const STextStyle& style, const std::string& markup) {
        if (!g_measure) {
            g_measureSurface = cairo_image_surface_create(CAIRO_FORMAT_ARGB32, 1, 1);
            g_measure        = cairo_create(g_measureSurface);
        }
        PangoLayout* layout = layoutFor(g_measure, style, markup);
        const double WIDTH  = layoutSize(layout).x;
        g_object_unref(layout);
        return WIDTH;
    }

    std::string escape(const std::string& text) {
        gchar*      escaped = g_markup_escape_text(text.c_str(), sc<gssize>(text.size()));
        std::string result  = escaped ? escaped : "";
        g_free(escaped);
        return result;
    }

    static std::string validUtf8(const std::string& text) {
        if (g_utf8_validate(text.c_str(), sc<gssize>(text.size()), nullptr))
            return text;
        gchar*      valid  = g_utf8_make_valid(text.c_str(), sc<gssize>(text.size()));
        std::string result = valid ? valid : "";
        g_free(valid);
        return result;
    }

    // Uppercase one codepoint at a time, so match positions (codepoint
    // indices into the original text) still line up.
    static std::string upper(const std::string& rawText) {
        const auto  TEXT = validUtf8(rawText);
        std::string out;
        out.reserve(TEXT.size());
        for (const char* p = TEXT.c_str(); *p; p = g_utf8_next_char(p)) {
            char      buffer[8];
            const int LENGTH = g_unichar_to_utf8(g_unichar_toupper(g_utf8_get_char(p)), buffer);
            out.append(buffer, LENGTH);
        }
        return out;
    }

    // The HUD's case: capitals, or the text as written.
    std::string caseText(const std::string& text) {
        return g_theme.uppercase ? upper(text) : validUtf8(text);
    }

    std::string caseMarkup(const std::string& text) {
        return escape(caseText(text));
    }

    // Fixed interface text, written in sentence case and set in the
    // HUD's case.
    std::string ui(const std::string& text) {
        return caseMarkup(text);
    }

    // Uppercase markup with matched characters picked out, either in a
    // color or (on the accent row) underlined.
    std::string matchedMarkup(const std::string& rawText, const std::vector<size_t>& matches, const std::optional<CHyprColor>& color) {
        const auto  TEXT = caseText(rawText);
        const auto  OPEN = color ? "<span foreground=\"" + hex(*color) + "\" weight=\"bold\">" : std::string{"<span underline=\"single\" weight=\"bold\">"};
        std::string out;
        size_t      index = 0;
        size_t      next  = 0;
        bool        inHit = false;
        for (const char* p = TEXT.c_str(); *p; p = g_utf8_next_char(p), ++index) {
            const char* END = g_utf8_next_char(p);
            const bool  HIT = next < matches.size() && matches[next] == index;
            if (HIT)
                ++next;
            if (HIT && !inHit)
                out += OPEN;
            if (!HIT && inHit)
                out += "</span>";
            inHit = HIT;
            out += escape(std::string{p, sc<size_t>(END - p)});
        }
        if (inHit)
            out += "</span>";
        return out;
    }

    SP<Render::ITexture> upload(cairo_surface_t* surface) {
        cairo_surface_flush(surface);
        if (!g_pHyprRenderer)
            return nullptr;
        auto texture = g_pHyprRenderer->createTexture(surface);
        return texture && texture->ok() ? texture : nullptr;
    }

    void drawIcon(cairo_t* cr, cairo_surface_t* icon, double x, double y, double size) {
        const int W = cairo_image_surface_get_width(icon);
        const int H = cairo_image_surface_get_height(icon);
        if (W <= 0 || H <= 0)
            return;
        const double FIT = size / std::max(W, H);
        cairo_save(cr);
        cairo_translate(cr, x + (size - W * FIT) / 2.0, y + (size - H * FIT) / 2.0);
        cairo_scale(cr, FIT, FIT);
        cairo_set_source_surface(cr, icon, 0, 0);
        cairo_pattern_set_filter(cairo_get_source(cr), CAIRO_FILTER_GOOD);
        cairo_paint(cr);
        cairo_restore(cr);
    }

    // An app icon in a rounded well, or its category code when the app
    // ships no icon.
    void iconWell(cairo_t* cr, const PHLWINDOW& window, double x, double y, double size, double s, bool selected, const STheme& theme) {
        roundedRect(cr, x, y, size, size, theme.smallRounding(8.0) * s);
        if (selected)
            cairo_set_source_rgba(cr, 0.03, 0.03, 0.03, 0.9);
        else
            cairo_set_source_rgba(cr, 1, 1, 1, 0.045);
        cairo_fill(cr);

        const double INNER = std::round(size * 0.68);
        if (auto* icon = Icons::forWindow(window, sc<int>(INNER))) {
            drawIcon(cr, icon, x + (size - INNER) / 2.0, y + (size - INNER) / 2.0, INNER);
            return;
        }
        const STextStyle CODE{.px = 11.0 * s, .weight = PANGO_WEIGHT_BOLD, .spacing = 0.5 * s};
        const auto       TEXT = escape(std::string{Navigator::categoryCode(canvasWindowCategory(window))});
        drawText(cr, CODE, TEXT, x + (size - measureText(CODE, TEXT)) / 2.0, y + size / 2.0, selected ? theme.accent : theme.textDim);
    }

    void dropMeasure() {
        if (g_measure)
            cairo_destroy(g_measure);
        if (g_measureSurface)
            cairo_surface_destroy(g_measureSurface);
        g_measure        = nullptr;
        g_measureSurface = nullptr;
    }
}
