#pragma once

#include <d2d1.h> // for D2D1_COLOR_F

#include <ShapeType/Rect2.h>
#include <ShapeType/PolygonView.h>

#include <cstdint> // for std::uint64_t
#include <variant> // for std::variant

namespace D3D11ImageView
{
    using ROIId = std::uint64_t;

    inline constexpr ROIId InvalidROIId = 0;
    
    // 폴리곤의 꼭짓점은 빌려 사용, 입력 호출 중 수명을 유지
    using ROIShapeView = std::variant<Core::ShapeType::Rect2d, Core::ShapeType::PolygonView2d>;

    struct ROIStyle
    {
        // RGBA는 0~1 범위이며 알파를 미리 곱하지 않는다.
        D2D1_COLOR_F m_strokeColor{ 0.0f, 1.0f, 0.0f, 1.0f };
        D2D1_COLOR_F m_fillColor{ 0.0f, 1.0f, 0.0f, 0.15f };

        float m_strokeWidth = 2.0f;
        bool m_fillEnabled = false;
    };

    // 사용자가 DLL 에 입력 전달 용도, 내부에서는 ROIData 를 사용
    struct ROIInput
    {
        ROIId m_id = InvalidROIId;

        ROIShapeView m_shape = Core::ShapeType::Rect2d{};
        ROIStyle m_style{};

        bool m_visible = true;
        bool m_selectable = true;
    };

    enum class ROIEditMode { Select, Edit, Rectangle, Polygon };
    enum class ROIChange { Created, Updated, Deleted, Snapshot };

    // 렌더 스레드에서 호출한다. 꼭짓점은 호출 중에만 유효하며 UI를 기다리지 않는다.
    using ROIVisitor = void (*)(ROIChange change, const ROIInput& roi, void* userData) noexcept;
}
