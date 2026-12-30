#include "canvas/Internal.hpp"

// Draws the search box and marks the chosen window on the canvas.

void CScrollOverview::renderNavigatorWindowOverlay(PHLMONITOR monitor, PHLWINDOW window, const CBox& windowBox) {
    namespace Navigator = SpatialOverview::Navigator;
    if (!monitor || !window || windowBox.empty() || !Navigator::isOpen())
        return;

    const float FADE = overviewProgress();
    if (FADE <= 0.01F)
        return;

    const float SCALE    = std::max(monitor->m_scale, 0.01F);
    const int   ROUNDING = std::max(0, sc<int>(std::round(ScrollOverview::Config::getValue<int>("decoration:rounding") * SCALE * scale->value())));
    const auto& THEME    = SpatialOverview::Hud::theme();
    const bool  MATCH    = Navigator::isMatch(window);
    const bool  FOCUSED  = getOverviewWindowToShow(Desktop::focusState()->window()) == window;
    const bool  HOVERED  = navigatorHoverWindow.lock() == window;

    if (!MATCH) {
        CRectPassElement::SRectData dim;
        dim.box           = windowBox.copy().round();
        dim.color         = CHyprColor{0.01F, 0.015F, 0.02F, ScrollOverview::Config::getNavigatorDimUnmatched() * FADE};
        dim.round         = ROUNDING;
        dim.roundingPower = 2.F;
        Render::IHyprRenderer::currentPass(g_pHyprRenderer->context()).add(makeUnique<CRectPassElement>(dim));
    } else if (Navigator::queryActive() && !FOCUSED) {
        CBorderPassElement::SBorderData border;
        border.box           = windowBox.copy().expand(1.F * SCALE).round();
        border.grad1         = Config::CGradientValueData{THEME.text};
        border.a             = 0.38F * FADE;
        border.borderSize    = std::max(1, sc<int>(std::round(1.25F * SCALE)));
        border.round         = ROUNDING + border.borderSize;
        border.outerRound    = border.round;
        border.roundingPower = 2.F;
        Render::IHyprRenderer::currentPass(g_pHyprRenderer->context()).add(makeUnique<CBorderPassElement>(border));
    }

    if (HOVERED && !FOCUSED) {
        CBorderPassElement::SBorderData border;
        border.box           = windowBox.copy().expand(2.F * SCALE).round();
        border.grad1         = Config::CGradientValueData{CHyprColor{1.F, 1.F, 1.F, 1.F}};
        border.a             = 0.42F * FADE;
        border.borderSize    = std::max(1, sc<int>(std::round(1.5F * SCALE)));
        border.round         = ROUNDING + border.borderSize * 2;
        border.outerRound    = border.round;
        border.roundingPower = 2.F;
        Render::IHyprRenderer::currentPass(g_pHyprRenderer->context()).add(makeUnique<CBorderPassElement>(border));
    }

    if (!ScrollOverview::Config::getNavigatorLabels())
        return;

    const auto LABEL = SpatialOverview::Hud::label(window, FOCUSED && MATCH, SCALE, sc<float>(windowBox.width) - 16.F * SCALE);
    if (!LABEL.texture || windowBox.height < LABEL.size.y + 16.F * SCALE)
        return;

    CTexPassElement::SRenderData data;
    data.tex = LABEL.texture;
    data.box = CBox{windowBox.x + 8.F * SCALE, windowBox.y + 8.F * SCALE, LABEL.size.x, LABEL.size.y}.round();
    data.a   = FADE * (MATCH ? 1.F : 0.4F);
    Render::IHyprRenderer::currentPass(g_pHyprRenderer->context()).add(makeUnique<CTexPassElement>(data));
}

void CScrollOverview::renderNavigatorReticle(PHLMONITOR monitor, const Time::steady_tp& now) {
    if (!monitor || !SpatialOverview::Navigator::isOpen())
        return;

    const float FADE   = overviewProgress();
    const auto  WINDOW = getOverviewWindowToShow(Desktop::focusState()->window());
    if (FADE <= 0.01F || !shouldShowOverviewWindow(WINDOW) || windowIsPinned(WINDOW) || !SpatialOverview::Navigator::isMatch(WINDOW))
        return;

    const auto BOX = canvasDesktopWindowBox(WINDOW);
    if (BOX.empty() || !overviewBoxIntersectsMonitor(BOX.copy().expand(16.F), monitor))
        return;

    // A crisp accent outline standing a few pixels off the window, like the
    // selected card in the palette.
    const float SCALE    = std::max(monitor->m_scale, 0.01F);
    const int   ROUNDING = std::max(0, sc<int>(std::round(ScrollOverview::Config::getValue<int>("decoration:rounding") * SCALE * scale->value())));
    const float GAP      = std::round(4.F * SCALE);

    CBorderPassElement::SBorderData border;
    border.box           = BOX.copy().expand(GAP).round();
    border.grad1         = Config::CGradientValueData{SpatialOverview::Hud::theme().accent};
    border.a             = FADE;
    border.borderSize    = std::max(2, sc<int>(std::round(2.F * SCALE)));
    border.round         = ROUNDING + sc<int>(GAP);
    border.outerRound    = border.round + border.borderSize;
    border.roundingPower = 2.F;
    Render::IHyprRenderer::currentPass(g_pHyprRenderer->context()).add(makeUnique<CBorderPassElement>(border));
}

void CScrollOverview::renderNavigatorHud(PHLMONITOR monitor) {
    if (!monitor || !showsNavigatorHud())
        return;

    const float PROGRESS = overviewProgress();
    if (PROGRESS <= 0.01F)
        return;

    const Vector2D                           ORIGINOFFSET = returnCamera ? returnCamera->offset : viewOffset->goal();
    const SpatialOverview::Hud::SPaletteView VIEW{
        .monitorSize = monitor->m_size,
        .scale       = monitor->m_scale,
        .zoom        = scale->goal(),
        .origin      = monitor->m_position + ORIGINOFFSET + monitor->m_size * 0.5F,
        .monitorName = monitor->m_name,
    };

    SP<Render::ITexture> texture;
    CBox                 box;
    if (!SpatialOverview::Hud::palette(VIEW, texture, box))
        return;
    SpatialOverview::Hud::SChrome chrome;
    SpatialOverview::Hud::chrome(VIEW, chrome);

    // Ease in with the zoom and settle downward into place.
    const float EASE = PROGRESS * PROGRESS * (3.F - 2.F * PROGRESS);
    box.y -= (1.F - EASE) * 18.F * monitor->m_scale;

    std::vector<SpatialOverview::BarrelShader::SHudRegion> regions;
    for (const auto& region : chrome.regions)
        regions.push_back({.screen = {sc<float>(region.screen.x), sc<float>(region.screen.y), sc<float>(region.screen.width), sc<float>(region.screen.height)}, .uv = region.uv});
    if (SpatialOverview::BarrelShader::updateHud(texture, {sc<float>(box.x), sc<float>(box.y), sc<float>(box.width), sc<float>(box.height)}, EASE, chrome.texture, regions))
        return;

    // Without the lens shader, draw the same layers into the frame.
    CTexPassElement::SRenderData data;
    data.tex = texture;
    data.box = box.round();
    data.a   = EASE;
    Render::IHyprRenderer::currentPass(g_pHyprRenderer->context()).add(makeUnique<CTexPassElement>(data));
    if (!chrome.texture)
        return;

    OverviewRender::flushPass(monitor);
    auto&         ctx        = g_pHyprRenderer->context();
    auto&         RENDERDATA = ctx.m_data;
    const auto    PREVIOUSTL = RENDERDATA.primarySurfaceUVTopLeft;
    const auto    PREVIOUSBR = RENDERDATA.primarySurfaceUVBottomRight;
    const CRegion DAMAGE{CBox{{}, monitor->m_transformedSize}};
    for (const auto& region : chrome.regions) {
        RENDERDATA.primarySurfaceUVTopLeft     = Vector2D{region.uv[0], region.uv[1]};
        RENDERDATA.primarySurfaceUVBottomRight = Vector2D{region.uv[0] + region.uv[2], region.uv[1] + region.uv[3]};
        g_pHyprRenderer->draw(ctx, CTexPassElement::SRenderData{.tex = chrome.texture, .box = region.screen, .a = EASE, .damage = DAMAGE, .allowCustomUV = true}, DAMAGE);
    }
    RENDERDATA.primarySurfaceUVTopLeft     = PREVIOUSTL;
    RENDERDATA.primarySurfaceUVBottomRight = PREVIOUSBR;
}
