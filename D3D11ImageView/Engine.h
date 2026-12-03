#pragma once

#include <d3d11.h> // for ID3D11Device, ID3D11DeviceContext, ID3D11RenderTargetView, ID3D11VertexShader, ID3D11PixelShader, ID3D11Buffer, ID3D11InputLayout, ID3D11ShaderResourceView, ID3D11SamplerState
#include <dxgi1_3.h>    // for IDXGISwapChain2
#include <wrl/client.h> // for Microsoft::WRL::ComPtr

#include "Camera.h"

#include <cstdint> // for std::uint8_t
#include <span>    // for std::span

namespace D3D11ImageView
{
	class Engine
	{
    public:
        Engine() = default;
        ~Engine() noexcept;

        // 엔진의 GPU 자원과 상태를 다른 객체로 복제하거나 이전하지 않는다.
        Engine(const Engine&) = delete;
        Engine& operator=(const Engine&) = delete;
        Engine(Engine&&) = delete;
        Engine& operator=(Engine&&) = delete;

    public:
        HRESULT Initialize(HWND window);
        void Shutdown() noexcept;

        // 반환값이 true이면 애니메이션을 위해 다음 프레임도 필요
        [[nodiscard]] bool Update(double deltaSeconds) noexcept;

        HRESULT Render();
        HRESULT TestPresent();
        HRESULT Resize(UINT width, UINT height);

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

        Microsoft::WRL::ComPtr<ID3D11VertexShader> m_vertexShader;
        Microsoft::WRL::ComPtr<ID3D11PixelShader> m_pixelShader;

        Microsoft::WRL::ComPtr<ID3D11Buffer> m_vertexBuffer;
        Microsoft::WRL::ComPtr<ID3D11InputLayout> m_inputLayout;

        Microsoft::WRL::ComPtr<ID3D11ShaderResourceView> m_imageView;
        Microsoft::WRL::ComPtr<ID3D11SamplerState> m_imageSampler;

        Microsoft::WRL::ComPtr<ID3D11PixelShader> m_grayPixelShader;
        DXGI_FORMAT m_imageFormat = DXGI_FORMAT_UNKNOWN;

        Microsoft::WRL::ComPtr<ID3D11Buffer> m_transformBuffer;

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
