#pragma once

#include <d3d11.h>    // for ID3D11Texture2D
#include <wrl/client.h> // for Microsoft::WRL::ComPtr

#include "Camera.h"
#include "Layer.h"
#include "Engine.h"
#include "PanVelocity.h"
#include "UniqueHandle.h"

#include <atomic>  // for std::atomic
#include <cstdint> // for std::uint8_t
#include <memory>  // for std::unique_ptr
#include <span>    // for std::span
#include <stop_token> // for std::stop_token
#include <thread>     // for std::jthread
#include <mutex>  // for std::mutex
#include <vector> // for std::vector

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

        HRESULT SetImageTexture(ID3D11Texture2D* texture);
        HRESULT SetImageSharedTexture(HANDLE sharedHandle, UINT64 acquireKey, UINT64 releaseKey);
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
        static inline const wchar_t ModuleAnchor = L'V';
        static constexpr UINT InitialCommandCapacity = 256;

        struct RenderCommand
        {
            enum class Type
            {
                Resize,
                FitImage,
                ActualSize,
                ZoomAt,
                PanBy,
                StartPanInertia,
                StopAnimation,
                SetZoomAnimationEnabled,
                SetPanInertiaEnabled,
                SetImageBGRA8,
                SetImageGray8,
                SetImageTexture,
                SetImageSharedTexture,
                ClearImage,
                SetImageVisible,
                ToggleImageVisible,
                AddLayer
            };

            Type type = Type::Resize;

            UINT width = 0;
            UINT height = 0;
            UINT stride = 0;

            Point2D viewPoint{};
            Point2D viewDelta{};
            Point2D velocity{};
            double factor = 1.0;
            bool enabled = false;

            // 호출자의 원본 메모리와 독립적으로 이미지 데이터를 보관한다.
            std::vector<std::uint8_t> pixels;

            // 비동기 명령이 원본 텍스처의 COM 참조를 유지한다. 픽셀 복사는 아니다.
            Microsoft::WRL::ComPtr<ID3D11Texture2D> texture;

            // 호출자의 NT 핸들을 복제한 뒤 명령이 소유한다.
            UniqueHandle sharedHandle;

            // 공유 텍스처에 접근할 차례와 다음 사용자에게 넘길 차례다.
            UINT64 acquireKey = 0;
            UINT64 releaseKey = 0;

            // 처리 전까지 명령이 레이어를 소유한다.
            std::unique_ptr<Layer> layer;
        };

    private:
        Engine m_engine;
        HWND m_window = nullptr;
        HMODULE m_module = nullptr;
        ATOM m_classAtom = 0;
        wchar_t m_className[96]{};
        DWORD m_threadId = GetCurrentThreadId();
        std::atomic<HRESULT> m_asyncResult{ S_OK };
        HRESULT m_lastResult = S_OK;
        bool m_ready = false; // 창·Engine·대기 객체 초기화가 끝나 사용 가능한가
        bool m_panning = false;
        POINT m_lastMousePosition{};
        PanVelocity m_panVelocity;

        // 창을 생성하기 전의 설정과 재생성 시 적용할 설정을 보관한다.
        bool m_zoomAnimationEnabled = true;
        bool m_panInertiaEnabled = true;

        // 명령 목록을 넣고 꺼내는 짧은 구간만 보호한다.
        std::mutex m_commandMutex;
        std::vector<RenderCommand> m_renderCommands;

        bool m_lifecycleBusy = false; // 시작·종료 대기 중 UI의 변경 API 재진입을 막는다.
        HANDLE m_renderWakeEvent = nullptr;  // 작업 도착과 종료 요청 시 렌더 스레드를 깨운다.
        std::jthread m_renderThread; // 사용하는 멤버보다 뒤에 선언하며, 실제 종료는 명시적으로 처리한다.

        HRESULT CheckThread() const noexcept;

        HRESULT PostRenderCommand(RenderCommand command) noexcept;
        HRESULT PostImageCommand(
            RenderCommand::Type type,
            UINT width,
            UINT height,
            UINT stride,
            std::span<const std::uint8_t> pixels) noexcept;

        HRESULT ProcessRenderCommands(
            std::stop_token stopToken,
            std::vector<RenderCommand>& commands) noexcept;

        HRESULT StartRenderThread(HWND window);
        void StopRenderThread() noexcept;

        void RenderThreadMain(
            std::stop_token stopToken,
            HWND window,
            HANDLE initializationCompleted,
            HRESULT& initializationResult) noexcept;


        HRESULT CheckReady() const noexcept;
        void StopPan() noexcept;
        void CancelInteraction() noexcept;
        void RecordError(HRESULT result) noexcept;
        HRESULT QueueRender() noexcept;
        void CleanupWindow() noexcept;
        HRESULT ReleaseClass() noexcept;
        static bool ValidBounds(const RECT& bounds, bool allowEmpty) noexcept;
        void UpdatePan(POINT current);
        LRESULT HandleMessage(UINT message, WPARAM wParam, LPARAM lParam);
        static LRESULT CALLBACK WindowProc(HWND window, UINT message, WPARAM wParam, LPARAM lParam) noexcept;

        // 메시지별 처리는 WMHandler.cpp에 모은다.
        LRESULT OnPaint();
        LRESULT OnSize();
        LRESULT OnWindowPosChanged(WPARAM wParam, LPARAM lParam);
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
