#pragma once

#include "ROITypes.h"

#include <ShapeType/Polygon.h>

#include <variant> // for std::variant

namespace D3D11ImageView
{
    using ROIShape = std::variant<
        Core::ShapeType::Rect2d,
        Core::ShapeType::Polygon2d>;

    // DLL 내부에서 생성·이동·파괴·렌더링
    struct ROIData
    {
        ROIId m_id = InvalidROIId;

        ROIShape m_shape = Core::ShapeType::Rect2d{};
        ROIStyle m_style{};

        bool m_visible = true;
        bool m_selectable = true;
    };

    // 실패하면 output은 기존 값을 유지한다.
    HRESULT CopyROIInput(const ROIInput& input, ROIData& output) noexcept;
}