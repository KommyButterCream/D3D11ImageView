#pragma once

#include <dxgiformat.h>
#include <cstddef> // for std::size_t
#include <cstdint> // for std::uint32_t, std::uint8_t
#include <memory> // for std::shared_ptr
#include <vector> // for std::vector

namespace D3D11ImageView
{
    struct ImageSize
    {
        std::uint32_t m_width = 0;
        std::uint32_t m_height = 0;

        constexpr bool operator==(const ImageSize&) const noexcept = default;
    };

    constexpr unsigned BytesPerPixel(DXGI_FORMAT format) noexcept
    {
        return format == DXGI_FORMAT_R8_UNORM ? 1u :
            format == DXGI_FORMAT_B8G8R8A8_UNORM ? 4u : 0u;
    }

    // 마지막 행 뒤의 여백은 제외한다. 잘못된 레이아웃이나 짧은 버퍼는 0을 반환한다.
    inline std::size_t RequiredImageBytes(
        std::uint32_t width,
        std::uint32_t height,
        std::uint32_t stride,
        DXGI_FORMAT format,
        std::size_t available) noexcept
    {
        const unsigned bytes = BytesPerPixel(format);

        if (!width || !height || !bytes || width > stride / bytes)
        {
            return 0;
        }

        const std::size_t row = width * bytes;

        if (available < row || height - 1 > (available - row) / stride)
        {
            return 0;
        }

        return static_cast<std::size_t>(height - 1) * stride + row;
    }

    struct ImageData
    {
        ImageSize m_size{};
        std::uint32_t m_stride = 0;
        DXGI_FORMAT m_format = DXGI_FORMAT_UNKNOWN;
        std::vector<std::uint8_t> m_pixels;
    };

    using SharedImage = std::shared_ptr<const ImageData>;
}
