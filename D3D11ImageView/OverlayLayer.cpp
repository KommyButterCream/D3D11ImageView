#include "OverlayLayer.h"

#include <utility>  // for std::move

namespace D3D11ImageView
{
    OverlayLayer::~OverlayLayer() noexcept
    {
        Shutdown();
    }

    HRESULT OverlayLayer::Initialize(ID3D11Device&)
    {
        if (m_initialized)
        {
            return E_UNEXPECTED;
        }

        m_initialized = true;

        return S_OK;
    }

    void OverlayLayer::SetLine(const Core::ShapeType::Line2d& line) noexcept
    {
        m_line = line;
    }

    void OverlayLayer::SetRectangle(const Core::ShapeType::Rect2d& rectangle) noexcept
    {
        m_rectangle = rectangle;
    }

    void OverlayLayer::SetCircle(const Core::ShapeType::Circle2d& circle) noexcept
    {
        m_circle = circle;
    }

    HRESULT OverlayLayer::Render(const FrameContext& frameContext)
    {
        if (!m_initialized)
        {
            return E_UNEXPECTED;
        }

        if (!IsVisible())
        {
            return S_OK;
        }

        auto& context = frameContext.m_d2dContext;

        if (!m_brush)
        {
            const D2D1_COLOR_F color
            {
                1.0f, 0.8f, 0.0f, 1.0f
            };

            const HRESULT result = context.CreateSolidColorBrush(
                &color,
                nullptr,
                m_brush.GetAddressOf());

            if (FAILED(result))
            {
                return result;
            }
        }

        if (!m_textFormat)
        {
            Microsoft::WRL::ComPtr<IDWriteTextFormat> textFormat;

            HRESULT result = frameContext.m_writeFactory.CreateTextFormat(
                L"맑은 고딕",
                nullptr,
                DWRITE_FONT_WEIGHT_NORMAL,
                DWRITE_FONT_STYLE_NORMAL,
                DWRITE_FONT_STRETCH_NORMAL,
                18.0f,
                L"ko-KR",
                textFormat.GetAddressOf());

            if (FAILED(result))
            {
                return result;
            }

            result = textFormat->SetWordWrapping(DWRITE_WORD_WRAPPING_NO_WRAP);

            if (FAILED(result))
            {
                return result;
            }

            m_textFormat = std::move(textFormat);
        }

        constexpr float strokeWidth = 2.0f;

        ShapeDrawing::DrawLine(frameContext, m_line, m_coordinateSpace, *m_brush.Get(), strokeWidth);
        ShapeDrawing::DrawRectangle(frameContext, m_rectangle, m_coordinateSpace, *m_brush.Get(), strokeWidth);
        ShapeDrawing::DrawCircle(frameContext, m_circle, m_coordinateSpace, *m_brush.Get(), strokeWidth);

        constexpr wchar_t text[] = L"휠: 확대/축소 | 오른쪽 드래그: 이동 | V: 이미지 표시";

        if (frameContext.m_viewWidth > 12 && frameContext.m_viewHeight > 12)
        {
            // 텍스트는 카메라 변환 없이 화면 왼쪽 위에 배치한다.
            const Core::ShapeType::Rect2d textArea
            {
                12.0f,
                12.0f,
                static_cast<double>(frameContext.m_viewWidth),
                static_cast<double>(frameContext.m_viewHeight)
            };

            return ShapeDrawing::DrawTextInView(
                frameContext, text, textArea, *m_textFormat.Get(), *m_brush.Get());
        }

        return S_OK;
    }

    void OverlayLayer::Shutdown() noexcept
    {
        m_textFormat.Reset();
        m_brush.Reset();
        m_initialized = false;
    }
}
