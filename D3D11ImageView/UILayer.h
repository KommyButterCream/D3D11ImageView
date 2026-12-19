#pragma once

#include "Layer.h"
#include "UI/ContextMenu.h"

namespace D3D11ImageView
{
    class ImageLayer;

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

        // --- 포인터 표시 --- //
        void SetInspector(Point2D point, const ImageLayer* image) noexcept;
        void SetCrosshair(Point2D point, D2D1_COLOR_F color) noexcept;

        // --- 컨텍스트 메뉴 --- //
        void OpenContextMenu(Point2D position, const UI::MenuLayout* layout = nullptr) noexcept;
        void CloseContextMenu() noexcept;
        void MenuInput(UI::MenuAction action, int index) noexcept;
        bool Update(double seconds) noexcept;

    private:
        HRESULT DrawInspector(const FrameContext& frame);
        HRESULT DrawCrosshair(const FrameContext& frame);
        void RefreshVisibility() noexcept;

        // 같은 엔진이 소유한 이미지 레이어를 렌더링 중에만 참조한다.
        const ImageLayer* m_image = nullptr;
        Point2D m_inspector{-1, -1};
        Microsoft::WRL::ComPtr<IDWriteTextFormat> m_format;
        Microsoft::WRL::ComPtr<ID2D1SolidColorBrush> m_panelBrush;

        Point2D m_point{-1, -1};
        D2D1_COLOR_F m_color{};
        Microsoft::WRL::ComPtr<ID2D1SolidColorBrush> m_crosshairBrush;
        UI::ContextMenu m_contextMenu;
        bool m_initialized = false;
    };
}
