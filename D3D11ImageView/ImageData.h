#pragma once

#include <dxgiformat.h>
#include <cstdint> // for std::uint32_t, std::uint8_t
#include <memory> // for std::shared_ptr
#include <vector> // for std::vector

namespace D3D11ImageView
{
    struct ImageSize
    {
        std::uint32_t m_width = 0;
        std::uint32_t m_height = 0;
    };

    struct ImageData
    {
        ImageSize m_size{};
        std::uint32_t m_stride = 0;
        DXGI_FORMAT m_format = DXGI_FORMAT_UNKNOWN;
        std::vector<std::uint8_t> m_pixels;
    };

    using SharedImage = std::shared_ptr<const ImageData>;
}
