#include "ImageView_Impl.h"

#include <windowsx.h> // for GET_X_LPARAM, GET_Y_LPARAM, GET_WHEEL_DELTA_WPARAM
#include <cmath>      // for std::pow, std::abs
#include <new>        // for std::bad_alloc, std::nothrow
#include <utility> // for std::move

namespace D3D11ImageView
{

    // --- 입력 · 팬 상태 --- //
	void ImageView_Impl::StopPan() noexcept
	{
		m_panning = false;
        m_dragStarted = false;

		m_panVelocity.Reset();

		if (m_window && GetCapture() == m_window)
		{
			ReleaseCapture();
		}
	}

	void ImageView_Impl::CancelInteraction() noexcept
    {
        CloseMenu();
        ReleaseEditCapture();

        if (m_editMode != ROIEditMode::Select && SUCCEEDED(CheckReady()))
        {
            RenderCommand cancel{};
            cancel.type = RenderCommand::Type::EditROI;
            cancel.m_action = EditAction::Cancel;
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

        // 한 번 임계값을 넘으면 시작점으로 돌아와도 클릭으로 바꾸지 않는다.
        if (!m_dragStarted)
        {
            const UINT dpi = GetDpiForWindow(m_window);

            if (std::abs(current.x - m_lastMousePosition.x) < GetSystemMetricsForDpi(SM_CXDRAG, dpi) &&
                std::abs(current.y - m_lastMousePosition.y) < GetSystemMetricsForDpi(SM_CYDRAG, dpi))
            {
                return;
            }

            m_dragStarted = true;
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

    // --- 픽셀 정보 --- //
    constexpr UINT_PTR InspectorTimer = 0x4950;

    void ImageView_Impl::UpdateInspector(POINT cursor, bool active)
    {
        RECT bounds{};
        Point2D point{ -1, -1 };

        if (active && GetClientRect(m_window, &bounds) && PtInRect(&bounds, cursor))
        {
            point = { static_cast<double>(cursor.x), static_cast<double>(cursor.y) };
        }

        if (point.m_x == m_inspectorPoint.m_x && point.m_y == m_inspectorPoint.m_y)
        {
            return;
        }

        RenderCommand command{};
        command.type = RenderCommand::Type::Inspector;
        command.viewPoint = point;
        const HRESULT result = PostRenderCommand(std::move(command));

        if (FAILED(result))
        {
            m_lastResult = result;

            return;
        }

        if (point.m_x < 0)
        {
            KillTimer(m_window, InspectorTimer);
        }
        else if (m_inspectorPoint.m_x < 0)
        {
            TRACKMOUSEEVENT tracking{ sizeof(TRACKMOUSEEVENT), TME_LEAVE, m_window, 0 };
            TrackMouseEvent(&tracking);

            // 포커스가 호스트에 있으면 Shift 해제 메시지를 받지 못한다.
            if (GetFocus() != m_window)
            {
                SetTimer(m_window, InspectorTimer, 50, nullptr);
            }
        }

        m_inspectorPoint = point;
    }

    // --- 컨텍스트 메뉴 --- //
    void ImageView_Impl::PostMenu(UI::MenuAction action, int index, Point2D point)
    {
        RenderCommand command{};
        command.type = RenderCommand::Type::MenuInput;
        // 열기 명령만 목록을 소유한다. 콜백과 사용자 포인터는 UI 스레드에 남긴다.
        if (action == UI::MenuAction::Open)
        {
            command.m_menuLayout.reset(new (std::nothrow) UI::MenuLayout(m_menuLayout));

            if (!command.m_menuLayout)
            {
                m_lastResult = E_OUTOFMEMORY;
                m_menuOpen = false;
                StopPan();

                return;
            }
        }

        command.m_menuAction = action;
        command.m_menuIndex = index;
        command.viewPoint = point;
        const HRESULT result = PostRenderCommand(std::move(command));

        if (FAILED(result))
        {
            m_lastResult = result;
            m_menuOpen = false;
            StopPan();
        }
    }

    void ImageView_Impl::OpenMenu(POINT point)
    {
        RECT bounds{};
        const auto dpi = GetDpiForWindow(m_window);

        if (!dpi || !GetClientRect(m_window, &bounds) || bounds.right <= 0 || bounds.bottom <= 0)
        {
            StopPan();

            return;
        }

        const Point2D position{ static_cast<double>(point.x), static_cast<double>(point.y) };

        for (auto& entry : m_menuLayout.m_entries)
        {
            if (entry.m_command == UI::Command::Crosshair)
            {
                entry.m_checked = m_crosshairEnabled;
            }
        }

        m_menuLayout.Arrange(
            position,
            static_cast<float>(bounds.right),
            static_cast<float>(bounds.bottom),
            static_cast<float>(dpi) / 96.0f);

        m_menuOpen = true;
        m_menuHover = -1;
        m_menuPressed = -1;
        PostMenu(UI::MenuAction::Open, -1, position);
    }

    void ImageView_Impl::CloseMenu(bool activate)
    {
        if (!m_menuOpen)
        {
            return;
        }

        const auto action = activate && m_menuHover >= 0
            ? m_menuLayout.m_entries[m_menuHover].m_command : UI::Command::Separator;
        const UINT id = activate && m_menuHover >= 0 ? m_menuLayout.m_entries[m_menuHover].m_id : 0;
        const auto callback = m_menuCallback;
        void* userData = m_menuUserData;

        // ReleaseCapture에서 WM_CAPTURECHANGED가 동기적으로 재진입한다.
        m_menuOpen = false;
        PostMenu(activate ? UI::MenuAction::Activate : UI::MenuAction::Close, m_menuHover);

        if (m_window && GetCapture() == m_window)
        {
            ReleaseCapture();
        }

        if (action == UI::Command::Open || action == UI::Command::Save)
        {
            m_lastFileResult = action == UI::Command::Open ? ShowOpenImageDialog() : ShowSaveImageDialog();
        }
        else if (action == UI::Command::Crosshair)
        {
            const HRESULT result = SetCrosshairEnabled(!m_crosshairEnabled);

            if (FAILED(result))
            {
                m_lastResult = result;
            }
        }
        else if (id && callback)
        {
            callback(userData, id);
        }
    }

    Point2D ImageView_Impl::MenuPoint(LPARAM location) noexcept
    {
        return { static_cast<double>(GET_X_LPARAM(location)), static_cast<double>(GET_Y_LPARAM(location)) };
    }

    void ImageView_Impl::HandleMenuKey(WPARAM key)
    {
        if (key == VK_ESCAPE || key == VK_RETURN)
        {
            CloseMenu(key == VK_RETURN && m_menuHover >= 0);
        }
        else if (key == VK_UP || key == VK_DOWN)
        {
            m_menuPressed = -1;
            m_menuHover = m_menuLayout.Next(m_menuHover, key == VK_UP ? -1 : 1);
            PostMenu(UI::MenuAction::Focus, m_menuHover);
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
        case WM_LBUTTONUP: return OnLButtonUp(lParam);
        case WM_LBUTTONDBLCLK: return OnLButtonDown(lParam, true);
        case WM_MBUTTONDOWN: return OnMButtonDown(wParam, lParam);
		case WM_RBUTTONDBLCLK:
		case WM_RBUTTONDOWN: return OnRButtonDown(lParam);
		case WM_MOUSELEAVE: return OnMouseLeave();
		case WM_MOUSEMOVE: return OnMouseMove(wParam, lParam);
		case WM_RBUTTONUP: return OnRButtonUp(lParam);
		case WM_CAPTURECHANGED: return OnCaptureChanged();
		case WM_CANCELMODE: return OnCancelMode(wParam, lParam);
		case WM_KILLFOCUS: return OnKillFocus(wParam, lParam);
		case WM_SHOWWINDOW: return OnShowWindow(wParam, lParam);
		case WM_MOUSEWHEEL: return OnMouseWheel(wParam, lParam);
		case WM_KEYDOWN: return OnKeyDown(wParam, lParam);
        case WM_KEYUP: return OnKeyUp(wParam, lParam);
        case WM_TIMER: return OnTimer(wParam, lParam);
		case WM_ERASEBKGND: return OnEraseBkgnd();
		case WM_DESTROY: return OnDestroy();
		default:
            if (m_menuOpen && message >= WM_MOUSEFIRST && message <= WM_MOUSELAST)
            {
                return 0;
            }

            return DefWindowProcW(m_window, message, wParam, lParam);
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
        CloseMenu();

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
        CloseMenu();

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

    LRESULT ImageView_Impl::OnLButtonDown(LPARAM lParam, bool doubleClick)
    {
        if (m_menuOpen)
        {
            const auto point = MenuPoint(lParam);

            if (!m_menuLayout.Contains(point))
            {
                CloseMenu();
            }
            else
            {
                m_menuPressed = m_menuHover = m_menuLayout.HitTest(point);
                PostMenu(UI::MenuAction::Press, m_menuPressed);
            }

            return 0;
        }

        if (doubleClick && m_editMode != ROIEditMode::Select)
        {
            return OnEditMouse(EditAction::Down, lParam);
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

    LRESULT ImageView_Impl::OnLButtonUp(LPARAM lParam)
    {
        if (!m_menuOpen)
        {
            return OnEditMouse(EditAction::Up, lParam);
        }

        m_menuHover = m_menuLayout.HitTest(MenuPoint(lParam));

        if (m_menuHover >= 0 && m_menuHover == m_menuPressed)
        {
            CloseMenu(true);
        }
        else
        {
            m_menuPressed = -1;
            PostMenu(UI::MenuAction::Release, m_menuHover);
        }

        return 0;
    }

    LRESULT ImageView_Impl::OnMButtonDown(WPARAM wParam, LPARAM lParam)
    {
        if (!m_menuOpen)
        {
            return DefWindowProcW(m_window, WM_MBUTTONDOWN, wParam, lParam);
        }

        CloseMenu();

        return 0;
    }

    LRESULT ImageView_Impl::OnEditMouse(EditAction action, LPARAM lParam)
    {
        if (FAILED(CheckReady()) || (m_panning && action != EditAction::Leave) ||
            (m_editMode == ROIEditMode::Select && action != EditAction::Hover && action != EditAction::Leave) ||
            (action == EditAction::Up && !m_editCapture))
        {
            return 0;
        }

        const UINT dpi = GetDpiForWindow(m_window);

        if (!dpi)
        {
            return 0;
        }

        if (action == EditAction::Down)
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
        command.m_action = action;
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
        if (m_menuOpen)
        {
            CloseMenu();

            return 0;
        }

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
        m_dragStarted = false;
		m_panVelocity.AddSample({ static_cast<double>(m_lastMousePosition.x), static_cast<double>(m_lastMousePosition.y) });

		return 0;
	}

    void ImageView_Impl::UpdateCrosshair(POINT cursor)
    {
        if (!m_crosshairEnabled)
        {
            return;
        }

        // 캡처 중에는 창 밖에서도 이동 메시지가 들어온다.
        Point2D point{ -1, -1 };
        RECT bounds{};

        if (GetClientRect(m_window, &bounds) && PtInRect(&bounds, cursor))
        {
            point = { static_cast<double>(cursor.x), static_cast<double>(cursor.y) };

            if (m_crosshairPoint.m_x < 0)
            {
                TRACKMOUSEEVENT tracking{ sizeof(TRACKMOUSEEVENT), TME_LEAVE, m_window, 0 };
                TrackMouseEvent(&tracking);
            }
        }

        if (point.m_x == m_crosshairPoint.m_x && point.m_y == m_crosshairPoint.m_y)
        {
            return;
        }

        const HRESULT result = PostCrosshair(point, m_crosshairColor);

        if (FAILED(result))
        {
            m_lastResult = result;
        }
    }

    LRESULT ImageView_Impl::OnMouseLeave()
    {
        UpdateInspector({}, false);
        UpdateCrosshair({ -1, -1 });

        if (m_menuOpen)
        {
            m_menuHover = -1;
            PostMenu(UI::MenuAction::Hover);

            return 0;
        }

        return OnEditMouse(EditAction::Leave, 0);
    }

    LRESULT ImageView_Impl::OnMouseMove(WPARAM wParam, LPARAM lParam)
    {
        const POINT cursor{ GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam) };
        UpdateInspector(cursor, (wParam & MK_SHIFT) != 0);
        UpdateCrosshair(cursor);

        if (m_menuOpen)
        {
            const int hit = m_menuLayout.HitTest(MenuPoint(lParam));

            if (hit != m_menuHover)
            {
                m_menuHover = hit;
                PostMenu(UI::MenuAction::Hover, hit);
            }

            return 0;
        }

        if (!m_panning && !m_editCapture)
        {
            TRACKMOUSEEVENT tracking{ sizeof(TRACKMOUSEEVENT), TME_LEAVE, m_window, 0 };
            TrackMouseEvent(&tracking);

            return OnEditMouse(EditAction::Hover, lParam);
        }

        if (!m_panning && m_editCapture)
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
				UpdatePan(cursor);
			}
		}

		return 0;
	}

	LRESULT ImageView_Impl::OnRButtonUp(LPARAM lParam)
	{
        if (m_menuOpen)
        {
            return 0;
        }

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

        if (!m_dragStarted)
        {
            if (!m_menuEnabled)
            {
                StopPan();

                return 0;
            }

            // 팬의 캡처를 그대로 메뉴에 넘겨 창 밖 클릭까지 받는다.
            m_panning = false;
            m_panVelocity.Reset();
            OpenMenu({ GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam) });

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
        CloseMenu();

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
        if (m_menuOpen)
        {
            return 0;
        }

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
        UpdateInspector({}, false);

		CancelInteraction();

		return DefWindowProcW(m_window, WM_CANCELMODE, wParam, lParam);
	}

	LRESULT ImageView_Impl::OnKillFocus(WPARAM wParam, LPARAM lParam)
	{
        UpdateInspector({}, false);

		CancelInteraction();

		return DefWindowProcW(m_window, WM_KILLFOCUS, wParam, lParam);
	}

	LRESULT ImageView_Impl::OnShowWindow(WPARAM wParam, LPARAM lParam)
	{
		if (!wParam)
		{
            UpdateInspector({}, false);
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
        if (wParam == VK_SHIFT)
        {
            POINT cursor{};
            const bool inside = GetCursorPos(&cursor) && WindowFromPoint(cursor) == m_window &&
                ScreenToClient(m_window, &cursor);
            UpdateInspector(cursor, inside);
        }

        if (m_menuOpen)
        {
            HandleMenuKey(wParam);

            return 0;
        }

        if ((wParam == 'O' || wParam == 'S') && (GetKeyState(VK_CONTROL) & 0x8000))
        {
            if (!(lParam & (static_cast<LPARAM>(1) << 30)))
            {
                m_lastFileResult = wParam == 'O' ? ShowOpenImageDialog() : ShowSaveImageDialog();
            }

            return 0;
        }

        if (m_panning && wParam == VK_ESCAPE)
        {
            CancelInteraction();

            return 0;
        }

		if (FAILED(CheckReady()))
		{
			return DefWindowProcW(m_window, WM_KEYDOWN, wParam, lParam);
		}

		HRESULT result = S_OK;

        if (m_editMode != ROIEditMode::Select && !(lParam & (static_cast<LPARAM>(1) << 30)))
        {
            if (wParam == VK_ESCAPE || wParam == VK_DELETE)
            {
                ReleaseEditCapture();

                RenderCommand edit{};
                edit.type = RenderCommand::Type::EditROI;
                edit.m_action = wParam == VK_ESCAPE ? EditAction::Cancel : EditAction::Delete;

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

    LRESULT ImageView_Impl::OnKeyUp(WPARAM wParam, LPARAM lParam)
    {
        if (wParam == VK_SHIFT)
        {
            UpdateInspector({}, false);
        }

        return DefWindowProcW(m_window, WM_KEYUP, wParam, lParam);
    }

    LRESULT ImageView_Impl::OnTimer(WPARAM wParam, LPARAM lParam)
    {
        if (wParam == FileTimer)
        {
            FinishFile();

            return 0;
        }

        if (wParam != InspectorTimer)
        {
            return DefWindowProcW(m_window, WM_TIMER, wParam, lParam);
        }

        if (!(GetAsyncKeyState(VK_SHIFT) & 0x8000))
        {
            UpdateInspector({}, false);
        }

        return 0;
    }

	LRESULT ImageView_Impl::OnEraseBkgnd()
	{
		return 1;
	}

	LRESULT ImageView_Impl::OnDestroy()
	{
        UpdateInspector({}, false);
        CloseMenu();

		CleanupWindow();

		return 0;
	}
}
