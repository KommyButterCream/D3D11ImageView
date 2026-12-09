#include "ROIHitTest.h"

#include <cmath> // for std::isfinite, std::hypot, std::lerp
#include <algorithm> // for std::clamp
#include <limits>    // for std::numeric_limits
#include <cstddef> // for std::size_t

namespace D3D11ImageView::ROIHitTest
{
    bool HitRectangle(
        const Core::ShapeType::Rect2d& rectangle,
        const Core::ShapeType::Point2d& point,
        double tolerance) noexcept
    {
        if (!std::isfinite(point.x) ||
            !std::isfinite(point.y) ||
            !std::isfinite(tolerance) ||
            tolerance < 0.0)
        {
            return false;
        }

        if (!std::isfinite(rectangle.left) ||
            !std::isfinite(rectangle.top) ||
            !std::isfinite(rectangle.right) ||
            !std::isfinite(rectangle.bottom) ||
            rectangle.left >= rectangle.right ||
            rectangle.top >= rectangle.bottom)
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

        if (points == nullptr || count < 3 ||
            !std::isfinite(point.x) ||
            !std::isfinite(point.y) ||
            !std::isfinite(tolerance) ||
            tolerance < 0.0)
        {
            return false;
        }

        // 경계 검사 중 조기 반환하기 전에 모든 좌표를 확인한다.
        for (std::size_t index = 0; index < count; ++index)
        {
            if (!std::isfinite(points[index].x) ||
                !std::isfinite(points[index].y))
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
        const Core::ShapeType::Point2d& point,          // 검사 point
        const Core::ShapeType::Point2d& start,          // 선분 시작점
        const Core::ShapeType::Point2d& end) noexcept   // 선분 끝점
    {
        constexpr double invalidDistance = std::numeric_limits<double>::infinity();

        if (!std::isfinite(point.x) ||
            !std::isfinite(point.y) ||
            !std::isfinite(start.x) ||
            !std::isfinite(start.y) ||
            !std::isfinite(end.x) ||
            !std::isfinite(end.y))
        {
            return invalidDistance;
        }

        const double segmentX = end.x - start.x;
        const double segmentY = end.y - start.y;
        const double pointX = point.x - start.x;
        const double pointY = point.y - start.y;

        if (!std::isfinite(segmentX) ||
            !std::isfinite(segmentY) ||
            !std::isfinite(pointX) ||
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
}