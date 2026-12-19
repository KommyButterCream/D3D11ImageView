#pragma once

// --- 프로젝트 헤더 --- //
#include "Export.h"
#include "FrameContext.h"

// --- Core 도형 --- //
#include <ShapeType/Line2.h>
#include <ShapeType/Rect2.h>
#include <ShapeType/Circle2.h>
#include <ShapeType/Ellipse2.h>
#include <ShapeType/PolyShapeView.h>
#include <ShapeType/RotatedRect2.h>
#include <ShapeType/QuadRect2.h>

// --- Windows · Direct3D --- //
#include <d2d1_1.h> // for ID2D1Brush

// --- 표준 라이브러리 --- //
#include <string_view> // for std::wstring_view

namespace D3D11ImageView
{
    enum class CoordinateSpace
    {
        Image,
        View
    };

    namespace ShapeDrawing
    {
        // DLL이 관리하는 BeginDraw/EndDraw 구간에서 호출한다. 입력과 브러시는 보관하지 않는다.
        // 도형 좌표는 선택한 좌표계, 선 두께는 화면 기준이다.
        // 경로 생성 실패는 HRESULT로, 실제 그리기 실패는 DLL의 EndDraw로 전달된다.
        D3D11IMAGEVIEW_API void DrawEllipse(
            const FrameContext& frameContext,
            const Core::ShapeType::Ellipse2d& shape,
            CoordinateSpace coordinateSpace,
            ID2D1Brush& brush,
            float strokeWidth);

        D3D11IMAGEVIEW_API HRESULT DrawPolyline(
            const FrameContext& frameContext,
            const Core::ShapeType::PolylineView2d& shape,
            CoordinateSpace coordinateSpace,
            ID2D1Brush& brush,
            float strokeWidth);

        D3D11IMAGEVIEW_API HRESULT DrawPolygon(
            const FrameContext& frameContext,
            const Core::ShapeType::PolygonView2d& shape,
            CoordinateSpace coordinateSpace,
            ID2D1Brush& brush,
            float strokeWidth);

        D3D11IMAGEVIEW_API HRESULT DrawRotatedRectangle(
            const FrameContext& frameContext,
            const Core::ShapeType::RotatedRect2d& shape,
            CoordinateSpace coordinateSpace,
            ID2D1Brush& brush,
            float strokeWidth);

        D3D11IMAGEVIEW_API HRESULT DrawQuadRectangle(
            const FrameContext& frameContext,
            const Core::ShapeType::QuadRect2d& shape,
            CoordinateSpace coordinateSpace,
            ID2D1Brush& brush,
            float strokeWidth);
        D3D11IMAGEVIEW_API void FillRectangle(
            const FrameContext& frameContext,
            const Core::ShapeType::Rect2d& shape,
            CoordinateSpace coordinateSpace,
            ID2D1Brush& brush);

        D3D11IMAGEVIEW_API void FillCircle(
            const FrameContext& frameContext,
            const Core::ShapeType::Circle2d& shape,
            CoordinateSpace coordinateSpace,
            ID2D1Brush& brush);

        D3D11IMAGEVIEW_API void FillEllipse(
            const FrameContext& frameContext,
            const Core::ShapeType::Ellipse2d& shape,
            CoordinateSpace coordinateSpace,
            ID2D1Brush& brush);

        D3D11IMAGEVIEW_API HRESULT FillPolygon(
            const FrameContext& frameContext,
            const Core::ShapeType::PolygonView2d& shape,
            CoordinateSpace coordinateSpace,
            ID2D1Brush& brush);

        D3D11IMAGEVIEW_API HRESULT FillRotatedRectangle(
            const FrameContext& frameContext,
            const Core::ShapeType::RotatedRect2d& shape,
            CoordinateSpace coordinateSpace,
            ID2D1Brush& brush);

        D3D11IMAGEVIEW_API HRESULT FillQuadRectangle(
            const FrameContext& frameContext,
            const Core::ShapeType::QuadRect2d& shape,
            CoordinateSpace coordinateSpace,
            ID2D1Brush& brush);
        // 문자열과 서식은 호출 중에만 빌려 사용하며 글자 크기는 화면 기준이다.
        D3D11IMAGEVIEW_API HRESULT DrawTextInView(
            const FrameContext& frameContext,
            std::wstring_view text,
            const Core::ShapeType::Rect2d& bounds,
            IDWriteTextFormat& format,
            ID2D1Brush& brush);

        D3D11IMAGEVIEW_API void DrawLine(
            const FrameContext& frameContext,
            const Core::ShapeType::Line2d& line,
            CoordinateSpace coordinateSpace,
            ID2D1Brush& brush,
            float strokeWidth);

        D3D11IMAGEVIEW_API void DrawRectangle(
            const FrameContext& frameContext,
            const Core::ShapeType::Rect2d& rectangle,
            CoordinateSpace coordinateSpace,
            ID2D1Brush& brush,
            float strokeWidth);

        D3D11IMAGEVIEW_API void DrawCircle(
            const FrameContext& frameContext,
            const Core::ShapeType::Circle2d& circle,
            CoordinateSpace coordinateSpace,
            ID2D1Brush& brush,
            float strokeWidth);
    }
}
