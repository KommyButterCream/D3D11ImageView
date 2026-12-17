#include "ROI.h"
#include <algorithm> // for std::max, std::clamp
#include <cmath>     // for std::isfinite, std::abs, std::hypot, std::lerp, std::cos, std::sin
#include <cstddef>   // for std::size_t
#include <limits>    // for std::numeric_limits
#include <new>       // for std::bad_alloc
#include <stdexcept> // for std::length_error
#include <variant>   // for std::get_if, std::get

namespace D3D11ImageView
{
    Core::ShapeType::Ellipse2d AsEllipse(const ROIInfo& item)
    {
        if (const auto* c = std::get_if<Core::ShapeType::Circle2d>(&item.m_shape))
        {
            return { c->x, c->y, c->radius, c->radius, 0.0 };
        }

        return std::get<Core::ShapeType::Ellipse2d>(item.m_shape);
    }

    Core::ShapeType::Point2d LocalPoint(const Core::ShapeType::Ellipse2d& e, double x, double y)
    {
        // 타원 중심을 원점으로 옮기고 회전을 되돌린다.
        const double c = std::cos(e.angleRad), s = std::sin(e.angleRad);

        return { (x-e.x)*c + (y-e.y)*s, (y-e.y)*c - (x-e.x)*s };
    }

    HRESULT CopyROIInput(const ROIInput& input, ROIInfo& output) noexcept
    {
        if (!ROI::Validation::IsValidROIInput(input))
        {
            return E_INVALIDARG;
        }

        try
        {
            output = ROIInfo::Copy(input);

            return S_OK;
        }
        catch (const std::bad_alloc&)
        {
            return E_OUTOFMEMORY;
        }
        catch (const std::length_error&)
        {
            return E_INVALIDARG;
        }
        catch (...)
        {
            return E_FAIL;
        }
    }
} // namespace D3D11ImageView

namespace
{
    bool IsValidColorComponent(float value) noexcept
    {
        return std::isfinite(value) && value >= 0.0f && value <= 1.0f;
    }

    bool IsValidColor(const D2D1_COLOR_F& color) noexcept
    {
        return IsValidColorComponent(color.r) && IsValidColorComponent(color.g) &&
               IsValidColorComponent(color.b) && IsValidColorComponent(color.a);
    }

    bool IsValidRectangle(const Core::ShapeType::Rect2d& rectangle) noexcept
    {
        return std::isfinite(rectangle.left) && std::isfinite(rectangle.top) &&
               std::isfinite(rectangle.right) && std::isfinite(rectangle.bottom) &&
               rectangle.left < rectangle.right && rectangle.top < rectangle.bottom;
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
} // namespace

namespace D3D11ImageView::ROI::Validation
{
    bool IsValidROIStyle(const ROIStyle& style) noexcept
    {
        return IsValidColor(style.m_strokeColor) && IsValidColor(style.m_fillColor) &&
               std::isfinite(style.m_strokeWidth) && style.m_strokeWidth > 0.0f;
    }

    bool IsValidROIShape(const ROIShapeView& shape) noexcept
    {
        if (const auto* rectangle = std::get_if<Core::ShapeType::Rect2d>(&shape))
        {
            return IsValidRectangle(*rectangle);
        }

        if (const auto* c = std::get_if<Core::ShapeType::Circle2d>(&shape))
        {
            return std::isfinite(c->x) && std::isfinite(c->y) && std::isfinite(c->radius) && c->radius > 0;
        }

        if (const auto* e = std::get_if<Core::ShapeType::Ellipse2d>(&shape))
        {
            return std::isfinite(e->x) && std::isfinite(e->y) && std::isfinite(e->angleRad) &&
                std::isfinite(e->radiusX) && std::isfinite(e->radiusY) && e->radiusX > 0 && e->radiusY > 0;
        }

        if (const auto* polygon = std::get_if<Core::ShapeType::PolygonView2d>(&shape))
        {
            return IsValidPolygon(*polygon);
        }

        return false;
    }

    bool IsValidROIInput(const ROIInput& input) noexcept
    {
        return input.m_id != InvalidROIId && IsValidROIStyle(input.m_style) && IsValidROIShape(input.m_shape);
    }
} // namespace D3D11ImageView::ROI::Validation

namespace D3D11ImageView::ROI::HitTest
{
    bool HitRectangle(
        const Core::ShapeType::Rect2d& rectangle,
        const Core::ShapeType::Point2d& point,
        double tolerance) noexcept
    {
        if (!std::isfinite(point.x) || !std::isfinite(point.y) ||
            !std::isfinite(tolerance) || tolerance < 0.0)
        {
            return false;
        }

        if (!std::isfinite(rectangle.left) || !std::isfinite(rectangle.top) ||
            !std::isfinite(rectangle.right) || !std::isfinite(rectangle.bottom) ||
            rectangle.left >= rectangle.right || rectangle.top >= rectangle.bottom)
        {
            return false;
        }

        double distanceX = 0.0;
        double distanceY = 0.0;

        // 거리를 계산 후 Tolerance 이내로 들어오는지(Hit 성공) 아닌지(Hit 실패) 계산
        if (point.x < rectangle.left)
        {
            distanceX = rectangle.left - point.x;
        }
        else if (point.x > rectangle.right)
        {
            distanceX = point.x - rectangle.right;
        }

        if (point.y < rectangle.top)
        {
            distanceY = rectangle.top - point.y;
        }
        else if (point.y > rectangle.bottom)
        {
            distanceY = point.y - rectangle.bottom;
        }

        // 내부와 경계에서는 거리가 0이며, 바깥에서는 가장 가까운 점까지의 거리다.
        // std::hypot : √(x² + y²)
        return std::hypot(distanceX, distanceY) <= tolerance;
    }

    bool HitPolygon(
        const Core::ShapeType::PolygonView2d& polygon,
        const Core::ShapeType::Point2d& point,
        double tolerance) noexcept
    {
        const auto* points = polygon.Data();
        const std::size_t count = polygon.Size();

        if (points == nullptr || count < 3 || !std::isfinite(point.x) || !std::isfinite(point.y) ||
            !std::isfinite(tolerance) || tolerance < 0.0)
        {
            return false;
        }

        // 경계 검사 중 조기 반환하기 전에 모든 좌표를 확인한다.
        for (std::size_t index = 0; index < count; ++index)
        {
            if (!std::isfinite(points[index].x) || !std::isfinite(points[index].y))
            {
                return false;
            }
        }

        bool inside = false;

        for (std::size_t index = 0; index < count; ++index)
        {
            const auto& start = points[index];
            const auto& end = points[index + 1 < count ? index + 1 : 0];

            if (DistanceToSegment(point, start, end) <= tolerance)
            {
                return true;
            }

            // 검사점 높이를 가로지르는 변만 교차 여부를 계산한다.
            if ((start.y > point.y) == (end.y > point.y))
            {
                continue;
            }

            const double height = end.y - start.y;
            const double offsetY = point.y - start.y;

            if (!std::isfinite(height) || !std::isfinite(offsetY))
            {
                return false;
            }

            const double ratio = offsetY / height;
            const double crossingX = std::lerp(start.x, end.x, ratio);

            if (!std::isfinite(crossingX))
            {
                return false;
            }

            // 오른쪽으로 뻗은 반직선이 변과 교차할 때마다 뒤집는다.
            if (point.x < crossingX)
            {
                inside = !inside;
            }
        }

        return inside;
    }

    double DistanceToSegment(
        const Core::ShapeType::Point2d& point,        // 검사 point
        const Core::ShapeType::Point2d& start,        // 선분 시작점
        const Core::ShapeType::Point2d& end) noexcept // 선분 끝점
    {
        constexpr double invalidDistance = std::numeric_limits<double>::infinity();

        if (!std::isfinite(point.x) || !std::isfinite(point.y) || !std::isfinite(start.x) ||
            !std::isfinite(start.y) || !std::isfinite(end.x) || !std::isfinite(end.y))
        {
            return invalidDistance;
        }

        const double segmentX = end.x - start.x;
        const double segmentY = end.y - start.y;
        const double pointX = point.x - start.x;
        const double pointY = point.y - start.y;

        if (!std::isfinite(segmentX) || !std::isfinite(segmentY) || !std::isfinite(pointX) ||
            !std::isfinite(pointY))
        {
            return invalidDistance;
        }

        // 선분 길이 계산
        // std::hypot : √(x² + y²)
        const double length = std::hypot(segmentX, segmentY);

        if (!std::isfinite(length))
        {
            return invalidDistance;
        }

        // 양 끝점이 같으면 하나의 점까지의 거리로 계산한다.
        if (length == 0.0)
        {
            return std::hypot(pointX, pointY);
        }

        // 길이 1의 방향 벡터 계산
        const double directionX = segmentX / length;
        const double directionY = segmentY / length;

        // 시작점에서 선분 방향으로 얼마나 나아갔는지 구한다. (내적)
        const double projection = pointX * directionX + pointY * directionY;

        if (!std::isfinite(projection))
        {
            return invalidDistance;
        }

        // 무한 직선이 아닌 선분 안에서 가장 가까운 위치를 찾는다.
        const double along = std::clamp(projection, 0.0, length);

        const double distanceX = pointX - directionX * along;
        const double distanceY = pointY - directionY * along;

        return std::hypot(distanceX, distanceY);
    }
} // namespace D3D11ImageView::ROI::HitTest