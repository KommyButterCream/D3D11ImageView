#include "ImageLoader.h"

#include <objbase.h>    // for CoCreateInstance
#include <wincodec.h>   // for WIC 이미지 디코딩 및 형식 변환 API
#include <wrl/client.h> // for Microsoft::WRL::ComPtr

#include <limits>  // for std::numeric_limits
#include <new>     // for std::bad_alloc
#include <utility> // for std::move

#pragma comment(lib, "Ole32.lib")
#pragma comment(lib, "Windowscodecs.lib")

namespace D3D11ImageView
{
	HRESULT LoadImageFile(const wchar_t* filePath, ImageData& output)
	{
		if (filePath == nullptr || filePath[0] == L'\0')
		{
			return E_INVALIDARG;
		}

		Microsoft::WRL::ComPtr<IWICImagingFactory> factory;

		HRESULT result = CoCreateInstance(
			CLSID_WICImagingFactory,
			nullptr,
			CLSCTX_INPROC_SERVER,
			IID_PPV_ARGS(factory.GetAddressOf()));

		if (FAILED(result))
		{
			return result;
		}

		Microsoft::WRL::ComPtr<IWICBitmapDecoder> decoder;

		result = factory->CreateDecoderFromFilename(
			filePath,
			nullptr,
			GENERIC_READ,
			WICDecodeMetadataCacheOnDemand,
			decoder.GetAddressOf());

		if (FAILED(result))
		{
			return result;
		}

		Microsoft::WRL::ComPtr<IWICBitmapFrameDecode> frame;

		result = decoder->GetFrame(0, frame.GetAddressOf());

		if (FAILED(result))
		{
			return result;
		}

		UINT width = 0;
		UINT height = 0;

		result = frame->GetSize(&width, &height);

		if (FAILED(result))
		{
			return result;
		}

		if (width == 0 || height == 0)
		{
			return E_INVALIDARG;
		}

		constexpr UINT bytesPerPixel = 4;
		constexpr UINT maxBufferSize = (std::numeric_limits<UINT>::max)();

		if (width > maxBufferSize / bytesPerPixel)
		{
			return HRESULT_FROM_WIN32(ERROR_ARITHMETIC_OVERFLOW);
		}

		const UINT stride = width * bytesPerPixel;

		if (height > maxBufferSize / stride)
		{
			return HRESULT_FROM_WIN32(ERROR_ARITHMETIC_OVERFLOW);
		}

		const UINT bufferSize = stride * height;

		Microsoft::WRL::ComPtr<IWICFormatConverter> converter;

		result = factory->CreateFormatConverter(converter.GetAddressOf());

		if (FAILED(result))
		{
			return result;
		}

		result = converter->Initialize(
			frame.Get(),
			GUID_WICPixelFormat32bppBGRA,
			WICBitmapDitherTypeNone,
			nullptr,
			0.0,
			WICBitmapPaletteTypeCustom);

		if (FAILED(result))
		{
			return result;
		}

		ImageData image;
		image.m_width = width;
		image.m_height = height;
		image.m_stride = stride;

		if (bufferSize > image.m_pixels.max_size())
		{
			return E_OUTOFMEMORY;
		}

		try
		{
			image.m_pixels.resize(bufferSize);
		}
		catch (const std::bad_alloc&)
		{
			return E_OUTOFMEMORY;
		}

		result = converter->CopyPixels(
			nullptr,
			stride,
			bufferSize,
			image.m_pixels.data());

		if (FAILED(result))
		{
			return result;
		}

		output = std::move(image);

		return S_OK;
	}
}
