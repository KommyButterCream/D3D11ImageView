#include "ImageView_Impl.h"

#include <windowsx.h> // for GET_X_LPARAM, GET_Y_LPARAM, GET_WHEEL_DELTA_WPARAM
#include <cmath>      // for std::pow
#include <new>        // for std::bad_alloc
#include <utility> // for std::move

namespace D3D11ImageView
{

    // --- 입력 · 팬 상태 --- //
	void ImageView_Impl::StopPan() noexcept
	{
		m_panning = false;

		m_panVelocity.Reset();

		if (m_window && GetCapture() == m_window)
		{
			ReleaseCapture();
		}
	}

	void ImageView_Impl::CancelInteraction() noexcept
	{
        ReleaseEditCapture();

        if (m_editMode != ROIEditMode::Select && SUCCEEDED(CheckReady()))
        {
            RenderCommand cancel{};
            cancel.type = RenderCommand::Type::EditROI;
            cancel.m_edit.m_action = EditAction::Cancel;
            const HRESULT hr = PostRenderCommand(std::move(cancel));
            if (FAILED(hr))
            {
                m_lastResult = hr;
            }
        }

		StopPan();

		if (FAILED(CheckReady()))
		{
			return;
		}

		RenderCommand command{};
		command.type = RenderCommand::Type::StopAnimation;

		const HRESULT result = PostRenderCommand(std::move(command));
		if (FAILED(result))
		{
			m_lastResult = result;
		}
	}

	void ImageView_Impl::UpdatePan(POINT current)
	{
		if (!m_panning)
		{
			return;
		}

		const Point2D delta{ static_cast<double>(current.x) - m_lastMousePosition.x,
							static_cast<double>(current.y) - m_lastMousePosition.y };

		m_lastMousePosition = current;

		m_panVelocity.AddSample(
			{
				static_cast<double>(current.x),
				static_cast<double>(current.y)
			});

		if (delta.m_x == 0.0 && delta.m_y == 0.0)
		{
			return;
		}

		const HRESULT result = PanBy(delta);
		if (FAILED(result))
		{
			m_lastResult = result;
			StopPan();
		}
	}

    // --- 윈도우 수명 · 메시지 진입점 --- //
	LRESULT ImageView_Impl::HandleMessage(UINT message, WPARAM wParam, LPARAM lParam)
	{
		// 표시 전용 창은 기본 확대·이동·선택을 처리하지 않는다.
		if (!m_inputEnabled && ((message >= WM_MOUSEFIRST && message <= WM_MOUSELAST) ||
			message == WM_KEYDOWN))
		{
			return DefWindowProcW(m_window, message, wParam, lParam);
		}

		switch (message)
		{
		case WM_PAINT: return OnPaint();
		case WM_SIZE: return OnSize();
		case WM_DPICHANGED_AFTERPARENT: return OnDpiChangedAfterParent();
		case WM_WINDOWPOSCHANGED: return OnWindowPosChanged(wParam, lParam);
		case WM_LBUTTONDOWN: return OnLButtonDown(lParam);
        case WM_LBUTTONUP: return OnEditMouse(EditAction::Up, lParam);
        case WM_LBUTTONDBLCLK: return m_editMode == ROIEditMode::Select ? OnLButtonDown(lParam) : OnEditMouse(EditAction::DoubleClick, lParam);
		case WM_RBUTTONDBLCLK:
		case WM_RBUTTONDOWN: return OnRButtonDown(lParam);
		case WM_MOUSEMOVE: return OnMouseMove(wParam, lParam);
		case WM_RBUTTONUP: return OnRButtonUp(lParam);
		case WM_CAPTURECHANGED: return OnCaptureChanged();
		case WM_CANCELMODE: return OnCancelMode(wParam, lParam);
		case WM_KILLFOCUS: return OnKillFocus(wParam, lParam);
		case WM_SHOWWINDOW: return OnShowWindow(wParam, lParam);
		case WM_MOUSEWHEEL: return OnMouseWheel(wParam, lParam);
		case WM_KEYDOWN: return OnKeyDown(wParam, lParam);
		case WM_ERASEBKGND: return OnEraseBkgnd();
		case WM_DESTROY: return OnDestroy();
		default: return DefWindowProcW(m_window, message, wParam, lParam);
		}
	}

	LRESULT CALLBACK ImageView_Impl::WindowProc(HWND window, UINT message, WPARAM wParam, LPARAM lParam) noexcept
	{
		auto* self = reinterpret_cast<ImageView_Impl*>(GetWindowLongPtrW(window, GWLP_USERDATA));

		if (message == WM_NCCREATE)
		{
			self = static_cast<ImageView_Impl*>(reinterpret_cast<CREATESTRUCTW*>(lParam)->lpCreateParams);

			SetLastError(ERROR_SUCCESS);

			if (!SetWindowLongPtrW(window, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(self)) && GetLastError() != ERROR_SUCCESS)
			{
				return FALSE;
			}

			self->m_window = window;

			return TRUE;
		}

		if (!self)
		{
			return DefWindowProcW(window, message, wParam, lParam);
		}

		if (message == WM_NCDESTROY)
		{
			self->CleanupWindow();
			SetWindowLongPtrW(window, GWLP_USERDATA, 0);
			self->m_window = nullptr;

			return DefWindowProcW(window, message, wParam, lParam);
		}

		try
		{
			return self->HandleMessage(message, wParam, lParam);
		}
		catch (const std::bad_alloc&)
		{
			self->RecordError(E_OUTOFMEMORY);
		}
		catch (...)
		{
			self->RecordError(E_FAIL);
		}

		return 0;
	}

    // --- 윈도우 메시지별 처리 --- //
	LRESULT ImageView_Impl::OnPaint()
	{
		PAINTSTRUCT paint{};

		BeginPaint(m_window, &paint);
		EndPaint(m_window, &paint);

		if (FAILED(CheckReady()))
		{
			return 0;
		}

		const HRESULT result = RequestRender();
		if (FAILED(result))
		{
			m_lastResult = result;
		}

		return 0;
	}

	LRESULT ImageView_Impl::OnSize()
	{
		if (FAILED(CheckReady()))
		{
			return 0;
		}

		StopPan();

		RECT bounds{};
		if (!GetClientRect(m_window, &bounds))
		{
			m_lastResult = HRESULT_FROM_WIN32(GetLastError());

			return 0;
		}

		RenderCommand command{};
		command.type = RenderCommand::Type::Resize;
		command.width = static_cast<UINT>(bounds.right);
		command.height = static_cast<UINT>(bounds.bottom);

		const HRESULT result = PostRenderCommand(std::move(command));
		if (FAILED(result))
		{
			m_lastResult = result;
		}

		return 0;
	}

    LRESULT ImageView_Impl::OnDpiChangedAfterParent()
    {
        if (SUCCEEDED(CheckReady()))
        {
            const HRESULT result = RequestRender();

            if (FAILED(result))
            {
                m_lastResult = result;
            }
        }

        return 0;
    }

	LRESULT ImageView_Impl::OnWindowPosChanged(WPARAM wParam, LPARAM lParam)
	{
		// 기본 처리가 발생시키는 WM_SIZE 등의 처리를 유지한다.
		const LRESULT result = DefWindowProcW(m_window, WM_WINDOWPOSCHANGED, wParam, lParam);

		if (SUCCEEDED(CheckReady()))
		{
			const HRESULT renderResult = RequestRender();
			if (FAILED(renderResult))
			{
				m_lastResult = renderResult;
			}
		}

		return result;
	}

    LRESULT ImageView_Impl::OnLButtonDown(LPARAM lParam)
    {
        if (FAILED(CheckReady()))
        {
            return 0;
        }

        SetFocus(m_window);

        // 포커스 변경 중 동기 메시지가 처리될 수 있으므로 다시 확인한다.
        if (FAILED(CheckReady()))
        {
            return 0;
        }

        if (m_editMode != ROIEditMode::Select)
        {
            return OnEditMouse(EditAction::Down, lParam);
        }

        const UINT dpi = GetDpiForWindow(m_window);
        if (dpi == 0)
        {
            m_lastResult = E_FAIL;

            return 0;
        }

        RenderCommand command{};
        command.type = RenderCommand::Type::SelectROIAt;
        command.viewPoint =
        {
            static_cast<double>(GET_X_LPARAM(lParam)),
            static_cast<double>(GET_Y_LPARAM(lParam))
        };
        command.m_dpiScale = static_cast<double>(dpi) / 96.0;

        const HRESULT result = PostRenderCommand(std::move(command));
        if (FAILED(result))
        {
            m_lastResult = result;
        }

        return 0;
    }

    void ImageView_Impl::ReleaseEditCapture() noexcept
    {
        if (!m_editCapture)
        {
            return;
        }

        m_editCapture = false;

        if (GetCapture() == m_window)
        {
            ReleaseCapture();
        }
    }

    LRESULT ImageView_Impl::OnEditMouse(EditAction action, LPARAM lParam)
    {
        if (FAILED(CheckReady()) || m_panning || m_editMode == ROIEditMode::Select ||
            (action == EditAction::Up && !m_editCapture))
        {
            return 0;
        }

        const UINT dpi = GetDpiForWindow(m_window);
        if (!dpi)
        {
            return 0;
        }

        if (action == EditAction::Down || action == EditAction::DoubleClick)
        {
            SetCapture(m_window);
            if (GetCapture() != m_window || FAILED(CheckReady()))
            {
                return 0;
            }

            m_editCapture = true;
        }

        RenderCommand command{};
        command.type = RenderCommand::Type::EditROI;
        command.m_edit.m_action = action;
        command.viewPoint = { static_cast<double>(GET_X_LPARAM(lParam)), static_cast<double>(GET_Y_LPARAM(lParam)) };
        command.m_dpiScale = static_cast<double>(dpi) / 96.0;

        const HRESULT result = PostRenderCommand(std::move(command));
       
		if (action == EditAction::Up || FAILED(result))
        {
            ReleaseEditCapture();
        }

        if (FAILED(result))
        {
            m_lastResult = result;
        }

        return 0;
    }

	LRESULT ImageView_Impl::OnRButtonDown(LPARAM lParam)
	{
        if (m_editCapture)
        {
            CancelInteraction();
        }

		if (FAILED(CheckReady()))
		{
			return 0;
		}

		SetFocus(m_window);

		// 포커스 변경 중 동기 메시지가 처리될 수 있으므로 다시 확인한다.
		if (FAILED(CheckReady()))
		{
			return 0;
		}

		SetCapture(m_window);

		if (GetCapture() != m_window)
		{
			return 0;
		}

		RenderCommand command{};
		command.type = RenderCommand::Type::StopAnimation;

		const HRESULT result = PostRenderCommand(std::move(command));
		if (FAILED(result))
		{
			m_lastResult = result;
			StopPan();

			return 0;
		}

		m_lastMousePosition = { GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam) };
		m_panVelocity.Reset();
		m_panning = true;
		m_panVelocity.AddSample({ static_cast<double>(m_lastMousePosition.x), static_cast<double>(m_lastMousePosition.y) });

		return 0;
	}

	LRESULT ImageView_Impl::OnMouseMove(WPARAM wParam, LPARAM lParam)
	{
        if (!m_panning && (m_editCapture || m_editMode == ROIEditMode::Polygon))
        {
            return OnEditMouse(EditAction::Move, lParam);
        }
		if (m_panning)
		{
			if (GetCapture() != m_window || !(wParam & MK_RBUTTON))
			{
				StopPan();
			}
			else
			{
				UpdatePan({ GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam) });
			}
		}

		return 0;
	}

	LRESULT ImageView_Impl::OnRButtonUp(LPARAM lParam)
	{
		if (FAILED(CheckReady()) || !m_panning || GetCapture() != m_window)
		{
			StopPan();

			return 0;
		}

		UpdatePan({ GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam) });

		// 마지막 이동 명령 전달에 실패했다면 관성을 시작하지 않는다.
		if (!m_panning)
		{
			return 0;
		}

		const Point2D velocity = m_panVelocity.GetVelocity();
		StopPan();

		RenderCommand command{};
		command.type = RenderCommand::Type::StartPanInertia;
		command.velocity = velocity;

		const HRESULT result = PostRenderCommand(std::move(command));
		if (FAILED(result))
		{
			m_lastResult = result;
		}

		return 0;
	}

	LRESULT ImageView_Impl::OnCaptureChanged()
	{
        if (m_editCapture)
        {
            m_editCapture = false;
            CancelInteraction();
        }

		if (m_panning)
		{
			CancelInteraction();
		}

		return 0;
	}

	LRESULT ImageView_Impl::OnMouseWheel(WPARAM wParam, LPARAM lParam)
	{
        if (m_editCapture)
        {
            return 0;
        }

		if (FAILED(CheckReady()))
		{
			return 0;
		}

		POINT point{ GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam) };
		RECT bounds{};

		if (!ScreenToClient(m_window, &point))
		{
			m_lastResult = HRESULT_FROM_WIN32(GetLastError());

			return 0;
		}

		if (!GetClientRect(m_window, &bounds))
		{
			m_lastResult = HRESULT_FROM_WIN32(GetLastError());

			return 0;
		}

		if (!PtInRect(&bounds, point))
		{
			return 0;
		}

		const double wheelSteps =
			static_cast<double>(GET_WHEEL_DELTA_WPARAM(wParam)) /
			WHEEL_DELTA;

		const double factor = std::pow(1.15, wheelSteps);

		const HRESULT result = ZoomAt(
			{ static_cast<double>(point.x), static_cast<double>(point.y) },
			factor);

		if (FAILED(result))
		{
			m_lastResult = result;
		}

		return 0;
	}

	LRESULT ImageView_Impl::OnCancelMode(WPARAM wParam, LPARAM lParam)
	{
		CancelInteraction();

		return DefWindowProcW(m_window, WM_CANCELMODE, wParam, lParam);
	}

	LRESULT ImageView_Impl::OnKillFocus(WPARAM wParam, LPARAM lParam)
	{
		CancelInteraction();

		return DefWindowProcW(m_window, WM_KILLFOCUS, wParam, lParam);
	}

	LRESULT ImageView_Impl::OnShowWindow(WPARAM wParam, LPARAM lParam)
	{
		if (!wParam)
		{
			CancelInteraction();
		}
		else if (m_ready)
		{
			QueueRender();
		}

		return DefWindowProcW(m_window, WM_SHOWWINDOW, wParam, lParam);
	}

	LRESULT ImageView_Impl::OnKeyDown(WPARAM wParam, LPARAM lParam)
	{
		if (FAILED(CheckReady()))
		{
			return DefWindowProcW(m_window, WM_KEYDOWN, wParam, lParam);
		}

		HRESULT result = S_OK;

        if (m_editMode != ROIEditMode::Select && !(lParam & (static_cast<LPARAM>(1) << 30)))
        {
            const bool ctrl = (GetKeyState(VK_CONTROL) & 0x8000) != 0;
            if (wParam == VK_ESCAPE || (wParam == VK_RETURN && m_editMode == ROIEditMode::Polygon) ||
                wParam == VK_DELETE ||
                (ctrl && (wParam == 'Z' || wParam == 'Y')))
            {
                ReleaseEditCapture();

                RenderCommand edit{};
                edit.type = RenderCommand::Type::EditROI;
                edit.m_edit.m_action = wParam == VK_ESCAPE ? EditAction::Cancel :
                    wParam == VK_RETURN ? EditAction::Finish :
                    wParam == VK_DELETE ? EditAction::Delete :
                    wParam == 'Z' ? EditAction::Undo : EditAction::Redo;

                result = PostRenderCommand(std::move(edit));

                if (FAILED(result))
                {
                    m_lastResult = result;
                }

                return 0;
            }
        }

		if (wParam == 'F')
		{
			result = FitImage();
		}
		else if (wParam == '1' || wParam == VK_NUMPAD1)
		{
			result = ActualSize();
		}
		else if (wParam == 'V')
		{
			// 키를 누르고 있을 때 발생하는 자동 반복은 무시한다.
			if (lParam & (static_cast<LPARAM>(1) << 30))
			{
				return 0;
			}

			RenderCommand command{};
			command.type = RenderCommand::Type::ToggleImageVisible;

			result = PostRenderCommand(std::move(command));
		}
		else
		{
			return DefWindowProcW(m_window, WM_KEYDOWN, wParam, lParam);
		}

		if (FAILED(result))
		{
			m_lastResult = result;
		}

		return 0;
	}

	LRESULT ImageView_Impl::OnEraseBkgnd()
	{
		return 1;
	}

	LRESULT ImageView_Impl::OnDestroy()
	{
		CleanupWindow();

		return 0;
	}
}
