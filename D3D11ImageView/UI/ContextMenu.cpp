#include "ContextMenu.h"
#include "UIStyle.h"

#include <d2d1_1helper.h>
#include <d2d1effects.h>
#include <algorithm> // for std::clamp, std::min, std::max
#include <cmath> // for std::ceil
#include <cwchar> // for std::wcslen

#pragma comment(lib, "dxguid.lib")

namespace D3D11ImageView::UI
{
    namespace Menu = Style::ContextMenu;
    using Microsoft::WRL::ComPtr;

    void ContextMenu::Open(Point2D position) noexcept
    {
        m_position = position;
        m_open = true;
    }

    void ContextMenu::Close() noexcept
    {
        m_open = false;
    }

    void ContextMenu::Shutdown() noexcept
    {
        Close();

        for (auto& item : m_items)
        {
            item.m_text.Reset();
            item.m_hint.Reset();
        }

        m_brush.Reset();
        m_shadow.Reset();
    }

    void ContextMenu::UpdateLayout(const FrameContext& frame)
    {
        float bottom = Menu::Padding;

        for (auto& item : m_items)
        {
            item.m_bounds = {};

            if (!item.m_visible)
            {
                continue;
            }

            const float top = bottom;
            bottom += item.m_command == Command::Separator
                ? 2 * Menu::SeparatorMarginY + Menu::SeparatorHeight
                : Menu::ItemHeight;

            item.m_bounds = { Menu::Padding, top, Menu::Width - Menu::Padding, bottom };
        }

        const float height = bottom + Menu::Padding;

        // 메뉴보다 작은 창에서만 패널 전체를 같은 비율로 줄인다.
        m_scale = (std::min)({ frame.m_dpiScale, frame.m_viewWidth / Menu::Width, frame.m_viewHeight / height });

        const float maxX = frame.m_viewWidth / m_scale - Menu::Width;
        const float maxY = frame.m_viewHeight / m_scale - height;
        const float marginX = std::clamp(maxX * 0.5f, 0.0f, Menu::Margin);
        const float marginY = std::clamp(maxY * 0.5f, 0.0f, Menu::Margin);
        const float x = std::clamp(
            static_cast<float>(m_position.m_x) / m_scale,
            marginX,
            (std::max)(marginX, maxX - marginX));
        const float y = std::clamp(
            static_cast<float>(m_position.m_y) / m_scale,
            marginY,
            (std::max)(marginY, maxY - marginY));

        m_origin = { x, y };
        m_height = height;
    }

    HRESULT ContextMenu::PrepareText(IDWriteFactory& factory)
    {
        auto create = [&](const wchar_t* text, bool shortcut, ComPtr<IDWriteTextLayout>& layout)
        {
            if (layout || !*text)
            {
                return S_OK;
            }

            ComPtr<IDWriteTextFormat> format;
            HRESULT result = factory.CreateTextFormat(
                L"Segoe UI",
                nullptr,
                DWRITE_FONT_WEIGHT_NORMAL,
                DWRITE_FONT_STYLE_NORMAL,
                DWRITE_FONT_STRETCH_NORMAL,
                shortcut ? Menu::ShortcutSize : Menu::TextSize,
                L"ko-KR",
                format.GetAddressOf());

            if (FAILED(result))
            {
                return result;
            }

            result = format->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_CENTER);

            if (FAILED(result))
            {
                return result;
            }

            if (shortcut)
            {
                result = format->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_TRAILING);

                if (FAILED(result))
                {
                    return result;
                }
            }

            const float labelWidth = Menu::Width - 2 * (Menu::Padding + Menu::ItemPadding)
                - Menu::IconColumn - 2 * Menu::ColumnGap - Menu::ShortcutWidth;

            return factory.CreateTextLayout(
                text,
                static_cast<UINT32>(std::wcslen(text)),
                format.Get(),
                shortcut ? Menu::ShortcutWidth : labelWidth,
                Menu::ItemHeight,
                layout.GetAddressOf());
        };

        for (auto& item : m_items)
        {
            HRESULT result = create(item.m_label, false, item.m_text);

            if (FAILED(result))
            {
                return result;
            }

            result = create(item.m_shortcut, true, item.m_hint);

            if (FAILED(result))
            {
                return result;
            }
        }

        return S_OK;
    }

    HRESULT ContextMenu::PrepareShadow(ID2D1DeviceContext& context)
    {
        const float height = m_height;

        if (m_shadow && m_shadowScale == m_scale && m_shadowHeight == height)
        {
            return S_OK;
        }

        // 별도 그리기 컨텍스트를 사용해 엔진의 백 버퍼와 BeginDraw 상태를 유지한다.
        ComPtr<ID2D1Device> device;
        context.GetDevice(device.GetAddressOf());
        ComPtr<ID2D1DeviceContext> offscreen;

        HRESULT result = device->CreateDeviceContext(
            D2D1_DEVICE_CONTEXT_OPTIONS_NONE,
            offscreen.GetAddressOf());

        if (FAILED(result))
        {
            return result;
        }

        const float pad = Menu::ShadowPadding;
        const auto size = D2D1::SizeU(
            static_cast<UINT32>(std::ceil((Menu::Width + pad * 2) * m_scale)),
            static_cast<UINT32>(std::ceil((height + pad * 2) * m_scale)));
        const auto props = D2D1::BitmapProperties1(
            D2D1_BITMAP_OPTIONS_TARGET,
            D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED));

        ComPtr<ID2D1Bitmap1> mask;
        ComPtr<ID2D1Bitmap1> shadow;

        result = offscreen->CreateBitmap(
            size,
            nullptr,
            0,
            props,
            mask.GetAddressOf());

        if (FAILED(result))
        {
            return result;
        }

        result = offscreen->CreateBitmap(
            size,
            nullptr,
            0,
            props,
            shadow.GetAddressOf());

        if (FAILED(result))
        {
            return result;
        }

        const auto outline = D2D1::RoundedRect(
            D2D1::RectF(pad, pad, pad + Menu::Width, pad + height),
            Menu::CornerRadius,
            Menu::CornerRadius);
        const auto transparent = D2D1::ColorF(0.0f, 0.0f, 0.0f, 0.0f);
        const auto scale = D2D1::Matrix3x2F::Scale(m_scale, m_scale);

        offscreen->SetTarget(mask.Get());
        offscreen->BeginDraw();
        offscreen->Clear(transparent);
        offscreen->SetTransform(scale);
        m_brush->SetColor(D2D1::ColorF(D2D1::ColorF::White));
        offscreen->FillRoundedRectangle(outline, m_brush.Get());
        result = offscreen->EndDraw();

        if (FAILED(result))
        {
            return result;
        }

        ComPtr<ID2D1Effect> effect;
        result = offscreen->CreateEffect(CLSID_D2D1Shadow, effect.GetAddressOf());

        if (FAILED(result))
        {
            return result;
        }

        effect->SetInput(0, mask.Get());
        result = effect->SetValue(D2D1_SHADOW_PROP_BLUR_STANDARD_DEVIATION, Menu::ShadowSigma * m_scale);

        if (FAILED(result))
        {
            return result;
        }

        offscreen->SetTarget(shadow.Get());
        offscreen->BeginDraw();
        offscreen->Clear(transparent);
        offscreen->SetTransform(D2D1::Matrix3x2F::Translation(0, Menu::ShadowOffsetY * m_scale));
        offscreen->DrawImage(effect.Get());

        // 반투명 패널 안쪽까지 그림자가 덮어 배경이 어두워지지 않게 한다.
        offscreen->SetTransform(scale);
        offscreen->SetPrimitiveBlend(D2D1_PRIMITIVE_BLEND_COPY);
        m_brush->SetColor(transparent);
        offscreen->FillRoundedRectangle(outline, m_brush.Get());
        result = offscreen->EndDraw();

        if (FAILED(result))
        {
            return result;
        }

        offscreen->SetTarget(nullptr);
        m_shadow = shadow;
        m_shadowHeight = height;
        m_shadowScale = m_scale;

        return S_OK;
    }

    void ContextMenu::DrawIcon(
        ID2D1DeviceContext& context,
        Command command,
        float x,
        float y)
    {
        // HTML 시안과 같은 24단위 좌표로 아이콘을 정의한다.
        constexpr float unit = Menu::IconSize / 24;
        const auto point = [=](float a, float b) { return D2D1::Point2F(x + a * unit, y + b * unit); };
        const auto line = [&](float a, float b, float c, float d)
        {
            context.DrawLine(point(a, b), point(c, d), m_brush.Get(), 1.55f * unit);
        };

        switch (command)
        {
        case Command::Open:
            line(3, 19, 3, 4);
            line(3, 4, 10, 4);
            line(10, 4, 12, 7);
            line(12, 7, 21, 7);
            line(21, 7, 21, 10);
            line(3, 19, 6, 11);
            line(6, 11, 22, 11);
            line(22, 11, 19, 20);
            line(19, 20, 3, 20);
            break;

        case Command::Save:
            line(3, 21, 3, 3);
            line(3, 3, 17, 3);
            line(17, 3, 21, 7);
            line(21, 7, 21, 21);
            line(21, 21, 3, 21);
            line(8, 3, 8, 9);
            line(8, 9, 16, 9);
            line(16, 9, 16, 3);
            line(7, 21, 7, 13);
            line(7, 13, 17, 13);
            line(17, 13, 17, 21);
            break;

        case Command::Crosshair:
            context.DrawEllipse(D2D1::Ellipse(point(12, 12), 8 * unit, 8 * unit), m_brush.Get(), 1.55f * unit);
            line(12, 1, 12, 7);
            line(12, 17, 12, 23);
            line(1, 12, 7, 12);
            line(17, 12, 23, 12);
            break;

        case Command::Separator:
            break;
        }
    }

    void ContextMenu::DrawItem(ID2D1DeviceContext& context, const Item& item)
    {
        const auto& bounds = item.m_bounds;

        if (item.m_command == Command::Separator)
        {
            m_brush->SetColor(Menu::Separator);
            context.FillRectangle(
                D2D1::RectF(bounds.left + Menu::SeparatorMarginX, bounds.top + Menu::SeparatorMarginY,
                    bounds.right - Menu::SeparatorMarginX, bounds.bottom - Menu::SeparatorMarginY),
                m_brush.Get());

            return;
        }

        const float left = bounds.left + Menu::ItemPadding;
        const float right = bounds.right - Menu::ItemPadding;
        const float centerY = (bounds.top + bounds.bottom) * 0.5f;

        m_brush->SetOpacity(item.m_enabled ? 1.0f : 0.45f);
        m_brush->SetColor(Menu::Text);
        DrawIcon(context, item.m_command, left, centerY - Menu::IconSize * 0.5f);
        context.DrawTextLayout(
            D2D1::Point2F(left + Menu::IconColumn + Menu::ColumnGap, bounds.top),
            item.m_text.Get(),
            m_brush.Get());

        if (item.m_checked)
        {
            m_brush->SetColor(Menu::Checkmark);
            context.DrawLine({right - 15, centerY}, {right - 11, centerY + 4}, m_brush.Get(), 1.6f);
            context.DrawLine({right - 11, centerY + 4}, {right - 3, centerY - 4}, m_brush.Get(), 1.6f);
        }
        else if (item.m_hint)
        {
            m_brush->SetColor(Menu::Shortcut);
            context.DrawTextLayout(
                D2D1::Point2F(right - Menu::ShortcutWidth, bounds.top),
                item.m_hint.Get(),
                m_brush.Get());
        }

        m_brush->SetOpacity(1.0f);
    }

    HRESULT ContextMenu::Render(const FrameContext& frame)
    {
        if (!m_open || !frame.m_viewWidth || !frame.m_viewHeight || frame.m_dpiScale <= 0)
        {
            return S_OK;
        }

        UpdateLayout(frame);
        auto& context = frame.m_d2dContext;
        HRESULT result = PrepareText(frame.m_writeFactory);

        if (FAILED(result))
        {
            return result;
        }

        if (!m_brush)
        {
            result = context.CreateSolidColorBrush(Menu::Panel, m_brush.GetAddressOf());

            if (FAILED(result))
            {
                return result;
            }
        }

        result = PrepareShadow(context);

        if (FAILED(result))
        {
            return result;
        }

        D2D1_MATRIX_3X2_F previous{};
        context.GetTransform(&previous);
        const auto previousTextMode = context.GetTextAntialiasMode();
        context.SetTextAntialiasMode(D2D1_TEXT_ANTIALIAS_MODE_GRAYSCALE);

        const float x = m_origin.x * m_scale;
        const float y = m_origin.y * m_scale;
        const float pad = Menu::ShadowPadding * m_scale;
        context.SetTransform(D2D1::Matrix3x2F::Translation(x - pad, y - pad));
        context.DrawBitmap(
            m_shadow.Get(),
            nullptr,
            Menu::ShadowOpacity,
            D2D1_BITMAP_INTERPOLATION_MODE_LINEAR);

        context.SetTransform(D2D1::Matrix3x2F::Scale(m_scale, m_scale) * D2D1::Matrix3x2F::Translation(x, y));
        const auto panel = D2D1::RoundedRect(
            D2D1::RectF(0, 0, Menu::Width, m_height),
            Menu::CornerRadius,
            Menu::CornerRadius);

        m_brush->SetColor(Menu::Panel);
        context.FillRoundedRectangle(panel, m_brush.Get());
        m_brush->SetColor(Menu::Border);
        context.DrawRoundedRectangle(panel, m_brush.Get(), Menu::BorderWidth);

        for (const auto& item : m_items)
        {
            if (item.m_visible)
            {
                DrawItem(context, item);
            }
        }

        context.SetTextAntialiasMode(previousTextMode);
        context.SetTransform(previous);

        return S_OK;
    }
}
