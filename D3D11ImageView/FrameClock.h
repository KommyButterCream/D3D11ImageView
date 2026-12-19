#pragma once

#include <chrono> // for std::chrono::steady_clock, std::chrono::duration

namespace D3D11ImageView
{
    class FrameClock
    {
    public:
        void Reset() noexcept
        {
            m_previousTime = Clock::now();
        }

        [[nodiscard]] double Tick() noexcept
        {
            const auto now = Clock::now();

            const double deltaSeconds = std::chrono::duration<double>(now - m_previousTime).count();

            m_previousTime = now;

            return deltaSeconds;
        }

    private:
        using Clock = std::chrono::steady_clock;

        // 시스템 시각 변경의 영향을 받지 않는 시계로 경과 시간을 측정
        Clock::time_point m_previousTime = Clock::now();
    };
}
