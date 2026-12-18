#include "ImageLayer.h"

#include "ImageShaderSource.h"

#include <d3dcompiler.h> // for D3DCompile, ID3DBlob, D3DCOMPILE_* 플래그
#include <d3d11_1.h> // for ID3D11Device1
#include <dxgi.h> // for IDXGIKeyedMutex

#include <cstdio>  // for std::fprintf, std::fwrite, stderr
#include <utility> // for std::move
#include <cstddef>  // for offsetof, std::size_t
#include <iterator> // for std::size
#include <cstdint> // for std::uint8_t, std::uint32_t, std::uint64_t
#include <span>    // for std::span
#include <new> // for std::bad_alloc
#include <vector> // for std::vector
#include <cmath> // for std::isfinite, std::ldexp
#include <chrono> // for std::chrono::steady_clock, std::chrono::milliseconds

#pragma comment(lib, "D3DCompiler.lib")
#pragma comment(lib, "OneCore.lib")

namespace D3D11ImageView
{
    namespace
    {
        // 타일 경계를 확인할 때만 true로 바꾸고 다시 빌드한다.
        constexpr bool renderWireFrame = true;

        bool IsSupportedImageTexture(const D3D11_TEXTURE2D_DESC& desc) noexcept
        {
            return desc.Width != 0 && desc.Height != 0 &&
                desc.MipLevels == 1 && desc.ArraySize == 1 &&
                desc.SampleDesc.Count == 1 && desc.SampleDesc.Quality == 0 &&
                (desc.Format == DXGI_FORMAT_B8G8R8A8_UNORM || desc.Format == DXGI_FORMAT_R8_UNORM);
        }

        struct Vertex
        {
            float m_x;
            float m_y;
            float m_u;
            float m_v;
        };

        struct ImageTransform
        {
            // 화면에서 그릴 위치와 크기
            float m_scaleX;
            float m_scaleY;
            float m_offsetX;
            float m_offsetY;

            // 텍스처에서 사용할 부분
            float m_uvScaleX;
            float m_uvScaleY;
            float m_uvOffsetX;
            float m_uvOffsetY;
        };

        // HLSL의 float2 네 개와 동일한 메모리 배치를 유지한다.
        static_assert(sizeof(ImageTransform) == 32);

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

            // 컴파일에 성공했더라도 경고 메시지가 있을 수 있다.
            if (diagnostics)
            {
                std::fprintf(
                    stderr,
                    "Shader diagnostics [%s]:\n",
                    entryPoint);

                std::fwrite(
                    diagnostics->GetBufferPointer(),
                    1,
                    diagnostics->GetBufferSize(),
                    stderr);

                std::fprintf(stderr, "\n");
            }

            if (FAILED(result))
            {
                std::fprintf(
                    stderr,
                    "Shader compilation failed [%s] (HRESULT: 0x%08lX).\n",
                    entryPoint,
                    static_cast<unsigned long>(result));

                return result;
            }

            // 성공했을 때만 호출자가 가진 바이트코드를 교체한다.
            bytecode = std::move(compiled);

            return S_OK;
        }
    }

    ImageLayer::~ImageLayer() noexcept
    {
        Shutdown();
    }

    HRESULT ImageLayer::Initialize(ID3D11Device& device)
    {
        if (m_device)
        {
            // 이미 초기화한 레이어를 중복 초기화하는 경우
            return E_UNEXPECTED;
        }

        Microsoft::WRL::ComPtr<ID3DBlob> vertexShaderBytecode;

        HRESULT result = CompileImageShader("VSMain", "vs_5_0", vertexShaderBytecode);

        if (FAILED(result))
        {
            return result;
        }

        Microsoft::WRL::ComPtr<ID3D11VertexShader> vertexShader;

        result = device.CreateVertexShader(
            vertexShaderBytecode->GetBufferPointer(),
            vertexShaderBytecode->GetBufferSize(),
            nullptr,
            vertexShader.GetAddressOf());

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

        Microsoft::WRL::ComPtr<ID3D11PixelShader> pixelShader;

        result = device.CreatePixelShader(
            pixelShaderBytecode->GetBufferPointer(),
            pixelShaderBytecode->GetBufferSize(),
            nullptr,
            pixelShader.GetAddressOf());

        if (FAILED(result))
        {
            return result;
        }

        Microsoft::WRL::ComPtr<ID3DBlob> grayPixelShaderBytecode;

        result = CompileImageShader("PSGrayMain", "ps_5_0", grayPixelShaderBytecode);

        if (FAILED(result))
        {
            return result;
        }

        Microsoft::WRL::ComPtr<ID3D11PixelShader> grayPixelShader;

        result = device.CreatePixelShader(
            grayPixelShaderBytecode->GetBufferPointer(),
            grayPixelShaderBytecode->GetBufferSize(),
            nullptr,
            grayPixelShader.GetAddressOf());

        if (FAILED(result))
        {
            return result;
        }

        Microsoft::WRL::ComPtr<ID3D11PixelShader> wirePixelShader;

        if constexpr (renderWireFrame)
        {
            Microsoft::WRL::ComPtr<ID3DBlob> WireFraneShaderBytecode;

            result = CompileImageShader("PSWireMain", "ps_5_0", WireFraneShaderBytecode);

            if (FAILED(result))
            {
                return result;
            }

            result = device.CreatePixelShader(
                WireFraneShaderBytecode->GetBufferPointer(),
                WireFraneShaderBytecode->GetBufferSize(),
                nullptr, 
                wirePixelShader.GetAddressOf());

            if (FAILED(result))
            {
                return result;
            }
        }

        // 위치는 이미지 사각형 안에서의 비율, Y 아래쪽 양수
        constexpr Vertex vertices[]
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

        result = device.CreateBuffer(
            &bufferDescription,
            &initialData,
            vertexBuffer.GetAddressOf());

        if (FAILED(result))
        {
            return result;
        }

        const D3D11_INPUT_ELEMENT_DESC inputElements[]
        {
            {
                "POSITION",
                0,
                DXGI_FORMAT_R32G32_FLOAT,
                0,
                static_cast<UINT>(offsetof(Vertex, m_x)),
                D3D11_INPUT_PER_VERTEX_DATA,
                0
            },
            {
                "TEXCOORD",
                0,
                DXGI_FORMAT_R32G32_FLOAT,
                0,
                static_cast<UINT>(offsetof(Vertex, m_u)),
                D3D11_INPUT_PER_VERTEX_DATA,
                0
            }
        };

        Microsoft::WRL::ComPtr<ID3D11InputLayout> inputLayout;

        result = device.CreateInputLayout(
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

        samplerDescription.Filter = D3D11_FILTER_MIN_MAG_LINEAR_MIP_POINT; // D3D11_FILTER_MIN_MAG_MIP_POINT
        samplerDescription.AddressU = D3D11_TEXTURE_ADDRESS_CLAMP;
        samplerDescription.AddressV = D3D11_TEXTURE_ADDRESS_CLAMP;
        samplerDescription.AddressW = D3D11_TEXTURE_ADDRESS_CLAMP;
        samplerDescription.MipLODBias = 0.0f;
        samplerDescription.MaxAnisotropy = 1;
        samplerDescription.ComparisonFunc = D3D11_COMPARISON_NEVER;
        samplerDescription.MinLOD = 0.0f;
        samplerDescription.MaxLOD = 0.0f;

        Microsoft::WRL::ComPtr<ID3D11SamplerState> imageSampler;

        result = device.CreateSamplerState(&samplerDescription, imageSampler.GetAddressOf());

        if (FAILED(result))
        {
            return result;
        }

        D3D11_BUFFER_DESC transformDescription{};
        transformDescription.ByteWidth = static_cast<UINT>(sizeof(ImageTransform));
        transformDescription.Usage = D3D11_USAGE_DEFAULT;
        transformDescription.BindFlags = D3D11_BIND_CONSTANT_BUFFER;

        Microsoft::WRL::ComPtr<ID3D11Buffer> transformBuffer;

        result = device.CreateBuffer(&transformDescription, nullptr, transformBuffer.GetAddressOf());

        if (FAILED(result))
        {
            return result;
        }

        // 모든 자원 생성에 성공한 뒤 멤버에 소유권을 넘긴다.
        m_device = &device;

        m_vertexShader = std::move(vertexShader);
        m_pixelShader = std::move(pixelShader);
        m_grayPixelShader = std::move(grayPixelShader);
        m_wirePixelShader = std::move(wirePixelShader);

        m_vertexBuffer = std::move(vertexBuffer);
        m_inputLayout = std::move(inputLayout);

        m_imageSampler = std::move(imageSampler);
        m_transformBuffer = std::move(transformBuffer);

        return S_OK;
    }

    HRESULT ImageLayer::SetLodWakeEvent(HANDLE wakeEvent) noexcept
    {
        return m_tileCache.SetLodWakeEvent(wakeEvent);
    }

    HRESULT ImageLayer::CollectLodResults(bool& changed) noexcept
    {
        return m_tileCache.CollectLodResults(changed);
    }

    HRESULT ImageLayer::Render(const FrameContext& frameContext)
    {
        m_hasPendingTileUploads = false;

        if (!m_device || !m_vertexShader ||
            !m_pixelShader || !m_grayPixelShader ||
            !m_vertexBuffer || !m_inputLayout ||
            !m_imageSampler || !m_transformBuffer)
        {
            return E_UNEXPECTED;
        }

        if (!IsVisible() || !HasImage())
        {
            return S_OK;
        }

        if (frameContext.m_viewWidth == 0 || frameContext.m_viewHeight == 0)
        {
            return E_INVALIDARG;
        }

        auto& context = frameContext.m_context;
        const auto& camera = frameContext.m_camera;

        const double viewWidth = static_cast<double>(frameContext.m_viewWidth);
        const double viewHeight = static_cast<double>(frameContext.m_viewHeight);

        // 모든 타일과 단일 텍스처가 공통으로 사용하는 그리기 상태
        ID3D11Buffer* transformBuffer = m_transformBuffer.Get();
        context.VSSetConstantBuffers(0, 1, &transformBuffer);

        const UINT stride = static_cast<UINT>(sizeof(Vertex));
        const UINT offset = 0;

        ID3D11Buffer* vertexBuffer = m_vertexBuffer.Get();

        context.IASetVertexBuffers(
            0,
            1,
            &vertexBuffer,
            &stride,
            &offset);

        context.IASetInputLayout(m_inputLayout.Get());
        context.IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);

        context.VSSetShader(m_vertexShader.Get(), nullptr, 0);

        ID3D11PixelShader* pixelShader =
            m_imageFormat == DXGI_FORMAT_R8_UNORM
            ? m_grayPixelShader.Get() : m_pixelShader.Get();

        context.PSSetShader(pixelShader, nullptr, 0);

        ID3D11SamplerState* imageSampler = m_imageSampler.Get();
        context.PSSetSamplers(0, 1, &imageSampler);

        // 이미지 좌표의 사각형에 지정한 텍스처 영역을 그린다.
        const auto drawImageRegion = [&](
            ID3D11ShaderResourceView* imageView,
            double left,
            double top,
            double right,
            double bottom,
            float uvScaleX,
            float uvScaleY,
            float uvOffsetX,
            float uvOffsetY)
            {
                // 이미지 좌표계에서 뷰 좌표계로 변환
                const Point2D topLeft = camera.ImageToView({ left, top });
                const Point2D bottomRight = camera.ImageToView({ right, bottom });

                // 뷰 좌표를 NDC 로 변환 후 Camera Constant 버퍼에 복사 후 렌더링
                const ImageTransform transform
                {
                    static_cast<float>(2.0 * (bottomRight.m_x - topLeft.m_x) / viewWidth),
                    static_cast<float>(-2.0 * (bottomRight.m_y - topLeft.m_y) / viewHeight),
                    static_cast<float>(2.0 * topLeft.m_x / viewWidth - 1.0),
                    static_cast<float>(1.0 - 2.0 * topLeft.m_y / viewHeight),
                    uvScaleX,
                    uvScaleY,
                    uvOffsetX,
                    uvOffsetY
                };

                context.UpdateSubresource(
                    m_transformBuffer.Get(),
                    0,
                    nullptr,
                    &transform,
                    0,
                    0);

                context.PSSetShaderResources(0, 1, &imageView);
                context.Draw(6, 0);

                // 다음 타일 생성에 실패해도 이전 SRV가 바인딩된 채 남지 않게 한다.
                ID3D11ShaderResourceView* emptyView = nullptr;
                context.PSSetShaderResources(0, 1, &emptyView);

                if constexpr (renderWireFrame)
                {
                    if (m_tileCache.HasImage())
                    {
                        // 기존 사각형 정점을 재사용해 타일 안쪽에 화면 1픽셀 두께의 띠 네 개를 그린다.
                        // 삼각형 와이어프레임 모드와 달리 타일 내부의 대각선은 표시하지 않는다.
                        const float pixelX = static_cast<float>(2.0 / viewWidth);
                        const float pixelY = static_cast<float>(2.0 / viewHeight);
                        const float width = transform.m_scaleX < pixelX ? transform.m_scaleX : pixelX;
                        const float height = -transform.m_scaleY < pixelY ? -transform.m_scaleY : pixelY;

                        const ImageTransform borders[]
                        {
                            { transform.m_scaleX, -height, transform.m_offsetX, transform.m_offsetY },
                            { transform.m_scaleX, -height, transform.m_offsetX, transform.m_offsetY + transform.m_scaleY + height },
                            { width, transform.m_scaleY, transform.m_offsetX, transform.m_offsetY },
                            { width, transform.m_scaleY, transform.m_offsetX + transform.m_scaleX - width, transform.m_offsetY }
                        };

                        context.PSSetShader(m_wirePixelShader.Get(), nullptr, 0);

                        for (const auto& border : borders)
                        {
                            context.UpdateSubresource(m_transformBuffer.Get(), 0, nullptr, &border, 0, 0);
                            context.Draw(6, 0);
                        }

                        context.PSSetShader(pixelShader, nullptr, 0);
                    }
                }
            };
        

        if (m_tileCache.HasImage())
        {
            m_tileCache.BeginFrame();

            const std::uint32_t targetLevel = SelectLod(camera.GetZoom());
            const HRESULT requestResult = m_tileCache.RequestLod(targetLevel);
            if (FAILED(requestResult))
            {
                return requestResult;
            }

            std::uint32_t readyLevel = 0;
            if (!m_tileCache.TryGetReadyLod(targetLevel, readyLevel))
            {
                return E_UNEXPECTED;
            }

            if (!m_displayedLod)
            {
                m_displayedLod = readyLevel;
            }

            const Point2D visibleTopLeft = camera.ViewToImage({0.0, 0.0});
            const Point2D visibleBottomRight = camera.ViewToImage({viewWidth, viewHeight});
            constexpr std::uint32_t MaxTileUploadsPerFrame = 8;
            constexpr auto MaxTileUploadTime = std::chrono::milliseconds(2);
            std::uint32_t uploadedTileCount = 0;
            std::chrono::steady_clock::duration tileUploadTime{};

            const auto getRange = [&](std::uint32_t level, TileCache::LodSize& size, TileCache::TileRange& range)
            {
                if (!m_tileCache.TryGetLodSize(level, size))
                {
                    return false;
                }

                const double scaleX = static_cast<double>(m_imageWidth) / size.m_width;
                const double scaleY = static_cast<double>(m_imageHeight) / size.m_height;

                return m_tileCache.TryGetVisibleTileRange(
                    visibleTopLeft.m_x / scaleX, visibleTopLeft.m_y / scaleY,
                    visibleBottomRight.m_x / scaleX, visibleBottomRight.m_y / scaleY, range, level);
            };

            // 준비와 그리기를 분리하여 GPU 타일이 미완성인 LOD로 전환하지 않는다.
            const auto prepare = [&](std::uint32_t level, bool& complete) -> HRESULT
            {
                complete = true;

                TileCache::LodSize size{};
                TileCache::TileRange range{};

                if (!getRange(level, size, range))
                {
                    return S_OK;
                }

                for (std::uint32_t row = range.m_firstRow; row < range.m_endRow; ++row)
                {
                    for (std::uint32_t column = range.m_firstColumn; column < range.m_endColumn; ++column)
                    {
                        const TileCache::TileIndex index{column, row, level};
                        ID3D11ShaderResourceView* imageView = nullptr;

                        if (m_tileCache.TryGetCachedTile(index, imageView))
                        {
                            continue;
                        }

                        if (uploadedTileCount >= MaxTileUploadsPerFrame ||
                            (uploadedTileCount > 0 && tileUploadTime >= MaxTileUploadTime))
                        {
                            complete = false;
                            continue;
                        }

                        const auto begin = std::chrono::steady_clock::now();
                        const HRESULT result = m_tileCache.GetOrCreateTile(*m_device.Get(), index, imageView);
                        tileUploadTime += std::chrono::steady_clock::now() - begin;

                        if (FAILED(result))
                        {
                            return result;
                        }

                        ++uploadedTileCount;
                    }
                }

                return S_OK;
            };

            // 새 LOD 준비를 우선하되 이전 LOD의 보이는 타일도 보호한다.
            bool readyComplete = false;
            HRESULT prepareResult = prepare(readyLevel, readyComplete);

            if (FAILED(prepareResult))
            {
                return prepareResult;
            }

            if (readyComplete)
            {
                m_displayedLod = readyLevel;

                if (!m_fallbackLod || readyLevel > *m_fallbackLod)
                {
                    m_fallbackLod = readyLevel;
                }
            }

            m_hasPendingTileUploads = !readyComplete;
            bool displayComplete = readyComplete;

            if (*m_displayedLod != readyLevel)
            {
                prepareResult = prepare(*m_displayedLod, displayComplete);
                if (FAILED(prepareResult))
                {
                    return prepareResult;
                }

                m_hasPendingTileUploads = m_hasPendingTileUploads || !displayComplete;
            }

            if (!displayComplete && m_fallbackLod && *m_fallbackLod != *m_displayedLod)
            {
                bool fallbackComplete = false;
                prepareResult = prepare(*m_fallbackLod, fallbackComplete);
               
                if (FAILED(prepareResult))
                {
                    return prepareResult;
                }

                if (fallbackComplete)
                {
                    m_displayedLod = *m_fallbackLod;
                }
            }

            // 같은 LOD의 가시 타일은 prepare에서 이미 보호했다.
            // 다른 LOD로 전환할 때는 줌을 되돌려도 빈 영역이 생기지 않도록 주변을 남긴다.
            if (m_fallbackLod && (*m_fallbackLod != readyLevel || *m_fallbackLod != *m_displayedLod))
            {
                TileCache::LodSize fallbackSize{};
                TileCache::TileRange fallbackRange{};

                if (getRange(*m_fallbackLod, fallbackSize, fallbackRange))
                {
                    m_tileCache.ProtectGpuTileRange(*m_fallbackLod, fallbackRange, 1);
                }
            }

            const std::uint32_t level = *m_displayedLod;
            TileCache::LodSize lodSize{};
            TileCache::TileRange range{};
            if (getRange(level, lodSize, range))
            {
                const double lodToImageX = static_cast<double>(m_imageWidth) / lodSize.m_width;
                const double lodToImageY = static_cast<double>(m_imageHeight) / lodSize.m_height;
                for (std::uint32_t row = range.m_firstRow; row < range.m_endRow; ++row)
                {
                    for (std::uint32_t column = range.m_firstColumn; column < range.m_endColumn; ++column)
                    {
                        const TileCache::TileIndex index{column, row, level};
                        ID3D11ShaderResourceView* imageView = nullptr;

                        if (!m_tileCache.TryGetCachedTile(index, imageView))
                        {
                            continue;
                        }

                        TileCache::TileRegion region{};
                        TileCache::TileRegion uploadRegion{};

                        if (!m_tileCache.TryGetTileRegion(index, region) ||
                            !m_tileCache.TryGetTileUploadRegion(index, uploadRegion))
                        {
                            return E_UNEXPECTED;
                        }

                        // 이미지 좌표
                        // 타일 영역은 LOD 좌표이므로, 카메라에 전달하기 전에 원본 좌표로 변환한다.
                        // LOD 좌표에서 이미지 원본 좌표로 갈 때는 곱한다.
                        const double left = static_cast<double>(region.m_x) * lodToImageX;
                        const double top = static_cast<double>(region.m_y) * lodToImageY;
                        const double right = (static_cast<double>(region.m_x) + region.m_width) * lodToImageX;
                        const double bottom = (static_cast<double>(region.m_y) + region.m_height) * lodToImageY;

                        // 확장 텍스처 안에서 원래 타일이 차지하는 범위를 구한다.
                        // 타일 경계의 선형 보간이 이어지도록 텍스처에 이웃 픽셀을 포함했다.
                        // 추가 픽셀은 보간에만 사용하고, 원래 타일 영역이 사각형에 대응하도록 UV를 보정한다.
                        const float textureWidth = static_cast<float>(uploadRegion.m_width);
                        const float textureHeight = static_cast<float>(uploadRegion.m_height);

                        const float uvScaleX = static_cast<float>(region.m_width) / textureWidth;
                        const float uvScaleY = static_cast<float>(region.m_height) / textureHeight;
                        const float uvOffsetX = static_cast<float>(region.m_x - uploadRegion.m_x) / textureWidth;
                        const float uvOffsetY = static_cast<float>(region.m_y - uploadRegion.m_y) / textureHeight;

                        drawImageRegion(
                            imageView,
                            left,
                            top,
                            right,
                            bottom,
                            uvScaleX,
                            uvScaleY,
                            uvOffsetX,
                            uvOffsetY);
                    }
                }
            }

            ID3D11ShaderResourceView* emptyView = nullptr;
            context.PSSetShaderResources(0, 1, &emptyView);
            m_tileCache.TrimGpuCache();
            m_tileCache.TrimCpuLods(level, readyLevel, m_fallbackLod.value_or(0));
        }
        else
        {
            // 외부 텍스쳐와 공유 풀 입력은 기존 단일 텍스쳐 경로를 사용
            drawImageRegion(
                m_imageSRV.Get(),
                0.0,
                0.0,
                static_cast<double>(m_imageWidth),
                static_cast<double>(m_imageHeight),
                1.0f,
                1.0f,
                0.0f,
                0.0f);
        }

        return S_OK;
    }

    void ImageLayer::Shutdown() noexcept
    {
        ClearImage();
        ClearTexturePool();

        m_transformBuffer.Reset();
        m_imageSampler.Reset();

        m_inputLayout.Reset();
        m_vertexBuffer.Reset();

        m_wirePixelShader.Reset();
        m_grayPixelShader.Reset();
        m_pixelShader.Reset();
        m_vertexShader.Reset();

        // 레이어의 GPU 자원 참조를 정리한 뒤 장치 참조도 해제한다.
        m_device.Reset();
    }

    HRESULT ImageLayer::SetImageTexture(ID3D11DeviceContext& context, ID3D11Texture2D* texture)
    {
        if (!m_device)
        {
            return E_UNEXPECTED;
        }

        if (!texture)
        {
            return E_INVALIDARG;
        }

        D3D11_TEXTURE2D_DESC description{};
        texture->GetDesc(&description);

        // 일반 입력은 내용을 변경하지 않는 비공유 텍스처만 받는다.
        if ((description.Usage != D3D11_USAGE_DEFAULT &&
            description.Usage != D3D11_USAGE_IMMUTABLE) ||
            description.CPUAccessFlags != 0 ||
            description.MiscFlags != 0)
        {
            return E_INVALIDARG;
        }

        // 외부에서 직접 전달된 텍스처는 장치 일치 여부도 확인한다.
        Microsoft::WRL::ComPtr<ID3D11Device> sourceDevice;
        texture->GetDevice(sourceDevice.GetAddressOf());

        if (sourceDevice.Get() != m_device.Get() || !IsSupportedImageTexture(description))
        {
            return E_INVALIDARG;
        }

        return CopyImageTexture(context, *texture, description);
    }

    HRESULT ImageLayer::SetImageSharedTexture(
        ID3D11DeviceContext& context,
        HANDLE sharedHandle,
        UINT64 acquireKey,
        UINT64 releaseKey)
    {
        Microsoft::WRL::ComPtr<ID3D11Texture2D> texture;

        D3D11_TEXTURE2D_DESC description{};
        HRESULT result = OpenSharedTexture(sharedHandle, TextureHandleKind::Nt, texture, description);

        if (FAILED(result))
        {
            return result;
        }

        Microsoft::WRL::ComPtr<IDXGIKeyedMutex> keyedMutex;
        result = texture.As(&keyedMutex);

        if (FAILED(result))
        {
            return result;
        }

        return ProcessSharedTexture(&context, *texture.Get(), description, *keyedMutex.Get(), acquireKey, releaseKey);
    }

    HRESULT ImageLayer::RegisterTexturePool(
        std::uint64_t poolGeneration, 
        std::span<const TexturePoolSlot> slots, 
        TextureHandleKind kind) noexcept
    {
        if (!m_device || m_poolGeneration != 0)
        {
            return E_UNEXPECTED;
        }

        if (poolGeneration == 0 || slots.empty())
        {
            return E_INVALIDARG;
        }

        try
        {
            std::vector<RegisteredTextureSlot> candidate;
            candidate.reserve(slots.size());

            D3D11_TEXTURE2D_DESC firstDescription{};

            for (std::size_t index = 0; index < slots.size(); ++index)
            {
                const auto& source = slots[index];
                RegisteredTextureSlot slot;

                D3D11_TEXTURE2D_DESC description{};
                HRESULT result = OpenSharedTexture(source.m_sharedHandle, kind, slot.m_texture, description);

                if (FAILED(result))
                {
                    return result;
                }

                // 서로 다른 핸들 값이 같은 공유 리소스를 가리킬 수도 있다.
                for (std::size_t previous = 0; previous < index; ++previous)
                {
                    const HANDLE previousHandle = slots[previous].m_sharedHandle;
                    const bool duplicate = kind == TextureHandleKind::Legacy
                        ? source.m_sharedHandle == previousHandle
                        : CompareObjectHandles(source.m_sharedHandle, previousHandle) != FALSE;

                    if (duplicate)
                    {
                        return E_INVALIDARG;
                    }
                }

                if (index == 0)
                {
                    firstDescription = description;
                }
                else if (description.Width != firstDescription.Width ||
                    description.Height != firstDescription.Height ||
                    description.Format != firstDescription.Format)
                {
                    return E_INVALIDARG;
                }

                result = slot.m_texture.As(&slot.m_keyedMutex);

                if (FAILED(result))
                {
                    return result;
                }

                slot.m_acquireKey = source.m_acquireKey;
                slot.m_releaseKey = source.m_releaseKey;

                candidate.push_back(std::move(slot));
            }

            m_poolSlots = std::move(candidate);
            m_poolTextureDesc = firstDescription;
            m_poolGeneration = poolGeneration;

            return S_OK;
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

    FrameReturnInfo ImageLayer::CopyTextureFrame(ID3D11DeviceContext& context, const SharedFrameId& frame) noexcept
    {
        return ProcessTextureFrame(&context, frame, FrameReturnReason::Copied);
    }

    FrameReturnInfo ImageLayer::DiscardTextureFrame(const SharedFrameId& frame, FrameReturnReason reason) noexcept
    {
        return ProcessTextureFrame(nullptr, frame, reason);
    }

    HRESULT ImageLayer::UnregisterTexturePool(std::uint64_t poolGeneration) noexcept
    {
        if (poolGeneration == 0 || poolGeneration != m_poolGeneration)
        {
            return E_INVALIDARG;
        }

        ClearTexturePool();

        return S_OK;
    }

    HRESULT ImageLayer::SetImageBGRA8(
        std::uint32_t width,
        std::uint32_t height,
        std::uint32_t stride,
        std::span<const std::uint8_t> pixels)
    {
        return UploadImage(
            width,
            height,
            stride,
            pixels,
            DXGI_FORMAT_B8G8R8A8_UNORM);
    }

    HRESULT ImageLayer::SetImageGray8(
        std::uint32_t width,
        std::uint32_t height,
        std::uint32_t stride,
        std::span<const std::uint8_t> pixels)
    {
        return UploadImage(
            width,
            height,
            stride,
            pixels,
            DXGI_FORMAT_R8_UNORM);
    }

    void ImageLayer::ClearImage() noexcept
    {
        m_hasPendingTileUploads = false;
        m_tileCache.ClearImage();
        m_selectedLod.reset();
        m_displayedLod.reset();
        m_fallbackLod.reset();
        m_imageSRV.Reset();
        m_copyTexture.Reset();
        m_copySRV.Reset();
        m_copyDesc = {};
        m_imageTexture.Reset();
        m_imageTextureDesc = {};
        m_imageFormat = DXGI_FORMAT_UNKNOWN;
        m_imageWidth = 0;
        m_imageHeight = 0;
    }

    FrameReturnInfo ImageLayer::ProcessTextureFrame(
        ID3D11DeviceContext* context,
        const SharedFrameId& frame,
        FrameReturnReason reason) noexcept
    {
        FrameReturnInfo info{};
        info.m_frame = frame;
        info.m_reason = FrameReturnReason::Failed;
        info.m_result = E_INVALIDARG;

        if ((reason != FrameReturnReason::Copied && reason != FrameReturnReason::Dropped && reason != FrameReturnReason::Canceled) ||
            (reason == FrameReturnReason::Copied && context == nullptr) ||
            frame.m_poolGeneration == 0 ||
            frame.m_poolGeneration != m_poolGeneration ||
            frame.m_slotIndex >= m_poolSlots.size() ||
            frame.m_sequence == 0)
        {
            return info;
        }

        // 풀 격리 전에 접수된 프레임도 생산자에게 키를 돌려주되 화면에는 반영하지 않는다.
        if (FAILED(m_poolSyncError))
        {
            context = nullptr;
            reason = FrameReturnReason::Canceled;
        }

        auto& slot = m_poolSlots[frame.m_slotIndex];

        info.m_result = ProcessSharedTexture(
            context,
            *slot.m_texture.Get(),
            m_poolTextureDesc,
            *slot.m_keyedMutex.Get(),
            slot.m_acquireKey,
            slot.m_releaseKey,
            &m_poolSyncError);

        if (SUCCEEDED(info.m_result))
        {
            info.m_reason = reason;
        }

        return info;
    }

    HRESULT ImageLayer::ProcessSharedTexture(
        ID3D11DeviceContext* context,
        ID3D11Texture2D& texture,
        const D3D11_TEXTURE2D_DESC& sourceDesc,
        IDXGIKeyedMutex& keyedMutex,
        UINT64 acquireKey,
        UINT64 releaseKey,
        HRESULT* poolSyncError) noexcept
    {
        constexpr DWORD AcquireTimeoutMilliseconds = 100;
        const HRESULT acquireResult = keyedMutex.AcquireSync(acquireKey, AcquireTimeoutMilliseconds);

        if (acquireResult == static_cast<HRESULT>(WAIT_TIMEOUT))
        {
            return HRESULT_FROM_WIN32(ERROR_TIMEOUT);
        }

        if (acquireResult == static_cast<HRESULT>(WAIT_ABANDONED))
        {
            return HRESULT_FROM_WIN32(ERROR_ABANDONED_WAIT_0);
        }

        if (acquireResult != S_OK)
        {
            return FAILED(acquireResult) ? acquireResult : E_FAIL;
        }

        // context가 없으면 복사만 생략한다. 획득한 접근 권한은 항상 반환한다.
        const HRESULT copyResult = context ? PrepareTextureCopy(*context, texture, sourceDesc) : S_OK;
        const HRESULT releaseResult = keyedMutex.ReleaseSync(releaseKey);

        // 생산자의 재사용에 영향을 주는 반환 실패를 우선 보고한다.
        if (releaseResult != S_OK)
        {
            const HRESULT error = FAILED(releaseResult) ? releaseResult : E_FAIL;

            if (poolSyncError && SUCCEEDED(*poolSyncError))
            {
                *poolSyncError = error;
            }

            return error;
        }

        if (context && SUCCEEDED(copyResult))
        {
            CommitTextureCopy();
        }

        return copyResult;
    }

    HRESULT ImageLayer::OpenSharedTexture(
        HANDLE sharedHandle, 
        TextureHandleKind kind,
        Microsoft::WRL::ComPtr<ID3D11Texture2D>& texture,
        D3D11_TEXTURE2D_DESC& description)
    {
        if (!m_device)
        {
            return E_UNEXPECTED;
        }

        if (sharedHandle == nullptr || sharedHandle == INVALID_HANDLE_VALUE)
        {
            return E_INVALIDARG;
        }

        Microsoft::WRL::ComPtr<ID3D11Texture2D> openedTexture;
        HRESULT result = S_OK;

        if (kind == TextureHandleKind::Legacy)
        {
            result = m_device->OpenSharedResource(sharedHandle, IID_PPV_ARGS(openedTexture.GetAddressOf()));
        }
        else
        {
            Microsoft::WRL::ComPtr<ID3D11Device1> device1;
            result = m_device.As(&device1);

            if (FAILED(result))
            {
                return result;
            }

            result = device1->OpenSharedResource1(sharedHandle, IID_PPV_ARGS(openedTexture.GetAddressOf()));
        }

        if (FAILED(result))
        {
            return result;
        }

        openedTexture->GetDesc(&description);

        if (!IsSupportedImageTexture(description))
        {
            return E_INVALIDARG;
        }

        const UINT requiredFlags = kind == TextureHandleKind::Legacy
            ? static_cast<UINT>(D3D11_RESOURCE_MISC_SHARED_KEYEDMUTEX)
            : D3D11_RESOURCE_MISC_SHARED_NTHANDLE | D3D11_RESOURCE_MISC_SHARED_KEYEDMUTEX;

        // 두 형식 모두 keyed mutex가 있는 일반 공유 텍스처만 받는다.
        if (description.Usage != D3D11_USAGE_DEFAULT ||
            description.CPUAccessFlags != 0 ||
            description.MiscFlags != requiredFlags)
        {
            return E_INVALIDARG;
        }

        texture = std::move(openedTexture);

        return S_OK;
    }

    bool ImageLayer::IsCopyContextValid(ID3D11DeviceContext& context) const noexcept
    {
        Microsoft::WRL::ComPtr<ID3D11Device> device;
        context.GetDevice(device.GetAddressOf());

        return device.Get() == m_device.Get() && context.GetType() == D3D11_DEVICE_CONTEXT_IMMEDIATE;
    }

    HRESULT ImageLayer::CopyImageTexture(
        ID3D11DeviceContext& context,
        ID3D11Texture2D& texture,
        const D3D11_TEXTURE2D_DESC& sourceDesc) noexcept
    {
        if (m_imageTexture && 
            m_imageTextureDesc.Width == sourceDesc.Width &&
            m_imageTextureDesc.Height == sourceDesc.Height &&
            m_imageTextureDesc.Format == sourceDesc.Format)
        {
            if (!IsCopyContextValid(context))
            {
                return E_INVALIDARG;
            }

            context.CopyResource(m_imageTexture.Get(), &texture);

            return m_device->GetDeviceRemovedReason();
        }

        const HRESULT result = PrepareTextureCopy(context, texture, sourceDesc);

        if (SUCCEEDED(result))
        {
            CommitTextureCopy();
        }

        return result;
    }

    HRESULT ImageLayer::PrepareTextureCopy(
        ID3D11DeviceContext& context,
        ID3D11Texture2D& texture,
        const D3D11_TEXTURE2D_DESC& sourceDesc) noexcept
    {
        if (!IsCopyContextValid(context))
        {
            return E_INVALIDARG;
        }

        if (m_copyTexture && 
            m_copyDesc.Width == sourceDesc.Width &&
            m_copyDesc.Height == sourceDesc.Height &&
            m_copyDesc.Format == sourceDesc.Format)
        {
            context.CopyResource(m_copyTexture.Get(), &texture);

            return m_device->GetDeviceRemovedReason();
        }

        m_copySRV.Reset();
        m_copyTexture.Reset();

        // 최초 입력 또는 크기와 포맷 중 하나가 바뀌면 새 복사본을 준비한다.
        D3D11_TEXTURE2D_DESC description{};
        description.Width = sourceDesc.Width;
        description.Height = sourceDesc.Height;
        description.MipLevels = 1;
        description.ArraySize = 1;
        description.Format = sourceDesc.Format;
        description.SampleDesc.Count = 1;
        description.Usage = D3D11_USAGE_DEFAULT;
        description.BindFlags = D3D11_BIND_SHADER_RESOURCE;

        Microsoft::WRL::ComPtr<ID3D11Texture2D> copiedTexture;

        HRESULT result = m_device->CreateTexture2D(
            &description,
            nullptr,
            copiedTexture.GetAddressOf());

        if (FAILED(result))
        {
            return result;
        }

        Microsoft::WRL::ComPtr<ID3D11ShaderResourceView> imageSRV;

        result = m_device->CreateShaderResourceView(
            copiedTexture.Get(),
            nullptr,
            imageSRV.GetAddressOf());

        if (FAILED(result))
        {
            return result;
        }

        // 복사와 이후 그리기는 같은 immediate context의 순서로 실행한다.
        context.CopyResource(copiedTexture.Get(), &texture);

        // 현재 확인 가능한 장치 오류만 검사하며 GPU 완료를 기다리지는 않는다.
        result = m_device->GetDeviceRemovedReason();

        if (FAILED(result))
        {
            return result;
        }

        m_copyDesc = description;
        m_copyTexture = std::move(copiedTexture);
        m_copySRV = std::move(imageSRV);

        return S_OK;
    }

    void ImageLayer::CommitTextureCopy() noexcept
    {
        if (!m_imageTexture)
        {
            m_tileCache.ClearImage();
            m_selectedLod.reset();
            m_displayedLod.reset();
            m_fallbackLod.reset();
        }

        // 같은 크기의 연속 프레임은 이전 화면을 다음 복사 대상으로 재사용한다.
        m_imageTexture.Swap(m_copyTexture);
        m_imageSRV.Swap(m_copySRV);
        const auto previous = m_imageTextureDesc;
        m_imageTextureDesc = m_copyDesc;
        m_copyDesc = previous;
        m_imageFormat = m_imageTextureDesc.Format;
        m_imageWidth = m_imageTextureDesc.Width;
        m_imageHeight = m_imageTextureDesc.Height;

        if (m_copyDesc.Width != m_imageWidth ||
            m_copyDesc.Height != m_imageHeight ||
            m_copyDesc.Format != m_imageFormat)
        {
            m_copySRV.Reset();
            m_copyTexture.Reset();
        }
    }

    void ImageLayer::ClearTexturePool() noexcept
    {
        m_poolSyncError = S_OK;
        m_poolSlots.clear();
        m_poolTextureDesc = {};
        m_poolGeneration = 0;
    }

    std::uint32_t ImageLayer::SelectLod(double zoom) noexcept
    {
        const std::uint32_t count = m_tileCache.GetLodCount();

        if (count == 0 || !std::isfinite(zoom) || zoom <= 0.0)
        {
            m_selectedLod.reset();
            m_displayedLod.reset();
            m_fallbackLod.reset();

            return 0;
        }

        if (!m_selectedLod || *m_selectedLod >= count)
        {
            // 첫 선택에는 이전 상태가 없으므로 기본 배율 기준을 사용한다.
            std::uint32_t level = 0;
            double pixelScale = zoom;

            while (level + 1 < count && pixelScale <= 0.5)
            {
                pixelScale *= 2.0;
                ++level;
            }

            m_selectedLod = level;

            return level;
        }

        std::uint32_t level = *m_selectedLod;

        // 현재 LOD의 픽셀 하나가 화면에서 차지하는 대략적인 크기다.
        // std::ldexp(a,b) = a x 2^b
        double pixelScale = std::ldexp(zoom, static_cast<int>(level));

        // 충분히 축소되었을 때만 더 작은 해상도로 전환한다.
        while (level + 1 < count && pixelScale <= 0.45)
        {
            pixelScale *= 2.0;
            ++level;
        }

        // 약간의 확대는 허용하고, 기준을 넘으면 더 상세한 단계로 돌아간다.
        while (level > 0 && pixelScale > 1.10)
        {
            pixelScale *= 0.5;
            --level;
        }

        m_selectedLod = level;

        return level;
    }

    HRESULT ImageLayer::UploadImage(
        std::uint32_t width,
        std::uint32_t height,
        std::uint32_t stride,
        std::span<const std::uint8_t> pixels,
        DXGI_FORMAT format)
    {
        if (!m_device)
        {
            return E_UNEXPECTED;
        }

        const auto requiredBytes = RequiredImageBytes(width, height, stride, format, pixels.size());

        if (!requiredBytes)
        {
            return E_INVALIDARG;
        }

        try
        {
            std::vector<std::uint8_t> ownedPixels(pixels.begin(), pixels.end());

            return SetOwnedImage({ { width, height }, stride, format, std::move(ownedPixels) });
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

    SharedImage ImageLayer::OriginalImage() const noexcept
    {
        return m_tileCache.OriginalImage();
    }

    HRESULT ImageLayer::SetOwnedImage(ImageData image)
    {
        const auto [width, height] = image.m_size;
        const auto format = image.m_format;

        const HRESULT result = m_tileCache.SetImage(
            width,
            height, 
            image.m_stride,
            format, 
            std::move(image.m_pixels));

        if (FAILED(result))
        {
            return result;
        }

        // 원본 보관이 성공했을 때만 기존 이미지를 교체한다.
        m_selectedLod.reset();
        m_displayedLod.reset();
        m_fallbackLod.reset();
        m_imageSRV.Reset();
        m_copyTexture.Reset();
        m_copySRV.Reset();
        m_copyDesc = {};
        m_imageTexture.Reset();
        m_imageTextureDesc = {};
        m_imageFormat = format;
        m_imageWidth = width;
        m_imageHeight = height;

        return S_OK;
    }

}
