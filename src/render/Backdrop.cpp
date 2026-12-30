#include "canvas/Internal.hpp"

// The wallpaper behind the canvas, sharp or blurred.

void CScrollOverview::renderGlobalWallpaper(PHLMONITOR monitor, const Time::steady_tp& now) {
    if (!monitor)
        return;

    auto& ctx = g_pHyprRenderer->context();
    g_pHyprRenderer->renderBackground(ctx, monitor);

    for (auto const& ls : monitor->m_layerSurfaceLayers[ZWLR_LAYER_SHELL_V1_LAYER_BACKGROUND]) {
        if (!Desktop::View::validMapped(ls.lock()))
            continue;

        g_pHyprRenderer->renderLayer(ctx, ls.lock(), monitor, now);
    }
}

void CScrollOverview::updateBackdropBlurCache(PHLMONITOR monitor, int wallpaperMode, const Time::steady_tp& now) {
    if (!monitor || wallpaperMode == 1 || !ScrollOverview::Config::getBlur())
        return;

    const float BLURSTRENGTH = ScrollOverview::Config::getBlurStrength();
    const bool  BLURENABLED  = ScrollOverview::Config::getBlur();
    if (lastBackdropWallpaperMode != wallpaperMode) {
        backdropBlurDirty         = true;
        lastBackdropWallpaperMode = wallpaperMode;
    }
    if (std::abs(lastBackdropBlurStrength - BLURSTRENGTH) > 0.001F) {
        backdropBlurDirty        = true;
        lastBackdropBlurStrength = BLURSTRENGTH;
    }
    if (lastBackdropBlurEnabled != BLURENABLED) {
        backdropBlurDirty       = true;
        lastBackdropBlurEnabled = BLURENABLED;
    }

    auto&      ctx        = g_pHyprRenderer->context();
    const auto FBSIZE     = monitor->m_pixelSize;
    const auto RENDERSIZE = monitor->m_transformedSize;
    const auto FBFORMAT   = ctx.m_data.currentFB ? ctx.m_data.currentFB->m_drmFormat : DRM_FORMAT_ARGB8888;
    if (!backdropBlurFB)
        backdropBlurFB = g_pHyprRenderer->createFB("spatialoverview_backdrop_blur");

    if (!backdropBlurFB || !backdropBlurFB->isAllocated() || backdropBlurFB->m_size != FBSIZE || backdropBlurFB->m_drmFormat != FBFORMAT) {
        if (backdropBlurFB)
            backdropBlurFB->release();
        if (!backdropBlurFB || !backdropBlurFB->alloc(sc<int>(FBSIZE.x), sc<int>(FBSIZE.y), FBFORMAT))
            return;
        backdropBlurDirty = true;
    }

    if (!backdropBlurDirty)
        return;

    if (ctx.m_data.currentFB)
        backdropBlurFB->setImageDescription(ctx.m_data.currentFB->imageDescription());

    const CRegion fullDamage{CBox{0, 0, RENDERSIZE.x, RENDERSIZE.y}};

    {
        auto bindBackdrop = g_pHyprRenderer->bindTempFB(ctx, backdropBlurFB);
        g_pHyprRenderer->draw(ctx, CClearPassElement::SClearData{CHyprColor{0.F, 0.F, 0.F, 1.F}}, fullDamage);
        renderGlobalWallpaper(monitor, now);
        OverviewRender::flushPass(monitor);
    }

    // The blend controls transition timing; repeated cached passes give the
    // upper end of the slider a materially larger blur radius as well. The
    // wallpaper cache is static, so this cost is paid only when it is dirty.
    const int ITERATIONS = 1 + sc<int>(std::round(BLURSTRENGTH * 3.F));
    for (int iteration = 0; iteration < ITERATIONS; ++iteration) {
        const auto BLURREDFB  = g_pHyprRenderer->blurFramebuffer(ctx, backdropBlurFB, 1.F, fullDamage);
        const auto BLURREDTEX = BLURREDFB ? BLURREDFB->getTexture() : nullptr;
        if (!BLURREDTEX || !BLURREDTEX->m_size.x || !BLURREDTEX->m_size.y)
            return;

        auto bindBackdrop = g_pHyprRenderer->bindTempFB(ctx, backdropBlurFB);
        g_pHyprRenderer->draw(ctx, CClearPassElement::SClearData{CHyprColor{0.F, 0.F, 0.F, 0.F}}, fullDamage);

        const auto SAVEDTRANSFORM = BLURREDTEX->m_transform;
        BLURREDTEX->m_transform   = Math::wlTransformToHyprutils(Math::invertTransform(monitor->m_transform));
        auto restoreTransform     = Hyprutils::Utils::CScopeGuard([BLURREDTEX, SAVEDTRANSFORM] { BLURREDTEX->m_transform = SAVEDTRANSFORM; });

        const auto SAVEDPROJECTION = ctx.m_data.projectionType;
        g_pHyprRenderer->setProjectionType(ctx, Render::RPT_OUTPUT);
        auto restoreProjection = Hyprutils::Utils::CScopeGuard([&ctx, SAVEDPROJECTION] { g_pHyprRenderer->setProjectionType(ctx, SAVEDPROJECTION); });

        g_pHyprRenderer->draw(ctx,
                              CTexPassElement::SRenderData{
                                  .tex    = BLURREDTEX,
                                  .box    = CBox{0, 0, RENDERSIZE.x, RENDERSIZE.y},
                                  .damage = fullDamage,
                              },
                              fullDamage);
    }

    backdropBlurDirty = false;
}

CScrollOverview::SBackdropTransform CScrollOverview::canvasBackdropTransform(PHLMONITOR monitor, float renderScale) const {
    SBackdropTransform result;
    if (!monitor || !SpatialOverview::Tuning::flag("parallax:enabled"))
        return result;
    // At rest the wallpaper stays exactly where the desktop has it, unless
    // parallax is wanted there too; the zoom-out eases it into its layer.
    const float PROGRESS = SpatialOverview::Tuning::flag("parallax:desktop") ? 1.F : overviewProgress();
    if (PROGRESS <= 0.001F)
        return result;

    const double STRENGTH = SpatialOverview::Tuning::number("parallax:strength");
    const double DEPTH    = SpatialOverview::Tuning::number("parallax:depth");
    const double ZOOM     = std::clamp<double>(renderScale, 0.01, 4.0);
    // The camera is viewOffset from the monitor's home; windows move by that
    // times the zoom, the wallpaper by a fraction of it.
    result.offset = -viewOffset->value() * ZOOM * monitor->m_scale * STRENGTH * PROGRESS;
    result.scale  = sc<float>(std::max(0.3, 1.0 + (std::pow(ZOOM, DEPTH) - 1.0) * PROGRESS));
    result.active = result.offset.size() > 0.25 || std::abs(result.scale - 1.F) > 0.0005F;
    return result;
}

bool CScrollOverview::updateBackdropSharpCache(PHLMONITOR monitor, const Time::steady_tp& now) {
    auto& ctx = g_pHyprRenderer->context();
    if (!monitor || !ctx.m_data.currentFB)
        return false;

    const auto FBSIZE     = monitor->m_pixelSize;
    const auto RENDERSIZE = monitor->m_transformedSize;
    const auto FBFORMAT   = ctx.m_data.currentFB->m_drmFormat;
    if (!backdropSharpFB)
        backdropSharpFB = g_pHyprRenderer->createFB("spatialoverview_backdrop_sharp");
    if (!backdropSharpFB)
        return false;
    if (!backdropSharpFB->isAllocated() || backdropSharpFB->m_size != FBSIZE || backdropSharpFB->m_drmFormat != FBFORMAT) {
        backdropSharpFB->release();
        if (!backdropSharpFB->alloc(sc<int>(FBSIZE.x), sc<int>(FBSIZE.y), FBFORMAT))
            return false;
        backdropSharpDirty = true;
    }

    if (backdropSharpDirty) {
        backdropSharpFB->setImageDescription(ctx.m_data.currentFB->imageDescription());
        const CRegion fullDamage{CBox{0, 0, RENDERSIZE.x, RENDERSIZE.y}};
        auto          bindBackdrop = g_pHyprRenderer->bindTempFB(ctx, backdropSharpFB);
        g_pHyprRenderer->draw(ctx, CClearPassElement::SClearData{CHyprColor{0.F, 0.F, 0.F, 1.F}}, fullDamage);
        renderGlobalWallpaper(monitor, now);
        OverviewRender::flushPass(monitor);
        backdropSharpDirty = false;
    }
    return backdropSharpFB->getTexture() != nullptr;
}

// The wallpaper, scaled and shifted, repeated with every other copy mirrored
// so the canvas can pan forever without a seam.
void CScrollOverview::renderBackdropTiled(PHLMONITOR monitor, const SP<Render::ITexture>& texture, float alpha, const SBackdropTransform& transform) {
    if (!monitor || !texture || alpha <= 0.001F)
        return;

    const Vector2D FULL   = monitor->m_transformedSize;
    const Vector2D TILE   = FULL * transform.scale;
    const Vector2D ORIGIN = (FULL - TILE) / 2.0 + transform.offset;
    if (TILE.x < 1.0 || TILE.y < 1.0)
        return;
    const int I0 = sc<int>(std::floor(-ORIGIN.x / TILE.x)), I1 = sc<int>(std::ceil((FULL.x - ORIGIN.x) / TILE.x)) - 1;
    const int J0 = sc<int>(std::floor(-ORIGIN.y / TILE.y)), J1 = sc<int>(std::ceil((FULL.y - ORIGIN.y) / TILE.y)) - 1;

    auto&      ctx        = g_pHyprRenderer->context();
    auto&      RENDERDATA = ctx.m_data;
    const auto PREVIOUSTL = RENDERDATA.primarySurfaceUVTopLeft;
    const auto PREVIOUSBR = RENDERDATA.primarySurfaceUVBottomRight;
    auto       restoreUV  = Hyprutils::Utils::CScopeGuard([&RENDERDATA, PREVIOUSTL, PREVIOUSBR] {
        RENDERDATA.primarySurfaceUVTopLeft     = PREVIOUSTL;
        RENDERDATA.primarySurfaceUVBottomRight = PREVIOUSBR;
    });

    const CRegion DAMAGE{CBox{0, 0, FULL.x, FULL.y}};
    for (int j = J0; j <= J1 && j - J0 < 8; ++j) {
        for (int i = I0; i <= I1 && i - I0 < 8; ++i) {
            // Shared rounded edges, so neighbours meet without a hairline.
            const double X0 = std::round(ORIGIN.x + i * TILE.x), X1 = std::round(ORIGIN.x + (i + 1) * TILE.x);
            const double Y0 = std::round(ORIGIN.y + j * TILE.y), Y1 = std::round(ORIGIN.y + (j + 1) * TILE.y);
            const bool   FLIPX = (i % 2 + 2) % 2 == 1, FLIPY = (j % 2 + 2) % 2 == 1;
            RENDERDATA.primarySurfaceUVTopLeft     = Vector2D{FLIPX ? 1.0 : 0.0, FLIPY ? 1.0 : 0.0};
            RENDERDATA.primarySurfaceUVBottomRight = Vector2D{FLIPX ? 0.0 : 1.0, FLIPY ? 0.0 : 1.0};
            g_pHyprRenderer->draw(ctx,
                                  CTexPassElement::SRenderData{
                                      .tex           = texture,
                                      .box           = CBox{X0, Y0, X1 - X0, Y1 - Y0},
                                      .a             = std::clamp(alpha, 0.F, 1.F),
                                      .damage        = DAMAGE,
                                      .allowCustomUV = true,
                                  },
                                  DAMAGE);
        }
    }
}

void CScrollOverview::renderBackdropBlurCache(PHLMONITOR monitor, float alpha, const SBackdropTransform& transform) {
    if (!monitor || alpha <= 0.001F || !backdropBlurFB || !backdropBlurFB->isAllocated() || !backdropBlurFB->getTexture())
        return;

    const auto TEX = backdropBlurFB->getTexture();
    if (transform.active) {
        renderBackdropTiled(monitor, TEX, alpha, transform);
        return;
    }
    const CRegion fullDamage{CBox{0, 0, monitor->m_transformedSize.x, monitor->m_transformedSize.y}};

    g_pHyprRenderer->draw(g_pHyprRenderer->context(),
                          CTexPassElement::SRenderData{
                              .tex    = TEX,
                              .box    = CBox{0, 0, monitor->m_transformedSize.x, monitor->m_transformedSize.y},
                              .a      = std::clamp(alpha, 0.F, 1.F),
                              .damage = fullDamage,
                          },
                          fullDamage);
}

void CScrollOverview::renderCanvasBackgroundDim(PHLMONITOR monitor) {
    if (!monitor)
        return;

    float ALPHA = ScrollOverview::Config::getCanvasBackgroundDim() * overviewProgress();
    if (ALPHA <= 0.001F)
        return;

    CRectPassElement::SRectData overlay;
    overlay.box   = CBox{{}, monitor->m_size * monitor->m_scale}.round();
    overlay.color = CHyprColor{0.F, 0.F, 0.F, ALPHA};
    Render::IHyprRenderer::currentPass(g_pHyprRenderer->context()).add(makeUnique<CRectPassElement>(overlay));
}
