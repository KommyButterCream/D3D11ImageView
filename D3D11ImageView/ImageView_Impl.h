#pragma once

#include "Camera.h"
#include "Layer.h"
#include "Engine.h"
#include "FrameClock.h"
#include "PanVelocity.h"

#include <atomic>  // for std::atomic
#include <cstdint> // for std::uint8_t
#include <memory>  // for std::unique_ptr
#include <span>    // for std::span

namespace D3D11ImageView
{
    // DLL 내부 클래스다. 상태와 자원 수명은 이 클래스에서만 관리한다.
    class ImageView_Impl
    {
    public:
        ImageView_Impl() = default;
        ~ImageView_Impl() noexcept;

        ImageView_Impl(const ImageView_Impl&) = delete;
        ImageView_Impl& operator=(const ImageView_Impl&) = delete;
        ImageView_Impl(ImageView_Impl&&) = delete;
        ImageView_Impl& operator=(ImageView_Impl&&) = delete;

        [[nodiscard]] HRESULT Create(HWND parent, const RECT& bounds);
        HRESULT Destroy() noexcept;
        HRESULT SetBounds(const RECT& bounds) noexcept;
        [[nodiscard]] HWND GetWindow() const noexcept;
        [[nodiscard]] HRESULT GetLastResult() const noexcept;
        HRESULT SetImageBGRA8(UINT width, UINT height, UINT stride, std::span<const std::uint8_t> pixels);
        HRESULT SetImageGray8(UINT width, UINT height, UINT stride, std::span<const std::uint8_t> pixels);
        HRESULT ClearImage() noexcept;
        [[nodiscard]] HRESULT AddLayer(std::unique_ptr<Layer> layer);
        HRESULT SetImageVisible(bool visible) noexcept;
        HRESULT FitImage() noexcept;
        HRESULT ActualSize() noexcept;
        HRESULT ZoomAt(Point2D viewPoint, double factor) noexcept;
        HRESULT PanBy(Point2D viewDelta) noexcept;
        HRESULT SetZoomAnimationEnabled(bool enabled) noexcept;
        HRESULT SetPanInertiaEnabled(bool enabled) noexcept;
        HRESULT RequestRender() noexcept;

    private:
        static constexpr UINT UM_FRAME_READY_MESSAGE = WM_APP + 0x2D1;
        static constexpr UINT_PTR OcclusionTimer = 1;
        static constexpr UINT OcclusionInterval = 100;
        static inline const wchar_t ModuleAnchor = L'V';

        Engine m_engine;
        HWND m_window = nullptr;
        HMODULE m_module = nullptr;
        ATOM m_classAtom = 0;
        wchar_t m_className[96]{};
        DWORD m_threadId = GetCurrentThreadId();
        PTP_WAIT m_frameWait = nullptr;
        std::atomic<HRESULT> m_asyncResult{ S_OK };
        HRESULT m_lastResult = S_OK;
        bool m_ready = false; // 창·Engine·대기 객체 초기화가 끝나 사용 가능한가
        bool m_rendering = false;
        bool m_requested = false;
        bool m_waitArmed = false;
        bool m_frameReady = false;
        bool m_clockRunning = false;
        bool m_occluded = false;
        bool m_panning = false;
        ULONGLONG m_nextOcclusionCheck = 0;
        POINT m_lastMousePosition{};
        FrameClock m_clock;
        PanVelocity m_panVelocity;

        HRESULT CheckThread() const noexcept;
        HRESULT CheckReady() const noexcept;
        static void CALLBACK FrameReady(PTP_CALLBACK_INSTANCE, void* context, PTP_WAIT, TP_WAIT_RESULT result) noexcept;
        void StopPan() noexcept;
        void CancelInteraction() noexcept;
        void RecordError(HRESULT result) noexcept;
        HRESULT QueueRender() noexcept;
        void CleanupWindow() noexcept;
        HRESULT ReleaseClass() noexcept;
        static bool ValidBounds(const RECT& bounds, bool allowEmpty) noexcept;
        HRESULT PumpFrame();
        void UpdatePan(POINT current);
        LRESULT HandleMessage(UINT message, WPARAM wParam, LPARAM lParam);
        static LRESULT CALLBACK WindowProc(HWND window, UINT message, WPARAM wParam, LPARAM lParam) noexcept;

        // 메시지별 처리는 WMHandler.cpp에 모은다.
        LRESULT OnPaint();
        LRESULT OnFrameReady();
        LRESULT OnTimer(WPARAM wParam, LPARAM lParam);
        LRESULT OnSize();
        LRESULT OnLButtonDown();
        LRESULT OnRButtonDown(LPARAM lParam);
        LRESULT OnMouseMove(WPARAM wParam, LPARAM lParam);
        LRESULT OnRButtonUp(LPARAM lParam);
        LRESULT OnCaptureChanged();
        LRESULT OnMouseWheel(WPARAM wParam, LPARAM lParam);
        LRESULT OnCancelMode(WPARAM wParam, LPARAM lParam);
        LRESULT OnKillFocus(WPARAM wParam, LPARAM lParam);
        LRESULT OnShowWindow(WPARAM wParam, LPARAM lParam);
        LRESULT OnKeyDown(WPARAM wParam, LPARAM lParam);
        LRESULT OnEraseBkgnd();
        LRESULT OnDestroy();
    };
}
