#include "ImageView_Impl.h"

#include <windowsx.h> // for GET_X_LPARAM, GET_Y_LPARAM, GET_WHEEL_DELTA_WPARAM
#include <cmath>      // for std::pow
#include <new>        // for std::bad_alloc

namespace D3D11ImageView
{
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
            self->m_rendering = false;
            self->RecordError(E_OUTOFMEMORY);
        }
        catch (...)
        {
            self->m_rendering = false;
            self->RecordError(E_FAIL);
        }

        return 0;
    }

    LRESULT ImageView_Impl::HandleMessage(UINT message, WPARAM wParam, LPARAM lParam)
    {
        switch (message)
        {
        case WM_PAINT: return OnPaint();
        case UM_FRAME_READY_MESSAGE: return OnFrameReady();
        case WM_TIMER: return OnTimer(wParam, lParam);
        case WM_SIZE: return OnSize();
        case WM_LBUTTONDOWN: return OnLButtonDown();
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

    LRESULT ImageView_Impl::OnPaint()
    {
        PAINTSTRUCT paint{};

        BeginPaint(m_window, &paint);
        EndPaint(m_window, &paint);

        m_requested = true;
        const HRESULT result = PumpFrame();
        if (FAILED(result))
        {
            RecordError(result);
        }

        return 0;
    }

    LRESULT ImageView_Impl::OnFrameReady()
    {
        m_waitArmed = false;
        m_frameReady = true;

        if (m_ready && m_requested)
        {
            QueueRender();
        }

        return 0;
    }

    LRESULT ImageView_Impl::OnTimer(WPARAM wParam, LPARAM lParam)
    {
        if (wParam == OcclusionTimer)
        {
            const HRESULT result = PumpFrame();
            if (FAILED(result))
            {
                RecordError(result);
            }

            return 0;
        }

        return DefWindowProcW(m_window, WM_TIMER, wParam, lParam);
    }

    LRESULT ImageView_Impl::OnSize()
    {
        if (m_ready && !m_rendering)
        {
            CancelInteraction();

            RECT rect{};
            if (!GetClientRect(m_window, &rect))
            {
                RecordError(HRESULT_FROM_WIN32(GetLastError()));
            }
            else if (rect.right > 0 && rect.bottom > 0)
            {
                const HRESULT result = m_engine.Resize(static_cast<UINT>(rect.right), static_cast<UINT>(rect.bottom));
                if (FAILED(result))
                {
                    RecordError(result);
                }

                else
                {
                    QueueRender();
                }
            }
        }

        return 0;
    }

    LRESULT ImageView_Impl::OnLButtonDown()
    {
        SetFocus(m_window);

        return 0;
    }

    LRESULT ImageView_Impl::OnRButtonDown(LPARAM lParam)
    {
        if (m_ready)
        {
            SetFocus(m_window);
            SetCapture(m_window);

            if (GetCapture() != m_window)
            {
                return 0;
            }

            m_engine.StopAnimation();
            m_clockRunning = false;
            m_lastMousePosition = {GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam)};
            m_panVelocity.Reset();
            m_panVelocity.AddSample( {static_cast<double>(m_lastMousePosition.x), static_cast<double>(m_lastMousePosition.y)});
            m_panning = true;
        }

        return 0;
    }

    LRESULT ImageView_Impl::OnMouseMove(WPARAM wParam, LPARAM lParam)
    {
        if (m_panning)
        {
            if (GetCapture() != m_window || !(wParam & MK_RBUTTON))
            {
                StopPan();
            }
            else
            {
                UpdatePan({GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam)});
            }
        }

        return 0;
    }

    LRESULT ImageView_Impl::OnRButtonUp(LPARAM lParam)
    {
        if (m_panning && GetCapture() == m_window)
        {
            UpdatePan({GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam)});
            const auto velocity = m_panVelocity.GetVelocity();
            StopPan();

            if (m_engine.StartPanInertia(velocity))
            {
                m_clockRunning = false;
                QueueRender();
            }
        }
        else
        {
            StopPan();
        }

        return 0;
    }

    LRESULT ImageView_Impl::OnCaptureChanged()
    {
        if (m_panning)
        {
            CancelInteraction();
        }

        return 0;
    }

    LRESULT ImageView_Impl::OnMouseWheel(WPARAM wParam, LPARAM lParam)
    {
        if (m_ready)
        {
            POINT point{GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam)};
            RECT bounds{};

            if (!ScreenToClient(m_window, &point) || !GetClientRect(m_window, &bounds))
            {
                return 0;
            }

			if (PtInRect(&bounds, point) &&
				m_engine.ZoomAt(
					{ static_cast<double>(point.x), static_cast<double>(point.y) },
					std::pow(1.15, static_cast<double>(GET_WHEEL_DELTA_WPARAM(wParam)) / WHEEL_DELTA)))
			{
				QueueRender();
			}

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
        if (m_ready)
        {
            bool changed = false;

            if (wParam == 'F')
            {
                changed = m_engine.FitImage();
            }
            else if (wParam == '1' || wParam == VK_NUMPAD1)
            {
                changed = m_engine.ActualSize();
            }
            else if (wParam == 'V')
            {
                if (!(lParam & (static_cast<LPARAM>(1) << 30)))
                {
                    changed = m_engine.SetImageVisible(!m_engine.IsImageVisible());
                }
            }
            else
            {
                return DefWindowProcW(m_window, WM_KEYDOWN, wParam, lParam);
            }

            if (changed)
            {
                QueueRender();
            }

            return 0;
        }

        return DefWindowProcW(m_window, WM_KEYDOWN, wParam, lParam);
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
        StopPan();

        m_engine.StopAnimation();

        m_clockRunning = false;
    }

    void ImageView_Impl::UpdatePan(POINT current)
    {
        const Point2D delta{static_cast<double>(current.x) - m_lastMousePosition.x,
                            static_cast<double>(current.y) - m_lastMousePosition.y};

        m_lastMousePosition = current;

        m_panVelocity.AddSample({static_cast<double>(current.x), static_cast<double>(current.y)});

        if (m_engine.PanBy(delta))
        {
            QueueRender();
        }
    }
}
