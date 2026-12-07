#pragma once

#include <d3d11.h> // for HRESULT, DXGI_FORMAT, DXGI_FORMAT_UNKNOWN, ID3D11Device, ID3D11ShaderResourceView
#include <wrl/client.h> // for Microsoft::WRL::ComPtr

#include <cstdint> // for std::uint8_t, std::uint32_t
#include <vector>  // for std::vector
#include <span> // for std::span

namespace D3D11ImageView
{
	class TileCache
	{
	public:
		// 경계 필터링용 여유 픽셀을 제외한 원본 이미지 영역의 크기
		static constexpr std::uint32_t TileSize = 512;

		// 지정한 LOD 단계의 이미지 크기
		struct LodSize
		{
			std::uint32_t m_width = 0;
			std::uint32_t m_height = 0;
		};

		// 타일의 위치를 행·열로 표현
		struct TileIndex
		{
			std::uint32_t m_column = 0;
			std::uint32_t m_row = 0;
			std::uint32_t m_level = 0;

			bool operator==(const TileIndex&) const noexcept = default;
		};

		// 타일이 차지하는 원본 이미지의 픽셀 영역
		struct TileRegion
		{
			// 전체 원본 이미지에서 이 타일이 시작하는 Left-Top 픽셀 좌표
			std::uint32_t m_x = 0;
			std::uint32_t m_y = 0;

			// 이미지 가장자리에 있는 타일은 TileSize 보다 작을 수 있다.
			std::uint32_t m_width = 0;
			std::uint32_t m_height = 0;
		};

		// 주변 여유 픽셀을 포함한 업로드 영역과 원본 픽셀 정보다.
		struct TilePixels
		{
			TileRegion m_region{};

			// 원본 버퍼 안에서 이 타일의 첫 픽셀 주소를 가리킨다.
			const std::uint8_t* m_data = nullptr;

			// 다음 행까지의 간격은 타일 너비가 아니라 원본 stride
			std::uint32_t m_stride = 0;

			DXGI_FORMAT m_format = DXGI_FORMAT_UNKNOWN;
		};

		// 화면에 보이는 이미지 영역과 겹치는 타일 범위
		struct TileRange
		{
			std::uint32_t m_firstColumn = 0;
			std::uint32_t m_firstRow = 0;

			// 끝 번호는 포함하지 않는다.
			std::uint32_t m_endColumn = 0;
			std::uint32_t m_endRow = 0;
		};

	public:
		void SetImageSize(std::uint32_t width, std::uint32_t height) noexcept;

		HRESULT SetImage(
			std::uint32_t width,
			std::uint32_t height,
			std::uint32_t stride,
			DXGI_FORMAT format,
			std::vector<std::uint8_t> pixels) noexcept;

		void ClearImage() noexcept;

		// 원본인 LOD 0부터 1×1까지의 단계 수다. 크기가 없으면 0을 반환한다.
		[[nodiscard]] std::uint32_t GetLodCount() const noexcept;

		// LOD 0은 원본이다. 잘못된 단계이면 크기를 비우고 false를 반환한다.
		[[nodiscard]] bool TryGetLodSize(std::uint32_t level, LodSize& size) const noexcept;

		// 요청한 단계까지 순서대로 생성한다. 이미 생성한 단계는 재사용한다.
		[[nodiscard]] HRESULT EnsureLod(std::uint32_t level);

		[[nodiscard]] bool TryGetTileRegion(TileIndex index, TileRegion& region) const noexcept;

		// 경계 보간에 필요한 주변 1픽셀을 포함한 원본 영역을 구한다.
		[[nodiscard]] bool TryGetTileUploadRegion(TileIndex index, TileRegion& region) const noexcept;

		[[nodiscard]] bool TryGetTilePixels(TileIndex index, TilePixels& pixels) const noexcept;

		// 입력 영역은 선택한 LOD의 픽셀 좌표다. 끝 타일 번호는 포함하지 않는다.
		[[nodiscard]] bool TryGetVisibleTileRange(
			double left,
			double top,
			double right,
			double bottom,
			TileRange& range,
			std::uint32_t level = 0) const noexcept;

		// device는 이 TileCache를 소유한 ImageLayer의 장치를 사용한다.
		// 반환된 SRV는 캐시가 소유하며 호출자는 Release하지 않는다.
		[[nodiscard]] HRESULT GetOrCreateTile(
			ID3D11Device& device,
			TileIndex index,
			ID3D11ShaderResourceView*& imageView);

		[[nodiscard]] bool HasImage() const noexcept
		{
			return !m_pixels.empty();
		}

		[[nodiscard]] std::uint32_t GetImageWidth() const noexcept
		{
			return m_imageWidth;
		}

		[[nodiscard]] std::uint32_t GetImageHeight() const noexcept
		{
			return m_imageHeight;
		}

		// 이미지를 표현하기 위해 필요한 Tile-X 수량
		[[nodiscard]] std::uint32_t GetColumnCount(std::uint32_t level = 0) const noexcept
		{
			LodSize size{};

			if (!TryGetLodSize(level, size))
			{
				return 0;
			}

			// 나머지 픽셀이 있으면 마지막 열이 하나 더 필요하다.
			// 오버플로우 문제를 피하기 위해 [(크기 + TileSize - 1) / TileSize] 를 사용하지 않음.
			return size.m_width / TileSize + (size.m_width % TileSize != 0 ? 1u : 0u);
		}

		// 이미지를 표현하기 위해 필요한 Tile-Y 수량
		[[nodiscard]] std::uint32_t GetRowCount(std::uint32_t level = 0) const noexcept
		{
			LodSize size{};

			if (!TryGetLodSize(level, size))
			{
				return 0;
			}

			// 나머지 픽셀이 있으면 마지막 행이 하나 더 필요하다.
			// 오버플로우 문제를 피하기 위해 [(크기 + TileSize - 1) / TileSize] 를 사용하지 않음.
			return size.m_height / TileSize + (size.m_height % TileSize != 0 ? 1u : 0u);
		}

	private:
		// 내부 축소 함수의 경계값 검증에만 사용한다.
		friend struct TileCacheTestAccess;

		// 생성된 LOD 한 단계의 CPU 픽셀을 소유
		struct LodImage
		{
			LodSize m_size{};
			std::uint32_t m_stride = 0;
			std::vector<std::uint8_t> m_pixels;
		};

		// 슬롯 위치가 타일 번호를 나타내며, 빈 SRV는 아직 생성하지 않은 타일이다.
		using TileSlots = std::vector<Microsoft::WRL::ComPtr<ID3D11ShaderResourceView>>;

		// 입력 픽셀은 호출 중에만 빌리고, 성공했을 때만 output을 교체한다.
		[[nodiscard]] static HRESULT BuildNextLod(
			const LodSize& sourceSize,
			std::uint32_t sourceStride,
			std::span<const std::uint8_t> sourcePixels,
			DXGI_FORMAT format,
			LodImage& output);

	private:
		std::uint32_t m_imageWidth = 0;
		std::uint32_t m_imageHeight = 0;
		std::uint32_t m_imageStride = 0;

		DXGI_FORMAT m_imageFormat = DXGI_FORMAT_UNKNOWN;

		// 렌더 명령 처리 후에도 타일 생성에 사용할 원본 픽셀을 소유한다.
		std::vector<std::uint8_t> m_pixels;

		// LOD 0은 m_pixels에 보관한다. 이 목록의 인덱스 0은 LOD 1이다.
		std::vector<LodImage> m_lodImages;

		// 해당 LOD를 처음 사용할 때 슬롯만 확보한다. GPU 자원은 필요한 타일만 만든다.
		std::vector<TileSlots> m_tilesByLod;

		// 첫 GPU 타일 생성에 성공한 장치를 보관해 장치 혼용을 막는다.
		Microsoft::WRL::ComPtr<ID3D11Device> m_tileDevice;
	};
}