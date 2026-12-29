#pragma once

#include <dxgiformat.h>

#include <cstddef> // for std::byte, std::size_t
#include <cstdint> // for std::uint32_t, std::uint8_t, std::uint64_t
#include <memory>  // for std::shared_ptr
#include <span>    // for std::as_bytes, std::span
#include <vector>  // for std::vector

namespace D3D11ImageView
{
	// CPU 원본 이미지의 GPU 업로드 방식이다. Overlay는 별도 단일 텍스처를 사용한다.
	enum class ImageUploadMode : std::uint8_t
	{
		Auto,
		SingleTexture,
		Tiled
	};

	struct ImageSize
	{
		std::uint32_t m_width = 0;
		std::uint32_t m_height = 0;

		constexpr bool operator==(const ImageSize&) const noexcept = default;
	};

	// 픽셀 메모리를 소유하지 않는다. stride는 바이트 단위다.
	struct ImageDataView
	{
		ImageSize m_size{};
		std::uint32_t m_stride = 0;
		DXGI_FORMAT m_format = DXGI_FORMAT_UNKNOWN;
		std::span<const std::byte> m_pixels{};
	};

	struct OverlayOptions
	{
		float m_opacity = 0.5f;

		// Float32 데이터를 ColorMap에 대응시킬 표시 범위
		float m_minValue = 0.0f;
		float m_maxValue = 1.0f;
	};

	constexpr unsigned BytesPerPixel(DXGI_FORMAT format) noexcept
	{
		switch (format)
		{
		case DXGI_FORMAT_R8_UNORM:
			return 1u;

		case DXGI_FORMAT_B8G8R8A8_UNORM:
			return 4u;

		default:
			return 0u;
		}
	}

	// Overlay에서 지원하는 픽셀 형식
	constexpr unsigned OverlayBytesPerPixel(DXGI_FORMAT format) noexcept
	{
		switch (format)
		{
		case DXGI_FORMAT_R8_UINT:
			return 1u;

		case DXGI_FORMAT_R32_FLOAT:
			return 4u;

		default:
			return 0u;
		}
	}

	// 마지막 행 뒤의 패딩은 제외하고 유효한 픽셀 영역의 바이트 수를 계산한다.
	inline std::size_t RequiredPixelBytes(
	    std::uint32_t width,
	    std::uint32_t height,
	    std::uint32_t stride,
	    unsigned bytesPerPixel,
	    std::size_t available) noexcept
	{
		if (!width || !height || !bytesPerPixel || width > stride / bytesPerPixel)
		{
			return 0;
		}

		const std::size_t row = static_cast<std::size_t>(width) * bytesPerPixel;

		// 곱셈과 덧셈을 수행하기 전에 입력 버퍼의 범위를 검사한다.
		if (available < row || height - 1 > (available - row) / stride)
		{
			return 0;
		}

		return static_cast<std::size_t>(height - 1) * stride + row;
	}

	inline std::size_t RequiredImageBytes(
	    std::uint32_t width,
	    std::uint32_t height,
	    std::uint32_t stride,
	    DXGI_FORMAT format,
	    std::size_t available) noexcept
	{
		return RequiredPixelBytes(width, height, stride, BytesPerPixel(format), available);
	}

	inline std::size_t RequiredOverlayBytes(
	    std::uint32_t width,
	    std::uint32_t height,
	    std::uint32_t stride,
	    DXGI_FORMAT format,
	    std::size_t available) noexcept
	{
		return RequiredPixelBytes(width, height, stride, OverlayBytesPerPixel(format), available);
	}

	struct ImageData
	{
		ImageSize m_size{};
		std::uint32_t m_stride = 0;
		DXGI_FORMAT m_format = DXGI_FORMAT_UNKNOWN;
		std::vector<std::uint8_t> m_pixels;
		std::uint64_t m_frameId = 0;

		// 원본이 소멸하거나 픽셀 저장소가 재할당되면 뷰도 무효가 된다.
		[[nodiscard]] ImageDataView View() const & noexcept
		{
			return ImageDataView{ m_size, m_stride, m_format, std::as_bytes(std::span{ m_pixels }) };
		}

		ImageDataView View() const && = delete;
	};

	using SharedImage = std::shared_ptr<const ImageData>;
}
