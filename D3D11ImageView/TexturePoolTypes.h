#pragma once

#include <Windows.h> // for HANDLE, HRESULT, E_PENDING

#include <cstdint> // for std::uint32_t, std::uint64_t

namespace D3D11ImageView
{
    enum class TextureHandleKind
    {
        Nt,
        Legacy
    };

    struct TexturePoolSlot
    {
        // 등록 호출 동안 유효해야 하는 호출자 소유 공유 핸들. 등록 메서드에 맞는 형식을 사용한다.
        HANDLE m_sharedHandle = nullptr;

        // DLL 이 원본을 읽기 위해 획득할 Key
        std::uint64_t m_acquireKey = 1;

        // DLL 이 처리를 마친 뒤 생산자에게 넘길 Key
        std::uint64_t m_releaseKey = 0;
    };

    struct SharedFrameId
    {
        // 0 은 유효하지 않은 세대 번호
        std::uint64_t m_poolGeneration = 0;

        // 풀에 등록한 순서, 0 부터 시작
        std::uint32_t m_slotIndex = 0;

        // 풀 전체에서 증가하는 프레임 순번, 0은 사용 하지 않음
        std::uint64_t m_sequence = 0;
    };

    enum class FrameReturnReason
    {
        Copied,   // 복사 명령 제출 후 공유 접근 권한을 반환했다. 화면 표시 완료는 아니다.
        Dropped,  // 최신 프레임으로 교체되어 복사를 생략하고 공유 접근 권한을 반환했다.
        Canceled, // 풀 교체·해제·종료로 취소하고 공유 접근 권한을 반환했다.
        Failed    // 처리 또는 동기화에 실패했다. 원본 슬롯의 재사용을 보장하지 않는다.
    };

    struct FrameReturnInfo
    {
        SharedFrameId m_frame;

        // Failed는 해당 슬롯을 다시 쓰지 말고 m_result로 원인을 확인한다.
        // 시간 초과는 ERROR_TIMEOUT, 공유 잠금 손상은 ERROR_ABANDONED_WAIT_0의 HRESULT다.
        FrameReturnReason m_reason = FrameReturnReason::Failed;
        HRESULT m_result = E_PENDING;
    };

    // 렌더 스레드에서 내부 잠금 없이 호출, info 는 호출 중에만 유효
    using FrameReturnedCallback = void (*)(void* userData, const FrameReturnInfo& info) noexcept;
}
