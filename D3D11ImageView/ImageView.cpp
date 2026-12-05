#include "ImageView.h"
#include "ImageView_Impl.h"

#include <cstdint>   // for std::uint8_t
#include <memory>    // for std::make_unique, std::unique_ptr
#include <span>      // for std::span
#include <utility>   // for std::move

namespace D3D11ImageView
{
    ImageView::ImageView() 
        : m_impl(std::make_unique<ImageView_Impl>())
    {

    }

    ImageView::~ImageView() noexcept = default;

    HRESULT ImageView::Create(HWND parent, const RECT& bounds)
    {
        return m_impl->Create(parent, bounds);
    }

    HRESULT ImageView::Destroy() noexcept
    {
        return m_impl->Destroy();
    }

    HRESULT ImageView::SetBounds(const RECT& bounds) noexcept
    {
        return m_impl->SetBounds(bounds);
    }

    HWND ImageView::GetWindow() const noexcept
    {
        return m_impl->GetWindow();
    }

    HRESULT ImageView::GetLastResult() const noexcept
    {
        return m_impl->GetLastResult();
    }

    HRESULT ImageView::SetImageTexture(ID3D11Texture2D* texture)
    {
        return m_impl->SetImageTexture(texture);
    }

    HRESULT ImageView::SetImageSharedTexture(HANDLE sharedHandle, UINT64 acquireKey, UINT64 releaseKey)
    {
        return m_impl->SetImageSharedTexture(sharedHandle, acquireKey, releaseKey);
    }

    HRESULT ImageView::SetImageBGRA8(UINT width, UINT height, UINT stride, std::span<const std::uint8_t> pixels)
    {
        return m_impl->SetImageBGRA8(width, height, stride, pixels);
    }

    HRESULT ImageView::SetImageGray8(UINT width, UINT height, UINT stride, std::span<const std::uint8_t> pixels)
    {
        return m_impl->SetImageGray8(width, height, stride, pixels);
    }

    HRESULT ImageView::ClearImage() noexcept
    {
        return m_impl->ClearImage();
    }

    HRESULT ImageView::AddLayer(std::unique_ptr<Layer> layer)
    {
        return m_impl->AddLayer(std::move(layer));
    }

    HRESULT ImageView::SetImageVisible(bool visible) noexcept
    {
        return m_impl->SetImageVisible(visible);
    }

    HRESULT ImageView::FitImage() noexcept
    {
        return m_impl->FitImage();
    }

    HRESULT ImageView::ActualSize() noexcept
    {
        return m_impl->ActualSize();
    }

    HRESULT ImageView::ZoomAt(Point2D viewPoint, double factor) noexcept
    {
        return m_impl->ZoomAt(viewPoint, factor);
    }

    HRESULT ImageView::PanBy(Point2D viewDelta) noexcept
    {
        return m_impl->PanBy(viewDelta);
    }

    HRESULT ImageView::SetZoomAnimationEnabled(bool enabled) noexcept
    {
        return m_impl->SetZoomAnimationEnabled(enabled);
    }

    HRESULT ImageView::SetPanInertiaEnabled(bool enabled) noexcept
    {
        return m_impl->SetPanInertiaEnabled(enabled);
    }

    HRESULT ImageView::RequestRender() noexcept
    {
        return m_impl->RequestRender();
    }

}
