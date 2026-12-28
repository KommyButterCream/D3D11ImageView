#include "ImageLayer.h"

#include "ImageData.h"

#include <d3d11.h> // for ID3D11DeviceContext, D3D11_TEXTURE1D_DESC, D3D11_TEXTURE2D_DESC, D3D11_BUFFER_DESC, D3D11_SUBRESOURCE_DATA
#include <d2d1.h> // for D2D1_COLOR_F
#include <dxgiformat.h> // for DXGI_FORMAT_R32G32B32A32_FLOAT

#include <array> // for std::array
#include <cmath> // for std::isfinite
#include <span> // for std::span
#include <utility> // for std::move

namespace D3D11ImageView
{
	HRESULT ImageLayer::SetOverlay(ID3D11DeviceContext& context, const ImageDataView& overlay)
	{
		ImageTexture prepared;

		const HRESULT result = PrepareOverlayTexture(context, overlay, GetImageSize(), prepared);

		if (FAILED(result))
		{
			return result;
		}

		return UploadOverlay(context, overlay, std::move(prepared));
	}

	HRESULT ImageLayer::SetImageWithOverlay(
		ID3D11DeviceContext& context,
		ImageData image,
		const ImageDataView& overlay)
	{
		// 먼저 기존 텍스처 참조를 확보해 원본 교체 시에도 재사용한다.
		ImageTexture prepared;
		HRESULT result = PrepareOverlayTexture(context, overlay, image.m_size, prepared);

		if (FAILED(result))
		{
			return result;
		}

		result = SetOwnedImage(std::move(image));

		if (FAILED(result))
		{
			return result;
		}

		return UploadOverlay(context, overlay, std::move(prepared));
	}

	HRESULT ImageLayer::SetOverlayColorMap(ID3D11DeviceContext& context, std::span<const D2D1_COLOR_F> colors)
	{
		if (!m_device || !m_resources.m_colorMapTexture)
		{
			return E_UNEXPECTED;
		}

		if (!IsCopyContextValid(context) || colors.size() != 256)
		{
			return E_INVALIDARG;
		}

		for (const auto& color : colors)
		{
			if (!std::isfinite(color.r) || !std::isfinite(color.g) || !std::isfinite(color.b) ||
			    !std::isfinite(color.a))
			{
				return E_INVALIDARG;
			}

			if (color.r < 0.0f || color.r > 1.0f || color.g < 0.0f || color.g > 1.0f || color.b < 0.0f ||
			    color.b > 1.0f || color.a < 0.0f || color.a > 1.0f)
			{
				return E_INVALIDARG;
			}
		}

		context.UpdateSubresource(m_resources.m_colorMapTexture.Get(), 0, nullptr, colors.data(), 0, 0);

		return m_device->GetDeviceRemovedReason();
	}

	HRESULT ImageLayer::SetOverlayOptions(const OverlayOptions& options) noexcept
	{
		if (!std::isfinite(options.m_opacity) || options.m_opacity < 0.0f || options.m_opacity > 1.0f)
		{
			return E_INVALIDARG;
		}

		if (!std::isfinite(options.m_minValue) || !std::isfinite(options.m_maxValue))
		{
			return E_INVALIDARG;
		}

		if (options.m_minValue >= options.m_maxValue)
		{
			return E_INVALIDARG;
		}

		// 유한한 두 값의 차이도 Float32 범위를 초과할 수 있다.
		if (!std::isfinite(options.m_maxValue - options.m_minValue))
		{
			return E_INVALIDARG;
		}

		m_overlayOptions = options;

		return S_OK;
	}

	void ImageLayer::SetOverlayVisible(bool visible) noexcept
	{
		m_overlayVisible = visible;
	}

	void ImageLayer::ClearOverlay() noexcept
	{
		m_overlayTexture = {};
	}

	HRESULT ImageLayer::CreateOverlayResources(ID3D11Device& device, RenderResources& resources)
	{
		constexpr std::array<D2D1_COLOR_F, 256> colors{};

		D3D11_TEXTURE1D_DESC textureDesc{};
		textureDesc.Width = static_cast<UINT>(colors.size());
		textureDesc.MipLevels = 1;
		textureDesc.ArraySize = 1;
		textureDesc.Format = DXGI_FORMAT_R32G32B32A32_FLOAT;
		textureDesc.Usage = D3D11_USAGE_DEFAULT;
		textureDesc.BindFlags = D3D11_BIND_SHADER_RESOURCE;

		D3D11_SUBRESOURCE_DATA initialData{};
		initialData.pSysMem = colors.data();

		HRESULT result = device.CreateTexture1D(&textureDesc, &initialData, resources.m_colorMapTexture.GetAddressOf());

		if (FAILED(result))
		{
			return result;
		}

		result = device.CreateShaderResourceView(
		    resources.m_colorMapTexture.Get(),
		    nullptr,
		    resources.m_colorMapView.GetAddressOf());

		if (FAILED(result))
		{
			return result;
		}

		// Overlay 불투명도, 표시 범위, 원본 형식을 전달
		D3D11_BUFFER_DESC bufferDesc{};
		bufferDesc.ByteWidth = static_cast<UINT>(sizeof(OverlayParameters));
		bufferDesc.Usage = D3D11_USAGE_DEFAULT;
		bufferDesc.BindFlags = D3D11_BIND_CONSTANT_BUFFER;

		return device.CreateBuffer(&bufferDesc, nullptr, resources.m_overlayParameterBuffer.GetAddressOf());
	}

	HRESULT ImageLayer::PrepareOverlayTexture(
	    ID3D11DeviceContext& context,
	    const ImageDataView& overlay,
	    ImageSize imageSize,
	    ImageTexture& prepared)
	{
		if (!m_device)
		{
			return E_UNEXPECTED;
		}

		if (!IsCopyContextValid(context))
		{
			return E_INVALIDARG;
		}

		// Overlay는 원본과 픽셀 단위로 대응해야 한다.
		if (overlay.m_size != imageSize)
		{
			return E_INVALIDARG;
		}

		const auto requiredBytes = RequiredOverlayBytes(
		    overlay.m_size.m_width,
		    overlay.m_size.m_height,
		    overlay.m_stride,
		    overlay.m_format,
		    overlay.m_pixels.size());

		if (!requiredBytes)
		{
			return E_INVALIDARG;
		}

		// 첫 버전은 타일링 없이 단일 Texture2D만 지원한다.
		if (overlay.m_size.m_width > D3D11_REQ_TEXTURE2D_U_OR_V_DIMENSION ||
		    overlay.m_size.m_height > D3D11_REQ_TEXTURE2D_U_OR_V_DIMENSION)
		{
			return E_INVALIDARG;
		}

		D3D11_TEXTURE2D_DESC description{};
		description.Width = overlay.m_size.m_width;
		description.Height = overlay.m_size.m_height;
		description.MipLevels = 1;
		description.ArraySize = 1;
		description.Format = overlay.m_format;
		description.SampleDesc.Count = 1;
		description.Usage = D3D11_USAGE_DEFAULT;
		description.BindFlags = D3D11_BIND_SHADER_RESOURCE;

		// 해상도와 포맷이 같으면 기존 GPU Texture를 재사용한다.
		if (m_overlayTexture.Matches(description))
		{
			prepared = m_overlayTexture;

			return S_OK;
		}

		ImageTexture texture;
		texture.m_desc = description;

		HRESULT result = m_device->CreateTexture2D(&description, nullptr, texture.m_texture.GetAddressOf());

		if (FAILED(result))
		{
			return result;
		}

		// Pixel Shader에서 Texture를 읽기 위한 SRV를 생성한다.
		result = m_device->CreateShaderResourceView(texture.m_texture.Get(), nullptr, texture.m_srv.GetAddressOf());

		if (FAILED(result))
		{
			return result;
		}

		prepared = std::move(texture);

		return S_OK;
	}

	HRESULT ImageLayer::UploadOverlay(ID3D11DeviceContext& context, const ImageDataView& overlay, ImageTexture prepared)
	{
		// CPU 메모리의 행 간격을 유지하면서 GPU Texture에 업로드한다.
		context.UpdateSubresource(prepared.m_texture.Get(), 0, nullptr, overlay.m_pixels.data(), overlay.m_stride, 0);

		// GPU 완료를 기다리지 않고 현재 확인 가능한 장치 오류만 검사한다.
		const HRESULT deviceResult = m_device->GetDeviceRemovedReason();

		if (FAILED(deviceResult))
		{
			return deviceResult;
		}

		m_overlayTexture = std::move(prepared);

		return S_OK;
	}
}
