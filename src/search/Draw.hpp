#pragma once

// What the parts of the HUD share: colors, shapes, text and icons.

#include "search/Hud.hpp"

#include <cairo/cairo.h>
#include <optional>
#include <pango/pangocairo.h>

namespace SpatialOverview::Hud {
    extern STheme   g_theme;
    extern uint64_t g_frame;

    struct STextStyle {
        double      px      = 14.0;
        PangoWeight weight  = PANGO_WEIGHT_NORMAL;
        double      spacing = 0.0; // letter spacing, px
    };

    constexpr double GAP = 6.0; // between cards

    // Theme.cpp
    CHyprColor  mix(const CHyprColor& a, const CHyprColor& b, float t);
    CHyprColor  withAlpha(CHyprColor color, float alpha);
    std::string hex(const CHyprColor& color);

    // Draw.cpp
    void                 setColor(cairo_t* cr, const CHyprColor& color, float alphaScale = 1.F);
    void                 roundedRect(cairo_t* cr, double x, double y, double w, double h, double r);
    void                 shadow(cairo_t* cr, double x, double y, double w, double h, double r, double spread, double strength = 1.0, double drop = 0.25);
    void                 card(cairo_t* cr, double x, double y, double w, double h, double r, const STheme& theme);
    double               drawText(cairo_t* cr, const STextStyle& style, const std::string& markup, double x, double cy, const CHyprColor& color, double maxWidth = -1,
                                  PangoEllipsizeMode ellipsize = PANGO_ELLIPSIZE_END);
    double               measureText(const STextStyle& style, const std::string& markup);
    std::string          escape(const std::string& text);
    std::string          caseText(const std::string& text);
    std::string          caseMarkup(const std::string& text);
    std::string          ui(const std::string& text);
    std::string          matchedMarkup(const std::string& rawText, const std::vector<size_t>& matches, const std::optional<CHyprColor>& color);
    SP<Render::ITexture> upload(cairo_surface_t* surface);
    void                 drawIcon(cairo_t* cr, cairo_surface_t* icon, double x, double y, double size);
    void                 iconWell(cairo_t* cr, const PHLWINDOW& window, double x, double y, double size, double s, bool selected, const STheme& theme);
    void                 dropMeasure();

    // Help.cpp
    double helpHeight(double s);
    void   drawHelp(cairo_t* cr, double x, double y, double w, double h, double s, const STheme& theme);

    // Palette.cpp
    void dropPalette();

    // Labels.cpp
    void trimLabels();
    void dropLabels();
}
