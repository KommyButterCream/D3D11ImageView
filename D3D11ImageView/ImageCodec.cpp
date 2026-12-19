#include "ImageCodec.h"

#include <algorithm>  // for std::min
#include <climits>    // for INT_MAX, UINT_MAX
#include <cstddef>    // for std::size_t
#include <cstdint>    // for std::uint64_t
#include <cwchar>     // for std::wcsrchr
#include <filesystem> // for std::filesystem::path
#include <stop_token> // for std::stop_token
#include <vector>     // for std::vector

#pragma comment(lib, "windowscodecs.lib")

namespace D3D11ImageView
{
    // 실패는 파일 작업 진입점에서 HRESULT로 회수한다.
    static void CheckCodec(HRESULT result)
    {
        if (FAILED(result))
        {
            throw result;
        }
    }

    ImageCodec::ImageCodec(std::stop_token stop) : m_stop(stop)
    {
        CheckCodec(CoCreateInstance(
            CLSID_WICImagingFactory,
            nullptr,
            CLSCTX_INPROC_SERVER,
            IID_PPV_ARGS(m_factory.GetAddressOf())));
    }

    void ImageCodec::Load(const wchar_t* path, ImageData& output, std::uint64_t limit)
    {
        Microsoft::WRL::ComPtr<IWICBitmapDecoder> decoder;

        CheckCodec(m_factory->CreateDecoderFromFilename(
            path,
            nullptr,
            GENERIC_READ,
            WICDecodeMetadataCacheOnDemand,
            decoder.GetAddressOf()));

        Microsoft::WRL::ComPtr<IWICBitmapFrameDecode> frame;
        CheckCodec(decoder->GetFrame(0, frame.GetAddressOf()));

        UINT width{}, height{};
        GUID format{};
        CheckCodec(frame->GetSize(&width, &height));
        CheckCodec(frame->GetPixelFormat(&format));

        const bool gray = format == GUID_WICPixelFormat8bppGray;
        const UINT bytes = gray ? 1 : 4;

        if (!width || !height || width > INT_MAX || height > INT_MAX || width > UINT_MAX / bytes)
        {
            throw WINCODEC_ERR_IMAGESIZEOUTOFRANGE;
        }

        // 먼저 나눠서 검사하면 전체 크기를 곱할 때의 오버플로도 피할 수 있다.
        const UINT stride = width * bytes;

        if (height > limit / stride || height > output.m_pixels.max_size() / stride)
        {
            throw WINCODEC_ERR_IMAGESIZEOUTOFRANGE;
        }

        if (m_stop.stop_requested())
        {
            throw E_ABORT;
        }

        Microsoft::WRL::ComPtr<IWICFormatConverter> converter;
        CheckCodec(m_factory->CreateFormatConverter(converter.GetAddressOf()));
        CheckCodec(converter->Initialize(
            frame.Get(),
            gray ? GUID_WICPixelFormat8bppGray : GUID_WICPixelFormat32bppBGRA,
            WICBitmapDitherTypeNone,
            nullptr,
            0,
            WICBitmapPaletteTypeCustom));

        output.m_size = {width, height};
        output.m_stride = stride;
        output.m_format = gray ? DXGI_FORMAT_R8_UNORM : DXGI_FORMAT_B8G8R8A8_UNORM;
        if (m_stop.stop_requested())
        {
            throw E_ABORT;
        }

        output.m_pixels.resize(static_cast<std::size_t>(height) * output.m_stride);

        // WIC의 버퍼 크기는 UINT이므로 전체 바이트 수를 한 번에 전달하지 않는다.
        for (UINT y = 0; y < height;)
        {
            if (m_stop.stop_requested())
            {
                throw E_ABORT;
            }

            const UINT rows = (std::min)({height - y, 128u, UINT_MAX / output.m_stride});
            WICRect area{0, static_cast<INT>(y), static_cast<INT>(width), static_cast<INT>(rows)};

            CheckCodec(converter->CopyPixels(
                &area,
                output.m_stride,
                rows * output.m_stride,
                output.m_pixels.data() + static_cast<std::size_t>(y) * output.m_stride));

            y += rows;
        }
    }

    void ImageCodec::Save(const wchar_t* path, const ImageData& image)
    {
        const auto* ext = std::wcsrchr(path, L'.');
        GUID container{};

        if (ext && !_wcsicmp(ext, L".png"))
        {
            container = GUID_ContainerFormatPng;
        }
        else if (ext && !_wcsicmp(ext, L".bmp"))
        {
            container = GUID_ContainerFormatBmp;
        }
        else if (ext && (!_wcsicmp(ext, L".jpg") || !_wcsicmp(ext, L".jpeg")))
        {
            container = GUID_ContainerFormatJpeg;
        }
        else if (ext && (!_wcsicmp(ext, L".tiff") || !_wcsicmp(ext, L".tif")))
        {
            container = GUID_ContainerFormatTiff;
        }
        else
        {
            throw WINCODEC_ERR_UNSUPPORTEDOPERATION;
        }

        // 인코딩 실패나 취소 시 기존 파일을 보존한다.
        wchar_t temp[MAX_PATH]{};
        const auto folder = std::filesystem::path(path).parent_path();

        if (!GetTempFileNameW(folder.empty() ? L"." : folder.c_str(), L"ivw", 0, temp))
        {
            throw HRESULT_FROM_WIN32(GetLastError());
        }

        try
        {
            Encode(temp, image, container);

            if (m_stop.stop_requested())
            {
                throw E_ABORT;
            }

            if (!MoveFileExW(temp, path, MOVEFILE_REPLACE_EXISTING))
            {
                throw HRESULT_FROM_WIN32(GetLastError());
            }
        }
        catch (...)
        {
            DeleteFileW(temp);
            throw;
        }
    }

    void ImageCodec::Encode(const wchar_t* path, const ImageData& image, REFGUID container)
    {
        Microsoft::WRL::ComPtr<IWICStream> stream;

        CheckCodec(m_factory->CreateStream(stream.GetAddressOf()));
        CheckCodec(stream->InitializeFromFilename(path, GENERIC_WRITE));

        Microsoft::WRL::ComPtr<IWICBitmapEncoder> encoder;
        CheckCodec(m_factory->CreateEncoder(container, nullptr, encoder.GetAddressOf()));
        CheckCodec(encoder->Initialize(stream.Get(), WICBitmapEncoderNoCache));

        Microsoft::WRL::ComPtr<IWICBitmapFrameEncode> frame;
        Microsoft::WRL::ComPtr<IPropertyBag2> options;
        CheckCodec(encoder->CreateNewFrame(frame.GetAddressOf(), options.GetAddressOf()));

        const bool jpeg = container == GUID_ContainerFormatJpeg;

        if (jpeg)
        {
            wchar_t name[] = L"ImageQuality";
            PROPBAG2 property{};
            property.pstrName = name;
            VARIANT value{};
            value.vt = VT_R4;
            value.fltVal = 0.95f;

            CheckCodec(options->Write(1, &property, &value));
        }

        CheckCodec(frame->Initialize(options.Get()));

        const auto [width, height] = image.m_size;
        CheckCodec(frame->SetSize(width, height));

        const bool gray = image.m_format == DXGI_FORMAT_R8_UNORM;
        const bool bgr = container == GUID_ContainerFormatBmp || (jpeg && !gray);
        const GUID requested =
            bgr ? GUID_WICPixelFormat24bppBGR : (gray ? GUID_WICPixelFormat8bppGray : GUID_WICPixelFormat32bppBGRA);
        GUID actual = requested;
        CheckCodec(frame->SetPixelFormat(&actual));

        if (actual != requested || (bgr && width > UINT_MAX / 3))
        {
            throw WINCODEC_ERR_UNSUPPORTEDPIXELFORMAT;
        }

        const UINT stride = width * (bgr ? 3 : gray ? 1 : 4);
        std::vector<BYTE> row(bgr ? stride : 0);

        for (UINT y = 0; y < height; ++y)
        {
            if (m_stop.stop_requested())
            {
                throw E_ABORT;
            }

            const auto* source = image.m_pixels.data() + static_cast<std::size_t>(y) * image.m_stride;

            if (bgr)
            {
                for (UINT x = 0; x < width; ++x)
                {
                    row[3 * x] = gray ? source[x] : source[4 * x];
                    row[3 * x + 1] = gray ? source[x] : source[4 * x + 1];
                    row[3 * x + 2] = gray ? source[x] : source[4 * x + 2];
                }

                source = row.data();
            }

            // WritePixels의 입력 포인터는 비상수지만 원본을 수정하지 않는다.
            CheckCodec(frame->WritePixels(1, stride, stride, const_cast<BYTE*>(source)));
        }

        CheckCodec(frame->Commit());
        CheckCodec(encoder->Commit());
    }
}
