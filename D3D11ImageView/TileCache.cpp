#include "TileCache.h"

#include <algorithm> // for std::min, std::max, std::clamp, std::sort, std::fill
#include <cstddef>   // for std::size_t
#include <cstdint>   // for std::uint8_t, std::uint32_t, std::uint64_t
#include <utility>   // for std::move
#include <vector>    // for std::vector
#include <cmath>     // for std::isfinite, std::floor, std::ceil
#include <optional> // for std::optional
#include <new>       // for std::bad_alloc
#include <span>      // for std::span
#include <memory> // for std::make_shared
#include <stop_token> // for std::stop_token
#include <initializer_list> // for std::initializer_list

namespace D3D11ImageView
{
    bool TileCache::TryReadPixel(UINT x, UINT y, PixelSample& pixel) const noexcept
    {
        pixel = {};

        if (!HasImage() || x >= m_imageWidth || y >= m_imageHeight)
        {
            return false;
        }

        // 표시 중인 LOD와 무관하게 행 패딩을 포함한 원본 주소를 사용한다.
        const auto& image = *m_originalImage;
        const auto* row = image.m_pixels.data() + static_cast<std::size_t>(y) * image.m_stride;

        if (image.m_format == DXGI_FORMAT_R8_UNORM)
        {
            pixel = { x, y, true, row[x], row[x], row[x], 255 };
        }
        else
        {
            const auto* bgra = row + static_cast<std::size_t>(x) * 4;
            pixel = { x, y, false, bgra[2], bgra[1], bgra[0], bgra[3] };
        }

        return true;
    }

    HRESULT TileCache::SetImage(
        std::uint32_t width,
        std::uint32_t height,
        std::uint32_t stride,
        DXGI_FORMAT format,
        std::vector<std::uint8_t> pixels) noexcept
    {
        const auto requiredBytes = RequiredImageBytes(width, height, stride, format, pixels.size());

        if (!requiredBytes)
        {
            return E_INVALIDARG;
        }

        SharedLodImage originalImage;

        try
        {
            auto image = std::make_shared<LodImage>();

            image->m_size = { width, height };
            image->m_stride = stride;
            image->m_format = format;
            image->m_pixels = std::move(pixels);

            originalImage = std::move(image);
        }
        catch (const std::bad_alloc&)
        {
            return E_OUTOFMEMORY;
        }
        catch (...)
        {
            return E_FAIL;
        }

        BeginImageChange();

        m_tilesByLod.clear();
        m_gpuTileBytes = 0;
        m_currentFrame = 0;
        m_tileDevice.Reset();
        m_originalImage = std::move(originalImage);

        m_imageWidth = width;
        m_imageHeight = height;
        m_imageFormat = format;
        m_cpuLodBudgetBytes = CalculateCpuLodBudget();

        return S_OK;
    }

    void TileCache::ClearImage() noexcept
    {
        BeginImageChange();

        m_tilesByLod.clear();
        m_gpuTileBytes = 0;
        m_currentFrame = 0;
        m_tileDevice.Reset();

        m_imageWidth = 0;
        m_imageHeight = 0;
        m_imageFormat = DXGI_FORMAT_UNKNOWN;
        m_cpuLodBudgetBytes = m_fixedCpuLodBudget.value_or(MinAutoBudget);
    }

    void TileCache::BeginImageChange() noexcept
    {
        ++m_imageGeneration;

        // 0은 아직 발급하지 않은 번호로 남겨 둔다.
        if (m_imageGeneration == 0)
        {
            ++m_imageGeneration;
        }

        CancelLodWork();

        ReleaseCpuImage(0, std::move(m_originalImage));
        for (std::uint32_t i = 0; i < m_lodImages.size(); ++i)
        {
            ReleaseCpuImage(i + 1, std::move(m_lodImages[i]));
        }

        m_lodImages.clear();
        m_lodLastUsed.clear();
    }

    bool TileCache::TryCreateLodBuildRequest(std::uint32_t targetLevel, LodBuildRequest& request) const noexcept
    {
        request = {};

        if (!HasImage() || m_imageGeneration == 0 || targetLevel >= GetLodCount())
        {
            return false;
        }

        // LOD 0 은 이미 보관 중인 원본이다
        if (targetLevel == 0)
        {
            return false;
        }

        if (targetLevel <= m_lodImages.size() && m_lodImages[targetLevel - 1])
        {
            return false;
        }

        std::uint32_t sourceLevel = 0;
        SharedLodImage source = m_originalImage;

        // 목표보다 상세한 단계 중 가장 가까운 준비된 축소본을 찾는다.
        for (std::uint32_t level = targetLevel - 1; level > 0; --level)
        {
            if (level <= m_lodImages.size() && m_lodImages[level - 1])
            {
                sourceLevel = level;
                source = m_lodImages[level - 1];

                break;
            }
        }

        request.m_imageGeneration = m_imageGeneration;
        request.m_sourceLevel = sourceLevel;
        request.m_targetLevel = targetLevel;
        request.m_source = std::move(source);

        return true;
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

    bool TileCache::TryGetReadyLod(std::uint32_t targetLevel, std::uint32_t& readyLevel) const noexcept
    {
        readyLevel = 0;

        if (!HasImage() || targetLevel >= GetLodCount())
        {
            return false;
        }

        for (std::uint32_t level = targetLevel; level > 0; --level)
        {
            // 목록의 인덱스 0은 LOD 1이다.
            if (level <= m_lodImages.size() && m_lodImages[level - 1])
            {
                readyLevel = level;

                return true;
            }
        }

        // 준비된 축소본이 없더라도 원본인 LOD 0은 사용할 수 있다.
        return true;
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
            sourceData = m_originalImage->m_pixels.data();
            sourceStride = m_originalImage->m_stride;
        }
        else
        {
            // 이 함수는 조회만 한다. 생성되지 않은 LOD는 반환하지 않는다.
            if (index.m_level > m_lodImages.size() || !m_lodImages[index.m_level - 1])
            {
                return false;
            }

            const auto& source = *m_lodImages[index.m_level - 1];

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

    std::uint64_t TileCache::GetOriginalImageBytes() const noexcept
    {
        return m_originalImage ? m_originalImage->m_pixels.capacity() : 0;
    }

    std::uint64_t TileCache::GetCpuLodBytes() const noexcept
    {
        std::uint64_t bytes = 0;
        for (const auto& image : m_lodImages)
        {
            if (image)
            {
                bytes += image->m_pixels.capacity();
            }
        }

        return bytes;
    }

    void TileCache::SetCpuLodBudgetBytes(std::optional<std::uint64_t> bytes) noexcept
    {
        m_fixedCpuLodBudget = bytes;
        m_cpuLodBudgetBytes = CalculateCpuLodBudget();
    }

    std::uint64_t TileCache::CalculateCpuLodBudget() const noexcept
    {
        if (m_fixedCpuLodBudget)
        {
            return *m_fixedCpuLodBudget;
        }

        // 원본과 행 여백을 제외한 축소본만 집계한다. 홀수 크기도 실제 생성 규칙을 따른다.
        const auto bytesPerPixel = m_imageFormat == DXGI_FORMAT_R8_UNORM ? 1u : 4u;
        std::uint64_t total = 0;
        LodSize size{};

        for (std::uint32_t level = 1; TryGetLodSize(level, size); ++level)
        {
            const auto pixels = static_cast<std::uint64_t>(size.m_width) * size.m_height;

            if (pixels > (MaxAutoBudget - total) / bytesPerPixel)
            {
                return MaxAutoBudget;
            }

            total += pixels * bytesPerPixel;
        }

        return (std::max)(MinAutoBudget, total);
    }

    void TileCache::TrimCpuLods(std::uint32_t displayedLevel, std::uint32_t preparingLevel,
        std::uint32_t fallbackLevel) noexcept
    {
        try
        {
            m_lodLastUsed.resize(m_lodImages.size());
        }
        catch (...)
        {
            return;
        }
        for (const auto level : {displayedLevel, preparingLevel, fallbackLevel})
        {
            if (level > 0 && level <= m_lodLastUsed.size())
            {
                m_lodLastUsed[level - 1] = m_currentFrame;
            }
        }
        auto bytes = GetCpuLodBytes();
        while (bytes > m_cpuLodBudgetBytes)
        {
            std::size_t oldest = m_lodImages.size();
            for (std::size_t i = 0; i < m_lodImages.size(); ++i)
            {
                // 작업 요청이 참조 중인 입력은 보존한다. 원본은 이 목록에 없다.
                if (!m_lodImages[i] || m_lodImages[i].use_count() != 1 ||
                    i + 1 == displayedLevel || i + 1 == preparingLevel || i + 1 == fallbackLevel)
                {
                    continue;
                }
                if (oldest == m_lodImages.size() || m_lodLastUsed[i] < m_lodLastUsed[oldest])
                {
                    oldest = i;
                }
            }
            if (oldest == m_lodImages.size())
            {
                break;
            }
            bytes -= m_lodImages[oldest]->m_pixels.capacity();
            ReleaseCpuImage(static_cast<std::uint32_t>(oldest + 1), std::move(m_lodImages[oldest]));
            m_lodLastUsed[oldest] = 0;
        }
    }

    void TileCache::BeginFrame() noexcept
    {
        ++m_currentFrame;

        if (m_currentFrame == 0)
        {
            // 순번이 순환하면 이전 기록을 비우고 1부터 다시 시작한다.
            for (auto& slots : m_tilesByLod)
            {
                for (auto& slot : slots)
                {
                    slot.m_lastUsedFrame = 0;
                }
            }

            std::fill(m_lodLastUsed.begin(), m_lodLastUsed.end(), 0);
            m_currentFrame = 1;
        }
    }

    void TileCache::ProtectGpuTileRange(std::uint32_t level, const TileRange& range, std::uint32_t margin) noexcept
    {
        if (level >= m_tilesByLod.size() ||
            m_tilesByLod[level].empty() ||
            range.m_firstColumn >= range.m_endColumn ||
            range.m_firstRow >= range.m_endRow)
        {
            return;
        }

        const auto columns = GetColumnCount(level);
        const auto rows = GetRowCount(level);

        if (range.m_endColumn > columns || range.m_endRow > rows)
        {
            return;
        }

        // 먼저 여유 폭을 제한해 이미지 양 끝에서 부호 없는 정수의 범위를 넘지 않게 한다.
        const auto firstColumn = range.m_firstColumn - (std::min)(margin, range.m_firstColumn);
        const auto firstRow = range.m_firstRow - (std::min)(margin, range.m_firstRow);
        const auto endColumn = range.m_endColumn + (std::min)(margin, columns - range.m_endColumn);
        const auto endRow = range.m_endRow + (std::min)(margin, rows - range.m_endRow);
        auto& slots = m_tilesByLod[level];

        // 화면 밖 타일은 마지막 사용 시점을 유지해 예산 초과 시 LRU 후보로 남긴다.
        for (auto row = firstRow; row < endRow; ++row)
        {
            const auto offset = static_cast<std::size_t>(row) * columns;

            for (auto column = firstColumn; column < endColumn; ++column)
            {
                auto& tile = slots[offset + column];

                if (tile.m_imageView)
                {
                    tile.m_lastUsedFrame = m_currentFrame;
                }
            }
        }
    }

    void TileCache::TrimGpuCache() noexcept
    {
        if (m_currentFrame == 0 || m_gpuTileBytes <= m_gpuTileBudgetBytes)
        {
            return;
        }

        // 한 번 모아서 정렬하므로 타일을 지울 때마다 전체 캐시를 다시 찾지 않는다.
        std::vector<TileEntry*> candidates;

        try
        {
            for (auto& slots : m_tilesByLod)
            {
                for (auto& slot : slots)
                {
                    if (slot.m_imageView && slot.m_lastUsedFrame != m_currentFrame)
                    {
                        candidates.push_back(&slot);
                    }
                }
            }
        }
        catch (...)
        {
            // 후보 목록 확보 실패 시 캐시를 유지하고 다음 정리 기회에 재시도한다.
            return;
        }

        std::sort(candidates.begin(), candidates.end(),
            [](const TileEntry* left, const TileEntry* right) noexcept
            {
                return left->m_lastUsedFrame < right->m_lastUsedFrame;
            });

        for (auto* slot : candidates)
        {
            if (m_gpuTileBytes <= m_gpuTileBudgetBytes)
            {
                break;
            }

            m_gpuTileBytes -= slot->m_byteSize;
            *slot = {};
        }
    }

    bool TileCache::TryGetCachedTile(TileIndex index, ID3D11ShaderResourceView*& imageView) noexcept
    {
        imageView = nullptr;

        TileRegion region{};

        if (!TryGetTileRegion(index, region) || index.m_level >= m_tilesByLod.size())
        {
            return false;
        }

        auto& slots = m_tilesByLod[index.m_level];

        const std::size_t slotIndex =
            static_cast<std::size_t>(index.m_row) * GetColumnCount(index.m_level) + index.m_column;

        if (slotIndex >= slots.size() || !slots[slotIndex].m_imageView)
        {
            return false;
        }

        slots[slotIndex].m_lastUsedFrame = m_currentFrame;
        imageView = slots[slotIndex].m_imageView.Get();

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

        if (slot.m_imageView)
        {
            slot.m_lastUsedFrame = m_currentFrame;
            imageView = slot.m_imageView.Get();

            return S_OK;
        }

        TilePixels pixels{};

        // GPU 타일 생성에서는 CPU 축소를 시작하지 않는다.
        if (!TryGetTilePixels(index, pixels))
        {
            return E_PENDING;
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
        slot.m_imageView = std::move(createdView);
        m_tileDevice = &device;

        const std::uint64_t bytesPerPixel = description.Format == DXGI_FORMAT_R8_UNORM ? 1u : 4u;
        slot.m_byteSize =
            static_cast<std::uint64_t>(description.Width) *
            description.Height *
            bytesPerPixel;

        m_gpuTileBytes += slot.m_byteSize;

        slot.m_lastUsedFrame = m_currentFrame;
        imageView = slot.m_imageView.Get();

        return S_OK;
    }

    HRESULT TileCache::PrepareNextLod(
        const LodSize& sourceSize,
        std::uint32_t sourceStride,
        std::span<const std::uint8_t> sourcePixels,
        DXGI_FORMAT format,
        LodImage& output,
        std::stop_token stopToken) noexcept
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

        if (stopToken.stop_requested())
        {
            return HRESULT_FROM_WIN32(ERROR_CANCELLED);
        }

        LodImage next{};

        next.m_size.m_width = sourceSize.m_width / 2 + sourceSize.m_width % 2;
        next.m_size.m_height = sourceSize.m_height / 2 + sourceSize.m_height % 2;
        next.m_stride = next.m_size.m_width * bytesPerPixel;
        next.m_format = format;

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

        if (stopToken.stop_requested())
        {
            return HRESULT_FROM_WIN32(ERROR_CANCELLED);
        }

        output = std::move(next);

        return S_OK;
    }

    HRESULT TileCache::BuildLodRows(
        const LodSize& sourceSize,
        std::uint32_t sourceStride,
        std::span<const std::uint8_t> sourcePixels,
        LodImage& destination,
        std::uint32_t firstRow,
        std::uint32_t endRow,
        std::stop_token stopToken) noexcept
    {
        if (firstRow > endRow || endRow > destination.m_size.m_height)
        {
            return E_INVALIDARG;
        }

        if (stopToken.stop_requested())
        {
            return HRESULT_FROM_WIN32(ERROR_CANCELLED);
        }

        if (destination.m_format == DXGI_FORMAT_R8_UNORM)
        {
            for (std::uint32_t y = firstRow; y < endRow; ++y)
            {
                if (stopToken.stop_requested())
                {
                    return HRESULT_FROM_WIN32(ERROR_CANCELLED);
                }

                const std::uint32_t sourceY = y * 2;

                // 마지막 행이 홀수로 남으면 존재하는 한 행만 사용한다.
                const std::uint32_t rows = (std::min)(2u, sourceSize.m_height - sourceY);

                auto* destinationRow = destination.m_pixels.data() + static_cast<std::size_t>(y) * destination.m_stride;

                for (std::uint32_t x = 0; x < destination.m_size.m_width; ++x)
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

            return S_OK;
        }
        else
        {
            // Gray8은 위에서 반환했으므로 여기서는 straight alpha BGRA8을 처리한다.
            for (std::uint32_t y = firstRow; y < endRow; ++y)
            {
                if (stopToken.stop_requested())
                {
                    return HRESULT_FROM_WIN32(ERROR_CANCELLED);
                }

                const std::uint32_t sourceY = y * 2;
                const std::uint32_t rows = (std::min)(2u, sourceSize.m_height - sourceY);

                auto* destinationRow = destination.m_pixels.data() + static_cast<std::size_t>(y) * destination.m_stride;

                for (std::uint32_t x = 0; x < destination.m_size.m_width; ++x)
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

                    auto* destinationPixel = destinationRow + static_cast<std::size_t>(x) * 4;

                    // 반올림 후 완전히 투명해지는 경우에도 숨은 색상을 남기지 않는다.
                    if (averagedAlpha == 0)
                    {
                        destinationPixel[0] = 0;
                        destinationPixel[1] = 0;
                        destinationPixel[2] = 0;
                        destinationPixel[3] = 0;
                    }
                    else
                    {
                        destinationPixel[0] = static_cast<std::uint8_t>((blueSum + alphaSum / 2) / alphaSum);
                        destinationPixel[1] = static_cast<std::uint8_t>((greenSum + alphaSum / 2) / alphaSum);
                        destinationPixel[2] = static_cast<std::uint8_t>((redSum + alphaSum / 2) / alphaSum);
                        destinationPixel[3] = static_cast<std::uint8_t>(averagedAlpha);
                    }
                }
            }

            return S_OK;
        }
    }
}
