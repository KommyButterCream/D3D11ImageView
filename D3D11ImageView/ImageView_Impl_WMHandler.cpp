#include "ImageView_Impl.h"

#include <windowsx.h> // for GET_X_LPARAM, GET_Y_LPARAM, GET_WHEEL_DELTA_WPARAM

#include <cmath>   // for std::pow, std::abs
#include <new>     // for std::bad_alloc, std::nothrow
#include <utility> // for std::move

namespace D3D11ImageView
{
    namespace
    {
        // 메뉴의 확대·축소 한 번은 마우스 휠 한 칸과 같다.
        constexpr double ZoomStep = 1.15;
        constexpr UINT_PTR InspectorTimer = 0x4950;
    }

    // --- 입력 · 팬 상태 --- //
    void ImageView_Impl::StopPan() noexcept
    {
        m_pan.Reset();

        if (m_window && GetCapture() == m_window)
        {
            ReleaseCapture();
        }
    }

    void ImageView_Impl::CancelInteraction() noexcept
    {
        CloseMenu();
        ReleaseEditCapture();

        if (m_roiInput.m_mode != ROIEditMode::Select && SUCCEEDED(CheckReady()))
        {
            RenderCommand cancel(RenderCommand::Type::EditROI);
            cancel.Motion().m_action = EditAction::Cancel;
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

        RenderCommand command(RenderCommand::Type::StopAnimation);

        const HRESULT result = PostRenderCommand(std::move(command));
        if (FAILED(result))
        {
            m_lastResult = result;
        }
    }

    void ImageView_Impl::UpdatePan(POINT current)
    {
        if (!m_pan.IsActive())
        {
            return;
        }

        // 한 번 임계값을 넘으면 시작점으로 돌아와도 클릭으로 바꾸지 않는다.
        if (m_pan.m_state == PanInput::State::Pressed)
        {
            const UINT dpi = GetDpiForWindow(m_window);

            if (std::abs(current.x - m_pan.m_lastPosition.x) < GetSystemMetricsForDpi(SM_CXDRAG, dpi) &&
                std::abs(current.y - m_pan.m_lastPosition.y) < GetSystemMetricsForDpi(SM_CYDRAG, dpi))
            {
                return;
            }

            m_pan.m_state = PanInput::State::Dragging;
        }

        const Point2D delta{static_cast<double>(current.x) - m_pan.m_lastPosition.x,
            static_cast<double>(current.y) - m_pan.m_lastPosition.y};

        m_pan.m_lastPosition = current;

        m_pan.m_velocity.AddSample({static_cast<double>(current.x), static_cast<double>(current.y)});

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

    // --- 포인터 표시 · 컨텍스트 메뉴 --- //
    Point2D ImageView_Impl::TrackPointer(POINT cursor) const noexcept
    {
        // 캡처 중에는 창 밖에서도 이동 메시지가 들어온다.
        RECT bounds{};

        if (!GetClientRect(m_window, &bounds) || !PtInRect(&bounds, cursor))
        {
            return {-1, -1};
        }

        TRACKMOUSEEVENT tracking{sizeof(TRACKMOUSEEVENT), TME_LEAVE, m_window, 0};
        TrackMouseEvent(&tracking);

        return {static_cast<double>(cursor.x), static_cast<double>(cursor.y)};
    }

    void ImageView_Impl::UpdateInspector(Point2D point)
    {
        if (point.m_x == m_pointer.m_inspectorPoint.m_x && point.m_y == m_pointer.m_inspectorPoint.m_y)
        {
            return;
        }

        RenderCommand command(RenderCommand::Type::Inspector);
        command.Motion().m_point = point;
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
        else if (m_pointer.m_inspectorPoint.m_x < 0)
        {
            // 포커스가 호스트에 있으면 Shift 해제 메시지를 받지 못한다.
            if (GetFocus() != m_window)
            {
                SetTimer(m_window, InspectorTimer, 50, nullptr);
            }
        }

        m_pointer.m_inspectorPoint = point;
    }

    void ImageView_Impl::UpdateCrosshair(Point2D point)
    {
        if (!m_pointer.m_crosshairEnabled)
        {
            return;
        }

        if (point.m_x == m_pointer.m_crosshairPoint.m_x && point.m_y == m_pointer.m_crosshairPoint.m_y)
        {
            return;
        }

        const HRESULT result = PostCrosshair(point, m_pointer.m_crosshairColor);

        if (FAILED(result))
        {
            m_lastResult = result;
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

        const Point2D position{static_cast<double>(point.x), static_cast<double>(point.y)};

        for (auto& entry : m_menu.m_layout.m_entries)
        {
            if (entry.m_command == UI::Command::Crosshair)
            {
                entry.m_checked = m_pointer.m_crosshairEnabled;
            }
        }

        m_menu.m_layout.Arrange(
            position,
            static_cast<float>(bounds.right),
            static_cast<float>(bounds.bottom),
            static_cast<float>(dpi) / 96.0f);

        m_menu.m_anchor = position;
        m_menu.SetOpen(true);
        PostMenu(UI::MenuAction::Open, -1, position);
    }

    void ImageView_Impl::CloseMenu()
    {
        if (!m_menu.m_open)
        {
            return;
        }

        // ReleaseCapture에서 WM_CAPTURECHANGED가 동기적으로 재진입한다.
        m_menu.SetOpen(false);
        PostMenu(UI::MenuAction::Close);

        if (m_window && GetCapture() == m_window)
        {
            ReleaseCapture();
        }
    }

    void ImageView_Impl::ActivateMenuItem()
    {
        const auto& entry = m_menu.m_layout.m_entries[m_menu.m_hover];
        const auto command = entry.m_command;
        const auto anchor = m_menu.m_anchor;

        if (entry.m_afterSelect == UI::AfterSelect::KeepOpen)
        {
            // 우클릭 기준점과 캡처는 유지하고 눌림 표시만 해제한다.
            m_menu.m_pressed = -1;
            PostMenu(UI::MenuAction::Release, m_menu.m_hover);
        }
        else
        {
            // 캡처 해제 중 재진입할 수 있어 호출 정보를 먼저 보관한다.
            const UINT id = entry.m_id;
            const auto callback = m_menu.m_callback;
            void* userData = m_menu.m_userData;
            CloseMenu();

            if (command == UI::Command::Custom)
            {
                if (id && callback)
                {
                    callback(userData, id);
                }

                return;
            }
        }

        ExecuteMenuCommand(command, anchor);
    }

    void ImageView_Impl::ExecuteMenuCommand(UI::Command command, Point2D anchor)
    {
        HRESULT result = S_OK;

        switch (command)
        {
        case UI::Command::Open:
        case UI::Command::Save:
            result = command == UI::Command::Open ? ShowOpenImageDialog() : ShowSaveImageDialog();
            if (m_viewState == ViewState::Running)
            {
                m_fileUI.m_lastResult = result;
            }

            return;

        case UI::Command::ZoomIn:
            result = ZoomAt(anchor, ZoomStep);
            break;

        case UI::Command::ZoomOut:
            result = ZoomAt(anchor, 1.0 / ZoomStep);
            break;

        case UI::Command::ActualSize:
            result = ActualSize();
            break;

        case UI::Command::FitImage:
            result = FitImage();
            break;

        case UI::Command::Crosshair:
            result = SetCrosshairEnabled(!m_pointer.m_crosshairEnabled);
            break;

        case UI::Command::Separator:
        case UI::Command::Custom:
            return;
        }

        if (FAILED(result))
        {
            m_lastResult = result;
        }
    }

    void ImageView_Impl::PostMenu(UI::MenuAction action, int index, Point2D point)
    {
        RenderCommand command(RenderCommand::Type::MenuInput);
        auto& overlay = command.Overlay();
        // 열기 명령만 목록을 소유한다. 콜백과 사용자 포인터는 UI 스레드에 남긴다.
        if (action == UI::MenuAction::Open)
        {
            overlay.m_layout.reset(new (std::nothrow) UI::MenuLayout(m_menu.m_layout));

            if (!overlay.m_layout)
            {
                m_lastResult = E_OUTOFMEMORY;
                m_menu.SetOpen(false);
                StopPan();

                return;
            }
        }

        overlay.m_action = action;
        overlay.m_index = index;
        overlay.m_point = point;
        const HRESULT result = PostRenderCommand(std::move(command));

        if (FAILED(result))
        {
            m_lastResult = result;
            m_menu.SetOpen(false);
            StopPan();
        }
    }

    Point2D ImageView_Impl::MenuPoint(LPARAM location) noexcept
    {
        return {static_cast<double>(GET_X_LPARAM(location)), static_cast<double>(GET_Y_LPARAM(location))};
    }

    void ImageView_Impl::HandleMenuKey(WPARAM key)
    {
        if (key == VK_RETURN && m_menu.m_hover >= 0)
        {
            ActivateMenuItem();
        }
        else if (key == VK_ESCAPE || key == VK_RETURN)
        {
            CloseMenu();
        }
        else if (key == VK_UP || key == VK_DOWN)
        {
            m_menu.m_pressed = -1;
            m_menu.m_hover = m_menu.m_layout.Next(m_menu.m_hover, key == VK_UP ? -1 : 1);
            PostMenu(UI::MenuAction::Focus, m_menu.m_hover);
        }
    }

    // --- 윈도우 수명 · 메시지 진입점 --- //
    LRESULT ImageView_Impl::HandleMessage(UINT message, WPARAM wParam, LPARAM lParam)
    {
        if (m_viewState == ViewState::Closing || m_viewState == ViewState::Closed)
        {
            return DefWindowProcW(m_window, message, wParam, lParam);
        }

        // 표시 전용 창은 기본 확대·이동·선택을 처리하지 않는다.
        if (!m_inputEnabled && ((message >= WM_MOUSEFIRST && message <= WM_MOUSELAST) || message == WM_KEYDOWN))
        {
            return DefWindowProcW(m_window, message, wParam, lParam);
        }

        switch (message)
        {
        case WM_PAINT:
            return OnPaint();
        case WM_SIZE:
            return OnSize();
        case WM_DPICHANGED_AFTERPARENT:
            return OnDpiChangedAfterParent();
        case WM_WINDOWPOSCHANGED:
            return OnWindowPosChanged(wParam, lParam);
        case WM_LBUTTONDOWN:
            return OnLButtonDown(lParam);
        case WM_LBUTTONUP:
            return OnLButtonUp(lParam);
        case WM_LBUTTONDBLCLK:
            return OnLButtonDown(lParam, true);
        case WM_MBUTTONDOWN:
            return OnMButtonDown(wParam, lParam);
        case WM_RBUTTONDBLCLK:
        case WM_RBUTTONDOWN:
            return OnRButtonDown(lParam);
        case WM_MOUSELEAVE:
            return OnMouseLeave();
        case WM_MOUSEMOVE:
            return OnMouseMove(wParam, lParam);
        case WM_RBUTTONUP:
            return OnRButtonUp(lParam);
        case WM_CAPTURECHANGED:
            return OnCaptureChanged();
        case WM_CANCELMODE:
            return OnCancelMode(wParam, lParam);
        case WM_KILLFOCUS:
            return OnKillFocus(wParam, lParam);
        case WM_SHOWWINDOW:
            return OnShowWindow(wParam, lParam);
        case WM_MOUSEWHEEL:
            return OnMouseWheel(wParam, lParam);
        case WM_KEYDOWN:
            return OnKeyDown(wParam, lParam);
        case WM_KEYUP:
            return OnKeyUp(wParam, lParam);
        case FileCompleted:
            return FinishFile(wParam);
        case WM_TIMER:
            return OnTimer(wParam, lParam);
        case WM_ERASEBKGND:
            return OnEraseBkgnd();
        case WM_DESTROY:
            return OnDestroy();
        default:
            if (m_menu.m_open && message >= WM_MOUSEFIRST && message <= WM_MOUSELAST)
            {
                return 0;
            }

            return DefWindowProcW(m_window, message, wParam, lParam);
        }
    }

    LRESULT CALLBACK ImageView_Impl::WindowProc(
        HWND window,
        UINT message,
        WPARAM wParam,
        LPARAM lParam) noexcept
    {
        auto* self = reinterpret_cast<ImageView_Impl*>(GetWindowLongPtrW(window, GWLP_USERDATA));

        if (message == WM_NCCREATE)
        {
            self = static_cast<ImageView_Impl*>(reinterpret_cast<CREATESTRUCTW*>(lParam)->lpCreateParams);

            SetLastError(ERROR_SUCCESS);

            if (!SetWindowLongPtrW(window, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(self)) &&
                GetLastError() != ERROR_SUCCESS)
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

        RenderCommand command(RenderCommand::Type::Resize);
        auto& size = command.Control();
        size.m_width = static_cast<UINT>(bounds.right);
        size.m_height = static_cast<UINT>(bounds.bottom);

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

    LRESULT ImageView_Impl::OnEditMouse(EditAction action, LPARAM lParam)
    {
        if (FAILED(CheckReady()) || (m_pan.IsActive() && action != EditAction::Leave) ||
            (m_roiInput.m_mode == ROIEditMode::Select && action != EditAction::Hover && action != EditAction::Leave) ||
            (action == EditAction::Up && !m_roiInput.m_captured))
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

            m_roiInput.m_captured = true;
        }

        RenderCommand command(RenderCommand::Type::EditROI);
        auto& motion = command.Motion();
        motion.m_action = action;
        motion.m_point = {static_cast<double>(GET_X_LPARAM(lParam)), static_cast<double>(GET_Y_LPARAM(lParam))};
        motion.m_dpiScale = static_cast<double>(dpi) / 96.0;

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

    void ImageView_Impl::ReleaseEditCapture() noexcept
    {
        if (!m_roiInput.m_captured)
        {
            return;
        }

        m_roiInput.m_captured = false;

        if (GetCapture() == m_window)
        {
            ReleaseCapture();
        }
    }

    LRESULT ImageView_Impl::OnLButtonDown(LPARAM lParam, bool doubleClick)
    {
        if (m_menu.m_open)
        {
            const auto point = MenuPoint(lParam);

            if (!m_menu.m_layout.Contains(point))
            {
                CloseMenu();
            }
            else
            {
                m_menu.m_pressed = m_menu.m_hover = m_menu.m_layout.HitTest(point);
                PostMenu(UI::MenuAction::Press, m_menu.m_pressed);
            }

            return 0;
        }

        if (doubleClick && m_roiInput.m_mode != ROIEditMode::Select)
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

        if (m_roiInput.m_mode != ROIEditMode::Select)
        {
            return OnEditMouse(EditAction::Down, lParam);
        }

        const UINT dpi = GetDpiForWindow(m_window);

        if (dpi == 0)
        {
            m_lastResult = E_FAIL;

            return 0;
        }

        RenderCommand command(RenderCommand::Type::SelectROIAt);
        auto& motion = command.Motion();
        motion.m_point = {static_cast<double>(GET_X_LPARAM(lParam)), static_cast<double>(GET_Y_LPARAM(lParam))};
        motion.m_dpiScale = static_cast<double>(dpi) / 96.0;

        const HRESULT result = PostRenderCommand(std::move(command));

        if (FAILED(result))
        {
            m_lastResult = result;
        }

        return 0;
    }

    LRESULT ImageView_Impl::OnLButtonUp(LPARAM lParam)
    {
        if (!m_menu.m_open)
        {
            return OnEditMouse(EditAction::Up, lParam);
        }

        m_menu.m_hover = m_menu.m_layout.HitTest(MenuPoint(lParam));

        if (m_menu.m_hover >= 0 && m_menu.m_hover == m_menu.m_pressed)
        {
            ActivateMenuItem();
        }
        else
        {
            m_menu.m_pressed = -1;
            PostMenu(UI::MenuAction::Release, m_menu.m_hover);
        }

        return 0;
    }

    LRESULT ImageView_Impl::OnMButtonDown(WPARAM wParam, LPARAM lParam)
    {
        if (!m_menu.m_open)
        {
            return DefWindowProcW(m_window, WM_MBUTTONDOWN, wParam, lParam);
        }

        CloseMenu();

        return 0;
    }

    LRESULT ImageView_Impl::OnMouseLeave()
    {
        UpdateInspector({-1, -1});
        UpdateCrosshair({-1, -1});

        if (m_menu.m_open)
        {
            m_menu.m_hover = -1;
            PostMenu(UI::MenuAction::Hover);

            return 0;
        }

        return OnEditMouse(EditAction::Leave, 0);
    }

    LRESULT ImageView_Impl::OnRButtonDown(LPARAM lParam)
    {
        if (m_menu.m_open)
        {
            CloseMenu();

            return 0;
        }

        if (m_roiInput.m_captured)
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

        RenderCommand command(RenderCommand::Type::StopAnimation);

        const HRESULT result = PostRenderCommand(std::move(command));
        if (FAILED(result))
        {
            m_lastResult = result;
            StopPan();

            return 0;
        }

        m_pan.Reset();
        m_pan.m_state = PanInput::State::Pressed;
        m_pan.m_lastPosition = {GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam)};
        m_pan.m_velocity.AddSample(
            {static_cast<double>(m_pan.m_lastPosition.x), static_cast<double>(m_pan.m_lastPosition.y)});

        return 0;
    }

    LRESULT ImageView_Impl::OnMouseMove(WPARAM wParam, LPARAM lParam)
    {
        const POINT cursor{GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam)};
        const auto point = TrackPointer(cursor);
        UpdateInspector((wParam & MK_SHIFT) ? point : Point2D{-1, -1});
        UpdateCrosshair(point);

        if (m_menu.m_open)
        {
            const int hit = m_menu.m_layout.HitTest(point);

            if (hit != m_menu.m_hover)
            {
                m_menu.m_hover = hit;
                PostMenu(UI::MenuAction::Hover, hit);
            }

            return 0;
        }

        if (!m_pan.IsActive())
        {
            const auto action = m_roiInput.m_captured ? EditAction::Move : EditAction::Hover;

            return OnEditMouse(action, lParam);
        }

        if (GetCapture() != m_window || !(wParam & MK_RBUTTON))
        {
            StopPan();
        }
        else
        {
            UpdatePan(cursor);
        }

        return 0;
    }

    LRESULT ImageView_Impl::OnRButtonUp(LPARAM lParam)
    {
        if (m_menu.m_open)
        {
            return 0;
        }

        if (FAILED(CheckReady()) || !m_pan.IsActive() || GetCapture() != m_window)
        {
            StopPan();

            return 0;
        }

        UpdatePan({GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam)});

        // 마지막 이동 명령 전달에 실패했다면 관성을 시작하지 않는다.
        if (!m_pan.IsActive())
        {
            return 0;
        }

        if (m_pan.m_state == PanInput::State::Pressed)
        {
            if (!m_menu.m_enabled)
            {
                StopPan();

                return 0;
            }

            // 팬의 캡처를 그대로 메뉴에 넘겨 창 밖 클릭까지 받는다.
            m_pan.Reset();
            OpenMenu({GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam)});

            return 0;
        }

        const Point2D velocity = m_pan.m_velocity.GetVelocity();
        StopPan();

        RenderCommand command(RenderCommand::Type::StartPanInertia);
        command.Motion().m_point = velocity;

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

        if (m_roiInput.m_captured || m_pan.IsActive())
        {
            // 캡처는 이미 다른 창으로 넘어갔으므로 다시 해제하지 않는다.
            m_roiInput.m_captured = false;
            CancelInteraction();
        }

        return 0;
    }

    LRESULT ImageView_Impl::OnMouseWheel(WPARAM wParam, LPARAM lParam)
    {
        if (m_menu.m_open)
        {
            return 0;
        }

        if (m_roiInput.m_captured)
        {
            return 0;
        }

        if (FAILED(CheckReady()))
        {
            return 0;
        }

        POINT point{GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam)};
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

        const double wheelSteps = static_cast<double>(GET_WHEEL_DELTA_WPARAM(wParam)) / WHEEL_DELTA;

        const double factor = std::pow(ZoomStep, wheelSteps);

        const HRESULT result = ZoomAt({static_cast<double>(point.x), static_cast<double>(point.y)}, factor);

        if (FAILED(result))
        {
            m_lastResult = result;
        }

        return 0;
    }

    LRESULT ImageView_Impl::OnCancelMode(WPARAM wParam, LPARAM lParam)
    {
        UpdateInspector({-1, -1});

        CancelInteraction();

        return DefWindowProcW(m_window, WM_CANCELMODE, wParam, lParam);
    }

    LRESULT ImageView_Impl::OnKillFocus(WPARAM wParam, LPARAM lParam)
    {
        UpdateInspector({-1, -1});

        CancelInteraction();

        return DefWindowProcW(m_window, WM_KILLFOCUS, wParam, lParam);
    }

    LRESULT ImageView_Impl::OnShowWindow(WPARAM wParam, LPARAM lParam)
    {
        if (!wParam)
        {
            UpdateInspector({-1, -1});
            CancelInteraction();
        }
        else if (m_viewState == ViewState::Running)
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
            const bool inside =
                GetCursorPos(&cursor) && WindowFromPoint(cursor) == m_window && ScreenToClient(m_window, &cursor);
            UpdateInspector(inside ? TrackPointer(cursor) : Point2D{-1, -1});
        }

        if (m_menu.m_open)
        {
            HandleMenuKey(wParam);

            return 0;
        }

        if ((wParam == 'O' || wParam == 'S') && (GetKeyState(VK_CONTROL) & 0x8000))
        {
            if (!(lParam & (static_cast<LPARAM>(1) << 30)))
            {
                const HRESULT result = wParam == 'O' ? ShowOpenImageDialog() : ShowSaveImageDialog();

                if (m_viewState == ViewState::Running)
                {
                    m_fileUI.m_lastResult = result;
                }
            }

            return 0;
        }

        if (m_pan.IsActive() && wParam == VK_ESCAPE)
        {
            CancelInteraction();

            return 0;
        }

        if (FAILED(CheckReady()))
        {
            return DefWindowProcW(m_window, WM_KEYDOWN, wParam, lParam);
        }

        HRESULT result = S_OK;

        if (m_roiInput.m_mode != ROIEditMode::Select && !(lParam & (static_cast<LPARAM>(1) << 30)))
        {
            if (wParam == VK_ESCAPE || wParam == VK_DELETE)
            {
                ReleaseEditCapture();

                RenderCommand edit(RenderCommand::Type::EditROI);
                edit.Motion().m_action = wParam == VK_ESCAPE ? EditAction::Cancel : EditAction::Delete;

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

            RenderCommand command(RenderCommand::Type::ToggleImageVisible);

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
            UpdateInspector({-1, -1});
        }

        return DefWindowProcW(m_window, WM_KEYUP, wParam, lParam);
    }

    LRESULT ImageView_Impl::OnTimer(WPARAM wParam, LPARAM lParam)
    {
        if (wParam == FileTimer)
        {
            return FinishFile(m_fileUI.m_serial);
        }

        if (wParam != InspectorTimer)
        {
            return DefWindowProcW(m_window, WM_TIMER, wParam, lParam);
        }

        if (!(GetAsyncKeyState(VK_SHIFT) & 0x8000))
        {
            UpdateInspector({-1, -1});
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
