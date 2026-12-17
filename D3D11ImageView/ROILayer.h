#pragma once

#include <d2d1_1.h>    // for ID2D1SolidColorBrush
#include <wrl/client.h> // for Microsoft::WRL::ComPtr

#include "Camera.h"
#include "Layer.h"
#include "ROIData.h"

#include <optional> // for std::optional
#include <cstddef> // for std::size_t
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

        HRESULT Edit(const EditRequest& request, const Camera& camera, Point2D point, double dpi, ROIId& flags) noexcept;

        // --- 선택 상태 ---
        HRESULT SetSelectedROI(ROIId id) noexcept;
        [[nodiscard]] ROIId GetSelectedROI() const noexcept;

    private:
        // --- 선택 표시 그리기 ---
        void DrawSelectionHandle(const FrameContext& frameContext, Point2D imagePoint, bool active = false);

    private:
        enum class Drag { None, Create, Move, Resize, Vertex, Polygon };
        struct Change
        {
            std::size_t m_index;
            std::optional<ROIData> m_before;
            std::optional<ROIData> m_after;
            ROIId m_previous;
            ROIId m_next;
        };

        void CancelEdit() noexcept;
        void ResetHistory() noexcept;
        HRESULT Commit(std::size_t index, const ROIData* next);
        void Apply(const Change& change, bool forward);
        HRESULT HandleEdit(const EditRequest& request, const Camera& camera, Point2D point, double dpi, ROIId& flags);
        void Preview(const FrameContext& frame);

        ROIEditMode m_mode = ROIEditMode::Select;
        Drag m_drag = Drag::None;
        ROIData m_preview{};
        Point2D m_anchor{}, m_cursor{};
        std::size_t m_index = 0;
        int m_edges = 0;
        std::optional<std::size_t> m_vertex;
        ROIId m_nextId = 1;
        ROIVisitor m_listener = nullptr;
        void* m_user = nullptr;
        std::vector<Change> m_history;
        std::size_t m_position = 0;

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