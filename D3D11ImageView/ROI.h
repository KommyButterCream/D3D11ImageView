#pragma once

#include "ROITypes.h"

#include <ShapeType/Point2.h>
#include <ShapeType/Polygon.h>
#include <ShapeType/PolygonView.h>
#include <ShapeType/Rect2.h>

namespace D3D11ImageView
{
    // 실패하면 output은 기존 값을 유지한다.
    HRESULT CopyROIInput(const ROIInput& input, ROIInfo& output) noexcept;

    // 원도 두 반지름이 같은 타원으로 계산한다.
    Core::ShapeType::Ellipse2d AsEllipse(const ROIInfo& item);
    Core::ShapeType::Point2d LocalPoint(const Core::ShapeType::Ellipse2d& e, double x, double y);

    enum class EditAction
    {
        Hover,
        Leave,
        Down,
        Move,
        Up,
        Cancel,
        Delete
    };

    enum class ROIQuery
    {
        Single,
        Selected,
        All
    };
} // namespace D3D11ImageView

namespace D3D11ImageView::ROI::Validation
{
    bool IsValidROIStyle(const ROIStyle& style) noexcept;
    bool IsValidROIShape(const ROIShapeView& shape) noexcept;
    bool IsValidROIInput(const ROIInput& input) noexcept;
} // namespace D3D11ImageView::ROI::Validation

namespace D3D11ImageView::ROI::HitTest
{
    // 점과 허용 거리는 모두 원본 이미지 좌표 단위다.
    bool HitRectangle(
        const Core::ShapeType::Rect2d& rectangle,
        const Core::ShapeType::Point2d& point,
        double tolerance) noexcept;

    bool HitPolygon(
        const Core::ShapeType::PolygonView2d& polygon,
        const Core::ShapeType::Point2d& point,
        double tolerance) noexcept;

    // 좌표와 반환 거리는 원본 이미지 단위다.
    // 유효하지 않거나 계산 범위를 벗어난 입력은 무한대를 반환한다.
    double DistanceToSegment(
        const Core::ShapeType::Point2d& point,
        const Core::ShapeType::Point2d& start,
        const Core::ShapeType::Point2d& end) noexcept;
} // namespace D3D11ImageView::ROI::HitTest
