#include "Engine.h"
#include "ImageShaderSource.h"

#include <d3dcompiler.h> // for D3DCompile, D3DCOMPILE_* 플래그
#include <cstdio>       // for std::fprintf, std::fwrite, stderr
#include <utility>      // for std::move
#include <cstddef> // for offsetof
#include <iterator> // for std::size
#include <cstdint> // for std::uint8_t
#include <algorithm> // for std::min
#include <cmath>     // for std::isfinite, std::lerp, std::hypot, std::exp, std::expm1, std::log

#pragma comment(lib, "D3D11.lib")
#pragma comment(lib, "D3DCompiler.lib")

namespace D3D11ImageView
{
    struct Vertex
    {
        float x;
        float y;
        float u;
        float v;
    };

    struct ImageTransform
    {
        float m_scaleX;
        float m_scaleY;
        float m_offsetX;
        float m_offsetY;
    };

    static_assert(sizeof(ImageTransform) == 16);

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
        description.Flags = DXGI_SWAP_CHAIN_FLAG_FRAME_LATENCY_WAITABLE_OBJECT;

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

        Microsoft::WRL::ComPtr<IDXGISwapChain2> swapChain2;

        result = swapChain.As(&swapChain2);

        if (FAILED(result))
        {
            return result;
        }

        // 표시를 기다리는 프레임이 과도하게 쌓이지 않도록 제한
        result = swapChain2->SetMaximumFrameLatency(1);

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

        Microsoft::WRL::ComPtr<ID3DBlob> grayPixelShaderBytecode;

        result = CompileImageShader(
            "PSGrayMain",
            "ps_5_0",
            grayPixelShaderBytecode);

        if (FAILED(result))
        {
            return result;
        }

        Microsoft::WRL::ComPtr<ID3D11PixelShader> grayPixelShader;

        result = device->CreatePixelShader(
            grayPixelShaderBytecode->GetBufferPointer(),
            grayPixelShaderBytecode->GetBufferSize(),
            nullptr,
            grayPixelShader.GetAddressOf());

        if (FAILED(result))
        {
            return result;
        }

        // 위치는 이미지 사각형 안에서의 비율이며, Y는 아래쪽이 양수다.
        constexpr Vertex vertices[] =
        {
            // 왼쪽 위 → 오른쪽 위 → 왼쪽 아래
            { 0.0f, 0.0f, 0.0f, 0.0f },
            { 1.0f, 0.0f, 1.0f, 0.0f },
            { 0.0f, 1.0f, 0.0f, 1.0f },

            // 왼쪽 아래 → 오른쪽 위 → 오른쪽 아래
            { 0.0f, 1.0f, 0.0f, 1.0f },
            { 1.0f, 0.0f, 1.0f, 0.0f },
            { 1.0f, 1.0f, 1.0f, 1.0f }
        };

        D3D11_BUFFER_DESC bufferDescription{};
        bufferDescription.ByteWidth = static_cast<UINT>(sizeof(vertices));
        bufferDescription.Usage = D3D11_USAGE_IMMUTABLE;
        bufferDescription.BindFlags = D3D11_BIND_VERTEX_BUFFER;

        D3D11_SUBRESOURCE_DATA initialData{};
        initialData.pSysMem = vertices;

        Microsoft::WRL::ComPtr<ID3D11Buffer> vertexBuffer;

        result = device->CreateBuffer(
            &bufferDescription,
            &initialData,
            vertexBuffer.GetAddressOf());

        if (FAILED(result))
        {
            return result;
        }

        const D3D11_INPUT_ELEMENT_DESC inputElements[] =
        {
            {
                "POSITION",
                0,
                DXGI_FORMAT_R32G32_FLOAT,
                0,
                static_cast<UINT>(offsetof(Vertex, x)),
                D3D11_INPUT_PER_VERTEX_DATA,
                0
            },
            {
                "TEXCOORD",
                0,
                DXGI_FORMAT_R32G32_FLOAT,
                0,
                static_cast<UINT>(offsetof(Vertex, u)),
                D3D11_INPUT_PER_VERTEX_DATA,
                0
            }
        };

        Microsoft::WRL::ComPtr<ID3D11InputLayout> inputLayout;

        result = device->CreateInputLayout(
            inputElements,
            static_cast<UINT>(std::size(inputElements)),
            vertexShaderBytecode->GetBufferPointer(),
            vertexShaderBytecode->GetBufferSize(),
            inputLayout.GetAddressOf());

        if (FAILED(result))
        {
            return result;
        }
        
        

        D3D11_SAMPLER_DESC samplerDescription{};

        samplerDescription.Filter = D3D11_FILTER_MIN_MAG_MIP_POINT;
        samplerDescription.AddressU = D3D11_TEXTURE_ADDRESS_CLAMP;
        samplerDescription.AddressV = D3D11_TEXTURE_ADDRESS_CLAMP;
        samplerDescription.AddressW = D3D11_TEXTURE_ADDRESS_CLAMP;
        samplerDescription.MipLODBias = 0.0f;
        samplerDescription.MaxAnisotropy = 1;
        samplerDescription.ComparisonFunc = D3D11_COMPARISON_NEVER;
        samplerDescription.MinLOD = 0.0f;
        samplerDescription.MaxLOD = 0.0f;

        Microsoft::WRL::ComPtr<ID3D11SamplerState> imageSampler;

        result = device->CreateSamplerState(
            &samplerDescription,
            imageSampler.GetAddressOf());

        if (FAILED(result))
        {
            return result;
        }

        D3D11_TEXTURE2D_DESC backBufferDescription{};
        backBuffer->GetDesc(&backBufferDescription);

        D3D11_BUFFER_DESC transformDescription{};
        transformDescription.ByteWidth = static_cast<UINT>(sizeof(ImageTransform));
        transformDescription.Usage = D3D11_USAGE_DEFAULT;
        transformDescription.BindFlags = D3D11_BIND_CONSTANT_BUFFER;

        Microsoft::WRL::ComPtr<ID3D11Buffer> transformBuffer;

        result = device->CreateBuffer(&transformDescription, nullptr, transformBuffer.GetAddressOf());

        if (FAILED(result))
        {
            return result;
        }

        const HANDLE frameLatencyWaitableObject = swapChain2->GetFrameLatencyWaitableObject();

        if (frameLatencyWaitableObject == nullptr)
        {
            return E_FAIL;
        }

        m_frameLatencyWaitableObject = frameLatencyWaitableObject;

        m_device = std::move(device);
        m_context = std::move(context);
        m_swapChain = std::move(swapChain2);
        m_renderTargetView = std::move(renderTargetView);

        m_vertexShader = std::move(vertexShader);
        m_pixelShader = std::move(pixelShader);
        m_vertexBuffer = std::move(vertexBuffer);
        m_inputLayout = std::move(inputLayout);

        m_imageSampler = std::move(imageSampler);

        m_grayPixelShader = std::move(grayPixelShader);
        m_transformBuffer = std::move(transformBuffer);

        m_camera.SetViewSize(backBufferDescription.Width, backBufferDescription.Height);

        return S_OK;
    }

    void Engine::Shutdown() noexcept
    {
        StopAnimation();
        if (m_context)
        {
            // 컨텍스트에 연결된 자원 참조와 렌더링 상태를 해제한다.
            m_context->ClearState();
        }

        m_transformBuffer.Reset();
        m_imageSampler.Reset();
        m_imageView.Reset();
        m_imageFormat = DXGI_FORMAT_UNKNOWN;

        m_inputLayout.Reset();
        m_vertexBuffer.Reset();

        m_grayPixelShader.Reset();
        m_pixelShader.Reset();
        m_vertexShader.Reset();

        m_renderTargetView.Reset();

        if (m_frameLatencyWaitableObject != nullptr)
        {
            CloseHandle(m_frameLatencyWaitableObject);
            m_frameLatencyWaitableObject = nullptr;
        }

        m_swapChain.Reset();

        if (m_context)
        {
            // 지연된 자원 정리를 진행한다. GPU 완료를 기다리는 함수는 아니다.
            m_context->Flush();
        }

        m_context.Reset();
        m_device.Reset();

        m_camera = Camera{};
        m_fitToView = true;
    }

    bool Engine::Update(double deltaSeconds) noexcept
    {
        // false: 이번 프레임 이후 자동으로 계속 그릴 필요가 없음.
        // true : 애니메이션이 진행 중이므로 다음 프레임도 필요함.

        if (!m_zoomAnimation.m_active && !m_panInertia.m_active)
        {
            return false;
        }

        if (!std::isfinite(deltaSeconds) || deltaSeconds <= 0.0)
        {
            return true;
        }

        if (m_panInertia.m_active)
        {
            // 마우스 Pan 관성 적용
            auto& inertia = m_panInertia;

            // std::hypot : √(x² + y²)
            const double speed = std::hypot(inertia.m_velocity.m_x, inertia.m_velocity.m_y);

            if (speed <= PanStopSpeed)
            {
                // 계산된 속력이 정지 기준 이하로 떨어지면 더 이상 관성 처리를 하지 않는다.
                m_panInertia = PanInertia{};
                return false;
            }

            // 이번 프레임 중 정지 속도에 도달한다면 그 시점까지만 이동한다.
            // 정지 기준에 도달하기까지 남은 시간 계산
            const double secondsUntilStop = std::log(speed / PanStopSpeed) / PanDecayRate;
            const double stepSeconds = (std::min)(deltaSeconds, secondsUntilStop);
            const double decay = std::exp(-PanDecayRate * stepSeconds);

            // 감속하는 동안의 이동 거리를 시간 구간 전체에 대해 계산한다.
            const double distanceFactor = -std::expm1(-PanDecayRate * stepSeconds) / PanDecayRate;

            // 이동량 계산
            const Point2D viewDelta
            {
                inertia.m_velocity.m_x * distanceFactor,
                inertia.m_velocity.m_y * distanceFactor
            };

            // 계산한 이동량을 카메라에 적용
            if (!m_camera.PanBy(viewDelta))
            {
                m_panInertia = PanInertia{};
                return false;
            }

            // 다음 프레임에서 사용할 속도 저장
            inertia.m_velocity.m_x *= decay;
            inertia.m_velocity.m_y *= decay;

            if (deltaSeconds >= secondsUntilStop)
            {
                // 관성이 종료되어 추가 애니메이션 프레임 불필요
                m_panInertia = PanInertia{};
                return false;
            }

            // 관성이 진행 중이므로 다음 프레임 필요
            return true;
        }

        auto& animation = m_zoomAnimation;

        animation.m_elapsedSeconds = (std::min)(animation.m_elapsedSeconds + deltaSeconds, animation.m_durationSeconds);

        const double progress = animation.m_elapsedSeconds / animation.m_durationSeconds;

        // 입력에 즉시 반응하고 목표에 가까워질수록 부드럽게 감속한다.
        const double remaining = 1.0 - progress;
        const double easedProgress = 1.0 - remaining * remaining;

        const bool completed = animation.m_elapsedSeconds >= animation.m_durationSeconds;

        const double zoom = completed ? animation.m_targetZoom
            : std::lerp(animation.m_startZoom, animation.m_targetZoom, easedProgress);

        m_camera.SetZoomAt(animation.m_viewPoint, zoom);

        if (completed)
        {
            StopAnimation();
            return false;
        }

        return true;
    }

    HRESULT Engine::Render()
    {
        if (!m_context || !m_swapChain || !m_renderTargetView ||
            !m_vertexShader || !m_pixelShader || !m_grayPixelShader ||
            !m_vertexBuffer || !m_inputLayout ||
            !m_imageSampler || !m_transformBuffer)
        {
            return E_UNEXPECTED;
        }

        DXGI_SWAP_CHAIN_DESC1 description{};

        const HRESULT result = m_swapChain->GetDesc1(&description);

        if (FAILED(result))
        {
            return result;
        }

        D3D11_VIEWPORT viewport{};
        viewport.TopLeftX = 0.0f;
        viewport.TopLeftY = 0.0f;
        viewport.Width = static_cast<float>(description.Width);
        viewport.Height = static_cast<float>(description.Height);
        viewport.MinDepth = 0.0f;
        viewport.MaxDepth = 1.0f;

        m_context->RSSetViewports(1, &viewport);

        ID3D11RenderTargetView* renderTarget = m_renderTargetView.Get();
        m_context->OMSetRenderTargets(1, &renderTarget, nullptr);

        constexpr float clearColor[] =
        {
            0.08f,
            0.16f,
            0.24f,
            1.0f
        };

        m_context->ClearRenderTargetView(m_renderTargetView.Get(), clearColor);

        if (!m_imageView)
        {
            return m_swapChain->Present(1, 0);
        }

        const double viewWidth = static_cast<double>(description.Width);
        const double viewHeight = static_cast<double>(description.Height);

        if (viewWidth <= 0.0 || viewHeight <= 0.0)
        {
            return E_UNEXPECTED;
        }

        const Point2D topLeft = m_camera.ImageToView({ 0.0, 0.0 });
        const Point2D bottomRight = m_camera.ImageToView({ m_camera.GetImageWidth(), m_camera.GetImageHeight() });

        // 뷰 픽셀 좌표를 NDC로 변환한다. w=1로 출력하며 NDC의 Y는 위쪽이 양수다.
        // NDC X = 2 × 뷰 X / 뷰 너비 - 1
        // NDC Y = 1 - 2 × 뷰 Y / 뷰 높이
        const ImageTransform transform
        {
            static_cast<float>(2.0 * (bottomRight.m_x - topLeft.m_x) / viewWidth),
            static_cast<float>(-2.0 * (bottomRight.m_y - topLeft.m_y) / viewHeight),
            static_cast<float>(2.0 * topLeft.m_x / viewWidth - 1.0),
            static_cast<float>(1.0 - 2.0 * topLeft.m_y / viewHeight)
        };

        m_context->UpdateSubresource(
            m_transformBuffer.Get(),
            0,
            nullptr,
            &transform,
            0,
            0);

        ID3D11Buffer* transformBuffer = m_transformBuffer.Get();
        m_context->VSSetConstantBuffers(0, 1, &transformBuffer);

        const UINT stride = static_cast<UINT>(sizeof(Vertex));
        const UINT offset = 0;

        ID3D11Buffer* vertexBuffer = m_vertexBuffer.Get();

        m_context->IASetVertexBuffers(
            0,
            1,
            &vertexBuffer,
            &stride,
            &offset);

        m_context->IASetInputLayout(m_inputLayout.Get());

        m_context->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);

        m_context->VSSetShader(m_vertexShader.Get(), nullptr, 0);

        ID3D11PixelShader* pixelShader =
            m_imageFormat == DXGI_FORMAT_R8_UNORM
            ? m_grayPixelShader.Get()
            : m_pixelShader.Get();

        m_context->PSSetShader(pixelShader, nullptr, 0);

        ID3D11ShaderResourceView* imageView = m_imageView.Get();
        m_context->PSSetShaderResources(0, 1, &imageView);

        ID3D11SamplerState* imageSampler = m_imageSampler.Get();
        m_context->PSSetSamplers(0, 1, &imageSampler);

        // 정점 세 개씩 삼각형 두 개를 그린다.
        m_context->Draw(6, 0);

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

        StopAnimation();

        // 컨텍스트와 멤버가 보유한 백 버퍼 참조를 먼저 해제한다.
        m_context->OMSetRenderTargets(0, nullptr, nullptr);
        m_renderTargetView.Reset();

        HRESULT result = m_swapChain->ResizeBuffers(
            0,          // 기존 버퍼 개수 유지
            width,
            height,
            DXGI_FORMAT_UNKNOWN, // 기존 형식 유지
            DXGI_SWAP_CHAIN_FLAG_FRAME_LATENCY_WAITABLE_OBJECT);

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

        m_camera.SetViewSize(width, height);

        if (m_imageView && m_fitToView)
        {
            m_camera.Fit();
        }

        return S_OK;
    }

    HRESULT Engine::SetImageBGRA8(
        UINT width,
        UINT height,
        UINT stride,
        std::span<const std::uint8_t> pixels)
    {
        return UploadImage(width, height, stride, pixels, DXGI_FORMAT_B8G8R8A8_UNORM);
    }

    HRESULT Engine::SetImageGray8(
        UINT width,
        UINT height,
        UINT stride,
        std::span<const std::uint8_t> pixels)
    {
        return UploadImage(width, height, stride, pixels, DXGI_FORMAT_R8_UNORM);
    }

    void Engine::ClearImage() noexcept
    {
        StopAnimation();
        if (m_context)
        {
            // 컨텍스트도 SRV 참조를 보유하므로 텍스처 슬롯 연결을 해제한다.
            ID3D11ShaderResourceView* emptyView = nullptr;
            m_context->PSSetShaderResources(0, 1, &emptyView);
        }

        m_imageView.Reset();
        m_imageFormat = DXGI_FORMAT_UNKNOWN;
        m_camera.SetImageSize(0, 0);
        m_fitToView = true;
    }

    bool Engine::FitImage() noexcept
    {
        if (!m_imageView || !m_camera.Fit())
        {
            return false;
        }

        StopAnimation();
        m_fitToView = true;

        return true;
    }

    bool Engine::ActualSize() noexcept
    {
        if (!m_imageView || !m_camera.ActualSize())
        {
            return false;
        }

        StopAnimation();
        m_fitToView = false;

        return true;
    }

    bool Engine::ZoomAt(Point2D viewPoint, double factor) noexcept
    {
        if (!m_imageView ||
            !std::isfinite(viewPoint.m_x) ||
            !std::isfinite(viewPoint.m_y) ||
            !std::isfinite(factor) ||
            factor <= 0.0 ||
            factor == 1.0)
        {
            return false;
        }

        // 연속 입력은 화면의 현재 배율이 아니라 기존 목표에 누적한다.
        const double baseZoom = m_zoomAnimation.m_active ? m_zoomAnimation.m_targetZoom : m_camera.GetZoom();

        const double requestedZoom = baseZoom * factor;

        if (!std::isfinite(requestedZoom) || requestedZoom <= 0.0)
        {
            return false;
        }

        // 휠 줌과 팬 관성이 동시에 카메라를 변경하지 않도록 한다.
        m_panInertia = PanInertia{};

        if (!m_zoomAnimationEnabled)
        {
            m_zoomAnimation = ZoomAnimation{};
            if (!m_camera.ZoomAt(viewPoint, factor))
            {
                return false;
            }
            m_fitToView = false;
            return true;
        }

        // Camera의 기존 제한 로직으로 목표 배율을 계산한다.
        Camera targetCamera = m_camera;
        targetCamera.SetZoomAt(viewPoint, requestedZoom);

        const double targetZoom = targetCamera.GetZoom();
        const double currentZoom = m_camera.GetZoom();

        if (targetZoom == currentZoom)
        {
            const bool wasActive = m_zoomAnimation.m_active;
            StopAnimation();
            return wasActive;
        }

        m_zoomAnimation.m_active = true;
        m_zoomAnimation.m_viewPoint = viewPoint;
        m_zoomAnimation.m_startZoom = currentZoom;
        m_zoomAnimation.m_targetZoom = targetZoom;
        m_zoomAnimation.m_elapsedSeconds = 0.0;

        // 수동으로 배율을 변경한 뒤에는 창 크기가 바뀌어도 자동 맞춤하지 않는다.
        m_fitToView = false;

        return true;
    }

    bool Engine::PanBy(Point2D viewDelta) noexcept
    {
        if (!m_imageView || !m_camera.PanBy(viewDelta))
        {
            return false;
        }

        StopAnimation();

        // 직접 이동한 위치가 창 크기 변경으로 초기화되지 않도록 한다.
        m_fitToView = false;

        return true;
    }

    bool Engine::StartPanInertia(Point2D velocity) noexcept
    {
        if (!m_panInertiaEnabled || !m_imageView ||
            !std::isfinite(velocity.m_x) ||
            !std::isfinite(velocity.m_y))
        {
            return false;
        }

        // std::hypot : √(x² + y²)
        const double speed = std::hypot(velocity.m_x, velocity.m_y);

        if (!std::isfinite(speed))
        {
            return false;
        }

        StopAnimation();

        if (speed < PanStartSpeed)
        {
            // 속도가 느리면 관성을 시작하지 않음
            return false;
        }

        if (speed > PanMaxSpeed)
        {
            // 지나치게 빠른 속도는 제한
            // 이동 방향을 유지하면서 속도의 크기만 제한한다.
            const double scale = PanMaxSpeed / speed;
            velocity.m_x *= scale;
            velocity.m_y *= scale;
        }

        m_panInertia.m_active = true;
        m_panInertia.m_velocity = velocity;
        m_fitToView = false;

        return true;
    }

    void Engine::SetZoomAnimationEnabled(bool enabled) noexcept
    {
        m_zoomAnimationEnabled = enabled;
        if (!enabled)
        {
            // 목표로 이동하지 않고 현재 배율에서 중단한다.
            m_zoomAnimation = ZoomAnimation{};
        }
    }

    void Engine::SetPanInertiaEnabled(bool enabled) noexcept
    {
        m_panInertiaEnabled = enabled;
        if (!enabled)
        {
            m_panInertia = PanInertia{};
        }
    }

    void Engine::StopAnimation() noexcept
    {
        // 목표 배율로 이동하지 않고 현재 화면 상태에서 멈춘다.
        m_zoomAnimation = ZoomAnimation{};
        m_panInertia = PanInertia{};
    }

    HRESULT Engine::TestPresent()
    {
        if (!m_swapChain)
        {
            return E_UNEXPECTED;
        }

        // 프레임을 출력하지 않고 표시 재개가 가능한지 확인한다.
        return m_swapChain->Present(0, DXGI_PRESENT_TEST);
    }

    HRESULT Engine::UploadImage(
        UINT width,
        UINT height,
        UINT stride,
        std::span<const std::uint8_t> pixels,
        DXGI_FORMAT format)
    {
        if (!m_device)
        {
            return E_UNEXPECTED;
        }

        if (width == 0 || height == 0 ||
            width > D3D11_REQ_TEXTURE2D_U_OR_V_DIMENSION ||
            height > D3D11_REQ_TEXTURE2D_U_OR_V_DIMENSION)
        {
            return E_INVALIDARG;
        }

        UINT bytesPerPixel = 0;

        switch (format)
        {
        case DXGI_FORMAT_B8G8R8A8_UNORM:
            bytesPerPixel = 4;
            break;

        case DXGI_FORMAT_R8_UNORM:
            bytesPerPixel = 1;
            break;

        default:
            return E_INVALIDARG;
        }

        const UINT rowBytes = width * bytesPerPixel;

        if (stride < rowBytes || pixels.size() < rowBytes)
        {
            return E_INVALIDARG;
        }

        // 마지막 행 뒤의 여백은 필요 없다. 곱셈 오버플로를 피해서 검사한다.
        if ((height - 1) > (pixels.size() - rowBytes) / stride)
        {
            return E_INVALIDARG;
        }

        D3D11_TEXTURE2D_DESC description{};
        description.Width = width;
        description.Height = height;
        description.MipLevels = 1;
        description.ArraySize = 1;
        description.Format = format;
        description.SampleDesc.Count = 1;
        description.Usage = D3D11_USAGE_IMMUTABLE;
        description.BindFlags = D3D11_BIND_SHADER_RESOURCE;

        D3D11_SUBRESOURCE_DATA initialData{};
        initialData.pSysMem = pixels.data();
        initialData.SysMemPitch = stride;

        Microsoft::WRL::ComPtr<ID3D11Texture2D> texture;

        HRESULT result = m_device->CreateTexture2D(
            &description,
            &initialData,
            texture.GetAddressOf());

        if (FAILED(result))
        {
            return result;
        }

        Microsoft::WRL::ComPtr<ID3D11ShaderResourceView> imageView;

        result = m_device->CreateShaderResourceView(
            texture.Get(),
            nullptr,
            imageView.GetAddressOf());

        if (FAILED(result))
        {
            return result;
        }

        // 생성에 실패하면 현재 표시 중인 이미지를 유지한다.
        StopAnimation();
        m_imageView = std::move(imageView);
        m_imageFormat = format;

        m_camera.SetImageSize(width, height);
        m_fitToView = true;
        m_camera.Fit();

        return S_OK;
    }
}
