#include "render/WindowParts.hpp"

// The tab bar of grouped windows.
namespace OverviewWindow {
    void renderOverviewGroupTabIndicators(PHLMONITOR monitor, const PHLWINDOW& window, const CBox& windowBox, const SOverviewWindowMetrics& metrics, float alpha) {
        if (!monitor || !window || !window->grouping().group() || window->grouping().group()->size() < 1)
            return;

        const auto PINDICATORHEIGHT = ScrollOverview::Config::getValue<int>("group:groupbar:indicator_height");
        const auto PINDICATORGAP    = ScrollOverview::Config::getValue<int>("group:groupbar:indicator_gap");
        const auto PHEIGHT          = ScrollOverview::Config::getValue<int>("group:groupbar:height");
        const auto PGRADIENTS       = ScrollOverview::Config::getValue<bool>("group:groupbar:gradients");
        const auto PRENDERTITLES    = ScrollOverview::Config::getValue<bool>("group:groupbar:render_titles");
        const auto PSTACKED         = ScrollOverview::Config::getValue<bool>("group:groupbar:stacked");
        const auto PROUNDING        = ScrollOverview::Config::getValue<int>("group:groupbar:rounding");
        const auto PROUNDINGPOWER   = ScrollOverview::Config::getValue<float>("group:groupbar:rounding_power");
        const auto POUTERGAP        = ScrollOverview::Config::getValue<int>("group:groupbar:gaps_out");
        const auto PINNERGAP        = ScrollOverview::Config::getValue<int>("group:groupbar:gaps_in");

        if (PINDICATORHEIGHT <= 0)
            return;

        const bool  GROUPSLOCKED  = Desktop::windowState() && Desktop::windowState()->groupsLocked();
        const bool  groupLocked   = window->grouping().group()->locked() || GROUPSLOCKED;
        const auto  groupWindows  = window->grouping().group()->windows();
        const auto  focusedWindow = Desktop::focusState()->window();
        const float indicatorH    = sc<float>(PINDICATORHEIGHT) * metrics.pxScale;
        const float outerGap      = sc<float>(POUTERGAP) * metrics.pxScale;
        const float innerGap      = sc<float>(PINNERGAP) * metrics.pxScale;
        const float oneBarHeight  = sc<float>(POUTERGAP + PINDICATORHEIGHT + PINDICATORGAP + ((PGRADIENTS || PRENDERTITLES) ? PHEIGHT : 0)) * metrics.pxScale;
        const int   rounding      = sc<int>(std::round(PROUNDING * metrics.pxScale));
        CBox        indicatorArea = windowBox.copy().expand(metrics.borderPxScaled);
        indicatorArea.y -= metrics.hyprbarHeightPxScaled;
        auto* const GROUPCOLACTIVE       = sc<Config::CGradientValueData*>(ScrollOverview::Config::valueRef<Config::IComplexConfigValue>("group:groupbar:col.active").ptr());
        auto* const GROUPCOLINACTIVE     = sc<Config::CGradientValueData*>(ScrollOverview::Config::valueRef<Config::IComplexConfigValue>("group:groupbar:col.inactive").ptr());
        auto* const GROUPCOLACTIVELOCKED = sc<Config::CGradientValueData*>(ScrollOverview::Config::valueRef<Config::IComplexConfigValue>("group:groupbar:col.locked_active").ptr());
        auto* const GROUPCOLINACTIVELOCKED =
            sc<Config::CGradientValueData*>(ScrollOverview::Config::valueRef<Config::IComplexConfigValue>("group:groupbar:col.locked_inactive").ptr());
        const auto* const COLACTIVE   = groupLocked ? GROUPCOLACTIVELOCKED : GROUPCOLACTIVE;
        const auto* const COLINACTIVE = groupLocked ? GROUPCOLINACTIVELOCKED : GROUPCOLINACTIVE;

        float xoff = 0.F;
        float yoff = 0.F;

        for (size_t i = 0; i < groupWindows.size(); ++i) {
            const size_t windowIdx = PSTACKED ? groupWindows.size() - i - 1 : i;
            const auto   member    = groupWindows[windowIdx].lock();
            if (!member)
                continue;

            CHyprColor color = member == focusedWindow ? COLACTIVE->m_colors[0] : COLINACTIVE->m_colors[0];

            color.a *= alpha;
            if (color.a <= 0.F)
                continue;

            CBox box;
            if (PSTACKED) {
                box = {indicatorArea.x, indicatorArea.y - yoff - outerGap - indicatorH, indicatorArea.width, indicatorH};
                yoff += oneBarHeight;
            } else {
                const float barWidth = (indicatorArea.width - innerGap * (groupWindows.size() - 1)) / groupWindows.size();
                box                  = {indicatorArea.x + xoff, indicatorArea.y - outerGap - indicatorH, barWidth, indicatorH};
                xoff += innerGap + barWidth;
            }

            box.round();
            if (box.empty())
                continue;

            CRectPassElement::SRectData data;
            data.box           = box;
            data.color         = color;
            data.round         = rounding;
            data.roundingPower = PROUNDINGPOWER;
            Render::IHyprRenderer::currentPass(g_pHyprRenderer->context()).add(makeUnique<CRectPassElement>(data));
        }
    }

    void renderOverviewGroupTabTitles(PHLMONITOR monitor, const PHLWINDOW& window, const CBox& windowBox, const SOverviewWindowMetrics& metrics, float alpha) {
        if (!monitor || !window || !window->grouping().group() || window->grouping().group()->size() < 1 || alpha <= 0.F)
            return;

        const auto PRENDERTITLES            = ScrollOverview::Config::getValue<bool>("group:groupbar:render_titles");
        const auto PTITLEFONTSIZE           = ScrollOverview::Config::getValue<int>("group:groupbar:font_size");
        const auto PHEIGHT                  = ScrollOverview::Config::getValue<int>("group:groupbar:height");
        const auto PINDICATORGAP            = ScrollOverview::Config::getValue<int>("group:groupbar:indicator_gap");
        const auto PINDICATORHEIGHT         = ScrollOverview::Config::getValue<int>("group:groupbar:indicator_height");
        const auto PSTACKED                 = ScrollOverview::Config::getValue<bool>("group:groupbar:stacked");
        const auto POUTERGAP                = ScrollOverview::Config::getValue<int>("group:groupbar:gaps_out");
        const auto PINNERGAP                = ScrollOverview::Config::getValue<int>("group:groupbar:gaps_in");
        const auto PTEXTOFFSET              = ScrollOverview::Config::getValue<int>("group:groupbar:text_offset");
        const auto PTEXTPADDING             = ScrollOverview::Config::getValue<int>("group:groupbar:text_padding");
        const auto PTEXTCOLORACTIVE         = ScrollOverview::Config::getValue<int>("group:groupbar:text_color");
        const auto PTEXTCOLORINACTIVE       = ScrollOverview::Config::getValue<int>("group:groupbar:text_color_inactive");
        const auto PTEXTCOLORLOCKEDACTIVE   = ScrollOverview::Config::getValue<int>("group:groupbar:text_color_locked_active");
        const auto PTEXTCOLORLOCKEDINACTIVE = ScrollOverview::Config::getValue<int>("group:groupbar:text_color_locked_inactive");

        if (!PRENDERTITLES || PHEIGHT <= 0)
            return;

        const bool  GROUPSLOCKED  = Desktop::windowState() && Desktop::windowState()->groupsLocked();
        const bool  groupLocked   = window->grouping().group()->locked() || GROUPSLOCKED;
        const auto  groupWindows  = window->grouping().group()->windows();
        const auto  focusedWindow = Desktop::focusState()->window();
        const float outerGap      = sc<float>(POUTERGAP) * metrics.pxScale;
        const float innerGap      = sc<float>(PINNERGAP) * metrics.pxScale;
        const float oneBarHeight  = sc<float>(POUTERGAP + PINDICATORHEIGHT + PINDICATORGAP + PHEIGHT) * metrics.pxScale;
        const float titleHeight   = sc<float>(PHEIGHT) * metrics.pxScale;
        const float textPadding   = sc<float>(PTEXTPADDING) * metrics.pxScale;
        const float textOffset    = sc<float>(PTEXTOFFSET) * metrics.pxScale;
        const int   fontSizePx    = std::max(1, sc<int>(std::round(PTITLEFONTSIZE * metrics.pxScale)));

        CBox titleArea = windowBox.copy().expand(metrics.borderPxScaled);
        titleArea.y -= metrics.hyprbarHeightPxScaled;

        const CHyprColor COLORACTIVE         = CHyprColor(PTEXTCOLORACTIVE);
        const CHyprColor COLORINACTIVE       = PTEXTCOLORINACTIVE == -1 ? COLORACTIVE : CHyprColor(PTEXTCOLORINACTIVE);
        const CHyprColor COLORLOCKEDACTIVE   = PTEXTCOLORLOCKEDACTIVE == -1 ? COLORACTIVE : CHyprColor(PTEXTCOLORLOCKEDACTIVE);
        const CHyprColor COLORLOCKEDINACTIVE = PTEXTCOLORLOCKEDINACTIVE == -1 ? COLORINACTIVE : CHyprColor(PTEXTCOLORLOCKEDINACTIVE);
        const auto       FONTWEIGHTACTIVE =
            sc<Config::CFontWeightConfigValueData*>(ScrollOverview::Config::valueRef<Config::IComplexConfigValue>("group:groupbar:font_weight_active").ptr());
        const auto FONTWEIGHTINACTIVE =
            sc<Config::CFontWeightConfigValueData*>(ScrollOverview::Config::valueRef<Config::IComplexConfigValue>("group:groupbar:font_weight_inactive").ptr());
        const auto TITLEFONTFAMILY = ScrollOverview::Config::getValue<std::string>("group:groupbar:font_family");
        const auto FONTFAMILY      = TITLEFONTFAMILY != STRVAL_EMPTY ? TITLEFONTFAMILY : ScrollOverview::Config::getValue<std::string>("misc:font_family");

        float xoff = 0.F;
        float yoff = 0.F;

        for (size_t i = 0; i < groupWindows.size(); ++i) {
            const size_t windowIdx = PSTACKED ? groupWindows.size() - i - 1 : i;
            const auto   member    = groupWindows[windowIdx].lock();
            if (!member)
                continue;

            const float barWidth = PSTACKED ? titleArea.width : (titleArea.width - innerGap * (groupWindows.size() - 1)) / groupWindows.size();

            CBox box;
            if (PSTACKED) {
                box = {titleArea.x, titleArea.y - yoff - outerGap - titleHeight - sc<float>(PINDICATORHEIGHT) * metrics.pxScale - sc<float>(PINDICATORGAP) * metrics.pxScale,
                       titleArea.width, titleHeight};
                yoff += oneBarHeight;
            } else {
                box = {titleArea.x + xoff, titleArea.y - outerGap - titleHeight - sc<float>(PINDICATORHEIGHT) * metrics.pxScale - sc<float>(PINDICATORGAP) * metrics.pxScale,
                       barWidth, titleHeight};
                xoff += innerGap + barWidth;
            }

            box.round();
            if (box.empty())
                continue;

            CHyprColor textColor;
            const bool isCurrent = member == focusedWindow;
            if (groupLocked)
                textColor = isCurrent ? COLORLOCKEDACTIVE : COLORLOCKEDINACTIVE;
            else
                textColor = isCurrent ? COLORACTIVE : COLORINACTIVE;

            textColor.a *= alpha;
            if (textColor.a <= 0.F)
                continue;

            const int maxWidth = std::max(1, sc<int>(std::round(box.width - textPadding * 2.F)));
            auto      titleTex = g_pHyprRenderer->renderText(member->metadata().title(), textColor, fontSizePx, false, FONTFAMILY, maxWidth,
                                                             isCurrent ? FONTWEIGHTACTIVE->m_value : FONTWEIGHTINACTIVE->m_value);
            if (!titleTex || !titleTex->ok())
                continue;

            CBox textBox = box;
            textBox.y += std::ceil((box.height - titleTex->m_size.y) / 2.0 - textOffset);
            textBox.height = titleTex->m_size.y;
            textBox.width  = titleTex->m_size.x;
            textBox.x += std::round((box.width + textPadding) / 2.0 - (titleTex->m_size.x + textPadding) / 2.0);
            textBox.round();

            CTexPassElement::SRenderData data;
            data.tex = titleTex;
            data.box = textBox;
            data.a   = 1.F;
            Render::IHyprRenderer::currentPass(g_pHyprRenderer->context()).add(makeUnique<CTexPassElement>(data));
        }
    }
}
