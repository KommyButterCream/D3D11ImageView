#include "ContextMenu.h"

#include "UIStyle.h"

#include <d2d1_1helper.h>
#include <d2d1effects.h>

#include <algorithm> // for std::clamp, std::min, std::max
#include <cmath>     // for std::ceil
#include <cwchar>    // for std::wcslen

#pragma comment(lib, "dxguid.lib")

namespace D3D11ImageView::UI
{
    namespace Menu = Style::ContextMenu;

    void MenuLayout::Arrange(
        Point2D position,
        float viewWidth,
        float viewHeight,
        float dpi) noexcept
    {
        float bottom = Menu::Padding;

        for (auto& item : m_entries)
        {
            item.m_bounds = {};

            if (!item.m_visible)
            {
                continue;
            }

            const float top = bottom;
            bottom += item.m_command == Command::Separator ? 2 * Menu::SeparatorMarginY + Menu::SeparatorHeight
                                                           : Menu::ItemHeight;

            item.m_bounds = {Menu::Padding, top, Menu::Width - Menu::Padding, bottom};
        }

        const float height = bottom + Menu::Padding;

        // 메뉴보다 작은 창에서만 패널 전체를 같은 비율로 줄인다.
        m_scale = (std::min)({dpi, viewWidth / Menu::Width, viewHeight / height});

        const float maxX = viewWidth / m_scale - Menu::Width;
        const float maxY = viewHeight / m_scale - height;
        const float marginX = std::clamp(maxX * 0.5f, 0.0f, Menu::Margin);
        const float marginY = std::clamp(maxY * 0.5f, 0.0f, Menu::Margin);
        const float x =
            std::clamp(static_cast<float>(position.m_x) / m_scale, marginX, (std::max)(marginX, maxX - marginX));
        const float y =
            std::clamp(static_cast<float>(position.m_y) / m_scale, marginY, (std::max)(marginY, maxY - marginY));

        m_origin = {x, y};
        m_height = height;
    }

    bool MenuLayout::Contains(Point2D point) const noexcept
    {
        const double x = point.m_x / m_scale - m_origin.x;
        const double y = point.m_y / m_scale - m_origin.y;

        return x >= 0 && x < Menu::Width && y >= 0 && y < m_height;
    }

    int MenuLayout::HitTest(Point2D point) const noexcept
    {
        // 열리는 동안에도 최종 위치를 기준으로 즉시 클릭할 수 있다.
        const double x = point.m_x / m_scale - m_origin.x;
        const double y = point.m_y / m_scale - m_origin.y;

        for (int i = 0; i < Count; ++i)
        {
            const auto& bounds = m_entries[i].m_bounds;

            if (m_entries[i].Selectable() && x >= bounds.left && x < bounds.right && y >= bounds.top &&
                y < bounds.bottom)
            {
                return i;
            }
        }

        return -1;
    }

    int MenuLayout::Next(int current, int step) const noexcept
    {
        if (current < 0)
        {
            current = step > 0 ? Count - 1 : 0;
        }

        for (int i = 0; i < Count; ++i)
        {
            current = (current + step + Count) % Count;

            if (m_entries[current].Selectable())
            {
                return current;
            }
        }

        return -1;
    }

    void ContextMenu::Open(Point2D position, const MenuLayout* layout) noexcept
    {
        m_hover = -1;
        m_pressed = -1;
        m_delay = 0.0;
        m_opacity = 0.0f;

        for (auto& item : m_items)
        {
            item.m_highlight = 0.0f;
        }

        // 이전 등록에서 만든 DirectWrite 레이아웃이 남지 않게 한다.
        for (int i = MenuLayout::BuiltInCount; i < MenuLayout::Count; ++i)
        {
            m_items[i].m_text.Reset();
        }

        m_layout = layout ? *layout : MenuLayout{};
        m_position = position;
        m_open = true;
    }

    void ContextMenu::Close() noexcept
    {
        m_open = false;
        m_pressed = -1;
    }

    void ContextMenu::Input(MenuAction action, int index) noexcept
    {
        if (action == MenuAction::Close)
        {
            Close();

            return;
        }

        if (!m_open)
        {
            return;
        }

        const bool hover = action == MenuAction::Hover || action == MenuAction::RestartHover;

        if (action == MenuAction::Press)
        {
            m_pressed = index;
        }
        else if (!hover)
        {
            m_pressed = -1;
        }

        if (action != MenuAction::Hover || index != m_hover)
        {
            m_hover = index;
            m_delay = hover ? Menu::HoverDelay : 0.0;
        }
    }

    bool ContextMenu::Update(double seconds) noexcept
    {
        const double dt = (std::max)(0.0, seconds);

        if (!m_open)
        {
            m_opacity = (std::max)(0.0f, m_opacity - static_cast<float>(dt / Menu::CloseDuration));

            return m_opacity > 0.0f;
        }

        m_opacity = (std::min)(1.0f, m_opacity + static_cast<float>(dt / Menu::OpenDuration));
        bool animate = m_opacity < 1.0f;

        // 지연 시간이 끝난 프레임은 남은 시간만 페이드 인에 사용한다.
        const double fadeIn = (std::max)(0.0, dt - m_delay);
        m_delay = (std::max)(0.0, m_delay - dt);

        for (int i = 0; i < MenuLayout::Count; ++i)
        {
            float& value = m_items[i].m_highlight;

            if (i == m_hover)
            {
                value = (std::min)(1.0f, value + static_cast<float>(fadeIn / Menu::HoverFadeIn));
                animate |= value < 1.0f;
            }
            else
            {
                value = (std::max)(0.0f, value - static_cast<float>(dt / Menu::HoverFadeOut));
                animate |= value > 0.0f;
            }
        }

        return animate;
    }

    void ContextMenu::Shutdown() noexcept
    {
        Close();
        m_opacity = 0.0f;

        for (auto& item : m_items)
        {
            item.m_text.Reset();
            item.m_hint.Reset();
        }

        m_brush.Reset();
        m_shadow.Reset();
        m_backdrop.Reset();
        m_blur.Reset();
        m_background.Reset();
    }

    HRESULT ContextMenu::Render(const FrameContext& frame)
    {
        if (!IsVisible() || !frame.m_viewWidth || !frame.m_viewHeight || frame.m_dpiScale <= 0)
        {
            return S_OK;
        }

        m_layout.Arrange(
            m_position,
            static_cast<float>(frame.m_viewWidth),
            static_cast<float>(frame.m_viewHeight),
            frame.m_dpiScale);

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

        const float x = m_layout.m_origin.x * m_layout.m_scale;
        const float offset = Menu::OpenOffsetY * (1.0f - m_opacity);
        const float y = (m_layout.m_origin.y + offset) * m_layout.m_scale;

        // 그림자와 메뉴가 복사본에 섞이지 않도록 먼저 배경을 확보한다.
        const bool hasBackdrop = SUCCEEDED(PrepareBackdrop(context, x, y));

        const float pad = Menu::ShadowPadding * m_layout.m_scale;
        context.SetTransform(D2D1::Matrix3x2F::Translation(x - pad, y - pad));
        context.DrawBitmap(
            m_shadow.Get(),
            nullptr,
            Menu::ShadowOpacity * m_opacity,
            D2D1_BITMAP_INTERPOLATION_MODE_LINEAR);

        if (hasBackdrop)
        {
            context.SetTransform(D2D1::Matrix3x2F::Translation(x, y));
            const float radius = Menu::CornerRadius * m_layout.m_scale;
            const auto bounds = D2D1::RectF(0, 0, Menu::Width * m_layout.m_scale, m_layout.m_height * m_layout.m_scale);
            context.FillRoundedRectangle(D2D1::RoundedRect(bounds, radius, radius), m_backdrop.Get());
        }

        context.SetTransform(
            D2D1::Matrix3x2F::Scale(m_layout.m_scale, m_layout.m_scale) * D2D1::Matrix3x2F::Translation(x, y));
        const auto panel = D2D1::RoundedRect(
            D2D1::RectF(0, 0, Menu::Width, m_layout.m_height),
            Menu::CornerRadius,
            Menu::CornerRadius);

        m_brush->SetOpacity(m_opacity);
        m_brush->SetColor(Menu::Panel);
        context.FillRoundedRectangle(panel, m_brush.Get());
        m_brush->SetColor(Menu::Border);
        context.DrawRoundedRectangle(panel, m_brush.Get(), Menu::BorderWidth);

        for (int i = 0; i < MenuLayout::Count; ++i)
        {
            if (m_layout.m_entries[i].m_visible)
            {
                DrawItem(context, i);
            }
        }

        m_brush->SetOpacity(1.0f);
        context.SetTextAntialiasMode(previousTextMode);
        context.SetTransform(previous);

        return S_OK;
    }

    HRESULT ContextMenu::PrepareText(IDWriteFactory& factory)
    {
        auto create = [&](const wchar_t* text,
                          bool shortcut,
                          Microsoft::WRL::ComPtr<IDWriteTextLayout>& layout,
                          bool hasHint = false)
        {
            if (layout || !*text)
            {
                return S_OK;
            }

            Microsoft::WRL::ComPtr<IDWriteTextFormat> format;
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

            result = format->SetWordWrapping(DWRITE_WORD_WRAPPING_NO_WRAP);

            if (FAILED(result))
            {
                return result;
            }

            const float labelWidth = Menu::Width - 2 * (Menu::Padding + Menu::ItemPadding) - Menu::IconColumn -
                                     Menu::ColumnGap - (hasHint ? Menu::ColumnGap + Menu::ShortcutWidth : 0.0f);

            return factory.CreateTextLayout(
                text,
                static_cast<UINT32>(std::wcslen(text)),
                format.Get(),
                shortcut ? Menu::ShortcutWidth : labelWidth,
                Menu::ItemHeight,
                layout.GetAddressOf());
        };

        for (int i = 0; i < MenuLayout::Count; ++i)
        {
            auto& item = m_items[i];
            const auto& entry = m_layout.m_entries[i];
            HRESULT result = create(entry.m_label, false, item.m_text, *entry.m_shortcut != 0);

            if (FAILED(result))
            {
                return result;
            }

            result = create(entry.m_shortcut, true, item.m_hint);

            if (FAILED(result))
            {
                return result;
            }
        }

        return S_OK;
    }

    HRESULT ContextMenu::PrepareShadow(ID2D1DeviceContext& context)
    {
        const float height = m_layout.m_height;

        if (m_shadow && m_shadowScale == m_layout.m_scale && m_shadowHeight == height)
        {
            return S_OK;
        }

        // 별도 그리기 컨텍스트를 사용해 엔진의 백 버퍼와 BeginDraw 상태를 유지한다.
        Microsoft::WRL::ComPtr<ID2D1Device> device;
        context.GetDevice(device.GetAddressOf());
        Microsoft::WRL::ComPtr<ID2D1DeviceContext> offscreen;

        HRESULT result = device->CreateDeviceContext(D2D1_DEVICE_CONTEXT_OPTIONS_NONE, offscreen.GetAddressOf());

        if (FAILED(result))
        {
            return result;
        }

        const float pad = Menu::ShadowPadding;
        const auto size = D2D1::SizeU(
            static_cast<UINT32>(std::ceil((Menu::Width + pad * 2) * m_layout.m_scale)),
            static_cast<UINT32>(std::ceil((height + pad * 2) * m_layout.m_scale)));
        const auto props = D2D1::BitmapProperties1(
            D2D1_BITMAP_OPTIONS_TARGET,
            D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED));

        Microsoft::WRL::ComPtr<ID2D1Bitmap1> mask;
        Microsoft::WRL::ComPtr<ID2D1Bitmap1> shadow;

        result = offscreen->CreateBitmap(size, nullptr, 0, props, mask.GetAddressOf());

        if (FAILED(result))
        {
            return result;
        }

        result = offscreen->CreateBitmap(size, nullptr, 0, props, shadow.GetAddressOf());

        if (FAILED(result))
        {
            return result;
        }

        const auto outline = D2D1::RoundedRect(
            D2D1::RectF(pad, pad, pad + Menu::Width, pad + height),
            Menu::CornerRadius,
            Menu::CornerRadius);
        const auto transparent = D2D1::ColorF(0.0f, 0.0f, 0.0f, 0.0f);
        const auto scale = D2D1::Matrix3x2F::Scale(m_layout.m_scale, m_layout.m_scale);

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

        Microsoft::WRL::ComPtr<ID2D1Effect> effect;
        result = offscreen->CreateEffect(CLSID_D2D1Shadow, effect.GetAddressOf());

        if (FAILED(result))
        {
            return result;
        }

        effect->SetInput(0, mask.Get());
        result = effect->SetValue(D2D1_SHADOW_PROP_BLUR_STANDARD_DEVIATION, Menu::ShadowSigma * m_layout.m_scale);

        if (FAILED(result))
        {
            return result;
        }

        offscreen->SetTarget(shadow.Get());
        offscreen->BeginDraw();
        offscreen->Clear(transparent);
        offscreen->SetTransform(D2D1::Matrix3x2F::Translation(0, Menu::ShadowOffsetY * m_layout.m_scale));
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
        m_shadowScale = m_layout.m_scale;

        return S_OK;
    }

    HRESULT ContextMenu::PrepareBackdrop(ID2D1DeviceContext& context, float x, float y)
    {
        // 블러가 패널 바깥 픽셀도 참조할 수 있도록 양쪽에 3σ씩 확보한다.
        const float sigma = Menu::BlurSigma * m_layout.m_scale;
        const float pad = std::ceil(3 * sigma);
        const auto view = context.GetPixelSize();
        const auto size = D2D1::SizeU(
            (std::min)(view.width, static_cast<UINT32>(std::ceil(Menu::Width * m_layout.m_scale + 2 * pad + 1))),
            (std::min)(view.height,
                static_cast<UINT32>(std::ceil(m_layout.m_height * m_layout.m_scale + 2 * pad + 1))));

        if (!size.width || !size.height)
        {
            return E_FAIL;
        }

        const auto cached = m_background ? m_background->GetPixelSize() : D2D1::SizeU();

        if (cached.width != size.width || cached.height != size.height)
        {
            Microsoft::WRL::ComPtr<ID2D1Bitmap1> background;
            Microsoft::WRL::ComPtr<ID2D1Effect> blur;
            Microsoft::WRL::ComPtr<ID2D1ImageBrush> brush;
            const auto props = D2D1::BitmapProperties1(D2D1_BITMAP_OPTIONS_NONE, context.GetPixelFormat());
            HRESULT result = context.CreateBitmap(size, nullptr, 0, props, background.GetAddressOf());

            if (FAILED(result))
            {
                return result;
            }

            result = context.CreateEffect(CLSID_D2D1GaussianBlur, blur.GetAddressOf());

            if (FAILED(result))
            {
                return result;
            }

            blur->SetInput(0, background.Get());
            result = blur->SetValue(D2D1_GAUSSIANBLUR_PROP_BORDER_MODE, D2D1_BORDER_MODE_HARD);

            if (FAILED(result))
            {
                return result;
            }

            Microsoft::WRL::ComPtr<ID2D1Image> output;
            blur->GetOutput(output.GetAddressOf());
            const auto bounds = D2D1::RectF(0, 0, static_cast<float>(size.width), static_cast<float>(size.height));
            result = context.CreateImageBrush(output.Get(), D2D1::ImageBrushProperties(bounds), brush.GetAddressOf());

            if (FAILED(result))
            {
                return result;
            }

            m_background = background;
            m_blur = blur;
            m_backdrop = brush;
        }

        // 화면 가장자리에서는 복사 시작점만 옮겨 애니메이션 중에도 자원을 재사용한다.
        const auto left = static_cast<UINT32>(std::clamp(x - pad, 0.0f, static_cast<float>(view.width - size.width)));
        const auto top = static_cast<UINT32>(std::clamp(y - pad, 0.0f, static_cast<float>(view.height - size.height)));
        const auto source = D2D1::RectU(left, top, left + size.width, top + size.height);
        const auto origin = D2D1::Point2U();
        HRESULT result = m_background->CopyFromRenderTarget(&origin, &context, &source);

        if (FAILED(result))
        {
            return result;
        }

        m_blur->SetInput(0, m_background.Get());
        m_backdrop->SetTransform(D2D1::Matrix3x2F::Translation(left - x, top - y));
        m_backdrop->SetOpacity(m_opacity);

        return m_blur->SetValue(D2D1_GAUSSIANBLUR_PROP_STANDARD_DEVIATION, sigma);
    }

    void ContextMenu::DrawItem(ID2D1DeviceContext& context, int index)
    {
        const auto& item = m_layout.m_entries[index];
        const auto& visual = m_items[index];
        const auto& bounds = item.m_bounds;

        if (item.m_command == Command::Separator)
        {
            m_brush->SetColor(Menu::Separator);
            context.FillRectangle(
                D2D1::RectF(
                    bounds.left + Menu::SeparatorMarginX,
                    bounds.top + Menu::SeparatorMarginY,
                    bounds.right - Menu::SeparatorMarginX,
                    bounds.bottom - Menu::SeparatorMarginY),
                m_brush.Get());

            return;
        }

        const float left = bounds.left + Menu::ItemPadding;
        const float right = bounds.right - Menu::ItemPadding;
        const float centerY = (bounds.top + bounds.bottom) * 0.5f;

        const bool pressed = m_pressed == index && m_hover == index;

        if (pressed || visual.m_highlight > 0)
        {
            m_brush->SetColor(pressed ? Menu::Pressed : Menu::Hover);
            m_brush->SetOpacity(m_opacity * (pressed ? 1.0f : visual.m_highlight));
            context.FillRoundedRectangle(
                D2D1::RoundedRect(bounds, Menu::ItemCornerRadius, Menu::ItemCornerRadius),
                m_brush.Get());
        }

        m_brush->SetOpacity(m_opacity * (item.m_enabled ? 1.0f : 0.45f));
        m_brush->SetColor(Menu::Text);
        DrawIcon(context, item.m_command, left, centerY - Menu::IconSize * 0.5f);
        context.DrawTextLayout(
            D2D1::Point2F(left + Menu::IconColumn + Menu::ColumnGap, bounds.top),
            visual.m_text.Get(),
            m_brush.Get(),
            D2D1_DRAW_TEXT_OPTIONS_CLIP);

        if (item.m_checked)
        {
            m_brush->SetColor(Menu::Checkmark);
            context.DrawLine({right - 15, centerY}, {right - 11, centerY + 4}, m_brush.Get(), 1.6f);
            context.DrawLine({right - 11, centerY + 4}, {right - 3, centerY - 4}, m_brush.Get(), 1.6f);
        }
        else if (visual.m_hint)
        {
            m_brush->SetColor(Menu::Shortcut);
            context.DrawTextLayout(
                D2D1::Point2F(right - Menu::ShortcutWidth, bounds.top),
                visual.m_hint.Get(),
                m_brush.Get());
        }

        m_brush->SetOpacity(m_opacity);
    }

    void ContextMenu::DrawIcon(
        ID2D1DeviceContext& context,
        Command command,
        float x,
        float y)
    {
        // HTML 시안과 같은 24단위 좌표로 아이콘을 정의한다.
        constexpr float unit = Menu::IconSize / 24;
        const auto point = [=](float a, float b)
        {
            return D2D1::Point2F(x + a * unit, y + b * unit);
        };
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

        case Command::ZoomIn:
        case Command::ZoomOut:
            context.DrawEllipse(D2D1::Ellipse(point(10, 10), 7 * unit, 7 * unit), m_brush.Get(), 1.55f * unit);
            line(15, 15, 21, 21);
            line(6.5f, 10, 13.5f, 10);
            if (command == Command::ZoomIn)
            {
                line(10, 6.5f, 10, 13.5f);
            }
            break;

        case Command::ActualSize:
            line(3, 9, 6, 6);
            line(6, 6, 6, 18);
            line(3, 18, 9, 18);
            context.FillEllipse(D2D1::Ellipse(point(12, 10), unit, unit), m_brush.Get());
            context.FillEllipse(D2D1::Ellipse(point(12, 15), unit, unit), m_brush.Get());
            line(15, 9, 18, 6);
            line(18, 6, 18, 18);
            line(15, 18, 21, 18);
            break;

        case Command::FitImage:
            line(3, 9, 3, 4);
            line(3, 4, 8, 4);
            line(16, 4, 21, 4);
            line(21, 4, 21, 9);
            line(3, 15, 3, 20);
            line(3, 20, 8, 20);
            line(16, 20, 21, 20);
            line(21, 20, 21, 15);
            context.DrawRectangle(
                D2D1::RectF(x + 7 * unit, y + 8 * unit, x + 17 * unit, y + 16 * unit),
                m_brush.Get(),
                1.55f * unit);
            break;

        case Command::Crosshair:
            context.DrawEllipse(D2D1::Ellipse(point(12, 12), 8 * unit, 8 * unit), m_brush.Get(), 1.55f * unit);
            line(12, 1, 12, 7);
            line(12, 17, 12, 23);
            line(1, 12, 7, 12);
            line(17, 12, 23, 12);
            break;

        case Command::Custom:
        case Command::Separator:
            break;
        }
    }
}
