#include "Camera.h"

#include <algorithm> // for std::min, std::clamp
#include <cmath>     // for std::isfinite
#include <cstdint>   // for std::uint32_t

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

    bool Camera::HasValidSize() const noexcept
    {
        return m_imageWidth > 0.0 && m_imageHeight > 0.0 && m_viewWidth > 0.0 && m_viewHeight > 0.0;
    }

    double Camera::ClampZoom(double zoom) noexcept
    {
        return std::clamp(zoom, MinZoom, MaxZoom);
    }

    bool Camera::Fit() noexcept
    {
        if (!HasValidSize())
        {
            return false;
        }

        const double horizontalZoom = m_viewWidth / m_imageWidth;
        const double verticalZoom = m_viewHeight / m_imageHeight;

        m_zoom = (std::min)(horizontalZoom, verticalZoom);

        m_center = {m_imageWidth * 0.5, m_imageHeight * 0.5};

        return true;
    }

    bool Camera::ActualSize() noexcept
    {
        if (!HasValidSize())
        {
            return false;
        }

        m_zoom = 1.0;

        m_center = {m_imageWidth * 0.5, m_imageHeight * 0.5};

        return true;
    }

    bool Camera::SetZoomAt(Point2D viewPoint, double zoom) noexcept
    {
        if (!HasValidSize())
        {
            return false;
        }

        if (!std::isfinite(viewPoint.m_x) || !std::isfinite(viewPoint.m_y) || !std::isfinite(zoom) || zoom <= 0.0)
        {
            return false;
        }

        const double nextZoom = ClampZoom(zoom);

        if (nextZoom == m_zoom)
        {
            return false;
        }

        // 배율을 바꾸기 전 기준점 아래의 이미지 좌표를 기억한다.
        const Point2D imageBefore = ViewToImage(viewPoint);

        m_zoom = nextZoom;

        const Point2D imageAfter = ViewToImage(viewPoint);

        // 같은 이미지 지점이 기준점 아래에 유지되도록 중심을 보정한다.
        m_center.m_x += imageBefore.m_x - imageAfter.m_x;
        m_center.m_y += imageBefore.m_y - imageAfter.m_y;

        return true;
    }

    bool Camera::PanBy(Point2D viewDelta) noexcept
    {
        if (!HasValidSize())
        {
            return false;
        }

        if (!std::isfinite(viewDelta.m_x) || !std::isfinite(viewDelta.m_y))
        {
            return false;
        }

        if (viewDelta.m_x == 0.0 && viewDelta.m_y == 0.0)
        {
            return false;
        }

        // 이미지가 드래그 방향으로 움직이도록 중심은 반대 방향으로 이동
        const Point2D nextCenter{m_center.m_x - viewDelta.m_x / m_zoom, m_center.m_y - viewDelta.m_y / m_zoom};

        if (!std::isfinite(nextCenter.m_x) || !std::isfinite(nextCenter.m_y))
        {
            return false;
        }

        m_center = nextCenter;

        return true;
    }
}
