#include "Camera.h"

#include <algorithm> // for std::min

namespace D3D11ImageView
{
	void Camera::SetViewSize(std::uint32_t width, std::uint32_t height) noexcept
	{
		m_viewWidth = static_cast<double>(width);
		m_viewHeight = static_cast<double>(height);
	}

	void Camera::SetImageSize(std::uint32_t width, std::uint32_t height) noexcept
	{
		m_imageWidth = static_cast<double>(width);
		m_imageHeight = static_cast<double>(height);
	}

	bool Camera::Fit() noexcept
	{
		if (m_imageWidth <= 0.0 || m_imageHeight <= 0.0 ||
			m_viewWidth <= 0.0 || m_viewHeight <= 0.0)
		{
			return false;
		}

		const double horizontalZoom = m_viewWidth / m_imageWidth;
		const double verticalZoom = m_viewHeight / m_imageHeight;

		m_zoom = (std::min)(horizontalZoom, verticalZoom);

		m_center = { m_imageWidth * 0.5, m_imageHeight * 0.5 };

		return true;
	}

	bool Camera::ActualSize() noexcept
	{
		if (m_imageWidth <= 0.0 || m_imageHeight <= 0.0 ||
			m_viewWidth <= 0.0 || m_viewHeight <= 0.0)
		{
			return false;
		}

		m_zoom = 1.0;

		m_center = { m_imageWidth * 0.5, m_imageHeight * 0.5 };

		return true;
	}

	Point2D Camera::ImageToView(Point2D imagePoint) const noexcept
	{
		// 뷰 좌표 = (이미지 좌표 - 카메라 중심) × 배율 + 뷰 중앙
		return
		{
			(imagePoint.m_x - m_center.m_x) * m_zoom + m_viewWidth * 0.5,
			(imagePoint.m_y - m_center.m_y) * m_zoom + m_viewHeight * 0.5,
		};
	}

	Point2D Camera::ViewToImage(Point2D viewPoint) const noexcept
	{
		// 이미지 좌표 = (뷰 좌표 - 뷰 중앙) ÷ 배율 + 카메라 중심
		return
		{
			(viewPoint.m_x - m_viewWidth * 0.5) / m_zoom + m_center.m_x,
			(viewPoint.m_y - m_viewHeight * 0.5) / m_zoom + m_center.m_y,
		};
	}
}
