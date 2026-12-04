#pragma once

#include "Export.h"

#include <cstdint> // for std::uint32_t

namespace D3D11ImageView
{
	struct Point2D
	{
		double m_x = 0.0;
		double m_y = 0.0;
	};

	class Camera
	{
	public:
		D3D11IMAGEVIEW_API void SetViewSize(std::uint32_t width, std::uint32_t height) noexcept;
		D3D11IMAGEVIEW_API void SetImageSize(std::uint32_t width, std::uint32_t height) noexcept;

		D3D11IMAGEVIEW_API bool Fit() noexcept;
		D3D11IMAGEVIEW_API bool ActualSize() noexcept;
		D3D11IMAGEVIEW_API bool ZoomAt(Point2D viewPoint, double factor) noexcept;
		D3D11IMAGEVIEW_API bool SetZoomAt(Point2D viewPoint, double zoom) noexcept;
		D3D11IMAGEVIEW_API bool PanBy(Point2D viewDelta) noexcept;

		D3D11IMAGEVIEW_API Point2D ImageToView(Point2D imagePoint) const noexcept;
		D3D11IMAGEVIEW_API Point2D ViewToImage(Point2D viewPoint) const noexcept;

		double GetZoom() const noexcept
		{
			return m_zoom;
		}

		double GetImageWidth() const noexcept
		{
			return m_imageWidth;
		}

		double GetImageHeight() const noexcept
		{
			return m_imageHeight;
		}

	private:
		static constexpr double MinZoom = 1.0 / 16384.0;
		static constexpr double MaxZoom = 1024.0;

		// 표시 영역 크기
		double m_viewWidth = 0.0;
		double m_viewHeight = 0.0;

		// 원본 이미지 크기
		double m_imageWidth = 0.0;
		double m_imageHeight = 0.0;

		Point2D m_center{};

		double m_zoom = 1.0;
	};
}
