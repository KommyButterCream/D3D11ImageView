#include "ShapeDrawing.h"
#include <d2d1helper.h> // for D2D1::Matrix3x2F
#include <wrl/client.h> // for Microsoft::WRL::ComPtr
#include <array>       // for std::array
#include <cmath>       // for std::isfinite, std::remainder
#include <cstddef>     // for std::size_t
#include <limits>      // for std::numeric_limits
#include <numbers>     // for std::numbers::pi

namespace D3D11ImageView
{
    namespace
    {
        bool CanDraw(const FrameContext& frameContext, CoordinateSpace coordinateSpace) noexcept
        {
            if (coordinateSpace == CoordinateSpace::View)
            {
                return true;
            }

            return frameContext.m_camera.GetImageWidth() > 0.0 &&
                frameContext.m_camera.GetImageHeight() > 0.0;
        }

        D2D1_POINT_2F ToViewPoint(const Camera& camera, CoordinateSpace coordinateSpace, double x, double y) noexcept
        {
            Point2D viewPoint{ x, y };

            if (coordinateSpace == CoordinateSpace::Image)
            {
                viewPoint = camera.ImageToView(viewPoint);
            }

            return
            {
                static_cast<float>(viewPoint.m_x),
                static_cast<float>(viewPoint.m_y)
            };
        }
  
        bool IsPointFinite(D2D1_POINT_2F point) noexcept
        {
            return std::isfinite(point.x) && std::isfinite(point.y);
        }

        HRESULT PaintPath(
            const FrameContext& frameContext,
            const Core::ShapeType::Point2d* points, std::size_t count,
            CoordinateSpace space, ID2D1Brush& brush,
            float width, bool closed, bool fill)
        {
            if (!CanDraw(frameContext, space))
            {
                return S_FALSE;

            }

            if (!points || count < (closed ? 3u : 2u) ||
                (!fill && (!std::isfinite(width) || width <= 0.0f)))
            {
                return E_INVALIDARG;
            }

            // 모든 점을 먼저 검사해 잘못된 입력이 D2D 그리기 상태를 오염시키지 않게 한다.
            for (std::size_t i = 0; i < count; ++i)
            {
                if (!IsPointFinite(ToViewPoint(frameContext.m_camera, space, points[i].x, points[i].y)))
                {
                    return E_INVALIDARG;
                }
            }

            Microsoft::WRL::ComPtr<ID2D1Factory> factory;
            frameContext.m_d2dContext.GetFactory(factory.GetAddressOf());

            Microsoft::WRL::ComPtr<ID2D1PathGeometry> geometry;
            HRESULT result = factory->CreatePathGeometry(geometry.GetAddressOf());

            if (FAILED(result))
            {
                return result;
            }

            Microsoft::WRL::ComPtr<ID2D1GeometrySink> sink;
            result = geometry->Open(sink.GetAddressOf());

            if (FAILED(result))
            {
                return result;
            }

            sink->SetFillMode(D2D1_FILL_MODE_ALTERNATE);
            sink->BeginFigure(ToViewPoint(frameContext.m_camera, space, points[0].x, points[0].y),
                fill ? D2D1_FIGURE_BEGIN_FILLED : D2D1_FIGURE_BEGIN_HOLLOW);

            for (std::size_t i = 1; i < count; ++i)
            {
                sink->AddLine(ToViewPoint(frameContext.m_camera, space, points[i].x, points[i].y));
            }

            sink->EndFigure(closed ? D2D1_FIGURE_END_CLOSED : D2D1_FIGURE_END_OPEN);
            result = sink->Close();

            if (FAILED(result))
            {
                return result;
            }

            if (fill)
            {
                frameContext.m_d2dContext.FillGeometry(geometry.Get(), &brush);
            }
            else
            {
                frameContext.m_d2dContext.DrawGeometry(geometry.Get(), &brush, width);
            }

            return S_OK;
        }

        void PaintEllipse(
            const FrameContext& frameContext,
            const Core::ShapeType::Ellipse2d& shape,
            CoordinateSpace space,
            ID2D1Brush& brush, float width, bool fill)
        {
            if (!CanDraw(frameContext, space) ||
                !std::isfinite(shape.angleRad) ||
                shape.radiusX <= 0.0 || shape.radiusY <= 0.0 ||
                (!fill && (!std::isfinite(width) || width <= 0.0f)))
            {
                return;
            }

            const double scale = space == CoordinateSpace::Image ? frameContext.m_camera.GetZoom() : 1.0;

            const D2D1_ELLIPSE ellipse{
                ToViewPoint(frameContext.m_camera, space, shape.x, shape.y),
                static_cast<float>(shape.radiusX * scale),
                static_cast<float>(shape.radiusY * scale)};

            if (!IsPointFinite(ellipse.point) ||
                !std::isfinite(ellipse.radiusX) || !std::isfinite(ellipse.radiusY))
            {
                return;
            }

            const float degrees = static_cast<float>( 
                std::remainder(shape.angleRad, 2.0 * std::numbers::pi) * 180.0 / std::numbers::pi);
           
            auto& context = frameContext.m_d2dContext;

            D2D1::Matrix3x2F previous;
            context.GetTransform(&previous);
            
            context.SetTransform(D2D1::Matrix3x2F::Rotation(degrees, ellipse.point) * previous);

            if (fill)
            {
                context.FillEllipse(&ellipse, &brush);
            }
            else
            {
                context.DrawEllipse(&ellipse, &brush, width);
            }
                
            context.SetTransform(previous);
        }
    }

    namespace ShapeDrawing
    {
        void DrawLine(
            const FrameContext& frameContext,
            const Core::ShapeType::Line2d& line,
            CoordinateSpace coordinateSpace,
            ID2D1Brush& brush,
            float strokeWidth)
        {
            if (!CanDraw(frameContext, coordinateSpace))
            {
                return;
            }

            const D2D1_POINT_2F start = ToViewPoint(
                frameContext.m_camera,
                coordinateSpace,
                line.sx,
                line.sy);

            const D2D1_POINT_2F end = ToViewPoint(
                frameContext.m_camera,
                coordinateSpace,
                line.ex,
                line.ey);

            frameContext.m_d2dContext.DrawLine(start, end, &brush, strokeWidth);
        }

        void DrawRectangle(
            const FrameContext& frameContext,
            const Core::ShapeType::Rect2d& rectangle,
            CoordinateSpace coordinateSpace,
            ID2D1Brush& brush,
            float strokeWidth)
        {
            if (!CanDraw(frameContext, coordinateSpace))
            {
                return;
            }

            const D2D1_POINT_2F topLeft = ToViewPoint(
                frameContext.m_camera,
                coordinateSpace,
                rectangle.left,
                rectangle.top);

            const D2D1_POINT_2F bottomRight = ToViewPoint(
                frameContext.m_camera,
                coordinateSpace,
                rectangle.right,
                rectangle.bottom);

            const D2D1_RECT_F viewRectangle
            {
                topLeft.x,
                topLeft.y,
                bottomRight.x,
                bottomRight.y
            };

            frameContext.m_d2dContext.DrawRectangle(&viewRectangle, &brush, strokeWidth);
        }

        void DrawCircle(
            const FrameContext& frameContext,
            const Core::ShapeType::Circle2d& circle,
            CoordinateSpace coordinateSpace,
            ID2D1Brush& brush,
            float strokeWidth)
        {
            if (!CanDraw(frameContext, coordinateSpace) || circle.radius <= 0.0)
            {
                return;
            }

            const auto& camera = frameContext.m_camera;

            const D2D1_POINT_2F center = ToViewPoint(
                camera,
                coordinateSpace,
                circle.x,
                circle.y);

            // 중심은 좌표 변환을 하고, 반지름은 확대 배율만 적용한다.
            const double scale = coordinateSpace == CoordinateSpace::Image ? camera.GetZoom() : 1.0;
            const float radius = static_cast<float>(circle.radius * scale);

            const D2D1_ELLIPSE viewCircle
            {
                center,
                radius,
                radius
            };

            // 도형 크기만 확대하므로 테두리 두께는 화면에서 일정하다.
            frameContext.m_d2dContext.DrawEllipse(&viewCircle, &brush, strokeWidth);
        }

        void DrawEllipse(
            const FrameContext& frameContext,
            const Core::ShapeType::Ellipse2d& shape, 
            CoordinateSpace coordinateSpace,
            ID2D1Brush& brush, float strokeWidth)
        {
            PaintEllipse(frameContext, shape, coordinateSpace, brush, strokeWidth, false);
        }

        HRESULT DrawPolyline(
            const FrameContext& frameContext,
            const Core::ShapeType::PolylineView2d& shape,
            CoordinateSpace coordinateSpace,
            ID2D1Brush& brush, float strokeWidth)
        {
            return PaintPath(frameContext, shape.Data(), shape.Size(), coordinateSpace, brush, strokeWidth, false, false);
        }

        HRESULT DrawPolygon(
            const FrameContext& frameContext,
            const Core::ShapeType::PolygonView2d& shape,
            CoordinateSpace coordinateSpace,
            ID2D1Brush& brush, float strokeWidth)
        {
            return PaintPath(frameContext, shape.Data(), shape.Size(), coordinateSpace, brush, strokeWidth, true, false);
        }

        HRESULT FillPolygon(
            const FrameContext& frameContext,
            const Core::ShapeType::PolygonView2d& shape, 
            CoordinateSpace coordinateSpace,
            ID2D1Brush& brush)
        {
            return PaintPath(frameContext, shape.Data(), shape.Size(), coordinateSpace, brush, 0.0f, true, true);
        }

        HRESULT DrawRotatedRectangle(
            const FrameContext& frameContext,
            const Core::ShapeType::RotatedRect2d& shape,
            CoordinateSpace coordinateSpace,
            ID2D1Brush& brush, float strokeWidth)
        {
            if (!shape.IsValid() || !std::isfinite(shape.angleRad))
            {
                return E_INVALIDARG;
            }

            const auto vertices = shape.GetVertices();
            return DrawPolygon(frameContext, {vertices.data(), vertices.size()}, coordinateSpace, brush, strokeWidth);
        }

        HRESULT FillRotatedRectangle(
            const FrameContext& frameContext,
            const Core::ShapeType::RotatedRect2d& shape,
            CoordinateSpace coordinateSpace,
            ID2D1Brush& brush)
        {
            if (!shape.IsValid() || !std::isfinite(shape.angleRad))
            {
                return E_INVALIDARG;
            }

            const auto vertices = shape.GetVertices();
            return FillPolygon(frameContext, {vertices.data(), vertices.size()}, coordinateSpace, brush);
        }

        HRESULT DrawQuadRectangle(
            const FrameContext& frameContext,
            const Core::ShapeType::QuadRect2d& shape,
            CoordinateSpace coordinateSpace,
            ID2D1Brush& brush, float strokeWidth)
        {
            const std::array vertices{ shape.TopLeft, shape.TopRight, shape.BottomRight, shape.BottomLeft };
            return DrawPolygon(frameContext, {vertices.data(), vertices.size()}, coordinateSpace, brush, strokeWidth);
        }

        HRESULT FillQuadRectangle(
            const FrameContext& frameContext,
            const Core::ShapeType::QuadRect2d& shape,
            CoordinateSpace coordinateSpace,
            ID2D1Brush& brush)
        {
            const std::array vertices{ shape.TopLeft, shape.TopRight, shape.BottomRight, shape.BottomLeft };
            return FillPolygon(frameContext, {vertices.data(), vertices.size()}, coordinateSpace, brush);
        }

        void FillEllipse(
            const FrameContext& frameContext,
            const Core::ShapeType::Ellipse2d& shape, 
            CoordinateSpace coordinateSpace,
            ID2D1Brush& brush)
        {
            PaintEllipse(frameContext, shape, coordinateSpace, brush, 0.0f, true);
        }

        void FillCircle(
            const FrameContext& frameContext,
            const Core::ShapeType::Circle2d& shape, 
            CoordinateSpace coordinateSpace,
            ID2D1Brush& brush)
        {
            PaintEllipse(frameContext, {shape.x, shape.y, shape.radius, shape.radius, 0.0}, coordinateSpace, brush, 0.0f, true);
        }

        void FillRectangle(
            const FrameContext& frameContext,
            const Core::ShapeType::Rect2d& shape,
            CoordinateSpace coordinateSpace,
            ID2D1Brush& brush)
        {
            if (!CanDraw(frameContext, coordinateSpace))
            {
                return;
            }

            const auto start = ToViewPoint(frameContext.m_camera, coordinateSpace, shape.left, shape.top);
            const auto end = ToViewPoint(frameContext.m_camera, coordinateSpace, shape.right, shape.bottom);

            if (!IsPointFinite(start) || !IsPointFinite(end) || end.x <= start.x || end.y <= start.y)
            {
                return;
            }

            const D2D1_RECT_F bounds{start.x, start.y, end.x, end.y};
            frameContext.m_d2dContext.FillRectangle(&bounds, &brush);
        }

        HRESULT DrawTextInView(
            const FrameContext& frameContext, 
            std::wstring_view text,
            const Core::ShapeType::Rect2d& bounds,
            IDWriteTextFormat& format,
            ID2D1Brush& brush)
        {
            if (text.empty())
            {
                return S_FALSE;
            }

            if (text.size() > (std::numeric_limits<UINT32>::max)())
            {
                return E_INVALIDARG;
            }

            const D2D1_RECT_F area
            {   
                static_cast<float>(bounds.left), static_cast<float>(bounds.top),
                static_cast<float>(bounds.right), static_cast<float>(bounds.bottom)
            };

            if (!IsPointFinite({ area.left, area.top }) ||
                !IsPointFinite({ area.right, area.bottom }) ||
                area.right <= area.left || area.bottom <= area.top)
            {
                return E_INVALIDARG;
            }

            frameContext.m_d2dContext.DrawText(text.data(), static_cast<UINT32>(text.size()), &format, &area, &brush, D2D1_DRAW_TEXT_OPTIONS_CLIP);
            
            return S_OK;
        }
    }
}
