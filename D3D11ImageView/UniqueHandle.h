#pragma once

#include <Windows.h> // for HANDLE, INVALID_HANDLE_VALUE, CloseHandle

#include <memory> // for std::unique_ptr

namespace D3D11ImageView
{
    struct HandleCloser
    {
        void operator()(HANDLE handle) const noexcept
        {
            if (handle != nullptr && handle != INVALID_HANDLE_VALUE)
            {
                CloseHandle(handle);
            }
        }
    };

    // CloseHandle로 해제하는 소유 핸들에서만 사용
    using UniqueHandle = std::unique_ptr<void, HandleCloser>;
}
