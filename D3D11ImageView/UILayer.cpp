#include "UILayer.h"

#include "ImageLayer.h"

#include <algorithm> // for std::min, std::max, std::clamp
#include <cwchar>    // for std::swprintf

namespace D3D11ImageView
{
    UILayer::~UILayer() noexcept
    {
        Shutdown();
    }

    HRESULT UILayer::Initialize(ID3D11Device&)
    {
        // 표시할 UI가 없으면 엔진이 D2D 그리기 구간 자체를 건너뛴다.
        SetVisible(false);
        m_initialized = true;

        return S_OK;
    }

    HRESULT UILayer::Render(const FrameContext& frameContext)
    {
        if (!m_initialized)
        {
            return E_UNEXPECTED;
        }

        // 메뉴 애니메이션이 끝날 때까지 십자선을 숨긴다.
        if (m_contextMenu.IsVisible())
        {
            return m_contextMenu.Render(frameContext);
        }

        const HRESULT result = DrawCrosshair(frameContext);

        return FAILED(result) ? result : DrawInspector(frameContext);
    }

    void UILayer::Shutdown() noexcept
    {
        SetVisible(false);
        m_image = nullptr;
        m_inspector = {-1, -1};
        m_panelBrush.Reset();
        m_format.Reset();
        m_crosshairBrush.Reset();
        m_point = {-1, -1};
        m_contextMenu.Shutdown();
        m_initialized = false;
    }

    void UILayer::SetInspector(Point2D point, const ImageLayer* image) noexcept
    {
        m_inspector = point;
        m_image = image;
        RefreshVisibility();
    }

    void UILayer::SetCrosshair(Point2D point, D2D1_COLOR_F color) noexcept
    {
        m_point = point;
        m_color = color;
        RefreshVisibility();
    }

    void UILayer::OpenContextMenu(Point2D position, const UI::MenuLayout* layout) noexcept
    {
        m_contextMenu.Open(position, layout);
        SetVisible(true);
    }

    void UILayer::CloseContextMenu() noexcept
    {
        m_contextMenu.Close();
    }

    void UILayer::MenuInput(UI::MenuAction action, int index) noexcept
    {
        m_contextMenu.Input(action, index);
    }

    bool UILayer::Update(double seconds) noexcept
    {
        const bool animate = m_contextMenu.Update(seconds);
        RefreshVisibility();

        return animate;
    }

    HRESULT UILayer::DrawInspector(const FrameContext& frame)
    {
        const float x = static_cast<float>(m_inspector.m_x);
        const float y = static_cast<float>(m_inspector.m_y);
        const float width = static_cast<float>(frame.m_viewWidth);
        const float height = static_cast<float>(frame.m_viewHeight);

        if (!m_image || x < 0 || y < 0 || x >= width || y >= height)
        {
            return S_OK;
        }

        // 마우스가 정지해도 줌과 관성 이동으로 그 아래 원본 픽셀이 바뀐다.
        PixelSample pixel{};

        if (!m_image->TryReadPixel(frame.m_camera.ViewToImage(m_inspector), pixel))
        {
            return S_OK;
        }

        auto& context = frame.m_d2dContext;

        if (!m_panelBrush)
        {
            const HRESULT result =
                context.CreateSolidColorBrush(D2D1::ColorF(0x16191F, 0.94f), m_panelBrush.GetAddressOf());

            if (FAILED(result))
            {
                return result;
            }
        }

        if (!m_format)
        {
            const HRESULT result = frame.m_writeFactory.CreateTextFormat(
                L"Consolas",
                nullptr,
                DWRITE_FONT_WEIGHT_NORMAL,
                DWRITE_FONT_STYLE_NORMAL,
                DWRITE_FONT_STRETCH_NORMAL,
                13,
                L"en-US",
                m_format.GetAddressOf());

            if (FAILED(result))
            {
                return result;
            }
        }

        wchar_t text[96]{};
        const int length = pixel.m_gray
                               ? std::swprintf(text, 96, L"X %u  Y %u\nGray %d", pixel.m_x, pixel.m_y, pixel.m_r)
                               : std::swprintf(
                                     text,
                                     96,
                                     L"X %u  Y %u\nR %3d  G %3d  B %3d  A %3d",
                                     pixel.m_x,
                                     pixel.m_y,
                                     pixel.m_r,
                                     pixel.m_g,
                                     pixel.m_b,
                                     pixel.m_a);

        if (length <= 0)
        {
            return E_FAIL;
        }

        const float w = pixel.m_gray && pixel.m_x < 100000 && pixel.m_y < 100000 ? 158.0f : 238.0f;
        constexpr float h = 56;
        const float scale = (std::min)({frame.m_dpiScale, width / w, height / h});
        const auto place = [scale](float cursor, float extent, float size)
        {
            const float span = size * scale;
            const float gap = 16 * scale;
            const float start = cursor + gap + span <= extent ? cursor + gap : cursor - gap - span;

            return std::clamp(start, 0.0f, (std::max)(0.0f, extent - span));
        };

        D2D1_MATRIX_3X2_F previous{};
        context.GetTransform(&previous);
        context.SetTransform(
            D2D1::Matrix3x2F::Scale(scale, scale) *
            D2D1::Matrix3x2F::Translation(place(x, width, w), place(y, height, h)));
        auto* brush = m_panelBrush.Get();
        const auto panel = D2D1::RoundedRect({0, 0, w, h}, 8, 8);
        brush->SetColor(D2D1::ColorF(0x16191F, 0.94f));
        context.FillRoundedRectangle(panel, brush);
        brush->SetColor(D2D1::ColorF(0xFFFFFF, 0.2f));
        context.DrawRoundedRectangle(panel, brush);
        brush->SetColor(D2D1::ColorF(0xF3F6FA));
        context.DrawText(
            text,
            static_cast<UINT>(length),
            m_format.Get(),
            D2D1::RectF(12, 10, w - 8, h),
            brush,
            D2D1_DRAW_TEXT_OPTIONS_CLIP);
        context.SetTransform(previous);

        return S_OK;
    }

    HRESULT UILayer::DrawCrosshair(const FrameContext& frameContext)
    {
        const float x = static_cast<float>(m_point.m_x);
        const float y = static_cast<float>(m_point.m_y);
        const float width = static_cast<float>(frameContext.m_viewWidth);
        const float height = static_cast<float>(frameContext.m_viewHeight);

        if (x < 0 || y < 0 || x >= width || y >= height)
        {
            return S_OK;
        }

        auto& context = frameContext.m_d2dContext;

        if (!m_crosshairBrush)
        {
            const HRESULT result = context.CreateSolidColorBrush(m_color, m_crosshairBrush.GetAddressOf());

            if (FAILED(result))
            {
                return result;
            }
        }

        // 뷰 픽셀 경계에 맞추고 교차점은 한 번만 합성한다.
        auto* brush = m_crosshairBrush.Get();
        brush->SetColor(m_color);
        context.FillRectangle({0, y, width, y + 1}, brush);
        context.FillRectangle({x, 0, x + 1, y}, brush);
        context.FillRectangle({x, y + 1, x + 1, height}, brush);

        return S_OK;
    }

    void UILayer::RefreshVisibility() noexcept
    {
        SetVisible(m_inspector.m_x >= 0 || m_point.m_x >= 0 || m_contextMenu.IsVisible());
    }
}
