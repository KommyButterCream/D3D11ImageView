#include "ROILayer.h"
#include "ShapeDrawing.h"
#include <algorithm> // for std::min, std::max, std::any_of
#include <cmath>     // for std::hypot, std::isfinite, std::abs
#include <cstddef>   // for std::size_t
#include <new>       // for std::bad_alloc
#include <utility>   // for std::move
#include <variant>   // for std::get_if, std::get

namespace D3D11ImageView
{
    namespace
    {
        using Rect = Core::ShapeType::Rect2d;
        using Poly = Core::ShapeType::Polygon2d;
        using Point = Core::ShapeType::Point2d;

        Rect Ordered(double x, double y, double u, double v)
        {
            return {(std::min)(x, u), (std::min)(y, v), (std::max)(x, u), (std::max)(y, v)};
        }
    } // namespace

    HRESULT ROILayer::SetROIEditMode(ROIEditMode mode) noexcept
    {
        if (mode < ROIEditMode::Select || mode > ROIEditMode::Rectangle)
        {
            return E_INVALIDARG;
        }
        CancelEdit();
        m_mode = mode;

        return S_OK;
    }

    void ROILayer::CancelEdit() noexcept
    {
        m_edit = {};
    }

    void ROILayer::Notify(ROIChange change, const ROIInfo& item) const
    {
        if (m_listener)
        {
            m_listener(change, item, m_user);
        }
    }

    HRESULT ROILayer::Edit(EditAction action, const Camera& camera, Point2D point, double dpi) noexcept
    {
        if (action == EditAction::Cancel || !IsVisible() || camera.GetImageWidth() <= 0 ||
            camera.GetImageHeight() <= 0 || m_mode == ROIEditMode::Select)
        {
            CancelEdit();

            return S_OK;
        }

        try
        {
            switch (action)
            {
            case EditAction::Down:
                return BeginEdit(camera, point, dpi);
            case EditAction::Move:
                return UpdateEdit(camera.ViewToImage(point));
            case EditAction::Up:
                return EndEdit(camera.ViewToImage(point));
            case EditAction::Delete:
                return DeleteSelected();
            default:
                return E_INVALIDARG;
            }
        }
        catch (const std::bad_alloc&)
        {
            CancelEdit();

            return E_OUTOFMEMORY;
        }
        catch (...)
        {
            CancelEdit();

            return E_FAIL;
        }
    }

    HRESULT ROILayer::BeginEdit(const Camera& camera, Point2D view, double dpi)
    {
        CancelEdit();

        const auto p = camera.ViewToImage(view);
        const double x = p.m_x, y = p.m_y, t = 5.0 * dpi / camera.GetZoom();

        if (!std::isfinite(x) || !std::isfinite(y) || !std::isfinite(t) || t <= 0)
        {
            return S_FALSE;
        }

        m_edit.m_anchor = p;

        if (m_mode == ROIEditMode::Rectangle)
        {
            // 외부에서 최댓값을 등록해 ID가 순환한 경우에도 기존 ID를 건너뛴다.
            while (!m_nextId ||
                std::any_of(
                    m_items.begin(),
                    m_items.end(),
                    [this](const ROIInfo& item) { return item.m_id == m_nextId; }))
            {
                ++m_nextId;
            }

            m_edit.m_preview.m_id = m_nextId;
            m_edit.m_preview.m_shape = Rect{x, y, x, y};
            m_edit.m_drag = Drag::Create;

            return S_OK;
        }

        const ROIId hit = HitTest(camera, view, dpi, 5);
        m_selectedId = hit;

        if (!hit)
        {
            return S_OK;
        }

        while (m_items[m_edit.m_index].m_id != hit)
        {
            ++m_edit.m_index;
        }

        m_edit.m_preview = m_items[m_edit.m_index];
        m_edit.m_drag = Drag::Move;

        if (auto r = std::get_if<Rect>(&m_edit.m_preview.m_shape))
        {
            // 좌·우·상·하 비트를 조합하면 모서리도 같은 방식으로 처리한다.
            if (std::abs(x - r->left) <= t)
            {
                m_edit.m_edges |= 1;
            }
            else if (std::abs(x - r->right) <= t)
            {
                m_edit.m_edges |= 2;
            }
            if (std::abs(y - r->top) <= t)
            {
                m_edit.m_edges |= 4;
            }
            else if (std::abs(y - r->bottom) <= t)
            {
                m_edit.m_edges |= 8;
            }
            if (m_edit.m_edges)
            {
                m_edit.m_drag = Drag::Resize;
            }
        }
        else
        {
            auto& poly = std::get<Poly>(m_edit.m_preview.m_shape);
            const auto* v = poly.Data();

            for (std::size_t i = 0; i < poly.Size(); ++i)
            {
                if (std::hypot(x - v[i].x, y - v[i].y) <= t)
                {
                    m_edit.m_vertex = i;
                    m_edit.m_drag = Drag::Vertex;

                    return S_OK;
                }
            }
        }

        return S_OK;
    }

    HRESULT ROILayer::UpdateEdit(Point2D p)
    {
        if (m_edit.m_drag == Drag::None)
        {
            return S_FALSE;
        }

        const double x = p.m_x, y = p.m_y;
        // 처음 누른 위치와 원본을 기준으로 계산해 이동량이 누적되지 않게 한다.
        const double dx = x - m_edit.m_anchor.m_x, dy = y - m_edit.m_anchor.m_y;
        const bool creating = m_edit.m_drag == Drag::Create;

        if (creating)
        {
            m_edit.m_preview.m_shape = Ordered(m_edit.m_anchor.m_x, m_edit.m_anchor.m_y, x, y);
        }
        else if (auto r = std::get_if<Rect>(&m_edit.m_preview.m_shape))
        {
            const auto& old = std::get<Rect>(m_items[m_edit.m_index].m_shape);
            if (m_edit.m_drag == Drag::Move)
            {
                *r = Rect{old.left + dx, old.top + dy, old.right + dx, old.bottom + dy};
            }
            else
            {
                *r = Ordered(
                    old.left + ((m_edit.m_edges & 1) ? dx : 0), old.top + ((m_edit.m_edges & 4) ? dy : 0),
                    old.right + ((m_edit.m_edges & 2) ? dx : 0), old.bottom + ((m_edit.m_edges & 8) ? dy : 0));
            }
        }
        else
        {
            auto& poly = std::get<Poly>(m_edit.m_preview.m_shape);
            const auto& old = std::get<Poly>(m_items[m_edit.m_index].m_shape);

            for (std::size_t i = 0; i < poly.Size(); ++i)
            {
                if (!m_edit.m_vertex || *m_edit.m_vertex == i)
                {
                    poly.Data()[i] = Point{old.Data()[i].x + dx, old.Data()[i].y + dy};
                }
            }
        }

        return S_OK;
    }

    HRESULT ROILayer::EndEdit(Point2D point)
    {
        if (UpdateEdit(point) != S_OK ||
            (point.m_x == m_edit.m_anchor.m_x && point.m_y == m_edit.m_anchor.m_y) ||
            !ROI::Validation::IsValidROIInput(m_edit.m_preview))
        {
            CancelEdit();

            return S_OK;
        }

        const bool create = m_edit.m_drag == Drag::Create;
        const auto index = create ? m_items.size() : m_edit.m_index;
        auto item = std::move(m_edit.m_preview);

        CancelEdit();

        const HRESULT result = create ? AddROI(std::move(item)) : UpdateROI(std::move(item));
        if (result == S_OK)
        {
            m_selectedId = m_items[index].m_id;
            Notify(create ? ROIChange::Created : ROIChange::Updated, m_items[index]);
        }

        return result;
    }

    HRESULT ROILayer::DeleteSelected()
    {
        CancelEdit();

        for (auto& item : m_items)
        {
            if (item.m_id == m_selectedId)
            {
                auto removed = std::move(item);
                const HRESULT result = RemoveROI(m_selectedId);
                if (result == S_OK)
                {
                    Notify(ROIChange::Deleted, removed);
                }

                return result;
            }
        }

        return S_FALSE;
    }
} // namespace D3D11ImageView
