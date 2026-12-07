#include "TileCache.h"

#include <algorithm> // for std::min, std::max, std::clamp
#include <cstddef>   // for std::size_t
#include <cstdint>   // for std::uint8_t, std::uint32_t
#include <utility>   // for std::move
#include <vector>    // for std::vector
#include <cmath>     // for std::isfinite, std::floor, std::ceil
#include <new>       // for std::bad_alloc
#include <span>      // for std::span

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
        m_tilesByLod.clear();
        m_tileDevice.Reset();
        m_lodImages.clear();
        m_pixels = std::move(pixels);

        m_imageWidth = width;
        m_imageHeight = height;
        m_imageStride = stride;
        m_imageFormat = format;

        return S_OK;
    }

    void TileCache::ClearImage() noexcept
    {
        m_tilesByLod.clear();
        m_tileDevice.Reset();
        m_lodImages.clear();

        // 원본 픽셀과 확보한 버퍼 용량을 함께 해제한다.
        std::vector<std::uint8_t>{}.swap(m_pixels);

        m_imageWidth = 0;
        m_imageHeight = 0;
        m_imageStride = 0;
        m_imageFormat = DXGI_FORMAT_UNKNOWN;
    }

    std::uint32_t TileCache::GetLodCount() const noexcept
    {
        if (m_imageWidth == 0 || m_imageHeight == 0)
        {
            return 0;
        }

        std::uint32_t width = m_imageWidth;
        std::uint32_t height = m_imageHeight;
        std::uint32_t count = 1;

        while (width > 1 || height > 1)
        {
            // 홀수 크기는 올림, 오버플로 문제도 피하는 수식 적용
            width = width / 2 + width % 2;
            height = height / 2 + height % 2;

            ++count;
        }

        return count;
    }

    bool TileCache::TryGetLodSize(std::uint32_t level, LodSize& size) const noexcept
    {
        size = {};

        if (level >= GetLodCount())
        {
            return false;
        }

        std::uint32_t width = m_imageWidth;
        std::uint32_t height = m_imageHeight;

        for (std::uint32_t current = 0; current < level; ++current)
        {
            // 각 단계에서 홀수 크기의 마지막 행과 열도 포함한다.
            width = width / 2 + width % 2;
            height = height / 2 + height % 2;
        }

        size.m_width = width;
        size.m_height = height;

        return true;
    }

    HRESULT TileCache::EnsureLod(std::uint32_t level)
    {
        // 크기만 설정된 상태에는 축소에 사용할 원본 픽셀이 없다.
        if (!HasImage() || level >= GetLodCount())
        {
            return E_INVALIDARG;
        }

        try
        {
            while (m_lodImages.size() < level)
            {
                LodSize sourceSize{};
                std::uint32_t sourceStride = 0;
                std::span<const std::uint8_t> sourcePixels{};

                if (m_lodImages.empty())
                {
                    sourceSize = { m_imageWidth, m_imageHeight };
                    sourceStride = m_imageStride;
                    sourcePixels = m_pixels;
                }
                else
                {
                    const auto& source = m_lodImages.back();
                    sourceSize = source.m_size;
                    sourceStride = source.m_stride;
                    sourcePixels = source.m_pixels;
                }

                LodImage next{};

                const HRESULT result = BuildNextLod(sourceSize, sourceStride, sourcePixels, m_imageFormat, next);

                if (FAILED(result))
                {
                    return result;
                }

                // 입력 참조를 사용하는 계산이 끝난 뒤에만 목록을 확장한다.
                m_lodImages.push_back(std::move(next));
            }
        }
        catch (const std::bad_alloc&)
        {
            return E_OUTOFMEMORY;
        }
        catch (...)
        {
            return E_FAIL;
        }

        return S_OK;
    }

    bool TileCache::TryGetTileRegion(TileIndex index, TileRegion& region) const noexcept
    {
        // 실패했을 때 이전 계산 결과가 남지 않도록 비운다.
        region = {};

        LodSize size{};

        if (!TryGetLodSize(index.m_level, size))
        {
            return false;
        }

        const std::uint32_t columnCount = size.m_width / TileSize + (size.m_width % TileSize != 0 ? 1u : 0u);
        const std::uint32_t rowCount = size.m_height / TileSize + (size.m_height % TileSize != 0 ? 1u : 0u);

        if (index.m_column >= columnCount || index.m_row >= rowCount)
        {
            return false;
        }

        // 번호를 먼저 검증했으므로 시작점은 이미지 범위 안에 있다.
        const std::uint32_t x = index.m_column * TileSize;
        const std::uint32_t y = index.m_row * TileSize;

        region.m_x = x;
        region.m_y = y;
        region.m_width = (std::min)(TileSize, size.m_width - x);
        region.m_height = (std::min)(TileSize, size.m_height - y);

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

        LodSize size{};

        if (!TryGetLodSize(index.m_level, size))
        {
            return false;
        }

        const std::uint32_t left = tile.m_x > 0 ? tile.m_x - 1 : 0;
        const std::uint32_t top = tile.m_y > 0 ? tile.m_y - 1 : 0;

        std::uint32_t right = tile.m_x + tile.m_width;
        std::uint32_t bottom = tile.m_y + tile.m_height;

        // 해당 LOD 안에 이웃 픽셀이 있을 때만 영역을 확장한다.
        if (right < size.m_width)
        {
            ++right;
        }

        if (bottom < size.m_height)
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

        if (!HasImage())
        {
            return false;
        }

        TileRegion region{};

        if (!TryGetTileUploadRegion(index, region))
        {
            return false;
        }

        const std::uint8_t* sourceData = nullptr;
        std::uint32_t sourceStride = 0;

        if (index.m_level == 0)
        {
            sourceData = m_pixels.data();
            sourceStride = m_imageStride;
        }
        else
        {
            // 이 함수는 조회만 한다. 생성되지 않은 LOD는 반환하지 않는다.
            if (index.m_level > m_lodImages.size())
            {
                return false;
            }

            const auto& source = m_lodImages[index.m_level - 1];

            sourceData = source.m_pixels.data();
            sourceStride = source.m_stride;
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
            static_cast<std::size_t>(region.m_y) * sourceStride +
            static_cast<std::size_t>(region.m_x) * bytesPerPixel;

        pixels.m_region = region;
        pixels.m_data = sourceData + offset;
        pixels.m_stride = sourceStride;
        pixels.m_format = m_imageFormat;

        return true;
    }

    bool TileCache::TryGetVisibleTileRange(
        double left,    // 선택한 LOD의 픽셀 좌표
        double top,     // 선택한 LOD의 픽셀 좌표
        double right,   // 선택한 LOD의 픽셀 좌표
        double bottom,  // 선택한 LOD의 픽셀 좌표
        TileRange& range,
        std::uint32_t level) const noexcept
    {
        range = {};

        LodSize size{};

        if (!TryGetLodSize(level, size))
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

        const double imageWidth = static_cast<double>(size.m_width);
        const double imageHeight = static_cast<double>(size.m_height);

        // 입력 영역 중 선택한 LOD 이미지와 겹치는 부분만 남긴다.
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

        // 잘못된 입력으로 슬롯이나 CPU 축소본을 생성하지 않는다.
        TileRegion region{};

        if (!HasImage() || !TryGetTileRegion(index, region))
        {
            return E_INVALIDARG;
        }

        if (m_tileDevice && m_tileDevice.Get() != &device)
        {
            return E_INVALIDARG;
        }

        const std::size_t columnCount = GetColumnCount(index.m_level);
        const std::size_t rowCount = GetRowCount(index.m_level);

        try
        {
            if (m_tilesByLod.empty())
            {
                m_tilesByLod.resize(GetLodCount());
            }

            auto& slots = m_tilesByLod[index.m_level];

            if (slots.empty())
            {
                // 곱셈 전에 검사하고, 빈 COM 포인터 슬롯만 확보한다.
                if (rowCount > slots.max_size() / columnCount)
                {
                    return E_OUTOFMEMORY;
                }

                slots.resize(rowCount * columnCount);
            }
        }
        catch (const std::bad_alloc&)
        {
            return E_OUTOFMEMORY;
        }
        catch (...)
        {
            return E_FAIL;
        }

        auto& slot = m_tilesByLod[index.m_level][static_cast<std::size_t>(index.m_row) * columnCount + index.m_column];

        if (slot)
        {
            imageView = slot.Get();

            return S_OK;
        }

        HRESULT result = EnsureLod(index.m_level);

        if (FAILED(result))
        {
            return result;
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
        result = device.CreateTexture2D(
            &description,
            &initialData,
            texture.GetAddressOf());

        if (FAILED(result))
        {
            return result;
        }

        Microsoft::WRL::ComPtr<ID3D11ShaderResourceView> createdView;

        result = device.CreateShaderResourceView(
            texture.Get(),
            nullptr,
            createdView.GetAddressOf());

        if (FAILED(result))
        {
            return result;
        }

        // 모든 GPU 자원 생성에 성공한 뒤에만 슬롯과 장치를 확정한다.
        slot = std::move(createdView);
        m_tileDevice = &device;
        imageView = slot.Get();

        return S_OK;
    }

    HRESULT TileCache::BuildNextLod(
        const LodSize& sourceSize,
        std::uint32_t sourceStride,
        std::span<const std::uint8_t> sourcePixels,
        DXGI_FORMAT format,
        LodImage& output)
    {
        if (sourceSize.m_width == 0 || sourceSize.m_height == 0)
        {
            return E_INVALIDARG;
        }

        // 1×1은 마지막 단계이므로 다음 LOD를 만들지 않는다.
        if (sourceSize.m_width == 1 && sourceSize.m_height == 1)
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

        if (sourceSize.m_width > sourceStride / bytesPerPixel)
        {
            return E_INVALIDARG;
        }

        const std::size_t sourceRowBytes = static_cast<std::size_t>(sourceSize.m_width) * bytesPerPixel;

        if (sourcePixels.size() < sourceRowBytes)
        {
            return E_INVALIDARG;
        }

        // 마지막 행 뒤의 여백 없이도 전체 입력 픽셀에 접근할 수 있는지 검사한다.
        if ((sourceSize.m_height - 1) > (sourcePixels.size() - sourceRowBytes) / sourceStride)
        {
            return E_INVALIDARG;
        }

        LodImage next{};

        next.m_size.m_width = sourceSize.m_width / 2 + sourceSize.m_width % 2;
        next.m_size.m_height = sourceSize.m_height / 2 + sourceSize.m_height % 2;
        next.m_stride = next.m_size.m_width * bytesPerPixel;

        if (next.m_size.m_height > next.m_pixels.max_size() / next.m_stride)
        {
            return E_OUTOFMEMORY;
        }

        const std::size_t requiredBytes = static_cast<std::size_t>(next.m_stride) * next.m_size.m_height;

        try
        {
            next.m_pixels.resize(requiredBytes);
        }
        catch (const std::bad_alloc&)
        {
            return E_OUTOFMEMORY;
        }
        catch (...)
        {
            return E_FAIL;
        }

        if (format == DXGI_FORMAT_R8_UNORM)
        {
            for (std::uint32_t y = 0; y < next.m_size.m_height; ++y)
            {
                const std::uint32_t sourceY = y * 2;

                // 마지막 행이 홀수로 남으면 존재하는 한 행만 사용한다.
                const std::uint32_t rows = (std::min)(2u, sourceSize.m_height - sourceY);

                auto* destinationRow = next.m_pixels.data() + static_cast<std::size_t>(y) * next.m_stride;

                for (std::uint32_t x = 0; x < next.m_size.m_width; ++x)
                {
                    const std::uint32_t sourceX = x * 2;
                    const std::uint32_t columns = (std::min)(2u, sourceSize.m_width - sourceX);

                    std::uint32_t sum = 0;

                    for (std::uint32_t row = 0; row < rows; ++row)
                    {
                        const auto* sourceRow =
                            sourcePixels.data() +
                            static_cast<std::size_t>(sourceY + row) * sourceStride;

                        for (std::uint32_t column = 0; column < columns; ++column)
                        {
                            sum += sourceRow[sourceX + column];
                        }
                    }

                    const std::uint32_t sampleCount = rows * columns;

                    // 실제 존재하는 픽셀만 평균하고 가장 가까운 정수로 반올림한다.
                    destinationRow[x] = static_cast<std::uint8_t>((sum + sampleCount / 2) / sampleCount);
                }
            }

            output = std::move(next);

            return S_OK;
        }
        else
        {
            // Gray8은 위에서 반환했으므로 여기서는 straight alpha BGRA8을 처리한다.
            for (std::uint32_t y = 0; y < next.m_size.m_height; ++y)
            {
                const std::uint32_t sourceY = y * 2;
                const std::uint32_t rows = (std::min)(2u, sourceSize.m_height - sourceY);

                auto* destinationRow = next.m_pixels.data() + static_cast<std::size_t>(y) * next.m_stride;

                for (std::uint32_t x = 0; x < next.m_size.m_width; ++x)
                {
                    const std::uint32_t sourceX = x * 2;
                    const std::uint32_t columns = (std::min)(2u, sourceSize.m_width - sourceX);

                    std::uint32_t blueSum = 0;
                    std::uint32_t greenSum = 0;
                    std::uint32_t redSum = 0;
                    std::uint32_t alphaSum = 0;

                    for (std::uint32_t row = 0; row < rows; ++row)
                    {
                        const auto* sourceRow =
                            sourcePixels.data() +
                            static_cast<std::size_t>(sourceY + row) * sourceStride;

                        for (std::uint32_t column = 0; column < columns; ++column)
                        {
                            const auto* pixel = sourceRow + static_cast<std::size_t>(sourceX + column) * 4;

                            const std::uint32_t alpha = pixel[3];

                            // 투명한 픽셀의 숨은 색상이 축소 결과에 섞이지 않게 한다.
                            blueSum += static_cast<std::uint32_t>(pixel[0]) * alpha;
                            greenSum += static_cast<std::uint32_t>(pixel[1]) * alpha;
                            redSum += static_cast<std::uint32_t>(pixel[2]) * alpha;
                            alphaSum += alpha;
                        }
                    }

                    const std::uint32_t sampleCount = rows * columns;
                    const std::uint32_t averagedAlpha = (alphaSum + sampleCount / 2) / sampleCount;

                    auto* destination = destinationRow + static_cast<std::size_t>(x) * 4;

                    // 반올림 후 완전히 투명해지는 경우에도 숨은 색상을 남기지 않는다.
                    if (averagedAlpha == 0)
                    {
                        destination[0] = 0;
                        destination[1] = 0;
                        destination[2] = 0;
                        destination[3] = 0;
                    }
                    else
                    {
                        destination[0] = static_cast<std::uint8_t>((blueSum + alphaSum / 2) / alphaSum);
                        destination[1] = static_cast<std::uint8_t>((greenSum + alphaSum / 2) / alphaSum);
                        destination[2] = static_cast<std::uint8_t>((redSum + alphaSum / 2) / alphaSum);
                        destination[3] = static_cast<std::uint8_t>(averagedAlpha);
                    }
                }
            }

            output = std::move(next);

            return S_OK;
        }
    }
}
