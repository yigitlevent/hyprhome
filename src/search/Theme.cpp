#include "search/Draw.hpp"

#include <algorithm>
#include <cmath>
#include <format>
#include <limits>
#include <optional>

#include <hyprland/src/config/shared/complex/ComplexDataTypes.hpp>

#include "search/Icons.hpp"
#include "settings/Config.hpp"
#include "settings/Tuning.hpp"

// Colors and sizes of the HUD, read from the settings once per frame.
namespace Hyprhome::Hud {
    namespace {
        uint64_t g_themeFrame = std::numeric_limits<uint64_t>::max();

        std::optional<CHyprColor> parseHex(std::string value) {
            value.erase(std::remove_if(value.begin(), value.end(), [](char c) { return c == '#' || c == ' '; }), value.end());
            if (value.starts_with("0x"))
                value = value.substr(2);
            if (value.size() != 6 && value.size() != 8)
                return std::nullopt;
            try {
                const auto PART = [&](size_t i) { return std::stoi(value.substr(i, 2), nullptr, 16) / 255.F; };
                return CHyprColor{PART(0), PART(2), PART(4), value.size() == 8 ? PART(6) : 1.F};
            } catch (...) { return std::nullopt; }
        }

        // Theme borders are often muted; "auto" needs a luminous version of
        // the same hue to hold a row of dark text.
        CHyprColor luminous(const CHyprColor& color) {
            const float MAX = std::max({color.r, color.g, color.b});
            const float MIN = std::min({color.r, color.g, color.b});
            float       h = 0.F, s = 0.F, l = (MAX + MIN) / 2.F;
            if (MAX - MIN > 0.0001F) {
                const float D = MAX - MIN;
                s             = l > 0.5F ? D / (2.F - MAX - MIN) : D / (MAX + MIN);
                if (MAX == color.r)
                    h = (color.g - color.b) / D + (color.g < color.b ? 6.F : 0.F);
                else if (MAX == color.g)
                    h = (color.b - color.r) / D + 2.F;
                else
                    h = (color.r - color.g) / D + 4.F;
                h /= 6.F;
            }
            if (s < 0.12F)
                return CHyprColor{1.F, 0.42F, 0.1F, 1.F};
            s = std::max(s, 0.62F);
            l = std::clamp(l, 0.55F, 0.64F);

            const auto HUE = [](float p, float q, float t) {
                t = t < 0.F ? t + 1.F : t > 1.F ? t - 1.F : t;
                if (t < 1.F / 6.F)
                    return p + (q - p) * 6.F * t;
                if (t < 0.5F)
                    return q;
                if (t < 2.F / 3.F)
                    return p + (q - p) * (2.F / 3.F - t) * 6.F;
                return p;
            };
            const float Q = l < 0.5F ? l * (1.F + s) : l + s - l * s;
            const float P = 2.F * l - Q;
            return CHyprColor{HUE(P, Q, h + 1.F / 3.F), HUE(P, Q, h), HUE(P, Q, h - 1.F / 3.F), 1.F};
        }
    }

    STheme g_theme;

    uint64_t g_frame = 0;

    CHyprColor mix(const CHyprColor& a, const CHyprColor& b, float t) {
        return CHyprColor{a.r + (b.r - a.r) * t, a.g + (b.g - a.g) * t, a.b + (b.b - a.b) * t, a.a + (b.a - a.a) * t};
    }

    CHyprColor withAlpha(CHyprColor color, float alpha) {
        color.a = alpha;
        return color;
    }

    std::string hex(const CHyprColor& color) {
        const auto BYTE = [](float v) { return std::clamp(sc<int>(std::round(v * 255.F)), 0, 255); };
        return std::format("#{:02x}{:02x}{:02x}", BYTE(color.r), BYTE(color.g), BYTE(color.b));
    }

    void refreshTheme() {
        STheme      theme;
        const auto* ACCENTPARAM = Tuning::find("navigator:accent");
        const auto  CONFIGURED  = ACCENTPARAM ? Tuning::text(*ACCENTPARAM) : Hyprhome::Config::getNavigatorAccent();
        CHyprColor  accent{1.F, 0.42F, 0.1F, 1.F};
        const auto  PRESET = Tuning::presetValue(CONFIGURED);
        const auto  VALUE  = PRESET ? *PRESET : CONFIGURED;
        if (const auto PARSED = parseHex(VALUE))
            accent = *PARSED;
        else if (VALUE == "auto") {
            auto& ref = Hyprhome::Config::valueRef<::Config::IComplexConfigValue>("general:col.active_border");
            if (ref.good()) {
                if (const auto GRADIENT = dc<::Config::CGradientValueData*>(ref.ptr()); GRADIENT && !GRADIENT->m_colors.empty())
                    accent = luminous(GRADIENT->m_colors.front());
            }
        }
        accent.a     = 1.F;
        theme.accent = accent;
        // Text on the accent is black or white, whichever contrasts more
        // (WCAG relative luminance).
        const auto  LINEAR    = [](float c) { return c <= 0.04045F ? c / 12.92F : std::pow((c + 0.055F) / 1.055F, 2.4F); };
        const float LUMINANCE = 0.2126F * LINEAR(accent.r) + 0.7152F * LINEAR(accent.g) + 0.0722F * LINEAR(accent.b);
        theme.onAccent        = (LUMINANCE + 0.05F) / 0.05F >= 1.05F / (LUMINANCE + 0.05F) ? CHyprColor{0.035F, 0.035F, 0.035F, 1.F} : CHyprColor{0.97F, 0.97F, 0.97F, 1.F};
        theme.panel           = CHyprColor{0.055F, 0.055F, 0.058F, 0.94F};
        theme.card            = CHyprColor{0.105F, 0.105F, 0.11F, 0.96F};
        theme.edge            = CHyprColor{1.F, 1.F, 1.F, 0.065F};
        theme.text            = CHyprColor{0.93F, 0.93F, 0.93F, 1.F};
        theme.textDim         = CHyprColor{0.56F, 0.56F, 0.57F, 1.F};
        theme.textFaint       = CHyprColor{0.36F, 0.36F, 0.37F, 1.F};
        const auto SETCOLOR = [](const char* name) { return parseHex(Hyprhome::Config::getValue<std::string>(std::string{"plugin:hyprhome:navigator:"} + name)); };
        if (const auto COLOR = SETCOLOR("panel_color")) {
            theme.panel        = *COLOR;
            theme.minimapPanel = *COLOR;
        }
        if (const auto COLOR = SETCOLOR("row_color"))
            theme.card = *COLOR;
        if (const auto COLOR = SETCOLOR("text_color")) {
            theme.text      = withAlpha(*COLOR, 1.F);
            theme.textDim   = CHyprColor{COLOR->r * 0.6F, COLOR->g * 0.6F, COLOR->b * 0.6F, 1.F};
            theme.textFaint = CHyprColor{COLOR->r * 0.4F, COLOR->g * 0.4F, COLOR->b * 0.4F, 1.F};
        }
        theme.font            = Hyprhome::Config::getNavigatorMonoFont();
        if (theme.font.empty())
            theme.font = "Monospace";

        using Tuning::number, Tuning::flag;
        theme.hudScale        = number("navigator:hud_scale");
        theme.width           = number("navigator:width");
        theme.top             = number("navigator:top");
        theme.rows            = std::max(1, sc<int>(number("navigator:rows")));
        theme.rowH            = number("navigator:row_height");
        theme.searchH         = number("navigator:search_height");
        theme.rounding        = number("navigator:rounding");
        theme.tracking        = number("navigator:letter_spacing");
        theme.uppercase       = flag("navigator:uppercase");
        theme.corners         = flag("navigator:corner_labels");
        theme.querySize       = number("navigator:query_size");
        theme.titleSize       = number("navigator:title_size");
        theme.detailSize      = number("navigator:detail_size");
        theme.cornerSize      = number("navigator:corner_size");
        theme.labelSize       = number("navigator:label_size");
        theme.searchBorder    = number("navigator:search_border");
        theme.searchGlow      = number("navigator:search_glow");
        theme.panelPad        = number("navigator:panel_padding");
        theme.panelShadow     = number("navigator:panel_shadow");
        theme.panelShadowSize = number("navigator:panel_shadow_size");
        // Lower panel opacity turns the whole palette to glass, rows included.
        const float PANELALPHA = sc<float>(number("navigator:panel_opacity"));
        theme.panel.a          = PANELALPHA;
        theme.card.a           = std::min(0.96F, PANELALPHA + 0.02F);
        theme.searchEdge       = accent;
        if (const auto EDGE = parseHex(Hyprhome::Config::getValue<std::string>("plugin:hyprhome:navigator:search_border_color")))
            theme.searchEdge = *EDGE;
        theme.searchEdge.a = sc<float>(number("navigator:search_border_opacity"));

        theme.signature = std::format("{}{}{}|{}|{:.3f}|{:.1f}|{:.4f}|{}|{:.1f}|{:.1f}|{:.1f}|{:.2f}|{}{}|{:.2f}|{:.2f}|{:.2f}|{:.2f}|{:.2f}|{:.2f}|{:.2f}|{}{:.2f}",
                                      hex(theme.accent), hex(theme.card), hex(theme.searchEdge), theme.font, theme.hudScale, theme.width, theme.top, theme.rows, theme.rowH,
                                      theme.searchH, theme.rounding, theme.tracking, theme.uppercase, theme.corners, theme.querySize, theme.titleSize, theme.detailSize,
                                      theme.cornerSize, theme.labelSize, theme.searchBorder, theme.searchGlow, PANELALPHA, theme.searchEdge.a) +
            std::format("|{:.1f}|{:.2f}|{:.1f}|{}{}", theme.panelPad, theme.panelShadow, theme.panelShadowSize, hex(theme.panel), hex(theme.text));
        g_theme = theme;
    }

    const STheme& theme() {
        if (g_themeFrame != g_frame) {
            refreshTheme();
            g_themeFrame = g_frame;
        }
        return g_theme;
    }

    void endFrame() {
        ++g_frame;
        trimLabels();
    }

    void shutdown() {
        dropLabels();
        dropPalette();
        Icons::shutdown();
        dropMeasure();
    }
}
