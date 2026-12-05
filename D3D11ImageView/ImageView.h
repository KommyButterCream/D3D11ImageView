#pragma once

#include <d3d11.h> // for ID3D11Texture2D

#include "Camera.h"
#include "Export.h"
#include "Layer.h"

#include <cstdint> // for std::uint8_t
#include <memory>  // for std::unique_ptr
#include <span>    // for std::span

namespace D3D11ImageView
{
    class ImageView_Impl;

    // 부모와 같은 UI 스레드에서 생성·호출·파괴한다. 부모의 메시지 루프는 호스트가 소유한다.
    class ImageView
    {
    public:
        D3D11IMAGEVIEW_API ImageView();
        D3D11IMAGEVIEW_API ~ImageView() noexcept;

        ImageView(const ImageView&) = delete;
        ImageView& operator=(const ImageView&) = delete;
        ImageView(ImageView&&) = delete;
        ImageView& operator=(ImageView&&) = delete;

        // bounds는 부모 클라이언트 좌표다. 렌더 스레드의 초기화 결과까지 기다린다.
        // 부모 파괴 시에도 렌더 스레드 종료와 GPU 자원 정리를 완료한다.
        [[nodiscard]] D3D11IMAGEVIEW_API HRESULT Create(HWND parent, const RECT& bounds);
        D3D11IMAGEVIEW_API HRESULT Destroy() noexcept;
        D3D11IMAGEVIEW_API HRESULT SetBounds(const RECT& bounds) noexcept;
        [[nodiscard]] D3D11IMAGEVIEW_API HWND GetWindow() const noexcept;
        // UI 스레드에서 조회한다. 렌더 오류 후에는 Destroy/Create로 재생성한다.
        [[nodiscard]] D3D11IMAGEVIEW_API HRESULT GetLastResult() const noexcept;

        // 같은 장치에서 생성한, 내용을 변경하지 않는 텍스처를 접수한다.
        // 반환 전에 COM 참조를 확보한다. S_OK는 GPU 복사 완료가 아닌 명령 접수다.
        D3D11IMAGEVIEW_API HRESULT SetImageTexture(ID3D11Texture2D* texture);

        // NT 공유 핸들을 접수하며, 반환 전에 DLL 소유 핸들을 복제한다.
        // 원본 재사용은 함수 반환이 아닌 keyed mutex의 접근 권한 획득으로 결정한다.
        D3D11IMAGEVIEW_API HRESULT SetImageSharedTexture(HANDLE sharedHandle, UINT64 acquireKey, UINT64 releaseKey);

        // 이미지 데이터는 반환 전에 복사한다. S_OK는 실행 완료가 아닌 명령 접수다.
        // GPU 작업 실패는 GetLastResult로 확인하며, 종료 시 미실행 명령은 취소된다.
        D3D11IMAGEVIEW_API HRESULT SetImageBGRA8(UINT width, UINT height, UINT stride, std::span<const std::uint8_t> pixels);
        D3D11IMAGEVIEW_API HRESULT SetImageGray8(UINT width, UINT height, UINT stride, std::span<const std::uint8_t> pixels);
        D3D11IMAGEVIEW_API HRESULT ClearImage() noexcept;
        // 접수된 레이어의 콜백·파괴는 렌더 스레드에서 수행한다. 접수 거부 시에는 호출 스레드에서 파괴될 수 있다.
        [[nodiscard]] D3D11IMAGEVIEW_API HRESULT AddLayer(std::unique_ptr<Layer> layer);
        D3D11IMAGEVIEW_API HRESULT SetImageVisible(bool visible) noexcept;
        D3D11IMAGEVIEW_API HRESULT FitImage() noexcept;
        D3D11IMAGEVIEW_API HRESULT ActualSize() noexcept;
        D3D11IMAGEVIEW_API HRESULT ZoomAt(Point2D viewPoint, double factor) noexcept;
        D3D11IMAGEVIEW_API HRESULT PanBy(Point2D viewDelta) noexcept;
        D3D11IMAGEVIEW_API HRESULT SetZoomAnimationEnabled(bool enabled) noexcept;
        D3D11IMAGEVIEW_API HRESULT SetPanInertiaEnabled(bool enabled) noexcept;

        // 외부 공유 데이터를 자체 동기화로 갱신한 뒤 요청한다. 레이어는 Engine이 소유한다.
        // 등록한 레이어/COM 자원에 UI에서 직접 접근하지 않는다. 오류 상태를 초기화하지 않는다.
        D3D11IMAGEVIEW_API HRESULT RequestRender() noexcept;

    private:
        std::unique_ptr<ImageView_Impl> m_impl;
    };
}
