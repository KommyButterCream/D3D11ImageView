#pragma once

#include "../FrameContext.h"

#include <wrl/client.h> // for Microsoft::WRL::ComPtr

#include <array> // for std::array

namespace D3D11ImageView::UI
{
    class ContextMenu
    {
    public:
        void Open(Point2D position) noexcept;
        void Close() noexcept;
        void Shutdown() noexcept;

        HRESULT Render(const FrameContext& frame);

    private:
        enum class Command
        {
            Open,
            Save,
            Separator,
            Crosshair
        };

        struct Item
        {
            Command m_command;
            const wchar_t* m_label;
            const wchar_t* m_shortcut = L"";
            bool m_enabled = true;
            bool m_checked = false;
            bool m_visible = true;

            D2D1_RECT_F m_bounds{};
            Microsoft::WRL::ComPtr<IDWriteTextLayout> m_text;
            Microsoft::WRL::ComPtr<IDWriteTextLayout> m_hint;
        };

        void UpdateLayout(const FrameContext& frame);
        HRESULT PrepareText(IDWriteFactory& factory);
        HRESULT PrepareShadow(ID2D1DeviceContext& context);
        void DrawItem(ID2D1DeviceContext& context, const Item& item);
        void DrawIcon(ID2D1DeviceContext& context, Command command, float x, float y);

        // 입력 위치만 화면 픽셀이다. 패널과 각 항목의 좌표는 DIP로 관리한다.
        Point2D m_position{};
        D2D1_POINT_2F m_origin{};
        float m_height = 0.0f;
        float m_scale = 1.0f;
        bool m_open = false;

        std::array<Item, 4> m_items{{
            { Command::Open, L"이미지 열기", L"Ctrl+O" },
            { Command::Save, L"이미지 저장", L"Ctrl+S" },
            { Command::Separator, L"" },
            { Command::Crosshair, L"십자선 표시" }
        }};

        Microsoft::WRL::ComPtr<ID2D1SolidColorBrush> m_brush;
        Microsoft::WRL::ComPtr<ID2D1Bitmap1> m_shadow;
        float m_shadowScale = 0.0f;
        float m_shadowHeight = 0.0f;
    };
}
