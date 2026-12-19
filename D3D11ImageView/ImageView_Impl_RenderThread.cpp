#include "ImageView_Impl.h"

#include "FrameClock.h"

#include <strsafe.h>
#include <cmath> // for std::isfinite
#include <atomic> // for std::memory_order_relaxed
#include <exception> // for std::terminate
#include <new>       // for std::bad_alloc
#include <memory>    // for std::shared_ptr, std::make_shared
#include <mutex>   // for std::lock_guard, std::mutex
#include <utility> // for std::move
#include <vector> // for std::vector

namespace D3D11ImageView
{
    namespace
    {
        constexpr DWORD WaitWarningMs = 5000;

        // 대기 시간이 길어져도 호출자가 빌려준 메모리는 명령 완료까지 유지한다.
        void TraceCommandWait(unsigned type, ULONGLONG started, DWORD renderId, HRESULT error) noexcept
        {
            wchar_t message[256]{};
            StringCchPrintfW(message, ARRAYSIZE(message),
                L"[ImageView] command=%u caller=%lu render=%lu elapsed=%llu ms async=0x%08lX\n",
                type, GetCurrentThreadId(), renderId, GetTickCount64() - started, static_cast<DWORD>(error));
            OutputDebugStringW(message);
        }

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

    // --- 공유 프레임 반환 · 취소 (렌더 스레드) --- //
    bool ImageView_Impl::ReleaseTextureFrameSlot(const FrameReturnInfo& info) noexcept
    {
        const auto& frame = info.m_frame;
        const HRESULT poolError = m_engine.GetPoolSyncError();
        std::lock_guard<std::mutex> lock(m_commandMutex);

        if (frame.m_poolGeneration == 0 || frame.m_poolGeneration != m_pool.m_generation)
        {
            return false;
        }

        if (frame.m_slotIndex >= m_pool.m_slots.size())
        {
            return false;
        }

        if (frame.m_sequence == 0)
        {
            return false;
        }

        auto& slot = m_pool.m_slots[frame.m_slotIndex];

        if (slot.m_pendingSequence != frame.m_sequence)
        {
            return false;
        }

        // 콜백에서 재제출하더라도 실패한 슬롯 또는 풀에 다시 접근할 수 없다.
        slot.m_pendingSequence = 0;
        slot.m_error = info.m_result;
        m_pool.m_syncError = poolError;

        return true;
    }

    void ImageView_Impl::CancelTextureFrame(RenderCommand& command) noexcept
    {
        if (command.GetType() != RenderCommand::Type::SubmitTextureFrame || command.Frame().m_callback == nullptr)
        {
            return;
        }

        const FrameReturnInfo info = m_engine.DiscardTextureFrame(command.Frame().m_frame, FrameReturnReason::Canceled);

        CompleteTextureFrame(command, info);
    }

    void ImageView_Impl::CompleteTextureFrame(RenderCommand& command, const FrameReturnInfo& info) noexcept
    {
        if (command.GetType() != RenderCommand::Type::SubmitTextureFrame || command.Frame().m_callback == nullptr)
        {
            return;
        }

        // 명령의 완료 표시와 사용자 통지를 한 곳에서 처리한다.
        auto& data = command.Frame();
        const auto callback = data.m_callback;
        void* const userData = data.m_userData;
        data.m_callback = nullptr;
        data.m_userData = nullptr;

        if (info.m_frame.m_poolGeneration != data.m_frame.m_poolGeneration ||
            info.m_frame.m_slotIndex != data.m_frame.m_slotIndex ||
            info.m_frame.m_sequence != data.m_frame.m_sequence ||
            !ReleaseTextureFrameSlot(info))
        {
            // 불일치한 슬롯은 건드리지 않고 접수한 원래 식별자로 한 번만 반납한다.
            RecordRenderFailure(E_UNEXPECTED);
            callback(userData, { data.m_frame, FrameReturnReason::Failed, m_asyncResult.load() });
            return;
        }

        // 슬롯 정리 함수가 반환되어 잠금이 풀린 상태다.
        callback(userData, info);
    }

    // --- 명령 큐 · 동기 완료 --- //
    HRESULT ImageView_Impl::PostRenderCommand(RenderCommand command) noexcept
    {
        const HRESULT readyResult = CheckReady();

        if (FAILED(readyResult))
        {
            return readyResult;
        }

        std::lock_guard<std::mutex> lock(m_commandMutex);

        return EnqueueRenderCommandLocked(command);
    }

    ImageView_Impl::MergeKey ImageView_Impl::GetMergeKey(RenderCommand& command) noexcept
    {
        // 동기 명령은 앞선 변경을 관찰하고 자체 완료 신호를 받아야 한다.
        if (command.m_completion)
        {
            return MergeKey::None;
        }

        using Type = RenderCommand::Type;

        switch (command.GetType())
        {
        case Type::Inspector:
            return MergeKey::Inspector;
        case Type::Crosshair:
            return MergeKey::Crosshair;
        case Type::EditROI:
            return command.Motion().m_action == EditAction::Hover ? MergeKey::ROIHover : MergeKey::None;
        case Type::MenuInput:
            return command.Overlay().m_action == UI::MenuAction::Hover ? MergeKey::MenuHover : MergeKey::None;
        case Type::PanBy:
            return MergeKey::PanBy;
        case Type::Resize:
            return MergeKey::Resize;
        default:
            return MergeKey::None;
        }
    }

    bool ImageView_Impl::TryMergePendingCommandLocked(MergeKey key, RenderCommand& command) noexcept
    {
        if (key == MergeKey::None)
        {
            return false;
        }

        // 이전에 등록된 command 가 있는지 조회한다.
        const auto position = m_mergeIndices[static_cast<std::size_t>(key)];

        if (!position)
        {
            // 순서가 중요한 command 가 이전에 들어온 경우라면
            // 인덱스 테이블이 초기화되어 있을 수 있다.
            // 등록된 command 가 없으므로 merge 할 수 없다.
            return false;
        }

        // 이전에 등록된 command 가 있으므로
        // key 의 성격에 따라 갱신을 시도한다.
        // 단순 값을 덮어 쓰기도 하고, 누적시키는 것도 있다.
        auto& pending = m_renderCommands[position - 1];

        switch (key)
        {
        case MergeKey::PanBy:
        {
            auto& delta = pending.Motion().m_point;
            const auto& incoming = command.Motion().m_point;
            const Point2D sum{ delta.m_x + incoming.m_x, delta.m_y + incoming.m_y };

            // 0 이동은 카메라가 무시한다. 왕복 이동의 Fit 해제와 애니메이션 중단을 보존한다.
            if ((sum.m_x == 0.0 && sum.m_y == 0.0) ||
                !std::isfinite(sum.m_x) ||
                !std::isfinite(sum.m_y))
            {
                return false;
            }

            delta = sum;
            break;
        }

        case MergeKey::MenuHover:
        {
            auto& menu = pending.Overlay();
            const auto index = command.Overlay().m_index;

            if (menu.m_index != index)
            {
                menu.m_action = UI::MenuAction::RestartHover;
                menu.m_index = index;
            }
            break;
        }

        case MergeKey::Crosshair:
            pending.Overlay() = std::move(command.Overlay());
            break;

        case MergeKey::Inspector:
        case MergeKey::ROIHover:
            pending.Motion() = command.Motion();
            break;

        case MergeKey::Resize:
            pending.Control() = command.Control();
            break;

        default:
            return false;
        }

        return true;
    }

    void ImageView_Impl::RecordMergeIndexLocked(MergeKey key) noexcept
    {
        if (key == MergeKey::None)
        {
            // 병합 불가능한 명령이 접수되면 인덱스 테이블을 초기화하여
            // 기존 명령들이 큐에 그대로 남아있고 순서, 값이 바뀌지 않게 한다.
            m_mergeIndices.fill(0);

            return;
        }

        // 크기 변경은 다른 입력과 순서를 바꿀 수 없으므로 연속된 Resize만 합친다.
        if (key == MergeKey::Resize)
        {
            m_mergeIndices.fill(0);
        }
        else
        {
            m_mergeIndices[static_cast<std::size_t>(MergeKey::Resize)] = 0;
        }

        m_mergeIndices[static_cast<std::size_t>(key)] = m_renderCommands.size();
    }

    HRESULT ImageView_Impl::EnqueueRenderCommandLocked(RenderCommand& command) noexcept
    {
        const HRESULT result = m_asyncResult.load();

        if (FAILED(result))
        {
            return result;
        }

        if (!m_acceptingCommands || !m_renderWakeEvent)
        {
            return E_ABORT;
        }

        const auto key = GetMergeKey(command);

        // 기존 명령의 깨우기 신호가 유효하므로 다시 알릴 필요가 없다.
        if (TryMergePendingCommandLocked(key, command))
        {
            return S_OK;
        }

        try
        {
            m_renderCommands.push_back(std::move(command));
        }
        catch (const std::bad_alloc&)
        {
            return E_OUTOFMEMORY;
        }
        catch (...)
        {
            return E_FAIL;
        }

        if (!SetEvent(m_renderWakeEvent))
        {
            const HRESULT wakeResult = HRESULT_FROM_WIN32(GetLastError());

            // 호출자가 잠금 밖에서 명령의 자원을 해제한다.
            command = std::move(m_renderCommands.back());
            m_renderCommands.pop_back();

            return wakeResult;
        }

        // 접수 실패 시 기존 인덱스가 유지되도록 깨우기까지 성공한 뒤 기록한다.
        RecordMergeIndexLocked(key);

        return S_OK;
    }

    HRESULT ImageView_Impl::SubmitSynchronousCommand(RenderCommand& command, std::shared_ptr<RenderCommandCompletion>& completion) noexcept
    {
        try
        {
            completion = std::make_shared<RenderCommandCompletion>();
        }
        catch (const std::bad_alloc&)
        {
            return E_OUTOFMEMORY;
        }
        catch (...)
        {
            return E_FAIL;
        }

        completion->m_event.reset(CreateEventW(nullptr, TRUE, FALSE, nullptr));

        if (!completion->m_event)
        {
            return HRESULT_FROM_WIN32(GetLastError());
        }

        command.m_completion = completion;

        std::lock_guard<std::mutex> lock(m_commandMutex);

        // 렌더 콜백에서 자신의 명령 완료를 기다리지 않도록 접수 전에 차단한다.
        if (GetCurrentThreadId() == m_renderThreadId)
        {
            return RPC_E_WRONG_THREAD;
        }

        completion->m_renderThreadId = m_renderThreadId;

        return EnqueueRenderCommandLocked(command);
    }

    HRESULT ImageView_Impl::PostPoolCommandAndWait(RenderCommand command) noexcept
    {
        // UI에서는 동기 윈도우 메시지를 처리하는 기존 대기 경로를 사용한다.
        if (GetCurrentThreadId() == m_threadId)
        {
            return PostRenderCommandAndWait(std::move(command));
        }

        std::shared_ptr<RenderCommandCompletion> completion;
        const auto type = command.GetType();
        const HRESULT result = SubmitSynchronousCommand(command, completion);

        if (FAILED(result))
        {
            return result;
        }

        // 종료 시 취소된 명령도 완료 신호를 받는다. UI 소유 스레드 핸들은 빌리지 않는다.
        const auto started = GetTickCount64();
        DWORD status = WaitForSingleObject(completion->m_event.get(), WaitWarningMs);

        if (status == WAIT_TIMEOUT)
        {
            // Timeout 까지 완료 이벤트가 전달되지 않으면 진단 로그 1회 출력 후 명령 완료까지 무한 대기
            TraceCommandWait(static_cast<unsigned>(type), started, completion->m_renderThreadId, m_asyncResult.load());
            status = WaitForSingleObject(completion->m_event.get(), INFINITE);
        }

        if (status != WAIT_OBJECT_0)
        {
            std::terminate();
        }

        return completion->m_result;
    }

    HRESULT ImageView_Impl::PostRenderCommandAndWait(
        RenderCommand command, 
        ROIId* selectedROIId,
        SharedImage* original) noexcept
    {
        if (selectedROIId != nullptr)
        {
            *selectedROIId = InvalidROIId;
        }

        const HRESULT readyResult = CheckReady();

        if (FAILED(readyResult))
        {
            return readyResult;
        }

        std::shared_ptr<RenderCommandCompletion> completion;
        const auto type = command.GetType();
        HRESULT result = SubmitSynchronousCommand(command, completion);

        if (FAILED(result))
        {
            return result;
        }

        const HANDLE handles[]
        {
            completion->m_event.get(),
            m_renderThread.native_handle()
        };

        // 동기 메시지 처리 중 생성·해제·명령 제출의 재진입을 막는다.
        m_lifecycleBusy = true;
        const auto started = GetTickCount64();
        bool warned = false;

        while (true)
        {
            // 동기 메시지를 처리해도 최초 대기 시점을 기준으로 한 번만 진단한다.
            DWORD timeout = INFINITE;

            if (!warned)
            {
                const auto elapsed = GetTickCount64() - started;

                if (elapsed >= WaitWarningMs)
                {
                    // Timeout 까지 완료 이벤트가 전달되지 않으면 진단 로그 출력
                    TraceCommandWait(static_cast<unsigned>(type), started, completion->m_renderThreadId, m_asyncResult.load());
                    warned = true;
                }
                else
                {
                    timeout = WaitWarningMs - static_cast<DWORD>(elapsed);
                }
            }

            const DWORD status = MsgWaitForMultipleObjectsEx(
                2,
                handles,
                timeout,
                QS_SENDMESSAGE,
                MWMO_INPUTAVAILABLE);

            if (status == WAIT_OBJECT_0)
            {
                result = completion->m_result;

                if (SUCCEEDED(result) && original)
                {
                    *original = std::move(completion->m_original);
                }

                if (SUCCEEDED(result) && selectedROIId != nullptr)
                {
                    *selectedROIId = completion->m_selectedROIId;
                }

                break;
            }

            if (status == WAIT_OBJECT_0 + 1)
            {
                // 완료 통지가 누락되어도 스레드가 종료되면 대기를 끝낸다.
                const HRESULT asyncResult = m_asyncResult.load();
                result = FAILED(asyncResult) ? asyncResult : E_ABORT;
                break;
            }

            if (status == WAIT_TIMEOUT)
            {
                continue;
            }

            if (status == WAIT_OBJECT_0 + 2)
            {
                // SendMessage만 처리하며 게시된 입력 메시지는 꺼내지 않는다.
                MSG message{};
                PeekMessageW(
                    &message,
                    nullptr,
                    0,
                    0,
                    PM_NOREMOVE | PM_QS_SENDMESSAGE);

                // 창 파괴가 중첩되면 대기 핸들을 다시 사용하지 않고 종료를 마친다.
                if (m_viewState == ViewState::Closing)
                {
                    result = E_ABORT;
                    break;
                }

                continue;
            }

            result = status == WAIT_FAILED ? HRESULT_FROM_WIN32(GetLastError()) : E_FAIL;

            RecordRenderFailure(result);
            CleanupWindow();
            break;
        }

        if (m_viewState == ViewState::Closing)
        {
            // 명령이 호출자 메모리를 참조할 수 있으므로 반환 전에 반드시 합류한다.
            FinishWindowCleanup();
        }

        m_lifecycleBusy = false;

        return result;
    }

    void ImageView_Impl::CompleteRenderCommand(RenderCommand& command, HRESULT result) noexcept
    {
        auto completion = std::move(command.m_completion);

        if (!completion)
        {
            return;
        }

        completion->m_result = result;

        // 내부 완료 이벤트의 실패는 수명·동기화 불변식이 깨진 상황이다.
        if (!SetEvent(completion->m_event.get()))
        {
            std::terminate();
        }
    }

    bool ImageView_Impl::IsSupersededFrame(const SharedFrameId& frame, RenderCommand* next) noexcept
    {
        // 폐기 프레임도 공유 키와 슬롯을 반납해야 하므로 접수 단계에서 덮어쓰지 않는다.
        return next && next->GetType() == RenderCommand::Type::SubmitTextureFrame &&
            next->Frame().m_frame.m_poolGeneration == frame.m_poolGeneration;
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
                m_mergeIndices.fill(0);
            }

            // 작업 실행
            for (auto iterator = commands.begin(); iterator != commands.end(); ++iterator)
            {
                auto& command = *iterator;
                if (stopToken.stop_requested())
                {
                    break;
                }

                switch (command.GetType())
                {
                case RenderCommand::Type::Resize:
                {
                    const auto& size = command.Control();
                    if (size.m_width == 0 || size.m_height == 0)
                    {
                        m_engine.StopAnimation();
                    }
                    else
                    {
                        result = m_engine.Resize(size.m_width, size.m_height);
                    }
                    break;
                }

                case RenderCommand::Type::FitImage:
                    m_engine.FitImage();
                    break;

                case RenderCommand::Type::ActualSize:
                    m_engine.ActualSize();
                    break;

                case RenderCommand::Type::ZoomAt:
                    m_engine.ZoomAt(command.Motion().m_point, command.Motion().m_factor);
                    break;

                case RenderCommand::Type::PanBy:
                    m_engine.PanBy(command.Motion().m_point);
                    break;

                case RenderCommand::Type::StartPanInertia:
                    m_engine.StartPanInertia(command.Motion().m_point);
                    break;

                case RenderCommand::Type::StopAnimation:
                    m_engine.StopAnimation();
                    break;

                case RenderCommand::Type::SetZoomAnimationEnabled:
                    m_engine.SetZoomAnimationEnabled(command.Control().m_enabled);
                    break;

                case RenderCommand::Type::SetPanInertiaEnabled:
                    m_engine.SetPanInertiaEnabled(command.Control().m_enabled);
                    break;

                case RenderCommand::Type::SetCpuLodBudget:
                    m_engine.SetCpuLodBudgetBytes(command.Control().m_cpuLodBudget);
                    break;

                case RenderCommand::Type::GetOriginalImage:
                    command.m_completion->m_original = m_engine.OriginalImage();
                    CompleteRenderCommand(command, command.m_completion->m_original ? S_OK : HRESULT_FROM_WIN32(ERROR_NO_DATA));
                    continue;

                case RenderCommand::Type::SetImageBGRA8:
                case RenderCommand::Type::SetImageGray8:
                {
                    result = m_engine.SetOwnedImage(std::move(command.Image()));

                    if (SUCCEEDED(result))
                    {
                        m_hasPendingVideoFrame = false;
                    }

                    break;
                }

                case RenderCommand::Type::SetImageTexture:
                    result = m_engine.SetImageTexture(command.Texture().m_texture.Get());

                    if (SUCCEEDED(result))
                    {
                        m_hasPendingVideoFrame = false;
                    }

                    break;

                case RenderCommand::Type::SetImageSharedTexture:
                {
                    const auto& texture = command.Texture();
                    result = m_engine.SetImageSharedTexture(
                        texture.m_sharedHandle.get(),
                        texture.m_acquireKey,
                        texture.m_releaseKey);

                    if (SUCCEEDED(result))
                    {
                        m_hasPendingVideoFrame = false;
                    }

                    break;
                }

                case RenderCommand::Type::RegisterTexturePool:
                {
                    auto& registration = command.Pool().m_registration;
                    const HRESULT registrationResult = registration
                        ? m_engine.RegisterTexturePool(registration->m_poolGeneration,
                            registration->m_slots,
                            registration->m_kind)
                        : E_INVALIDARG;

                    // 열린 리소스는 ImageLayer가 보관하므로 복제 핸들은 정리한다.
                    registration.reset();

                    CompleteRenderCommand(command, registrationResult);

                    // 등록 실패는 동기 호출자에게 돌려주고 기존 렌더링은 유지한다.
                    result = S_OK;
                    break;
                }

                case RenderCommand::Type::SubmitTextureFrame:
                {
                    const auto& frame = command.Frame().m_frame;
                    const auto next = iterator + 1;
                    const bool superseded = IsSupersededFrame(frame, next == commands.end() ? nullptr : &*next);

                    const FrameReturnInfo info =
                        superseded
                        ? m_engine.DiscardTextureFrame(frame, FrameReturnReason::Dropped)
                        : m_engine.CopyTextureFrame(frame);

                    result = info.m_result;

                    // 여러 번 복사하더라도 다음 Present에는 최신 영상 하나만 반영된다.
                    if (info.m_reason == FrameReturnReason::Copied && SUCCEEDED(result))
                    {
                        m_hasPendingVideoFrame = true;
                    }

                    // 장치 손실은 렌더 전체에 영향을 주므로 콜백 전에 접수를 막는다.
                    if (FAILED(result) && !TryHandleCommandError(command, result))
                    {
                        RecordRenderFailure(result);
                    }

                    CompleteTextureFrame(command, info);
                    result = m_asyncResult.load();

                    break;
                }

                case RenderCommand::Type::UnregisterTexturePool:
                {
                    const HRESULT unregisterResult = m_engine.UnregisterTexturePool(command.Pool().m_generation);
                    if (unregisterResult == S_OK)
                    {
                        m_hasPendingVideoFrame = false;
                    }

                    CompleteRenderCommand(command, unregisterResult);

                    // 해제 요청의 실패는 호출자에게 반환하고 렌더 루프는 유지한다.
                    result = S_OK;
                    break;
                }

                case RenderCommand::Type::ClearImage:
                    m_hasPendingVideoFrame = false;
                    m_engine.ClearImage();
                    break;

                case RenderCommand::Type::SetImageVisible:
                    m_engine.SetImageVisible(command.Control().m_enabled);
                    break;

                case RenderCommand::Type::ToggleImageVisible:
                    m_engine.SetImageVisible(!m_engine.IsImageVisible());
                    break;

                case RenderCommand::Type::AddLayer:
                    result = m_engine.AddLayer(std::move(command.OwnedLayer()));
                    break;

                case RenderCommand::Type::AddROI:
                case RenderCommand::Type::UpdateROI:
                {
                    auto& item = command.ROI().m_item;
                    HRESULT roiResult = E_INVALIDARG;

                    if (item)
                    {
                        if (command.GetType() == RenderCommand::Type::AddROI)
                        {
                            roiResult = m_engine.AddROI(std::move(*item));
                        }
                        else
                        {
                            roiResult = m_engine.UpdateROI(std::move(*item));
                        }
                    }

                    // 성공하면 이동 후 남은 객체를, 실패하면 입력 데이터를 정리한다.
                    item.reset();

                    CompleteRenderCommand(command, roiResult);

                    // 요청 실패는 호출자에게 반환하고 렌더 루프는 유지한다.
                    result = S_OK;
                    break;
                }

                case RenderCommand::Type::RemoveROI:
                {
                    const HRESULT roiResult = m_engine.RemoveROI(command.ROI().m_id);

                    CompleteRenderCommand(command, roiResult);

                    result = S_OK;
                    break;
                }

                case RenderCommand::Type::ClearROIs:
                {
                    const HRESULT roiResult = m_engine.ClearROIs();

                    CompleteRenderCommand(command, roiResult);

                    result = S_OK;
                    break;
                }

                case RenderCommand::Type::SetSelectedROI:
                {
                    const HRESULT roiResult = m_engine.SetSelectedROI(command.ROI().m_id);

                    CompleteRenderCommand(command, roiResult);

                    result = S_OK;
                    break;
                }

                case RenderCommand::Type::GetSelectedROI:
                {
                    HRESULT roiResult = E_INVALIDARG;

                    if (command.m_completion)
                    {
                        roiResult = m_engine.GetSelectedROI(command.m_completion->m_selectedROIId);
                    }

                    CompleteRenderCommand(command, roiResult);

                    result = S_OK;
                    break;
                }

                case RenderCommand::Type::QueryROI:
                {
                    const auto& query = command.ROI();
                    CompleteRenderCommand(
                        command,
                        m_engine.QueryROI(
                            query.m_query,
                            query.m_id,
                            query.m_visitor,
                            query.m_userData));
                    result = S_OK;
                    break;
                }

                case RenderCommand::Type::SetROIChangeCallback:
                    CompleteRenderCommand(
                        command,
                        m_engine.SetROIChangeCallback(command.ROI().m_visitor, command.ROI().m_userData));
                    result = S_OK;
                    break;

                case RenderCommand::Type::SetROIEditMode:
                    CompleteRenderCommand(command, m_engine.SetROIEditMode(command.ROI().m_mode));
                    result = S_OK;
                    break;

                case RenderCommand::Type::Inspector:
                    m_engine.SetInspector(command.Motion().m_point);
                    result = S_OK;
                    break;

                case RenderCommand::Type::Crosshair:
                    m_engine.SetCrosshair(command.Overlay().m_point, command.Overlay().m_color);
                    result = S_OK;
                    break;

                case RenderCommand::Type::MenuInput:
                {
                    const auto& menu = command.Overlay();
                    if (menu.m_action == UI::MenuAction::Open)
                    {
                        m_engine.OpenContextMenu(menu.m_point, menu.m_layout.get());
                    }
                    else
                    {
                        m_engine.MenuInput(menu.m_action, menu.m_index);
                    }

                    result = S_OK;
                    break;
                }

                case RenderCommand::Type::EditROI:
                {
                    const auto& motion = command.Motion();
                    result = m_engine.EditROI(
                        motion.m_action,
                        motion.m_point,
                        motion.m_dpiScale);
                    break;
                }

                case RenderCommand::Type::SelectROIAt:
                    result = m_engine.SelectROIAt(command.Motion().m_point, command.Motion().m_dpiScale);
                    break;

                default:
                    result = E_INVALIDARG;
                    break;
                }

                if (FAILED(result))
                {
                    if (TryHandleCommandError(command, result))
                    {
                        // 복구가 가능한 오류라면
                        // 호출자에게 실제 실패를 전달하고 다음 명령에는 오류를 넘기지 않는다.
                        CompleteRenderCommand(command, result);
                        result = S_OK;

                        continue;
                    }

                    // 복구 불가능한 오류라면
                    // UI가 실패 결과를 받기 전에 후속 명령 접수를 차단한다.
                    RecordRenderFailure(result);
                }

                CompleteRenderCommand(command, result);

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

        if (FAILED(result))
        {
            RecordRenderFailure(result);
        }

        const HRESULT canceledResult = FAILED(result) ? result : E_ABORT;

        for (auto& command : commands)
        {
            CancelTextureFrame(command);
            CompleteRenderCommand(command, canceledResult);
        }

        // 페이로드는 잠금 밖에서 해제하고 명령 배열의 용량은 재사용한다.
        commands.clear();

        return result;
    }

    // --- 스레드 --- //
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
        m_lastCommandError.store(S_OK);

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
            CleanupWindow();
            CloseHandle(initializationCompleted);

            return result;
        }

        m_lifecycleBusy = true;

        result = WaitForHandleWithMessages(initializationCompleted);

        if (SUCCEEDED(result))
        {
            result = initializationResult;
        }

        if (m_viewState == ViewState::Closing)
        {
            result = E_ABORT;
        }
        else if (FAILED(result))
        {
            CleanupWindow();
        }

        if (m_viewState == ViewState::Closing)
        {
            // 초기화 결과와 이벤트는 스레드가 종료될 때까지 살아 있어야 한다.
            FinishWindowCleanup();
        }

        CloseHandle(initializationCompleted);
        m_lifecycleBusy = false;

        return result;
    }

    bool ImageView_Impl::TryHandleCommandError(const RenderCommand& command, HRESULT result) noexcept
    {
        // RenderCommand 명령의 오류를 복구할 수 있는지 판단
        if (SUCCEEDED(result))
        {
            return false;
        }

        // 기존 상태를 유지한 채 실패할 수 있는 경로만 허용한다.
        switch (command.GetType())
        {
        case RenderCommand::Type::SetImageBGRA8:
        case RenderCommand::Type::SetImageGray8:
            if (result != E_INVALIDARG && result != E_OUTOFMEMORY)
            {
                return false;
            }

            break;

        case RenderCommand::Type::SetImageTexture:
            if (result != E_INVALIDARG)
            {
                return false;
            }

            break;

        case RenderCommand::Type::SetImageSharedTexture:
        case RenderCommand::Type::SubmitTextureFrame:
            // 공유 입력 오류는 해당 리소스에서 처리한다. 장치 오류는 아래에서 제외한다.
            break;

        case RenderCommand::Type::AddLayer:
            // 초기화 실패 시 Engine이 새 레이어만 정리한다.
            break;

        default:
            return false;
        }

        switch (result)
        {
        case DXGI_ERROR_DEVICE_REMOVED:
        case DXGI_ERROR_DEVICE_RESET:
        case DXGI_ERROR_DEVICE_HUNG:
        case DXGI_ERROR_DRIVER_INTERNAL_ERROR:
            return false;

        default:
            break;
        }

        if (FAILED(m_engine.GetDeviceRemovedReason()))
        {
            return false;
        }

        // 풀 프레임은 전용 반환 콜백으로 원래 HRESULT를 전달한다.
        if (!command.m_completion && command.GetType() != RenderCommand::Type::SubmitTextureFrame)
        {
            m_lastCommandError.store(result);
        }

        return true;
    }

    void ImageView_Impl::RecordRenderFailure(HRESULT result) noexcept
    {
        // 정리 과정에서 발생한 후속 오류로 최초 실패를 덮어쓰지 않는다.
        HRESULT expected = S_OK;
        m_asyncResult.compare_exchange_strong(expected, result);
    }

    void ImageView_Impl::AbortRendering(HRESULT failure) noexcept
    {
        // 제어 스레드는 UI 소유 HWND를 파괴하지 않고 명령 접수만 차단한다.
        {
            std::lock_guard<std::mutex> lock(m_commandMutex);
            const DWORD caller = GetCurrentThreadId();

            if (caller == m_threadId || caller == m_renderThreadId)
            {
                OutputDebugStringW(L"[ImageView] AbortRendering requires a control thread.\n");

                return;
            }

            RecordRenderFailure(FAILED(failure) ? failure : E_FAIL);
            m_acceptingCommands = false;
            if (m_renderActive.load() && !SetEvent(m_renderWakeEvent))
            {
                std::terminate();
            }
        }

        // 반환 콜백이 참조하는 외부 자원은 이 대기가 끝난 뒤에만 정리한다.
        m_renderActive.wait(true);
    }

    void ImageView_Impl::RequestRenderStop() noexcept
    {
        {
            std::lock_guard<std::mutex> lock(m_commandMutex);
            m_acceptingCommands = false;
        }

        if (m_renderThread.joinable())
        {
            m_renderThread.request_stop();

            if (!SetEvent(m_renderWakeEvent))
            {
                std::terminate();
            }
        }
    }

    void ImageView_Impl::StopRenderThread() noexcept
    {
        if (m_renderThread.joinable())
        {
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
    }

    void ImageView_Impl::RenderThreadMain(
        std::stop_token stopToken,
        HWND window,
        HANDLE initializationCompleted,
        HRESULT& initializationResult) noexcept
    {
        m_hasPendingVideoFrame = false;
        HRESULT result = E_FAIL;
        std::vector<RenderCommand> commands;

        try
        {
            // 소비 버퍼는 스레드 수명 동안 유지하며 매 묶음 처리 후 clear만 한다.
            commands.reserve(InitialCommandCapacity);
            m_engine.SetZoomAnimationEnabled(m_settings.m_zoomAnimationEnabled);
            m_engine.SetPanInertiaEnabled(m_settings.m_panInertiaEnabled);

            result = m_engine.Initialize(window);

            if (SUCCEEDED(result))
            {
                m_engine.SetCpuLodBudgetBytes(m_settings.m_cpuLodBudget);
                result = m_engine.SetLodWakeEvent(m_renderWakeEvent);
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

        if (SUCCEEDED(result))
        {
            std::lock_guard<std::mutex> lock(m_commandMutex);
            m_renderThreadId = GetCurrentThreadId();
        }

        m_renderActive.store(SUCCEEDED(result));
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

        // preferFrame 이 true 이고 handleCount 가 2 이면
        // DXGI 부터 처리한다. 그 외에는 Command 우선 처리.
        bool preferFrame = false;

        FrameClock clock;
        clock.Reset();

        bool clockRunning = true;
        bool renderRequested = true;

        bool occluded = false;
        ULONGLONG nextOcclusionCheck = 0;
        constexpr DWORD OcclusionCheckInterval = 100;

        while (!stopToken.stop_requested() && SUCCEEDED(m_asyncResult.load()))
        {
            bool lodChanged = false;
            result = m_engine.CollectLodResults(lodChanged);

            if (FAILED(result))
            {
                RecordRenderFailure(result);

                break;
            }

            if (lodChanged)
            {
                // 새 축소본을 사용할 수 있으므로 화면 갱신을 요청한다.
                renderRequested = true;
            }

            DWORD waitMilliseconds = INFINITE;

            RECT bounds{};
            if (!GetClientRect(window, &bounds))
            {
                RecordRenderFailure(HRESULT_FROM_WIN32(GetLastError()));

                break;
            }

            // 윈도우에 화면을 그릴 수 있는지 확인
            // 최소화, 숨김 크기 0 인 경우에는 false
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

                // 윈도우가 복원 되었을 때 한 번 다시 그리기 위해 설정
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
                        RecordRenderFailure(result);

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
            // 가려지지 않으면서 그릴 수 있는 상태에 렌더링 요청까지 있으면 핸들 수량은 2개
            const DWORD handleCount = drawable && renderRequested && !occluded ? 2u : 1u;

            // 기존에는 Command -> Render 순서 고정으로 처리되어 렌더 대기가 발생되었지만
            // DXGI 이벤트가 발생된 경우에는 렌더링을 우선 처리하여 대기를 최소화 하였다.
            // 두 신호가 겹치면 앞쪽 핸들이 선택된다. 명령 처리 직후에는 준비된 프레임에 우선권을 준다.
            const DWORD frameIndex = handleCount == 2 && preferFrame ? 0u : 1u;
            const DWORD commandIndex = 1u - frameIndex;
            HANDLE waitHandles[2]{};
            waitHandles[commandIndex] = m_renderWakeEvent;
            waitHandles[frameIndex] = m_engine.GetFrameLatencyWaitableObject(); // DXGI Event

            const DWORD status = WaitForMultipleObjects(
                handleCount,
                waitHandles,
                FALSE,
                waitMilliseconds);

            if (stopToken.stop_requested() || FAILED(m_asyncResult.load()))
            {
                // 스레드 종료가 요청된 경우 루프 탈출
                break;
            }

            if (status == WAIT_TIMEOUT)
            {
                continue;
            }

            if (status == WAIT_OBJECT_0 + commandIndex)
            {
                // Command Event 로 깨어난 경우 명령 처리
                if (!clockRunning && drawable && !occluded)
                {
                    clock.Reset();
                    clockRunning = true;
                }

                result = ProcessRenderCommands(stopToken, commands);

                if (FAILED(result))
                {
                    RecordRenderFailure(result);

                    break;
                }

                // 화면에 반영해야 할 변경 사항이 생기고 DXGI 가 준비되어 있으면
                // 렌더링을 먼저 처리하기 위한 플래그 설정
                renderRequested = true;
                preferFrame = true;

                continue;
            }

            // 에러가 수신된 경우
            if (status != WAIT_OBJECT_0 + frameIndex)
            {
                // DXGI 처리에 대한 에러가 수신된 경우 RenderFail 기록
                const HRESULT waitResult = status == WAIT_FAILED
                    ? HRESULT_FROM_WIN32(GetLastError())
                    : E_FAIL;

                RecordRenderFailure(waitResult);

                break;
            }

            if (!clockRunning)
            {
                clock.Reset();
                clockRunning = true;
            }

            // DXGI 신호가 정상적으로 수신된 경우
            // preferFrame = true 이고 handleCount = 2 인 상황이라면
            // Commands 를 처리 하지 않고 렌더링을 수행하도록 한다.
            // 렌더링을 수행할 예정이므로 플래그를 미리 꺼둔다.
            preferFrame = false;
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
                RecordRenderFailure(result);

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

            if (result == S_OK && m_hasPendingVideoFrame && m_engine.IsImageVisible())
            {
                m_presentedFrameCount.fetch_add(1, std::memory_order_relaxed);
                m_hasPendingVideoFrame = false;
            }

            clockRunning = animate;

            // 애니메이션이 끝났어도 미완료 타일이 있으면 다음 프레임을 그린다.
            renderRequested = animate || m_engine.HasPendingTileUploads();
        }

        // 정상 종료 시 접수 차단용으로 설정하는 E_ABORT와 실제 오류를 구분한다.
        const HRESULT renderResult = m_asyncResult.load();

        {
            std::vector<RenderCommand> canceledCommands;
            HRESULT canceledResult = E_ABORT;

            {
                std::lock_guard<std::mutex> lock(m_commandMutex);

                m_acceptingCommands = false;

                // 기존 오류는 보존, 정상 종료에도 새 명령 접수를 막는다
                if (SUCCEEDED(m_asyncResult.load()))
                {
                    m_asyncResult.store(E_ABORT);
                }

                canceledResult = m_asyncResult.load();
                canceledCommands.swap(m_renderCommands);
                m_mergeIndices.fill(0);
            }

            // 프레임 반환과 동기 명령 완료 통지는 모두 잠금 밖에서 처리한다.
            for (auto& command : canceledCommands)
            {
                CancelTextureFrame(command);
                CompleteRenderCommand(command, canceledResult);
            }
        }

        // 프레임 반환과 대기자 통지가 끝난 뒤 잠금 밖에서 한 번만 알린다.
        if (FAILED(renderResult) && m_renderErrorCallback)
        {
            m_renderErrorCallback(m_renderErrorUserData, renderResult);
        }

        // GPU 자원은 사용한 렌더 스레드에서 해제한다.
        m_engine.Shutdown();
        // 종료 중에도 마지막 콜백과 레이어 소멸까지 렌더 스레드를 식별한다.
        {
            std::lock_guard<std::mutex> lock(m_commandMutex);
            m_renderThreadId = 0;
            m_renderActive.store(false);
        }

        m_renderActive.notify_all();
    }

    // --- 렌더 요청 --- //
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
