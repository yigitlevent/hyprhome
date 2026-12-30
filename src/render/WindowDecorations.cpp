#include "render/WindowParts.hpp"

// Borders, shadows and title bars (hyprbars) of a window on the canvas.
namespace OverviewWindow {
    struct SHyprbarButtonMirror {
        std::string          cmd    = "";
        bool                 userfg = false;
        CHyprColor           fgcol  = CHyprColor(0, 0, 0, 0);
        CHyprColor           bgcol  = CHyprColor(0, 0, 0, 0);
        float                size   = 10.F;
        std::string          icon   = "";
        SP<Render::ITexture> iconTex;
    };

    struct SHyprbarGlobalStateMirror {
        std::vector<SHyprbarButtonMirror> buttons;
    };

    bool isOverviewHyprbarDecoration(IHyprWindowDecoration* decoration) {
        return decoration && decoration->getDecorationType() == DECORATION_CUSTOM && decoration->getDisplayName() == "Hyprbar";
    }

    static SHyprbarGlobalStateMirror* getOverviewHyprbarGlobalState() {
        if (!g_pPluginSystem)
            return nullptr;

        HANDLE hyprbarsHandle = nullptr;
        for (const auto* plugin : g_pPluginSystem->getAllPlugins()) {
            if (!plugin)
                continue;
            if (plugin->m_name == "hyprbars" || plugin->m_path.contains("hyprbars")) {
                hyprbarsHandle = plugin->m_handle;
                break;
            }
        }

        if (!hyprbarsHandle)
            return nullptr;

        void* const symbol = dlsym(hyprbarsHandle, "g_pGlobalState");
        if (!symbol)
            return nullptr;

        const auto STATEPTR = sc<UP<SHyprbarGlobalStateMirror>*>(symbol);
        if (!STATEPTR || !STATEPTR->get())
            return nullptr;

        return STATEPTR->get();
    }

    static float getOverviewHyprbarLogicalHeight(const PHLWINDOW& window) {
        if (!window || !window->m_ruleApplicator->decorate().valueOrDefault())
            return 0.F;

        for (const auto& deco : window->presentation().decorations()) {
            if (!isOverviewHyprbarDecoration(deco.get()))
                continue;

            const auto INFO = deco->getPositioningInfo();
            if (INFO.policy != DECORATION_POSITION_STICKY || INFO.edges != DECORATION_EDGE_TOP)
                continue;

            return std::max(0.F, sc<float>(INFO.desiredExtents.topLeft.y));
        }

        return 0.F;
    }

    static bool shouldOverviewBorderIncludeHyprbar(const PHLWINDOW& window) {
        const float hyprbarHeight = getOverviewHyprbarLogicalHeight(window);
        if (hyprbarHeight <= 0.F)
            return false;

        return ScrollOverview::Config::getValue<bool>("plugin:hyprbars:bar_precedence_over_border");
    }

    static bool shouldOverviewShadowIncludeHyprbar(const PHLWINDOW& window, bool borderIncludesHyprbar) {
        const float hyprbarHeight = getOverviewHyprbarLogicalHeight(window);
        if (hyprbarHeight <= 0.F)
            return false;

        if (borderIncludesHyprbar)
            return true;

        return ScrollOverview::Config::getValue<bool>("plugin:hyprbars:bar_part_of_window");
    }

    SOverviewWindowMetrics getOverviewWindowMetrics(PHLMONITOR monitor, const PHLWINDOW& window, float renderScale) {
        SOverviewWindowMetrics metrics;
        metrics.renderScale   = renderScale;
        metrics.targetOpacity = getOverviewWindowTargetOpacity(window);

        if (!monitor || !window)
            return metrics;

        metrics.pxScale                 = monitor->m_scale * renderScale;
        metrics.borderSize              = window->presentation().borderSize();
        metrics.borderPx                = sc<int>(std::round(metrics.borderSize * monitor->m_scale));
        metrics.borderPxScaled          = metrics.borderSize * metrics.pxScale;
        metrics.roundingBase            = window->presentation().rounding();
        metrics.roundingPower           = window->presentation().roundingPower();
        metrics.correctionOffset        = metrics.borderSize * (M_SQRT2 - 1) * std::max(2.0 - metrics.roundingPower, 0.0);
        metrics.outerRound              = metrics.roundingBase > 0 ? (metrics.roundingBase + metrics.borderSize) - metrics.correctionOffset : 0.F;
        metrics.roundingPx              = sc<int>(std::round(metrics.roundingBase * metrics.pxScale));
        metrics.outerRoundPx            = sc<int>(std::round(metrics.outerRound * metrics.pxScale));
        metrics.hyprbarLogicalHeight    = getOverviewHyprbarLogicalHeight(window);
        metrics.borderIncludesHyprbar   = shouldOverviewBorderIncludeHyprbar(window);
        metrics.shadowIncludesHyprbar   = shouldOverviewShadowIncludeHyprbar(window, metrics.borderIncludesHyprbar);
        metrics.hyprbarHeightPx         = sc<int>(std::round(metrics.hyprbarLogicalHeight * metrics.pxScale));
        metrics.hyprbarHeightPxScaled   = metrics.hyprbarLogicalHeight * metrics.pxScale;
        metrics.hyprbarTopOffsetLogical = metrics.hyprbarLogicalHeight > 0.F ? metrics.hyprbarLogicalHeight + metrics.borderSize : 0.F;

        return metrics;
    }

    std::optional<SDecorationPositioningReply> getOverviewTopStickyDecorationReply(IHyprWindowDecoration* decoration, const PHLWINDOW& window, float heightScale) {
        if (!decoration || !window)
            return std::nullopt;

        const auto INFO = decoration->getPositioningInfo();
        if (INFO.policy != DECORATION_POSITION_STICKY || INFO.edges != DECORATION_EDGE_TOP)
            return std::nullopt;

        const float HEIGHT  = std::max(0.F, sc<float>(INFO.desiredExtents.topLeft.y) * heightScale);
        const float BORDER  = sc<float>(window->presentation().borderSize());
        const bool  PRECEDE = shouldOverviewBorderIncludeHyprbar(window);
        const float WIDTH   = PRECEDE ? window->size(Desktop::View::IGeometric::GEOMETRIC_CURRENT).x : window->size(Desktop::View::IGeometric::GEOMETRIC_CURRENT).x + BORDER * 2.F;
        const float YOFFSET = PRECEDE ? 0.F : BORDER;

        return SDecorationPositioningReply{
            .assignedGeometry = CBox{{-WIDTH / 2.F, -HEIGHT - YOFFSET}, {WIDTH, HEIGHT}},
        };
    }

    static CBox getOverviewOuterBorderBox(const CBox& windowBox, const SOverviewWindowMetrics& metrics) {
        CBox box = windowBox.copy().expand(metrics.borderPx);
        if (metrics.shadowIncludesHyprbar && metrics.hyprbarHeightPx > 0) {
            box.y -= metrics.hyprbarHeightPx;
            box.height += metrics.hyprbarHeightPx;
        }

        return box;
    }

    static CBox getOverviewBorderBox(const CBox& windowBox, const SOverviewWindowMetrics& metrics) {
        CBox box = windowBox;
        if (metrics.borderIncludesHyprbar && metrics.hyprbarHeightPx > 0) {
            box.y -= metrics.hyprbarHeightPx;
            box.height += metrics.hyprbarHeightPx;
        }

        return box;
    }

    static void renderOverviewHyprbarDecoration(SOverviewCustomDecorationRenderState& state, PHLMONITOR monitor, const PHLWINDOW& window, IHyprWindowDecoration* decoration,
                                                const CBox& windowBox, const SOverviewWindowMetrics& metrics) {
        if (!monitor || !window || !decoration)
            return;

        auto* const        HYPRBARGLOBALSTATE    = getOverviewHyprbarGlobalState();
        const bool         PARTOFWINDOW          = decoration->getDecorationFlags() & DECORATION_PART_OF_MAIN_WINDOW;
        const int          previousBarTextSize   = ScrollOverview::Config::getValue<int>("plugin:hyprbars:bar_text_size");
        const int          previousButtonPadding = ScrollOverview::Config::getValue<int>("plugin:hyprbars:bar_button_padding");
        std::vector<float> previousButtonSizes;
        if (HYPRBARGLOBALSTATE) {
            previousButtonSizes.reserve(HYPRBARGLOBALSTATE->buttons.size());
            for (auto& button : HYPRBARGLOBALSTATE->buttons) {
                previousButtonSizes.push_back(button.size);
                button.size *= metrics.renderScale;
            }
        }
        ScrollOverview::Config::setValue("plugin:hyprbars:bar_text_size", std::max(1, sc<int>(std::round(previousBarTextSize * metrics.renderScale))));
        ScrollOverview::Config::setValue("plugin:hyprbars:bar_button_padding", std::max(0, sc<int>(std::round(previousButtonPadding * metrics.renderScale))));

        const Vector2D previousWindowPos        = window->position(Desktop::View::IGeometric::GEOMETRIC_CURRENT);
        const Vector2D previousWindowSize       = window->size(Desktop::View::IGeometric::GEOMETRIC_CURRENT);
        const auto     WORKSPACE                = window->m_workspace;
        const bool     OVERRIDEWORKSPACEOFFSET  = WORKSPACE && !windowIsPinned(window);
        const Vector2D previousWorkspaceOffset  = OVERRIDEWORKSPACEOFFSET ? WORKSPACE->m_renderOffset->value() : Vector2D{};
        const auto     previousReplyData        = g_pDecorationPositioner->getDataFor(decoration, window);
        const auto     previousReply            = previousReplyData ? previousReplyData->lastReply : SDecorationPositioningReply{};
        const auto     previousRounding         = window->m_ruleApplicator->rounding();
        const auto     previousBorderSize       = window->m_ruleApplicator->borderSize();
        auto* const    borderDeco               = window->presentation().m_borderDecoration.get();
        const bool     previousBorderCacheDirty = borderDeco ? borderDeco->m_borderSizeCacheDirty : false;
        const int      previousCachedBorderSize = borderDeco ? borderDeco->m_cachedBorderSize : -1;

        const auto scaledRounding   = std::max<Config::INTEGER>(0, sc<Config::INTEGER>(std::round(window->m_ruleApplicator->rounding().valueOrDefault() * metrics.renderScale)));
        const auto scaledBorderSize = std::max<Config::INTEGER>(0, sc<Config::INTEGER>(std::round(window->presentation().borderSize() * metrics.renderScale)));
        window->m_ruleApplicator->rounding().set(scaledRounding, Desktop::Types::PRIORITY_SET_PROP);
        window->m_ruleApplicator->borderSize().set(scaledBorderSize, Desktop::Types::PRIORITY_SET_PROP);
        if (borderDeco)
            borderDeco->m_borderSizeCacheDirty = true;

        window->positionAnimation()->value() = monitor->m_position + windowBox.pos() / monitor->m_scale - window->presentation().floatingOffset();
        window->sizeAnimation()->value()     = windowBox.size() / monitor->m_scale;

        const auto REPLY = getOverviewTopStickyDecorationReply(decoration, window, metrics.renderScale);
        if (!REPLY) {
            window->positionAnimation()->value() = previousWindowPos;
            window->sizeAnimation()->value()     = previousWindowSize;
            ScrollOverview::Config::setValue("plugin:hyprbars:bar_text_size", previousBarTextSize);
            ScrollOverview::Config::setValue("plugin:hyprbars:bar_button_padding", previousButtonPadding);
            window->m_ruleApplicator->roundingOverride(previousRounding);
            window->m_ruleApplicator->borderSizeOverride(previousBorderSize);
            if (borderDeco) {
                borderDeco->m_borderSizeCacheDirty = previousBorderCacheDirty;
                borderDeco->m_cachedBorderSize     = previousCachedBorderSize;
            }
            if (HYPRBARGLOBALSTATE) {
                for (size_t i = 0; i < previousButtonSizes.size() && i < HYPRBARGLOBALSTATE->buttons.size(); ++i)
                    HYPRBARGLOBALSTATE->buttons[i].size = previousButtonSizes[i];
            }
            return;
        }

        if (OVERRIDEWORKSPACEOFFSET)
            WORKSPACE->m_renderOffset->value() = {};

        if (previousReplyData)
            previousReplyData->lastReply = *REPLY;
        decoration->onPositioningReply(*REPLY);

        decoration->draw(g_pHyprRenderer->context(), monitor, PARTOFWINDOW ? 1.F : metrics.targetOpacity, window->presentation().renderPresentation());

        state.queuedAny = true;
        state.restoreFns.emplace_back([window, decoration, WORKSPACE, OVERRIDEWORKSPACEOFFSET, previousWindowPos, previousWindowSize, previousWorkspaceOffset, previousReply,
                                       previousReplyData, previousBarTextSize, previousButtonPadding, previousButtonSizes, previousRounding, previousBorderSize,
                                       previousBorderCacheDirty, previousCachedBorderSize] {
            if (!window || !decoration)
                return;

            window->positionAnimation()->value() = previousWindowPos;
            window->sizeAnimation()->value()     = previousWindowSize;
            if (OVERRIDEWORKSPACEOFFSET && WORKSPACE)
                WORKSPACE->m_renderOffset->value() = previousWorkspaceOffset;

            if (previousReplyData)
                previousReplyData->lastReply = previousReply;
            decoration->onPositioningReply(previousReply);

            ScrollOverview::Config::setValue("plugin:hyprbars:bar_text_size", previousBarTextSize);
            ScrollOverview::Config::setValue("plugin:hyprbars:bar_button_padding", previousButtonPadding);
            window->m_ruleApplicator->roundingOverride(previousRounding);
            window->m_ruleApplicator->borderSizeOverride(previousBorderSize);
            if (auto* const borderDecoRestore = window->presentation().m_borderDecoration.get()) {
                borderDecoRestore->m_borderSizeCacheDirty = previousBorderCacheDirty;
                borderDecoRestore->m_cachedBorderSize     = previousCachedBorderSize;
            }
            if (auto* const HYPRBARGLOBALSTATE = getOverviewHyprbarGlobalState()) {
                for (size_t i = 0; i < previousButtonSizes.size() && i < HYPRBARGLOBALSTATE->buttons.size(); ++i)
                    HYPRBARGLOBALSTATE->buttons[i].size = previousButtonSizes[i];
            }
        });
    }

    void renderOverviewWindowShadow(PHLMONITOR monitor, const PHLWINDOW& window, const CBox& windowBox, const SOverviewWindowMetrics& metrics, bool selected) {
        if (!monitor || !window || (!window->mapped()))
            return;

        const auto PSHADOWS      = ScrollOverview::Config::getValue<int>("decoration:shadow:enabled");
        const auto PSHADOWSIZE   = ScrollOverview::Config::getValue<int>("decoration:shadow:range");
        const auto PSHADOWSCALE  = ScrollOverview::Config::getValue<float>("decoration:shadow:scale");
        const auto PSHADOWOFFSET = ScrollOverview::Config::getValue<Hyprlang::VEC2>("decoration:shadow:offset");

        if (PSHADOWS != 1 || PSHADOWSIZE <= 0)
            return;

        const auto TRAITS = window->backend().traits();
        if (TRAITS.overrideRedirect || TRAITS.suggestsNoBorder || !window->m_ruleApplicator->decorate().valueOrDefault() || window->m_ruleApplicator->noShadow().valueOrDefault())
            return;

        const int   rangePx      = sc<int>(std::round(PSHADOWSIZE * monitor->m_scale * metrics.renderScale));
        const float shadowScale  = std::clamp(PSHADOWSCALE, 0.F, 1.F);
        const auto  shadowOffset = Vector2D{PSHADOWOFFSET.x, PSHADOWOFFSET.y} * monitor->m_scale * metrics.renderScale;

        if (rangePx <= 0)
            return;

        CBox shadowBaseBox = getOverviewOuterBorderBox(windowBox, metrics);
        CBox cutoutBox     = windowBox;
        CBox shadowBox     = shadowBaseBox.copy().expand(rangePx).scaleFromCenter(shadowScale).translate(shadowOffset);
        shadowBox.round();

        if (shadowBox.width < 1 || shadowBox.height < 1)
            return;

        if (!window->presentation().m_shadowDecoration)
            return;

        const auto& shadowColor = window->presentation().m_shadowDecoration->m_gradient.m_current;
        if (std::ranges::none_of(shadowColor.m_colors, [](const CHyprColor& color) { return color.a > 0.F; }))
            return;

        Render::IHyprRenderer::currentPass(g_pHyprRenderer->context())
            .add(makeUnique<COverviewShadowPassElement>(COverviewShadowPassElement::SData{
                .monitor       = monitor,
                .fullBox       = shadowBox,
                .cutoutBox     = cutoutBox.round(),
                .rounding      = metrics.outerRoundPx,
                .roundingPower = metrics.roundingPower,
                .range         = rangePx,
                .renderPower   = ScrollOverview::Config::getValue<int>("decoration:shadow:render_power"),
                .color         = shadowColor,
                .alpha         = metrics.targetOpacity,
                .ignoreWindow  = true,
            }));
    }

    void renderOverviewWindowBorder(PHLMONITOR monitor, const PHLWINDOW& window, const CBox& windowBox, const SOverviewWindowMetrics& metrics, bool selected) {
        if (!monitor || !window || (!window->mapped()))
            return;

        if (metrics.borderSize <= 0.F || !window->presentation().m_borderDecoration)
            return;

        const auto& borderGrad = window->presentation().m_borderDecoration->m_gradient;
        auto        grad       = borderGrad.m_current;

        const CBox borderBox = getOverviewBorderBox(windowBox, metrics);

        CBorderPassElement::SBorderData data;
        data.box           = borderBox;
        data.grad1         = grad;
        data.round         = metrics.roundingPx;
        data.outerRound    = metrics.outerRoundPx;
        data.roundingPower = metrics.roundingPower;
        data.a             = metrics.targetOpacity;
        data.borderSize    = metrics.borderSize;
        if (borderGrad.m_fadeProgress && borderGrad.m_fadeProgress->isBeingAnimated()) {
            data.hasGrad2 = true;
            data.grad1    = borderGrad.m_previous;
            data.grad2    = grad;
            data.lerp     = borderGrad.m_fadeProgress->value();
        } else
            data.grad1 = grad;
        Render::IHyprRenderer::currentPass(g_pHyprRenderer->context()).add(makeUnique<CBorderPassElement>(data));
    }

    SOverviewCustomDecorationRenderState renderOverviewCustomDecorations(PHLMONITOR monitor, const PHLWINDOW& window, const CBox& workspaceBox, const CBox& windowBox,
                                                                         const SOverviewWindowMetrics& metrics, eDecorationLayer layer) {
        SOverviewCustomDecorationRenderState state;

        if (!monitor || !window)
            return state;

        window->presentation().updateDecorations();

        Render::SRenderModifData modif;
        modif.modifs.emplace_back(Render::SRenderModifData::RMOD_TYPE_SCALE, metrics.renderScale);
        modif.modifs.emplace_back(Render::SRenderModifData::RMOD_TYPE_TRANSLATE, workspaceBox.pos());
        bool  drewAny = false;
        auto& ctx     = g_pHyprRenderer->context();
        auto& pass    = Render::IHyprRenderer::currentPass(ctx);

        for (const auto& deco : window->presentation().decorations()) {
            if (!deco || deco->getDecorationType() != DECORATION_CUSTOM || deco->getDecorationLayer() != layer)
                continue;

            if (layer == DECORATION_LAYER_UNDER && isOverviewHyprbarDecoration(deco.get())) {
                renderOverviewHyprbarDecoration(state, monitor, window, deco.get(), windowBox, metrics);
                continue;
            }

            if (!drewAny) {
                pass.add(makeUnique<CRendererHintsPassElement>(CRendererHintsPassElement::SData{.renderModif = modif}));
                drewAny = true;
            }

            deco->updateWindow(window);
            deco->draw(ctx, monitor, metrics.targetOpacity, window->presentation().renderPresentation());
            state.queuedAny = true;
        }

        if (drewAny)
            pass.add(makeUnique<CRendererHintsPassElement>(CRendererHintsPassElement::SData{.renderModif = Render::SRenderModifData{}}));

        return state;
    }
}
