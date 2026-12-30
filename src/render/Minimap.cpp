#include "canvas/Internal.hpp"

// The small map in the corner, with the tidy button.

CBox CCanvas::canvasArrangeButtonBox() const {
    const auto MONITOR = pMonitor.lock();
    if (!Hyprhome::Config::getCanvasMinimapEnabled() || !MONITOR || overviewProgress() <= 0.001F)
        return {};

    const float SCALE  = std::max(MONITOR->m_scale, 0.01F);
    const float WIDTH  = Hyprhome::Config::getCanvasMinimapWidth() * SCALE;
    const float HEIGHT = Hyprhome::Config::getCanvasMinimapHeight() * SCALE;
    const float MARGIN = Hyprhome::Config::getCanvasMinimapMargin() * SCALE;
    const float SIZE   = 46.F * SCALE;
    const float GAP    = 10.F * SCALE;
    const auto  FULL   = MONITOR->m_size * SCALE;
    const CBox  PANEL{FULL.x - MARGIN - WIDTH, FULL.y - MARGIN - HEIGHT, WIDTH, HEIGHT};
    return CBox{PANEL.x - GAP - SIZE, PANEL.y + PANEL.height - SIZE, SIZE, SIZE}.round();
}

void CCanvas::renderCanvasMinimap(PHLMONITOR monitor) {
    const float PROGRESS   = overviewProgress();
    const float TRANSITION = PROGRESS;
    if (!Hyprhome::Config::getCanvasMinimapEnabled() || !monitor || TRANSITION <= 0.001F) {
        // The lens shader keeps the last minimap it was given: hide it once.
        if (minimapShown) {
            minimapShown = false;
            Hyprhome::BarrelShader::updateMinimap(Hyprhome::BarrelShader::SMinimapData{});
        }
        return;
    }
    minimapShown = true;

    const float ZOOM          = std::max(scale->value(), 0.01F);
    const auto  CENTERLOGICAL = monitor->m_size / 2.F;
    const CBox  VIEWPORTWORLD{
        monitor->m_position + viewOffset->value() + CENTERLOGICAL - CENTERLOGICAL * (1.F / ZOOM),
        monitor->m_size * (1.F / ZOOM),
    };

    std::optional<CBox> worldBounds;
    const auto          includeWorldBox = [&worldBounds](const CBox& box) {
        if (box.empty())
            return;
        if (!worldBounds) {
            worldBounds = box;
            return;
        }

        const float LEFT   = std::min(sc<float>(worldBounds->x), sc<float>(box.x));
        const float TOP    = std::min(sc<float>(worldBounds->y), sc<float>(box.y));
        const float RIGHT  = std::max(sc<float>(worldBounds->x + worldBounds->width), sc<float>(box.x + box.width));
        const float BOTTOM = std::max(sc<float>(worldBounds->y + worldBounds->height), sc<float>(box.y + box.height));
        *worldBounds       = CBox{LEFT, TOP, RIGHT - LEFT, BOTTOM - TOP};
    };

    includeWorldBox(VIEWPORTWORLD);
    std::unordered_set<const void*> visited;
    for (const auto& windowRef : Desktop::windowState()->windows()) {
        const auto WINDOW = getOverviewWindowToShow(windowRef);
        if (!shouldShowOverviewWindow(WINDOW) || windowIsPinned(WINDOW) || !visited.emplace(WINDOW.get()).second)
            continue;
        includeWorldBox(WINDOW->geometricBox(Desktop::View::IGeometric::GEOMETRIC_CURRENT));
    }

    if (!worldBounds || worldBounds->empty())
        return;

    const float WORLDPADDING = std::max(80.F, sc<float>(std::max(worldBounds->width, worldBounds->height)) * 0.06F);
    worldBounds->expand(WORLDPADDING);

    const float MONITORSCALE = std::max(monitor->m_scale, 0.01F);
    const float WIDTH        = Hyprhome::Config::getCanvasMinimapWidth() * MONITORSCALE;
    const float HEIGHT       = Hyprhome::Config::getCanvasMinimapHeight() * MONITORSCALE;
    const float MARGIN       = Hyprhome::Config::getCanvasMinimapMargin() * MONITORSCALE;
    const float INSET        = 12.F * MONITORSCALE;
    const auto  FULLSIZE     = monitor->m_size * MONITORSCALE;
    const CBox  PANEL{FULLSIZE.x - MARGIN - WIDTH, FULLSIZE.y - MARGIN - HEIGHT, WIDTH, HEIGHT};
    const CBox  CONTENT{PANEL.x + INSET, PANEL.y + INSET, std::max(1.F, sc<float>(PANEL.width - INSET * 2.F)), std::max(1.F, sc<float>(PANEL.height - INSET * 2.F))};

    const float    FIT = std::min(sc<float>(CONTENT.width / std::max(worldBounds->width, 1.0)), sc<float>(CONTENT.height / std::max(worldBounds->height, 1.0)));
    const Vector2D DRAWORIGIN{
        CONTENT.x + (CONTENT.width - worldBounds->width * FIT) / 2.F,
        CONTENT.y + (CONTENT.height - worldBounds->height * FIT) / 2.F,
    };
    const auto mapWorldBox = [&](const CBox& box) {
        auto mapped   = CBox{DRAWORIGIN + (box.pos() - worldBounds->pos()) * FIT, box.size() * FIT};
        mapped.width  = std::max(2.F * MONITORSCALE, sc<float>(mapped.width));
        mapped.height = std::max(2.F * MONITORSCALE, sc<float>(mapped.height));
        return mapped.round();
    };

    auto gradientFor = [](const std::string& name, const CHyprColor& fallback) {
        auto& REF = Hyprhome::Config::valueRef<Config::IComplexConfigValue>(name);
        if (REF.good()) {
            if (const auto VALUE = dc<Config::CGradientValueData*>(REF.ptr()); VALUE && !VALUE->m_colors.empty())
                return *VALUE;
        }
        return Config::CGradientValueData{fallback};
    };

    // With the navigator the minimap wears the HUD's colors; otherwise the
    // theme's borders.
    const bool NAVIGATOR      = Hyprhome::Config::getNavigatorEnabled();
    const auto ACTIVEGRADIENT = NAVIGATOR ? Config::CGradientValueData{Hyprhome::Hud::theme().accent} : gradientFor("general:col.active_border", Colors::WHITE);
    const auto INACTIVEGRADIENT =
        NAVIGATOR ? Config::CGradientValueData{CHyprColor{0.5F, 0.5F, 0.51F, 1.F}} : gradientFor("general:col.inactive_border", CHyprColor{0.45F, 0.48F, 0.55F, 1.F});
    const auto  PANELCOLOR  = Hyprhome::Hud::theme().minimapPanel;
    const float MAXROUNDING = Hyprhome::Hud::theme().rounding * 1.5F * MONITORSCALE;
    const auto  roundness   = [&](float px) { return sc<int>(std::round(std::min(px * MONITORSCALE, MAXROUNDING))); };
    CHyprColor activeColor   = ACTIVEGRADIENT.m_colors.empty() ? Colors::WHITE : ACTIVEGRADIENT.m_colors.front();
    CHyprColor inactiveColor = INACTIVEGRADIENT.m_colors.empty() ? CHyprColor{0.45F, 0.48F, 0.55F, 1.F} : INACTIVEGRADIENT.m_colors.front();

    const auto                           FOCUSED = getOverviewWindowToShow(Desktop::focusState()->window());
    Hyprhome::BarrelShader::SMinimapData shaderMinimap;
    const auto toArray  = [](const CBox& box) { return std::array<float, 4>{sc<float>(box.x), sc<float>(box.y), sc<float>(box.width), sc<float>(box.height)}; };
    shaderMinimap.panel = toArray(PANEL.copy().round());
    // The tidy button belongs to the zoomed-out view, not to a passing glance.
    shaderMinimap.arrangeButton = PROGRESS > 0.001F ? toArray(canvasArrangeButtonBox()) : std::array<float, 4>{0.F, 0.F, 0.F, 0.F};
    shaderMinimap.viewport      = toArray(mapWorldBox(VIEWPORTWORLD));
    shaderMinimap.activeColor   = {activeColor.r, activeColor.g, activeColor.b};
    shaderMinimap.inactiveColor = {inactiveColor.r, inactiveColor.g, inactiveColor.b};
    shaderMinimap.panelColor    = {PANELCOLOR.r, PANELCOLOR.g, PANELCOLOR.b};
    shaderMinimap.maxRounding   = MAXROUNDING;
    shaderMinimap.opacity       = Hyprhome::Config::getCanvasMinimapOpacity();
    shaderMinimap.transition    = TRANSITION;

    visited.clear();
    for (const auto& windowRef : Desktop::windowState()->windows()) {
        const auto WINDOW = getOverviewWindowToShow(windowRef);
        if (!shouldShowOverviewWindow(WINDOW) || windowIsPinned(WINDOW) || !visited.emplace(WINDOW.get()).second)
            continue;

        if (WINDOW == FOCUSED)
            shaderMinimap.focusedIndex = sc<int>(shaderMinimap.windows.size());
        shaderMinimap.windows.emplace_back(toArray(mapWorldBox(WINDOW->geometricBox(Desktop::View::IGeometric::GEOMETRIC_CURRENT))));
        shaderMinimap.windowAlpha.emplace_back(Hyprhome::Navigator::isMatch(WINDOW) ? 1.F : 0.22F);
    }

    // With the barrel shader installed, compose the minimap after the world
    // lens inside the final pass. The render-pass version remains as a flat
    // fallback when distortion is disabled or no screen shader is available.
    if (Hyprhome::BarrelShader::updateMinimap(shaderMinimap))
        return;

    CRectPassElement::SRectData background;
    background.box           = PANEL.copy().round();
    background.color         = CHyprColor{PANELCOLOR.r, PANELCOLOR.g, PANELCOLOR.b, Hyprhome::Config::getCanvasMinimapOpacity() * TRANSITION};
    background.round         = roundness(14.F);
    background.roundingPower = 2.F;
    Render::IHyprRenderer::currentPass(g_pHyprRenderer->context()).add(makeUnique<CRectPassElement>(background));

    visited.clear();
    for (const auto& windowRef : Desktop::windowState()->windows()) {
        const auto WINDOW = getOverviewWindowToShow(windowRef);
        if (!shouldShowOverviewWindow(WINDOW) || windowIsPinned(WINDOW) || !visited.emplace(WINDOW.get()).second)
            continue;

        auto color = WINDOW == FOCUSED ? activeColor : inactiveColor;
        color.a    = (WINDOW == FOCUSED ? 0.92F : 0.58F) * TRANSITION;
        CRectPassElement::SRectData marker;
        marker.box           = mapWorldBox(WINDOW->geometricBox(Desktop::View::IGeometric::GEOMETRIC_CURRENT));
        marker.color         = color;
        marker.round         = roundness(3.F);
        marker.roundingPower = 2.F;
        Render::IHyprRenderer::currentPass(g_pHyprRenderer->context()).add(makeUnique<CRectPassElement>(marker));
    }

    auto viewportColor = activeColor;
    viewportColor.a    = 0.12F * TRANSITION;
    CRectPassElement::SRectData viewportFill;
    viewportFill.box           = mapWorldBox(VIEWPORTWORLD);
    viewportFill.color         = viewportColor;
    viewportFill.round         = roundness(5.F);
    viewportFill.roundingPower = 2.F;
    Render::IHyprRenderer::currentPass(g_pHyprRenderer->context()).add(makeUnique<CRectPassElement>(viewportFill));

    CBorderPassElement::SBorderData viewportBorder;
    viewportBorder.box           = viewportFill.box;
    viewportBorder.grad1         = ACTIVEGRADIENT;
    viewportBorder.a             = 0.95F * TRANSITION;
    viewportBorder.borderSize    = sc<int>(std::round(2.F * MONITORSCALE));
    viewportBorder.round         = viewportFill.round;
    viewportBorder.outerRound    = viewportFill.round;
    viewportBorder.roundingPower = 2.F;
    Render::IHyprRenderer::currentPass(g_pHyprRenderer->context()).add(makeUnique<CBorderPassElement>(viewportBorder));

    CBorderPassElement::SBorderData panelBorder;
    panelBorder.box           = PANEL.copy().round();
    panelBorder.grad1         = INACTIVEGRADIENT;
    panelBorder.a             = 0.5F * TRANSITION;
    panelBorder.borderSize    = std::max(1, sc<int>(std::round(MONITORSCALE)));
    panelBorder.round         = background.round;
    panelBorder.outerRound    = background.round;
    panelBorder.roundingPower = 2.F;
    Render::IHyprRenderer::currentPass(g_pHyprRenderer->context()).add(makeUnique<CBorderPassElement>(panelBorder));

    const auto ARRANGEBUTTON = canvasArrangeButtonBox();
    if (!ARRANGEBUTTON.empty()) {
        CRectPassElement::SRectData buttonBackground;
        buttonBackground.box           = ARRANGEBUTTON;
        buttonBackground.color         = CHyprColor{PANELCOLOR.r, PANELCOLOR.g, PANELCOLOR.b, Hyprhome::Config::getCanvasMinimapOpacity() * TRANSITION};
        buttonBackground.round         = roundness(10.F);
        buttonBackground.roundingPower = 2.F;
        Render::IHyprRenderer::currentPass(g_pHyprRenderer->context()).add(makeUnique<CRectPassElement>(buttonBackground));

        CBorderPassElement::SBorderData buttonBorder;
        buttonBorder.box           = ARRANGEBUTTON;
        buttonBorder.grad1         = INACTIVEGRADIENT;
        buttonBorder.a             = 0.65F * TRANSITION;
        buttonBorder.borderSize    = std::max(1, sc<int>(std::round(MONITORSCALE)));
        buttonBorder.round         = buttonBackground.round;
        buttonBorder.outerRound    = buttonBackground.round;
        buttonBorder.roundingPower = 2.F;
        Render::IHyprRenderer::currentPass(g_pHyprRenderer->context()).add(makeUnique<CBorderPassElement>(buttonBorder));

        const float INSET     = ARRANGEBUTTON.width * 0.23F;
        const float CELLW     = (ARRANGEBUTTON.width - INSET * 2.F) * 0.42F;
        const float CELLH     = (ARRANGEBUTTON.height - INSET * 2.F) * 0.25F;
        const float GAPX      = ARRANGEBUTTON.width - INSET * 2.F - CELLW * 2.F;
        const float GAPY      = (ARRANGEBUTTON.height - INSET * 2.F - CELLH * 3.F) * 0.5F;
        auto        iconColor = activeColor;
        iconColor.a           = 0.88F * TRANSITION;
        for (int row = 0; row < 3; ++row) {
            for (int column = 0; column < 2; ++column) {
                CRectPassElement::SRectData cell;
                cell.box =
                    CBox{
                        ARRANGEBUTTON.x + INSET + column * (CELLW + GAPX),
                        ARRANGEBUTTON.y + INSET + row * (CELLH + GAPY),
                        CELLW,
                        CELLH,
                    }
                        .round();
                cell.color         = iconColor;
                cell.round         = std::max(1, sc<int>(std::round(1.5F * MONITORSCALE)));
                cell.roundingPower = 2.F;
                Render::IHyprRenderer::currentPass(g_pHyprRenderer->context()).add(makeUnique<CRectPassElement>(cell));
            }
        }
    }
}

// A click on the minimap centres the camera there.
bool CCanvas::jumpCanvasMinimap(const Vector2D& rawLocal) {
    const auto MONITOR = pMonitor.lock();
    if (!MONITOR || !minimapShown)
        return false;

    const float         ZOOM          = std::max(scale->value(), 0.01F);
    const auto          CENTERLOGICAL = MONITOR->m_size / 2.F;
    const CBox          VIEWPORTWORLD{MONITOR->m_position + viewOffset->value() + CENTERLOGICAL - CENTERLOGICAL * (1.F / ZOOM), MONITOR->m_size * (1.F / ZOOM)};
    std::optional<CBox> worldBounds;
    const auto          includeWorldBox = [&worldBounds](const CBox& box) {
        if (box.empty())
            return;
        if (!worldBounds) {
            worldBounds = box;
            return;
        }
        const float LEFT   = std::min(sc<float>(worldBounds->x), sc<float>(box.x));
        const float TOP    = std::min(sc<float>(worldBounds->y), sc<float>(box.y));
        const float RIGHT  = std::max(sc<float>(worldBounds->x + worldBounds->width), sc<float>(box.x + box.width));
        const float BOTTOM = std::max(sc<float>(worldBounds->y + worldBounds->height), sc<float>(box.y + box.height));
        *worldBounds       = CBox{LEFT, TOP, RIGHT - LEFT, BOTTOM - TOP};
    };
    includeWorldBox(VIEWPORTWORLD);
    std::unordered_set<const void*> visited;
    for (const auto& windowRef : Desktop::windowState()->windows()) {
        const auto WINDOW = getOverviewWindowToShow(windowRef);
        if (!shouldShowOverviewWindow(WINDOW) || windowIsPinned(WINDOW) || !visited.emplace(WINDOW.get()).second)
            continue;
        includeWorldBox(WINDOW->geometricBox(Desktop::View::IGeometric::GEOMETRIC_CURRENT));
    }
    if (!worldBounds)
        return false;

    worldBounds->expand(std::max(80.F, sc<float>(std::max(worldBounds->width, worldBounds->height)) * 0.06F));
    const float MONITORSCALE = std::max(MONITOR->m_scale, 0.01F);
    const float WIDTH        = Hyprhome::Config::getCanvasMinimapWidth() * MONITORSCALE;
    const float HEIGHT       = Hyprhome::Config::getCanvasMinimapHeight() * MONITORSCALE;
    const float MARGIN       = Hyprhome::Config::getCanvasMinimapMargin() * MONITORSCALE;
    const float INSET        = 12.F * MONITORSCALE;
    const auto  FULLSIZE     = MONITOR->m_size * MONITORSCALE;
    const CBox  PANEL{FULLSIZE.x - MARGIN - WIDTH, FULLSIZE.y - MARGIN - HEIGHT, WIDTH, HEIGHT};
    if (!PANEL.containsPoint(rawLocal) || canvasArrangeButtonBox().containsPoint(rawLocal))
        return false;

    const CBox     CONTENT{PANEL.x + INSET, PANEL.y + INSET, std::max(1.F, sc<float>(PANEL.width - INSET * 2.F)), std::max(1.F, sc<float>(PANEL.height - INSET * 2.F))};
    const float    FIT = std::min(sc<float>(CONTENT.width / std::max(worldBounds->width, 1.0)), sc<float>(CONTENT.height / std::max(worldBounds->height, 1.0)));
    const Vector2D DRAWORIGIN{CONTENT.x + (CONTENT.width - worldBounds->width * FIT) / 2.F, CONTENT.y + (CONTENT.height - worldBounds->height * FIT) / 2.F};
    const Vector2D WORLD = worldBounds->pos() + (rawLocal - DRAWORIGIN) * (1.F / std::max(FIT, 0.0001F));
    *viewOffset          = WORLD - MONITOR->m_position - MONITOR->m_size / 2.F;
    markBlurDirty();
    damage();
    return true;
}
