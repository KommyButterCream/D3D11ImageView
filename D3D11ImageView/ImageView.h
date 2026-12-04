#pragma once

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

        // bounds는 부모 클라이언트 좌표다. 부모 파괴 시 자식과 GPU 자원도 정리된다.
        [[nodiscard]] D3D11IMAGEVIEW_API HRESULT Create(HWND parent, const RECT& bounds);
        D3D11IMAGEVIEW_API HRESULT Destroy() noexcept;
        D3D11IMAGEVIEW_API HRESULT SetBounds(const RECT& bounds) noexcept;
        [[nodiscard]] D3D11IMAGEVIEW_API HWND GetWindow() const noexcept;
        [[nodiscard]] D3D11IMAGEVIEW_API HRESULT GetLastResult() const noexcept;

        // 데이터·레이어 변경은 내부적으로 다시 그리기를 요청한다.
        D3D11IMAGEVIEW_API HRESULT SetImageBGRA8(UINT width, UINT height, UINT stride, std::span<const std::uint8_t> pixels);
        D3D11IMAGEVIEW_API HRESULT SetImageGray8(UINT width, UINT height, UINT stride, std::span<const std::uint8_t> pixels);
        D3D11IMAGEVIEW_API HRESULT ClearImage() noexcept;
        [[nodiscard]] D3D11IMAGEVIEW_API HRESULT AddLayer(std::unique_ptr<Layer> layer);
        D3D11IMAGEVIEW_API HRESULT SetImageVisible(bool visible) noexcept;
        D3D11IMAGEVIEW_API HRESULT FitImage() noexcept;
        D3D11IMAGEVIEW_API HRESULT ActualSize() noexcept;
        D3D11IMAGEVIEW_API HRESULT ZoomAt(Point2D viewPoint, double factor) noexcept;
        D3D11IMAGEVIEW_API HRESULT PanBy(Point2D viewDelta) noexcept;
        D3D11IMAGEVIEW_API HRESULT SetZoomAnimationEnabled(bool enabled) noexcept;
        D3D11IMAGEVIEW_API HRESULT SetPanInertiaEnabled(bool enabled) noexcept;

        // 외부에서 소유한 레이어 데이터를 변경한 뒤 호출한다. 렌더링 오류 재시도에도 사용한다.
        D3D11IMAGEVIEW_API HRESULT RequestRender() noexcept;

    private:
        std::unique_ptr<ImageView_Impl> m_impl;
    };
}
