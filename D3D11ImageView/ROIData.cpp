#include "ROIData.h"
#include "ROIValidation.h"

#include <new>       // for std::bad_alloc
#include <stdexcept> // for std::length_error
#include <utility>   // for std::move
#include <variant>   // for std::get_if

namespace D3D11ImageView
{
    HRESULT CopyROIInput(const ROIInput& input, ROIData& output) noexcept
    {
        if (!IsValidROIInput(input))
        {
            return E_INVALIDARG;
        }

        try
        {
            ROIData copied{};
            copied.m_id = input.m_id;
            copied.m_style = input.m_style;
            copied.m_visible = input.m_visible;
            copied.m_selectable = input.m_selectable;

            if (const auto* rectangle = std::get_if<Core::ShapeType::Rect2d>(&input.m_shape))
            {
                copied.m_shape = *rectangle;
            }
            else if (const auto* polygon = std::get_if<Core::ShapeType::PolygonView2d>(&input.m_shape))
            {
                // 생성자가 외부 배열의 꼭짓점을 자체 버퍼로 복사한다.
                copied.m_shape = Core::ShapeType::Polygon2d(*polygon);
            }
            else
            {
                return E_INVALIDARG;
            }

            // 복사가 모두 성공한 뒤에만 기존 출력을 교체한다.
            output = std::move(copied);

            return S_OK;
        }
        catch (const std::bad_alloc&)
        {
            return E_OUTOFMEMORY;
        }
        catch (const std::length_error&)
        {
            return E_INVALIDARG;
        }
        catch (...)
        {
            return E_FAIL;
        }
    }
}