#pragma once

#include "Layer.h"
#include "UI/ContextMenu.h"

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

        void SetCrosshair(Point2D point, D2D1_COLOR_F color) noexcept;
        void OpenContextMenu(Point2D position, const UI::MenuLayout* layout = nullptr) noexcept;
        void CloseContextMenu() noexcept;
        void MenuInput(UI::MenuAction action, int index) noexcept;
        bool Update(double seconds) noexcept;

    private:
        Point2D m_point{ -1, -1 };
        D2D1_COLOR_F m_color{};
        Microsoft::WRL::ComPtr<ID2D1SolidColorBrush> m_crosshairBrush;
        UI::ContextMenu m_contextMenu;
        bool m_initialized = false;
    };
}
