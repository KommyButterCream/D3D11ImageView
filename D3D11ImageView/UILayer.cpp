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

    void UILayer::OpenContextMenu(Point2D position) noexcept
    {
        m_contextMenu.Open(position);
        SetVisible(true);
    }

    void UILayer::CloseContextMenu() noexcept
    {
        m_contextMenu.Close();
        SetVisible(false);
    }

    void UILayer::Shutdown() noexcept
    {
        SetVisible(false);
        m_contextMenu.Shutdown();
        m_initialized = false;
    }
}
