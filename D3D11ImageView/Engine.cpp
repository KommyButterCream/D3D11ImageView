#include "Engine.h"
#include "ImageLayer.h"
#include "FrameContext.h"

#include <memory>    // for std::unique_ptr, std::make_unique
#include <vector>    // for std::vector
#include <utility>   // for std::move
#include <cstdint>   // for std::uint8_t
#include <span>      // for std::span
#include <algorithm> // for std::min
#include <cmath>     // for std::isfinite, std::lerp, std::hypot, std::exp, std::expm1, std::log

#pragma comment(lib, "D3D11.lib")

namespace D3D11ImageView
{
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

        D3D11_TEXTURE2D_DESC backBufferDescription{};
        backBuffer->GetDesc(&backBufferDescription);

        auto imageLayer = std::make_unique<ImageLayer>();

        result = imageLayer->Initialize(*device.Get());

        if (FAILED(result))
        {
            return result;
        }

        std::vector<std::unique_ptr<Layer>> layers;

        ImageLayer* imageLayerPointer = imageLayer.get();
        layers.push_back(std::move(imageLayer));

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

        m_layers = std::move(layers);
        m_imageLayer = imageLayerPointer;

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

        m_imageLayer = nullptr;

        for (auto& layer : m_layers)
        {
            layer->Shutdown();
        }

        m_layers.clear();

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
        if (!m_context || !m_swapChain || !m_renderTargetView)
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

        if (description.Width == 0 || description.Height == 0)
        {
            return E_UNEXPECTED;
        }

        const FrameContext frameContext
        {
            *m_context.Get(),
            m_camera,
            description.Width,
            description.Height
        };

        for (const auto& layer : m_layers)
        {
            if (!layer->IsVisible())
            {
                continue;
            }

            const HRESULT renderResult = layer->Render(frameContext);

            if (FAILED(renderResult))
            {
                return renderResult;
            }
        }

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

        if (HasImage() && m_fitToView)
        {
            m_camera.Fit();
        }

        return S_OK;
    }

    bool Engine::HasImage() const noexcept
    {
        return m_imageLayer != nullptr && m_imageLayer->HasImage();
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

        if (m_imageLayer != nullptr)
        {
            m_imageLayer->ClearImage();
        }

        m_camera.SetImageSize(0, 0);
        m_fitToView = true;
    }

    bool Engine::FitImage() noexcept
    {
        if (!HasImage() || !m_camera.Fit())
        {
            return false;
        }

        StopAnimation();
        m_fitToView = true;

        return true;
    }

    bool Engine::SetImageVisible(bool visible) noexcept
    {
        if (m_imageLayer == nullptr || m_imageLayer->IsVisible() == visible)
        {
            return false;
        }

        m_imageLayer->SetVisible(visible);
        return true;
    }

    bool Engine::IsImageVisible() const noexcept
    {
        return m_imageLayer != nullptr && m_imageLayer->IsVisible();
    }

    bool Engine::ActualSize() noexcept
    {
        if (!HasImage() || !m_camera.ActualSize())
        {
            return false;
        }

        StopAnimation();
        m_fitToView = false;

        return true;
    }

    bool Engine::ZoomAt(Point2D viewPoint, double factor) noexcept
    {
        if (!HasImage() ||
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
        if (!HasImage() || !m_camera.PanBy(viewDelta))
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
        if (!m_panInertiaEnabled || !HasImage() ||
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
        if (m_imageLayer == nullptr)
        {
            return E_UNEXPECTED;
        }

        HRESULT result = E_INVALIDARG;

        switch (format)
        {
        case DXGI_FORMAT_B8G8R8A8_UNORM:
            result = m_imageLayer->SetImageBGRA8(
                width, height, stride, pixels);
            break;

        case DXGI_FORMAT_R8_UNORM:
            result = m_imageLayer->SetImageGray8(
                width, height, stride, pixels);
            break;

        default:
            return E_INVALIDARG;
        }

        if (FAILED(result))
        {
            return result;
        }

        StopAnimation();

        m_camera.SetImageSize(width, height);

        m_fitToView = true;
        m_camera.Fit();

        return S_OK;
    }
}
