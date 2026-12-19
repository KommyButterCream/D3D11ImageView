#pragma once

// --- 프로젝트 헤더 --- //
#include "ImageData.h"

// --- Windows · Direct3D --- //
#include <Windows.h>    // for HANDLE
#include <d3d11.h>      // for HRESULT, DXGI_FORMAT, DXGI_FORMAT_UNKNOWN, ID3D11Device, ID3D11ShaderResourceView
#include <wrl/client.h> // for Microsoft::WRL::ComPtr

// --- 표준 라이브러리 --- //
#include <array>              // for std::array
#include <atomic>             // for std::atomic
#include <condition_variable> // for std::condition_variable_any
#include <cstdint>            // for std::uint8_t, std::uint32_t, std::uint64_t
#include <memory>             // for std::unique_ptr
#include <mutex>              // for std::mutex
#include <optional>           // for std::optional
#include <span>               // for std::span
#include <stop_token>         // for std::stop_token, std::stop_source, std::nostopstate
#include <thread>             // for std::jthread
#include <vector>             // for std::vector

namespace D3D11ImageView
{
    struct PixelSample
    {
        UINT m_x = 0;
        UINT m_y = 0;
        bool m_gray = false;
        BYTE m_r = 0;
        BYTE m_g = 0;
        BYTE m_b = 0;
        BYTE m_a = 0;
    };

    class TileCache
    {
    public:
        // 경계 필터링용 여유 픽셀을 제외한 원본 이미지 영역의 크기
        static constexpr std::uint32_t TileSize = 512;

        // 지정한 LOD 단계의 이미지 크기
        using LodSize = ImageSize;

        SharedImage OriginalImage() const noexcept
        {
            return m_originalImage;
        }

        // 타일의 위치를 행·열로 표현
        struct TileIndex
        {
            std::uint32_t m_column = 0;
            std::uint32_t m_row = 0;
            std::uint32_t m_level = 0;

            bool operator==(const TileIndex&) const noexcept = default;
        };

        // 타일이 차지하는 원본 이미지의 픽셀 영역
        struct TileRegion
        {
            // 전체 원본 이미지에서 이 타일이 시작하는 Left-Top 픽셀 좌표
            std::uint32_t m_x = 0;
            std::uint32_t m_y = 0;

            // 이미지 가장자리에 있는 타일은 TileSize 보다 작을 수 있다.
            std::uint32_t m_width = 0;
            std::uint32_t m_height = 0;
        };

        // 주변 여유 픽셀을 포함한 업로드 영역과 원본 픽셀 정보다.
        struct TilePixels
        {
            TileRegion m_region{};

            // 원본 버퍼 안에서 이 타일의 첫 픽셀 주소를 가리킨다.
            const std::uint8_t* m_data = nullptr;

            // 다음 행까지의 간격은 타일 너비가 아니라 원본 stride
            std::uint32_t m_stride = 0;

            DXGI_FORMAT m_format = DXGI_FORMAT_UNKNOWN;
        };

        // 화면에 보이는 이미지 영역과 겹치는 타일 범위
        struct TileRange
        {
            std::uint32_t m_firstColumn = 0;
            std::uint32_t m_firstRow = 0;

            // 끝 번호는 포함하지 않는다.
            std::uint32_t m_endColumn = 0;
            std::uint32_t m_endRow = 0;
        };

    public:
        // --- 생성 · 소멸 --- //
        TileCache() = default;
        ~TileCache() noexcept;

        // --- 원본 이미지 --- //
        HRESULT SetImage(ImageData image) noexcept;

        void ClearImage() noexcept;
        bool TryReadPixel(UINT x, UINT y, PixelSample& pixel) const noexcept;

        // --- LOD 크기 · 준비 상태 --- //
        // 원본인 LOD 0부터 1×1까지의 단계 수다. 크기가 없으면 0을 반환한다.
        [[nodiscard]] std::uint32_t GetLodCount() const noexcept;

        // LOD 0은 원본이다. 잘못된 단계이면 크기를 비우고 false를 반환한다.
        [[nodiscard]] bool TryGetLodSize(std::uint32_t level, LodSize& size) const noexcept;

        // 목표 단계부터 원본 방향으로 찾는다. CPU 픽셀이 준비된 단계만 선택한다.
        [[nodiscard]] bool TryGetReadyLod(std::uint32_t targetLevel, std::uint32_t& readyLevel) const noexcept;

        // --- 비동기 LOD 요청 · 완료 --- //
        // 비동기 생성 요청을 접수한다. 완료 여부를 반환하는 함수는 아니다.
        [[nodiscard]] HRESULT RequestLod(std::uint32_t targetLevel) noexcept;

        // 렌더 스레드에서 완료 결과를 수령한다. 새 축소본을 반영하면 changed가 true다.
        [[nodiscard]] HRESULT CollectLodResults(bool& changed) noexcept;

        // 작업 스레드 시작 전에 설정한다. 이벤트 소유권은 호출자에게 있다.
        [[nodiscard]] HRESULT SetLodWakeEvent(HANDLE wakeEvent) noexcept;

        // --- 타일 영역 · 픽셀 조회 --- //
        [[nodiscard]] bool TryGetTileRegion(TileIndex index, TileRegion& region) const noexcept;

        // 경계 보간에 필요한 주변 1픽셀을 포함한 원본 영역을 구한다.
        [[nodiscard]] bool TryGetTileUploadRegion(TileIndex index, TileRegion& region) const noexcept;

        [[nodiscard]] bool TryGetTilePixels(TileIndex index, TilePixels& pixels) const noexcept;

        // 입력 영역은 선택한 LOD의 픽셀 좌표다. 끝 타일 번호는 포함하지 않는다.
        [[nodiscard]] bool TryGetVisibleTileRange(
            double left,
            double top,
            double right,
            double bottom,
            TileRange& range,
            std::uint32_t level = 0) const noexcept;

        // --- GPU 타일 보호 · 정리 --- //
        // 타일의 최근 사용 시점을 구분할 프레임 번호를 갱신한다.
        void BeginFrame() noexcept;

        // 이번 프레임에 사용한 타일은 보호하고 오래된 타일부터 정리한다.
        void TrimGpuCache() noexcept;

        // 이미 캐싱된 타일만 보호한다. margin은 가시 범위 주변에 남길 타일 수다.
        void ProtectGpuTileRange(std::uint32_t level, const TileRange& range, std::uint32_t margin) noexcept;

        // --- CPU 메모리 예산 · 정리 --- //
        // 원본은 별도로 유지한다. 캐시가 소유한 CPU 축소본의 용량을 집계한다.
        [[nodiscard]] std::uint64_t GetCpuLodBytes() const noexcept;

        [[nodiscard]] std::uint64_t GetOriginalImageBytes() const noexcept;
        // 값이 없으면 이미지 크기로 계산한다. 고정값 0도 유효하다.
        void SetCpuLodBudgetBytes(std::optional<std::uint64_t> bytes) noexcept;
        [[nodiscard]] std::uint64_t GetCpuLodBudgetBytes() const noexcept
        {
            return m_cpuLodBudgetBytes;
        }

        void TrimCpuLods(
            std::uint32_t displayedLevel,
            std::uint32_t preparingLevel,
            std::uint32_t fallbackLevel = 0) noexcept;

        // --- GPU 타일 조회 · 생성 --- //
        // GPU 자원을 생성하지 않는다. 반환된 SRV의 소유권은 캐시에 있다.
        [[nodiscard]] bool TryGetCachedTile(TileIndex index, ID3D11ShaderResourceView*& imageView) noexcept;

        // device는 이 TileCache를 소유한 ImageLayer의 장치를 사용한다.
        // 반환된 SRV는 빌린 포인터다. 캐시 정리나 이미지 변경 후 보관해 사용하지 않는다.
        [[nodiscard]] HRESULT GetOrCreateTile(
            ID3D11Device& device,
            TileIndex index,
            ID3D11ShaderResourceView*& imageView);

        // --- 이미지 정보 조회 --- //
        [[nodiscard]] bool HasImage() const noexcept
        {
            return m_originalImage && !m_originalImage->m_pixels.empty();
        }

        [[nodiscard]] ImageSize GetImageSize() const noexcept
        {
            return m_originalImage ? m_originalImage->m_size : ImageSize{};
        }

        [[nodiscard]] DXGI_FORMAT GetImageFormat() const noexcept
        {
            return m_originalImage ? m_originalImage->m_format : DXGI_FORMAT_UNKNOWN;
        }

        [[nodiscard]] std::uint32_t GetImageWidth() const noexcept
        {
            return GetImageSize().m_width;
        }

        [[nodiscard]] std::uint32_t GetImageHeight() const noexcept
        {
            return GetImageSize().m_height;
        }

        // --- GPU 메모리 예산 --- //
        [[nodiscard]] std::uint64_t GetGpuTileBytes() const noexcept
        {
            return m_gpuTileBytes;
        }

        void SetGpuTileBudgetBytes(std::uint64_t budgetBytes) noexcept
        {
            m_gpuTileBudgetBytes = budgetBytes;
        }

        [[nodiscard]] std::uint64_t GetGpuTileBudgetBytes() const noexcept
        {
            return m_gpuTileBudgetBytes;
        }

        // --- LOD별 타일 개수 --- //
        // 이미지를 표현하기 위해 필요한 Tile-X 수량
        [[nodiscard]] std::uint32_t GetColumnCount(std::uint32_t level = 0) const noexcept
        {
            LodSize size{};

            if (!TryGetLodSize(level, size))
            {
                return 0;
            }

            // 나머지 픽셀이 있으면 마지막 열이 하나 더 필요하다.
            // 오버플로우 문제를 피하기 위해 [(크기 + TileSize - 1) / TileSize] 를 사용하지 않음.
            return size.m_width / TileSize + (size.m_width % TileSize != 0 ? 1u : 0u);
        }

        // 이미지를 표현하기 위해 필요한 Tile-Y 수량
        [[nodiscard]] std::uint32_t GetRowCount(std::uint32_t level = 0) const noexcept
        {
            LodSize size{};

            if (!TryGetLodSize(level, size))
            {
                return 0;
            }

            // 나머지 픽셀이 있으면 마지막 행이 하나 더 필요하다.
            // 오버플로우 문제를 피하기 위해 [(크기 + TileSize - 1) / TileSize] 를 사용하지 않음.
            return size.m_height / TileSize + (size.m_height % TileSize != 0 ? 1u : 0u);
        }

    private:
        // 내부 축소 함수의 경계값 검증에만 사용한다.
        friend struct TileCacheTestAccess;

        // 생성된 LOD 한 단계의 CPU 픽셀을 소유
        using LodImage = ImageData;
        using SharedLodImage = SharedImage;

        // 요청 시점의 이미지와 목표 단계를 작업 스레드에 전달
        struct LodBuildRequest
        {
            std::uint64_t m_imageGeneration = 0;

            std::uint32_t m_sourceLevel = 0;
            std::uint32_t m_targetLevel = 0;

            SharedLodImage m_source;

            // 작업 스레드가 요청을 가져갈 때 연결하는 작업별 취소 토큰이다.
            std::stop_token m_cancelToken;
        };

        // LOD 한 단계의 생성 결과를 렌더 스레드에 전달
        struct LodBuildResult
        {
            std::uint64_t m_imageGeneration = 0;
            std::uint32_t m_level = 0;

            HRESULT m_result = E_PENDING;
            SharedLodImage m_image;
        };

        // 계산 스레드 하나에 배정할 입력, 출력과 행 구간
        struct LodRowTask
        {
            const LodImage* m_source = nullptr;
            LodImage* m_destination = nullptr;

            std::uint32_t m_firstRow = 0;
            std::uint32_t m_endRow = 0;

            std::stop_token m_cancelToken;
        };

        // 계산 스레드 한 개의 대기 상태와 수명을 보관
        struct LodRowWorker
        {
            std::mutex m_mutex;
            std::condition_variable_any m_condition;
            std::condition_variable_any m_doneCondition;

            LodRowTask m_task{};
            bool m_hasWork = false;
            bool m_finished = true;
            HRESULT m_result = S_OK;

            // 종료된 계산 스레드에 새 작업을 배정하지 않도록 한다.
            bool m_exited = false;

            std::jthread m_thread;
        };

        struct TileEntry
        {
            Microsoft::WRL::ComPtr<ID3D11ShaderResourceView> m_imageView;

            // 경계 보간용 픽셀을 포함한 텍스처 데이터 크기다.
            std::uint64_t m_byteSize = 0;

            // 마지막으로 사용한 프레임 번호다. 아직 기록하지 않았으면 0이다.
            std::uint64_t m_lastUsedFrame = 0;
        };

        // 슬롯 위치가 타일 번호를 나타낸다.
        using TileSlots = std::vector<TileEntry>;

        [[nodiscard]] std::uint64_t CalculateCpuLodBudget() const noexcept;
        void ReleaseCpuImage(std::uint32_t level, SharedLodImage image) noexcept;

        // 이미지 변경에 앞서 이전 결과를 무효화하고 LOD 작업을 취소한다.
        void BeginImageChange() noexcept;

        // 렌더 스레드에서 호출하며, 새 생성 작업이 필요할 때만 요청을 구성한다.
        [[nodiscard]] bool TryCreateLodBuildRequest(std::uint32_t targetLevel, LodBuildRequest& request) const noexcept;

        // --- LOD 관리 스레드 --- //
        [[nodiscard]] HRESULT StartLodWorker() noexcept;
        void StopLodWorker() noexcept;

        // 렌더 스레드에서 현재 작업을 취소하고 대기 요청과 결과를 비운다.
        void CancelLodWork() noexcept;

        // 새 목표 LOD에 필요 없는 작업만 취소하고 완성된 결과는 유지한다.
        void CancelUnneededLodWork(std::uint32_t targetLevel) noexcept;

        void LodWorkerMain(std::stop_token stopToken) noexcept;

        // 작업 스레드에서 호출한다. 종료 요청이면 false를 반환한다.
        [[nodiscard]] bool WaitForLodRequest(std::stop_token stopToken, LodBuildRequest& request);

        void NotifyLodCompletion() noexcept;

        // 요청의 입력 이미지에서 바로 다음 LOD 한 단계만 생성한다.
        [[nodiscard]] LodBuildResult BuildLodStep(const LodBuildRequest& request, std::stop_token stopToken) noexcept;

        // --- LOD 축소 계산 --- //
        // 입력을 검사하고 다음 LOD의 출력 버퍼를 확보한다.
        // 픽셀 계산은 수행하지 않으며 성공했을 때만 output을 교체한다.
        [[nodiscard]] static HRESULT PrepareNextLod(
            const LodSize& sourceSize,
            std::uint32_t sourceStride,
            std::span<const std::uint8_t> sourcePixels,
            DXGI_FORMAT format,
            LodImage& output,
            std::stop_token stopToken) noexcept;

        // 검사가 끝난 입력과 미리 확보한 출력 버퍼로 지정된 행만 계산한다.
        // endRow는 포함하지 않으며, 호출 중 버퍼의 크기와 수명은 유지해야 한다.
        [[nodiscard]] static HRESULT BuildLodRows(
            const LodSize& sourceSize,
            std::uint32_t sourceStride,
            std::span<const std::uint8_t> sourcePixels,
            LodImage& destination,
            std::uint32_t firstRow,
            std::uint32_t endRow,
            std::stop_token stopToken) noexcept;

        // 단계별 입력 픽셀 수와 형식으로 계산 참여 수를 고른다.
        [[nodiscard]] static std::uint32_t SelectLodWorkerCount(
            LodSize sourceSize,
            DXGI_FORMAT format,
            unsigned int hardwareThreads) noexcept;

        // --- LOD 계산 전담 스레드 --- //
        [[nodiscard]] HRESULT StartLodRowWorkers(std::uint32_t count) noexcept;
        void StopLodRowWorkers() noexcept;
        [[nodiscard]] HRESULT WaitForLodRows(std::uint32_t count) noexcept;
        [[nodiscard]] HRESULT RunLodRows(
            const LodImage& source,
            LodImage& destination,
            std::uint32_t workerCount,
            std::stop_token stopToken) noexcept;
        void LodRowWorkerMain(LodRowWorker& worker, std::stop_token stopToken) noexcept;

    private:
        // --- 원본 · CPU 캐시 --- //
        // 렌더 스레드에서만 변경한다. 작업 요청에는 현재 값을 복사해서 전달한다.
        std::uint64_t m_imageGeneration = 0;

        // 작업 요청이 참조하는 동안에는 이미지 교체 후에도 원본이 유지된다.
        SharedLodImage m_originalImage;

        struct CpuLodEntry
        {
            SharedLodImage m_image;
            std::uint64_t m_lastUsedFrame = 0;
        };

        // 원본은 별도로 소유하며 인덱스 0은 LOD 1이다.
        std::vector<CpuLodEntry> m_lodImages;
        static constexpr std::uint64_t MinAutoBudget = 256ull * 1024 * 1024;
        static constexpr std::uint64_t MaxAutoBudget = 1152ull * 1024 * 1024;
        std::optional<std::uint64_t> m_fixedCpuLodBudget;
        std::uint64_t m_cpuLodBudgetBytes = MinAutoBudget;

        // --- GPU 타일 캐시 --- //
        // 해당 LOD를 처음 사용할 때 슬롯만 확보한다. GPU 자원은 필요한 타일만 만든다.
        std::vector<TileSlots> m_tilesByLod;

        // 캐시된 텍스처의 픽셀 데이터 크기 합계다. 실제 VRAM 할당량과는 다를 수 있다.
        std::uint64_t m_gpuTileBytes = 0;

        // 화면 복사본이 아니라 렌더링 호출의 순번이다.
        std::uint64_t m_currentFrame = 0;

        // GPU 타일 픽셀 데이터 기준 보관 예산이다. 기본값은 256 MiB다.
        std::uint64_t m_gpuTileBudgetBytes = 256ull * 1024ull * 1024ull;

        // 첫 GPU 타일 생성에 성공한 장치를 보관해 장치 혼용을 막는다.
        Microsoft::WRL::ComPtr<ID3D11Device> m_tileDevice;

        // --- CPU LOD 작업 스레드 관련 --- //
        // 두 스레드 사이의 요청, 결과 전달 보호
        std::mutex m_workerMutex;
        std::condition_variable_any m_workerCondition;

        // 32비트 이미지 크기에서 원본 포함 최대 33단계다. 단계당 해제 대기는 하나로 제한한다.
        std::array<SharedLodImage, 33> m_pendingReleases{};
        bool m_hasPendingReleases = false;

        // 아직 작업 스레드가 가져가지 않은 최신 요청
        std::optional<LodBuildRequest> m_pendingLodRequest;

        // m_workerMutex로 보호한다. 세대 번호 0은 실행 중인 작업이 없다는 뜻이다.
        std::uint64_t m_activeLodGeneration = 0;
        std::uint32_t m_activeLodTargetLevel = 0;

        // m_workerMutex로 보호한다. 실행할 작업을 가져올 때 새 취소 상태를 만든다.
        std::stop_source m_activeLodStopSource{std::nostopstate};

        // 작업 스레드가 완성하고 렌더 스레드가 수령할 결과
        std::vector<LodBuildResult> m_completedLods;

        // 빌린 핸들이다. 작업 스레드가 종료될 때까지 호출자가 유지해야 한다.
        HANDLE m_lodWakeEvent = nullptr;

        // 완료 목록에 결과를 전달하지 못한 작업 스레드 자체의 오류다.
        std::atomic<HRESULT> m_workerError{S_OK};

        // unique_ptr로 보관하여 vector가 재할당되어도 작업자 주소를 유지한다.
        std::vector<std::unique_ptr<LodRowWorker>> m_lodRowWorkers;

        // 역순 소멸 시 공유 상태보다 먼저 종료되도록 마지막에 선언
        std::jthread m_lodWorker;
    };
}
