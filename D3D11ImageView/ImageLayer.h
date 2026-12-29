#pragma once

// --- 프로젝트 헤더 --- //
#include "ImageData.h"
#include "Layer.h"
#include "TexturePoolTypes.h"
#include "TileCache.h"

// --- Windows · Direct3D --- //
#include <dxgi.h>       // for IDXGIKeyedMutex
#include <d3d11.h> // for ID3D11Device, ID3D11DeviceContext, ID3D11Texture1D, ID3D11Texture2D, ID3D11VertexShader, ID3D11PixelShader, ID3D11Buffer, ID3D11InputLayout, ID3D11ShaderResourceView, ID3D11SamplerState, DXGI_FORMAT, HRESULT
#include <wrl/client.h> // for Microsoft::WRL::ComPtr
#include <d2d1.h> // for D2D1_COLOR_F

// --- 표준 라이브러리 --- //
#include <cstdint> // for std::uint32_t, std::uint64_t
#include <optional> // for std::optional
#include <span> // for std::span
#include <vector> // for std::vector

namespace D3D11ImageView
{
	class ImageLayer final : public Layer
	{
	public:
		ImageLayer() = default;
		~ImageLayer() noexcept override;

		// --- 초기화 및 렌더링 --- //
		HRESULT Initialize(ID3D11Device& device) override;
		HRESULT Render(const FrameContext& frame) override;
		void Shutdown() noexcept override;

		// --- CPU 이미지 입력 --- //
		HRESULT SetOwnedImage(ID3D11DeviceContext& context, ImageData image);

		void ClearImage() noexcept;

		// --- Overlay --- //
		HRESULT SetOverlay(ID3D11DeviceContext& context, const ImageDataView& overlay);
		HRESULT SetImageWithOverlay(ID3D11DeviceContext& context, ImageData image, const ImageDataView& overlay);

		HRESULT SetOverlayColorMap(ID3D11DeviceContext& context, std::span<const D2D1_COLOR_F> colors);

		HRESULT SetOverlayOptions(const OverlayOptions& options) noexcept;

		void SetOverlayVisible(bool visible) noexcept;

		void ClearOverlay() noexcept;

		// --- 외부 텍스처 입력 --- //
		HRESULT SetImageTexture(ID3D11DeviceContext& context, ID3D11Texture2D* texture);

		HRESULT SetImageSharedTexture(
		    ID3D11DeviceContext& context,
		    HANDLE sharedHandle,
		    UINT64 acquireKey,
		    UINT64 releaseKey);

		// --- 공유 텍스처 풀 --- //
		HRESULT RegisterTexturePool(
		    std::uint64_t poolGeneration,
		    std::span<const TexturePoolSlot> slots,
		    TextureHandleKind kind) noexcept;

		HRESULT UnregisterTexturePool(std::uint64_t poolGeneration) noexcept;

		[[nodiscard]] FrameReturnInfo CopyTextureFrame(
		    ID3D11DeviceContext& context,
		    const SharedFrameId& frame) noexcept;

		[[nodiscard]] FrameReturnInfo DiscardTextureFrame(
		    const SharedFrameId& frame,
		    FrameReturnReason reason) noexcept;

		[[nodiscard]] HRESULT GetPoolSyncError() const noexcept
		{
			return m_pool.m_syncError;
		}

		// --- LOD 및 캐시 --- //
		[[nodiscard]] HRESULT SetLodWakeEvent(HANDLE wakeEvent) noexcept;

		[[nodiscard]] HRESULT CollectLodResults(bool& changed) noexcept;

		[[nodiscard]] bool HasPendingTileUploads() const noexcept
		{
			return IsVisible() && !m_imageTexture.m_srv && m_tileCache.HasImage() && m_lod.m_hasPendingUploads;
		}

		void SetImageUploadMode(ImageUploadMode mode) noexcept
		{
			m_uploadMode = mode;
		}

		void SetCpuLodBudgetBytes(std::optional<std::uint64_t> bytes) noexcept
		{
			m_tileCache.SetCpuLodBudgetBytes(bytes);
		}

		// --- 이미지 조회 --- //
		[[nodiscard]] SharedImage OriginalImage() const noexcept;

		[[nodiscard]] bool HasImage() const noexcept
		{
			return m_tileCache.HasImage() || m_imageTexture.m_srv.Get() != nullptr;
		}

		bool TryReadPixel(Point2D point, PixelSample& pixel) const noexcept
		{
			if (!IsVisible() || !(point.m_x >= 0 && point.m_x < m_tileCache.GetImageWidth() && point.m_y >= 0 &&
			                        point.m_y < m_tileCache.GetImageHeight()))
			{
				return false;
			}

			return m_tileCache.TryReadPixel(static_cast<UINT>(point.m_x), static_cast<UINT>(point.m_y), pixel);
		}

		[[nodiscard]] ImageSize GetImageSize() const noexcept
		{
			return m_tileCache.HasImage() ? m_tileCache.GetImageSize()
			                              : ImageSize{ m_imageTexture.m_desc.Width, m_imageTexture.m_desc.Height };
		}

	private:
		[[nodiscard]] DXGI_FORMAT GetImageFormat() const noexcept
		{
			return m_tileCache.HasImage() ? m_tileCache.GetImageFormat() : m_imageTexture.m_desc.Format;
		}

		// 내부 검증에서만 등록 슬롯과 LOD 선택 상태에 접근한다.
		friend struct ImageLayerTestAccess;

		// --- 렌더링 자원 및 셰이더 입력 --- //
		// 타일 경계를 확인할 때만 true로 설정한다.
		static constexpr bool renderWireFrame = false;

		struct RenderResources
		{
			Microsoft::WRL::ComPtr<ID3D11VertexShader> m_vertexShader;
			Microsoft::WRL::ComPtr<ID3D11PixelShader> m_pixelShader;
			Microsoft::WRL::ComPtr<ID3D11PixelShader> m_grayPixelShader;
			Microsoft::WRL::ComPtr<ID3D11PixelShader> m_wirePixelShader;
			Microsoft::WRL::ComPtr<ID3D11Buffer> m_vertexBuffer;
			Microsoft::WRL::ComPtr<ID3D11InputLayout> m_inputLayout;
			Microsoft::WRL::ComPtr<ID3D11Buffer> m_transformBuffer;
			Microsoft::WRL::ComPtr<ID3D11SamplerState> m_sampler;

			// Overlay 데이터 해석 방식에 따라 선택할 Pixel Shader
			Microsoft::WRL::ComPtr<ID3D11PixelShader> m_indexedOverlayPixelShader;
			Microsoft::WRL::ComPtr<ID3D11PixelShader> m_scalarOverlayPixelShader;

			// UINT8과 Float32 Overlay가 공유하는 색상표
			Microsoft::WRL::ComPtr<ID3D11Texture1D> m_colorMapTexture;
			Microsoft::WRL::ComPtr<ID3D11ShaderResourceView> m_colorMapView;

			Microsoft::WRL::ComPtr<ID3D11Buffer> m_overlayParameterBuffer;
		};

		struct Vertex
		{
			float m_x;
			float m_y;
			float m_u;
			float m_v;
		};

		struct ImageTransform
		{
			// 화면에서 그릴 위치와 크기
			float m_scaleX;
			float m_scaleY;
			float m_offsetX;
			float m_offsetY;

			// 텍스처에서 사용할 부분
			float m_uvScaleX;
			float m_uvScaleY;
			float m_uvOffsetX;
			float m_uvOffsetY;

			// 전체 원본 이미지 기준 Overlay 영역
			float m_overlayScaleX;
			float m_overlayScaleY;
			float m_overlayOffsetX;
			float m_overlayOffsetY;
		};

		// HLSL의 float2 네 개와 동일한 메모리 배치를 유지한다.
		static_assert(sizeof(ImageTransform) == 48);

		// Pixel Shader의 OverlayParameterBuffer와 동일한 메모리 배치
		struct OverlayParameters
		{
			float m_opacity;
			float m_minValue;
			float m_maxValue;
			std::uint32_t m_grayImage;
		};

		static_assert(sizeof(OverlayParameters) == 16);

		struct ImageRegion
		{
			Point2D m_topLeft;
			Point2D m_bottomRight;
			float m_uvScaleX = 1.0f;
			float m_uvScaleY = 1.0f;
			float m_uvOffsetX = 0.0f;
			float m_uvOffsetY = 0.0f;
		};

		// --- 타일 표시 상태 --- //
		struct LodState
		{
			std::optional<std::uint32_t> m_selected; // 배율로 결정한 목표
			std::optional<std::uint32_t> m_displayed; // 실제로 그릴 단계
			std::optional<std::uint32_t> m_fallback; // 빠른 줌아웃을 위한 저해상도 단계
			bool m_hasPendingUploads = false;
		};

		struct TileFrame;

		// --- 외부 텍스처 및 공유 풀 --- //
		struct ImageTexture
		{
			D3D11_TEXTURE2D_DESC m_desc{};
			Microsoft::WRL::ComPtr<ID3D11Texture2D> m_texture;
			Microsoft::WRL::ComPtr<ID3D11ShaderResourceView> m_srv;

			[[nodiscard]] bool Matches(const D3D11_TEXTURE2D_DESC& desc) const noexcept
			{
				return m_texture && m_desc.Width == desc.Width && m_desc.Height == desc.Height &&
				       m_desc.Format == desc.Format;
			}
		};

		struct RegisteredTextureSlot
		{
			Microsoft::WRL::ComPtr<ID3D11Texture2D> m_texture;
			Microsoft::WRL::ComPtr<IDXGIKeyedMutex> m_keyedMutex;

			std::uint64_t m_acquireKey = 1;
			std::uint64_t m_releaseKey = 0;
		};

		struct TexturePool
		{
			std::vector<RegisteredTextureSlot> m_slots;
			D3D11_TEXTURE2D_DESC m_desc{};
			std::uint64_t m_generation = 0;
			HRESULT m_syncError = S_OK;
		};

	private:
		// --- 초기화 --- //
		static HRESULT CreateShadersAndLayout(ID3D11Device& device, RenderResources& resources);
		static HRESULT CreateBuffersAndSampler(ID3D11Device& device, RenderResources& resources);
		static HRESULT CreateOverlayResources(ID3D11Device& device, RenderResources& resources);

		// --- 공통 렌더링 --- //
		[[nodiscard]] bool IsOverlayActive() const noexcept;
		[[nodiscard]] ID3D11PixelShader* ImagePixelShader() const noexcept;
		void BindPipeline(ID3D11DeviceContext& context) const noexcept;
		void RenderTexture(const FrameContext& frame) const noexcept;
		void DrawImageRegion(
		    const FrameContext& frame,
		    ID3D11ShaderResourceView* imageView,
		    const ImageRegion& region) const noexcept;
		void DrawWireFrame(const FrameContext& frame, const ImageTransform& transform) const noexcept;

		// --- 타일 준비 및 표시 --- //
		HRESULT RenderTiles(const FrameContext& frame);
		[[nodiscard]] std::uint32_t SelectLod(double zoom) noexcept;
		[[nodiscard]] bool TryGetVisibleTileRange(
		    const TileFrame& tiles,
		    std::uint32_t level,
		    TileCache::LodSize& size,
		    TileCache::TileRange& range) const noexcept;
		HRESULT PrepareVisibleTiles(TileFrame& tiles, std::uint32_t level, bool& complete);
		HRESULT DrawVisibleTiles(const FrameContext& frame, const TileFrame& tiles, std::uint32_t level);

		// --- 텍스처 복사 및 동기화 --- //
		FrameReturnInfo ProcessTextureFrame(
		    ID3D11DeviceContext* context,
		    const SharedFrameId& frame,
		    FrameReturnReason reason) noexcept;

		// context가 nullptr이면 복사 없이 공유 접근 권한만 반환한다.
		HRESULT ProcessSharedTexture(
		    ID3D11DeviceContext* context,
		    ID3D11Texture2D& texture,
		    const D3D11_TEXTURE2D_DESC& sourceDesc,
		    IDXGIKeyedMutex& keyedMutex,
		    UINT64 acquireKey,
		    UINT64 releaseKey,
		    HRESULT* poolSyncError = nullptr) noexcept;

		HRESULT OpenSharedTexture(
		    HANDLE sharedHandle,
		    TextureHandleKind kind,
		    Microsoft::WRL::ComPtr<ID3D11Texture2D>& texture,
		    D3D11_TEXTURE2D_DESC& description);

		[[nodiscard]] bool IsCopyContextValid(ID3D11DeviceContext& context) const noexcept;
		HRESULT CopyImageTexture(
		    ID3D11DeviceContext& context,
		    ID3D11Texture2D& texture,
		    const D3D11_TEXTURE2D_DESC& sourceDesc) noexcept;

		HRESULT PrepareTextureCopy(
		    ID3D11DeviceContext& context,
		    ID3D11Texture2D& texture,
		    const D3D11_TEXTURE2D_DESC& sourceDesc) noexcept;
		void CommitTextureCopy() noexcept;

		HRESULT PrepareTexture(
			const ImageTexture& current,
			const ImageDataView& source,
			ImageTexture& prepared) const noexcept;

		// --- Overlay Texture --- //
		HRESULT PrepareOverlayTexture(
		    ID3D11DeviceContext& context,
		    const ImageDataView& overlay,
		    ImageSize imageSize,
		    ImageTexture& prepared);
		HRESULT UploadOverlay(ID3D11DeviceContext& context, const ImageDataView& overlay, ImageTexture prepared);

	private:
		Microsoft::WRL::ComPtr<ID3D11Device> m_device;
		RenderResources m_resources;

		// CPU 원본과 픽셀 조회는 항상 TileCache가 담당한다. 단일 SRV가 있으면 타일 생성을 건너뛴다.
		ImageUploadMode m_uploadMode = ImageUploadMode::Auto;
		TileCache m_tileCache;
		LodState m_lod;

		// 공유 키 반환에 성공하기 전까지 복사 대상과 현재 화면을 분리한다.
		ImageTexture m_imageTexture;
		ImageTexture m_copyTexture;

		// 풀을 해제해도 마지막으로 표시한 복사본은 유지한다.
		TexturePool m_pool;

		// 원본과 동일한 해상도의 단일 Overlay Texture
		ImageTexture m_overlayTexture;
		OverlayOptions m_overlayOptions{};
		bool m_overlayVisible = true;
	};
}
