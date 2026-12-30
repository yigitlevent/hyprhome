#include "canvas/Internal.hpp"

// Draws everything on the canvas in order.

void CScrollOverview::renderCanvasDesktopScene(PHLMONITOR monitor, float renderScale, const Time::steady_tp& now) {
    if (!monitor)
        return;

    std::unordered_set<const void*> rendered;
    const auto                      renderPass = [&](bool floating) {
        for (const auto& windowRef : Desktop::windowState()->windows()) {
            const auto WINDOW = getOverviewWindowToShow(windowRef);
            if (!shouldShowOverviewWindow(WINDOW) || windowIsPinned(WINDOW) || WINDOW->isFloating() != floating || !rendered.emplace(WINDOW.get()).second)
                continue;
            if (dragActiveWindow && WINDOW == getOverviewWindowToShow(dragActiveWindow.lock()))
                continue;

            const auto WINDOWBOX = canvasDesktopWindowBox(WINDOW);
            if (!overviewBoxIntersectsMonitor(WINDOWBOX, monitor))
                continue;

            noteCanvasWindowedBox(WINDOW);
            renderWindowLive(monitor, WINDOW, WINDOWBOX, renderScale, now);
            renderNavigatorWindowOverlay(monitor, WINDOW, WINDOWBOX);
        }
    };

    renderPass(false);
    renderPass(true);

    for (const auto& window : Desktop::windowState()->windows()) {
        if (!canvasScreenFixedWindow(window))
            continue;
        const auto BOX = canvasDesktopWindowBox(window);
        if (overviewBoxIntersectsMonitor(BOX, monitor))
            renderWindowLive(monitor, window, BOX, 1.F, now);
    }
}

void CScrollOverview::renderChromeLayers(PHLMONITOR monitor, const Time::steady_tp& now) {
    if (!monitor)
        return;

    const bool  ANIMATE    = ScrollOverview::Config::getChromeAnimationEnabled();
    const float PROGRESS   = ANIMATE ? overviewProgress() : 0.F;
    const auto  TOPNS      = ScrollOverview::Config::getChromeTopNamespace();
    const auto  BOTTOMNS   = ScrollOverview::Config::getChromeBottomNamespace();
    const float FULLHEIGHT = monitor->m_size.y * monitor->m_scale;

    for (const auto LAYER : {ZWLR_LAYER_SHELL_V1_LAYER_TOP, ZWLR_LAYER_SHELL_V1_LAYER_OVERLAY}) {
        for (auto const& ls : monitor->m_layerSurfaceLayers[LAYER]) {
            const auto SURFACE = ls.lock();
            if (!Desktop::View::validMapped(SURFACE))
                continue;

            const bool ISTOP    = !TOPNS.empty() && SURFACE->m_namespace == TOPNS;
            const bool ISBOTTOM = !BOTTOMNS.empty() && SURFACE->m_namespace == BOTTOMNS;
            if (!ANIMATE || PROGRESS <= 0.001F || (!ISTOP && !ISBOTTOM)) {
                g_pHyprRenderer->renderLayer(g_pHyprRenderer->context(), SURFACE, monitor, now);
                continue;
            }

            const float TARGETSCALE        = ISTOP ? ScrollOverview::Config::getChromeTopScale() : ScrollOverview::Config::getChromeBottomScale();
            const float LAYERSCALE         = 1.F + (TARGETSCALE - 1.F) * PROGRESS;
            const float TRAVEL             = ISTOP ? ScrollOverview::Config::getChromeTopTravel() : ScrollOverview::Config::getChromeBottomTravel();
            const float EDGEHEIGHT         = std::max(1.F, sc<float>(SURFACE->m_geometry.height) * monitor->m_scale);
            const float CENTERCOMPENSATION = FULLHEIGHT * 0.5F * (1.F - LAYERSCALE);
            const float DISTANCE           = EDGEHEIGHT * TRAVEL * PROGRESS + CENTERCOMPENSATION;

            Render::SRenderModifData modif;
            modif.modifs.emplace_back(Render::SRenderModifData::RMOD_TYPE_SCALECENTER, LAYERSCALE);
            modif.modifs.emplace_back(Render::SRenderModifData::RMOD_TYPE_TRANSLATE, Vector2D{0.F, ISTOP ? -DISTANCE : DISTANCE});
            auto& ctx  = g_pHyprRenderer->context();
            auto& pass = Render::IHyprRenderer::currentPass(ctx);
            pass.add(makeUnique<CRendererHintsPassElement>(CRendererHintsPassElement::SData{.renderModif = modif}));

            auto&       ALPHA         = SURFACE->alpha()[Desktop::View::LS_ALPHA_FADE];
            const float PREVIOUSALPHA = ALPHA->value();
            const float TARGETALPHA   = ScrollOverview::Config::getChromeOpacity();
            ALPHA->setValueAndWarp(PREVIOUSALPHA * (1.F + (TARGETALPHA - 1.F) * PROGRESS));
            g_pHyprRenderer->renderLayer(ctx, SURFACE, monitor, now);
            ALPHA->setValueAndWarp(PREVIOUSALPHA);

            pass.add(makeUnique<CRendererHintsPassElement>(CRendererHintsPassElement::SData{.renderModif = Render::SRenderModifData{}}));
        }
    }
}

void CScrollOverview::renderDraggedWindow(PHLMONITOR monitor, float renderScale, const Time::steady_tp& now) {
    auto*      dragOwner = g_pointerGrabOverview && g_pointerGrabOverview->dragActiveWindow ? g_pointerGrabOverview : this;
    const auto WINDOW    = getOverviewWindowToShow(dragOwner->dragActiveWindow.lock());
    if (!::shouldShowOverviewWindow(WINDOW) || !WINDOW->m_workspace) // drawn on whichever screen it is over
        return;

    const auto GLOBALBOX  = dragOwner->draggedWindowGlobalBox();
    const auto MONITORBOX = monitor ? monitor->logicalBox() : CBox{};
    if (GLOBALBOX.empty() || MONITORBOX.empty() || GLOBALBOX.intersection(MONITORBOX).empty())
        return;

    const auto windowBox = CBox{
        (GLOBALBOX.pos() - monitor->m_position) * monitor->m_scale,
        GLOBALBOX.size() * monitor->m_scale,
    };

    renderWindowLive(monitor, WINDOW, windowBox, dragOwner->dragPreviewScale(), now, nullptr, true);
}

void CScrollOverview::renderWindowLive(PHLMONITOR monitor, PHLWINDOW window, const CBox& windowBox, float renderScale, const Time::steady_tp& now, const CBox* workspaceBox,
                                       bool dragged) {
    if (!window)
        return;

    auto* const DRAGOWNER     = g_pointerGrabOverview && g_pointerGrabOverview->dragActiveWindow ? g_pointerGrabOverview : this;
    const auto  DRAGGED       = getOverviewWindowToShow(DRAGOWNER->dragActiveWindow.lock());
    auto        PSEUDOFOCUSED = PHLWINDOW{};
    if (now < g_pseudoFocusUntil)
        PSEUDOFOCUSED = getOverviewWindowToShow(g_pseudoFocusedWindow.lock());
    else {
        g_pseudoFocusedWindow.reset();
        g_pseudoFocusUntil = {};
    }

    if (!shouldShowOverviewWindow(PSEUDOFOCUSED))
        PSEUDOFOCUSED.reset();

    const auto PSEUDOFOCUSWINDOW = DRAGGED ? DRAGGED : PSEUDOFOCUSED;

    forceWindowVisible(window);
    forceWindowSurfaceVisibility(window);

    OverviewWindow::renderOverviewWindow({
        .monitor           = monitor,
        .window            = window,
        .windowBox         = windowBox,
        .renderScale       = renderScale,
        .now               = now,
        .workspaceBox      = workspaceBox,
        .selected          = closeOnWindow == window,
        .dragged           = dragged,
        .cameraTransform   = !dragged,
        .pseudoFocusWindow = PSEUDOFOCUSWINDOW,
    });
}

void CScrollOverview::damage() {
    blockDamageReporting = true;
    g_pHyprRenderer->damageMonitor(pMonitor.lock());
    blockDamageReporting = false;
}

void CScrollOverview::markBlurDirty() {
    overviewBlurDirty = true;
}

void CScrollOverview::markBackdropBlurDirty() {
    backdropBlurDirty  = true;
    backdropSharpDirty = true;
}

void CScrollOverview::onDamageReported() {
    return;
}

void CScrollOverview::render() {
    const auto MONITOR = pMonitor.lock();
    if (!MONITOR)
        return;

    SpatialOverview::BarrelShader::updateUniforms(distortionProgress());

    if (g_pointerGrabOverview && g_pointerGrabOverview != this && g_pointerGrabOverview->dragActiveWindow && isOverviewPointerOnMonitor(MONITOR))
        lastMousePosLocal = getOverviewMousePosLocal(MONITOR);

    auto&      ctx                      = g_pHyprRenderer->context();
    const bool PREVBLOCKSURFACEFEEDBACK = ctx.m_blockSurfaceFeedback;
    ctx.m_blockSurfaceFeedback          = true;
    auto restoreSurfaceFeedback         = Hyprutils::Utils::CScopeGuard([&ctx, PREVBLOCKSURFACEFEEDBACK] { ctx.m_blockSurfaceFeedback = PREVBLOCKSURFACEFEEDBACK; });

    const auto NOW   = Time::steadyNow();
    const auto SCALE = scale->value();

    const auto VIEWOFFSET = viewOffset->value();
    if (!overviewBlurStateValid || std::abs(lastOverviewBlurScale - SCALE) > 0.001F || lastOverviewBlurViewOffset.distanceSq(VIEWOFFSET) > 0.001F) {
        markBlurDirty();
        overviewBlurStateValid     = true;
        lastOverviewBlurScale      = SCALE;
        lastOverviewBlurViewOffset = VIEWOFFSET;
    }

    const auto WALLPAPERMODE = ScrollOverview::Config::getWallpaperMode();

    const float BLURALPHA = ScrollOverview::Config::getBlur() ? ScrollOverview::Config::getBlurStrength() * overviewProgress() : 0.F;
    if (BLURALPHA > 0.001F && WALLPAPERMODE != 1)
        updateBackdropBlurCache(MONITOR, WALLPAPERMODE, NOW);

    // While the canvas opens and closes, blend the cached blurred wallpaper over that sharp source
    // using the same progress that drives zoom, grid, and distortion.
    const auto BACKDROP = WALLPAPERMODE == 1 ? SBackdropTransform{} : canvasBackdropTransform(MONITOR, SCALE);
    if (BACKDROP.active && updateBackdropSharpCache(MONITOR, NOW)) {
        OverviewRender::flushPass(MONITOR);
        g_pHyprRenderer->draw(ctx, CClearPassElement::SClearData{CHyprColor{0.F, 0.F, 0.F, 1.F}}, {});
        renderBackdropTiled(MONITOR, backdropSharpFB->getTexture(), 1.F, BACKDROP);
    } else if (WALLPAPERMODE == 0 || WALLPAPERMODE == 2) {
        renderGlobalWallpaper(MONITOR, NOW);
        OverviewRender::flushPass(MONITOR);
    } else {
        g_pHyprRenderer->draw(ctx, CClearPassElement::SClearData{CHyprColor{0.F, 0.F, 0.F, 1.F}}, {});
        OverviewRender::flushPass(MONITOR);
    }

    if (BLURALPHA > 0.001F && backdropBlurFB && backdropBlurFB->isAllocated() && backdropBlurFB->getTexture())
        renderBackdropBlurCache(MONITOR, BLURALPHA, BACKDROP);

    Event::bus()->m_events.render.stage.emit(Event::SRenderStageEvent{.stage = RENDER_POST_WALLPAPER, .monitor = MONITOR, .context = std::ref(ctx)});

    renderCanvasBackgroundDim(MONITOR);
    renderCanvasGrid(MONITOR, SCALE);
    OverviewRender::flushPass(MONITOR);
    renderCanvasDesktopScene(MONITOR, SCALE, NOW);
    renderNavigatorReticle(MONITOR, NOW);
    renderDraggedWindow(MONITOR, SCALE, NOW);
    renderCanvasViewport(MONITOR, SCALE);
    renderCanvasMinimap(MONITOR);
    renderChromeLayers(MONITOR, NOW);
    renderNavigatorHud(MONITOR);
    SpatialOverview::Hud::endFrame();
    sendOverviewFrameCallbacks(NOW);
    if (canvasPopupFading())
        schedulePopupFadeFrame();
    if (minimapShown)
        damage();
    canvasResyncX11Windows();
    return;
}
