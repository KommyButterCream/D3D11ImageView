#include "ROI.h"
#include "Engine.h"
#include "ImageLayer.h"
#include "FrameContext.h"
#include "ROILayer.h"
#include "UILayer.h"

#include <memory>    // for std::unique_ptr, std::make_unique
#include <new>       // for std::bad_alloc
#include <vector>    // for std::vector
#include <utility>   // for std::move
#include <cstdint>   // for std::uint8_t, std::uint64_t
#include <optional> // for std::optional
#include <span>      // for std::span
#include <algorithm> // for std::min
#include <cmath>     // for std::isfinite, std::lerp, std::hypot, std::exp, std::expm1, std::log

#pragma comment(lib, "D3D11.lib")
#pragma comment(lib, "D2D1.lib")
#pragma comment(lib, "Dwrite.lib")

namespace D3D11ImageView
{
    static HRESULT RenderLayerSafely(Layer& layer, const FrameContext& frameContext) noexcept
    {
        // 사용자 코드의 예외를 변환해 D2D EndDraw가 반드시 실행되도록 한다.
        try
        {
            return layer.Render(frameContext);
        }
        catch (const std::bad_alloc&)
        {
            return E_OUTOFMEMORY;
        }
        catch (...)
        {
            return E_FAIL;
        }
    }

    static HRESULT CreateD2DTargetBitmap(
        ID2D1DeviceContext& context,
        ID3D11Texture2D& backBuffer,
        Microsoft::WRL::ComPtr<ID2D1Bitmap1>& targetBitmap)
    {
        Microsoft::WRL::ComPtr<IDXGISurface> surface;

        HRESULT result = backBuffer.QueryInterface(IID_PPV_ARGS(surface.GetAddressOf()));

        if (FAILED(result))
        {
            return result;
        }

        D2D1_BITMAP_PROPERTIES1 properties{};
        properties.pixelFormat.format = DXGI_FORMAT_B8G8R8A8_UNORM;
        properties.pixelFormat.alphaMode = D2D1_ALPHA_MODE_IGNORE;
        properties.dpiX = 96.0f;
        properties.dpiY = 96.0f;
        properties.bitmapOptions = D2D1_BITMAP_OPTIONS_TARGET | D2D1_BITMAP_OPTIONS_CANNOT_DRAW;

        Microsoft::WRL::ComPtr<ID2D1Bitmap1> bitmap;

        result = context.CreateBitmapFromDxgiSurface(
            surface.Get(),
            &properties,
            bitmap.GetAddressOf());

        if (FAILED(result))
        {
            return result;
        }

        targetBitmap = std::move(bitmap);

        return S_OK;
    }

    Engine::Engine() = default;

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

        D2D1_FACTORY_OPTIONS factoryOptions{};

        Microsoft::WRL::ComPtr<ID2D1Factory1> d2dFactory;

        result = D2D1CreateFactory(
            D2D1_FACTORY_TYPE_SINGLE_THREADED,
            factoryOptions,
            d2dFactory.GetAddressOf());

        if (FAILED(result))
        {
            return result;
        }

        Microsoft::WRL::ComPtr<ID2D1Device> d2dDevice;

        result = d2dFactory->CreateDevice(
            dxgiDevice.Get(),
            d2dDevice.GetAddressOf());

        if (FAILED(result))
        {
            return result;
        }

        Microsoft::WRL::ComPtr<ID2D1DeviceContext> d2dContext;

        result = d2dDevice->CreateDeviceContext(
            D2D1_DEVICE_CONTEXT_OPTIONS_NONE,
            d2dContext.GetAddressOf());

        if (FAILED(result))
        {
            return result;
        }

        Microsoft::WRL::ComPtr<IDWriteFactory> writeFactory;

        result = DWriteCreateFactory(
            DWRITE_FACTORY_TYPE_SHARED,
            __uuidof(IDWriteFactory),
            reinterpret_cast<IUnknown**>(writeFactory.GetAddressOf()));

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

        Microsoft::WRL::ComPtr<ID2D1Bitmap1> d2dTargetBitmap;

        result = CreateD2DTargetBitmap(
            *d2dContext.Get(),
            *backBuffer.Get(),
            d2dTargetBitmap);

        if (FAILED(result))
        {
            return result;
        }

        auto imageLayer = std::make_unique<ImageLayer>();

        result = imageLayer->Initialize(*device.Get());

        if (FAILED(result))
        {
            return result;
        }

        std::vector<std::unique_ptr<Layer>> layers;

        ImageLayer* imageLayerPointer = imageLayer.get();
        layers.push_back(std::move(imageLayer));

        auto roiLayer = std::make_unique<ROILayer>();

        result = roiLayer->Initialize(*device.Get());

        if (FAILED(result))
        {
            return result;
        }

        ROILayer* roiLayerPointer = roiLayer.get();
        layers.push_back(std::move(roiLayer));

        auto uiLayer = std::make_unique<UILayer>();

        result = uiLayer->Initialize(*device.Get());

        if (FAILED(result))
        {
            return result;
        }

        UILayer* uiLayerPointer = uiLayer.get();
        layers.push_back(std::move(uiLayer));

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

        m_d2dFactory = std::move(d2dFactory);
        m_d2dDevice = std::move(d2dDevice);
        m_d2dContext = std::move(d2dContext);
        m_d2dTargetBitmap = std::move(d2dTargetBitmap);
        m_writeFactory = std::move(writeFactory);

        m_d2dContext->SetDpi(96.0f, 96.0f);
        m_d2dContext->SetTarget(m_d2dTargetBitmap.Get());

        m_layers = std::move(layers);
        m_imageLayer = imageLayerPointer;
        m_roiLayer = roiLayerPointer;
        m_uiLayer = uiLayerPointer;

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
        m_roiLayer = nullptr;
        m_uiLayer = nullptr;

        for (auto& layer : m_layers)
        {
            layer->Shutdown();
        }

        m_layers.clear();

        if (m_d2dContext)
        {
            // 출력 대상에 대한 참조를 먼저 끊는다.
            m_d2dContext->SetTarget(nullptr);
        }

        m_d2dTargetBitmap.Reset();
        m_d2dContext.Reset();
        m_d2dDevice.Reset();
        m_d2dFactory.Reset();
        m_writeFactory.Reset();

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

    HRESULT Engine::SetLodWakeEvent(HANDLE wakeEvent) noexcept
    {
        if (m_imageLayer == nullptr)
        {
            return E_UNEXPECTED;
        }

        return m_imageLayer->SetLodWakeEvent(wakeEvent);
    }

    HRESULT Engine::CollectLodResults(bool& changed) noexcept
    {
        changed = false;

        if (m_imageLayer == nullptr)
        {
            return E_UNEXPECTED;
        }

        return m_imageLayer->CollectLodResults(changed);
    }

    bool Engine::HasPendingTileUploads() const noexcept
    {
        return m_imageLayer != nullptr && m_imageLayer->HasPendingTileUploads();
    }

    HRESULT Engine::AddLayer(std::unique_ptr<Layer> layer)
    {
        if (!layer)
        {
            return E_INVALIDARG;
        }

        if (!m_device || !m_swapChain || !m_d2dContext || m_layers.empty())
        {
            return E_UNEXPECTED;
        }

        try
        {
            const HRESULT result = layer->Initialize(*m_device.Get());
            if (FAILED(result))
            {
                layer->Shutdown();
                return result;
            }

            // 사용자 레이어의 등록 순서를 유지하고 마지막 자리는 항상 UILayer에 남긴다.
            m_layers.insert(m_layers.end() - 1, std::move(layer));
        }
        catch (const std::bad_alloc&)
        {
            // 목록 확장 실패 시 소유권은 아직 지역 변수에 남아 있다.
            if (layer)
            {
                layer->Shutdown();
            }
            return E_OUTOFMEMORY;
        }
        catch (...)
        {
            if (layer)
            {
                layer->Shutdown();
            }
            return E_FAIL;
        }

        return S_OK;
    }

    void Engine::SetInspector(Point2D point) noexcept
    {
        if (m_uiLayer)
        {
            m_uiLayer->SetInspector(point, m_imageLayer);
        }
    }

    void Engine::SetCrosshair(Point2D point, D2D1_COLOR_F color) noexcept
    {
        if (m_uiLayer)
        {
            m_uiLayer->SetCrosshair(point, color);
        }
    }

    void Engine::OpenContextMenu(Point2D position, const UI::MenuLayout* layout) noexcept
    {
        if (m_uiLayer)
        {
            // 메뉴가 마우스 이동을 받는 동안 이전 ROI 강조가 남지 않도록 한다.
            if (m_roiLayer)
            {
                m_roiLayer->Edit(
                    EditAction::Leave,
                    m_camera,
                    position,
                    1.0);
            }

            m_uiLayer->OpenContextMenu(position, layout);
        }
    }

    void Engine::CloseContextMenu() noexcept
    {
        if (m_uiLayer)
        {
            m_uiLayer->CloseContextMenu();
        }
    }

    void Engine::MenuInput(UI::MenuAction action, int index) noexcept
    {
        if (m_uiLayer)
        {
            m_uiLayer->MenuInput(action, index);
        }
    }

    HRESULT Engine::AddROI(ROIInfo&& data) noexcept
    {
        if (m_roiLayer == nullptr)
        {
            return E_UNEXPECTED;
        }

        return m_roiLayer->AddROI(std::move(data));
    }

    HRESULT Engine::UpdateROI(ROIInfo&& data) noexcept
    {
        if (m_roiLayer == nullptr)
        {
            return E_UNEXPECTED;
        }

        return m_roiLayer->UpdateROI(std::move(data));
    }

    HRESULT Engine::RemoveROI(ROIId id) noexcept
    {
        if (m_roiLayer == nullptr)
        {
            return E_UNEXPECTED;
        }

        return m_roiLayer->RemoveROI(id);
    }

    HRESULT Engine::ClearROIs() noexcept
    {
        if (m_roiLayer == nullptr)
        {
            return E_UNEXPECTED;
        }

        m_roiLayer->ClearROIs();

        return S_OK;
    }

    HRESULT Engine::SetSelectedROI(ROIId id) noexcept
    {
        if (m_roiLayer == nullptr)
        {
            return E_UNEXPECTED;
        }

        return m_roiLayer->SetSelectedROI(id);
    }

    HRESULT Engine::GetSelectedROI(ROIId& id) const noexcept
    {
        id = InvalidROIId;

        if (m_roiLayer == nullptr)
        {
            return E_UNEXPECTED;
        }

        id = m_roiLayer->GetSelectedROI();

        return S_OK;
    }

    HRESULT Engine::QueryROI(ROIQuery query, ROIId id, ROIVisitor visitor, void* user) noexcept
    {
        return m_roiLayer ? m_roiLayer->QueryROI(query, id, visitor, user) : E_UNEXPECTED;
    }

    HRESULT Engine::SetROIEditMode(ROIEditMode mode) noexcept
    {
        return m_roiLayer ? m_roiLayer->SetROIEditMode(mode) : E_UNEXPECTED;
    }

    HRESULT Engine::SetROIChangeCallback(ROIVisitor visitor, void* user) noexcept
    {
        return m_roiLayer ? m_roiLayer->SetROIChangeCallback(visitor, user) : E_UNEXPECTED;
    }

    HRESULT Engine::EditROI(EditAction action, Point2D point, double dpi) noexcept
    {
        if (!m_roiLayer)
        {
            return E_UNEXPECTED;
        }

        if (action == EditAction::Down)
        {
            StopAnimation();
        }

        return m_roiLayer->Edit(action, m_camera, point, dpi);
    }

    HRESULT Engine::SelectROIAt(Point2D viewPoint, double dpiScale) noexcept
    {
        if (m_roiLayer == nullptr)
        {
            return E_UNEXPECTED;
        }

        if (!std::isfinite(viewPoint.m_x) ||
            !std::isfinite(viewPoint.m_y) ||
            !std::isfinite(dpiScale) ||
            dpiScale <= 0.0)
        {
            return E_INVALIDARG;
        }

        ROIId selectedId = InvalidROIId;

        // 이미지가 없으면 화면에 표시하지 않는 ROI도 선택하지 않는다.
        if (HasImage())
        {
            selectedId = m_roiLayer->HitTest(
                m_camera,
                viewPoint,
                dpiScale);
        }

        return m_roiLayer->SetSelectedROI(selectedId);
    }

    bool Engine::Update(double deltaSeconds) noexcept
    {
        // 두 애니메이션 모두 갱신한 뒤 다음 프레임이 필요한지 판단한다.
        const bool camera = UpdateCamera(deltaSeconds);
        const bool ui = m_uiLayer && m_uiLayer->IsVisible() && m_uiLayer->Update(deltaSeconds);

        return camera || ui;
    }

    bool Engine::UpdateCamera(double deltaSeconds) noexcept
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
            !m_d2dContext || !m_d2dTargetBitmap || !m_writeFactory)
        {
            return E_UNEXPECTED;
        }

        DXGI_SWAP_CHAIN_DESC1 description{};

        const HRESULT result = m_swapChain->GetDesc1(&description);

        if (FAILED(result))
        {
            return result;
        }

        if (description.Width == 0 || description.Height == 0)
        {
            return E_UNEXPECTED;
        }

        D3D11_VIEWPORT viewport{};
        viewport.TopLeftX = 0.0f;
        viewport.TopLeftY = 0.0f;
        viewport.Width = static_cast<float>(description.Width);
        viewport.Height = static_cast<float>(description.Height);
        viewport.MinDepth = 0.0f;
        viewport.MaxDepth = 1.0f;

        constexpr float clearColor[] =
        {
            24.0f / 255.0f,
            25.0f / 255.0f,
            28.0f / 255.0f,
            1.0f
        };

        // 배경은 프레임 시작 시 한 번만 지운다.
        m_context->ClearRenderTargetView(m_renderTargetView.Get(), clearColor);

        HWND window = nullptr;

        const HRESULT windowResult = m_swapChain->GetHwnd(&window);

        if (FAILED(windowResult))
        {
            return windowResult;
        }

        const UINT dpi = GetDpiForWindow(window);

        if (dpi == 0)
        {
            return E_FAIL;
        }

        const float dpiScale = static_cast<float>(dpi) / 96.0f;

        const FrameContext frameContext
        {
            *m_context.Get(),
            m_camera,
            description.Width,
            description.Height,
            *m_d2dContext.Get(),
            *m_writeFactory.Get(),
            dpiScale
        };

        for (const auto& layer : m_layers)
        {
            if (!layer->IsVisible())
            {
                continue;
            }

            HRESULT renderResult = S_OK;

            switch (layer->GetRenderApi())
            {
            case RenderApi::D3D11:
            {
                m_context->ClearState();

                ID3D11RenderTargetView* renderTarget = m_renderTargetView.Get();

                m_context->OMSetRenderTargets(
                    1,
                    &renderTarget,
                    nullptr);

                m_context->RSSetViewports(1, &viewport);

                renderResult = RenderLayerSafely(*layer, frameContext);

                break;
            }

            case RenderApi::D2D:
            {
                m_context->OMSetRenderTargets(0, nullptr, nullptr);

                m_d2dContext->SetTarget(m_d2dTargetBitmap.Get());
                m_d2dContext->SetDpi(96.0f, 96.0f);
                m_d2dContext->SetUnitMode(D2D1_UNIT_MODE_DIPS);

                constexpr D2D1_MATRIX_3X2_F identity
                {
                    1.0f, 0.0f,
                    0.0f, 1.0f,
                    0.0f, 0.0f
                };

                m_d2dContext->SetTransform(identity);
                m_d2dContext->SetAntialiasMode(D2D1_ANTIALIAS_MODE_PER_PRIMITIVE);
                m_d2dContext->SetTextAntialiasMode(D2D1_TEXT_ANTIALIAS_MODE_DEFAULT);
                m_d2dContext->SetPrimitiveBlend(D2D1_PRIMITIVE_BLEND_SOURCE_OVER);

                m_d2dContext->BeginDraw();

                renderResult = RenderLayerSafely(*layer, frameContext);

                const HRESULT endResult = m_d2dContext->EndDraw();

                if (FAILED(renderResult))
                {
                    return renderResult;
                }

                if (FAILED(endResult))
                {
                    return endResult;
                }

                break;
            }

            default:
                return E_INVALIDARG;
            }

            if (FAILED(renderResult))
            {
                return renderResult;
            }
        }

        return m_swapChain->Present(1, 0);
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

    HRESULT Engine::Resize(UINT width, UINT height)
    {
        if (!m_device || !m_context || !m_swapChain || !m_d2dContext)
        {
            return E_UNEXPECTED;
        }

        // 카메라 크기는 백 버퍼와 렌더 타깃 생성이 성공한 뒤에만 갱신된다.
        if (width == 0 || height == 0 || m_camera.IsViewSize(width, height))
        {
            return S_OK;
        }

        StopAnimation();

        // 컨텍스트와 멤버가 보유한 백 버퍼 참조를 먼저 해제한다.
        m_context->OMSetRenderTargets(0, nullptr, nullptr);
        m_d2dContext->SetTarget(nullptr);

        m_d2dTargetBitmap.Reset();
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

        Microsoft::WRL::ComPtr<ID2D1Bitmap1> d2dTargetBitmap;

        result = CreateD2DTargetBitmap(
            *m_d2dContext.Get(),
            *backBuffer.Get(),
            d2dTargetBitmap);

        if (FAILED(result))
        {
            return result;
        }

        m_renderTargetView = std::move(renderTargetView);
        m_d2dTargetBitmap = std::move(d2dTargetBitmap);
        m_d2dContext->SetTarget(m_d2dTargetBitmap.Get());

        m_camera.SetViewSize(width, height);

        if (HasImage() && m_fitToView)
        {
            m_camera.Fit();
        }

        return S_OK;
    }

    HRESULT Engine::SetImageTexture(ID3D11Texture2D* texture)
    {
        if (!m_context || m_imageLayer == nullptr)
        {
            return E_UNEXPECTED;
        }

        const HRESULT result = m_imageLayer->SetImageTexture(*m_context.Get(), texture);

        if (FAILED(result))
        {
            return result;
        }

        UpdateCameraForImage(true);

        return S_OK;
    }

    HRESULT Engine::RegisterTexturePool(std::uint64_t poolGeneration, std::span<const TexturePoolSlot> slots, TextureHandleKind kind) noexcept
    {
        if (m_imageLayer == nullptr)
        {
            return E_UNEXPECTED;
        }

        return m_imageLayer->RegisterTexturePool(poolGeneration, slots, kind);
    }

    FrameReturnInfo Engine::CopyTextureFrame(const SharedFrameId& frame) noexcept
    {
        if (!m_context || m_imageLayer == nullptr)
        {
            FrameReturnInfo info{};
            info.m_frame = frame;
            info.m_reason = FrameReturnReason::Failed;
            info.m_result = E_UNEXPECTED;

            return info;
        }

        const bool hadImage = m_imageLayer->HasImage();
        const UINT previousWidth = m_imageLayer->GetImageWidth();
        const UINT previousHeight = m_imageLayer->GetImageHeight();

        const FrameReturnInfo info = m_imageLayer->CopyTextureFrame(*m_context.Get(), frame);

        if (info.m_reason != FrameReturnReason::Copied || FAILED(info.m_result))
        {
            return info;
        }

        const UINT width = m_imageLayer->GetImageWidth();
        const UINT height = m_imageLayer->GetImageHeight();

        // 같은 크기의 새 프레임은 사용자의 줌·팬과 애니메이션을 유지한다.
        UpdateCameraForImage(!hadImage || width != previousWidth || height != previousHeight);

        return info;
    }

    FrameReturnInfo Engine::DiscardTextureFrame(const SharedFrameId& frame, FrameReturnReason reason) noexcept
    {
        if (m_imageLayer == nullptr)
        {
            return {frame, FrameReturnReason::Failed, E_UNEXPECTED};
        }

        return m_imageLayer->DiscardTextureFrame(frame, reason);
    }

    HRESULT Engine::GetPoolSyncError() const noexcept
    {
        return m_imageLayer ? m_imageLayer->GetPoolSyncError() : E_UNEXPECTED;
    }

    HRESULT Engine::UnregisterTexturePool(std::uint64_t poolGeneration) noexcept
    {
        if (m_imageLayer == nullptr)
        {
            return E_UNEXPECTED;
        }

        const HRESULT result = m_imageLayer->UnregisterTexturePool(poolGeneration);
        if (SUCCEEDED(result) && m_context)
        {
            // 공유 리소스의 지연 파괴를 진행한다. GPU 완료 대기는 아니다.
            m_context->Flush();
        }

        return result;
    }

    HRESULT Engine::SetImageSharedTexture(HANDLE sharedHandle, UINT64 acquireKey, UINT64 releaseKey)
    {
        if (!m_context || m_imageLayer == nullptr)
        {
            return E_UNEXPECTED;
        }

        const bool hadImage = m_imageLayer->HasImage();
        const UINT previousWidth = m_imageLayer->GetImageWidth();
        const UINT previousHeight = m_imageLayer->GetImageHeight();

        const HRESULT result = m_imageLayer->SetImageSharedTexture(
            *m_context.Get(),
            sharedHandle,
            acquireKey,
            releaseKey);

        if (FAILED(result))
        {
            return result;
        }

        const UINT width = m_imageLayer->GetImageWidth();
        const UINT height = m_imageLayer->GetImageHeight();

        // 같은 크기의 새 프레임은 사용자의 줌·팬과 애니메이션을 유지한다.
        UpdateCameraForImage(!hadImage || width != previousWidth || height != previousHeight);

        return S_OK;
    }

    HRESULT Engine::GetDeviceRemovedReason() const noexcept
    {
        return m_device ? m_device->GetDeviceRemovedReason() : E_UNEXPECTED;
    }

    SharedImage Engine::OriginalImage() const noexcept
    {
        return m_imageLayer ? m_imageLayer->OriginalImage() : nullptr;
    }

    void Engine::SetCpuLodBudgetBytes(std::optional<std::uint64_t> bytes) noexcept
    {
        if (m_imageLayer)
        {
            m_imageLayer->SetCpuLodBudgetBytes(bytes);
        }
    }

    HRESULT Engine::SetOwnedImage(ImageData image)
    {
        if (!m_imageLayer)
        {
            return E_UNEXPECTED;
        }

        const HRESULT result = m_imageLayer->SetOwnedImage(std::move(image));

        if (SUCCEEDED(result))
        {
            UpdateCameraForImage(true);
        }

        return result;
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

    void Engine::StopAnimation() noexcept
    {
        // 목표 배율로 이동하지 않고 현재 화면 상태에서 멈춘다.
        m_zoomAnimation = ZoomAnimation{};
        m_panInertia = PanInertia{};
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

    bool Engine::HasImage() const noexcept
    {
        return m_imageLayer != nullptr && m_imageLayer->HasImage();
    }

    void Engine::UpdateCameraForImage(bool fitToView) noexcept
    {
        // 이미지 갱신 성공 후 호출한다. false이면 카메라와 애니메이션을 유지한다.
        if (!fitToView)
        {
            return;
        }

        StopAnimation();
        m_camera.SetImageSize(m_imageLayer->GetImageWidth(), m_imageLayer->GetImageHeight());
        m_fitToView = true;
        m_camera.Fit();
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

        UpdateCameraForImage(true);

        return S_OK;
    }

}
