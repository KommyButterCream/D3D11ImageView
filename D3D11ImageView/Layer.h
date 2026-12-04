#pragma once

#include <d3d11.h> // for ID3D11Device, HRESULT

#include "FrameContext.h"

namespace D3D11ImageView
{
    enum class RenderApi
    {
        D3D11,
        D2D
    };

    class Layer
    {
    public:
        Layer() = default;
        virtual ~Layer() noexcept = default;

        // 레이어 객체의 복사와 이동을 금지해 소유 관계를 명확히 한다.
        Layer(const Layer&) = delete;
        Layer& operator=(const Layer&) = delete;
        Layer(Layer&&) = delete;
        Layer& operator=(Layer&&) = delete;

    public:
        [[nodiscard]] virtual RenderApi GetRenderApi() const noexcept
        {
            return RenderApi::D3D11;
        }

        // 초기화 중 필요한 GPU 자원 생성
        virtual HRESULT Initialize(ID3D11Device& device) = 0;

        // 프레임 정보는 호출 중에만 사용하고 보관하지 않음
        virtual HRESULT Render(const FrameContext& frameContext) = 0;

        // 부분 초기화 상태나 반복 호출에도 안전하게 정리
        virtual void Shutdown() noexcept = 0;

        void SetVisible(bool visible) noexcept
        {
            m_visible = visible;
        }

        [[nodiscard]] bool IsVisible() const noexcept
        {
            return m_visible;
        }

    private:
        bool m_visible = true;
    };
}
