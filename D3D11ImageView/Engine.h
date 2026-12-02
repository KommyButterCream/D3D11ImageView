#pragma once

#include <d3d11.h> // for ID3D11Device, ID3D11DeviceContext, ID3D11RenderTargetView, ID3D11VertexShader, ID3D11PixelShader, ID3D11Buffer, ID3D11InputLayout, ID3D11ShaderResourceView, ID3D11SamplerState
#include <dxgi1_2.h>    // for IDXGISwapChain1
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

        HRESULT Render();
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

    private:
        HRESULT UploadImage(
            UINT width, 
            UINT height, 
            UINT stride,
            std::span<const std::uint8_t> pixels, 
            DXGI_FORMAT format);


    private:
        Microsoft::WRL::ComPtr<ID3D11Device> m_device;
        Microsoft::WRL::ComPtr<ID3D11DeviceContext> m_context;
        Microsoft::WRL::ComPtr<IDXGISwapChain1> m_swapChain;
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

        // true이면 창 크기 변경 시 이미지 전체를 다시 맞춘다.
        bool m_fitToView = true;
	};
}
