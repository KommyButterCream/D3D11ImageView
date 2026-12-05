#include "ImageView_Impl.h"

#include "FrameClock.h"

#include <exception> // for std::terminate
#include <new>       // for std::bad_alloc
#include <mutex>   // for std::lock_guard, std::mutex
#include <utility> // for std::move
#include <vector> // for std::vector

namespace D3D11ImageView
{
    namespace
    {
        HRESULT WaitForHandleWithMessages(HANDLE handle) noexcept
        {
            while (true)
            {
                const DWORD status = MsgWaitForMultipleObjectsEx(
                    1,
                    &handle,
                    INFINITE,
                    QS_SENDMESSAGE,
                    MWMO_INPUTAVAILABLE);

                if (status == WAIT_OBJECT_0)
                {
                    return S_OK;
                }

                if (status == WAIT_OBJECT_0 + 1)
                {
                    // 동기 메시지를 처리하되, 큐에 게시된 일반 메시지는 꺼내지 않는다.
                    MSG message{};
                    PeekMessageW(
                        &message,
                        nullptr,
                        0,
                        0,
                        PM_NOREMOVE | PM_QS_SENDMESSAGE);

                    continue;
                }

                if (status == WAIT_FAILED)
                {
                    return HRESULT_FROM_WIN32(GetLastError());
                }

                return E_FAIL;
            }
        }
    }

    HRESULT ImageView_Impl::PostRenderCommand(RenderCommand command) noexcept
    {
        const HRESULT readyResult = CheckReady();

        if (FAILED(readyResult))
        {
            return readyResult;
        }

        if (!m_renderWakeEvent || !m_renderThread.joinable())
        {
            return E_UNEXPECTED;
        }

        const HRESULT asyncResult = m_asyncResult.load();
        if (FAILED(asyncResult))
        {
            return asyncResult;
        }

        try
        {
			std::lock_guard<std::mutex> lock(m_commandMutex);

            // 종료 정리와 명령 접수의 순서를 같은 잠금으로 결정
            const HRESULT currentResult = m_asyncResult.load();
            if (FAILED(currentResult))
            {
                return currentResult;
            }

			m_renderCommands.push_back(std::move(command));
            
            // 알림에 실패하면 방금 넣은 명령도 함께 취소
            if (!SetEvent(m_renderWakeEvent))
            {
                const HRESULT result = HRESULT_FROM_WIN32(GetLastError());
                // 외부 레이어의 소멸자는 잠금이 풀린 뒤 호출되도록 돌려받는다.
                command = std::move(m_renderCommands.back());
                m_renderCommands.pop_back();

                return result;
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

    HRESULT ImageView_Impl::ProcessRenderCommands(std::stop_token stopToken, std::vector<RenderCommand>& commands) noexcept
    {
        HRESULT result = S_OK;

        try
        {
            {
                std::lock_guard<std::mutex> lock(m_commandMutex);
                // 비어 있지만 용량은 남은 소비 버퍼를 생산자에게 돌려준다.
                commands.swap(m_renderCommands);
            }

            // 작업 실행
            for (auto& command : commands)
            {
                if (stopToken.stop_requested())
                {
                    break;
                }

                switch (command.type)
                {
                case RenderCommand::Type::Resize:
                    m_engine.StopAnimation();

                    if (command.width > 0 && command.height > 0)
                    {
                        result = m_engine.Resize(command.width, command.height);
                    }
                    break;

                case RenderCommand::Type::FitImage:
                    m_engine.FitImage();
                    break;

                case RenderCommand::Type::ActualSize:
                    m_engine.ActualSize();
                    break;

                case RenderCommand::Type::ZoomAt:
                    m_engine.ZoomAt(command.viewPoint, command.factor);
                    break;

                case RenderCommand::Type::PanBy:
                    m_engine.PanBy(command.viewDelta);
                    break;

                case RenderCommand::Type::StartPanInertia:
                    m_engine.StartPanInertia(command.velocity);
                    break;

                case RenderCommand::Type::StopAnimation:
                    m_engine.StopAnimation();
                    break;

                case RenderCommand::Type::SetZoomAnimationEnabled:
                    m_engine.SetZoomAnimationEnabled(command.enabled);
                    break;

                case RenderCommand::Type::SetPanInertiaEnabled:
                    m_engine.SetPanInertiaEnabled(command.enabled);
                    break;

                case RenderCommand::Type::SetImageBGRA8:
                    result = m_engine.SetImageBGRA8(
                        command.width,
                        command.height,
                        command.stride,
                        command.pixels);
                    break;

                case RenderCommand::Type::SetImageGray8:
                    result = m_engine.SetImageGray8(
                        command.width,
                        command.height,
                        command.stride,
                        command.pixels);
                    break;

                case RenderCommand::Type::SetImageSharedTexture:
                    result = m_engine.SetImageSharedTexture(
                        command.sharedHandle.get(),
                        command.acquireKey,
                        command.releaseKey);
                    break;

                case RenderCommand::Type::SetImageTexture:
                    result = m_engine.SetImageTexture(command.texture.Get());
                    break;

                case RenderCommand::Type::ClearImage:
                    m_engine.ClearImage();
                    break;

                case RenderCommand::Type::SetImageVisible:
                    m_engine.SetImageVisible(command.enabled);
                    break;

                case RenderCommand::Type::ToggleImageVisible:
                    m_engine.SetImageVisible(!m_engine.IsImageVisible());
                    break;

                case RenderCommand::Type::AddLayer:
                    result = m_engine.AddLayer(std::move(command.layer));
                    break;

                default:
                    result = E_INVALIDARG;
                    break;
                }

                if (FAILED(result))
                {
                    break;
                }
            }
        }
        catch (const std::bad_alloc&)
        {
            result = E_OUTOFMEMORY;
        }
        catch (...)
        {
            result = E_FAIL;
        }

        // 페이로드는 잠금 밖에서 해제하고 명령 배열의 용량은 재사용한다.
        commands.clear();

        return result;
    }

    HRESULT ImageView_Impl::StartRenderThread(HWND window)
    {
        if (m_renderThread.joinable() || m_renderWakeEvent)
        {
            return E_UNEXPECTED;
        }

        // 초기화 완료는 이번 호출에서만 기다린다.
        const HANDLE initializationCompleted = CreateEventW(nullptr, TRUE, FALSE, nullptr);

        if (!initializationCompleted)
        {
            return HRESULT_FROM_WIN32(GetLastError());
        }

        // 작업 도착과 종료 요청에 함께 사용하는 자동 리셋 이벤트다.
        m_renderWakeEvent = CreateEventW(nullptr, FALSE, FALSE, nullptr);

        if (!m_renderWakeEvent)
        {
            const HRESULT result = HRESULT_FROM_WIN32(GetLastError());
            CloseHandle(initializationCompleted);

            return result;
        }

        HRESULT initializationResult = E_PENDING;
        HRESULT result = S_OK;
        m_asyncResult.store(S_OK);

        try
        {
            // 아직 worker가 없고 공개 명령 접수도 시작되지 않은 시점이다.
            m_renderCommands.reserve(InitialCommandCapacity);
            m_renderThread = std::jthread(
                [this, window, initializationCompleted, &initializationResult](std::stop_token stopToken)
                {
                    RenderThreadMain(
                        stopToken,
                        window,
                        initializationCompleted,
                        initializationResult);
                });
        }
        catch (const std::bad_alloc&)
        {
            result = E_OUTOFMEMORY;
        }
        catch (...)
        {
            result = E_FAIL;
        }

        if (FAILED(result))
        {
            StopRenderThread();
            CloseHandle(initializationCompleted);

            return result;
        }

        m_lifecycleBusy = true;

        result = WaitForHandleWithMessages(initializationCompleted);

        if (SUCCEEDED(result))
        {
            result = initializationResult;
        }

        if (FAILED(result))
        {
            // 지역 변수와 이벤트를 해제하기 전에 스레드를 종료한다.
            StopRenderThread();
        }

        CloseHandle(initializationCompleted);
        m_lifecycleBusy = false;

        return result;
    }

    void ImageView_Impl::StopRenderThread() noexcept
    {
        const bool wasLifecycleBusy = m_lifecycleBusy;
        m_lifecycleBusy = true;

        if (m_renderThread.joinable())
        {
            m_renderThread.request_stop();

            if (!SetEvent(m_renderWakeEvent))
            {
                std::terminate();
            }

            const HRESULT result = WaitForHandleWithMessages(m_renderThread.native_handle());

            // 종료 확인 없이 객체와 이벤트를 해제하면 수명이 깨진다.
            if (FAILED(result))
            {
                std::terminate();
            }

            m_renderThread.join();
        }

        if (m_renderWakeEvent)
        {
            CloseHandle(m_renderWakeEvent);
            m_renderWakeEvent = nullptr;
        }

        m_lifecycleBusy = wasLifecycleBusy;
    }

    void ImageView_Impl::RenderThreadMain(
        std::stop_token stopToken,
        HWND window,
        HANDLE initializationCompleted,
        HRESULT& initializationResult) noexcept
    {
        HRESULT result = E_FAIL;
        std::vector<RenderCommand> commands;

        try
        {
            // 소비 버퍼는 스레드 수명 동안 유지하며 매 묶음 처리 후 clear만 한다.
            commands.reserve(InitialCommandCapacity);
            m_engine.SetZoomAnimationEnabled(m_zoomAnimationEnabled);
            m_engine.SetPanInertiaEnabled(m_panInertiaEnabled);

            result = m_engine.Initialize(window);
        }
        catch (const std::bad_alloc&)
        {
            result = E_OUTOFMEMORY;
        }
        catch (...)
        {
            result = E_FAIL;
        }

        initializationResult = result;

        // 신호 이후에는 호출자의 지역 변수와 완료 이벤트에 접근하지 않는다.
        if (!SetEvent(initializationCompleted))
        {
            std::terminate();
        }

        if (FAILED(result))
        {
            m_engine.Shutdown();

            return;
        }

        const HANDLE waitHandles[] =
        {
            m_renderWakeEvent,
            m_engine.GetFrameLatencyWaitableObject()
        };

        FrameClock clock;
        clock.Reset();

        bool clockRunning = true;
        bool renderRequested = true;

        bool occluded = false;
        ULONGLONG nextOcclusionCheck = 0;
        constexpr DWORD OcclusionCheckInterval = 100;

        while (!stopToken.stop_requested())
        {
            DWORD waitMilliseconds = INFINITE;

            RECT bounds{};
            if (!GetClientRect(window, &bounds))
            {
                m_asyncResult.store(HRESULT_FROM_WIN32(GetLastError()));

                break;
            }

            const HWND rootWindow = GetAncestor(window, GA_ROOT);
            const bool drawable =
                IsWindowVisible(window) &&
                !IsIconic(rootWindow) &&
                bounds.right > 0 &&
                bounds.bottom > 0;

            if (!drawable)
            {
                clockRunning = false;
                occluded = false;

                // 다시 표시할 수 있게 되면 화면을 갱신한다.
                renderRequested = true;
            }

            if (drawable && occluded)
            {
                const ULONGLONG now = GetTickCount64();

                if (now >= nextOcclusionCheck)
                {
                    result = m_engine.TestPresent();

                    if (FAILED(result))
                    {
                        m_asyncResult.store(result);

                        break;
                    }
                    if (result == DXGI_STATUS_OCCLUDED)
                    {
                        nextOcclusionCheck = now + OcclusionCheckInterval;
                    }
                    else
                    {
                        occluded = false;
                        renderRequested = true;
                        clock.Reset();
                        clockRunning = true;
                    }
                }

                if (occluded)
                {
                    waitMilliseconds = static_cast<DWORD>(nextOcclusionCheck - now);
                }
            }

            // 가려진 동안에는 작업 알림 또는 재확인 시각까지 기다린다.
            const DWORD handleCount = drawable && renderRequested && !occluded ? 2u : 1u;
            const DWORD status = WaitForMultipleObjects(
                handleCount,
                waitHandles,
                FALSE,
                waitMilliseconds);

            if (stopToken.stop_requested())
            {
                // 스레드 종료가 요청된 경우 루프 탈출
                break;
            }

            if (status == WAIT_TIMEOUT)
            {
                continue;
            }

            if (status == WAIT_OBJECT_0)
            {
                if (!clockRunning && drawable && !occluded)
                {
                    clock.Reset();
                    clockRunning = true;
                }

                result = ProcessRenderCommands(stopToken, commands);

                if (FAILED(result))
                {
                    m_asyncResult.store(result);

                    break;
                }

                // 렌더링 작업을 해야하므로 true 로 바꾼 후
                // DXGI 신호가 오기를 다시 대기한다.
                renderRequested = true;

                continue;
            }

            // 에러가 수신된 경우
            if (status != WAIT_OBJECT_0 + 1)
            {
                const HRESULT waitResult = status == WAIT_FAILED
                    ? HRESULT_FROM_WIN32(GetLastError())
                    : E_FAIL;

                m_asyncResult.store(waitResult);

                break;
            }

            if (!clockRunning)
            {
                clock.Reset();
                clockRunning = true;
            }

            // DXGI 신호가 정상적으로 수신된 경우
            // 렌더링을 수행할 예정이므로 플래그를 미리 꺼둔다.
            renderRequested = false;
            bool animate = false;

            try
            {
                animate = m_engine.Update(clock.Tick());
                result = m_engine.Render();
            }
            catch (const std::bad_alloc&)
            {
                result = E_OUTOFMEMORY;
            }
            catch (...)
            {
                result = E_FAIL;
            }

            if (FAILED(result))
            {
                // 에러 발생 시 최신 결과 저장
                m_asyncResult.store(result);

                break;
            }

            if (result == DXGI_STATUS_OCCLUDED)
            {
                occluded = true;
                nextOcclusionCheck = GetTickCount64() + OcclusionCheckInterval;

                // 가려진 상태에서 애니메이션 때문에 계속 그리는 것을 막는다.
                clockRunning = false;
                renderRequested = true;

                continue;
            }

            clockRunning = animate;
            renderRequested = animate;
        }

        {
            std::vector<RenderCommand> canceledCommands;

            {
                std::lock_guard<std::mutex> lock(m_commandMutex);

                // 기존 오류는 보존, 정상 종료에도 새 명령 접수를 막는다
                if (SUCCEEDED(m_asyncResult.load()))
                {
                    m_asyncResult.store(E_ABORT);
                }

                canceledCommands.swap(m_renderCommands);
            }
        }

        // GPU 자원은 사용한 렌더 스레드에서 해제한다.
        m_engine.Shutdown();
    }

    void ImageView_Impl::RecordError(HRESULT result) noexcept
    {
        CancelInteraction();

        // 취소 명령의 결과보다 원래 발생한 오류를 보존한다.
        m_lastResult = result;
    }

    HRESULT ImageView_Impl::QueueRender() noexcept
    {
        const HRESULT readyResult = CheckReady();
        if (FAILED(readyResult))
        {
            return readyResult;
        }

        if (!m_renderWakeEvent || !m_renderThread.joinable())
        {
            return E_UNEXPECTED;
        }

        const HRESULT asyncResult = m_asyncResult.load();
        if (FAILED(asyncResult))
        {
            return asyncResult;
        }

        if (!SetEvent(m_renderWakeEvent))
        {
            return HRESULT_FROM_WIN32(GetLastError());
        }

        return S_OK;
    }

}
