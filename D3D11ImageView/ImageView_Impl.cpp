#include "ImageView_Impl.h"

#include <cstdint> // for std::uint8_t
#include <memory>  // for std::unique_ptr
#include <span>    // for std::span
#include <utility> // for std::move

namespace D3D11ImageView
{
    HRESULT ImageView_Impl::CheckThread() const noexcept
    {
        return GetCurrentThreadId() == m_threadId ? S_OK : RPC_E_WRONG_THREAD;
    }

    HRESULT ImageView_Impl::CheckReady() const noexcept
    {
        const HRESULT result = CheckThread();

        if (FAILED(result))
        {
            return result;
        }

        return m_ready && !m_rendering ? S_OK : E_UNEXPECTED;
    }

    void CALLBACK ImageView_Impl::FrameReady(PTP_CALLBACK_INSTANCE, void* context, PTP_WAIT, TP_WAIT_RESULT result) noexcept
    {
        auto& self = *static_cast<ImageView_Impl*>(context);

        // 창 핸들은 대기 해제와 콜백 종료를 확인한 뒤에만 변경한다.
        // 이 콜백은 엔진이나 UI 상태를 수정하지 않고 알림만 전달한다.
        if (result != WAIT_OBJECT_0)
        {
            self.m_asyncResult.store(E_FAIL);
        }

        if (!PostMessageW(self.m_window, UM_FRAME_READY_MESSAGE, 0, 0))
        {
            self.m_asyncResult.store(HRESULT_FROM_WIN32(GetLastError()));
        }
    }

    void ImageView_Impl::RecordError(HRESULT result) noexcept
    {
        m_lastResult = result;

        CancelInteraction();

        m_requested = false;

        if (m_window)
        {
            KillTimer(m_window, OcclusionTimer);
        }
    }

    HRESULT ImageView_Impl::QueueRender() noexcept
    {
        m_requested = true;

        if (!InvalidateRect(m_window, nullptr, FALSE))
        {
            const HRESULT result = HRESULT_FROM_WIN32(GetLastError());
            RecordError(result);

            return result;
        }

        return S_OK;
    }

    HRESULT ImageView_Impl::PumpFrame()
    {
        if (!m_ready || m_rendering)
        {
            return S_OK;
        }

        const HRESULT asyncResult = m_asyncResult.exchange(S_OK);
        if (FAILED(asyncResult))
        {
            return asyncResult;
        }

        RECT bounds{};
        if (!GetClientRect(m_window, &bounds))
        {
            return HRESULT_FROM_WIN32(GetLastError());
        }

        if (!IsWindowVisible(m_window) ||
            IsIconic(GetAncestor(m_window, GA_ROOT)) ||
            bounds.right <= 0 ||
            bounds.bottom <= 0)
        {
            m_clockRunning = false;

            return S_OK;
        }

        if (m_occluded)
        {
            m_clockRunning = false;

            if (GetTickCount64() < m_nextOcclusionCheck)
            {
                return S_OK;
            }

            const HRESULT result = m_engine.TestPresent();
            if (result == DXGI_STATUS_OCCLUDED)
            {
                m_nextOcclusionCheck = GetTickCount64() + OcclusionInterval;

                return S_OK;
            }

            if (FAILED(result))
            {
                return result;
            }

            m_occluded = false;
            KillTimer(m_window, OcclusionTimer);
            m_requested = true;
        }

        if (!m_requested)
        {
            m_clockRunning = false;

            return S_OK;
        }

        if (!m_clockRunning)
        {
            m_clock.Reset();
            m_clockRunning = true;
        }

        if (!m_frameReady)
        {
            if (m_waitArmed)
            {
                return S_OK;
            }

            const HANDLE handle = m_engine.GetFrameLatencyWaitableObject();
            const DWORD status = WaitForSingleObject(handle, 0);
            if (status == WAIT_TIMEOUT)
            {
                m_waitArmed = true;
                SetThreadpoolWait(m_frameWait, handle, nullptr);

                return S_OK;
            }

            if (status != WAIT_OBJECT_0)
            {
                return status == WAIT_FAILED ? HRESULT_FROM_WIN32(GetLastError()) : E_FAIL;
            }

            m_frameReady = true;
        }

        m_requested = false;
        m_frameReady = false;

        const bool animate = m_engine.Update(m_clock.Tick());

        m_rendering = true;

        const HRESULT result = m_engine.Render();

        m_rendering = false;

        if (FAILED(result))
        {
            return result;
        }

        m_lastResult = S_OK;
        if (result == DXGI_STATUS_OCCLUDED)
        {
            m_occluded = true;
            m_requested = true;
            m_clockRunning = false;
            m_nextOcclusionCheck = GetTickCount64() + OcclusionInterval;
            if (!SetTimer(m_window, OcclusionTimer, OcclusionInterval, nullptr))
            {
                return HRESULT_FROM_WIN32(GetLastError());
            }

            return S_OK;
        }

        m_clockRunning = animate;
        if (animate)
        {
            return QueueRender();
        }

        return S_OK;
    }

    

    HRESULT ImageView_Impl::RequestRender() noexcept
    {
        const HRESULT result = CheckReady();
       
        if (FAILED(result))
        {
            return result;
        }

        m_lastResult = S_OK;

        return QueueRender();
    }

    HRESULT ImageView_Impl::SetImageBGRA8(UINT width, UINT height, UINT stride, std::span<const std::uint8_t> pixels)
    {
        HRESULT result = CheckReady();
       
        if (FAILED(result))
        {
            return result;
        }

        result = m_engine.SetImageBGRA8(width, height, stride, pixels);

        return FAILED(result) ? result : RequestRender();
    }

    HRESULT ImageView_Impl::SetImageGray8(UINT width, UINT height, UINT stride, std::span<const std::uint8_t> pixels)
    {
        HRESULT result = CheckReady();
       
        if (FAILED(result))
        {
            return result;
        }

        result = m_engine.SetImageGray8(width, height, stride, pixels);

        return FAILED(result) ? result : RequestRender();
    }

    HRESULT ImageView_Impl::AddLayer(std::unique_ptr<Layer> layer)
    {
        const HRESULT ready = CheckReady();
        
        if (FAILED(ready))
        {
            return ready;
        }

        m_rendering = true;
        const HRESULT result = m_engine.AddLayer(std::move(layer));
        m_rendering = false;

        return FAILED(result) ? result : RequestRender();
    }

    HRESULT ImageView_Impl::ClearImage() noexcept
    {
        const HRESULT result = CheckReady();
      
        if (FAILED(result))
        {
            return result;
        }

        m_engine.ClearImage();

        return RequestRender();
    }

    HRESULT ImageView_Impl::SetImageVisible(bool visible) noexcept
    {
        const HRESULT result = CheckReady();

        if (FAILED(result))
        {
            return result;
        }

        return m_engine.SetImageVisible(visible) ? RequestRender() : S_FALSE;
    }

    HRESULT ImageView_Impl::FitImage() noexcept
    {
        const HRESULT result = CheckReady();

        if (FAILED(result))
        {
            return result;
        }

        return m_engine.FitImage() ? RequestRender() : S_FALSE;
    }

    HRESULT ImageView_Impl::ActualSize() noexcept
    {
        const HRESULT result = CheckReady();

        if (FAILED(result))
        {
            return result;
        }

        return m_engine.ActualSize() ? RequestRender() : S_FALSE;
    }

    HRESULT ImageView_Impl::ZoomAt(Point2D viewPoint, double factor) noexcept
    {
        const HRESULT result = CheckReady();

        if (FAILED(result))
        {
            return result;
        }

        return m_engine.ZoomAt(viewPoint, factor) ? RequestRender() : S_FALSE;
    }

    HRESULT ImageView_Impl::PanBy(Point2D viewDelta) noexcept
    {
        const HRESULT result = CheckReady();
        
        if (FAILED(result))
        {
            return result;
        }

        return m_engine.PanBy(viewDelta) ? RequestRender() : S_FALSE;
    }

    HRESULT ImageView_Impl::SetZoomAnimationEnabled(bool enabled) noexcept
    {
        const HRESULT result = CheckThread();
        
        if (FAILED(result) || m_rendering)
        {
            return FAILED(result) ? result : E_UNEXPECTED;
        }

        m_engine.SetZoomAnimationEnabled(enabled);

        return m_ready ? RequestRender() : S_OK;
    }

    HRESULT ImageView_Impl::SetPanInertiaEnabled(bool enabled) noexcept
    {
        const HRESULT result = CheckThread();
       
        if (FAILED(result) || m_rendering)
        {
            return FAILED(result) ? result : E_UNEXPECTED;
        }

        m_engine.SetPanInertiaEnabled(enabled);

        return m_ready ? RequestRender() : S_OK;
    }

    HRESULT ImageView_Impl::GetLastResult() const noexcept
    {
        return m_lastResult;
    }

}
