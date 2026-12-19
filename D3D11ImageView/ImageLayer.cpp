#include "ImageLayer.h"

#include "ImageShaderSource.h"

#include <d3dcompiler.h> // for D3DCompile, ID3DBlob, D3DCOMPILE_* 플래그
#include <cstdio>  // for std::fprintf, std::fwrite, stderr
#include <utility> // for std::move
#include <cstddef> // for offsetof
#include <iterator> // for std::size
#include <cstdint> // for std::uint8_t, std::uint32_t
#include <span>    // for std::span
#include <new>     // for std::bad_alloc
#include <vector>  // for std::vector

#pragma comment(lib, "D3DCompiler.lib")

namespace D3D11ImageView
{
    namespace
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

        HRESULT CreatePixelShader(
            ID3D11Device& device,
            const char* entryPoint,
            Microsoft::WRL::ComPtr<ID3D11PixelShader>& shader)
        {
            Microsoft::WRL::ComPtr<ID3DBlob> bytecode;
            const HRESULT result = CompileImageShader(entryPoint, "ps_5_0", bytecode);
            if (FAILED(result))
            {
                return result;
            }

            return device.CreatePixelShader(
                bytecode->GetBufferPointer(),
                bytecode->GetBufferSize(),
                nullptr,
                shader.GetAddressOf());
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

        RenderResources resources;
        HRESULT result = CreateShadersAndLayout(device, resources);
        if (FAILED(result))
        {
            return result;
        }

        result = CreateBuffersAndSampler(device, resources);
        if (FAILED(result))
        {
            return result;
        }

        // 모든 생성이 성공해야 렌더링에 사용할 수 있는 상태로 전환한다.
        m_resources = std::move(resources);
        m_device = &device;

        return S_OK;
    }

    void ImageLayer::Shutdown() noexcept
    {
        ClearImage();
        m_pool = {};
        m_resources = {};
        m_device.Reset();
    }

    HRESULT ImageLayer::CreateShadersAndLayout(ID3D11Device& device, RenderResources& resources)
    {
        Microsoft::WRL::ComPtr<ID3DBlob> vertexShaderBytecode;

        HRESULT result = CompileImageShader("VSMain", "vs_5_0", vertexShaderBytecode);

        if (FAILED(result))
        {
            return result;
        }

        result = device.CreateVertexShader(
            vertexShaderBytecode->GetBufferPointer(),
            vertexShaderBytecode->GetBufferSize(),
            nullptr,
            resources.m_vertexShader.GetAddressOf());

        if (FAILED(result))
        {
            return result;
        }

        result = CreatePixelShader(device, "PSMain", resources.m_pixelShader);
        if (FAILED(result))
        {
            return result;
        }

        result = CreatePixelShader(device, "PSGrayMain", resources.m_grayPixelShader);
        if (FAILED(result))
        {
            return result;
        }

        if constexpr (renderWireFrame)
        {
            result = CreatePixelShader(device, "PSWireMain", resources.m_wirePixelShader);
            if (FAILED(result))
            {
                return result;
            }
        }

        // 입력 레이아웃은 정점 셰이더의 입력 시그니처와 일치해야 한다.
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

        return device.CreateInputLayout(
            inputElements,
            static_cast<UINT>(std::size(inputElements)),
            vertexShaderBytecode->GetBufferPointer(),
            vertexShaderBytecode->GetBufferSize(),
            resources.m_inputLayout.GetAddressOf());
    }

    HRESULT ImageLayer::CreateBuffersAndSampler(ID3D11Device& device, RenderResources& resources)
    {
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

        HRESULT result = device.CreateBuffer(
            &bufferDescription,
            &initialData,
            resources.m_vertexBuffer.GetAddressOf());

        if (FAILED(result))
        {
            return result;
        }

        D3D11_SAMPLER_DESC samplerDescription{};

        samplerDescription.Filter = D3D11_FILTER_MIN_MAG_LINEAR_MIP_POINT;
        samplerDescription.AddressU = D3D11_TEXTURE_ADDRESS_CLAMP;
        samplerDescription.AddressV = D3D11_TEXTURE_ADDRESS_CLAMP;
        samplerDescription.AddressW = D3D11_TEXTURE_ADDRESS_CLAMP;
        samplerDescription.MipLODBias = 0.0f;
        samplerDescription.MaxAnisotropy = 1;
        samplerDescription.ComparisonFunc = D3D11_COMPARISON_NEVER;
        samplerDescription.MinLOD = 0.0f;
        samplerDescription.MaxLOD = 0.0f;

        result = device.CreateSamplerState(&samplerDescription, resources.m_sampler.GetAddressOf());

        if (FAILED(result))
        {
            return result;
        }

        D3D11_BUFFER_DESC transformDescription{};
        transformDescription.ByteWidth = static_cast<UINT>(sizeof(ImageTransform));
        transformDescription.Usage = D3D11_USAGE_DEFAULT;
        transformDescription.BindFlags = D3D11_BIND_CONSTANT_BUFFER;

        return device.CreateBuffer(&transformDescription, nullptr, resources.m_transformBuffer.GetAddressOf());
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

        // 원본 보관에 성공한 뒤에만 이전 표시 상태를 교체한다.
        m_lod = {};
        m_imageTexture = {};
        m_copyTexture = {};
        m_imageFormat = format;
        m_imageWidth = width;
        m_imageHeight = height;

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

    void ImageLayer::ClearImage() noexcept
    {
        m_tileCache.ClearImage();
        m_lod = {};
        m_imageTexture = {};
        m_copyTexture = {};
        m_imageFormat = DXGI_FORMAT_UNKNOWN;
        m_imageWidth = 0;
        m_imageHeight = 0;
    }

    SharedImage ImageLayer::OriginalImage() const noexcept
    {
        return m_tileCache.OriginalImage();
    }
}