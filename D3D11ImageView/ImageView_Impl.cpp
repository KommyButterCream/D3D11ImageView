#include "ImageView_Impl.h"

#include <atomic> // for std::memory_order_relaxed
#include <cstdint> // for std::uint8_t, std::uint32_t, std::uint64_t
#include <cstddef> // for std::size_t
#include <new>     // for std::bad_alloc
#include <memory>  // for std::unique_ptr, std::make_unique
#include <span>    // for std::span
#include <utility> // for std::move
#include <cmath> // for std::isfinite
#include <limits> // for std::numeric_limits
#include <vector> // for std::vector
#include <mutex> // for std::lock_guard, std::mutex

namespace D3D11ImageView
{

    // --- 윈도우 · 상태 조회 --- //
    HRESULT ImageView_Impl::GetLastResult() const noexcept
    {
        const HRESULT asyncResult = m_asyncResult.load();

        return FAILED(asyncResult) ? asyncResult : m_lastResult;
    }

    std::uint64_t ImageView_Impl::GetPresentedFrameCount() const noexcept
    {
        return m_presentedFrameCount.load(std::memory_order_relaxed);
    }

    HRESULT ImageView_Impl::SetRenderErrorCallback(
        RenderErrorCallback callback, void* userData) noexcept
    {
        const HRESULT result = CheckThread();

        if (FAILED(result))
        {
            return result;
        }

        if (m_window || m_lifecycleBusy || m_renderThread.joinable())
        {
            return HRESULT_FROM_WIN32(ERROR_BUSY);
        }

        m_renderErrorCallback = callback;
        m_renderErrorUserData = callback ? userData : nullptr;

        return S_OK;
    }

    // --- 단일 이미지 입력 --- //
    HRESULT ImageView_Impl::SetImageTexture(ID3D11Texture2D* texture)
    {
        const HRESULT readyResult = CheckReady();

        if (FAILED(readyResult))
        {
            return readyResult;
        }

        if (!texture)
        {
            return E_INVALIDARG;
        }

        RenderCommand command{};
        command.type = RenderCommand::Type::SetImageTexture;
        command.texture = texture; // ComPtr가 AddRef하여 DLL의 참조 확보

        return PostRenderCommand(std::move(command));
    }

    HRESULT ImageView_Impl::SetImageSharedTexture(HANDLE sharedHandle, UINT64 acquireKey, UINT64 releaseKey)
    {
        const HRESULT readyResult = CheckReady();

        if (FAILED(readyResult))
        {
            return readyResult;
        }

        if (sharedHandle == nullptr || sharedHandle == INVALID_HANDLE_VALUE)
        {
            return E_INVALIDARG;
        }

        const HANDLE process = GetCurrentProcess();
        HANDLE duplicatedHandle = nullptr;

        // 호출자의 핸들은 유지하고 DLL이 소유할 별도 핸들을 만든다.
        if (!DuplicateHandle(
            process,             // 원본 핸들이 유효한 프로세스
            sharedHandle,        // 호출자가 소유한 원본 핸들
            process,             // 복제 핸들을 사용할 프로세스
            &duplicatedHandle,   // 복제 결과
            0,                   // SAME_ACCESS 사용 시 무시됨
            FALSE,               // 자식 프로세스에 상속하지 않음
            DUPLICATE_SAME_ACCESS))
        {
            return HRESULT_FROM_WIN32(GetLastError());
        }

        UniqueHandle ownedHandle(duplicatedHandle);

        RenderCommand command{};
        command.type = RenderCommand::Type::SetImageSharedTexture;
        command.sharedHandle = std::move(ownedHandle);
        command.acquireKey = acquireKey;
        command.releaseKey = releaseKey;

        return PostRenderCommand(std::move(command));
    }

    HRESULT ImageView_Impl::SetImageBGRA8(UINT width, UINT height, UINT stride, std::span<const std::uint8_t> pixels)
    {
        return PostImageCommand(
            RenderCommand::Type::SetImageBGRA8,
            width,
            height,
            stride,
            pixels);
    }

    HRESULT ImageView_Impl::SetImageGray8(UINT width, UINT height, UINT stride, std::span<const std::uint8_t> pixels)
    {
        return PostImageCommand(
            RenderCommand::Type::SetImageGray8,
            width,
            height,
            stride,
            pixels);
    }

    HRESULT ImageView_Impl::ClearImage() noexcept
    {
        RenderCommand command{};
        command.type = RenderCommand::Type::ClearImage;

        return PostRenderCommand(std::move(command));
    }

    // --- 공유 텍스처 풀 --- //
    HRESULT ImageView_Impl::RegisterTexturePool(
        TextureHandleKind kind,
        std::span<const TexturePoolSlot> slots,
        FrameReturnedCallback onFrameReturned,
        void* userData,
        std::uint64_t& poolGeneration)
    {
        poolGeneration = 0;

        std::unique_ptr<TexturePoolRegistration> registration;

        const HRESULT createResult = CreateTexturePoolRegistration(
            kind,
            slots,
            onFrameReturned,
            registration);

        if (FAILED(createResult))
        {
            return createResult;
        }

        std::vector<std::uint64_t> pendingSequences;

        try
        {
            pendingSequences.resize(slots.size(), 0);
        }
        catch (const std::bad_alloc&)
        {
            return E_OUTOFMEMORY;
        }
        catch (...)
        {
            return E_FAIL;
        }

        std::uint64_t generation = 0;

        {
            std::lock_guard<std::mutex> lock(m_commandMutex);

            if (!m_acceptingCommands)
            {
                return E_ABORT;
            }

            if (GetCurrentThreadId() == m_renderThreadId)
            {
                return RPC_E_WRONG_THREAD;
            }

            if (m_poolChanging)
            {
                return HRESULT_FROM_WIN32(ERROR_BUSY);
            }

            if (m_activePoolGeneration != 0)
            {
                return E_UNEXPECTED;
            }

            if (m_lastPoolGeneration == (std::numeric_limits<std::uint64_t>::max)())
            {
                return HRESULT_FROM_WIN32(ERROR_ARITHMETIC_OVERFLOW);
            }

            m_poolChanging = true;
            generation = ++m_lastPoolGeneration;
        }

        registration->m_poolGeneration = generation;
        RenderCommand command{};
        command.type = RenderCommand::Type::RegisterTexturePool;
        command.poolRegistration = std::move(registration);

        const HRESULT result = PostPoolCommandAndWait(std::move(command));

        // 등록이 성공한 뒤 슬롯과 반환 정보를 한 번에 공개한다.
        std::lock_guard<std::mutex> lock(m_commandMutex);
        m_poolChanging = false;

        if (FAILED(result))
        {
            return result;
        }

        if (!m_acceptingCommands)
        {
            return E_ABORT;
        }

        m_slotPendingSequences.swap(pendingSequences);
        m_lastSubmittedSequence = 0;
        m_activePoolGeneration = generation;
        m_frameReturnedCallback = onFrameReturned;
        m_frameReturnedUserData = userData;
        poolGeneration = generation;

        return S_OK;
    }

    HRESULT ImageView_Impl::SubmitTextureFrame(const SharedFrameId& frame)
    {
        RenderCommand command{};
        command.type = RenderCommand::Type::SubmitTextureFrame;
        command.frame = frame;

        // 해제 요청이 검증과 접수 사이에 끼어들지 않도록 한다.
        std::lock_guard<std::mutex> lock(m_commandMutex);

        if (!m_acceptingCommands)
        {
            return E_ABORT;
        }

        if (m_poolChanging)
        {
            return HRESULT_FROM_WIN32(ERROR_BUSY);
        }

        const HRESULT validation = ValidateTextureFrameLocked(frame);

        if (FAILED(validation))
        {
            return validation;
        }

        command.onFrameReturned = m_frameReturnedCallback;
        command.frameUserData = m_frameReturnedUserData;

        const HRESULT result = EnqueueRenderCommandLocked(command);

        if (SUCCEEDED(result))
        {
            m_slotPendingSequences[frame.m_slotIndex] = frame.m_sequence;
            m_lastSubmittedSequence = frame.m_sequence;
        }

        return result;
    }

    void ImageView_Impl::ResetTexturePoolLocked() noexcept
    {
        // 이전 풀의 프레임과 구분하기 위해 마지막 발급 번호는 유지한다.
        m_slotPendingSequences.clear();
        m_lastSubmittedSequence = 0;
        m_activePoolGeneration = 0;
        m_frameReturnedCallback = nullptr;
        m_frameReturnedUserData = nullptr;
    }

    HRESULT ImageView_Impl::UnregisterTexturePool(std::uint64_t poolGeneration)
    {
        {
            std::lock_guard<std::mutex> lock(m_commandMutex);

            if (!m_acceptingCommands)
            {
                return E_ABORT;
            }

            if (GetCurrentThreadId() == m_renderThreadId)
            {
                return RPC_E_WRONG_THREAD;
            }

            if (m_poolChanging)
            {
                return HRESULT_FROM_WIN32(ERROR_BUSY);
            }

            if (poolGeneration == 0 || poolGeneration != m_activePoolGeneration)
            {
                return E_INVALIDARG;
            }

            // 기존 프레임의 반환은 허용하고 새 제출만 막는다.
            m_poolChanging = true;
        }

        RenderCommand command{};
        command.type = RenderCommand::Type::UnregisterTexturePool;
        command.poolGeneration = poolGeneration;

        const HRESULT result = PostPoolCommandAndWait(std::move(command));

        std::lock_guard<std::mutex> lock(m_commandMutex);

        if (SUCCEEDED(result))
        {
            ResetTexturePoolLocked();
        }

        m_poolChanging = false;

        return result;
    }

    // --- 레이어 · 표시 --- //
    HRESULT ImageView_Impl::AddLayer(std::unique_ptr<Layer> layer)
    {
        const HRESULT ready = CheckReady();

        if (FAILED(ready))
        {
            return ready;
        }

        if (!layer)
        {
            return E_INVALIDARG;
        }

        RenderCommand command{};
        command.type = RenderCommand::Type::AddLayer;
        command.layer = std::move(layer);

        return PostRenderCommand(std::move(command));
    }

    HRESULT ImageView_Impl::SetImageVisible(bool visible) noexcept
    {
        RenderCommand command{};
        command.type = RenderCommand::Type::SetImageVisible;
        command.enabled = visible;

        return PostRenderCommand(std::move(command));
    }

    // --- 십자선 --- //
    HRESULT ImageView_Impl::PostCrosshair(Point2D point, D2D1_COLOR_F color)
    {
        RenderCommand command{};
        command.type = RenderCommand::Type::Crosshair;
        command.viewPoint = point;
        command.m_color = color;
        const HRESULT result = PostRenderCommand(std::move(command));

        if (SUCCEEDED(result))
        {
            m_crosshairPoint = point;
            m_crosshairColor = color;
        }

        return result;
    }

    HRESULT ImageView_Impl::SetCrosshairEnabled(bool enabled)
    {
        const HRESULT ready = CheckReady();

        if (FAILED(ready) || enabled == m_crosshairEnabled)
        {
            return ready;
        }

        Point2D point{ -1, -1 };
        POINT cursor{};

        if (enabled && m_inputEnabled && GetCursorPos(&cursor) &&
            WindowFromPoint(cursor) == m_window && ScreenToClient(m_window, &cursor))
        {
            point = { static_cast<double>(cursor.x), static_cast<double>(cursor.y) };
            TRACKMOUSEEVENT tracking{ sizeof(TRACKMOUSEEVENT), TME_LEAVE, m_window, 0 };
            TrackMouseEvent(&tracking);
        }

        const HRESULT result = PostCrosshair(point, m_crosshairColor);

        if (SUCCEEDED(result))
        {
            m_crosshairEnabled = enabled;
            CloseMenu();
        }

        return result;
    }

    HRESULT ImageView_Impl::SetCrosshairColor(D2D1_COLOR_F color)
    {
        const HRESULT ready = CheckReady();

        if (FAILED(ready))
        {
            return ready;
        }

        for (float value : { color.r, color.g, color.b, color.a })
        {
            if (!(value >= 0 && value <= 1))
            {
                return E_INVALIDARG;
            }
        }

        return PostCrosshair(m_crosshairPoint, color);
    }

    bool ImageView_Impl::IsCrosshairEnabled() const noexcept
    {
        return m_crosshairEnabled;
    }

    // --- 컨텍스트 메뉴 --- //
    HRESULT ImageView_Impl::SetContextMenuEnabled(bool enabled)
    {
        const HRESULT ready = CheckReady();

        if (FAILED(ready))
        {
            return ready;
        }

        m_menuEnabled = enabled;

        if (!enabled)
        {
            CloseMenu();
        }

        return S_OK;
    }

    HRESULT ImageView_Impl::SetContextMenuItems(
        std::span<const ContextMenuItem> items,
        ContextMenuCallback callback,
        void* userData)
    {
        const HRESULT ready = CheckReady();

        if (FAILED(ready))
        {
            return ready;
        }

        if (items.size() > UI::MenuLayout::MaxCustom || (!items.empty() && !callback))
        {
            return E_INVALIDARG;
        }

        // 전체 검사가 성공해야 기존 메뉴와 콜백을 교체한다.
        UI::MenuLayout layout;
        int next = UI::MenuLayout::BuiltInCount;

        for (const auto& item : items)
        {
            if (!item.m_id || !item.m_label || !*item.m_label)
            {
                return E_INVALIDARG;
            }

            for (int i = UI::MenuLayout::BuiltInCount; i < next; ++i)
            {
                if (layout.m_entries[i].m_id == item.m_id)
                {
                    return E_INVALIDARG;
                }
            }

            auto& entry = layout.m_entries[next++];
            bool hasText = false;

            for (std::size_t i = 0; item.m_label[i]; ++i)
            {
                if (i >= UI::MenuEntry::LabelCapacity - 1 || item.m_label[i] < L' ')
                {
                    return E_INVALIDARG;
                }

                entry.m_label[i] = item.m_label[i];
                hasText |= item.m_label[i] != L' ';
            }

            if (!hasText)
            {
                return E_INVALIDARG;
            }

            entry.m_id = item.m_id;
            entry.m_enabled = item.m_enabled;
            entry.m_visible = true;
        }

        CloseMenu();
        m_menuLayout = layout;
        m_menuCallback = items.empty() ? nullptr : callback;
        m_menuUserData = items.empty() ? nullptr : userData;

        return S_OK;
    }

    // --- ROI 목록 관리 --- //
    HRESULT ImageView_Impl::PostROICommand(RenderCommand::Type type, const ROIInput& input) noexcept
    {
        const HRESULT readyResult = CheckReady();

        if (FAILED(readyResult))
        {
            return readyResult;
        }

        if (type != RenderCommand::Type::AddROI &&
            type != RenderCommand::Type::UpdateROI)
        {
            return E_INVALIDARG;
        }

        try
        {
            RenderCommand command{};
            command.type = type;
            command.m_roiData = std::make_unique<ROIInfo>();

            const HRESULT copyResult = CopyROIInput(input, *command.m_roiData);

            if (FAILED(copyResult))
            {
                return copyResult;
            }

            return PostRenderCommandAndWait(std::move(command));
        }
        catch (const std::bad_alloc&)
        {
            return E_OUTOFMEMORY;
        }
        catch (...)
        {
            return E_FAIL;
        }
    }

    HRESULT ImageView_Impl::AddROI(const ROIInput& input)
    {
        return PostROICommand(RenderCommand::Type::AddROI, input);
    }

    HRESULT ImageView_Impl::UpdateROI(const ROIInput& input)
    {
        return PostROICommand(RenderCommand::Type::UpdateROI, input);
    }

    HRESULT ImageView_Impl::RemoveROI(ROIId id)
    {
        const HRESULT readyResult = CheckReady();

        if (FAILED(readyResult))
        {
            return readyResult;
        }

        if (id == InvalidROIId)
        {
            return E_INVALIDARG;
        }

        RenderCommand command{};
        command.type = RenderCommand::Type::RemoveROI;
        command.m_roiId = id;

        return PostRenderCommandAndWait(std::move(command));
    }

    HRESULT ImageView_Impl::ClearROIs()
    {
        RenderCommand command{};
        command.type = RenderCommand::Type::ClearROIs;

        return PostRenderCommandAndWait(std::move(command));
    }

    HRESULT ImageView_Impl::SetSelectedROI(ROIId id)
    {
        RenderCommand command{};
        command.type = RenderCommand::Type::SetSelectedROI;
        command.m_roiId = id;

        return PostRenderCommandAndWait(std::move(command));
    }

    HRESULT ImageView_Impl::GetSelectedROI(ROIId& id)
    {
        RenderCommand command{};
        command.type = RenderCommand::Type::GetSelectedROI;

        return PostRenderCommandAndWait(std::move(command), &id);
    }

    // --- 카메라 · 애니메이션 --- //
    HRESULT ImageView_Impl::FitImage() noexcept
    {
        RenderCommand command{};
        command.type = RenderCommand::Type::FitImage;

        return PostRenderCommand(std::move(command));
    }

    HRESULT ImageView_Impl::ActualSize() noexcept
    {
        RenderCommand command{};
        command.type = RenderCommand::Type::ActualSize;

        return PostRenderCommand(std::move(command));
    }

    HRESULT ImageView_Impl::ZoomAt(Point2D viewPoint, double factor) noexcept
    {
        const HRESULT result = CheckReady();

        if (FAILED(result))
        {
            return result;
        }

        if (!std::isfinite(viewPoint.m_x) ||
            !std::isfinite(viewPoint.m_y) ||
            !std::isfinite(factor) ||
            factor <= 0.0)
        {
            return E_INVALIDARG;
        }

        RenderCommand command{};
        command.type = RenderCommand::Type::ZoomAt;
        command.viewPoint = viewPoint;
        command.factor = factor;

        return PostRenderCommand(std::move(command));
    }

    HRESULT ImageView_Impl::PanBy(Point2D viewDelta) noexcept
    {
        const HRESULT result = CheckReady();

        if (FAILED(result))
        {
            return result;
        }

        if (!std::isfinite(viewDelta.m_x) ||
            !std::isfinite(viewDelta.m_y))
        {
            return E_INVALIDARG;
        }

        RenderCommand command{};
        command.type = RenderCommand::Type::PanBy;
        command.viewDelta = viewDelta;

        return PostRenderCommand(std::move(command));
    }

    HRESULT ImageView_Impl::SetZoomAnimationEnabled(bool enabled) noexcept
    {
        const HRESULT threadResult = CheckThread();
        if (FAILED(threadResult))
        {
            return threadResult;
        }

        if (m_lifecycleBusy)
        {
            return E_UNEXPECTED;
        }

        if (m_ready)
        {
            RenderCommand command{};
            command.type = RenderCommand::Type::SetZoomAnimationEnabled;
            command.enabled = enabled;

            const HRESULT result = PostRenderCommand(std::move(command));
            if (FAILED(result))
            {
                return result;
            }
        }

        m_zoomAnimationEnabled = enabled;

        return S_OK;
    }

    HRESULT ImageView_Impl::SetPanInertiaEnabled(bool enabled) noexcept
    {
        const HRESULT threadResult = CheckThread();
        if (FAILED(threadResult))
        {
            return threadResult;
        }

        if (m_lifecycleBusy)
        {
            return E_UNEXPECTED;
        }

        if (m_ready)
        {
            RenderCommand command{};
            command.type = RenderCommand::Type::SetPanInertiaEnabled;
            command.enabled = enabled;

            const HRESULT result = PostRenderCommand(std::move(command));
            if (FAILED(result))
            {
                return result;
            }
        }

        m_panInertiaEnabled = enabled;

        return S_OK;
    }

    // --- 렌더 요청 --- //
    HRESULT ImageView_Impl::RequestRender() noexcept
    {
        return QueueRender();
    }

    // --- 호출 규칙 · 상태 검사 --- //
    HRESULT ImageView_Impl::CheckThread() const noexcept
    {
        return GetCurrentThreadId() == m_threadId ? S_OK : RPC_E_WRONG_THREAD;
    }

    HRESULT ImageView_Impl::CheckReady() const noexcept
    {
        const HRESULT result = CheckThread();

        if (FAILED(result))
        {
            return result;
        }

        return m_ready && !m_lifecycleBusy
            ? S_OK
            : E_UNEXPECTED;
    }

    void ImageView_Impl::RecordError(HRESULT result) noexcept
    {
        CancelInteraction();

        // 취소 명령의 결과보다 원래 발생한 오류를 보존한다.
        m_lastResult = result;
    }

    // --- 공유 풀 등록 · 프레임 접수 검사 --- //
    HRESULT ImageView_Impl::CreateTexturePoolRegistration(
        TextureHandleKind kind,
        std::span<const TexturePoolSlot> slots,
        FrameReturnedCallback onFrameReturned,
        std::unique_ptr<TexturePoolRegistration>& registration) noexcept
    {
        if (slots.empty() || onFrameReturned == nullptr)
        {
            return E_INVALIDARG;
        }

        // 슬롯 개수를 32비트 범위로 제한한다.
        if (slots.size() > (std::numeric_limits<std::uint32_t>::max)())
        {
            return E_INVALIDARG;
        }

        for (const auto& slot : slots)
        {
            if (slot.m_sharedHandle == nullptr ||
                slot.m_sharedHandle == INVALID_HANDLE_VALUE)
            {
                return E_INVALIDARG;
            }
        }

        try
        {
            auto candidate = std::make_unique<TexturePoolRegistration>();

            candidate->m_kind = kind;

            if (kind == TextureHandleKind::Legacy)
            {
                // Legacy 핸들은 커널 객체가 아니므로 DuplicateHandle 및 CloseHandle을 호출하지 않는다.
                candidate->m_slots.assign(slots.begin(), slots.end());
                registration = std::move(candidate);

                return S_OK;
            }

            candidate->m_slots.reserve(slots.size());
            candidate->m_handles.reserve(slots.size());

            const HANDLE process = GetCurrentProcess();

            for (const auto& slot : slots)
            {
                HANDLE duplicatedHandle = nullptr;

                if (!DuplicateHandle(
                    process,
                    slot.m_sharedHandle,
                    process,
                    &duplicatedHandle,
                    0,
                    FALSE,
                    DUPLICATE_SAME_ACCESS))
                {
                    return HRESULT_FROM_WIN32(GetLastError());
                }

                UniqueHandle ownedHandle(duplicatedHandle);
                TexturePoolSlot copiedSlot = slot;
                copiedSlot.m_sharedHandle = ownedHandle.get();

                candidate->m_handles.push_back(std::move(ownedHandle));
                candidate->m_slots.push_back(copiedSlot);
            }

            // 모든 슬롯의 복제가 성공했을 때만 출력값을 교체한다.
            registration = std::move(candidate);

            return S_OK;
        }
        catch (const std::bad_alloc&)
        {
            return E_OUTOFMEMORY;
        }
        catch (...)
        {
            return E_FAIL;
        }
    }

    HRESULT ImageView_Impl::ValidateTextureFrameLocked(const SharedFrameId& frame) const noexcept
    {
        if (frame.m_poolGeneration == 0 || frame.m_poolGeneration != m_activePoolGeneration)
        {
            return E_INVALIDARG;
        }

        if (frame.m_slotIndex >= m_slotPendingSequences.size())
        {
            return E_INVALIDARG;
        }

        if (frame.m_sequence == 0 || frame.m_sequence <= m_lastSubmittedSequence)
        {
            return E_INVALIDARG;
        }

        if (m_slotPendingSequences[frame.m_slotIndex] != 0)
        {
            return HRESULT_FROM_WIN32(ERROR_BUSY);
        }

        return S_OK;
    }

    // --- 명령 큐 · 동기 완료 --- //
    HRESULT ImageView_Impl::PostImageCommand(
        RenderCommand::Type type,
        UINT width,
        UINT height,
        UINT stride,
        std::span<const std::uint8_t> pixels) noexcept
    {
        const HRESULT readyResult = CheckReady();
        if (FAILED(readyResult))
        {
            return readyResult;
        }

        UINT bytesPerPixel = 0;

        switch (type)
        {
        case RenderCommand::Type::SetImageBGRA8:
            bytesPerPixel = 4;
            break;

        case RenderCommand::Type::SetImageGray8:
            bytesPerPixel = 1;
            break;

        default:
            return E_INVALIDARG;
        }

        if (width == 0 || height == 0)
        {
            return E_INVALIDARG;
        }

        // CPU 이미지는 타일로 나눈다. 행 크기는 곱셈 전에 검사한다.
        if (width > stride / bytesPerPixel)
        {
            return E_INVALIDARG;
        }

        const std::size_t rowBytes = static_cast<std::size_t>(width) * bytesPerPixel;

        if (stride < rowBytes || pixels.size() < rowBytes)
        {
            return E_INVALIDARG;
        }

        // 마지막 행 뒤의 여백은 필요 없다. 곱셈 전에 버퍼 범위를 검사한다.
        if ((height - 1) > (pixels.size() - rowBytes) / stride)
        {
            return E_INVALIDARG;
        }

        const std::size_t requiredBytes = static_cast<std::size_t>(stride) * (height - 1) + rowBytes;

        try
        {
            RenderCommand command{};
            command.type = type;
            command.width = width;
            command.height = height;
            command.stride = stride;

            const auto source = pixels.first(requiredBytes);
            command.pixels.assign(source.begin(), source.end());

            return PostRenderCommand(std::move(command));
        }
        catch (const std::bad_alloc&)
        {
            return E_OUTOFMEMORY;
        }
        catch (...)
        {
            return E_FAIL;
        }
    }

    HRESULT ImageView_Impl::SetROIEditMode(ROIEditMode mode)
    {
        RenderCommand command{};
        command.type = RenderCommand::Type::SetROIEditMode;
        command.m_mode = mode;
        const HRESULT result = PostRenderCommandAndWait(std::move(command));

        if (SUCCEEDED(result))
        {
            m_editMode = mode;
            ReleaseEditCapture();
        }

        return result;
    }

    HRESULT ImageView_Impl::SetROIChangeCallback(ROIVisitor callback, void* userData)
    {
        RenderCommand command{};
        command.type = RenderCommand::Type::SetROIChangeCallback;
        command.m_visitor = callback;
        command.m_user = userData;

        return PostRenderCommandAndWait(std::move(command));
    }

    HRESULT ImageView_Impl::QueryROI(
        ROIQuery query,
        ROIId id,
        ROIVisitor callback,
        void* userData)
    {
        RenderCommand command{};
        command.type = RenderCommand::Type::QueryROI;
        command.m_query = query;
        command.m_roiId = id;
        command.m_visitor = callback;
        command.m_user = userData;

        return PostRenderCommandAndWait(std::move(command));
    }
}
