#include "ImageView.h"

#include "ImageView_Impl.h"

#include <cstdint>  // for std::uint8_t, std::uint64_t
#include <memory>   // for std::make_unique, std::unique_ptr
#include <optional> // for std::nullopt
#include <span>     // for std::span
#include <utility>  // for std::move

namespace D3D11ImageView
{
	// --- 생성 · 소멸 --- //
	ImageView::ImageView()
	    : m_impl(std::make_unique<ImageView_Impl>())
	{
	}

	ImageView::~ImageView() noexcept = default;

	// --- 윈도우 · 상태 조회 --- //
	HRESULT ImageView::Create(HWND parent, const RECT& bounds)
	{
		return m_impl->Create(parent, bounds, true);
	}

	HRESULT ImageView::CreateDisplayOnly(HWND parent, const RECT& bounds)
	{
		return m_impl->Create(parent, bounds, false);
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

	HRESULT ImageView::ConsumeLastCommandError() noexcept
	{
		return m_impl->ConsumeLastCommandError();
	}

	std::uint64_t ImageView::GetPresentedFrameCount() const noexcept
	{
		return m_impl->GetPresentedFrameCount();
	}

	HRESULT ImageView::SetRenderErrorCallback(RenderErrorCallback callback, void* userData) noexcept
	{
		return m_impl->SetRenderErrorCallback(callback, userData);
	}

	// --- 단일 이미지 입력 --- //
	HRESULT ImageView::SetImageTexture(ID3D11Texture2D* texture)
	{
		return m_impl->SetImageTexture(texture);
	}

	HRESULT ImageView::SetImageSharedTexture(HANDLE sharedHandle, UINT64 acquireKey, UINT64 releaseKey)
	{
		return m_impl->SetImageSharedTexture(sharedHandle, acquireKey, releaseKey);
	}

	HRESULT ImageView::SetImageUploadMode(ImageUploadMode mode) noexcept
	{
		return m_impl->SetImageUploadMode(mode);
	}

	HRESULT ImageView::SetCpuLodBudgetBytes(std::uint64_t bytes) noexcept
	{
		return m_impl->SetCpuLodBudgetBytes(bytes);
	}

	HRESULT ImageView::ResetCpuLodBudget() noexcept
	{
		return m_impl->SetCpuLodBudgetBytes(std::nullopt);
	}

	HRESULT ImageView::SetImageBGRA8(UINT width, UINT height, UINT stride, std::span<const std::uint8_t> pixels)
	{
		return m_impl->SetImageBGRA8(width, height, stride, pixels);
	}

	HRESULT ImageView::SetImageGray8(UINT width, UINT height, UINT stride, std::span<const std::uint8_t> pixels)
	{
		return m_impl->SetImageGray8(width, height, stride, pixels);
	}

	HRESULT ImageView::SetImageFrame(const ImageDataView& image, std::uint64_t frameId, const ImageDataView* overlay)
	{
		return m_impl->SetImageFrame(image, frameId, overlay);
	}

	HRESULT ImageView::ClearImage() noexcept
	{
		return m_impl->ClearImage();
	}

	HRESULT ImageView::SetOverlay(const ImageDataView& overlay)
	{
		return m_impl->SetOverlay(overlay);
	}

	HRESULT ImageView::SetImageWithOverlay(const ImageDataView& image, const ImageDataView& overlay)
	{
		return SetImageFrame(image, 0, &overlay);
	}

	HRESULT ImageView::SetOverlayColorMap(std::span<const D2D1_COLOR_F> colors)
	{
		return m_impl->SetOverlayColorMap(colors);
	}

	HRESULT ImageView::SetOverlayOptions(const OverlayOptions& options)
	{
		return m_impl->SetOverlayOptions(options);
	}

	HRESULT ImageView::SetOverlayVisible(bool visible) noexcept
	{
		return m_impl->SetOverlayVisible(visible);
	}

	HRESULT ImageView::ClearOverlay() noexcept
	{
		return m_impl->ClearOverlay();
	}

	// --- 공유 텍스처 풀 --- //
	HRESULT ImageView::RegisterTexturePool(
	    std::span<const TexturePoolSlot> slots,
	    FrameReturnedCallback onFrameReturned,
	    void* userData,
	    std::uint64_t& poolGeneration)
	{
		return m_impl->RegisterTexturePool(TextureHandleKind::Nt, slots, onFrameReturned, userData, poolGeneration);
	}

	HRESULT ImageView::RegisterLegacyTexturePool(
	    std::span<const TexturePoolSlot> slots,
	    FrameReturnedCallback onFrameReturned,
	    void* userData,
	    std::uint64_t& poolGeneration)
	{
		return m_impl->RegisterTexturePool(TextureHandleKind::Legacy, slots, onFrameReturned, userData, poolGeneration);
	}

	HRESULT ImageView::SubmitTextureFrame(const SharedFrameId& frame)
	{
		return m_impl->SubmitTextureFrame(frame);
	}

	HRESULT ImageView::UnregisterTexturePool(std::uint64_t poolGeneration)
	{
		return m_impl->UnregisterTexturePool(poolGeneration);
	}

	void ImageView::AbortRendering(HRESULT failure) noexcept
	{
		m_impl->AbortRendering(failure);
	}

	// --- 레이어 · 표시 --- //
	HRESULT ImageView::AddLayer(std::unique_ptr<Layer> layer)
	{
		return m_impl->AddLayer(std::move(layer));
	}

	HRESULT ImageView::SetImageVisible(bool visible) noexcept
	{
		return m_impl->SetImageVisible(visible);
	}

	// --- 이미지 파일 --- //
	HRESULT ImageView::OpenImage(const wchar_t* path)
	{
		return m_impl->OpenImage(path);
	}

	HRESULT ImageView::SaveImage(const wchar_t* path)
	{
		return m_impl->SaveImage(path);
	}

	HRESULT ImageView::ShowOpenImageDialog()
	{
		return m_impl->ShowOpenImageDialog();
	}

	HRESULT ImageView::ShowSaveImageDialog()
	{
		return m_impl->ShowSaveImageDialog();
	}

	bool ImageView::IsFileOperationRunning() const noexcept
	{
		return m_impl->IsFileOperationRunning();
	}

	HRESULT ImageView::GetLastFileResult() const noexcept
	{
		return m_impl->GetLastFileResult();
	}

	HRESULT ImageView::SetImageDecodeLimit(std::uint64_t bytes)
	{
		return m_impl->SetImageDecodeLimit(bytes);
	}

	HRESULT ImageView::SetImageFileCallback(ImageFileCallback callback, void* userData)
	{
		return m_impl->SetImageFileCallback(callback, userData);
	}

	// --- 십자선 --- //
	HRESULT ImageView::SetCrosshairEnabled(bool enabled)
	{
		return m_impl->SetCrosshairEnabled(enabled);
	}

	HRESULT ImageView::SetCrosshairColor(D2D1_COLOR_F color)
	{
		return m_impl->SetCrosshairColor(color);
	}

	bool ImageView::IsCrosshairEnabled() const noexcept
	{
		return m_impl->IsCrosshairEnabled();
	}

	// --- 컨텍스트 메뉴 --- //
	HRESULT ImageView::SetContextMenuEnabled(bool enabled)
	{
		return m_impl->SetContextMenuEnabled(enabled);
	}

	HRESULT ImageView::SetContextMenuItems(
	    std::span<const ContextMenuItem> items,
	    ContextMenuCallback callback,
	    void* userData)
	{
		return m_impl->SetContextMenuItems(items, callback, userData);
	}

	// --- ROI 목록 관리 --- //
	HRESULT ImageView::AddROI(const ROIInput& input)
	{
		return m_impl->AddROI(input);
	}

	HRESULT ImageView::UpdateROI(const ROIInput& input)
	{
		return m_impl->UpdateROI(input);
	}

	HRESULT ImageView::RemoveROI(ROIId id)
	{
		return m_impl->RemoveROI(id);
	}

	HRESULT ImageView::ClearROIs()
	{
		return m_impl->ClearROIs();
	}

	HRESULT ImageView::SetSelectedROI(ROIId id)
	{
		return m_impl->SetSelectedROI(id);
	}

	HRESULT ImageView::GetSelectedROI(ROIId& id)
	{
		return m_impl->GetSelectedROI(id);
	}

	HRESULT ImageView::SetROIEditMode(ROIEditMode mode)
	{
		return m_impl->SetROIEditMode(mode);
	}

	HRESULT ImageView::SetROIChangeCallback(ROIVisitor callback, void* userData)
	{
		return m_impl->SetROIChangeCallback(callback, userData);
	}

	HRESULT ImageView::ReadROI(ROIId id, ROIVisitor callback, void* userData)
	{
		return m_impl->QueryROI(ROIQuery::Single, id, callback, userData);
	}

	HRESULT ImageView::ReadSelectedROI(ROIVisitor callback, void* userData)
	{
		return m_impl->QueryROI(ROIQuery::Selected, 0, callback, userData);
	}

	HRESULT ImageView::ReadAllROIs(ROIVisitor callback, void* userData)
	{
		return m_impl->QueryROI(ROIQuery::All, 0, callback, userData);
	}

	// --- 카메라 · 애니메이션 --- //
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

	// --- 렌더 요청 --- //
	HRESULT ImageView::RequestRender() noexcept
	{
		return m_impl->RequestRender();
	}
}
