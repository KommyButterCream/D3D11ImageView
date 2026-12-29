#include "Engine.h"

#include "FrameContext.h"
#include "ImageLayer.h"
#include "ROI.h"
#include "ROILayer.h"
#include "UILayer.h"

#include <Windows.h> // for GetDpiForWindow
#include <d3d11.h> // for ID3D11Device, ID3D11DeviceContext, ID3D11Texture2D

#include <cmath>    // for std::isfinite
#include <cstdint>  // for std::uint64_t
#include <memory>   // for std::unique_ptr, std::make_unique
#include <new>      // for std::bad_alloc
#include <optional> // for std::optional
#include <span>     // for std::span
#include <utility>  // for std::move
#include <vector>   // for std::vector

namespace D3D11ImageView
{
	static HRESULT RenderLayerSafely(Layer& layer, const FrameContext& frameContext) noexcept
	{
		// 사용자 코드의 예외를 변환해 D2D EndDraw가 반드시 실행되도록 한다.
		try
		{
			return layer.Render(frameContext);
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

	// --- 생성 · 소멸 --- //
	Engine::Engine() = default;

	Engine::~Engine() noexcept
	{
		Shutdown();
	}

	// --- 초기화 · 종료 --- //
	HRESULT Engine::Initialize(HWND window)
	{
		HRESULT result = m_renderEngine.Initialize(window);

		if (FAILED(result))
		{
			return result;
		}

		try
		{
			result = InitializeLayers(*m_renderEngine.GetDevice());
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
			m_renderEngine.Shutdown();

			return result;
		}

		m_camera.SetViewSize(m_renderEngine.GetWidth(), m_renderEngine.GetHeight());

		return S_OK;
	}

	void Engine::Shutdown() noexcept
	{
		StopAnimation();

		if (auto* context = m_renderEngine.GetImmediateContext())
		{
			// 레이어가 자원을 정리하기 전에 컨텍스트의 바인딩을 해제한다.
			context->ClearState();
		}

		m_imageLayer = nullptr;
		m_roiLayer = nullptr;
		m_uiLayer = nullptr;

		for (auto& layer : m_layers)
		{
			layer->Shutdown();
		}

		m_layers.clear();

		m_renderEngine.Shutdown();

		m_camera = Camera{};
		m_fitToView = true;
	}

	// --- 비동기 LOD --- //
	HRESULT Engine::SetLodWakeEvent(HANDLE wakeEvent) noexcept
	{
		if (m_imageLayer == nullptr)
		{
			return E_UNEXPECTED;
		}

		return m_imageLayer->SetLodWakeEvent(wakeEvent);
	}

	HRESULT Engine::CollectLodResults(bool& changed) noexcept
	{
		changed = false;

		if (m_imageLayer == nullptr)
		{
			return E_UNEXPECTED;
		}

		return m_imageLayer->CollectLodResults(changed);
	}

	bool Engine::HasPendingTileUploads() const noexcept
	{
		return m_imageLayer != nullptr && m_imageLayer->HasPendingTileUploads();
	}

	// --- 레이어 등록 --- //
	HRESULT Engine::AddLayer(std::unique_ptr<Layer> layer)
	{
		if (!layer)
		{
			return E_INVALIDARG;
		}

		if (!m_renderEngine.IsReady() || m_layers.empty())
		{
			return E_UNEXPECTED;
		}

		try
		{
			const HRESULT result = layer->Initialize(*m_renderEngine.GetDevice());
			if (FAILED(result))
			{
				layer->Shutdown();

				return result;
			}

			// 사용자 레이어의 등록 순서를 유지하고 마지막 자리는 항상 UILayer에 남긴다.
			m_layers.insert(m_layers.end() - 1, std::move(layer));
		}
		catch (const std::bad_alloc&)
		{
			// 목록 확장 실패 시 소유권은 아직 지역 변수에 남아 있다.
			if (layer)
			{
				layer->Shutdown();
			}
			return E_OUTOFMEMORY;
		}
		catch (...)
		{
			if (layer)
			{
				layer->Shutdown();
			}
			return E_FAIL;
		}

		return S_OK;
	}

	// --- 포인터 표시 · 컨텍스트 메뉴 --- //
	void Engine::SetInspector(Point2D point) noexcept
	{
		if (m_uiLayer)
		{
			m_uiLayer->SetInspector(point, m_imageLayer);
		}
	}

	void Engine::SetCrosshair(Point2D point, D2D1_COLOR_F color) noexcept
	{
		if (m_uiLayer)
		{
			m_uiLayer->SetCrosshair(point, color);
		}
	}

	void Engine::OpenContextMenu(Point2D position, const UI::MenuLayout* layout) noexcept
	{
		if (m_uiLayer)
		{
			// 메뉴가 마우스 이동을 받는 동안 이전 ROI 강조가 남지 않도록 한다.
			if (m_roiLayer)
			{
				m_roiLayer->Edit(EditAction::Leave, m_camera, position, 1.0);
			}

			m_uiLayer->OpenContextMenu(position, layout);
		}
	}

	void Engine::CloseContextMenu() noexcept
	{
		if (m_uiLayer)
		{
			m_uiLayer->CloseContextMenu();
		}
	}

	void Engine::MenuInput(UI::MenuAction action, int index) noexcept
	{
		if (m_uiLayer)
		{
			m_uiLayer->MenuInput(action, index);
		}
	}

	// --- ROI 목록 관리 --- //
	HRESULT Engine::AddROI(ROIInfo&& data) noexcept
	{
		if (m_roiLayer == nullptr)
		{
			return E_UNEXPECTED;
		}

		return m_roiLayer->AddROI(std::move(data));
	}

	HRESULT Engine::UpdateROI(ROIInfo&& data) noexcept
	{
		if (m_roiLayer == nullptr)
		{
			return E_UNEXPECTED;
		}

		return m_roiLayer->UpdateROI(std::move(data));
	}

	HRESULT Engine::RemoveROI(ROIId id) noexcept
	{
		if (m_roiLayer == nullptr)
		{
			return E_UNEXPECTED;
		}

		return m_roiLayer->RemoveROI(id);
	}

	HRESULT Engine::ClearROIs() noexcept
	{
		if (m_roiLayer == nullptr)
		{
			return E_UNEXPECTED;
		}

		m_roiLayer->ClearROIs();

		return S_OK;
	}

	HRESULT Engine::SetSelectedROI(ROIId id) noexcept
	{
		if (m_roiLayer == nullptr)
		{
			return E_UNEXPECTED;
		}

		return m_roiLayer->SetSelectedROI(id);
	}

	HRESULT Engine::GetSelectedROI(ROIId& id) const noexcept
	{
		id = InvalidROIId;

		if (m_roiLayer == nullptr)
		{
			return E_UNEXPECTED;
		}

		id = m_roiLayer->GetSelectedROI();

		return S_OK;
	}

	HRESULT Engine::QueryROI(ROIQuery query, ROIId id, ROIVisitor visitor, void* user) noexcept
	{
		return m_roiLayer ? m_roiLayer->QueryROI(query, id, visitor, user) : E_UNEXPECTED;
	}

	HRESULT Engine::SetROIEditMode(ROIEditMode mode) noexcept
	{
		return m_roiLayer ? m_roiLayer->SetROIEditMode(mode) : E_UNEXPECTED;
	}

	HRESULT Engine::SetROIChangeCallback(ROIVisitor visitor, void* user) noexcept
	{
		return m_roiLayer ? m_roiLayer->SetROIChangeCallback(visitor, user) : E_UNEXPECTED;
	}

	HRESULT Engine::EditROI(EditAction action, Point2D point, double dpi) noexcept
	{
		if (!m_roiLayer)
		{
			return E_UNEXPECTED;
		}

		if (action == EditAction::Down)
		{
			StopAnimation();
		}

		return m_roiLayer->Edit(action, m_camera, point, dpi);
	}

	HRESULT Engine::SelectROIAt(Point2D viewPoint, double dpiScale) noexcept
	{
		if (m_roiLayer == nullptr)
		{
			return E_UNEXPECTED;
		}

		if (!std::isfinite(viewPoint.m_x) || !std::isfinite(viewPoint.m_y) || !std::isfinite(dpiScale) ||
		    dpiScale <= 0.0)
		{
			return E_INVALIDARG;
		}

		ROIId selectedId = InvalidROIId;

		// 이미지가 없으면 화면에 표시하지 않는 ROI도 선택하지 않는다.
		if (HasImage())
		{
			selectedId = m_roiLayer->HitTest(m_camera, viewPoint, dpiScale);
		}

		return m_roiLayer->SetSelectedROI(selectedId);
	}

	// --- 프레임 갱신 · 출력 --- //
	bool Engine::Update(double deltaSeconds) noexcept
	{
		// 두 애니메이션 모두 갱신한 뒤 다음 프레임이 필요한지 판단한다.
		const bool camera = m_cameraAnimation.Update(m_camera, deltaSeconds);
		const bool ui = m_uiLayer && m_uiLayer->IsVisible() && m_uiLayer->Update(deltaSeconds);

		return camera || ui;
	}

	HRESULT Engine::Render()
	{
		constexpr float clearColor[] = { 24.0f / 255.0f, 25.0f / 255.0f, 28.0f / 255.0f, 1.0f };
		HRESULT result = m_renderEngine.Clear(clearColor);

		if (FAILED(result))
		{
			return result;
		}

		const UINT dpi = GetDpiForWindow(m_renderEngine.GetWindow());

		if (dpi == 0)
		{
			return E_FAIL;
		}

		const auto original = OriginalImage();
		const FrameContext frameContext{
			*m_renderEngine.GetImmediateContext(),
			m_camera,
			m_renderEngine.GetWidth(),
			m_renderEngine.GetHeight(),
			*m_renderEngine.GetD2DContext(),
			*m_renderEngine.GetWriteFactory(),
			static_cast<float>(dpi) / 96.0f,
			original ? original->m_frameId : 0,
		};

		for (const auto& layer : m_layers)
		{
			if (!layer->IsVisible())
			{
				continue;
			}

			switch (layer->GetRenderApi())
			{
			case RenderApi::D3D11:
				result = m_renderEngine.BeginD3D();

				if (SUCCEEDED(result))
				{
					result = RenderLayerSafely(*layer, frameContext);
				}

				break;

			case RenderApi::D2D:
				result = m_renderEngine.BeginD2D();

				if (SUCCEEDED(result))
				{
					const HRESULT renderResult = RenderLayerSafely(*layer, frameContext);
					const HRESULT endResult = m_renderEngine.EndD2D();
					result = FAILED(renderResult) ? renderResult : endResult;
				}

				break;

			default:
				return E_INVALIDARG;
			}

			if (FAILED(result))
			{
				return result;
			}
		}

		return m_renderEngine.Present();
	}

	HRESULT Engine::TestPresent()
	{
		return m_renderEngine.TestPresent();
	}

	HRESULT Engine::GetDeviceRemovedReason() const noexcept
	{
		return m_renderEngine.GetDeviceRemovedReason();
	}

	HRESULT Engine::Resize(UINT width, UINT height)
	{
		if (!m_renderEngine.GetDevice())
		{
			return E_UNEXPECTED;
		}

		if (width == 0 || height == 0 || (m_renderEngine.IsReady() && m_camera.IsViewSize(width, height)))
		{
			return S_OK;
		}

		StopAnimation();

		const HRESULT result = m_renderEngine.Resize(width, height);

		if (FAILED(result))
		{
			return result;
		}

		m_camera.SetViewSize(m_renderEngine.GetWidth(), m_renderEngine.GetHeight());

		if (HasImage() && m_fitToView)
		{
			m_camera.Fit();
		}

		return S_OK;
	}

	// --- 외부 텍스처 입력 --- //
	HRESULT Engine::SetImageTexture(ID3D11Texture2D* texture)
	{
		ID3D11DeviceContext* context = m_renderEngine.GetImmediateContext();

		if (!context || m_imageLayer == nullptr)
		{
			return E_UNEXPECTED;
		}

		const HRESULT result = m_imageLayer->SetImageTexture(*context, texture);

		if (FAILED(result))
		{
			return result;
		}

		UpdateCameraForImage(true);

		return S_OK;
	}

	HRESULT Engine::SetImageSharedTexture(HANDLE sharedHandle, UINT64 acquireKey, UINT64 releaseKey)
	{
		ID3D11DeviceContext* context = m_renderEngine.GetImmediateContext();

		if (!context || m_imageLayer == nullptr)
		{
			return E_UNEXPECTED;
		}

		const ImageSize previousSize = m_imageLayer->GetImageSize();

		const HRESULT result = m_imageLayer->SetImageSharedTexture(*context, sharedHandle, acquireKey, releaseKey);

		if (FAILED(result))
		{
			return result;
		}

		// 같은 크기의 새 프레임은 사용자의 줌·팬과 애니메이션을 유지한다.
		UpdateCameraForImage(previousSize != m_imageLayer->GetImageSize());

		return S_OK;
	}

	// --- 공유 텍스처 풀 --- //
	HRESULT Engine::RegisterTexturePool(
	    std::uint64_t poolGeneration,
	    std::span<const TexturePoolSlot> slots,
	    TextureHandleKind kind) noexcept
	{
		if (m_imageLayer == nullptr)
		{
			return E_UNEXPECTED;
		}

		return m_imageLayer->RegisterTexturePool(poolGeneration, slots, kind);
	}

	FrameReturnInfo Engine::CopyTextureFrame(const SharedFrameId& frame) noexcept
	{
		ID3D11DeviceContext* context = m_renderEngine.GetImmediateContext();

		if (!context || m_imageLayer == nullptr)
		{
			FrameReturnInfo info{};
			info.m_frame = frame;
			info.m_reason = FrameReturnReason::Failed;
			info.m_result = E_UNEXPECTED;

			return info;
		}

		const ImageSize previousSize = m_imageLayer->GetImageSize();

		const FrameReturnInfo info = m_imageLayer->CopyTextureFrame(*context, frame);

		if (info.m_reason != FrameReturnReason::Copied || FAILED(info.m_result))
		{
			return info;
		}

		// 같은 크기의 새 프레임은 사용자의 줌·팬과 애니메이션을 유지한다.
		UpdateCameraForImage(previousSize != m_imageLayer->GetImageSize());

		return info;
	}

	FrameReturnInfo Engine::DiscardTextureFrame(const SharedFrameId& frame, FrameReturnReason reason) noexcept
	{
		if (m_imageLayer == nullptr)
		{
			return { frame, FrameReturnReason::Failed, E_UNEXPECTED };
		}

		return m_imageLayer->DiscardTextureFrame(frame, reason);
	}

	HRESULT Engine::GetPoolSyncError() const noexcept
	{
		return m_imageLayer ? m_imageLayer->GetPoolSyncError() : E_UNEXPECTED;
	}

	HRESULT Engine::UnregisterTexturePool(std::uint64_t poolGeneration) noexcept
	{
		if (m_imageLayer == nullptr)
		{
			return E_UNEXPECTED;
		}

		const HRESULT result = m_imageLayer->UnregisterTexturePool(poolGeneration);
		ID3D11DeviceContext* context = m_renderEngine.GetImmediateContext();

		if (SUCCEEDED(result) && context)
		{
			// 공유 리소스의 지연 파괴를 진행한다. GPU 완료 대기는 아니다.
			context->Flush();
		}

		return result;
	}

	// --- CPU 이미지 입력 · 표시 상태 --- //
	void Engine::SetImageUploadMode(ImageUploadMode mode) noexcept
	{
		if (m_imageLayer)
		{
			m_imageLayer->SetImageUploadMode(mode);
		}
	}

	void Engine::SetCpuLodBudgetBytes(std::optional<std::uint64_t> bytes) noexcept
	{
		if (m_imageLayer)
		{
			m_imageLayer->SetCpuLodBudgetBytes(bytes);
		}
	}

	HRESULT Engine::SetOwnedImage(ImageData image)
	{
		auto* context = m_renderEngine.GetImmediateContext();

		if (!context || !m_imageLayer)
		{
			return E_UNEXPECTED;
		}

		const auto previous = m_imageLayer->GetImageSize();
		const HRESULT result = m_imageLayer->SetOwnedImage(*context, std::move(image));

		if (SUCCEEDED(result))
		{
			UpdateCameraForImage(previous != m_imageLayer->GetImageSize());
		}

		return result;
	}

	HRESULT Engine::SetOverlay(const ImageDataView& overlay)
	{
		auto* context = m_renderEngine.GetImmediateContext();

		if (!context || !m_imageLayer)
		{
			return E_UNEXPECTED;
		}

		return m_imageLayer->SetOverlay(*context, overlay);
	}

	HRESULT Engine::SetImageWithOverlay(ImageData image, const ImageDataView& overlay)
	{
		auto* context = m_renderEngine.GetImmediateContext();

		if (!context || !m_imageLayer)
		{
			return E_UNEXPECTED;
		}

		const ImageSize previous = m_imageLayer->GetImageSize();
		const HRESULT result = m_imageLayer->SetImageWithOverlay(*context, std::move(image), overlay);

		if (SUCCEEDED(result))
		{
			UpdateCameraForImage(previous != m_imageLayer->GetImageSize());
		}

		return result;
	}

	HRESULT Engine::SetOverlayColorMap(std::span<const D2D1_COLOR_F> colors)
	{
		auto* context = m_renderEngine.GetImmediateContext();

		if (!context || !m_imageLayer)
		{
			return E_UNEXPECTED;
		}

		return m_imageLayer->SetOverlayColorMap(*context, colors);
	}

	HRESULT Engine::SetOverlayOptions(const OverlayOptions& options) noexcept
	{
		return m_imageLayer ? m_imageLayer->SetOverlayOptions(options) : E_UNEXPECTED;
	}

	void Engine::SetOverlayVisible(bool visible) noexcept
	{
		if (m_imageLayer)
		{
			m_imageLayer->SetOverlayVisible(visible);
		}
	}

	void Engine::ClearOverlay() noexcept
	{
		if (m_imageLayer)
		{
			m_imageLayer->ClearOverlay();
		}
	}

	SharedImage Engine::OriginalImage() const noexcept
	{
		return m_imageLayer ? m_imageLayer->OriginalImage() : nullptr;
	}

	void Engine::ClearImage() noexcept
	{
		StopAnimation();

		if (m_imageLayer != nullptr)
		{
			m_imageLayer->ClearImage();
		}

		m_camera.SetImageSize(0, 0);
		m_fitToView = true;
	}

	bool Engine::SetImageVisible(bool visible) noexcept
	{
		if (m_imageLayer == nullptr || m_imageLayer->IsVisible() == visible)
		{
			return false;
		}

		m_imageLayer->SetVisible(visible);

		return true;
	}

	bool Engine::IsImageVisible() const noexcept
	{
		return m_imageLayer != nullptr && m_imageLayer->IsVisible();
	}

	// --- 카메라 · 애니메이션 --- //
	bool Engine::FitImage() noexcept
	{
		if (!HasImage() || !m_camera.Fit())
		{
			return false;
		}

		StopAnimation();
		m_fitToView = true;

		return true;
	}

	bool Engine::ActualSize() noexcept
	{
		if (!HasImage() || !m_camera.ActualSize())
		{
			return false;
		}

		StopAnimation();
		m_fitToView = false;

		return true;
	}

	bool Engine::ZoomAt(Point2D viewPoint, double factor) noexcept
	{
		if (!HasImage() || !m_cameraAnimation.StartZoom(m_camera, viewPoint, factor))
		{
			return false;
		}

		// 수동으로 배율을 변경한 뒤에는 창 크기가 바뀌어도 자동 맞춤하지 않는다.
		m_fitToView = false;

		return true;
	}

	bool Engine::PanBy(Point2D viewDelta) noexcept
	{
		if (!HasImage() || !m_camera.PanBy(viewDelta))
		{
			return false;
		}

		StopAnimation();

		// 직접 이동한 위치가 창 크기 변경으로 초기화되지 않도록 한다.
		m_fitToView = false;

		return true;
	}

	bool Engine::StartPanInertia(Point2D velocity) noexcept
	{
		if (!HasImage() || !m_cameraAnimation.StartPanInertia(velocity))
		{
			return false;
		}

		m_fitToView = false;

		return true;
	}

	void Engine::StopAnimation() noexcept
	{
		m_cameraAnimation.Stop();
	}

	void Engine::SetZoomAnimationEnabled(bool enabled) noexcept
	{
		m_cameraAnimation.SetZoomEnabled(enabled);
	}

	void Engine::SetPanInertiaEnabled(bool enabled) noexcept
	{
		m_cameraAnimation.SetInertiaEnabled(enabled);
	}

	HRESULT Engine::InitializeLayers(ID3D11Device& device)
	{
		auto imageLayer = std::make_unique<ImageLayer>();

		HRESULT result = imageLayer->Initialize(device);

		if (FAILED(result))
		{
			return result;
		}

		std::vector<std::unique_ptr<Layer>> layers;
		layers.reserve(3);

		ImageLayer* imageLayerPointer = imageLayer.get();
		layers.push_back(std::move(imageLayer));

		auto roiLayer = std::make_unique<ROILayer>();

		result = roiLayer->Initialize(device);

		if (FAILED(result))
		{
			return result;
		}

		ROILayer* roiLayerPointer = roiLayer.get();
		layers.push_back(std::move(roiLayer));

		auto uiLayer = std::make_unique<UILayer>();

		result = uiLayer->Initialize(device);

		if (FAILED(result))
		{
			return result;
		}

		UILayer* uiLayerPointer = uiLayer.get();
		layers.push_back(std::move(uiLayer));

		m_layers = std::move(layers);
		m_imageLayer = imageLayerPointer;
		m_roiLayer = roiLayerPointer;
		m_uiLayer = uiLayerPointer;

		return S_OK;
	}

	bool Engine::HasImage() const noexcept
	{
		return m_imageLayer != nullptr && m_imageLayer->HasImage();
	}

	void Engine::UpdateCameraForImage(bool fitToView) noexcept
	{
		// 이미지 갱신 성공 후 호출한다. false이면 카메라와 애니메이션을 유지한다.
		if (!fitToView)
		{
			return;
		}

		StopAnimation();
		const auto size = m_imageLayer->GetImageSize();
		m_camera.SetImageSize(size.m_width, size.m_height);
		m_fitToView = true;
		m_camera.Fit();
	}
}
