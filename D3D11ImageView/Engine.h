#pragma once
#include "ImageData.h"
#include "ROI.h"

#include <d3d11.h> // for ID3D11Device, ID3D11DeviceContext, ID3D11Texture2D, ID3D11RenderTargetView, DXGI_FORMAT, HRESULT, UINT
#include <dxgi1_3.h>    // for IDXGISwapChain2
#include <d2d1_1.h> // for ID2D1Factory1, ID2D1Device, ID2D1DeviceContext, ID2D1Bitmap1
#include <dwrite.h> // for IDWriteFactory
#include <wrl/client.h> // for Microsoft::WRL::ComPtr

#include "Camera.h"
#include "Layer.h"
#include "TexturePoolTypes.h"
#include "ROITypes.h"

#include <memory> // for std::unique_ptr
#include <vector> // for std::vector
#include <cstdint> // for std::uint8_t, std::uint64_t
#include <optional> // for std::optional
#include <span>    // for std::span

namespace D3D11ImageView
{
    class ImageLayer;
    class ROILayer;
    class UILayer;
    namespace UI { enum class MenuAction; struct MenuLayout; }



    // DLL 내부 렌더러다. 외부 프로그램은 ImageView를 통해 사용한다.
	class Engine
	{
    public:
        Engine();
        ~Engine() noexcept;

        // 엔진의 GPU 자원과 상태를 다른 객체로 복제하거나 이전하지 않는다.
        Engine(const Engine&) = delete;
        Engine& operator=(const Engine&) = delete;
        Engine(Engine&&) = delete;
        Engine& operator=(Engine&&) = delete;

    public:
        HRESULT Initialize(HWND window);
        void Shutdown() noexcept;

        // 초기화 후, 첫 비동기 LOD 요청 전에 설정한다.
        [[nodiscard]] HRESULT SetLodWakeEvent(HANDLE wakeEvent) noexcept;

        [[nodiscard]] HRESULT CollectLodResults(bool& changed) noexcept;

        [[nodiscard]] bool HasPendingTileUploads() const noexcept;

        // 초기화하지 않은 레이어의 소유권을 전달한다. 실패해도 객체는 파괴된다.
        // 엔진과 같은 스레드에서, 레이어 콜백 밖에서 등록한다.
        // 성공 후 빌린 포인터는 Shutdown 또는 엔진 파괴 전까지만 유효하다.
        [[nodiscard]] HRESULT AddLayer(std::unique_ptr<Layer> layer);

        void SetInspector(Point2D point) noexcept;
        void SetCrosshair(Point2D point, D2D1_COLOR_F color) noexcept;
        void OpenContextMenu(Point2D position, const UI::MenuLayout* layout = nullptr) noexcept;
        void CloseContextMenu() noexcept;
        void MenuInput(UI::MenuAction action, int index) noexcept;

        // --- ROI 목록 관리 ---
        // 검증·복사가 완료된 데이터를 렌더 스레드에서 전달한다.
        [[nodiscard]] HRESULT AddROI(ROIInfo&& data) noexcept;
        [[nodiscard]] HRESULT UpdateROI(ROIInfo&& data) noexcept;
        [[nodiscard]] HRESULT RemoveROI(ROIId id) noexcept;
        [[nodiscard]] HRESULT ClearROIs() noexcept;
        [[nodiscard]] HRESULT SetSelectedROI(ROIId id) noexcept;
        [[nodiscard]] HRESULT GetSelectedROI(ROIId& id) const noexcept;
        HRESULT QueryROI(ROIQuery query, ROIId id, ROIVisitor visitor, void* user) noexcept;
        HRESULT SetROIEditMode(ROIEditMode mode) noexcept;
        HRESULT SetROIChangeCallback(ROIVisitor visitor, void* user) noexcept;
        HRESULT EditROI(EditAction action, Point2D point, double dpi) noexcept;
        [[nodiscard]] HRESULT SelectROIAt(Point2D viewPoint, double dpiScale) noexcept;

        // 반환값이 true이면 애니메이션을 위해 다음 프레임도 필요
        [[nodiscard]] bool Update(double deltaSeconds) noexcept;

        HRESULT Render();
        HRESULT TestPresent();
        HRESULT Resize(UINT width, UINT height);

        HRESULT SetImageTexture(ID3D11Texture2D* texture);
        HRESULT SetImageSharedTexture(HANDLE sharedHandle, UINT64 acquireKey, UINT64 releaseKey);
        HRESULT RegisterTexturePool(std::uint64_t poolGeneration, std::span<const TexturePoolSlot> slots, TextureHandleKind kind) noexcept;
        [[nodiscard]] FrameReturnInfo CopyTextureFrame(const SharedFrameId& frame) noexcept;
        [[nodiscard]] FrameReturnInfo DiscardTextureFrame(const SharedFrameId& frame, FrameReturnReason reason) noexcept;
        [[nodiscard]] HRESULT GetPoolSyncError() const noexcept;
        HRESULT UnregisterTexturePool(std::uint64_t poolGeneration) noexcept;

        void SetCpuLodBudgetBytes(std::optional<std::uint64_t> bytes) noexcept;
        HRESULT SetOwnedImage(ImageData image);
        [[nodiscard]] HRESULT GetDeviceRemovedReason() const noexcept;
        SharedImage OriginalImage() const noexcept;

        HRESULT SetImageBGRA8(
            UINT width, 
            UINT height, 
            UINT stride, 
            std::span<const std::uint8_t> pixels);
        HRESULT SetImageGray8(
            UINT width,
            UINT height,
            UINT stride,
            std::span<const std::uint8_t> pixels);

        void ClearImage() noexcept;

        // 표시 상태가 실제로 변경되었으면 true를 반환한다.
        bool SetImageVisible(bool visible) noexcept;
        [[nodiscard]] bool IsImageVisible() const noexcept;

        bool FitImage() noexcept;
        bool ActualSize() noexcept;
        bool ZoomAt(Point2D viewPoint, double factor) noexcept;
        bool PanBy(Point2D viewDelta) noexcept;
        bool StartPanInertia(Point2D velocity) noexcept;

        void StopAnimation() noexcept;
        void SetZoomAnimationEnabled(bool enabled) noexcept;
        void SetPanInertiaEnabled(bool enabled) noexcept;

        HANDLE GetFrameLatencyWaitableObject() const noexcept
        {
            return m_frameLatencyWaitableObject;
        }

    private:
        [[nodiscard]] bool HasImage() const noexcept;

        bool UpdateCamera(double deltaSeconds) noexcept;
        void UpdateCameraForImage(bool fitToView) noexcept;

        HRESULT UploadImage(
            UINT width, 
            UINT height, 
            UINT stride,
            std::span<const std::uint8_t> pixels, 
            DXGI_FORMAT format);


    private:
        struct ZoomAnimation
        {
            bool m_active = false;
            Point2D m_viewPoint{};

            double m_startZoom = 1.0;
            double m_targetZoom = 1.0;

            double m_elapsedSeconds = 0.0;
            double m_durationSeconds = 0.22;
        };

        struct PanInertia
        {
            bool m_active = false;

            // 뷰 좌표 기준 픽셀/초 단위 속도다.
            Point2D m_velocity{};
        };

        static constexpr double PanStartSpeed = 30.0; // 이 속도보다 느리면 관성을 시작하지 않음
        static constexpr double PanStopSpeed = 5.0; // 	이 속도까지 감속하면 정지
        static constexpr double PanMaxSpeed = 4000.0; // 과도하게 큰 측정 속도를 제한
        static constexpr double PanDecayRate = 8.0; // 	클수록 빠르게 감속. 단위는 1/초

    private:
        HANDLE m_frameLatencyWaitableObject = nullptr;

        Microsoft::WRL::ComPtr<ID3D11Device> m_device;
        Microsoft::WRL::ComPtr<ID3D11DeviceContext> m_context;
        Microsoft::WRL::ComPtr<IDXGISwapChain2> m_swapChain;
        Microsoft::WRL::ComPtr<ID3D11RenderTargetView> m_renderTargetView;

        Microsoft::WRL::ComPtr<ID2D1Factory1> m_d2dFactory;
        Microsoft::WRL::ComPtr<ID2D1Device> m_d2dDevice;
        Microsoft::WRL::ComPtr<ID2D1DeviceContext> m_d2dContext;
        Microsoft::WRL::ComPtr<ID2D1Bitmap1> m_d2dTargetBitmap;

        Microsoft::WRL::ComPtr<IDWriteFactory> m_writeFactory;

        // 목록이 레이어 객체를 소유하며, 저장 순서대로 렌더링
        std::vector<std::unique_ptr<Layer>> m_layers;

        // m_layers가 소유한 이미지 레이어를 가리키는 비소유 포인터
        ImageLayer* m_imageLayer = nullptr;

        // m_layers가 소유한 ROI 레이어를 가리키는 비소유 포인터다.
        ROILayer* m_roiLayer = nullptr;

        // m_layers가 소유하는 마지막 레이어다.
        UILayer* m_uiLayer = nullptr;

        Camera m_camera;
        ZoomAnimation m_zoomAnimation;
        PanInertia m_panInertia;

        // 사용자 설정은 애니메이션 중단이나 Shutdown으로 초기화하지 않는다.
        bool m_zoomAnimationEnabled = true;
        bool m_panInertiaEnabled = true;

        // true이면 창 크기 변경 시 이미지 전체를 다시 맞춘다.
        bool m_fitToView = true;
	};
}
