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

    // DLL과 호스트는 호환되는 MSVC ABI와 동일 구성의 DLL 런타임(/MDd 또는 /MD)을 사용한다.
    class Layer
    {
    public:
        Layer() = default;
        // 초기화 전 등록 거부 시 Shutdown 없이 파괴될 수 있으므로 소멸자도 자원을 정리한다.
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

        // Engine이 등록 중 호출한다. 실패 원인은 HRESULT로 반환한다.
        // Initialize/Render의 C++ 예외는 엔진이 HRESULT로 변환한다.
        virtual HRESULT Initialize(ID3D11Device& device) = 0;

        // 프레임 참조는 호출 중에만 사용한다. D2D BeginDraw/EndDraw는 Engine이 담당한다.
        // PushAxisAlignedClip/PushLayer는 실패나 예외가 발생해도 대응하는 Pop으로 정리한다.
        // 콜백 중 Engine의 Render/Shutdown/AddLayer를 다시 호출하지 않는다.
        virtual HRESULT Render(const FrameContext& frameContext) = 0;

        // 부분 초기화와 반복 호출에도 안전해야 한다. 소멸자에서도 소유 자원을 정리한다.
        // Shutdown, 소멸자, GetRenderApi는 noexcept 계약을 지켜야 한다.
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
