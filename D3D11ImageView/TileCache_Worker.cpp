#include "TileCache.h"

#include <Windows.h> // for SetEvent, GetLastError, HRESULT_FROM_WIN32

#include <cstdint> // for std::uint32_t
#include <mutex>      // for std::lock_guard, std::unique_lock, std::mutex
#include <new>        // for std::bad_alloc
#include <stop_token> // for std::stop_token, std::stop_source, std::stop_callback, std::nostopstate
#include <thread>     // for std::jthread, std::thread
#include <utility> // for std::move
#include <memory> // for std::make_shared
#include <vector> // for std::vector

namespace D3D11ImageView
{
    TileCache::~TileCache() noexcept
    {
        StopLodWorker();
    }

    HRESULT TileCache::RequestLod(std::uint32_t targetLevel) noexcept
    {
        if (!HasImage() || targetLevel >= GetLodCount())
        {
            return E_INVALIDARG;
        }

        CancelUnneededLodWork(targetLevel);

        LodBuildRequest request{};

        if (!TryCreateLodBuildRequest(targetLevel, request))
        {
            return S_FALSE;
        }

        const HRESULT result = StartLodWorker();

        if (FAILED(result))
        {
            return result;
        }

        try
        {
            std::lock_guard<std::mutex> lock(m_workerMutex);

            for (const auto& completed : m_completedLods)
            {
                if (completed.m_imageGeneration != request.m_imageGeneration)
                {
                    continue;
                }

                if (completed.m_level == request.m_targetLevel)
                {
                    if (FAILED(completed.m_result))
                    {
                        return completed.m_result;
                    }

                    return S_FALSE;
                }

                if (SUCCEEDED(completed.m_result) &&
                    completed.m_image &&
                    completed.m_level > request.m_sourceLevel &&
                    completed.m_level < request.m_targetLevel)
                {
                    // 아직 CPU 캐시에 수령하지 않은 결과도 생성 입력으로 사용할 수 있다.
                    request.m_sourceLevel = completed.m_level;
                    request.m_source = completed.m_image;
                }
            }

            // 접수했지만 시작 전이면 같은 요청이면 접수 생략
            if (m_pendingLodRequest &&
                m_pendingLodRequest->m_imageGeneration == request.m_imageGeneration &&
                m_pendingLodRequest->m_targetLevel == request.m_targetLevel)
            {
                return S_FALSE;
            }

            // 현재 생성 중인 것과 같은 요청이면 접수 생략
            if (m_activeLodGeneration == request.m_imageGeneration &&
                m_activeLodTargetLevel == request.m_targetLevel &&
                !m_activeLodStopSource.stop_requested())
            {
                return S_FALSE;
            }

            // 최신 요청 하나만 가지고 있는다.
            m_pendingLodRequest = std::move(request);
        }
        catch (...)
        {
            return E_FAIL;
        }

        m_workerCondition.notify_one();

        return S_OK;
    }

    HRESULT TileCache::CollectLodResults(bool& changed) noexcept
    {
        changed = false;

        try
        {
            std::vector<LodBuildResult> completed;

            {
                std::lock_guard<std::mutex> lock(m_workerMutex);

                completed.swap(m_completedLods);
            }

            for (auto& result : completed)
            {
                if (result.m_imageGeneration != m_imageGeneration)
                {
                    continue;
                }

                if (FAILED(result.m_result))
                {
                    return result.m_result;
                }

                if (!HasImage() ||
                    result.m_level == 0 ||
                    result.m_level >= GetLodCount() ||
                    !result.m_image)
                {
                    return E_UNEXPECTED;
                }

                if (result.m_level > m_lodImages.size())
                {
                    if (result.m_level - 1 != m_lodImages.size())
                    {
                        // 새 항목은 바로 다음 단계일 때만 추가되어야 한다.
                        return E_UNEXPECTED;
                    }

                    // 이미지가 없는 경우 LOD 이미지 새롭게 추가
                    m_lodImages.push_back({ std::move(result.m_image) });
                    changed = true;
                }
                else
                {
                    auto& image = m_lodImages[result.m_level - 1].m_image;

                    // 이미 준비된 축소본은 중복 결과로 교체하지 않는다.
                    if (!image)
                    {
                        image = std::move(result.m_image);
                        changed = true;
                    }
                }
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

        return m_workerError.load();
    }

    HRESULT TileCache::SetLodWakeEvent(HANDLE wakeEvent) noexcept
    {
        if (m_lodWorker.joinable())
        {
            return E_UNEXPECTED;
        }

        m_lodWakeEvent = wakeEvent;

        return S_OK;
    }

    void TileCache::ReleaseCpuImage(std::uint32_t level, SharedLodImage image) noexcept
    {
        // 작은 버퍼와 다른 소유자가 있는 이미지는 이 참조만 바로 놓는다.
        constexpr auto AsyncReleaseThreshold = 32ull * 1024 * 1024;

        if (!image || image->m_pixels.capacity() < AsyncReleaseThreshold ||
            image.use_count() != 1 || level >= m_pendingReleases.size())
        {
            return;
        }

        if (FAILED(StartLodWorker()) || FAILED(m_workerError.load()))
        {
            return;
        }

        {
            std::lock_guard<std::mutex> lock(m_workerMutex);

            // 같은 단계의 대기 슬롯이 차 있으면 잠금 해제 후 호출 스레드에서 정리한다.
            if (m_pendingReleases[level])
            {
                return;
            }

            m_pendingReleases[level] = std::move(image);
            m_hasPendingReleases = true;
        }

        m_workerCondition.notify_one();
    }

    HRESULT TileCache::StartLodWorker() noexcept
    {
        if (m_lodWorker.joinable())
        {
            return m_workerError.load();
        }

        m_workerError.store(S_OK);

        try
        {
            m_lodWorker = std::jthread(
                [this](std::stop_token stopToken)
                {
                    LodWorkerMain(stopToken);
                });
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

    void TileCache::StopLodWorker() noexcept
    {
        if (m_lodWorker.joinable())
        {
            m_lodWorker.request_stop();

            m_lodWorker.join();
        }

        StopLodRowWorkers();

        // 종료 시 작업 스레드가 가져가지 못한 버퍼까지 회수한다.
        m_pendingReleases = {};
        m_hasPendingReleases = false;

        std::lock_guard<std::mutex> lock(m_workerMutex);

        m_pendingLodRequest.reset();
        m_activeLodGeneration = 0;
        m_activeLodTargetLevel = 0;
        m_activeLodStopSource = std::stop_source{std::nostopstate};
        m_completedLods.clear();
    }

    void TileCache::CancelLodWork() noexcept
    {
        std::vector<LodBuildResult> canceled;
        std::stop_source activeStopSource{ std::nostopstate };

        {
            std::lock_guard<std::mutex> lock(m_workerMutex);

            activeStopSource = m_activeLodStopSource;
            m_pendingLodRequest.reset();
            canceled.swap(m_completedLods);
        }

        // 취소 요청으로 콜백이 실행될 수 있으므로 잠금 밖에서 호출한다.
        activeStopSource.request_stop();

        for (auto& result : canceled)
        {
            ReleaseCpuImage(result.m_level, std::move(result.m_image));
        }
    }

    void TileCache::CancelUnneededLodWork(std::uint32_t targetLevel) noexcept
    {
        // Next LOD Target Image 가 이미 준비되어 있는지 확인
        std::uint32_t readyLevel = 0;
        const bool targetReady = TryGetReadyLod(targetLevel, readyLevel) && readyLevel == targetLevel;

        std::stop_source activeStopSource{ std::nostopstate };

        {
            std::lock_guard<std::mutex> lock(m_workerMutex);

            // 아직 시작하지 않은 요청 정리
            // 대기 요청이 있으면서 이미 축소본이 있거나 세대 번호가 다르거나 targetLevel 이 다르면 제거
            if (m_pendingLodRequest &&
                (targetReady ||
                    m_pendingLodRequest->m_imageGeneration != m_imageGeneration ||
                    m_pendingLodRequest->m_targetLevel != targetLevel))
            {
                m_pendingLodRequest.reset();
            }


            // 현재 실행 중인 작업의 취소 여부 판단
            // 새 TargetLevel 이 준비되었거나 실행 중인 Lod 가 이전 이미지 이거나
            // 실행 중인 LOD 가 TargetLevel 보다 크면 취소한다.
            // 그런데 targetLevel 을 만들기 위해 activeLodTargetLevel 이 필요하다면
            // stop 하지 않는다. 그러므로 m_activeLodTargetLevel > targetLevel 조건 중요.
            if (m_activeLodGeneration != 0 &&   // 현재 실행 중인 작업이 있다.
                (targetReady ||
                    m_activeLodGeneration != m_imageGeneration ||
                    m_activeLodTargetLevel > targetLevel))
            {
                activeStopSource = m_activeLodStopSource;
            }
        }

        activeStopSource.request_stop();
    }

    void TileCache::LodWorkerMain(std::stop_token stopToken) noexcept
    {
        // stopToken : LOD 작업 스레드 자체에 종료 요청이 들어오는지 확인하는 토큰, 스레드 종료 시.
        // m_activeLodStopSource : 현재 처리 중인 LOD 생성 요청 하나를 취소하기 위한 객체
        //                         이미지 A 의 LOD 4 까지 생성하는 현재의 작업을 취소. 스레드는 살아 있음.

        try
        {
            LodBuildRequest request{};

            while (WaitForLodRequest(stopToken, request))
            {
                std::stop_source activeStopSource{ std::nostopstate };

                {
                    std::lock_guard<std::mutex> lock(m_workerMutex);

                    activeStopSource = m_activeLodStopSource;
                }

                // 스레드 종료 시 LOD 계산도 멈춰야 하므로 둘을 연결
                std::stop_callback stopCallback(
                    stopToken,
                    [activeStopSource]() mutable noexcept
                    {
                        activeStopSource.request_stop();
                    });

                while (request.m_sourceLevel < request.m_targetLevel)
                {
                    if (stopToken.stop_requested())
                    {
                        return;
                    }

                    LodBuildResult result = BuildLodStep(request, request.m_cancelToken);

                    if (stopToken.stop_requested())
                    {
                        return;
                    }

                    if (request.m_cancelToken.stop_requested())
                    {
                        // 취소된 작업의 결과는 전달하지 않고 다음 요청을 기다린다.
                        break;
                    }

                    const HRESULT buildResult = result.m_result;

                    if (SUCCEEDED(buildResult))
                    {
                        // 다음 LOD 생성에 필요한 level 과 image 로 업데이트
                        request.m_sourceLevel = result.m_level;
                        request.m_source = result.m_image;
                    }

                    {
                        std::lock_guard<std::mutex> lock(m_workerMutex);

                        m_completedLods.push_back(std::move(result));

                        // 현재 작업이 만든 축소본을 대기 중인 다음 작업의 시작 이미지로 넘긴다.
                        // 다음 작업이 원본부터 같은 축소계산을 반복하지 않도록 하기 위함.
                        if (SUCCEEDED(buildResult) &&
                            m_pendingLodRequest &&
                            m_pendingLodRequest->m_imageGeneration == request.m_imageGeneration &&
                            request.m_sourceLevel > m_pendingLodRequest->m_sourceLevel &&
                            request.m_sourceLevel <= m_pendingLodRequest->m_targetLevel)
                        {
                            // 방금 완성한 축소본에서 후속 작업을 이어서 시작한다.
                            m_pendingLodRequest->m_sourceLevel = request.m_sourceLevel;
                            m_pendingLodRequest->m_source = request.m_source;

                            if (m_pendingLodRequest->m_sourceLevel ==
                                m_pendingLodRequest->m_targetLevel)
                            {
                                // 대기 요청의 목표까지 이미 완성했으므로 실행할 필요가 없다.
                                m_pendingLodRequest.reset();
                            }
                        }
                    }

                    NotifyLodCompletion();

                    if (FAILED(buildResult))
                    {
                        break;
                    }
                }

                // 목표 단계까지 처리했거나 생성 실패로 이번 요청을 끝냈다.
                {
                    std::lock_guard<std::mutex> lock(m_workerMutex);

                    m_activeLodGeneration = 0;
                    m_activeLodTargetLevel = 0;
                }
            }
        }
        catch (const std::bad_alloc&)
        {
            m_workerError.store(E_OUTOFMEMORY);
            NotifyLodCompletion();
        }
        catch (...)
        {
            m_workerError.store(E_FAIL);
            NotifyLodCompletion();
        }
    }

    bool TileCache::WaitForLodRequest(std::stop_token stopToken, LodBuildRequest& request)
    {
        request = {};

        std::unique_lock<std::mutex> lock(m_workerMutex);

        for (;;)
        {
            m_workerCondition.wait(lock, stopToken, [this]
            {
                return m_hasPendingReleases || m_pendingLodRequest.has_value();
            });

            if (stopToken.stop_requested())
            {
                return false;
            }

            if (!m_hasPendingReleases)
            {
                break;
            }

            // 다음 축소본을 할당하기 전에 이전 버퍼를 해제한다. 해제 중에도 요청 접수가 가능하다.
            decltype(m_pendingReleases) releases{};
            releases.swap(m_pendingReleases);
            m_hasPendingReleases = false;
            lock.unlock();
            releases = {};
            lock.lock();
        }

        m_activeLodStopSource = std::stop_source{};

        request = std::move(*m_pendingLodRequest);
        m_pendingLodRequest.reset();

        request.m_cancelToken = m_activeLodStopSource.get_token();

        m_activeLodGeneration = request.m_imageGeneration;
        m_activeLodTargetLevel = request.m_targetLevel;

        return true;
    }

    TileCache::LodBuildResult TileCache::BuildLodStep(const LodBuildRequest& request, std::stop_token stopToken) noexcept
    {
        LodBuildResult result{};
        result.m_imageGeneration = request.m_imageGeneration;
        result.m_result = E_INVALIDARG;

        if (request.m_imageGeneration == 0 ||
            !request.m_source ||
            request.m_sourceLevel >= request.m_targetLevel)
        {
            return result;
        }

        result.m_level = request.m_sourceLevel + 1;

        if (stopToken.stop_requested())
        {
            result.m_result = HRESULT_FROM_WIN32(ERROR_CANCELLED);

            return result;
        }

        try
        {
            const auto& source = *request.m_source;
            LodImage next{};

            result.m_result = PrepareNextLod(
                source.m_size,
                source.m_stride,
                source.m_pixels,
                source.m_format,
                next,
                stopToken);

            if (FAILED(result.m_result))
            {
                return result;
            }

            const auto workerCount = SelectLodWorkerCount(source.m_size, source.m_format, std::thread::hardware_concurrency());
            
            result.m_result = RunLodRows(source, next, workerCount, stopToken);

            if (FAILED(result.m_result))
            {
                return result;
            }

            // 계산 중 종료 요청이 들어온 경우 취소 처리
            if (stopToken.stop_requested())
            {
                result.m_result = HRESULT_FROM_WIN32(ERROR_CANCELLED);

                return result;
            }

            result.m_image = std::make_shared<const LodImage>(std::move(next));
            result.m_result = S_OK;
        }
        catch (const std::bad_alloc&)
        {
            result.m_result = E_OUTOFMEMORY;
        }
        catch (...)
        {
            result.m_result = E_FAIL;
        }

        return result;
    }

    void TileCache::NotifyLodCompletion() noexcept
    {
        if (!m_lodWakeEvent)
        {
            return;
        }

        if (!SetEvent(m_lodWakeEvent))
        {
            m_workerError.store(HRESULT_FROM_WIN32(GetLastError()));
        }
    }
}