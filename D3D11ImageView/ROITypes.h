#pragma once

#include <d2d1.h> // for D2D1_COLOR_F

#include <ShapeType/Rect2.h>
#include <ShapeType/Circle2.h>
#include <ShapeType/Ellipse2.h>
#include <ShapeType/PolygonView.h>
#include <ShapeType/Polygon.h>

#include <cstdint> // for std::uint64_t
#include <variant> // for std::variant, std::get_if, std::get

namespace D3D11ImageView
{
    using ROIId = std::uint64_t;

    inline constexpr ROIId InvalidROIId = 0;

    // 폴리곤의 꼭짓점은 빌려 사용, 입력 호출 중 수명을 유지
    using ROIShapeView = std::variant<
        Core::ShapeType::Rect2d,
        Core::ShapeType::PolygonView2d,
        Core::ShapeType::Circle2d,
        Core::ShapeType::Ellipse2d>;

    struct ROIStyle
    {
        // RGBA는 0~1 범위이며 알파를 미리 곱하지 않는다.
        D2D1_COLOR_F m_strokeColor{ 0.0f, 1.0f, 0.0f, 1.0f };
        D2D1_COLOR_F m_fillColor{ 0.0f, 1.0f, 0.0f, 0.15f };

        float m_strokeWidth = 2.0f;
        bool m_fillEnabled = false;
    };

    // 사용자가 DLL 에 입력 전달 용도, 내부에서는 ROIInfo 를 사용
    struct ROIInput
    {
        ROIId m_id = InvalidROIId;

        ROIShapeView m_shape = Core::ShapeType::Rect2d{};
        ROIStyle m_style{};

        bool m_visible = true;
        bool m_selectable = true;
    };

    // 조회 결과의 꼭짓점은 호출자가 소유한다.
    struct ROIInfo
    {
        ROIId m_id = InvalidROIId;
        std::variant<
            Core::ShapeType::Rect2d,
            Core::ShapeType::Polygon2d,
            Core::ShapeType::Circle2d,
            Core::ShapeType::Ellipse2d> m_shape{};
        ROIStyle m_style{};
        bool m_visible = true;
        bool m_selectable = true;

        static ROIInfo Copy(const ROIInput& input)
        {
            ROIInfo item{ input.m_id, {}, input.m_style, input.m_visible, input.m_selectable };

            if (const auto* rect = std::get_if<Core::ShapeType::Rect2d>(&input.m_shape))
            {
                item.m_shape = *rect;
            }
            else if (const auto* value = std::get_if<Core::ShapeType::Circle2d>(&input.m_shape))
            {
                item.m_shape = *value;
            }
            else if (const auto* ellipse = std::get_if<Core::ShapeType::Ellipse2d>(&input.m_shape))
            {
                item.m_shape = *ellipse;
            }
            else
            {
                item.m_shape = Core::ShapeType::Polygon2d(
                    std::get<Core::ShapeType::PolygonView2d>(input.m_shape));
            }

            return item;
        }

        // 반환된 뷰는 이 객체의 꼭짓점을 참조한다.
        operator ROIInput() const
        {
            ROIInput input{ m_id, {}, m_style, m_visible, m_selectable };

            if (const auto* rect = std::get_if<Core::ShapeType::Rect2d>(&m_shape))
            {
                input.m_shape = *rect;
            }
            else if (const auto* value = std::get_if<Core::ShapeType::Circle2d>(&m_shape))
            {
                input.m_shape = *value;
            }
            else if (const auto* ellipse = std::get_if<Core::ShapeType::Ellipse2d>(&m_shape))
            {
                input.m_shape = *ellipse;
            }
            else
            {
                input.m_shape = std::get<Core::ShapeType::Polygon2d>(m_shape).View();
            }

            return input;
        }
    };

    enum class ROIEditMode
    {
        Select,
        Edit,
        Rectangle,
        Circle,
        Ellipse
    };

    enum class ROIChange
    {
        Created,
        Updated,
        Deleted,
        Snapshot
    };

    // 렌더 스레드에서 호출한다. 꼭짓점은 호출 중에만 유효하며 UI를 기다리지 않는다.
    using ROIVisitor = void (*)(
        ROIChange change,
        const ROIInput& roi,
        void* userData) noexcept;
}
