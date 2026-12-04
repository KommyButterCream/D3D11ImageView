#pragma once

#include "Layer.h"

#include <d2d1_1.h>     // for ID2D1SolidColorBrush
#include <dwrite.h>     // for IDWriteTextFormat
#include <wrl/client.h> // for Microsoft::WRL::ComPtr

namespace D3D11ImageView
{
    class CustomLayer final : public Layer
    {
    public:
        CustomLayer() = default;
        ~CustomLayer() noexcept override;

        [[nodiscard]] RenderApi GetRenderApi() const noexcept override
        {
            return RenderApi::D2D;
        }

        HRESULT Initialize(ID3D11Device& device) override;
        HRESULT Render(const FrameContext& frameContext) override;
        void Shutdown() noexcept override;

    private:
        Microsoft::WRL::ComPtr<ID2D1SolidColorBrush> m_brush;
        Microsoft::WRL::ComPtr<IDWriteTextFormat> m_textFormat;

        bool m_initialized = false;
    };
}
