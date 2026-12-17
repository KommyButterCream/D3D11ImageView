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

        return m_contextMenu.Render(frameContext);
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
        SetVisible(m_contextMenu.IsVisible());

        return animate;
    }

    void UILayer::Shutdown() noexcept
    {
        SetVisible(false);
        m_contextMenu.Shutdown();
        m_initialized = false;
    }
}
