#pragma once

#include <d2d1_1.h>    // for ID2D1SolidColorBrush
#include <wrl/client.h> // for Microsoft::WRL::ComPtr

#include "Camera.h"
#include "Layer.h"
#include "ROIData.h"

#include <vector> // for std::vector

namespace D3D11ImageView
{
    class ROILayer final : public Layer
    {
    public:
        ROILayer() = default;
        ~ROILayer() noexcept override;

        // --- 레이어 수명과 렌더링 ---

        RenderApi GetRenderApi() const noexcept override
        {
            return RenderApi::D2D;
        }

        HRESULT Initialize(ID3D11Device& device) override;
        HRESULT Render(const FrameContext& frameContext) override;
        void Shutdown() noexcept override;

        HRESULT AddROI(ROIData&& data) noexcept;
        HRESULT UpdateROI(ROIData&& data) noexcept;
        HRESULT RemoveROI(ROIId id) noexcept;
        void ClearROIs() noexcept;

        // viewPoint는 화면 픽셀 좌표, toleranceDip는 경계 밖 허용 거리다.
        [[nodiscard]] ROIId HitTest(
            const Camera& camera,
            Point2D viewPoint,
            double dpiScale,
            double toleranceDip = 4.0) const noexcept;

        // --- 선택 상태 ---
        HRESULT SetSelectedROI(ROIId id) noexcept;
        [[nodiscard]] ROIId GetSelectedROI() const noexcept;

    private:
        // --- 선택 표시 그리기 ---
        void DrawSelectionHandle(const FrameContext& frameContext, Point2D imagePoint);

    private:
        // --- ROI 데이터 ---

        // 등록 순서로 그리며, 뒤쪽 항목을 위에 표시한다.
        std::vector<ROIData> m_items;

        // 선택은 항목 주소 대신 ID로 유지한다.
        ROIId m_selectedId = InvalidROIId;

        // 색상만 바꿔 모든 ROI의 채우기와 윤곽선에 재사용한다.
        Microsoft::WRL::ComPtr<ID2D1SolidColorBrush> m_brush;

        // --- 레이어 상태 ---

        bool m_initialized = false;
    };
}