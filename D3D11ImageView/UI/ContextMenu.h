#pragma once

#include "../FrameContext.h"

#include <wrl/client.h> // for Microsoft::WRL::ComPtr

#include <array>    // for std::array
#include <iterator> // for std::size

namespace D3D11ImageView::UI
{
    enum class MenuAction
    {
        Open,
        Hover,
        RestartHover, // 병합 중 다른 항목을 거쳤으므로 지연 시간을 다시 시작한다.
        Press,
        Release,
        Focus,
        Close
    };

    enum class Command
    {
        Open,
        Save,
        Separator,
        ZoomIn,
        ZoomOut,
        ActualSize,
        FitImage,
        Crosshair,
        Custom
    };

    enum class AfterSelect
    {
        Close,
        KeepOpen
    };

    struct MenuEntry
    {
        static constexpr int LabelCapacity = 64;
        Command m_command = Command::Custom;
        wchar_t m_label[LabelCapacity]{};
        const wchar_t* m_shortcut = L"";
        AfterSelect m_afterSelect = AfterSelect::Close;
        bool m_enabled = true;
        bool m_checked = false;
        bool m_visible = m_command != Command::Custom;
        UINT m_id = 0;
        D2D1_RECT_F m_bounds{};

        bool Selectable() const noexcept
        {
            return m_visible && m_enabled && m_command != Command::Separator;
        }
    };

    // 두 스레드가 같은 배치 규칙을 사용하되 그리기 자원은 공유하지 않는다.
    struct MenuLayout
    {
        // 구분선도 한 행이다. 기본 항목 뒤에 사용자 항목을 배치한다.
        static constexpr MenuEntry BuiltIns[] = {{Command::Open, L"이미지 열기", L"Ctrl+O"},
            {Command::Save, L"이미지 저장", L"Ctrl+S"},
            {Command::Separator, L""},
            {Command::ZoomIn, L"확대", L"", AfterSelect::KeepOpen},
            {Command::ZoomOut, L"축소", L"", AfterSelect::KeepOpen},
            {Command::ActualSize, L"원본 크기 (1:1)", L"1", AfterSelect::KeepOpen},
            {Command::FitImage, L"화면에 맞춤", L"F", AfterSelect::KeepOpen},
            {Command::Separator, L""},
            {Command::Crosshair, L"십자선 표시"}};

        static constexpr int BuiltInCount = static_cast<int>(std::size(BuiltIns));
        static constexpr int MaxCustom = 8;
        static constexpr int Count = BuiltInCount + MaxCustom;

        MenuLayout() noexcept
        {
            for (int i = 0; i < BuiltInCount; ++i)
            {
                m_entries[i] = BuiltIns[i];
            }
        }

        std::array<MenuEntry, Count> m_entries{};

        D2D1_POINT_2F m_origin{};
        float m_height = 0.0f;
        float m_scale = 1.0f;

        void Arrange(
            Point2D position,
            float viewWidth,
            float viewHeight,
            float dpi) noexcept;

        bool Contains(Point2D point) const noexcept;
        int HitTest(Point2D point) const noexcept;
        int Next(int current, int step) const noexcept;
    };

    class ContextMenu
    {
    public:
        void Open(Point2D position, const MenuLayout* layout = nullptr) noexcept;
        void Close() noexcept;
        void Input(MenuAction action, int index) noexcept;
        bool Update(double seconds) noexcept;

        bool IsVisible() const noexcept
        {
            return m_open || m_opacity > 0.0f;
        }

        void Shutdown() noexcept;

        HRESULT Render(const FrameContext& frame);

    private:
        struct Item
        {
            float m_highlight = 0.0f;
            Microsoft::WRL::ComPtr<IDWriteTextLayout> m_text;
            Microsoft::WRL::ComPtr<IDWriteTextLayout> m_hint;
        };

        HRESULT PrepareText(IDWriteFactory& factory);
        HRESULT PrepareShadow(ID2D1DeviceContext& context);
        HRESULT PrepareBackdrop(ID2D1DeviceContext& context, float x, float y);
        void DrawItem(ID2D1DeviceContext& context, int index);
        void DrawIcon(
            ID2D1DeviceContext& context,
            Command command,
            float x,
            float y);

        // 입력 위치만 화면 픽셀이다. 패널과 각 항목의 좌표는 DIP로 관리한다.
        Point2D m_position{};
        MenuLayout m_layout{};
        std::array<Item, MenuLayout::Count> m_items{};
        bool m_open = false;
        float m_opacity = 0.0f;
        int m_hover = -1;
        int m_pressed = -1;
        double m_delay = 0.0;

        Microsoft::WRL::ComPtr<ID2D1SolidColorBrush> m_brush;
        Microsoft::WRL::ComPtr<ID2D1Bitmap1> m_shadow;
        Microsoft::WRL::ComPtr<ID2D1Bitmap1> m_background;
        Microsoft::WRL::ComPtr<ID2D1Effect> m_blur;
        Microsoft::WRL::ComPtr<ID2D1ImageBrush> m_backdrop;
        float m_shadowScale = 0.0f;
        float m_shadowHeight = 0.0f;
    };
}
