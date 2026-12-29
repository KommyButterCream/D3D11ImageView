#pragma once

#include "Camera.h"

#include <d3d11.h>  // for ID3D11DeviceContext
#include <d2d1_1.h> // for ID2D1DeviceContext
#include <dwrite.h> // for IDWriteFactory

#include <cstdint> // for std::uint32_t, std::uint64_t

namespace D3D11ImageView
{
	// 참조 대상은 DLL이 소유하며 레이어는 렌더링 호출 중에만 사용한다.
	struct FrameContext
	{
		ID3D11DeviceContext& m_context;
		const Camera& m_camera;

		// 현재 출력 윈도우 영역의 픽셀 크기
		std::uint32_t m_viewWidth = 0;
		std::uint32_t m_viewHeight = 0;

		ID2D1DeviceContext& m_d2dContext;
		IDWriteFactory& m_writeFactory;

		// DIP 단위의 화면 크기를 픽셀로 변환하는 배율이다.
		float m_dpiScale = 1.0f;

		// 현재 표시 중인 CPU 원본의 식별자다. 지정하지 않은 입력은 0이다.
		std::uint64_t m_frameId = 0;
	};
}
