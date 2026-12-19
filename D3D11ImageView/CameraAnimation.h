#pragma once

#include "Camera.h"

namespace D3D11ImageView
{
    // 렌더 스레드에서만 사용한다. 카메라는 호출하는 동안에만 참조한다.
    class CameraAnimation
    {
    public:
        bool StartZoom(Camera& camera, Point2D viewPoint, double factor) noexcept;
        bool StartPanInertia(Point2D velocity) noexcept;

        // 마지막 위치까지 적용한 뒤 다음 프레임이 필요할 때만 true를 반환한다.
        [[nodiscard]] bool Update(Camera& camera, double deltaSeconds) noexcept;
        void Stop() noexcept;

        void SetZoomEnabled(bool enabled) noexcept;
        void SetInertiaEnabled(bool enabled) noexcept;

    private:
        bool UpdateZoom(Camera& camera, double deltaSeconds) noexcept;
        bool UpdatePanInertia(Camera& camera, double deltaSeconds) noexcept;

        enum class State
        {
            Idle,
            Zoom,
            PanInertia
        };

        struct ZoomAnimation
        {
            Point2D m_viewPoint{};
            double m_startZoom = 1.0;
            double m_targetZoom = 1.0;
            double m_elapsedSeconds = 0.0;
        };

        static constexpr double ZoomDuration = 0.22; // 초
        static constexpr double PanStartSpeed = 30.0; // 뷰 픽셀/초
        static constexpr double PanStopSpeed = 5.0;
        static constexpr double PanMaxSpeed = 4000.0;
        static constexpr double PanDecayRate = 8.0; // 클수록 빠르게 감속한다. 단위는 1/초

        State m_state = State::Idle;
        ZoomAnimation m_zoom;
        Point2D m_velocity{};

        // 동작 중단과 창 재생성 후에도 사용자 설정은 유지한다.
        bool m_zoomEnabled = true;
        bool m_inertiaEnabled = true;
    };
}
