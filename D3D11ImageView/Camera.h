#pragma once

#include <cstdint> // for std::uint32_t

namespace D3D11ImageView
{
    struct Point2D
    {
        double m_x = 0.0;
        double m_y = 0.0;
    };

    // 외부 레이어는 좌표 변환·조회에 사용한다. 뷰어 변경은 ImageView에 요청한다.
    class Camera
    {
    public:
        Point2D ImageToView(Point2D imagePoint) const noexcept
        {
            // 뷰 좌표 = (이미지 좌표 - 카메라 중심) × 배율 + 뷰 중앙
            return {
                (imagePoint.m_x - m_center.m_x) * m_zoom + m_viewWidth * 0.5,
                (imagePoint.m_y - m_center.m_y) * m_zoom + m_viewHeight * 0.5,
            };
        }

        Point2D ViewToImage(Point2D viewPoint) const noexcept
        {
            // 이미지 좌표 = (뷰 좌표 - 뷰 중앙) ÷ 배율 + 카메라 중심
            return {
                (viewPoint.m_x - m_viewWidth * 0.5) / m_zoom + m_center.m_x,
                (viewPoint.m_y - m_viewHeight * 0.5) / m_zoom + m_center.m_y,
            };
        }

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
        // 렌더 스레드에서 Engine과 그 애니메이션만 상태를 변경한다.
        friend class Engine;
        friend class CameraAnimation;

        bool IsViewSize(std::uint32_t width, std::uint32_t height) const noexcept
        {
            return m_viewWidth == width && m_viewHeight == height;
        }

        void SetViewSize(std::uint32_t width, std::uint32_t height) noexcept;
        void SetImageSize(std::uint32_t width, std::uint32_t height) noexcept;

        bool HasValidSize() const noexcept;
        static double ClampZoom(double zoom) noexcept;

        bool Fit() noexcept;
        bool ActualSize() noexcept;
        bool SetZoomAt(Point2D viewPoint, double zoom) noexcept;
        bool PanBy(Point2D viewDelta) noexcept;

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
