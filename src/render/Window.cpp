#include "render/WindowParts.hpp"

// A window drawn at its place on the canvas.
namespace OverviewWindow {
    // SurfacePassElement only scales subsurface textures while the window size is
    // marked as animated. Overview temporarily changes the current window size
    // without starting a real animation, so expose that single bit for the duration
    // of the synchronous overview render and restore it immediately afterwards.
    struct COverviewAnimatedVariableAccess : Hyprutils::Animation::CBaseAnimatedVariable {
        static void setBeingAnimated(Hyprutils::Animation::CBaseAnimatedVariable* variable, bool animated) {
            if (!variable)
                return;

            rc<COverviewAnimatedVariableAccess*>(variable)->m_bIsBeingAnimated = animated;
        }
    };

    static PHLWINDOW getOverviewWindowToShow(const PHLWINDOW& window) {
        if (!window)
            return nullptr;

        if (window->grouping().group())
            return window->grouping().group()->current();

        return window;
    }

    static bool shouldShowOverviewWindow(const PHLWINDOW& window) {
        const auto WINDOW = getOverviewWindowToShow(window);

        if (!validMapped(WINDOW))
            return false;

        if (windowIsPinned(WINDOW) && WINDOW->isFloating())
            return false;

        return true;
    }

    float getOverviewWindowTargetOpacity(const PHLWINDOW& window) {
        if (!window)
            return 1.F;

        const bool  fullscreen     = Fullscreen::controller()->isFullscreen(window);
        const bool  active         = Desktop::focusState()->window() == window;
        float       targetOpacity  = fullscreen ? ScrollOverview::Config::getValue<float>("decoration:fullscreen_opacity") :
            active                              ? ScrollOverview::Config::getValue<float>("decoration:active_opacity") :
                                                  ScrollOverview::Config::getValue<float>("decoration:inactive_opacity");
        const auto& ruleOpacityVar = fullscreen ? window->m_ruleApplicator->alphaFullscreen() :
            active                              ? window->m_ruleApplicator->alpha() :
                                                  window->m_ruleApplicator->alphaInactive();

        targetOpacity = ruleOpacityVar.valueOr(Desktop::Types::SAlphaValue{}).applyAlpha(targetOpacity);

        return std::clamp(targetOpacity, 0.F, 1.F);
    }

    struct SOverviewPseudoFocusState {
        PHLWINDOW                  window;
        SP<Desktop::CFocusState>   focusState;
        PHLWINDOWREF               previousFocusWindow;
        WP<CWLSurfaceResource>     previousFocusSurface;
        Config::CGradientValueData previousBorderColor;
        Config::CGradientValueData previousBorderColorPrevious;
        Config::CGradientValueData previousShadowColor;
        Config::CGradientValueData previousShadowColorPrevious;
        Config::CGradientValueData previousGlowColor;
        Config::CGradientValueData previousGlowColorPrevious;
        float                      previousOpacity = 1.F;
        float                      previousDim     = 0.F;
        bool                       active          = false;

        SOverviewPseudoFocusState(const PHLWINDOW& window_, const PHLWINDOW& pseudoFocusWindow) : window(window_) {
            if (!window || !pseudoFocusWindow)
                return;

            active               = true;
            focusState           = Desktop::focusState();
            previousFocusWindow  = focusState->m_focusWindow;
            previousFocusSurface = focusState->m_focusSurface;
            auto& pres           = window->presentation();
            if (pres.m_borderDecoration) {
                previousBorderColor         = pres.m_borderDecoration->m_gradient.m_current;
                previousBorderColorPrevious = pres.m_borderDecoration->m_gradient.m_previous;
            }
            if (pres.m_shadowDecoration) {
                previousShadowColor         = pres.m_shadowDecoration->m_gradient.m_current;
                previousShadowColorPrevious = pres.m_shadowDecoration->m_gradient.m_previous;
            }
            if (pres.m_glowDecoration) {
                previousGlowColor         = pres.m_glowDecoration->m_gradient.m_current;
                previousGlowColorPrevious = pres.m_glowDecoration->m_gradient.m_previous;
            }
            previousOpacity = pres.alpha(Desktop::View::WINDOW_ALPHA_ACTIVE)->value();
            previousDim     = pres.m_dimPercent->value();

            focusState->m_focusWindow = pseudoFocusWindow;
            if (pseudoFocusWindow->wlSurface() && pseudoFocusWindow->wlSurface()->resource())
                focusState->m_focusSurface = pseudoFocusWindow->wlSurface()->resource();

            const bool ISACTIVE     = window == pseudoFocusWindow;
            const bool GROUPSLOCKED = Desktop::windowState() && Desktop::windowState()->groupsLocked();
            const bool GROUPLOCKED  = window->grouping().group() ? window->grouping().group()->locked() || GROUPSLOCKED : GROUPSLOCKED;
            const bool NOGROUP      = window->grouping().rules() & Desktop::View::GROUP_DENY;
            const auto BORDERKEY    = window->grouping().group() ? (ISACTIVE ? (GROUPLOCKED ? "group:col.border_locked_active" : "group:col.border_active") :
                                                                               (GROUPLOCKED ? "group:col.border_locked_inactive" : "group:col.border_inactive")) :
                                                                   (ISACTIVE ? (NOGROUP ? "general:col.nogroup_border_active" : "general:col.active_border") :
                                                                               (NOGROUP ? "general:col.nogroup_border" : "general:col.inactive_border"));
            const auto BORDERCOLOR  = ScrollOverview::Config::getValue<Config::CGradientValueData>(BORDERKEY);

            if (pres.m_borderDecoration) {
                pres.m_borderDecoration->m_gradient.m_current =
                    ISACTIVE ? window->m_ruleApplicator->activeBorderColor().valueOr(BORDERCOLOR) : window->m_ruleApplicator->inactiveBorderColor().valueOr(BORDERCOLOR);
                pres.m_borderDecoration->m_gradient.m_previous = pres.m_borderDecoration->m_gradient.m_current;
            }

            const auto SHADOWACTIVE   = ScrollOverview::Config::getValue<Config::CGradientValueData>("decoration:shadow:color");
            const auto SHADOWINACTIVE = Config::mgr()->getConfigValue("decoration:shadow:color_inactive").setByUser ?
                ScrollOverview::Config::getValue<Config::CGradientValueData>("decoration:shadow:color_inactive") :
                SHADOWACTIVE;
            const auto GLOWACTIVE     = ScrollOverview::Config::getValue<Config::CGradientValueData>("decoration:glow:color");
            const auto GLOWINACTIVE   = Config::mgr()->getConfigValue("decoration:glow:color_inactive").setByUser ?
                ScrollOverview::Config::getValue<Config::CGradientValueData>("decoration:glow:color_inactive") :
                GLOWACTIVE;

            const auto TRAITS = window->backend().traits();
            if (TRAITS.overrideRedirect || TRAITS.suggestsNoBorder) {
                const Config::CGradientValueData TRANSPARENT{CHyprColor{0, 0, 0, 0}};
                if (pres.m_shadowDecoration)
                    pres.m_shadowDecoration->m_gradient.m_current = TRANSPARENT;
                if (pres.m_glowDecoration)
                    pres.m_glowDecoration->m_gradient.m_current = TRANSPARENT;
            } else {
                if (pres.m_shadowDecoration)
                    pres.m_shadowDecoration->m_gradient.m_current = ISACTIVE ? SHADOWACTIVE : SHADOWINACTIVE;
                if (pres.m_glowDecoration)
                    pres.m_glowDecoration->m_gradient.m_current = ISACTIVE ? GLOWACTIVE : GLOWINACTIVE;
            }
            if (pres.m_shadowDecoration)
                pres.m_shadowDecoration->m_gradient.m_previous = pres.m_shadowDecoration->m_gradient.m_current;
            if (pres.m_glowDecoration)
                pres.m_glowDecoration->m_gradient.m_previous = pres.m_glowDecoration->m_gradient.m_current;

            pres.alpha(Desktop::View::WINDOW_ALPHA_ACTIVE)->value() = getOverviewWindowTargetOpacity(window);

            const bool ISMODALSHADOWED = TRAITS.hasModalChild;
            float      dim             = ISACTIVE || window->m_ruleApplicator->noDim().valueOrDefault() || !ScrollOverview::Config::getValue<bool>("decoration:dim_inactive") ?
                0.F :
                ScrollOverview::Config::getValue<float>("decoration:dim_strength");
            if (ISMODALSHADOWED && ScrollOverview::Config::getValue<bool>("decoration:dim_modal"))
                dim += (1.F - dim) / 2.F;
            pres.m_dimPercent->value() = dim;
        }

        ~SOverviewPseudoFocusState() {
            if (!active)
                return;

            auto& pres = window->presentation();
            if (pres.m_borderDecoration) {
                pres.m_borderDecoration->m_gradient.m_current  = previousBorderColor;
                pres.m_borderDecoration->m_gradient.m_previous = previousBorderColorPrevious;
            }
            if (pres.m_shadowDecoration) {
                pres.m_shadowDecoration->m_gradient.m_current  = previousShadowColor;
                pres.m_shadowDecoration->m_gradient.m_previous = previousShadowColorPrevious;
            }
            if (pres.m_glowDecoration) {
                pres.m_glowDecoration->m_gradient.m_current  = previousGlowColor;
                pres.m_glowDecoration->m_gradient.m_previous = previousGlowColorPrevious;
            }
            pres.alpha(Desktop::View::WINDOW_ALPHA_ACTIVE)->value() = previousOpacity;
            pres.m_dimPercent->value()                              = previousDim;
            focusState->m_focusWindow                               = previousFocusWindow;
            focusState->m_focusSurface                              = previousFocusSurface;
        }
    };

    static void roundStandaloneWindowPassElements(const PHLWINDOW& window, PHLMONITOR monitor, float renderScale, size_t firstElement) {
        if (!window || !monitor)
            return;

        if (Fullscreen::controller()->isFullscreen(window))
            return;

        const int   rounding      = sc<int>(std::round(window->presentation().rounding() * monitor->m_scale * renderScale));
        const float roundingPower = window->presentation().roundingPower();

        if (rounding <= 0)
            return;

        auto& passElements = Render::IHyprRenderer::currentPass(g_pHyprRenderer->context()).m_passElements;
        for (size_t i = firstElement; i < passElements.size(); ++i) {
            const auto& passElement = passElements[i];
            if (!passElement.element)
                continue;

            auto* surfacePassElement = dc<CSurfacePassElement*>(passElement.element.get());
            if (!surfacePassElement || surfacePassElement->m_data.pWindow != window || surfacePassElement->m_data.popup)
                continue;

            surfacePassElement->m_data.dontRound     = false;
            surfacePassElement->m_data.rounding      = rounding;
            surfacePassElement->m_data.roundingPower = roundingPower;
        }
    }

    static void blockOverviewWindowBlurOptimization(const PHLWINDOW& window, size_t firstElement) {
        if (!window)
            return;

        auto& passElements = Render::IHyprRenderer::currentPass(g_pHyprRenderer->context()).m_passElements;
        for (size_t i = firstElement; i < passElements.size(); ++i) {
            const auto& passElement = passElements[i];
            if (!passElement.element)
                continue;

            auto* surfacePassElement = dc<CSurfacePassElement*>(passElement.element.get());
            if (!surfacePassElement || surfacePassElement->m_data.pWindow != window)
                continue;

            surfacePassElement->m_data.blockBlurOptimization = true;
        }
    }

    static void scaleOverviewChildSurfaceGeometry(const PHLWINDOW& window, const Vector2D& targetPosition, const Vector2D& targetSize, size_t firstElement) {
        if (!window)
            return;

        const auto REPORTEDSIZE = window->backend().reportedSize();
        if (REPORTEDSIZE.x <= 0 || REPORTEDSIZE.y <= 0)
            return;

        const Vector2D SURFACESCALE = targetSize / REPORTEDSIZE;
        auto&          passElements = Render::IHyprRenderer::currentPass(g_pHyprRenderer->context()).m_passElements;

        for (size_t i = firstElement; i < passElements.size(); ++i) {
            const auto& passElement = passElements[i];
            if (!passElement.element)
                continue;

            auto* surfacePassElement = dc<CSurfacePassElement*>(passElement.element.get());
            if (!surfacePassElement || surfacePassElement->m_data.pWindow != window || surfacePassElement->m_data.mainSurface)
                continue;

            if (surfacePassElement->m_data.popup) {
                // Popup positions are relative to the unscaled top-level window,
                // while `pos` already contains the overview window position.
                // Scale that relative part, including the popup's own subsurface
                // offset, around the overview window origin.
                surfacePassElement->m_data.pos = targetPosition + (surfacePassElement->m_data.pos - targetPosition) * SURFACESCALE;
                surfacePassElement->m_data.localPos *= SURFACESCALE;

                // Hyprland deliberately disables squishing for popups, which also
                // disables its resize scaling. Re-enable it for this pass element,
                // but expand the clamp dimensions to the complete scaled surface
                // so the popup remains allowed to extend beyond the main window.
                const auto SURFACESIZE                     = surfacePassElement->m_data.surface->m_current.size.clamp({2.F, 2.F}, {INFINITY, INFINITY}) * SURFACESCALE;
                surfacePassElement->m_data.w               = std::max(1.0, surfacePassElement->m_data.localPos.x + SURFACESIZE.x + 1.0);
                surfacePassElement->m_data.h               = std::max(1.0, surfacePassElement->m_data.localPos.y + SURFACESIZE.y + 1.0);
                surfacePassElement->m_data.squishOversized = true;
                continue;
            }

            // Hyprland scales a regular subsurface texture during a resize, but
            // its cumulative position remains in the client's reported coordinate
            // space. Apply the same scale to the position so embedded dmabuf
            // surfaces (OBS preview, OrcaSlicer viewport, etc.) stay attached.
            surfacePassElement->m_data.localPos *= SURFACESCALE;
        }
    }

    static void raiseWindowPopups(const PHLWINDOW& window, size_t firstElement, const std::optional<Render::SRenderModifData>& popupTransform = std::nullopt) {
        if (!window)
            return;

        auto& pass         = Render::IHyprRenderer::currentPass(g_pHyprRenderer->context());
        auto& passElements = pass.m_passElements;
        if (firstElement >= passElements.size())
            return;

        if (popupTransform) {
            using TPassElement = std::remove_reference_t<decltype(passElements)>::value_type;
            std::vector<TPassElement> popups;

            for (auto it = passElements.begin() + firstElement; it != passElements.end();) {
                const auto* surfacePassElement = it->element ? dc<const CSurfacePassElement*>(it->element.get()) : nullptr;
                if (!surfacePassElement || surfacePassElement->m_data.pWindow != window || !surfacePassElement->m_data.popup) {
                    ++it;
                    continue;
                }

                popups.emplace_back(std::move(*it));
                it = passElements.erase(it);
            }

            if (popups.empty())
                return;

            pass.add(makeUnique<CRendererHintsPassElement>(CRendererHintsPassElement::SData{.renderModif = *popupTransform}));
            for (auto& popup : popups)
                passElements.emplace_back(std::move(popup));
            pass.add(makeUnique<CRendererHintsPassElement>(CRendererHintsPassElement::SData{.renderModif = Render::SRenderModifData{}}));
            return;
        }

        // renderWindow queues popups after the main surface, but overview adds its
        // own decorations and border afterwards. Keep every non-popup element in
        // its original order and move only this window's popup surfaces on top.
        std::stable_partition(passElements.begin() + firstElement, passElements.end(), [&window](const auto& passElement) {
            if (!passElement.element)
                return true;

            const auto* surfacePassElement = dc<const CSurfacePassElement*>(passElement.element.get());
            return !surfacePassElement || surfacePassElement->m_data.pWindow != window || !surfacePassElement->m_data.popup;
        });
    }

    bool shouldBlurBackground(const PHLWINDOW& window) {
        return window && window->shouldBlur();
    }

    static bool overviewBoxContains(const CBox& outer, const CBox& inner) {
        constexpr float EPSILON = 0.5F;
        return inner.x >= outer.x - EPSILON && inner.y >= outer.y - EPSILON && inner.x + inner.width <= outer.x + outer.width + EPSILON &&
            inner.y + inner.height <= outer.y + outer.height + EPSILON;
    }

    static bool overviewWindowFitsWorkspaceBox(const CBox* workspaceBox, const CBox* windowBox) {
        return !workspaceBox || !windowBox || overviewBoxContains(*workspaceBox, *windowBox);
    }

    static bool overviewWorkspaceBoxReadyForPrecomputedBlur(PHLMONITOR monitor, const CBox* workspaceBox) {
        if (!monitor || !workspaceBox)
            return true;

        constexpr float EPSILON    = 0.5F;
        const auto      RENDERSIZE = monitor->m_size * monitor->m_scale;

        return workspaceBox->x >= -EPSILON && workspaceBox->y >= -EPSILON && workspaceBox->x + workspaceBox->width <= RENDERSIZE.x + EPSILON &&
            workspaceBox->y + workspaceBox->height <= RENDERSIZE.y + EPSILON;
    }

    bool shouldUsePrecomputedBlur(const PHLWINDOW& window, PHLMONITOR monitor, const CBox* workspaceBox, const CBox* windowBox, bool dragged) {
        return !dragged && ScrollOverview::Config::getValue<bool>("decoration:blur:new_optimizations") && shouldShowOverviewWindow(window) && !window->isFloating() &&
            shouldBlurBackground(window) && overviewWindowFitsWorkspaceBox(workspaceBox, windowBox) && overviewWorkspaceBoxReadyForPrecomputedBlur(monitor, workspaceBox);
    }

    void forceDecoRecalc(const PHLWINDOW& window) {
        const auto WINDOW = getOverviewWindowToShow(window);
        if (!validMapped(WINDOW))
            return;

        g_pDecorationPositioner->forceRecalcFor(WINDOW);
        WINDOW->presentation().updateDecorations();
    }

    void renderOverviewWindow(const SRenderParams& params) {
        if (!params.window)
            return;

        const SOverviewPseudoFocusState pseudoFocusState{params.window, params.pseudoFocusWindow};
        const bool                      fullscreen = Fullscreen::controller()->isFullscreen(params.window);
        const SOverviewWindowMetrics    metrics    = getOverviewWindowMetrics(params.monitor, params.window, params.renderScale);

        if (!fullscreen)
            renderOverviewWindowShadow(params.monitor, params.window, params.windowBox, metrics, params.selected);

        const auto underDecos =
            renderOverviewCustomDecorations(params.monitor, params.window, params.workspaceBox ? *params.workspaceBox : CBox{}, params.windowBox, metrics, DECORATION_LAYER_UNDER);
        if (underDecos.queuedAny) {
            OverviewRender::flushPass(params.monitor);
            for (auto it = underDecos.restoreFns.rbegin(); it != underDecos.restoreFns.rend(); ++it)
                (*it)();
        }

        const Vector2D                          previousWindowPos       = params.window->positionAnimation()->value();
        const Vector2D                          previousWindowSize      = params.window->sizeAnimation()->value();
        const bool                              previousAnimatingIn     = params.window->presentation().m_animatingIn;
        const bool                              previousSizeAnimating   = params.window->sizeAnimation()->isBeingAnimated();
        const auto                              WORKSPACE               = params.window->m_workspace;
        const bool                              OVERRIDEWORKSPACEOFFSET = WORKSPACE && !windowIsPinned(params.window);
        const Vector2D                          previousWorkspaceOffset = OVERRIDEWORKSPACEOFFSET ? WORKSPACE->m_renderOffset->value() : Vector2D{};
        const float                             previousWorkspaceAlpha  = OVERRIDEWORKSPACEOFFSET && WORKSPACE->m_alpha ? WORKSPACE->m_alpha->value() : 1.F;
        std::optional<Render::SRenderModifData> cameraTransform;

        if (params.cameraTransform && params.monitor) {
            const auto SOURCEGEOMETRY = params.window->geometricBox(Desktop::View::IGeometric::GEOMETRIC_CURRENT);
            const CBox SOURCEBOX{
                (SOURCEGEOMETRY.pos() - params.monitor->m_position) * params.monitor->m_scale,
                SOURCEGEOMETRY.size() * params.monitor->m_scale,
            };

            Render::SRenderModifData transform;
            transform.modifs.emplace_back(Render::SRenderModifData::RMOD_TYPE_SCALE, params.renderScale);
            transform.modifs.emplace_back(Render::SRenderModifData::RMOD_TYPE_TRANSLATE, params.windowBox.pos() - SOURCEBOX.pos() * params.renderScale);
            cameraTransform = std::move(transform);
        }

        if (!cameraTransform) {
            params.window->positionAnimation()->value() =
                params.monitor->m_position + params.windowBox.pos() / params.monitor->m_scale - params.window->presentation().floatingOffset();
            params.window->sizeAnimation()->value()     = params.windowBox.size() / params.monitor->m_scale;
            params.window->presentation().m_animatingIn = true;
            COverviewAnimatedVariableAccess::setBeingAnimated(params.window->sizeAnimation().get(), true);
        }
        if (OVERRIDEWORKSPACEOFFSET) {
            WORKSPACE->m_renderOffset->value() = {};
            // Persistent canvas can outlive the workspace. Newly-created or
            // hidden special workspaces therefore legitimately carry alpha 0,
            // but their live surfaces must remain visible on the canvas. Hyprland
            // snapshots this value into each queued surface pass, so override only
            // the current value while queuing and restore it synchronously below.
            if (WORKSPACE->m_alpha)
                WORKSPACE->m_alpha->value() = 1.F;
        }

        auto restoreWindowGeometry = Hyprutils::Utils::CScopeGuard([&] {
            if (!cameraTransform) {
                params.window->positionAnimation()->value() = previousWindowPos;
                params.window->sizeAnimation()->value()     = previousWindowSize;
                params.window->presentation().m_animatingIn = previousAnimatingIn;
                COverviewAnimatedVariableAccess::setBeingAnimated(params.window->sizeAnimation().get(), previousSizeAnimating);
            }
            if (OVERRIDEWORKSPACEOFFSET && WORKSPACE) {
                WORKSPACE->m_renderOffset->value() = previousWorkspaceOffset;
                if (WORKSPACE->m_alpha)
                    WORKSPACE->m_alpha->value() = previousWorkspaceAlpha;
            }
        });

        auto&        ctx                    = g_pHyprRenderer->context();
        auto&        pass                   = Render::IHyprRenderer::currentPass(ctx);
        const size_t firstWindowPassElement = pass.m_passElements.size();
        const bool   usePrecomputedBlur     = shouldUsePrecomputedBlur(params.window, params.monitor, params.workspaceBox, &params.windowBox, params.dragged);
        if (cameraTransform)
            pass.add(makeUnique<CRendererHintsPassElement>(CRendererHintsPassElement::SData{.renderModif = *cameraTransform}));
        g_pHyprRenderer->renderWindow(ctx, params.window, params.monitor, params.window->presentation().renderPresentation(), params.now, false, Render::RENDER_PASS_ALL, false,
                                      false);
        if (cameraTransform)
            pass.add(makeUnique<CRendererHintsPassElement>(CRendererHintsPassElement::SData{.renderModif = Render::SRenderModifData{}}));
        else {
            const Vector2D targetWindowPosition = params.monitor->m_position + params.windowBox.pos() / params.monitor->m_scale;
            scaleOverviewChildSurfaceGeometry(params.window, targetWindowPosition, params.window->sizeAnimation()->value(), firstWindowPassElement);
        }
        if (!usePrecomputedBlur)
            blockOverviewWindowBlurOptimization(params.window, firstWindowPassElement);
        roundStandaloneWindowPassElements(params.window, params.monitor, params.renderScale, firstWindowPassElement);

        renderOverviewCustomDecorations(params.monitor, params.window, params.workspaceBox ? *params.workspaceBox : CBox{}, params.windowBox, metrics, DECORATION_LAYER_OVER);
        renderOverviewCustomDecorations(params.monitor, params.window, params.workspaceBox ? *params.workspaceBox : CBox{}, params.windowBox, metrics, DECORATION_LAYER_OVERLAY);

        if (!fullscreen)
            renderOverviewGroupTabIndicators(params.monitor, params.window, params.windowBox, metrics, metrics.targetOpacity);
        if (!fullscreen)
            renderOverviewGroupTabTitles(params.monitor, params.window, params.windowBox, metrics, metrics.targetOpacity);

        if (!fullscreen)
            renderOverviewWindowBorder(params.monitor, params.window, params.windowBox, metrics, params.selected);

        raiseWindowPopups(params.window, firstWindowPassElement, cameraTransform);
        const bool previousNoSimplify = ctx.m_data.noSimplify;
        if (cameraTransform)
            ctx.m_data.noSimplify = true;
        auto restoreNoSimplify = Hyprutils::Utils::CScopeGuard([&ctx, previousNoSimplify] { ctx.m_data.noSimplify = previousNoSimplify; });
        OverviewRender::flushPass(params.monitor);
    }

} // namespace OverviewWindow
