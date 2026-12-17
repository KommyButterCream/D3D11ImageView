#include "UILayer.h"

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
        context.FillRectangle({ 0, y, width, y + 1 }, brush);
        context.FillRectangle({ x, 0, x + 1, y }, brush);
        context.FillRectangle({ x, y + 1, x + 1, height }, brush);

        return S_OK;
    }

    void UILayer::SetCrosshair(Point2D point, D2D1_COLOR_F color) noexcept
    {
        m_point = point;
        m_color = color;
        SetVisible(m_point.m_x >= 0 || m_contextMenu.IsVisible());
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
        SetVisible(m_point.m_x >= 0 || m_contextMenu.IsVisible());

        return animate;
    }

    void UILayer::Shutdown() noexcept
    {
        SetVisible(false);
        m_crosshairBrush.Reset();
        m_point = { -1, -1 };
        m_contextMenu.Shutdown();
        m_initialized = false;
    }
}
