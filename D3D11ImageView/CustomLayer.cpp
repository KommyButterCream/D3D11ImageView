#include "CustomLayer.h"
#include "ShapeDrawing.h"

#include <utility> // for std::move

namespace D3D11ImageView
{
    CustomLayer::~CustomLayer() noexcept
    {
        Shutdown();
    }

    HRESULT CustomLayer::Initialize(ID3D11Device&)
    {
        if (m_initialized)
        {
            return E_UNEXPECTED;
        }

        // D2D 자원은 Render에서 전달받는 컨텍스트로 생성한다.
        m_initialized = true;

        return S_OK;
    }

    HRESULT CustomLayer::Render(const FrameContext& frameContext)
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
            const D2D1_COLOR_F color{ 1.0f, 1.0f, 1.0f, 1.0f };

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
                16.0f,
                L"ko-KR",
                textFormat.GetAddressOf());

            if (FAILED(result))
            {
                return result;
            }

            result = textFormat->SetWordWrapping(
                DWRITE_WORD_WRAPPING_NO_WRAP);

            if (FAILED(result))
            {
                return result;
            }

            m_textFormat = std::move(textFormat);
        }

        // 작은 창에서는 카드가 들어갈 공간이 없으므로 생략한다.
        if (frameContext.m_viewWidth < 320 || frameContext.m_viewHeight < 180)
        {
            return S_OK;
        }

        constexpr auto space = CoordinateSpace::View;

        const Core::ShapeType::Rect2d panel
        {
            20.0, 60.0, 300.0, 160.0
        };

        // 하나의 브러시를 색상만 바꾸며 순서대로 사용한다.
        m_brush->SetColor(D2D1_COLOR_F{0.08f, 0.10f, 0.14f, 0.9f});

        ShapeDrawing::FillRectangle(frameContext, panel, space, *m_brush.Get());

        m_brush->SetColor(D2D1_COLOR_F{0.2f, 0.8f, 1.0f, 1.0f});

        ShapeDrawing::DrawRectangle(frameContext, panel, space, *m_brush.Get(), 2.0f);

        ShapeDrawing::FillCircle(
            frameContext,
            Core::ShapeType::Circle2d{ 48.0, 90.0, 8.0 },
            space,
            *m_brush.Get());

        ShapeDrawing::DrawLine(
            frameContext,
            Core::ShapeType::Line2d{ 36.0, 116.0, 284.0, 116.0 },
            space,
            *m_brush.Get(),
            1.0f);

        m_brush->SetColor(D2D1_COLOR_F{1.0f, 1.0f, 1.0f, 1.0f});

        HRESULT result = ShapeDrawing::DrawTextInView(
            frameContext,
            L"사용자 정의 레이어",
            Core::ShapeType::Rect2d{ 68.0, 76.0, 284.0, 106.0 },
            *m_textFormat.Get(),
            *m_brush.Get());

        if (FAILED(result))
        {
            return result;
        }

        return ShapeDrawing::DrawTextInView(
            frameContext,
            L"도형과 텍스트를 자유롭게 조합",
            Core::ShapeType::Rect2d{ 36.0, 126.0, 284.0, 154.0 },
            *m_textFormat.Get(),
            *m_brush.Get());
    }

    void CustomLayer::Shutdown() noexcept
    {
        m_textFormat.Reset();
        m_brush.Reset();

        m_initialized = false;
    }
}