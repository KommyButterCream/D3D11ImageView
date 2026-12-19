#include "ImageLayer.h"

#include <chrono>  // for std::chrono::steady_clock, std::chrono::milliseconds
#include <cmath>   // for std::isfinite, std::ldexp
#include <cstdint> // for std::uint32_t

namespace D3D11ImageView
{
    // 같은 프레임의 모든 LOD가 원본 기준 가시 영역과 업로드 예산을 공유한다.
    struct ImageLayer::TileFrame
    {
        Point2D m_topLeft;
        Point2D m_bottomRight;
        std::uint32_t m_uploadedCount = 0;
        std::chrono::steady_clock::duration m_uploadTime{};

        [[nodiscard]] bool CanUpload() const noexcept
        {
            constexpr std::uint32_t MaxUploads = 8;
            constexpr auto MaxUploadTime = std::chrono::milliseconds(2);

            return m_uploadedCount < MaxUploads && (m_uploadedCount == 0 || m_uploadTime < MaxUploadTime);
        }
    };

    HRESULT ImageLayer::SetLodWakeEvent(HANDLE wakeEvent) noexcept
    {
        return m_tileCache.SetLodWakeEvent(wakeEvent);
    }

    HRESULT ImageLayer::CollectLodResults(bool& changed) noexcept
    {
        return m_tileCache.CollectLodResults(changed);
    }

    HRESULT ImageLayer::RenderTiles(const FrameContext& frame)
    {
        const auto& camera = frame.m_camera;
        m_tileCache.BeginFrame();

        const std::uint32_t targetLevel = SelectLod(camera.GetZoom());
        const HRESULT requestResult = m_tileCache.RequestLod(targetLevel);
        if (FAILED(requestResult))
        {
            return requestResult;
        }

        std::uint32_t readyLevel = 0;
        if (!m_tileCache.TryGetReadyLod(targetLevel, readyLevel))
        {
            return E_UNEXPECTED;
        }

        if (!m_lod.m_displayed)
        {
            m_lod.m_displayed = readyLevel;
        }

        TileFrame tiles
        {
            camera.ViewToImage({ 0.0, 0.0 }),
            camera.ViewToImage({ static_cast<double>(frame.m_viewWidth), static_cast<double>(frame.m_viewHeight) })
        };

        // 새 LOD 준비를 우선하되 이전 LOD의 보이는 타일도 보호한다.
        bool readyComplete = false;
        HRESULT prepareResult = PrepareVisibleTiles(tiles, readyLevel, readyComplete);

        if (FAILED(prepareResult))
        {
            return prepareResult;
        }

        if (readyComplete)
        {
            m_lod.m_displayed = readyLevel;

            if (!m_lod.m_fallback || readyLevel > *m_lod.m_fallback)
            {
                m_lod.m_fallback = readyLevel;
            }
        }

        m_lod.m_hasPendingUploads = !readyComplete;
        bool displayComplete = readyComplete;

        if (*m_lod.m_displayed != readyLevel)
        {
            prepareResult = PrepareVisibleTiles(tiles, *m_lod.m_displayed, displayComplete);
            if (FAILED(prepareResult))
            {
                return prepareResult;
            }

            m_lod.m_hasPendingUploads = m_lod.m_hasPendingUploads || !displayComplete;
        }

        if (!displayComplete && m_lod.m_fallback && *m_lod.m_fallback != *m_lod.m_displayed)
        {
            bool fallbackComplete = false;
            prepareResult = PrepareVisibleTiles(tiles, *m_lod.m_fallback, fallbackComplete);

            if (FAILED(prepareResult))
            {
                return prepareResult;
            }

            if (fallbackComplete)
            {
                m_lod.m_displayed = *m_lod.m_fallback;
            }
        }

        // 같은 LOD의 가시 타일은 PrepareVisibleTiles에서 이미 보호했다.
        // 다른 LOD로 전환할 때는 줌을 되돌려도 빈 영역이 생기지 않도록 주변을 남긴다.
        if (m_lod.m_fallback && (*m_lod.m_fallback != readyLevel || *m_lod.m_fallback != *m_lod.m_displayed))
        {
            TileCache::LodSize fallbackSize{};
            TileCache::TileRange fallbackRange{};

            if (TryGetVisibleTileRange(tiles, *m_lod.m_fallback, fallbackSize, fallbackRange))
            {
                m_tileCache.ProtectGpuTileRange(*m_lod.m_fallback, fallbackRange, 1);
            }
        }

        const std::uint32_t level = *m_lod.m_displayed;
        const HRESULT result = DrawVisibleTiles(frame, tiles, level);
        if (FAILED(result))
        {
            return result;
        }

        m_tileCache.TrimGpuCache();
        m_tileCache.TrimCpuLods(level, readyLevel, m_lod.m_fallback.value_or(0));

        return S_OK;
    }

    std::uint32_t ImageLayer::SelectLod(double zoom) noexcept
    {
        const std::uint32_t count = m_tileCache.GetLodCount();

        if (count == 0 || !std::isfinite(zoom) || zoom <= 0.0)
        {
            m_lod = {};

            return 0;
        }

        if (!m_lod.m_selected || *m_lod.m_selected >= count)
        {
            // 첫 선택에는 이전 상태가 없으므로 기본 배율 기준을 사용한다.
            std::uint32_t level = 0;
            double pixelScale = zoom;

            while (level + 1 < count && pixelScale <= 0.5)
            {
                pixelScale *= 2.0;
                ++level;
            }

            m_lod.m_selected = level;

            return level;
        }

        std::uint32_t level = *m_lod.m_selected;

        // 현재 LOD의 픽셀 하나가 화면에서 차지하는 대략적인 크기다.
        // std::ldexp(a,b) = a x 2^b
        double pixelScale = std::ldexp(zoom, static_cast<int>(level));

        // 충분히 축소되었을 때만 더 작은 해상도로 전환한다.
        while (level + 1 < count && pixelScale <= 0.45)
        {
            pixelScale *= 2.0;
            ++level;
        }

        // 약간의 확대는 허용하고, 기준을 넘으면 더 상세한 단계로 돌아간다.
        while (level > 0 && pixelScale > 1.10)
        {
            pixelScale *= 0.5;
            --level;
        }

        m_lod.m_selected = level;

        return level;
    }

    bool ImageLayer::TryGetVisibleTileRange(
        const TileFrame& tiles,
        std::uint32_t level,
        TileCache::LodSize& size,
        TileCache::TileRange& range) const noexcept
    {
        if (!m_tileCache.TryGetLodSize(level, size))
        {
            return false;
        }

        const auto imageSize = m_tileCache.GetImageSize();
        const double scaleX = static_cast<double>(imageSize.m_width) / size.m_width;
        const double scaleY = static_cast<double>(imageSize.m_height) / size.m_height;

        return m_tileCache.TryGetVisibleTileRange(
            tiles.m_topLeft.m_x / scaleX, tiles.m_topLeft.m_y / scaleY,
            tiles.m_bottomRight.m_x / scaleX, tiles.m_bottomRight.m_y / scaleY, range, level);
    }

    HRESULT ImageLayer::PrepareVisibleTiles(TileFrame& tiles, std::uint32_t level, bool& complete)
    {
        complete = true;

        TileCache::LodSize size{};
        TileCache::TileRange range{};

        if (!TryGetVisibleTileRange(tiles, level, size, range))
        {
            return S_OK;
        }

        for (std::uint32_t row = range.m_firstRow; row < range.m_endRow; ++row)
        {
            for (std::uint32_t column = range.m_firstColumn; column < range.m_endColumn; ++column)
            {
                const TileCache::TileIndex index{column, row, level};
                ID3D11ShaderResourceView* imageView = nullptr;

                if (m_tileCache.TryGetCachedTile(index, imageView))
                {
                    continue;
                }

                // 예산을 소진해도 나머지 캐시 타일은 이번 프레임에 사용한 것으로 보호한다.
                if (!tiles.CanUpload())
                {
                    complete = false;
                    continue;
                }

                const auto begin = std::chrono::steady_clock::now();
                const HRESULT result = m_tileCache.GetOrCreateTile(*m_device.Get(), index, imageView);
                tiles.m_uploadTime += std::chrono::steady_clock::now() - begin;

                if (FAILED(result))
                {
                    return result;
                }

                ++tiles.m_uploadedCount;
            }
        }

        return S_OK;
    }

    HRESULT ImageLayer::DrawVisibleTiles(
        const FrameContext& frame,
        const TileFrame& tiles,
        std::uint32_t level)
    {
        TileCache::LodSize lodSize{};
        TileCache::TileRange range{};
        if (!TryGetVisibleTileRange(tiles, level, lodSize, range))
        {
            return S_OK;
        }

        const auto imageSize = m_tileCache.GetImageSize();
        const double lodToImageX = static_cast<double>(imageSize.m_width) / lodSize.m_width;
        const double lodToImageY = static_cast<double>(imageSize.m_height) / lodSize.m_height;
        for (std::uint32_t row = range.m_firstRow; row < range.m_endRow; ++row)
        {
            for (std::uint32_t column = range.m_firstColumn; column < range.m_endColumn; ++column)
            {
                const TileCache::TileIndex index{column, row, level};
                ID3D11ShaderResourceView* imageView = nullptr;

                if (!m_tileCache.TryGetCachedTile(index, imageView))
                {
                    continue;
                }

                TileCache::TileRegion region{};
                TileCache::TileRegion uploadRegion{};

                if (!m_tileCache.TryGetTileRegion(index, region) ||
                    !m_tileCache.TryGetTileUploadRegion(index, uploadRegion))
                {
                    return E_UNEXPECTED;
                }

                // 타일 영역은 LOD 좌표이므로, 카메라에 전달하기 전에 원본 좌표로 변환한다.
                const double left = static_cast<double>(region.m_x) * lodToImageX;
                const double top = static_cast<double>(region.m_y) * lodToImageY;
                const double right = (static_cast<double>(region.m_x) + region.m_width) * lodToImageX;
                const double bottom = (static_cast<double>(region.m_y) + region.m_height) * lodToImageY;

                // 확장 텍스처 안에서 원래 타일이 차지하는 범위를 구한다.
                // 타일 경계의 선형 보간이 이어지도록 텍스처에 이웃 픽셀을 포함했다.
                // 추가 픽셀은 보간에만 사용하고, 원래 타일 영역이 사각형에 대응하도록 UV를 보정한다.
                const float textureWidth = static_cast<float>(uploadRegion.m_width);
                const float textureHeight = static_cast<float>(uploadRegion.m_height);

                const float uvScaleX = static_cast<float>(region.m_width) / textureWidth;
                const float uvScaleY = static_cast<float>(region.m_height) / textureHeight;
                const float uvOffsetX = static_cast<float>(region.m_x - uploadRegion.m_x) / textureWidth;
                const float uvOffsetY = static_cast<float>(region.m_y - uploadRegion.m_y) / textureHeight;

                const ImageRegion imageRegion
                {
                    { left, top }, { right, bottom },
                    uvScaleX, uvScaleY, uvOffsetX, uvOffsetY
                };

                DrawImageRegion(frame, imageView, imageRegion);
            }
        }

        return S_OK;
    }
}
