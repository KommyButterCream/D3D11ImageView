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

        void OpenContextMenu(Point2D position, const UI::MenuLayout* layout = nullptr) noexcept;
        void CloseContextMenu() noexcept;
        void MenuInput(UI::MenuAction action, int index) noexcept;
        bool Update(double seconds) noexcept;

    private:
        UI::ContextMenu m_contextMenu;
        bool m_initialized = false;
    };
}
