#pragma once

#include "ROITypes.h"

namespace D3D11ImageView
{
    bool IsValidROIStyle(const ROIStyle& style) noexcept;
    bool IsValidROIShape(const ROIShapeView& shape) noexcept;
    bool IsValidROIInput(const ROIInput& input) noexcept;
}