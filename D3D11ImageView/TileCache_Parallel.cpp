#include "TileCache.h"

#include <algorithm>  // for std::min, std::max
#include <cstdint>    // for std::uint32_t, std::uint64_t
#include <memory>     // for std::make_unique
#include <mutex>      // for std::unique_lock, std::lock_guard, std::mutex
#include <new>        // for std::bad_alloc
#include <stop_token> // for std::stop_token
#include <thread>     // for std::jthread
#include <utility>    // for std::move

namespace D3D11ImageView
{
    std::uint32_t TileCache::SelectLodWorkerCount(
        LodSize sourceSize,
        DXGI_FORMAT format,
        unsigned int hardwareThreads) noexcept
    {
        const auto available = (std::max)(1u, hardwareThreads);
        const std::uint64_t pixels = static_cast<std::uint64_t>(sourceSize.m_width) * sourceSize.m_height;
        std::uint32_t count = 1;

        // 재사용 스레드 실측 기준이다. 작은 차이는 스레드를 덜 쓰는 쪽을 선택한다.
        if (format == DXGI_FORMAT_R8_UNORM)
        {
            if (pixels <= 128ull * 128)
            {
                count = 1;
            }
            else if (pixels <= 256ull * 256)
            {
                count = 2;
            }
            else if (pixels <= 512ull * 512)
            {
                count = 4;
            }
            else if (pixels <= 768ull * 768)
            {
                count = 8;
            }
            else
            {
                count = available;
            }
        }
        else if (format == DXGI_FORMAT_B8G8R8A8_UNORM)
        {
            if (pixels <= 64ull * 64)
            {
                count = 1;
            }
            else if (pixels <= 128ull * 128)
            {
                count = 2;
            }
            else if (pixels <= 384ull * 384)
            {
                count = 4;
            }
            else
            {
                count = available;
            }
        }

        // 세로로 짧은 이미지에는 빈 구간을 배정하지 않는다.
        const auto rows = (std::max)(1u, sourceSize.m_height / 2 + sourceSize.m_height % 2);

        return (std::min)((std::min)(count, available), rows);
    }

    HRESULT TileCache::StartLodRowWorkers(std::uint32_t count) noexcept
    {
        if (count == 0)
        {
            return E_INVALIDARG;
        }

        const HRESULT workerError = m_workerError.load();

        if (FAILED(workerError))
        {
            return workerError;
        }

        if (m_lodRowWorkers.size() >= count)
        {
            // 충분한 수량의 워커가 준비되어 있다.
            return S_OK;
        }

        try
        {
            m_lodRowWorkers.reserve(count);

            while (m_lodRowWorkers.size() < count)
            {
                auto worker = std::make_unique<LodRowWorker>();
                LodRowWorker* workerPointer = worker.get();

                m_lodRowWorkers.push_back(std::move(worker));

                workerPointer->m_thread = std::jthread(
                    [this, workerPointer](std::stop_token stopToken)
                    {
                        LodRowWorkerMain(*workerPointer, stopToken);
                    });
            }
        }
        catch (const std::bad_alloc&)
        {
            StopLodRowWorkers();

            return E_OUTOFMEMORY;
        }
        catch (...)
        {
            StopLodRowWorkers();

            return E_FAIL;
        }

        return S_OK;
    }

    void TileCache::StopLodRowWorkers() noexcept
    {
        // 모든 계산 스레드에 먼저 종료 요청
        for (auto& worker : m_lodRowWorkers)
        {
            worker->m_thread.request_stop();
        }

        // 스레드 종료 확인
        for (auto& worker : m_lodRowWorkers)
        {
            if (worker->m_thread.joinable())
            {
                worker->m_thread.join();
            }
        }

        m_lodRowWorkers.clear();
    }

    HRESULT TileCache::WaitForLodRows(std::uint32_t count) noexcept
    {
        if (count > m_lodRowWorkers.size())
        {
            return E_INVALIDARG;
        }

        HRESULT result = S_OK;

        try
        {
            for (std::uint32_t i = 0; i < count; ++i)
            {
                auto& worker = *m_lodRowWorkers[i];

                std::unique_lock<std::mutex> lock(worker.m_mutex);

                // 취소되어도 계산 스레드가 버퍼 사용을 끝낼 때까지 기다린다.
                worker.m_doneCondition.wait(
                    lock,
                    [&worker]
                    {
                        return worker.m_finished || worker.m_exited;
                    });

                HRESULT workerResult = worker.m_result;

                if (worker.m_exited && SUCCEEDED(workerResult))
                {
                    workerResult = E_FAIL;
                }

                // 오류를 기록하되 나머지 계산도 끝까지 기다린다.
                if (SUCCEEDED(result) && FAILED(workerResult))
                {
                    result = workerResult;
                }
            }
        }
        catch (...)
        {
            // 대기 자체가 실패해도 실행 중인 스레드를 남긴 채 반환하지 않는다.
            StopLodRowWorkers();

            return E_FAIL;
        }

        return result;
    }

    HRESULT TileCache::RunLodRows(
        const LodImage& source,
        LodImage& destination,
        std::uint32_t workerCount,
        std::stop_token stopToken) noexcept
    {
        const std::uint32_t rowCount = destination.m_size.m_height;

        if (workerCount == 0 || rowCount == 0)
        {
            return E_INVALIDARG;
        }

        if (stopToken.stop_requested())
        {
            return HRESULT_FROM_WIN32(ERROR_CANCELLED);
        }

        // 빈 행 구간을 받는 계산 스레드가 생기지 않도록 한다.
        workerCount = (std::min)(workerCount, rowCount);

        const HRESULT startResult = StartLodRowWorkers(workerCount);

        if (FAILED(startResult))
        {
            return startResult;
        }

        HRESULT result = S_OK;
        std::uint32_t dispatchedCount = 0;

        try
        {
            for (std::uint32_t i = 0; i < workerCount; ++i)
            {
                if (stopToken.stop_requested())
                {
                    result = HRESULT_FROM_WIN32(ERROR_CANCELLED);
                    break;
                }

                auto& worker = *m_lodRowWorkers[i];

                {
                    std::lock_guard<std::mutex> lock(worker.m_mutex);

                    if (worker.m_exited || worker.m_hasWork || !worker.m_finished)
                    {
                        result = E_UNEXPECTED;
                        break;
                    }

                    LodRowTask task{};
                    task.m_source = &source;
                    task.m_destination = &destination;

                    // 곱셈을 넓은 정수형으로 계산하여 오버플로우를 피한다.
                    task.m_firstRow =
                        static_cast<std::uint32_t>(static_cast<std::uint64_t>(rowCount) * i / workerCount);
                    task.m_endRow =
                        static_cast<std::uint32_t>(static_cast<std::uint64_t>(rowCount) * (i + 1) / workerCount);

                    task.m_cancelToken = stopToken;

                    worker.m_task = std::move(task);
                    worker.m_result = E_PENDING;
                    worker.m_finished = false;
                    worker.m_hasWork = true;

                    ++dispatchedCount;
                }

                worker.m_condition.notify_one();
            }
        }
        catch (...)
        {
            result = E_FAIL;
        }

        // 배정 중 실패하거나 취소되어도 이미 시작한 계산은 모두 기다린다.
        const HRESULT waitResult = WaitForLodRows(dispatchedCount);

        if (FAILED(result))
        {
            return result;
        }

        if (FAILED(waitResult))
        {
            return waitResult;
        }

        if (stopToken.stop_requested())
        {
            return HRESULT_FROM_WIN32(ERROR_CANCELLED);
        }

        return S_OK;
    }

    void TileCache::LodRowWorkerMain(LodRowWorker& worker, std::stop_token stopToken) noexcept
    {
        HRESULT exitResult = HRESULT_FROM_WIN32(ERROR_CANCELLED);

        try
        {
            while (true)
            {
                LodRowTask task{};

                {
                    std::unique_lock<std::mutex> lock(worker.m_mutex);

                    const bool hasWork = worker.m_condition.wait(
                        lock,
                        stopToken,
                        [&worker]
                        {
                            return worker.m_hasWork;
                        });

                    if (!hasWork || stopToken.stop_requested())
                    {
                        break;
                    }

                    task = std::move(worker.m_task);
                    worker.m_task = {};
                    worker.m_hasWork = false;
                }

                HRESULT result = E_INVALIDARG;

                if (task.m_source && task.m_destination)
                {
                    const auto& source = *task.m_source;

                    result = BuildLodRows(
                        source.m_size,
                        source.m_stride,
                        source.m_pixels,
                        *task.m_destination,
                        task.m_firstRow,
                        task.m_endRow,
                        task.m_cancelToken);

                    if (SUCCEEDED(result) && task.m_cancelToken.stop_requested())
                    {
                        result = HRESULT_FROM_WIN32(ERROR_CANCELLED);
                    }
                }

                // 작업 완료 이후 초기화
                task = {};

                {
                    std::lock_guard<std::mutex> lock(worker.m_mutex);

                    worker.m_result = result;
                    worker.m_finished = true;
                }

                worker.m_doneCondition.notify_one();
            }
        }
        catch (...)
        {
            exitResult = E_FAIL;
            m_workerError.store(exitResult);
        }

        // 정상 종료와 예외 종료 모두 관리자에게 상태를 전달한다.
        {
            std::lock_guard<std::mutex> lock(worker.m_mutex);

            worker.m_task = {};
            worker.m_hasWork = false;

            if (!worker.m_finished)
            {
                worker.m_result = exitResult;
                worker.m_finished = true;
            }

            worker.m_exited = true;
        }

        worker.m_doneCondition.notify_one();

        if (exitResult == E_FAIL)
        {
            NotifyLodCompletion();
        }
    }
}
