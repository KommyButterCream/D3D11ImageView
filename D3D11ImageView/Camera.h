#pragma once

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
		void SetViewSize(std::uint32_t width, std::uint32_t height) noexcept;
		void SetImageSize(std::uint32_t width, std::uint32_t height) noexcept;

		bool Fit() noexcept;
		bool ActualSize() noexcept;
		bool ZoomAt(Point2D viewPoint, double factor) noexcept;
		bool SetZoomAt(Point2D viewPoint, double zoom) noexcept;
		bool PanBy(Point2D viewDelta) noexcept;

		Point2D ImageToView(Point2D imagePoint) const noexcept;
		Point2D ViewToImage(Point2D viewPoint) const noexcept;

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
