#define WIN32_LEAN_AND_MEAN
#define NOMINMAX

#include <Windows.h> // for Win32 창 및 메시지 API
#include <windowsx.h> // for GET_X_LPARAM, GET_Y_LPARAM
#include <objbase.h> // for CoInitializeEx, CoUninitialize, COINIT_APARTMENTTHREADED


#include "Engine.h"
#include "ImageData.h"
#include "ImageLoader.h"

#include <cstdio>    // for std::fprintf, stderr
#include <cstdint> // for std::uint8_t
#include <span>    // for std::span
#include <cmath> // for std::pow

namespace
{
    struct WindowState
    {
        // main 에서 소유하는 Engine을 빌려 사용
        D3D11ImageView::Engine* m_engine = nullptr;

        bool m_panning = false;
        POINT m_lastMousePosition{};
    };

    class ComApartment
    {
    public:
        ComApartment() noexcept
            : m_result(CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED))
        {
        }

        ~ComApartment() noexcept
        {
            // S_OK와 S_FALSE 모두 성공한 초기화 호출이므로 대응하는 해제가 필요하다.
            if (SUCCEEDED(m_result))
            {
                CoUninitialize();
            }
        }

        ComApartment(const ComApartment&) = delete;
        ComApartment& operator=(const ComApartment&) = delete;
        ComApartment(ComApartment&&) = delete;
        ComApartment& operator=(ComApartment&&) = delete;

        HRESULT GetResult() const noexcept
        {
            return m_result;
        }

    private:
        HRESULT m_result;
    };

    constexpr wchar_t WindowClassName[] = L"D3D11ImageView";

    void ReportError(const char* operation, DWORD error)
    {
        // 정리 작업으로 오류 코드가 바뀌기 전에 실패 지점에서 GetLastError를 전달한다.
        std::fprintf(stderr, "%s failed (Win32 error %lu).\n",
            operation, static_cast<unsigned long>(error));
    }

    void UpdatePan(HWND window, WindowState& state, POINT currentPosition)
    {
        const D3D11ImageView::Point2D viewDelta
        {
            static_cast<double>(currentPosition.x) - static_cast<double>(state.m_lastMousePosition.x),
            static_cast<double>(currentPosition.y) - static_cast<double>(state.m_lastMousePosition.y)
        };

        state.m_lastMousePosition = currentPosition;

        if (state.m_engine != nullptr && state.m_engine->PanBy(viewDelta))
        {
            InvalidateRect(window, nullptr, FALSE);
        }
    }

    void StopPan(HWND window, WindowState& state)
    {
        // ReleaseCapture 중 메시지가 다시 들어올 수 있으므로 상태를 먼저 정리
        state.m_panning = false;

        if (GetCapture() == window)
        {
            ReleaseCapture();
        }
    }

    LRESULT CALLBACK WindowProc(HWND window, UINT message, WPARAM wParam, LPARAM lParam)
    {
        auto* state = reinterpret_cast<WindowState*>(GetWindowLongPtrW(window, GWLP_USERDATA));
        auto* engine = state != nullptr ? state->m_engine : nullptr;

        switch (message)
        {
        case WM_PAINT:
        {
            PAINTSTRUCT paint{};
            BeginPaint(window, &paint);

            HRESULT result = S_OK;

            if (engine != nullptr && !IsIconic(window))
            {
                result = engine->Render();
            }

            // 렌더링 실패 여부와 관계없이 페인트 처리를 마무리한다.
            EndPaint(window, &paint);

            if (FAILED(result))
            {
                std::fprintf(stderr,
                    "Rendering failed (HRESULT: 0x%08lX).\n",
                    static_cast<unsigned long>(result));

                PostQuitMessage(1);
            }

            return 0;
        }

        case WM_SIZE:
        {
            // 창 생성 중에는 아직 Engine이 연결되지 않을 수 있다.
            if (engine == nullptr || wParam == SIZE_MINIMIZED)
            {
                return 0;
            }

            RECT clientRect{};
            if (!GetClientRect(window, &clientRect))
            {
                ReportError("GetClientRect", GetLastError());
                PostQuitMessage(1);
                return 0;
            }

            const UINT width = static_cast<UINT>(clientRect.right - clientRect.left);
            const UINT height = static_cast<UINT>(clientRect.bottom - clientRect.top);

            if (width == 0 || height == 0)
            {
                return 0;
            }

            const HRESULT result = engine->Resize(width, height);
            if (FAILED(result))
            {
                std::fprintf(stderr,
                    "Resize failed (HRESULT: 0x%08lX).\n",
                    static_cast<unsigned long>(result));

                PostQuitMessage(1);
                return 0;
            }

            // 새 백 버퍼는 다시 그려야 하므로 전체 영역의 갱신을 요청한다.
            InvalidateRect(window, nullptr, FALSE);
            return 0;
        }

        case WM_KEYDOWN:
        {
            if (engine == nullptr)
            {
                return DefWindowProcW(window, message, wParam, lParam);
            }

            bool updated = false;

            switch (wParam)
            {
            case 'F':
                updated = engine->FitImage();
                break;

            case '1':
            case VK_NUMPAD1:
                updated = engine->ActualSize();
                break;

            default:
                return DefWindowProcW(window, message, wParam, lParam);
            }

            if (updated)
            {
                // Camera 변경 결과는 다음 WM_PAINT에서 화면에 반영한다.
                InvalidateRect(window, nullptr, FALSE);
            }
            return 0;
        }

        case WM_MOUSEWHEEL:
        {
            if (engine == nullptr)
            {
                return DefWindowProcW(window, message, wParam, lParam);
            }

            const int wheelDelta = GET_WHEEL_DELTA_WPARAM(wParam);
            if (wheelDelta == 0)
            {
                return 0;
            }

            // 휠 메시지 위치는 화면 좌표이므로 클라이언트 좌표로 변환
            POINT mousePoint = { GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam) };

            if (!ScreenToClient(window, &mousePoint))
            {
                ReportError("ScreenToClient", GetLastError());
                return 0;
            }

            RECT clientRect{};
            if (!GetClientRect(window, &clientRect))
            {
                ReportError("GetClientRect", GetLastError());
                return 0;
            }

            // 포커스 때문에 창 밖에서 전달된 휠 입력은 무시
            if (!PtInRect(&clientRect, mousePoint))
            {
                return 0;
            }

            const D3D11ImageView::Point2D viewPoint
            {
                static_cast<double>(mousePoint.x),
                static_cast<double>(mousePoint.y)
            };

            const double wheelSteps = static_cast<double>(wheelDelta) / WHEEL_DELTA;
            const double factor = std::pow(1.2, wheelSteps);

            if (engine->ZoomAt(viewPoint, factor))
            {
                InvalidateRect(window, nullptr, FALSE);
            }

            return 0;
        }

        case WM_RBUTTONDOWN:
        {
            if (state == nullptr || engine == nullptr)
            {
                return DefWindowProcW(window, message, wParam, lParam);
            }

            SetFocus(window);
            SetCapture(window);

            // SetCapture의 반환값은 성공 여부가 아니라 이전 캡처 창이다.
            if (GetCapture() != window)
            {
                state->m_panning = false;
                return 0;
            }

            state->m_lastMousePosition = { GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam) };

            state->m_panning = true;

            return 0;
        }

        case WM_MOUSEMOVE:
        {
            if (state == nullptr || !state->m_panning)
            {
                return DefWindowProcW(window, message, wParam, lParam);
            }

            if (GetCapture() != window || (wParam & MK_RBUTTON) == 0)
            {
                StopPan(window, *state);
                return 0;
            }

            const POINT currentPosition = { GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam) };

            UpdatePan(window, *state, currentPosition);

            return 0;
        }

        case WM_RBUTTONUP:
        {
            if (state != nullptr && state->m_panning)
            {
                if (GetCapture() == window)
                {
                    // 마지막 이동 메시지 이후 버튼을 놓은 위치까지 반영한다.
                    const POINT currentPosition = { GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam) };

                    UpdatePan(window, *state, currentPosition);
                }

                StopPan(window, *state);
            }

            return 0;
        }

        case WM_CAPTURECHANGED:
        {
            // 다른 창이 캡처를 가져갔거나 캡처가 해제되면 드래그 상태 종료
            // 캡처는 이미 해제되거나 다른 창으로 넘어간 상태다.
            if (state != nullptr)
            {
                state->m_panning = false;
            }

            return 0;
        }

        case WM_CANCELMODE:
        {
            // 대화상자 표시 등으로 현재 입력 동작이 취소되면 종료
            if (state != nullptr)
            {
                StopPan(window, *state);
            }

            return DefWindowProcW(window, message, wParam, lParam);
        }

        case WM_KILLFOCUS:
        {
            // 다른 창으로 포커스를 옮기면 종료
            if (state != nullptr)
            {
                StopPan(window, *state);
            }

            return DefWindowProcW(window, message, wParam, lParam);
        }

        case WM_ERASEBKGND:
            // 배경 전체를 D3D로 그리므로 GDI 배경 지우기를 생략한다.
            return 1;

        case WM_DESTROY:
            // WM_QUIT은 창에 전달되지 않고 스레드의 메시지 루프를 종료한다.
            PostQuitMessage(0);
            return 0;

        case WM_NCDESTROY:
            // 창이 제거될 때 빌린 창 상태 포인터도 지운다.
            SetWindowLongPtrW(window, GWLP_USERDATA, 0);
            return DefWindowProcW(window, message, wParam, lParam);

        default:
            // 기본 처리
            return DefWindowProcW(window, message, wParam, lParam);
        }
    }
}

int main()
{
    ComApartment comApartment;

    const HRESULT comResult = comApartment.GetResult();
    if (FAILED(comResult))
    {
        std::fprintf(stderr,
            "COM initialization failed (HRESULT: 0x%08lX).\n",
            static_cast<unsigned long>(comResult));
        return 1;
    }

    D3D11ImageView::Engine engine;

    WindowState windowState{};
    windowState.m_engine = &engine;

    const HINSTANCE instance = GetModuleHandleW(nullptr);
    if (instance == nullptr)
    {
        ReportError("GetModuleHandleW", GetLastError());
        return 1;
    }

    const HCURSOR cursor = LoadCursorW(nullptr, IDC_ARROW);
    if (cursor == nullptr)
    {
        ReportError("LoadCursorW", GetLastError());
        return 1;
    }

    WNDCLASSEXW windowClass{};
    windowClass.cbSize = sizeof(windowClass);
    windowClass.lpfnWndProc = WindowProc;
    windowClass.hInstance = instance;
    windowClass.hCursor = cursor;
    windowClass.hbrBackground = nullptr;
    windowClass.lpszClassName = WindowClassName;

    if (RegisterClassExW(&windowClass) == 0)
    {
        ReportError("RegisterClassExW", GetLastError());
        return 1;
    }

    constexpr DWORD windowStyle = WS_OVERLAPPEDWINDOW;
    RECT windowRect{ 0, 0, 1280, 720 };
    if (!AdjustWindowRectEx(&windowRect, windowStyle, FALSE, 0))
    {
        ReportError("AdjustWindowRectEx", GetLastError());
        UnregisterClassW(WindowClassName, instance);
        return 1;
    }

    const HWND window = CreateWindowExW(
        0, WindowClassName, L"D3D11ImageView - Stage 0", windowStyle,
        CW_USEDEFAULT, CW_USEDEFAULT,
        windowRect.right - windowRect.left, windowRect.bottom - windowRect.top,
        nullptr, nullptr, instance, nullptr);

    if (window == nullptr)
    {
        ReportError("CreateWindowExW", GetLastError());
        UnregisterClassW(WindowClassName, instance);
        return 1;
    }

    const HRESULT initializeResult = engine.Initialize(window);
    if (FAILED(initializeResult))
    {
        std::fprintf(stderr,
            "Engine initialization failed (HRESULT: 0x%08lX).\n",
            static_cast<unsigned long>(initializeResult));

        engine.Shutdown();
        DestroyWindow(window);
        UnregisterClassW(WindowClassName, instance);
        return 1;
    }

    {
        D3D11ImageView::ImageData image;

        // 실제 존재하는 PNG 또는 JPEG 파일의 절대 경로로 변경한다.
        constexpr wchar_t imagePath[] = LR"(C:\RYLYNN\Workspace\sample.png)";

        const HRESULT loadResult = D3D11ImageView::LoadImageFile(imagePath, image);

        if (FAILED(loadResult))
        {
            std::fprintf(stderr,
                "Image loading failed (HRESULT: 0x%08lX).\n",
                static_cast<unsigned long>(loadResult));

            engine.Shutdown();
            DestroyWindow(window);
            UnregisterClassW(WindowClassName, instance);
            return 1;
        }

        const HRESULT imageResult = engine.SetImageBGRA8(
            image.m_width,
            image.m_height,
            image.m_stride,
            std::span<const std::uint8_t>{ image.m_pixels });

        if (FAILED(imageResult))
        {
            std::fprintf(stderr,
                "Image upload failed (HRESULT: 0x%08lX).\n",
                static_cast<unsigned long>(imageResult));

            engine.Shutdown();
            DestroyWindow(window);
            UnregisterClassW(WindowClassName, instance);
            return 1;
        }
    }

    SetLastError(ERROR_SUCCESS);

    const LONG_PTR previousValue = SetWindowLongPtrW(
        window,
        GWLP_USERDATA,
        reinterpret_cast<LONG_PTR>(&windowState));

    if (previousValue == 0)
    {
        const DWORD error = GetLastError();

        if (error != ERROR_SUCCESS)
        {
            ReportError("SetWindowLongPtrW", error);

            engine.Shutdown();
            DestroyWindow(window);
            UnregisterClassW(WindowClassName, instance);
            return 1;
        }
    }

    ShowWindow(window, SW_SHOW);
    InvalidateRect(window, nullptr, FALSE);
    UpdateWindow(window);

    MSG message{};
    int exitCode = 0;
    for (;;)
    {
        // GetMessage는 메시지 수신(양수), WM_QUIT(0), 오류(-1)를 구분해야 한다.
        const BOOL result = GetMessageW(&message, nullptr, 0, 0);
        if (result == -1)
        {
            ReportError("GetMessageW", GetLastError());
            exitCode = 1;
            break;
        }
        if (result == 0)
        {
            exitCode = static_cast<int>(message.wParam);
            break;
        }

        TranslateMessage(&message);
        DispatchMessageW(&message);
    }

    // 오류로 루프를 빠져나왔다면 창이 아직 남아 있을 수 있다.
    if (IsWindow(window))
    {
        // 창 정리 중 메시지가 와도 종료된 엔진을 호출하지 않도록 연결을 끊는다.
        SetWindowLongPtrW(window, GWLP_USERDATA, 0);
    }

    engine.Shutdown();

    if (IsWindow(window))
    {
        DestroyWindow(window);
    }

    if (!UnregisterClassW(WindowClassName, instance))
    {
        ReportError("UnregisterClassW", GetLastError());
        exitCode = 1;
    }

    return exitCode;
}
