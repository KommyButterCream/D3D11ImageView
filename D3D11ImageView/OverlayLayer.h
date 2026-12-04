#pragma once

#include "Layer.h"

#include <ShapeType/Line2.h>
#include <ShapeType/Rect2.h>
#include <ShapeType/Circle2.h>

#include "ShapeDrawing.h"

#include <d2d1_1.h> // for ID2D1SolidColorBrush
#include <dwrite.h> // for IDWriteTextFormat
#include <wrl/client.h> // for Microsoft::WRL::ComPtr

namespace D3D11ImageView
{
    class OverlayLayer final : public Layer
    {
    public:
        OverlayLayer() = default;
        ~OverlayLayer() noexcept override;

        RenderApi GetRenderApi() const noexcept override
        {
            return RenderApi::D2D;
        }

        HRESULT Initialize(ID3D11Device& device) override;
        HRESULT Render(const FrameContext& frameContext) override;
        void Shutdown() noexcept override;

        void SetLine(const Core::ShapeType::Line2d& line) noexcept;
        void SetRectangle(const Core::ShapeType::Rect2d& rectangle) noexcept;
        void SetCircle(const Core::ShapeType::Circle2d& circle) noexcept;

        void SetCoordinateSpace(CoordinateSpace coordinateSpace) noexcept
        {
            m_coordinateSpace = coordinateSpace;
        }

        [[nodiscard]] CoordinateSpace GetCoordinateSpace() const noexcept
        {
            return m_coordinateSpace;
        }

   
    private:
        CoordinateSpace m_coordinateSpace = CoordinateSpace::View;

        Core::ShapeType::Line2d m_line{};
        Core::ShapeType::Rect2d m_rectangle{};
        Core::ShapeType::Circle2d m_circle{};

        Microsoft::WRL::ComPtr<ID2D1SolidColorBrush> m_brush;
        Microsoft::WRL::ComPtr<IDWriteTextFormat> m_textFormat;

        bool m_initialized = false;
    };
}
