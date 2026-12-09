#include "ROIValidation.h"

#include <algorithm> // for std::max
#include <cmath>     // for std::isfinite, std::abs
#include <cstddef>   // for std::size_t
#include <variant>   // for std::get_if

namespace
{
    bool IsValidColorComponent(float value) noexcept
    {
        return std::isfinite(value) &&
            value >= 0.0f &&
            value <= 1.0f;
    }

    bool IsValidColor(const D2D1_COLOR_F& color) noexcept
    {
        return IsValidColorComponent(color.r) &&
            IsValidColorComponent(color.g) &&
            IsValidColorComponent(color.b) &&
            IsValidColorComponent(color.a);
    }

    bool IsValidRectangle(const Core::ShapeType::Rect2d& rectangle) noexcept
    {
        return std::isfinite(rectangle.left) &&
            std::isfinite(rectangle.top) &&
            std::isfinite(rectangle.right) &&
            std::isfinite(rectangle.bottom) &&
            rectangle.left < rectangle.right &&
            rectangle.top < rectangle.bottom;
    }

    bool IsValidPolygon(const Core::ShapeType::PolygonView2d& polygon) noexcept
    {
        const auto* points = polygon.Data();
        const std::size_t count = polygon.Size();

        if (points == nullptr || count < 3)
        {
            return false;
        }

        double coordinateScale = 1.0;

        for (std::size_t index = 0; index < count; ++index)
        {
            const auto& point = points[index];

            if (!std::isfinite(point.x) || !std::isfinite(point.y))
            {
                return false;
            }

            coordinateScale = (std::max)(coordinateScale, std::abs(point.x));
            coordinateScale = (std::max)(coordinateScale, std::abs(point.y));

            const auto& next = points[index + 1 < count ? index + 1 : 0];

            // 길이가 0인 변과 마지막에 중복한 시작점을 거절한다.
            if (point.x == next.x && point.y == next.y)
            {
                return false;
            }
        }

        // 벡터 A->B(direction)
        const double originX = points[0].x / coordinateScale;
        const double originY = points[0].y / coordinateScale;
        const double directionX = points[1].x / coordinateScale - originX;
        const double directionY = points[1].y / coordinateScale - originY;

        for (std::size_t index = 2; index < count; ++index)
        {
            // 벡터 A->C(x,y) 를 구하고 외적하여 직선에서 벗어난 점인지 확인
            const double x = points[index].x / coordinateScale - originX;
            const double y = points[index].y / coordinateScale - originY;
            const double cross = directionX * y - directionY * x;

            if (cross != 0.0)
            {
                // 면적이 있다!
                return true;
            }
        }

        // 모든 꼭짓점이 같은 직선 위에 있으면 면을 이루지 못한다.
        return false;
    }
}

namespace D3D11ImageView
{
    bool IsValidROIStyle(const ROIStyle& style) noexcept
    {
        return IsValidColor(style.m_strokeColor) &&
            IsValidColor(style.m_fillColor) &&
            std::isfinite(style.m_strokeWidth) &&
            style.m_strokeWidth > 0.0f;
    }

    bool IsValidROIShape(const ROIShapeView& shape) noexcept
    {
        if (const auto* rectangle =
            std::get_if<Core::ShapeType::Rect2d>(&shape))
        {
            return IsValidRectangle(*rectangle);
        }

        if (const auto* polygon =
            std::get_if<Core::ShapeType::PolygonView2d>(&shape))
        {
            return IsValidPolygon(*polygon);
        }

        return false;
    }

    bool IsValidROIInput(const ROIInput& input) noexcept
    {
        return input.m_id != InvalidROIId &&
            IsValidROIStyle(input.m_style) &&
            IsValidROIShape(input.m_shape);
    }
}
