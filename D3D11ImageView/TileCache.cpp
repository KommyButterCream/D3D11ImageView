#include "TileCache.h"

#include <algorithm> // for std::min, std::max, std::clamp
#include <cstddef>   // for std::size_t
#include <cstdint>   // for std::uint8_t, std::uint32_t
#include <utility>   // for std::move
#include <vector>    // for std::vector
#include <cmath>     // for std::isfinite, std::floor, std::ceil
#include <new> // for std::bad_alloc

namespace D3D11ImageView
{
    void TileCache::SetImageSize(std::uint32_t width, std::uint32_t height) noexcept
    {
        // 크기만 설정하는 경우 이전 원본 픽셀은 유지하지 않는다.
        ClearImage();

        if (width == 0 || height == 0)
        {
            m_imageWidth = 0;
            m_imageHeight = 0;

            return;
        }

        m_imageWidth = width;
        m_imageHeight = height;
    }

    HRESULT TileCache::SetImage(
        std::uint32_t width,
        std::uint32_t height,
        std::uint32_t stride,
        DXGI_FORMAT format,
        std::vector<std::uint8_t> pixels) noexcept
    {
        if (width == 0 || height == 0)
        {
            return E_INVALIDARG;
        }

        std::uint32_t bytesPerPixel = 0;

        switch (format)
        {
        case DXGI_FORMAT_B8G8R8A8_UNORM:
            bytesPerPixel = 4;
            break;

        case DXGI_FORMAT_R8_UNORM:
            bytesPerPixel = 1;
            break;

        default:
            return E_INVALIDARG;
        }

        // 곱셈 전에 검사하여 행 크기의 오버플로도 방지한다.
        if (width > stride / bytesPerPixel)
        {
            return E_INVALIDARG;
        }

        const std::size_t rowBytes = static_cast<std::size_t>(width) * bytesPerPixel;

        if (pixels.size() < rowBytes)
        {
            return E_INVALIDARG;
        }

        // 마지막 행 뒤의 여백은 없어도 된다.
        // 필요한 전체 크기를 곱하기 전에 나눗셈으로 범위를 검사한다.
        if ((height - 1) > (pixels.size() - rowBytes) / stride)
        {
            return E_INVALIDARG;
        }

        // 검사가 모두 끝난 뒤에만 기존 이미지 상태를 교체한다.
        m_pixels = std::move(pixels);
        m_tiles.clear();
        m_imageWidth = width;
        m_imageHeight = height;
        m_imageStride = stride;
        m_imageFormat = format;

        return S_OK;
    }

    void TileCache::ClearImage() noexcept
    {
        m_tiles.clear();

        // 원본 픽셀과 확보한 버퍼 용량을 함께 해제한다.
        std::vector<std::uint8_t>{}.swap(m_pixels);

        m_imageWidth = 0;
        m_imageHeight = 0;
        m_imageStride = 0;
        m_imageFormat = DXGI_FORMAT_UNKNOWN;
    }

    bool TileCache::TryGetTileRegion(TileIndex index, TileRegion& region) const noexcept
    {
        // 실패했을 때 이전 계산 결과가 남지 않도록 비운다.
        region = {};

        if (index.m_column >= GetColumnCount() ||
            index.m_row >= GetRowCount())
        {
            return false;
        }

        // 번호를 먼저 검증했으므로 시작점은 이미지 범위 안에 있다.
        const std::uint32_t x = index.m_column * TileSize;
        const std::uint32_t y = index.m_row * TileSize;

        region.m_x = x;
        region.m_y = y;
        region.m_width = (std::min)(TileSize, m_imageWidth - x);
        region.m_height = (std::min)(TileSize, m_imageHeight - y);

        return true;
    }

    bool TileCache::TryGetTileUploadRegion(TileIndex index, TileRegion& region) const noexcept
    {
        region = {};

        TileRegion tile{};

        if (!TryGetTileRegion(index, tile))
        {
            return false;
        }

        const std::uint32_t left = tile.m_x > 0 ? tile.m_x - 1 : 0;
        const std::uint32_t top = tile.m_y > 0 ? tile.m_y - 1 : 0;
        std::uint32_t right = tile.m_x + tile.m_width;
        std::uint32_t bottom = tile.m_y + tile.m_height;

        // 원본 이미지 안에 이웃 픽셀이 있을 때만 영역을 확장한다.
        if (right < m_imageWidth)
        {
            ++right;
        }

        if (bottom < m_imageHeight)
        {
            ++bottom;
        }

        region.m_x = left;
        region.m_y = top;
        region.m_width = right - left;
        region.m_height = bottom - top;

        return true;
    }

    bool TileCache::TryGetTilePixels(TileIndex index, TilePixels& pixels) const noexcept
    {
        // 실패 시 이전 주소와 영역 정보가 남지 않도록 비운다.
        pixels = {};

        // 크기만 설정된 상태에는 실제 원본 픽셀이 없다.
        if (m_pixels.empty())
        {
            return false;
        }

        TileRegion region{};
        if (!TryGetTileUploadRegion(index, region))
        {
            return false;
        }

        std::uint32_t bytesPerPixel = 0;

        switch (m_imageFormat)
        {
        case DXGI_FORMAT_B8G8R8A8_UNORM:
            bytesPerPixel = 4;
            break;

        case DXGI_FORMAT_R8_UNORM:
            bytesPerPixel = 1;
            break;

        default:
            return false;
        }

        // 곱셈 전에 size_t로 변환하여 32비트 정수 연산을 피한다.
        const std::size_t offset =
            static_cast<std::size_t>(region.m_y) * m_imageStride +
            static_cast<std::size_t>(region.m_x) * bytesPerPixel;

        pixels.m_region = region;
        pixels.m_data = m_pixels.data() + offset;
        pixels.m_stride = m_imageStride;
        pixels.m_format = m_imageFormat;

        return true;
    }

    bool TileCache::TryGetVisibleTileRange(
        double left,    // 뷰 좌표가 아닌 이미지 좌표
        double top,     // 뷰 좌표가 아닌 이미지 좌표
        double right,   // 뷰 좌표가 아닌 이미지 좌표
        double bottom,  // 뷰 좌표가 아닌 이미지 좌표
        TileRange& range) const noexcept
    {
        range = {};

        if (m_imageWidth == 0 || m_imageHeight == 0)
        {
            return false;
        }

        if (!std::isfinite(left) || !std::isfinite(top) ||
            !std::isfinite(right) || !std::isfinite(bottom))
        {
            return false;
        }

        if (left >= right || top >= bottom)
        {
            return false;
        }

        const double imageWidth = static_cast<double>(m_imageWidth);
        const double imageHeight = static_cast<double>(m_imageHeight);

        // 화면에 보이는 영역 중 원본 이미지와 겹치는 부분만 남긴다.
        left = std::clamp(left, 0.0, imageWidth);
        top = std::clamp(top, 0.0, imageHeight);
        right = std::clamp(right, 0.0, imageWidth);
        bottom = std::clamp(bottom, 0.0, imageHeight);

        if (left >= right || top >= bottom)
        {
            return false;
        }

        // 시작 번호는 포함하고 끝 번호는 포함하지 않는다.
        range.m_firstColumn = static_cast<std::uint32_t>(std::floor(left / TileSize));
        range.m_firstRow = static_cast<std::uint32_t>(std::floor(top / TileSize));

        range.m_endColumn = static_cast<std::uint32_t>(std::ceil(right / TileSize));
        range.m_endRow = static_cast<std::uint32_t>(std::ceil(bottom / TileSize));

        // 극히 작은 양수 영역의 나눗셈이 0이 되어도 교차하는 타일 하나는 포함한다.
        range.m_endColumn = (std::max)(range.m_endColumn, range.m_firstColumn + 1);
        range.m_endRow = (std::max)(range.m_endRow, range.m_firstRow + 1);

        return true;
    }

    HRESULT TileCache::GetOrCreateTile(
        ID3D11Device& device,
        TileIndex index,
        ID3D11ShaderResourceView*& imageView)
    {
        imageView = nullptr;

        // 하나의 캐시에 서로 다른 장치의 GPU 자원이 섞이지 않도록 한다.
        if (!m_tiles.empty())
        {
            Microsoft::WRL::ComPtr<ID3D11Device> cachedDevice;
            m_tiles.front().m_imageView->GetDevice(cachedDevice.GetAddressOf());

            if (cachedDevice.Get() != &device)
            {
                return E_INVALIDARG;
            }
        }

        for (const auto& tile : m_tiles)
        {
            if (tile.m_index.m_column == index.m_column &&
                tile.m_index.m_row == index.m_row)
            {
                imageView = tile.m_imageView.Get();

                return S_OK;
            }
        }

        TilePixels pixels{};
        if (!TryGetTilePixels(index, pixels))
        {
            return E_INVALIDARG;
        }

        D3D11_TEXTURE2D_DESC description{};
        description.Width = pixels.m_region.m_width;
        description.Height = pixels.m_region.m_height;
        description.MipLevels = 1;
        description.ArraySize = 1;
        description.Format = pixels.m_format;
        description.SampleDesc.Count = 1;
        description.Usage = D3D11_USAGE_IMMUTABLE;
        description.BindFlags = D3D11_BIND_SHADER_RESOURCE;

        D3D11_SUBRESOURCE_DATA initialData{};
        initialData.pSysMem = pixels.m_data;
        initialData.SysMemPitch = pixels.m_stride;

        Microsoft::WRL::ComPtr<ID3D11Texture2D> texture;
        HRESULT result = device.CreateTexture2D(
            &description,
            &initialData,
            texture.GetAddressOf());

        if (FAILED(result))
        {
            return result;
        }

        CachedTile tile{};
        tile.m_index = index;

        result = device.CreateShaderResourceView(
            texture.Get(),
            nullptr,
            tile.m_imageView.GetAddressOf());

        if (FAILED(result))
        {
            return result;
        }

        try
        {
            m_tiles.push_back(std::move(tile));
        }
        catch (const std::bad_alloc&)
        {
            return E_OUTOFMEMORY;
        }
        catch (...)
        {
            return E_FAIL;
        }

        imageView = m_tiles.back().m_imageView.Get();

        return S_OK;
    }
}