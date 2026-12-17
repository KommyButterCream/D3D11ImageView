#include "ROILayer.h"
#include "ROIHitTest.h"
#include "ROIValidation.h"
#include "ShapeDrawing.h"
#include <algorithm> // for std::min, std::max, std::any_of
#include <cmath>     // for std::hypot, std::isfinite, std::abs
#include <new>       // for std::bad_alloc
#include <utility>   // for std::move
#include <variant>   // for std::get_if, std::get
#include <cstddef>   // for std::size_t
#include <vector>    // for std::vector

namespace D3D11ImageView
{
	namespace
	{
		using Rect = Core::ShapeType::Rect2d;
		using Poly = Core::ShapeType::Polygon2d;
		using Point = Core::ShapeType::Point2d;

		ROIInput Borrow(const ROIData& d)
		{
			ROIInput input{};
			input.m_id = d.m_id;
			input.m_style = d.m_style;
			input.m_visible = d.m_visible;
			input.m_selectable = d.m_selectable;

			if (auto r = std::get_if<Rect>(&d.m_shape))
			{
				input.m_shape = *r;
			}
			else
			{
				input.m_shape = std::get<Poly>(d.m_shape).View();
			}

			return input;
		}

		Rect Ordered(double x, double y, double u, double v)
		{
			return { (std::min)(x, u), (std::min)(y, v), (std::max)(x, u), (std::max)(y, v) };
		}
	} // namespace

	void ROILayer::CancelEdit() noexcept
	{
		m_drag = Drag::None;
		m_preview = {};
		m_vertex.reset();
		m_edges = 0;
	}

	void ROILayer::ResetHistory() noexcept
	{
		// 외부 API로 목록이 바뀌면 저장한 인덱스는 더 이상 유효하지 않다.
		CancelEdit();
		m_history.clear();
		m_position = 0;
	}

	void ROILayer::Apply(const Change& c, bool forward)
	{
		const auto& from = forward ? c.m_before : c.m_after;
		const auto& to = forward ? c.m_after : c.m_before;
		const auto pos = m_items.begin() + c.m_index;

		if (!to)
		{
			m_items.erase(pos);
		}
		else if (!from)
		{
			m_items.insert(pos, *to);
		}
		else
		{
			ROIData copy = *to;
			*pos = std::move(copy);
		}

		m_selectedId = forward ? c.m_next : c.m_previous;
		if (m_listener)
		{
			const auto input = Borrow(to ? *to : *from);
			m_listener(!to ? ROIChange::Deleted : (!from ? ROIChange::Created : ROIChange::Updated), input,
				m_user);
		}
	}

	HRESULT ROILayer::Commit(std::size_t index, const ROIData* next)
	{
		if (next && !IsValidROIInput(Borrow(*next)))
		{
			return S_FALSE;
		}

		Change c{ index,{},{}, m_selectedId, next ? next->m_id : InvalidROIId };
		if (index < m_items.size())
		{
			c.m_before = m_items[index];
		}

		if (next)
		{
			c.m_after = *next;
		}

		// 목록을 바꾸기 전에 이력 공간을 확보한다.
		constexpr std::size_t limit = 100;
		if (m_history.capacity() < limit)
		{
			m_history.reserve(limit);
		}

		Apply(c, true);

		m_history.resize(m_position);
		if (m_history.size() == limit)
		{
			m_history.erase(m_history.begin());
		}

		m_history.push_back(std::move(c));
		m_position = m_history.size();

		return S_OK;
	}

	HRESULT ROILayer::Edit(const EditRequest& request, const Camera& camera, Point2D point, double dpi, ROIId& flags) noexcept
	{
		try
		{
			return HandleEdit(request, camera, point, dpi, flags);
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

	HRESULT ROILayer::HandleEdit(const EditRequest& req, const Camera& camera, Point2D view, double dpi, ROIId& flags)
	{
		const auto action = req.m_action;

		if (action == EditAction::Listen)
		{
			m_listener = req.m_visitor;
			m_user = req.m_user;

			return S_OK;
		}

		if (action == EditAction::Read)
		{
			if (!req.m_visitor)
			{
				return E_INVALIDARG;
			}

			for (const auto& item : m_items)
			{
				if (item.m_id == req.m_id)
				{
					req.m_visitor(ROIChange::Snapshot, Borrow(item), req.m_user);
					return S_OK;
				}
			}

			return HRESULT_FROM_WIN32(ERROR_NOT_FOUND);
		}

		if (action == EditAction::History)
		{
			flags = (m_position ? 1 : 0) | (m_position < m_history.size() ? 2 : 0);
			return S_OK;
		}

		if (action == EditAction::Mode)
		{
			if (req.m_mode < ROIEditMode::Select || req.m_mode > ROIEditMode::Polygon)
			{
				return E_INVALIDARG;
			}

			CancelEdit();

			m_mode = req.m_mode;

			return S_OK;
		}

		if (action == EditAction::Cancel)
		{
			CancelEdit();

			return S_OK;
		}

		if (action == EditAction::Undo || action == EditAction::Redo)
		{
			CancelEdit();

			if (action == EditAction::Undo)
			{
				if (!m_position)
				{
					return S_FALSE;
				}

				Apply(m_history[m_position - 1], false);
				--m_position;
			}
			else
			{
				if (m_position == m_history.size())
				{
					return S_FALSE;
				}

				Apply(m_history[m_position], true);
				++m_position;
			}

			return S_OK;
		}

		if (!IsVisible() || camera.GetImageWidth() <= 0 || camera.GetImageHeight() <= 0)
		{
			CancelEdit();

			return S_FALSE;
		}

		if (m_mode == ROIEditMode::Select)
		{
			return S_FALSE;
		}

		const auto p = camera.ViewToImage(view);
		const double x = p.m_x, y = p.m_y, t = 5.0 * dpi / camera.GetZoom();
		if (!std::isfinite(x) || !std::isfinite(y) || !std::isfinite(t) || t <= 0)
		{
			return E_INVALIDARG;
		}

		if (action == EditAction::Finish || (action == EditAction::DoubleClick && m_drag == Drag::Polygon))
		{
			if (m_drag != Drag::Polygon)
			{
				return S_FALSE;
			}

			auto hr = Commit(m_items.size(), &m_preview);
			if (hr == S_OK)
			{
				++m_nextId;
				CancelEdit();
			}

			return hr;
		}

		if (action == EditAction::Delete)
		{
			if (m_drag == Drag::Polygon)
			{
				auto& poly = std::get<Poly>(m_preview.m_shape);
				if (poly.Size() <= 1)
				{
					CancelEdit();
				}
				else
				{
					poly = Poly(poly.Data(), poly.Size() - 1);
				}

				return S_OK;
			}

			if (m_drag != Drag::None)
			{
				CancelEdit();

				return S_FALSE;
			}

			for (std::size_t i = 0; i < m_items.size(); ++i)
			{
				if (m_items[i].m_id != m_selectedId)
				{
					continue;
				}

				if (m_vertex)
				{
					ROIData next = m_items[i];
					auto& poly = std::get<Poly>(next.m_shape);

					if (poly.Size() <= 3)
					{
						return S_FALSE;
					}

					Poly reduced;
					for (std::size_t j = 0; j < poly.Size(); ++j)
					{
						if (j != *m_vertex && !reduced.AddVertex(poly.Data()[j]))
						{
							throw std::bad_alloc();
						}
					}

					poly = std::move(reduced);
					m_vertex.reset();

					return Commit(i, &next);
				}

				return Commit(i, nullptr);
			}

			return S_FALSE;
		}

		if (action == EditAction::Down && m_drag == Drag::Polygon)
		{
			auto& poly = std::get<Poly>(m_preview.m_shape);
			const auto last = poly.Data()[poly.Size() - 1];

			if (last.x == x && last.y == y)
			{
				return S_FALSE;
			}

			if (!poly.AddVertex({ x, y }))
			{
				throw std::bad_alloc();
			}

			m_cursor = p;

			return S_OK;
		}

		if (action == EditAction::Down || action == EditAction::DoubleClick)
		{
			CancelEdit();

			m_anchor = m_cursor = p;
			
			if (m_mode == ROIEditMode::Rectangle || m_mode == ROIEditMode::Polygon)
			{
				// 외부에서 최댓값을 등록해 ID가 순환한 경우에도 기존 ID를 건너뛴다.
				while (!m_nextId || std::any_of(m_items.begin(), m_items.end(),
					[this](const ROIData& item) { return item.m_id == m_nextId; }))
				{
					++m_nextId;
				}

				m_preview.m_id = m_nextId;
				if (m_mode == ROIEditMode::Polygon)
				{
					Poly poly;
					if (!poly.AddVertex({ x, y }))
					{
						throw std::bad_alloc();
					}

					m_preview.m_shape = std::move(poly);
					m_drag = Drag::Polygon;
				}
				else
				{
					m_preview.m_shape = Rect{ x, y, x, y };
					m_drag = Drag::Create;
				}

				return S_OK;
			}

			const ROIId hit = HitTest(camera, view, dpi, 5);
			m_selectedId = hit;
			
			if (!hit)
			{
				return S_OK;
			}
			
			for (m_index = 0; m_items[m_index].m_id != hit; ++m_index)
			{

			}
			
			m_preview = m_items[m_index];
			m_drag = Drag::Move;

			if (auto r = std::get_if<Rect>(&m_preview.m_shape))
			{
				// 좌·우·상·하 비트를 조합하면 모서리도 같은 방식으로 처리한다.
				if (std::abs(x - r->left) <= t)
				{
					m_edges |= 1;
				}
				else if (std::abs(x - r->right) <= t)
				{
					m_edges |= 2;
				}
				if (std::abs(y - r->top) <= t)
				{
					m_edges |= 4;
				}
				else if (std::abs(y - r->bottom) <= t)
				{
					m_edges |= 8;
				}
				if (m_edges)
				{
					m_drag = Drag::Resize;
				}
			}
			else
			{
				auto& poly = std::get<Poly>(m_preview.m_shape);
				const auto* v = poly.Data();
				
				for (std::size_t i = 0; i < poly.Size(); ++i)
				{
					if (std::hypot(x - v[i].x, y - v[i].y) <= t)
					{
						m_vertex = i;
						m_drag = Drag::Vertex;

						return S_OK;
					}
				}

				if (action == EditAction::DoubleClick)
				{
					for (std::size_t i = 0; i < poly.Size(); ++i)
					{
						if (ROIHitTest::DistanceToSegment({ x, y }, v[i], v[(i + 1) % poly.Size()]) > t)
						{
							continue;
						}

						std::vector<Point> points(v, v + poly.Size());
						points.insert(points.begin() + i + 1, Point{ x, y });
						poly = Poly(points.data(), points.size());
						auto hr = Commit(m_index, &m_preview);
						
						CancelEdit();

						return hr;
					}
				}
			}

			return S_OK;
		}

		if (m_drag == Drag::None)
		{
			return S_FALSE;
		}

		if (m_drag == Drag::Polygon)
		{
			if (action == EditAction::Move)
			{
				m_cursor = p;
			}

			return S_OK;
		}

		const double dx = x - m_anchor.m_x, dy = y - m_anchor.m_y;
		const bool creating = m_drag == Drag::Create;
		
		if (creating)
		{
			m_preview.m_shape = Ordered(m_anchor.m_x, m_anchor.m_y, x, y);
		}
		else if (auto r = std::get_if<Rect>(&m_preview.m_shape))
		{
			const auto& old = std::get<Rect>(m_items[m_index].m_shape);
			if (m_drag == Drag::Move)
			{
				*r = Rect{ old.left + dx, old.top + dy, old.right + dx, old.bottom + dy };
			}
			else
			{
				*r = Ordered(old.left + ((m_edges & 1) ? dx : 0), old.top + ((m_edges & 4) ? dy : 0),
					old.right + ((m_edges & 2) ? dx : 0), old.bottom + ((m_edges & 8) ? dy : 0));
			}
		}
		else
		{
			auto& poly = std::get<Poly>(m_preview.m_shape);
			const auto& old = std::get<Poly>(m_items[m_index].m_shape);
			
			for (std::size_t i = 0; i < poly.Size(); ++i)
			{
				if (!m_vertex || *m_vertex == i)
				{
					poly.Data()[i] = Point{ old.Data()[i].x + dx, old.Data()[i].y + dy };
				}
			}
		}

		if (action != EditAction::Up)
		{
			return S_OK;
		}
		
		if (dx == 0 && dy == 0)
		{
			auto vertex = m_vertex;
			CancelEdit();
			m_vertex = vertex;

			return S_FALSE;
		
		}
		
		auto hr = Commit(creating ? m_items.size() : m_index, &m_preview);
		if (creating && hr == S_OK)
		{
			++m_nextId;
		}

		// 이동 직후 Delete를 눌러도 선택한 꼭짓점만 삭제한다.
		const auto vertex = m_vertex;
		
		CancelEdit();
		m_vertex = vertex;
		
		return hr;
	}

	void ROILayer::Preview(const FrameContext& frame)
	{
		if (m_drag != Drag::Polygon && m_drag != Drag::Create)
		{
			return;
		}

		m_brush->SetColor(D2D1_COLOR_F{ 1, 0.85f, 0, 1 });
		if (m_drag == Drag::Create)
		{
			ShapeDrawing::DrawRectangle(frame, std::get<Rect>(m_preview.m_shape), CoordinateSpace::Image,
				*m_brush.Get(), 2 * frame.m_dpiScale);
			return;
		}

		const auto& poly = std::get<Poly>(m_preview.m_shape);
		for (std::size_t i = 0; i < poly.Size(); ++i)
		{
			const auto a = poly.Data()[i];
			const auto z = i + 1 < poly.Size() ? poly.Data()[i + 1] : Point{ m_cursor.m_x, m_cursor.m_y };
			ShapeDrawing::DrawLine(frame, { a.x, a.y, z.x, z.y }, CoordinateSpace::Image, *m_brush.Get(),
				2 * frame.m_dpiScale);
		}

		for (std::size_t i = 0; i < poly.Size(); ++i)
		{
			DrawSelectionHandle(frame, { poly.Data()[i].x, poly.Data()[i].y });
		}
	}
} // namespace D3D11ImageView
