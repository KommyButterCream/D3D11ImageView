#pragma once

#include <Windows.h> // for HRESULT

#include "ImageData.h"

namespace D3D11ImageView
{
    // 호출 스레드의 COM 초기화가 필요하다. 실패 시 output은 유지한다.
    HRESULT LoadImageFile(const wchar_t* filePath, ImageData& output);
}