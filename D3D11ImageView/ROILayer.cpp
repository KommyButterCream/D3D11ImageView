#include "ROILayer.h"

#include "ShapeDrawing.h"

#include <algorithm> // for std::max
#include <cmath>     // for std::isfinite, std::cos, std::sin, std::hypot
#include <cstddef>   // for std::size_t
#include <new>       // for std::bad_alloc
#include <stdexcept> // for std::length_error
#include <utility>   // for std::move
#include <variant>   // for std::get_if, std::get, std::holds_alternative

namespace D3D11ImageView
{
    ROILayer::~ROILayer() noexcept
    {
        Shutdown();
    }

    HRESULT ROILayer::Initialize(ID3D11Device& device)
    {
        // 현재는 GPU 자원을 만들지 않는다.
        static_cast<void>(device);

        m_initialized = true;

        return S_OK;
    }

    HRESULT ROILayer::Render(const FrameContext& frameContext)
    {
        if (!m_initialized)
        {
            return E_UNEXPECTED;
        }

        if (!IsVisible() || (m_items.empty() && m_edit.m_drag == Drag::None))
        {
            return S_OK;
        }

        auto& context = frameContext.m_d2dContext;

        if (!m_brush)
        {
            const D2D1_COLOR_F color{1.0f, 1.0f, 1.0f, 1.0f};

            const HRESULT result = context.CreateSolidColorBrush(
                &color,
                nullptr,
                m_brush.GetAddressOf());

            if (FAILED(result))
            {
                return result;
            }
        }

        const ROIId hover = m_hoverPoint && m_edit.m_drag == Drag::None
            ? HitTest(frameContext.m_camera, *m_hoverPoint, frameContext.m_dpiScale)
            : InvalidROIId;

        constexpr D2D1_COLOR_F selectedStrokeColor{1.0f, 0.85f, 0.0f, 1.0f};
        constexpr float selectedMinStrokeWidthDip = 3.0f;

        // 순서대로 ROIInfo 를 렌더링 한다.
        for (std::size_t i = 0; i < m_items.size(); ++i)
        {
            const auto& item =
                i == m_edit.m_index &&
                (m_edit.m_drag == Drag::Move || m_edit.m_drag == Drag::Resize || m_edit.m_drag == Drag::Vertex)
                    ? m_edit.m_preview
                    : m_items[i];

            if (!item.m_visible)
            {
                continue;
            }

            const auto& style = item.m_style;
            const bool selected = item.m_id == m_selectedId;

            // 저장된 스타일은 유지하고 이번 출력에 사용할 값만 선택한다.
            const bool highlighted = !selected && item.m_id == hover;
            const auto stroke = selected
                ? selectedStrokeColor
                : highlighted ? D2D1_COLOR_F{0.1f, 0.9f, 1.0f, 1.0f} : style.m_strokeColor;

            const float width = selected
                ? (std::max)(style.m_strokeWidth, selectedMinStrokeWidthDip)
                : style.m_strokeWidth + (highlighted ? 1.5f : 0.0f);

            const HRESULT result = DrawShape(
                frameContext,
                item,
                stroke,
                width * frameContext.m_dpiScale);

            if (FAILED(result))
            {
                return result;
            }
        }

        if (m_edit.m_drag == Drag::Create)
        {
            return DrawShape(
                frameContext,
                m_edit.m_preview,
                selectedStrokeColor,
                2 * frameContext.m_dpiScale);
        }

        return S_OK;
    }

    HRESULT ROILayer::DrawShape(
        const FrameContext& frame,
        const ROIInfo& item,
        D2D1_COLOR_F color,
        float width)
    {
        if (std::holds_alternative<Core::ShapeType::Rect2d>(item.m_shape))
        {
            return DrawRectangle(
                frame,
                item,
                color,
                width);
        }

        if (std::holds_alternative<Core::ShapeType::Polygon2d>(item.m_shape))
        {
            return DrawPolygon(
                frame,
                item,
                color,
                width);
        }

        const auto e = AsEllipse(item);

        if (item.m_style.m_fillEnabled)
        {
            m_brush->SetColor(item.m_style.m_fillColor);
            ShapeDrawing::FillEllipse(
                frame,
                e,
                CoordinateSpace::Image,
                *m_brush.Get());
        }

        m_brush->SetColor(color);
        ShapeDrawing::DrawEllipse(
            frame,
            e,
            CoordinateSpace::Image,
            *m_brush.Get(),
            width);

        if (item.m_id == m_selectedId)
        {
            const double c = std::cos(e.angleRad), s = std::sin(e.angleRad);

            for (double sign : {-1.0, 1.0})
            {
                DrawSelectionHandle(frame, {e.x + sign*c*e.radiusX, e.y + sign*s*e.radiusX});
                DrawSelectionHandle(frame, {e.x - sign*s*e.radiusY, e.y + sign*c*e.radiusY});
            }
        }

        return S_OK;
    }

    HRESULT ROILayer::DrawRectangle(
        const FrameContext& frameContext,
        const ROIInfo& item,
        D2D1_COLOR_F strokeColor,
        float strokeWidth)
    {
        const auto& style = item.m_style;
        const bool selected = item.m_id == m_selectedId;
        const auto& rectangle = std::get<Core::ShapeType::Rect2d>(item.m_shape);
        // 사각형 렌더링
        if (style.m_fillEnabled)
        {
            m_brush->SetColor(style.m_fillColor);

            ShapeDrawing::FillRectangle(
                frameContext,
                rectangle,
                CoordinateSpace::Image,
                *m_brush.Get());
        }

        // 채우기 위에 윤곽선을 그린다.
        m_brush->SetColor(strokeColor);

        ShapeDrawing::DrawRectangle(
            frameContext,
            rectangle,
            CoordinateSpace::Image,
            *m_brush.Get(),
            strokeWidth);

        if (selected)
        {
            DrawSelectionHandle(frameContext, {rectangle.left, rectangle.top});
            DrawSelectionHandle(frameContext, {rectangle.right, rectangle.top});
            DrawSelectionHandle(frameContext, {rectangle.right, rectangle.bottom});
            DrawSelectionHandle(frameContext, {rectangle.left, rectangle.bottom});
        }

        return S_OK;
    }

    HRESULT ROILayer::DrawPolygon(
        const FrameContext& frameContext,
        const ROIInfo& item,
        D2D1_COLOR_F strokeColor,
        float strokeWidth)
    {
        const auto& style = item.m_style;
        const bool selected = item.m_id == m_selectedId;
        const auto& polygon = std::get<Core::ShapeType::Polygon2d>(item.m_shape);

        // 폴리곤 렌더링
        // 소유 중인 꼭짓점을 복사하지 않고 그리기 함수에 빌려준다.
        const auto polygonView = polygon.View();

        if (style.m_fillEnabled)
        {
            m_brush->SetColor(style.m_fillColor);

            const HRESULT result = ShapeDrawing::FillPolygon(
                frameContext,
                polygonView,
                CoordinateSpace::Image,
                *m_brush.Get());

            if (FAILED(result))
            {
                return result;
            }
        }

        m_brush->SetColor(strokeColor);

        const HRESULT result = ShapeDrawing::DrawPolygon(
            frameContext,
            polygonView,
            CoordinateSpace::Image,
            *m_brush.Get(),
            strokeWidth);

        if (FAILED(result))
        {
            return result;
        }

        if (selected)
        {
            const auto* points = polygonView.Data();

            for (std::size_t index = 0; index < polygonView.Size(); ++index)
            {
                DrawSelectionHandle(
                    frameContext,
                    {points[index].x, points[index].y},
                    m_edit.m_vertex == index);
            }
        }

        return S_OK;
    }

    void ROILayer::Shutdown() noexcept
    {
        ClearROIs();
        m_changeCallback = nullptr;
        m_changeUserData = nullptr;
        m_mode = ROIEditMode::Select;
        m_brush.Reset();
        m_initialized = false;
    }

    HRESULT ROILayer::AddROI(ROIInfo&& data) noexcept
    {
        if (!m_initialized)
        {
            return E_UNEXPECTED;
        }

        if (data.m_id == InvalidROIId)
        {
            return E_INVALIDARG;
        }

        for (const auto& item : m_items)
        {
            if (item.m_id == data.m_id)
            {
                return HRESULT_FROM_WIN32(ERROR_ALREADY_EXISTS);
            }
        }

        try
        {
            m_items.push_back(std::move(data));

            CancelEdit();

            if (m_items.back().m_id >= m_nextId && m_nextId != 0)
            {
                m_nextId = m_items.back().m_id + 1;
            }

            return S_OK;
        }
        catch (const std::bad_alloc&)
        {
            return E_OUTOFMEMORY;
        }
        catch (const std::length_error&)
        {
            return E_OUTOFMEMORY;
        }
        catch (...)
        {
            return E_FAIL;
        }
    }

    HRESULT ROILayer::UpdateROI(ROIInfo&& data) noexcept
    {
        if (!m_initialized)
        {
            return E_UNEXPECTED;
        }

        if (data.m_id == InvalidROIId)
        {
            return E_INVALIDARG;
        }

        for (auto& item : m_items)
        {
            if (item.m_id != data.m_id)
            {
                continue;
            }

            // 일치하는 것을 찾으면 소유권 이전
            CancelEdit();

            item = std::move(data);

            // 숨겨졌거나 선택할 수 없게 변경된 항목은 선택을 해제
            if (m_selectedId == item.m_id && (!item.m_visible || !item.m_selectable))
            {
                m_selectedId = InvalidROIId;
            }

            return S_OK;
        }

        return HRESULT_FROM_WIN32(ERROR_NOT_FOUND);
    }

    HRESULT ROILayer::RemoveROI(ROIId id) noexcept
    {
        if (!m_initialized)
        {
            return E_UNEXPECTED;
        }

        if (id == InvalidROIId)
        {
            return E_INVALIDARG;
        }

        for (auto iterator = m_items.begin(); iterator != m_items.end(); ++iterator)
        {
            if (iterator->m_id != id)
            {
                continue;
            }

            // 일치하는 것을 찾으면 아이템 삭제, 그리기 순서는 유지
            CancelEdit();

            m_items.erase(iterator);

            if (m_selectedId == id)
            {
                m_selectedId = InvalidROIId;
            }

            return S_OK;
        }

        return HRESULT_FROM_WIN32(ERROR_NOT_FOUND);
    }

    void ROILayer::ClearROIs() noexcept
    {
        CancelEdit();

        m_items.clear();
        m_selectedId = InvalidROIId;
    }

    ROIId ROILayer::HitTest(
        const Camera& camera,
        Point2D viewPoint,
        double dpiScale,
        double toleranceDip) const noexcept
    {
        if (!m_initialized || !IsVisible() || m_items.empty())
        {
            return InvalidROIId;
        }

        const double zoom = camera.GetZoom();

        if (!std::isfinite(viewPoint.m_x) || !std::isfinite(viewPoint.m_y) || !std::isfinite(dpiScale) ||
            !std::isfinite(toleranceDip) || !std::isfinite(zoom) || dpiScale <= 0.0 || toleranceDip < 0.0 ||
            zoom <= 0.0)
        {
            return InvalidROIId;
        }

        // 마우스 위치를 원본 이미지 좌표로 변환
        const Point2D imagePoint = camera.ViewToImage(viewPoint);

        // 허용 거리도 같은 단위로 변환(DPI)
        const double imageTolerance = toleranceDip * dpiScale / zoom;

        if (!std::isfinite(imagePoint.m_x) || !std::isfinite(imagePoint.m_y) ||
            !std::isfinite(imageTolerance))
        {
            return InvalidROIId;
        }

        // 원본 이미지 좌표로 변환한 마우스 좌표로 HitTest 수행
        const Core::ShapeType::Point2d point{imagePoint.m_x, imagePoint.m_y};

        // 나중에 그린 ROI부터 검사해 가장 위의 항목을 우선한다.
        for (auto iterator = m_items.rbegin(); iterator != m_items.rend(); ++iterator)
        {
            const auto& item = *iterator;

            if (!item.m_visible || !item.m_selectable)
            {
                continue;
            }

            bool hit = false;

            if (const auto* rectangle = std::get_if<Core::ShapeType::Rect2d>(&item.m_shape))
            {
                hit = ROI::HitTest::HitRectangle(*rectangle, point, imageTolerance);
            }
            else if (const auto* polygon = std::get_if<Core::ShapeType::Polygon2d>(&item.m_shape))
            {
                hit = ROI::HitTest::HitPolygon(polygon->View(), point, imageTolerance);
            }
            else
            {
                const auto e = AsEllipse(item);
                const auto p = LocalPoint(e, point.x, point.y);
                hit = std::hypot(p.x / (e.radiusX + imageTolerance), p.y / (e.radiusY + imageTolerance)) <= 1;
            }

            if (hit)
            {
                return item.m_id;
            }
        }

        return InvalidROIId;
    }

    HRESULT ROILayer::SetSelectedROI(ROIId id) noexcept
    {
        if (!m_initialized)
        {
            return E_UNEXPECTED;
        }

        if (id == InvalidROIId)
        {
            CancelEdit();

            const bool changed = m_selectedId != InvalidROIId;
            m_selectedId = InvalidROIId;

            return changed ? S_OK : S_FALSE;
        }

        for (const auto& item : m_items)
        {
            if (item.m_id != id)
            {
                continue;
            }

            if (!item.m_visible || !item.m_selectable)
            {
                return E_INVALIDARG;
            }

            if (m_selectedId == id)
            {
                return S_FALSE;
            }

            CancelEdit();
            m_selectedId = id;

            return S_OK;
        }

        return HRESULT_FROM_WIN32(ERROR_NOT_FOUND);
    }

    ROIId ROILayer::GetSelectedROI() const noexcept
    {
        return m_selectedId;
    }

    void ROILayer::DrawSelectionHandle(
        const FrameContext& frameContext,
        Point2D imagePoint,
        bool active)
    {
        const auto& camera = frameContext.m_camera;

        // 이미지가 없을 때 이미지 좌표 기반 표시도 생략한다.
        if (camera.GetImageWidth() <= 0.0 || camera.GetImageHeight() <= 0.0)
        {
            return;
        }

        const Point2D center = camera.ImageToView(imagePoint);

        if (!std::isfinite(center.m_x) || !std::isfinite(center.m_y))
        {
            return;
        }

        constexpr double handleSizeDip = 7.0;
        const double halfSize = handleSizeDip * frameContext.m_dpiScale * 0.5;

        const Core::ShapeType::Rect2d bounds
        {
            center.m_x - halfSize,
            center.m_y - halfSize,
            center.m_x + halfSize,
            center.m_y + halfSize
        };

        constexpr D2D1_COLOR_F fillColor{1.0f, 1.0f, 1.0f, 1.0f};

        constexpr D2D1_COLOR_F borderColor{0.1f, 0.1f, 0.1f, 1.0f};

        m_brush->SetColor(active ? D2D1_COLOR_F{1.0f, 0.45f, 0.0f, 1.0f} : fillColor);

        ShapeDrawing::FillRectangle(
            frameContext,
            bounds,
            CoordinateSpace::View,
            *m_brush.Get());

        m_brush->SetColor(borderColor);

        ShapeDrawing::DrawRectangle(
            frameContext,
            bounds,
            CoordinateSpace::View,
            *m_brush.Get(),
            frameContext.m_dpiScale);
    }

    HRESULT ROILayer::QueryROI(
        ROIQuery query,
        ROIId id,
        ROIVisitor visitor,
        void* user) const noexcept
    {
        if (!visitor)
        {
            return E_INVALIDARG;
        }

        if (query == ROIQuery::Selected)
        {
            id = m_selectedId;

            if (!id)
            {
                return S_FALSE;
            }
        }

        for (const auto& item : m_items)
        {
            if (query == ROIQuery::All || item.m_id == id)
            {
                visitor(ROIChange::Snapshot, item, user);

                if (query != ROIQuery::All)
                {
                    return S_OK;
                }
            }
        }

        return query == ROIQuery::All ? S_OK : HRESULT_FROM_WIN32(ERROR_NOT_FOUND);
    }

    HRESULT ROILayer::SetROIChangeCallback(ROIVisitor visitor, void* user) noexcept
    {
        m_changeCallback = visitor;
        m_changeUserData = user;

        return S_OK;
    }
} // namespace D3D11ImageView
