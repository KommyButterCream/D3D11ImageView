#pragma once

#include <d2d1.h> // for D2D1_COLOR_F

namespace D3D11ImageView::UI::Style
{
    // 크기는 DIP, 시간은 초 단위다. 화면에 그릴 때만 DPI 배율을 적용한다.
    namespace ContextMenu
    {
        inline constexpr float Margin = 8.0f;
        inline constexpr float IconColumn = 21.0f;
        inline constexpr float ShortcutWidth = 54.0f;

        inline constexpr float ShadowSigma = 10.0f;
        inline constexpr float ShadowOpacity = 0.35f;
        inline constexpr float ShadowOffsetY = 10.0f;
        inline constexpr float ShadowPadding = 3 * ShadowSigma + ShadowOffsetY;

        inline constexpr float Width = 244.0f;
        inline constexpr float Padding = 6.0f;
        inline constexpr float CornerRadius = 12.0f;
        inline constexpr float BorderWidth = 1.0f;
        inline constexpr float BlurSigma = 14.0f;

        inline constexpr float ItemHeight = 39.0f;
        inline constexpr float ItemPadding = 12.0f;
        inline constexpr float ItemCornerRadius = 7.0f;
        inline constexpr float IconSize = 18.0f;
        inline constexpr float ColumnGap = 10.0f;
        inline constexpr float TextSize = 14.0f;
        inline constexpr float ShortcutSize = 12.0f;

        inline constexpr float SeparatorHeight = 1.0f;
        inline constexpr float SeparatorMarginX = 7.0f;
        inline constexpr float SeparatorMarginY = 5.0f;

        // 색상은 알파를 미리 곱하지 않은 RGBA 값이다.
        inline constexpr D2D1_COLOR_F Panel{ 20 / 255.0f, 22 / 255.0f, 27 / 255.0f, 0.79f };
        inline constexpr D2D1_COLOR_F Border{ 1.0f, 1.0f, 1.0f, 43 / 255.0f };
        inline constexpr D2D1_COLOR_F Separator{ 1.0f, 1.0f, 1.0f, 33 / 255.0f };
        inline constexpr D2D1_COLOR_F Hover{ 1.0f, 1.0f, 1.0f, 28 / 255.0f };
        inline constexpr D2D1_COLOR_F Pressed{ 1.0f, 1.0f, 1.0f, 13 / 255.0f };
        inline constexpr D2D1_COLOR_F Text{ 242 / 255.0f, 243 / 255.0f, 246 / 255.0f, 1.0f };
        inline constexpr D2D1_COLOR_F Shortcut{ 1.0f, 1.0f, 1.0f, 168 / 255.0f };
        inline constexpr D2D1_COLOR_F Checkmark{ 120 / 255.0f, 215 / 255.0f, 1.0f, 1.0f };

        inline constexpr float OpenOffsetY = -4.0f;
        inline constexpr double OpenDuration = 0.160;
        inline constexpr double CloseDuration = 0.100;
        inline constexpr double HoverDelay = 0.050;
        inline constexpr double HoverFadeIn = 0.120;
        inline constexpr double HoverFadeOut = 0.090;
    }
}
