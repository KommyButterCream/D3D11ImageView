#include "CameraAnimation.h"

#include <algorithm> // for std::min
#include <cmath>     // for std::isfinite, std::hypot, std::log, std::exp, std::expm1, std::lerp

namespace D3D11ImageView
{
    bool CameraAnimation::StartZoom(Camera& camera, Point2D viewPoint, double factor) noexcept
    {
        if (!std::isfinite(viewPoint.m_x) || !std::isfinite(viewPoint.m_y) ||
            !std::isfinite(factor) || factor <= 0.0 || factor == 1.0)
        {
            return false;
        }

        // 연속 휠 입력은 이전 목표에 누적하고, 보간은 현재 화면 배율에서 다시 시작한다.
        const double currentZoom = camera.GetZoom();
        const double baseZoom = m_state == State::Zoom ? m_zoom.m_targetZoom : currentZoom;
        const double requestedZoom = baseZoom * factor;

        if (!std::isfinite(requestedZoom) || requestedZoom <= 0.0)
        {
            return false;
        }

        if (!m_zoomEnabled)
        {
            Stop();

            return camera.SetZoomAt(viewPoint, requestedZoom);
        }

        const double targetZoom = Camera::ClampZoom(requestedZoom);
        if (!camera.HasValidSize() || targetZoom == currentZoom)
        {
            // 반대 방향 입력으로 목표가 현재 배율에 돌아오면 진행 중인 줌만 취소해도 변경이다.
            const bool wasZooming = m_state == State::Zoom;
            Stop();

            return wasZooming;
        }

        m_state = State::Zoom;
        m_zoom = { viewPoint, currentZoom, targetZoom, 0.0 };

        return true;
    }

    bool CameraAnimation::StartPanInertia(Point2D velocity) noexcept
    {
        if (!m_inertiaEnabled || !std::isfinite(velocity.m_x) || !std::isfinite(velocity.m_y))
        {
            return false;
        }

        const double speed = std::hypot(velocity.m_x, velocity.m_y);
        if (!std::isfinite(speed))
        {
            return false;
        }

        // 유효한 드래그가 끝나면 관성을 시작하지 않더라도 기존 움직임을 멈춘다.
        Stop();

        if (speed < PanStartSpeed)
        {
            return false;
        }

        if (speed > PanMaxSpeed)
        {
            // 이동 방향은 유지하면서 속력만 제한한다.
            const double scale = PanMaxSpeed / speed;
            velocity.m_x *= scale;
            velocity.m_y *= scale;
        }

        m_state = State::PanInertia;
        m_velocity = velocity;

        return true;
    }

    bool CameraAnimation::Update(Camera& camera, double deltaSeconds) noexcept
    {
        if (m_state == State::Idle)
        {
            return false;
        }

        if (!std::isfinite(deltaSeconds) || deltaSeconds <= 0.0)
        {
            return true;
        }

        if (m_state == State::Zoom)
        {
            return UpdateZoom(camera, deltaSeconds);
        }

        return UpdatePanInertia(camera, deltaSeconds);
    }

    void CameraAnimation::Stop() noexcept
    {
        // 현재 카메라 위치는 유지한다. 다음 시작 시 해당 상태의 값을 모두 덮어쓴다.
        m_state = State::Idle;
    }

    void CameraAnimation::SetZoomEnabled(bool enabled) noexcept
    {
        m_zoomEnabled = enabled;
        if (!enabled && m_state == State::Zoom)
        {
            Stop();
        }
    }

    void CameraAnimation::SetInertiaEnabled(bool enabled) noexcept
    {
        m_inertiaEnabled = enabled;
        if (!enabled && m_state == State::PanInertia)
        {
            Stop();
        }
    }

    bool CameraAnimation::UpdateZoom(Camera& camera, double deltaSeconds) noexcept
    {
        m_zoom.m_elapsedSeconds = (std::min)(m_zoom.m_elapsedSeconds + deltaSeconds, ZoomDuration);
        if (m_zoom.m_elapsedSeconds >= ZoomDuration)
        {
            camera.SetZoomAt(m_zoom.m_viewPoint, m_zoom.m_targetZoom);
            Stop();

            return false;
        }

        // 입력에 즉시 반응하고 목표에 가까워질수록 부드럽게 감속한다.
        const double progress = m_zoom.m_elapsedSeconds / ZoomDuration;
        const double remaining = 1.0 - progress;
        const double easedProgress = 1.0 - remaining * remaining;
        const double zoom = std::lerp(m_zoom.m_startZoom, m_zoom.m_targetZoom, easedProgress);
        camera.SetZoomAt(m_zoom.m_viewPoint, zoom);

        return true;
    }

    bool CameraAnimation::UpdatePanInertia(Camera& camera, double deltaSeconds) noexcept
    {
        const double speed = std::hypot(m_velocity.m_x, m_velocity.m_y);
        if (speed <= PanStopSpeed)
        {
            Stop();

            return false;
        }

        // 프레임 도중 정지 속도에 도달하면 그 시점까지만 이동한다.
        const double secondsUntilStop = std::log(speed / PanStopSpeed) / PanDecayRate;
        const double stepSeconds = (std::min)(deltaSeconds, secondsUntilStop);

        // 지수 감속하는 속도를 시간 구간 전체에 대해 적분한다.
        const double distanceFactor = -std::expm1(-PanDecayRate * stepSeconds) / PanDecayRate;
        const Point2D viewDelta
        {
            m_velocity.m_x * distanceFactor,
            m_velocity.m_y * distanceFactor
        };

        if (!camera.PanBy(viewDelta) || deltaSeconds >= secondsUntilStop)
        {
            Stop();

            return false;
        }

        const double decay = std::exp(-PanDecayRate * stepSeconds);
        m_velocity.m_x *= decay;
        m_velocity.m_y *= decay;

        return true;
    }
}
