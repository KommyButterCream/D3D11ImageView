#pragma once

#include <cstdint> // for std::uint32_t, std::uint8_t
#include <vector>  // for std::vector

namespace D3D11ImageView
{
    struct ImageData
    {
        std::uint32_t m_width = 0;
        std::uint32_t m_height = 0;
        std::uint32_t m_stride = 0;

        // 위쪽 행부터 저장하는 BGRA8 픽셀 버퍼를 소유한다.
        std::vector<std::uint8_t> m_pixels;
    };
}