#pragma once

#include "Layer.h"

namespace D3D11ImageView
{
    class UILayer final : public Layer
    {
    public:
        ~UILayer() noexcept override;

        [[nodiscard]] RenderApi GetRenderApi() const noexcept override
        {
            return RenderApi::D2D;
        }

        HRESULT Initialize(ID3D11Device& device) override;
        HRESULT Render(const FrameContext& frameContext) override;
        void Shutdown() noexcept override;

    private:
        bool m_initialized = false;
    };
}
