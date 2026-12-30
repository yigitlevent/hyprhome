#include "render/OverviewRender.hpp"
#include <hyprland/src/render/Renderer.hpp>

namespace OverviewRender {

    void flushPass(PHLMONITOR monitor) {
        if (!monitor || !g_pHyprRenderer)
            return;

        auto& ctx  = g_pHyprRenderer->context();
        auto& pass = Render::IHyprRenderer::currentPass(ctx);
        if (pass.empty())
            return;

        pass.render(ctx, CRegion{CBox{{}, monitor->m_transformedSize}});
        pass.clear();
    }

}
