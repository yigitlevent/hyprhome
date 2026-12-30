#pragma once

// What the files that draw a window share.

#include "render/Window.hpp"
#include <algorithm>
#include <cmath>
#include <dlfcn.h>
#include <functional>
#define private   public
#define protected public
#include <hyprland/src/render/Renderer.hpp>
#include <hyprland/src/Compositor.hpp>
#include <hyprland/src/config/ConfigValue.hpp>
#include <hyprland/src/managers/SeatManager.hpp>
#include <hyprland/src/keybinds/Manager.hpp>
#include <hyprland/src/desktop/state/FocusState.hpp>
#include <hyprland/src/desktop/state/WindowState.hpp>
#include <hyprland/src/desktop/view/Group.hpp>
#include <hyprland/src/desktop/view/Popup.hpp>
#include <hyprland/src/desktop/view/WLSurface.hpp>
#include <hyprland/src/desktop/view/window/WindowPresentation.hpp>
#include <hyprland/src/desktop/view/window/WindowGroupMembership.hpp>
#include <hyprland/src/desktop/view/window/WindowBackend.hpp>
#include <hyprland/src/ipc/s2/S2.hpp>
#include <hyprland/src/plugins/PluginSystem.hpp>
#include <hyprland/src/render/pass/Pass.hpp>
#include <hyprland/src/render/pass/RectPassElement.hpp>
#include <hyprland/src/render/pass/BorderPassElement.hpp>
#include <hyprland/src/render/pass/RendererHintsPassElement.hpp>
#include <hyprland/src/render/pass/SurfacePassElement.hpp>
#include <hyprland/src/render/pass/TexPassElement.hpp>
#include <hyprland/src/render/types.hpp>
#include <hyprland/src/render/decorations/CHyprBorderDecoration.hpp>
#include <hyprland/src/render/decorations/CHyprDropShadowDecoration.hpp>
#include <hyprland/src/render/decorations/CHyprInnerGlowDecoration.hpp>
#include <hyprland/src/render/decorations/CHyprGroupBarDecoration.hpp>
#include <hyprland/src/render/decorations/DecorationPositioner.hpp>
#include <hyprland/src/config/shared/complex/ComplexDataTypes.hpp>
#include <hyprland/src/managers/fullscreen/FullscreenController.hpp>
#include <hyprland/src/protocols/XDGShell.hpp>
#include <hyprutils/utils/ScopeGuard.hpp>
#undef protected
#undef private
#include "settings/Config.hpp"
#include "render/OverviewPassElement.hpp"
#include "render/OverviewRender.hpp"

namespace OverviewWindow {
    struct SOverviewCustomDecorationRenderState {
        bool                               queuedAny = false;
        std::vector<std::function<void()>> restoreFns;
    };

    struct SOverviewWindowMetrics {
        float renderScale             = 1.F;
        float pxScale                 = 1.F;
        float targetOpacity           = 1.F;
        float borderSize              = 0.F;
        int   borderPx                = 0;
        float borderPxScaled          = 0.F;
        float roundingBase            = 0.F;
        float roundingPower           = 2.F;
        float correctionOffset        = 0.F;
        float outerRound              = 0.F;
        int   roundingPx              = 0;
        int   outerRoundPx            = 0;
        float hyprbarLogicalHeight    = 0.F;
        int   hyprbarHeightPx         = 0;
        float hyprbarHeightPxScaled   = 0.F;
        float hyprbarTopOffsetLogical = 0.F;
        bool  shadowIncludesHyprbar   = false;
        bool  borderIncludesHyprbar   = false;
    };

    // Window.cpp
    float getOverviewWindowTargetOpacity(const PHLWINDOW& window);

    // WindowDecorations.cpp
    SOverviewWindowMetrics                     getOverviewWindowMetrics(PHLMONITOR monitor, const PHLWINDOW& window, float renderScale);
    std::optional<SDecorationPositioningReply> getOverviewTopStickyDecorationReply(IHyprWindowDecoration* decoration, const PHLWINDOW& window, float heightScale = 1.F);
    void renderOverviewWindowShadow(PHLMONITOR monitor, const PHLWINDOW& window, const CBox& windowBox, const SOverviewWindowMetrics& metrics, bool selected);
    void renderOverviewWindowBorder(PHLMONITOR monitor, const PHLWINDOW& window, const CBox& windowBox, const SOverviewWindowMetrics& metrics, bool selected);
    bool isOverviewHyprbarDecoration(IHyprWindowDecoration* decoration);
    SOverviewCustomDecorationRenderState renderOverviewCustomDecorations(PHLMONITOR monitor, const PHLWINDOW& window, const CBox& workspaceBox, const CBox& windowBox,
                                                                         const SOverviewWindowMetrics& metrics, eDecorationLayer layer);

    // GroupTabs.cpp
    void renderOverviewGroupTabIndicators(PHLMONITOR monitor, const PHLWINDOW& window, const CBox& windowBox, const SOverviewWindowMetrics& metrics, float alpha);
    void renderOverviewGroupTabTitles(PHLMONITOR monitor, const PHLWINDOW& window, const CBox& windowBox, const SOverviewWindowMetrics& metrics, float alpha);
}
