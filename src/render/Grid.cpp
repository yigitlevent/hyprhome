#include "canvas/Internal.hpp"

// The dots or lines that move with the canvas.

void CScrollOverview::renderCanvasGrid(PHLMONITOR monitor, float renderScale) {
    if (!ScrollOverview::Config::getCanvasGridEnabled() || !monitor)
        return;

    const float TRANSITION = overviewProgress();
    float       OPACITY    = ScrollOverview::Config::getCanvasGridOpacity() * TRANSITION;
    const float SPACING    = ScrollOverview::Config::getCanvasGridSize() * std::max(renderScale, 0.01F) * std::max(monitor->m_scale, 0.01F);
    const float LINEWIDTH  = std::max(1.F, sc<float>(ScrollOverview::Config::getCanvasGridWidth()) * monitor->m_scale);
    if (OPACITY <= 0.001F || SPACING <= 0.01F)
        return;

    const auto FULLSIZE = monitor->m_size * monitor->m_scale;
    const auto ORIGIN   = getOverviewGlobalBox(CBox{{}, {1.F, 1.F}}, monitor, renderScale, viewOffset->value(), false).pos();

    // Level of detail: once marks would crowd closer than this, show every
    // other one and cross-fade the in-between level, as map apps do. Every
    // level stays anchored to the world origin, so marks never jump.
    const bool  DOTS    = ScrollOverview::Config::getCanvasGridStyle() == 1;
    const float MINCELL = (DOTS ? 14.F : 12.F) * std::max(monitor->m_scale, 1.F);
    float       cell    = SPACING;
    while (cell < MINCELL)
        cell *= 2.F;
    const float T    = std::clamp((cell - MINCELL) / (MINCELL * 0.5F), 0.F, 1.F);
    const float FINE = T * T * (3.F - 2.F * T);

    // Sub-two-logical-pixel dots are unstable when the camera and barrel
    // shader both resample them; keep a 3-device-pixel floor.
    const float MARK = DOTS ? std::max(3.F, std::round(std::max(0.01F, ScrollOverview::Config::getCanvasGridDotSize() * monitor->m_scale))) : LINEWIDTH;
    const auto  TILE = SpatialOverview::Hud::gridTile(cell, MARK, FINE, DOTS ? 1 : 0);
    if (!TILE)
        return;

    // The whole grid is one quad sampling a repeating 2x2-cell tile, instead
    // of one draw per mark (tens of thousands on a zoomed-out 4K output).
    // Whatever was queued before it (the dim) has to land first.
    OverviewRender::flushPass(monitor);

    const double SPAN       = cell * 2.0;
    auto&        ctx        = g_pHyprRenderer->context();
    auto&        RENDERDATA = ctx.m_data;
    const auto   PREVIOUSTL = RENDERDATA.primarySurfaceUVTopLeft;
    const auto   PREVIOUSBR = RENDERDATA.primarySurfaceUVBottomRight;
    auto         restoreUV  = Hyprutils::Utils::CScopeGuard([&RENDERDATA, PREVIOUSTL, PREVIOUSBR] {
        RENDERDATA.primarySurfaceUVTopLeft     = PREVIOUSTL;
        RENDERDATA.primarySurfaceUVBottomRight = PREVIOUSBR;
    });
    // The tile's first mark sits at half a cell; map it onto the world origin.
    RENDERDATA.primarySurfaceUVTopLeft     = Vector2D{(cell * 0.5 - ORIGIN.x) / SPAN, (cell * 0.5 - ORIGIN.y) / SPAN};
    RENDERDATA.primarySurfaceUVBottomRight = Vector2D{(FULLSIZE.x + cell * 0.5 - ORIGIN.x) / SPAN, (FULLSIZE.y + cell * 0.5 - ORIGIN.y) / SPAN};

    const CRegion DAMAGE{CBox{{}, monitor->m_transformedSize}};
    g_pHyprRenderer->draw(ctx,
                          CTexPassElement::SRenderData{
                              .tex           = TILE,
                              .box           = CBox{{}, FULLSIZE},
                              .a             = OPACITY,
                              .damage        = DAMAGE,
                              .allowCustomUV = true,
                              .wrapX         = WRAP_REPEAT,
                              .wrapY         = WRAP_REPEAT,
                          },
                          DAMAGE);
}

void CScrollOverview::renderCanvasViewport(PHLMONITOR monitor, float renderScale) {
    if (!ScrollOverview::Config::getCanvasViewportEnabled() || !monitor)
        return;

    const float TRANSITION = overviewProgress();
    if (TRANSITION <= 0.001F)
        return;

    const auto FULLSIZE  = monitor->m_size * monitor->m_scale;
    const CBox FULLBOX   = CBox{{}, FULLSIZE};
    const auto FRAMESIZE = FULLSIZE * std::clamp(renderScale, 0.01F, 1.F);
    const CBox FRAMEBOX  = CBox{FULLBOX.middle() - FRAMESIZE / 2.F, FRAMESIZE}.round();

    auto       scrimColor = CHyprColor{0.F, 0.F, 0.F, ScrollOverview::Config::getCanvasViewportOutsideOpacity() * TRANSITION};
    const auto drawScrim  = [&](const CBox& box) {
        if (box.width <= 0.F || box.height <= 0.F || scrimColor.a <= 0.001F)
            return;
        auto roundedBox = box;
        roundedBox.round();
        CRectPassElement::SRectData scrim;
        scrim.box   = roundedBox;
        scrim.color = scrimColor;
        Render::IHyprRenderer::currentPass(g_pHyprRenderer->context()).add(makeUnique<CRectPassElement>(scrim));
    };

    drawScrim(CBox{0.F, 0.F, FULLSIZE.x, FRAMEBOX.y});
    drawScrim(CBox{0.F, FRAMEBOX.y + FRAMEBOX.height, FULLSIZE.x, FULLSIZE.y - (FRAMEBOX.y + FRAMEBOX.height)});
    drawScrim(CBox{0.F, FRAMEBOX.y, FRAMEBOX.x, FRAMEBOX.height});
    drawScrim(CBox{FRAMEBOX.x + FRAMEBOX.width, FRAMEBOX.y, FULLSIZE.x - (FRAMEBOX.x + FRAMEBOX.width), FRAMEBOX.height});

    auto&                      COLORREF = ScrollOverview::Config::valueRef<Config::IComplexConfigValue>("general:col.active_border");
    Config::CGradientValueData GRADIENT{Colors::WHITE};
    if (COLORREF.good()) {
        if (const auto COLOR = dc<Config::CGradientValueData*>(COLORREF.ptr()); COLOR && !COLOR->m_colors.empty())
            GRADIENT = *COLOR;
    }

    CBorderPassElement::SBorderData border;
    border.box           = FRAMEBOX;
    border.grad1         = GRADIENT;
    border.a             = ScrollOverview::Config::getCanvasViewportBorderOpacity() * TRANSITION;
    border.borderSize    = sc<int>(std::round(ScrollOverview::Config::getCanvasViewportWidth() * monitor->m_scale));
    border.round         = sc<int>(std::round(ScrollOverview::Config::getCanvasViewportRounding() * monitor->m_scale));
    border.outerRound    = border.round;
    border.roundingPower = 2.F;
    Render::IHyprRenderer::currentPass(g_pHyprRenderer->context()).add(makeUnique<CBorderPassElement>(border));
}
