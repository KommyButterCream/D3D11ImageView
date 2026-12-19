#pragma once

#include "Camera.h"
#include "Layer.h"
#include "ROI.h"

#include <d2d1_1.h>     // for ID2D1SolidColorBrush
#include <wrl/client.h> // for Microsoft::WRL::ComPtr

#include <cstddef>  // for std::size_t
#include <optional> // for std::optional
#include <vector>   // for std::vector

namespace D3D11ImageView
{
    class ROILayer final : public Layer
    {
    public:
        ROILayer() = default;
        ~ROILayer() noexcept override;

        // --- 레이어 수명과 렌더링 --- //
        RenderApi GetRenderApi() const noexcept override
        {
            return RenderApi::D2D;
        }

        HRESULT Initialize(ID3D11Device& device) override;
        HRESULT Render(const FrameContext& frameContext) override;
        void Shutdown() noexcept override;

        // --- ROI 목록 관리 --- //
        HRESULT AddROI(ROIInfo&& data) noexcept;
        HRESULT UpdateROI(ROIInfo&& data) noexcept;
        HRESULT RemoveROI(ROIId id) noexcept;
        void ClearROIs() noexcept;

        // viewPoint는 화면 픽셀 좌표, toleranceDip는 경계 밖 허용 거리다.
        [[nodiscard]] ROIId HitTest(
            const Camera& camera,
            Point2D viewPoint,
            double dpiScale,
            double toleranceDip = 4.0) const noexcept;

        HRESULT QueryROI(
            ROIQuery query,
            ROIId id,
            ROIVisitor visitor,
            void* user) const noexcept;

        // --- 편집 · 알림 --- //
        HRESULT SetROIEditMode(ROIEditMode mode) noexcept;
        HRESULT SetROIChangeCallback(ROIVisitor visitor, void* user) noexcept;
        HRESULT Edit(
            EditAction action,
            const Camera& camera,
            Point2D point,
            double dpi) noexcept;

        // --- 선택 상태 --- //
        HRESULT SetSelectedROI(ROIId id) noexcept;
        [[nodiscard]] ROIId GetSelectedROI() const noexcept;

    private:
        // --- 선택 표시 그리기 --- //
        std::optional<Point2D> m_hoverPoint;

        HRESULT DrawShape(
            const FrameContext& frame,
            const ROIInfo& item,
            D2D1_COLOR_F color,
            float width);

        HRESULT DrawRectangle(
            const FrameContext& frameContext,
            const ROIInfo& item,
            D2D1_COLOR_F strokeColor,
            float strokeWidth);

        HRESULT DrawPolygon(
            const FrameContext& frameContext,
            const ROIInfo& item,
            D2D1_COLOR_F strokeColor,
            float strokeWidth);

        void DrawSelectionHandle(const FrameContext& frameContext, Point2D imagePoint, bool active = false);

    private:
        enum class Drag
        {
            None,
            Create,
            Move,
            Resize,
            Vertex
        };

        struct EditState
        {
            Drag m_drag = Drag::None;
            ROIInfo m_preview{};
            Point2D m_anchor{};
            std::size_t m_index = 0;
            int m_edges = 0;
            std::optional<std::size_t> m_vertex;
        };

        HRESULT BeginEdit(const Camera& camera, Point2D view, double dpi);
        HRESULT UpdateEdit(Point2D point);
        HRESULT EndEdit(Point2D point);
        HRESULT DeleteSelected();
        void CancelEdit() noexcept;
        void NotifyEdit(ROIChange change, const ROIInfo& item) const;

        ROIEditMode m_mode = ROIEditMode::Select;
        EditState m_edit{};
        ROIId m_nextId = 1;
        ROIVisitor m_changeCallback = nullptr;
        void* m_changeUserData = nullptr;

        // --- ROI 데이터 --- //
        // 등록 순서로 그리며, 뒤쪽 항목을 위에 표시한다.
        std::vector<ROIInfo> m_items;

        // 선택은 항목 주소 대신 ID로 유지한다.
        ROIId m_selectedId = InvalidROIId;

        // 색상만 바꿔 모든 ROI의 채우기와 윤곽선에 재사용한다.
        Microsoft::WRL::ComPtr<ID2D1SolidColorBrush> m_brush;

        // --- 레이어 상태 --- //
        bool m_initialized = false;
    };
}
