#include "Engine.h"
#include "ImageShaderSource.h"

#include <d3dcompiler.h> // for D3DCompile, D3DCOMPILE_* 플래그
#include <cstdio>       // for std::fprintf, std::fwrite, stderr
#include <utility>      // for std::move

#pragma comment(lib, "D3D11.lib")
#pragma comment(lib, "D3DCompiler.lib")

namespace D3D11ImageView
{
    HRESULT CompileImageShader(
        const char* entryPoint,
        const char* target,
        Microsoft::WRL::ComPtr<ID3DBlob>& bytecode)
    {
        UINT flags = D3DCOMPILE_ENABLE_STRICTNESS;

#if defined(_DEBUG)
        flags |= D3DCOMPILE_DEBUG;
        flags |= D3DCOMPILE_SKIP_OPTIMIZATION;
#else
        flags |= D3DCOMPILE_OPTIMIZATION_LEVEL3;
#endif
        Microsoft::WRL::ComPtr<ID3DBlob> compiled;
        Microsoft::WRL::ComPtr<ID3DBlob> diagnostics;

        const HRESULT result = D3DCompile(
            ImageShaderSource,
            sizeof(ImageShaderSource) - 1,
            "ImageShaderSource",
            nullptr,
            nullptr,
            entryPoint,
            target,
            flags,
            0,
            compiled.GetAddressOf(),
            diagnostics.GetAddressOf());

        if (diagnostics)
        {
            std::fprintf(stderr, "Shader diagnostics [%s]:\n", entryPoint);

            std::fwrite(
                diagnostics->GetBufferPointer(),
                1,
                diagnostics->GetBufferSize(),
                stderr);

            std::fprintf(stderr, "\n");
        }

        if (FAILED(result))
        {
            std::fprintf(stderr,
                "Shader compilation failed [%s] (HRESULT: 0x%08lX).\n",
                entryPoint,
                static_cast<unsigned long>(result));

            return result;
        }

        bytecode = std::move(compiled);

        return S_OK;
    }

    Engine::~Engine() noexcept
    {
        Shutdown();
    }

    HRESULT Engine::Initialize(HWND window)
    {
        if (!IsWindow(window))
        {
            return E_INVALIDARG;
        }

        if (m_device)
        {
            return E_UNEXPECTED;
        }

        const UINT flags = D3D11_CREATE_DEVICE_BGRA_SUPPORT;

        const D3D_FEATURE_LEVEL requestedLevels[] =
        {
            D3D_FEATURE_LEVEL_11_0
        };

        Microsoft::WRL::ComPtr<ID3D11Device> device;
        Microsoft::WRL::ComPtr<ID3D11DeviceContext> context;

        HRESULT result = D3D11CreateDevice(
            nullptr,
            D3D_DRIVER_TYPE_HARDWARE,
            nullptr,
            flags,
            requestedLevels,
            1,
            D3D11_SDK_VERSION,
            device.GetAddressOf(),
            nullptr,
            context.GetAddressOf());

        if (FAILED(result))
        {
            return result;
        }

        Microsoft::WRL::ComPtr<IDXGIDevice> dxgiDevice;

        result = device.As(&dxgiDevice);
        if (FAILED(result))
        {
            return result;
        }

        Microsoft::WRL::ComPtr<IDXGIAdapter> adapter;

        result = dxgiDevice->GetAdapter(adapter.GetAddressOf());
        if (FAILED(result))
        {
            return result;
        }

        Microsoft::WRL::ComPtr<IDXGIFactory2> factory;

        result = adapter->GetParent(IID_PPV_ARGS(factory.GetAddressOf()));

        if (FAILED(result))
        {
            return result;
        }

        DXGI_SWAP_CHAIN_DESC1 description{};

        description.Width = 0;
        description.Height = 0;
        description.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
        description.Stereo = FALSE;
        description.SampleDesc.Count = 1;
        description.SampleDesc.Quality = 0;
        description.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
        description.BufferCount = 2;
        description.Scaling = DXGI_SCALING_STRETCH;
        description.SwapEffect = DXGI_SWAP_EFFECT_FLIP_DISCARD;
        description.AlphaMode = DXGI_ALPHA_MODE_IGNORE;
        description.Flags = 0;

        Microsoft::WRL::ComPtr<IDXGISwapChain1> swapChain;

        result = factory->CreateSwapChainForHwnd(
            device.Get(),
            window,
            &description,
            nullptr,
            nullptr,
            swapChain.GetAddressOf());

        if (FAILED(result))
        {
            return result;
        }

        // Alt + Enter 전체 화면 전환 비활성화
        result = factory->MakeWindowAssociation(window, DXGI_MWA_NO_ALT_ENTER);

        if (FAILED(result))
        {
            return result;
        }

        Microsoft::WRL::ComPtr<ID3D11Texture2D> backBuffer;

        result = swapChain->GetBuffer(0, IID_PPV_ARGS(backBuffer.GetAddressOf()));

        if (FAILED(result))
        {
            return result;
        }

        Microsoft::WRL::ComPtr<ID3D11RenderTargetView> renderTargetView;

        result = device->CreateRenderTargetView(backBuffer.Get(), nullptr, renderTargetView.GetAddressOf());

        if (FAILED(result))
        {
            return result;
        }

        Microsoft::WRL::ComPtr<ID3DBlob> vertexShaderBytecode;

        result = CompileImageShader("VSMain", "vs_5_0", vertexShaderBytecode);

        if (FAILED(result))
        {
            return result;
        }

        Microsoft::WRL::ComPtr<ID3DBlob> pixelShaderBytecode;

        result = CompileImageShader("PSMain", "ps_5_0", pixelShaderBytecode);

        if (FAILED(result))
        {
            return result;
        }

        Microsoft::WRL::ComPtr<ID3D11VertexShader> vertexShader;

        result = device->CreateVertexShader(
            vertexShaderBytecode->GetBufferPointer(),
            vertexShaderBytecode->GetBufferSize(),
            nullptr,
            vertexShader.GetAddressOf());

        if (FAILED(result))
        {
            return result;
        }

        Microsoft::WRL::ComPtr<ID3D11PixelShader> pixelShader;

        result = device->CreatePixelShader(
            pixelShaderBytecode->GetBufferPointer(),
            pixelShaderBytecode->GetBufferSize(),
            nullptr,
            pixelShader.GetAddressOf());

        if (FAILED(result))
        {
            return result;
        }

        m_device = std::move(device);
        m_context = std::move(context);
        m_swapChain = std::move(swapChain);
        m_renderTargetView = std::move(renderTargetView);

        m_vertexShader = std::move(vertexShader);
        m_pixelShader = std::move(pixelShader);
        m_vertexShaderBytecode = std::move(vertexShaderBytecode);

        return S_OK;
    }

    void Engine::Shutdown() noexcept
    {
        if (m_context)
        {
            // 컨텍스트에 연결된 자원 참조와 렌더링 상태를 해제한다.
            m_context->ClearState();
        }

        m_vertexShaderBytecode.Reset();
        m_pixelShader.Reset();
        m_vertexShader.Reset();

        m_renderTargetView.Reset();
        m_swapChain.Reset();

        if (m_context)
        {
            // 지연된 자원 정리를 진행한다. GPU 완료를 기다리는 함수는 아니다.
            m_context->Flush();
        }

        m_context.Reset();
        m_device.Reset();
    }

    HRESULT Engine::Render()
    {
        if (!m_context || !m_swapChain || !m_renderTargetView)
        {
            return E_UNEXPECTED;
        }

        constexpr float clearColor[] =
        {
            0.08f,
            0.16f,
            0.24f,
            1.0f
        };

        m_context->ClearRenderTargetView(m_renderTargetView.Get(), clearColor);

        return m_swapChain->Present(1, 0);
    }

    HRESULT Engine::Resize(UINT width, UINT height)
    {
        if (!m_device || !m_context || !m_swapChain)
        {
            return E_UNEXPECTED;
        }

        // 최소화 등으로 출력 영역이 없는 동안에는 기존 자원을 유지한다.
        if (width == 0 || height == 0)
        {
            return S_OK;
        }

        // 컨텍스트와 멤버가 보유한 백 버퍼 참조를 먼저 해제한다.
        m_context->OMSetRenderTargets(0, nullptr, nullptr);
        m_renderTargetView.Reset();

        HRESULT result = m_swapChain->ResizeBuffers(
            0,          // 기존 버퍼 개수 유지
            width,
            height,
            DXGI_FORMAT_UNKNOWN, // 기존 형식 유지
            0);

        if (FAILED(result))
        {
            return result;
        }

        Microsoft::WRL::ComPtr<ID3D11Texture2D> backBuffer;

        result = m_swapChain->GetBuffer(0, IID_PPV_ARGS(backBuffer.GetAddressOf()));

        if (FAILED(result))
        {
            return result;
        }

        Microsoft::WRL::ComPtr<ID3D11RenderTargetView> renderTargetView;

        result = m_device->CreateRenderTargetView(backBuffer.Get(), nullptr, renderTargetView.GetAddressOf());

        if (FAILED(result))
        {
            return result;
        }

        m_renderTargetView = std::move(renderTargetView);

        return S_OK;
    }
}
