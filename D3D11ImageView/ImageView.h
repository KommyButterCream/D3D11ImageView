#pragma once

// --- 프로젝트 헤더 --- //
#include "Camera.h"
#include "Export.h"
#include "Layer.h"
#include "ROITypes.h"
#include "TexturePoolTypes.h"

// --- Windows · Direct3D --- //
#include <d3d11.h> // for ID3D11Texture2D

// --- 표준 라이브러리 --- //
#include <cstdint> // for std::uint8_t, std::uint64_t
#include <memory>  // for std::unique_ptr
#include <new>     // for std::bad_alloc
#include <span>    // for std::span
#include <utility> // for std::move
#include <vector>  // for std::vector

namespace D3D11ImageView
{
    class ImageView_Impl;

    enum class ImageFileOperation
    {
        Open,
        Save
    };
    using ImageFileCallback = void (*)(void* userData, ImageFileOperation operation, HRESULT result) noexcept;

    struct ContextMenuItem
    {
        UINT m_id;
        const wchar_t* m_label;
        bool m_enabled = true;
    };

    using ContextMenuCallback = void (*)(void* userData, UINT id) noexcept;

    using RenderErrorCallback = void (*)(void* userData, HRESULT result) noexcept;

    // 공유 풀 API 외에는 부모와 같은 UI 스레드에서 호출한다.
    // 객체 삭제 및 재생성 전에는 외부 작업 스레드의 사용을 끝낸다.
    // 콜백 안에서 객체를 삭제하지 않는다. 렌더 콜백에서는 동기 API와 UI 대기를 피한다.
    // UI 작업이 필요하면 필요한 값을 복사하고 PostMessage 등으로 전달한다.
    class ImageView
    {
    public:
        // --- 생성 · 소멸 --- //
        D3D11IMAGEVIEW_API ImageView();
        D3D11IMAGEVIEW_API ~ImageView() noexcept;

        ImageView(const ImageView&) = delete;
        ImageView& operator=(const ImageView&) = delete;
        ImageView(ImageView&&) = delete;
        ImageView& operator=(ImageView&&) = delete;

        // --- 윈도우 · 상태 조회 --- //
        // bounds는 부모 클라이언트 좌표다. 렌더 스레드의 초기화 결과까지 기다린다.
        // 부모 파괴 시에도 렌더 스레드 종료와 GPU 자원 정리를 완료한다.
        [[nodiscard]] D3D11IMAGEVIEW_API HRESULT Create(HWND parent, const RECT& bounds);
        // 기본 마우스·키보드 조작 없이 표시한다. FitImage 등 명시적인 명령은 유지한다.
        [[nodiscard]] D3D11IMAGEVIEW_API HRESULT CreateDisplayOnly(HWND parent, const RECT& bounds);
        D3D11IMAGEVIEW_API HRESULT Destroy() noexcept;
        D3D11IMAGEVIEW_API HRESULT SetBounds(const RECT& bounds) noexcept;
        [[nodiscard]] D3D11IMAGEVIEW_API HWND GetWindow() const noexcept;
        // UI 스레드에서 조회한다. 렌더 오류 후에는 Destroy/Create로 재생성한다.
        [[nodiscard]] D3D11IMAGEVIEW_API HRESULT GetLastResult() const noexcept;
        // 복구 가능한 비동기 명령의 마지막 실패만 반환하고 S_OK로 초기화한다.
        // 명령 완료를 기다리지 않으며 동기 명령의 오류는 호출자에게 직접 전달한다.
        [[nodiscard]] D3D11IMAGEVIEW_API HRESULT ConsumeLastCommandError() noexcept;
        // 객체 수명 동안 새 공유 풀 영상으로 Present에 성공한 횟수다. 같은 영상의 재출력은 제외한다.
        [[nodiscard]] D3D11IMAGEVIEW_API std::uint64_t GetPresentedFrameCount() const noexcept;

        // Create 전에 등록하며 nullptr로 해제한다. Destroy 후 재생성할 때는 다시 등록한다.
        // 렌더 루프가 오류로 종료되면 렌더 스레드에서 한 번 호출한다.
        // userData는 Destroy 완료까지 유지하고 콜백에서는 대기 없이 오류만 전달한다.
        [[nodiscard]] D3D11IMAGEVIEW_API HRESULT SetRenderErrorCallback(
            RenderErrorCallback callback,
            void* userData) noexcept;

        // --- 단일 이미지 입력 --- //
        // 같은 장치에서 생성한, 내용을 변경하지 않는 텍스처를 접수한다.
        // 반환 전에 COM 참조를 확보한다. S_OK는 GPU 복사 완료가 아닌 명령 접수다.
        // 장치·형식 불일치는 ConsumeLastCommandError로 확인한다.
        D3D11IMAGEVIEW_API HRESULT SetImageTexture(ID3D11Texture2D* texture);

        // NT 공유 핸들을 접수하며, 반환 전에 DLL 소유 핸들을 복제한다.
        // 원본 재사용은 함수 반환이 아닌 keyed mutex의 접근 권한 획득으로 결정한다.
        // 열기·동기화 실패는 ConsumeLastCommandError로 확인한다. 키 반환이 불확실하면 리소스를 교체한다.
        D3D11IMAGEVIEW_API HRESULT SetImageSharedTexture(HANDLE sharedHandle, UINT64 acquireKey, UINT64 releaseKey);

        // CPU 축소본 보관 예산이다. 원본과 작업 중인 버퍼는 제외하고 표시 중인 단계는 보호한다.
        // Create 전에도 설정 가능하다. 실행 중에는 명령 접수 후 다음 렌더링에서 반영한다.
        // 0은 보호 대상만 남기는 고정 예산이다. 자동 모드는 이미지별 256~1152 MiB다.
        [[nodiscard]] D3D11IMAGEVIEW_API HRESULT SetCpuLodBudgetBytes(std::uint64_t bytes) noexcept;
        [[nodiscard]] D3D11IMAGEVIEW_API HRESULT ResetCpuLodBudget() noexcept;

        // 이미지 데이터는 반환 전에 복사한다. S_OK는 실행 완료가 아닌 명령 접수다.
        // 복구 가능한 명령 실패는 ConsumeLastCommandError, 렌더 중단은 GetLastResult로 확인한다.
        // 종료 시 미실행 명령은 취소된다.
        D3D11IMAGEVIEW_API HRESULT SetImageBGRA8(
            UINT width,
            UINT height,
            UINT stride,
            std::span<const std::uint8_t> pixels);
        D3D11IMAGEVIEW_API HRESULT SetImageGray8(
            UINT width,
            UINT height,
            UINT stride,
            std::span<const std::uint8_t> pixels);
        D3D11IMAGEVIEW_API HRESULT ClearImage() noexcept;

        // --- 공유 텍스처 풀 --- //
        // UI 또는 제어 스레드에서 호출한다.
        // 렌더 스레드의 등록 완료까지 기다리며 성공 시 세대 번호를 반환한다.
        // 슬롯 정보와 NT 공유 핸들은 호출 중에만 빌린다.
        // 등록과 해제는 동시에 진행할 수 없다.
        // 반환 콜백과 userData는 풀 해제 완료까지 유효해야 한다.
        [[nodiscard]] D3D11IMAGEVIEW_API HRESULT RegisterTexturePool(
            std::span<const TexturePoolSlot> slots,
            FrameReturnedCallback onFrameReturned,
            void* userData,
            std::uint64_t& poolGeneration);

        // Legacy 공유 풀도 등록 및 반납 규칙은 동일하다. 키는 생산자와 맞춘다.
        // 원본 텍스처를 등록 완료까지 유지한다. 핸들을 복제하거나 닫지 않는다.
        [[nodiscard]] D3D11IMAGEVIEW_API HRESULT RegisterLegacyTexturePool(
            std::span<const TexturePoolSlot> slots,
            FrameReturnedCallback onFrameReturned,
            void* userData,
            std::uint64_t& poolGeneration);

        // UI 또는 프레임 생산 스레드에서 호출할 수 있다.
        // S_OK는 명령 접수를 의미하며 반환 콜백을 정확히 한 번 호출한다.
        // 접수 실패 시에는 반환 콜백을 호출하지 않는다.
        // 반환 콜백은 렌더 스레드에서 함수 반환보다 먼저 실행될 수 있다.
        // 연속된 동일 풀 프레임은 최신 것만 복사하고 이전 것은 Dropped로 반환한다.
        // Failed 슬롯은 재등록 전까지 제출할 수 없다. WAIT_ABANDONED는 공유 리소스 재생성이 필요하다.
        // 키 반환 실패 시 풀 전체의 새 제출을 거절한다. 제어 스레드에서 해제 후 새 풀을 등록한다.
        [[nodiscard]] D3D11IMAGEVIEW_API HRESULT SubmitTextureFrame(const SharedFrameId& frame);

        // UI 또는 제어 스레드에서 호출한다.
        // 해제 시작부터 신규 프레임 접수를 차단한다.
        // 성공 반환 시 해당 풀의 모든 프레임 반환 콜백이 완료된다.
        // 렌더 스레드와 프레임 반환 콜백에서는 호출하지 않는다.
        [[nodiscard]] D3D11IMAGEVIEW_API HRESULT UnregisterTexturePool(std::uint64_t poolGeneration);

        // 풀 해제 실패 시 제어 스레드에서만 호출한다. 렌더 콜백 종료까지 기다리며 HWND는 유지한다.
        // UI·렌더 스레드의 호출은 무시한다. Create/Destroy와 동시에 호출하지 않는다.
        D3D11IMAGEVIEW_API void AbortRendering(HRESULT failure) noexcept;

        // --- 레이어 · 표시 --- //
        // 접수된 레이어의 콜백·파괴는 렌더 스레드에서 수행한다. 접수 거부 시에는 호출 스레드에서 파괴될 수 있다.
        // 장치 손실을 제외한 초기화 실패는 해당 레이어만 거절하고 ConsumeLastCommandError에 기록한다.
        [[nodiscard]] D3D11IMAGEVIEW_API HRESULT AddLayer(std::unique_ptr<Layer> layer);
        D3D11IMAGEVIEW_API HRESULT SetImageVisible(bool visible) noexcept;

        // --- 이미지 파일 --- //
        // UI 스레드에서 호출한다. S_OK는 접수, S_FALSE는 대화상자 취소다.
        // userData는 콜백 교체·해제 또는 창 파괴까지 유지한다.
        // 완료 콜백은 UI 스레드에서 실행한다. 창 파괴 시 작업을 중단하고 콜백을 생략한다.
        [[nodiscard]] D3D11IMAGEVIEW_API HRESULT OpenImage(const wchar_t* path);
        [[nodiscard]] D3D11IMAGEVIEW_API HRESULT SaveImage(const wchar_t* path);
        [[nodiscard]] D3D11IMAGEVIEW_API HRESULT ShowOpenImageDialog();
        [[nodiscard]] D3D11IMAGEVIEW_API HRESULT ShowSaveImageDialog();
        [[nodiscard]] D3D11IMAGEVIEW_API bool IsFileOperationRunning() const noexcept;
        [[nodiscard]] D3D11IMAGEVIEW_API HRESULT GetLastFileResult() const noexcept;
        [[nodiscard]] D3D11IMAGEVIEW_API HRESULT SetImageDecodeLimit(std::uint64_t bytes);
        [[nodiscard]] D3D11IMAGEVIEW_API HRESULT SetImageFileCallback(ImageFileCallback callback, void* userData);

        // --- 십자선 --- //
        [[nodiscard]] D3D11IMAGEVIEW_API HRESULT SetCrosshairEnabled(bool enabled);
        [[nodiscard]] D3D11IMAGEVIEW_API HRESULT SetCrosshairColor(D2D1_COLOR_F color);
        [[nodiscard]] D3D11IMAGEVIEW_API bool IsCrosshairEnabled() const noexcept;

        // --- 컨텍스트 메뉴 --- //
        [[nodiscard]] D3D11IMAGEVIEW_API HRESULT SetContextMenuEnabled(bool enabled);

        // 기본 항목 뒤에 최대 8개를 등록한다. 빈 목록은 등록 해제다.
        // ID는 0이 아닌 고유값, 이름은 UTF-16 63자까지 복사한다.
        // 콜백은 UI 스레드에서 실행된다. userData는 교체·해제 또는 창 파괴까지 유지한다.
        [[nodiscard]] D3D11IMAGEVIEW_API HRESULT SetContextMenuItems(
            std::span<const ContextMenuItem> items,
            ContextMenuCallback callback = nullptr,
            void* userData = nullptr);

        // --- ROI 목록 관리 --- //
        // 입력은 반환 전에 DLL 소유 데이터로 복사한다.
        // 렌더 스레드의 처리 결과까지 기다리며 화면 표시 완료를 뜻하지 않는다.
        [[nodiscard]] D3D11IMAGEVIEW_API HRESULT AddROI(const ROIInput& input);
        [[nodiscard]] D3D11IMAGEVIEW_API HRESULT UpdateROI(const ROIInput& input);
        [[nodiscard]] D3D11IMAGEVIEW_API HRESULT RemoveROI(ROIId id);
        [[nodiscard]] D3D11IMAGEVIEW_API HRESULT ClearROIs();
        [[nodiscard]] D3D11IMAGEVIEW_API HRESULT SetSelectedROI(ROIId id);
        [[nodiscard]] D3D11IMAGEVIEW_API HRESULT GetSelectedROI(ROIId& id);

        // 편집은 기본적으로 꺼져 있다. 외부에서 목록을 변경하면 진행 중인 드래그를 취소한다.
        [[nodiscard]] D3D11IMAGEVIEW_API HRESULT SetROIEditMode(ROIEditMode mode);

        // 렌더 스레드에서 대화형 편집 결과만 알린다. 외부 API로 변경한 내용은 통지하지 않는다.
        // userData는 콜백 교체·해제 성공 또는 렌더 스레드 종료까지 유지한다.
        [[nodiscard]] D3D11IMAGEVIEW_API HRESULT SetROIChangeCallback(ROIVisitor callback, void* userData);

        // 세 조회 함수는 렌더 스레드에서 Snapshot을 전달하며 반환 후 콜백과 userData를 보관하지 않는다.
        // ROI와 꼭짓점은 각 콜백 안에서만 유효하다. 보관하려면 값을 복사한다.
        [[nodiscard]] D3D11IMAGEVIEW_API HRESULT ReadROI(ROIId id, ROIVisitor callback, void* userData);
        [[nodiscard]] D3D11IMAGEVIEW_API HRESULT ReadSelectedROI(ROIVisitor callback, void* userData);
        [[nodiscard]] D3D11IMAGEVIEW_API HRESULT ReadAllROIs(ROIVisitor callback, void* userData);

        HRESULT GetSelectedROIId(ROIId& id)
        {
            return GetSelectedROI(id);
        }

        // 조회 성공 시에만 출력값을 교체한다. 선택이 없으면 S_FALSE를 반환한다.
        HRESULT GetROI(ROIId id, ROIInfo& output)
        {
            Snapshot copy;
            const HRESULT hr = ReadROI(id, Snapshot::Receive, &copy);

            return copy.Take(hr, output);
        }

        HRESULT GetSelectedROI(ROIInfo& output)
        {
            Snapshot copy;
            const HRESULT hr = ReadSelectedROI(Snapshot::Receive, &copy);

            return copy.Take(hr, output);
        }

        HRESULT GetROIs(std::vector<ROIInfo>& output)
        {
            Snapshot copy;
            const HRESULT hr = ReadAllROIs(Snapshot::Receive, &copy);

            if (hr != S_OK || FAILED(copy.m_result))
            {
                return hr != S_OK ? hr : copy.m_result;
            }

            output = std::move(copy.m_items);

            return S_OK;
        }

        // --- 카메라 · 애니메이션 --- //
        D3D11IMAGEVIEW_API HRESULT FitImage() noexcept;
        D3D11IMAGEVIEW_API HRESULT ActualSize() noexcept;
        D3D11IMAGEVIEW_API HRESULT ZoomAt(Point2D viewPoint, double factor) noexcept;
        D3D11IMAGEVIEW_API HRESULT PanBy(Point2D viewDelta) noexcept;
        D3D11IMAGEVIEW_API HRESULT SetZoomAnimationEnabled(bool enabled) noexcept;
        D3D11IMAGEVIEW_API HRESULT SetPanInertiaEnabled(bool enabled) noexcept;

        // --- 렌더 요청 --- //
        // 외부 공유 데이터를 자체 동기화로 갱신한 뒤 요청한다. 접수된 레이어는 DLL이 소유한다.
        // 등록한 레이어/COM 자원에 UI에서 직접 접근하지 않는다. 오류 상태를 초기화하지 않는다.
        D3D11IMAGEVIEW_API HRESULT RequestRender() noexcept;

    private:
        // --- ROI 조회 결과 복사 --- //
        // 호출자 모듈에서 복사하고 동기 조회가 성공한 뒤에만 결과를 넘긴다.
        struct Snapshot
        {
            std::vector<ROIInfo> m_items;
            HRESULT m_result = S_OK;

            HRESULT Take(HRESULT hr, ROIInfo& output)
            {
                if (hr != S_OK || FAILED(m_result))
                {
                    return hr != S_OK ? hr : m_result;
                }

                output = std::move(m_items.front());

                return S_OK;
            }

            static void Receive(ROIChange, const ROIInput& input, void* user) noexcept
            {
                auto& copy = *static_cast<Snapshot*>(user);

                if (FAILED(copy.m_result))
                {
                    return;
                }

                try
                {
                    copy.m_items.push_back(ROIInfo::Copy(input));
                }
                catch (const std::bad_alloc&)
                {
                    copy.m_result = E_OUTOFMEMORY;
                }
                catch (...)
                {
                    copy.m_result = E_FAIL;
                }
            }
        };

        // --- 구현 객체 소유 --- //
        std::unique_ptr<ImageView_Impl> m_impl;
    };
}
