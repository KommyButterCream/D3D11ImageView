#pragma once

#include "Camera.h"

#include <chrono> // for std::chrono::steady_clock, std::chrono::duration
#include <deque>  // for std::deque

namespace D3D11ImageView
{
    class PanVelocity
    {
    private:
        using Clock = std::chrono::steady_clock;

        struct Sample
        {
            Point2D m_position{};
            Clock::time_point m_time{};
        };

        static constexpr double SampleWindowSeconds = 0.08; // = 80 ms

    public:
        void Reset()
        {
            m_samples.clear();
        }

        // 새로운 기록을 추가하고 오래된 기록을 정리
        void AddSample(Point2D viewPosition)
        {
            const auto now = Clock::now();

            m_samples.push_back({viewPosition, now});

            // 최근 구간만 남기되 가장 최근 위치는 유지한다.
            while (m_samples.size() > 1)
            {
                // 가장 오래된 기록이 지금으로부터 얼마나 오래되었는지 경과 시간 계산
                const double ageSeconds = std::chrono::duration<double>(now - m_samples.front().m_time).count();

                if (ageSeconds <= SampleWindowSeconds)
                {
                    // 가장 오래된 기록도 유효한 시간 범위 안에 있다.
                    // SampleWindowSeconds 이내의 기록이므로
                    // 제거할 필요가 없으므로 while 탈출
                    break;
                }

                // SampleWindowSeconds보다 오래된 기록이므로 제거한다.
                m_samples.pop_front();
            }
        }

        [[nodiscard]] Point2D GetVelocity() const
        {
            if (m_samples.size() < 2)
            {
                return {};
            }

            const auto& first = m_samples.front(); // 가장 오래된 기록
            const auto& last = m_samples.back(); // 가장 최신의 기록

            const double ageSeconds = std::chrono::duration<double>(Clock::now() - last.m_time).count();

            // 최신 기록이 너무 오래되었으면 속도를 사용하지 않는다.
            if (ageSeconds > SampleWindowSeconds)
            {
                return {};
            }

            // 실제 경과 시간 계산, first와 last 사이의 시간
            const double elapsedSeconds = std::chrono::duration<double>(last.m_time - first.m_time).count();

            if (elapsedSeconds <= 0.0)
            {
                return {};
            }

            return {(last.m_position.m_x - first.m_position.m_x) / elapsedSeconds,
                (last.m_position.m_y - first.m_position.m_y) / elapsedSeconds};
        }

    private:
        std::deque<Sample> m_samples;
    };
}
