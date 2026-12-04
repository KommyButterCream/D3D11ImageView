#define WIN32_LEAN_AND_MEAN
#define NOMINMAX

#include <Windows.h> // for Win32 창 및 메시지 API
#include <windowsx.h> // for GET_X_LPARAM, GET_Y_LPARAM
#include <objbase.h> // for CoInitializeEx, CoUninitialize, COINIT_APARTMENTTHREADED


#include "Engine.h"
#include "CustomLayer.h"
#include "ImageData.h"
#include "ImageLoader.h"
#include "FrameClock.h"
#include "PanVelocity.h"

#include <cstdio>    // for std::fprintf, stderr
#include <cstdint> // for std::uint8_t
#include <span>    // for std::span
#include <cmath> // for std::pow
#include <memory> // for std::make_unique
#include <new>    // for std::bad_alloc

namespace
{
    struct WindowState
    {
        // main에서 소유하는 Engine을 빌려 사용
        D3D11ImageView::Engine* m_engine = nullptr;

        // 새로 그릴 필요가 있으면 활성화, WM_PAINT, 리사이즈, 애니메이션 등에서 활성화
        bool m_renderRequested = true;
        
        // 다음 프레임을 시작할 준비 신호가 확인되면 활성화, DXGI 핸들 대기에 성공한 코드에서 활성화
        bool m_frameReady = false;
        
        bool m_panning = false;
        bool m_inSizeMove = false; // 창 이동·크기 변경 중인가. 타이머 경로에서 사용
        bool m_occluded = false; // 이전 Present에서 표시 중단 상태를 받았는가
        ULONGLONG m_nextOcclusionCheck = 0; // 표시 재개 여부를 다시 확인할 시각

        POINT m_lastMousePosition{};

        D3D11ImageView::PanVelocity m_panVelocity;

        D3D11ImageView::FrameClock m_frameClock;
        bool m_clockRunning = false; // 연속 업데이트의 시간 측정을 시작했는가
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
    constexpr UINT_PTR SizeMoveTimerId = 1;
    constexpr UINT SizeMoveTimerIntervalMs = 16;
    constexpr ULONGLONG OcclusionCheckIntervalMs = 100;

    void ReportError(const char* operation, DWORD error)
    {
        // 정리 작업으로 오류 코드가 바뀌기 전에 실패 지점에서 GetLastError를 전달한다.
        std::fprintf(stderr, "%s failed (Win32 error %lu).\n",
            operation, static_cast<unsigned long>(error));
    }

    HRESULT TryRender(HWND window, WindowState& state)
    {
        if (state.m_engine == nullptr || !IsWindowVisible(window) || IsIconic(window))
        {
            // Engine 준비 X, 창이 숨김 상태, 창이 최소화 상태면 그리지 않는다.
            state.m_clockRunning = false;
            return S_OK;
        }

        if (state.m_occluded)
        {
            state.m_clockRunning = false;

            const ULONGLONG now = GetTickCount64();
            if (now < state.m_nextOcclusionCheck)
            {
                // 재확인 시각이 아직 안 됨
                return S_OK;
            }

            const HRESULT result = state.m_engine->TestPresent();

            if (result == DXGI_STATUS_OCCLUDED)
            {
                // 여전히 표시 중단이므로 다음 확인 시각을 100ms 뒤로 설정하고 반환
                state.m_nextOcclusionCheck = now + OcclusionCheckIntervalMs;
                return S_OK;
            }

            if (FAILED(result))
            {
                return result;
            }

            // 표시 가능한 상태가 되었으므로 플래그 업데이트
            state.m_occluded = false;
            state.m_renderRequested = true;
        }

        if (!state.m_renderRequested)
        {
            // 그릴 요청이 없으면 종료
            state.m_clockRunning = false;
            return S_OK;
        }

        if (!state.m_clockRunning)
        {
            // 처음 시작하는 업데이트인 경우 시간 리셋
            state.m_frameClock.Reset();
            state.m_clockRunning = true;
        }

        // 같은 프레임에 대해 신호를 두 번 기다리지 않도록 함
        if (!state.m_frameReady)
        {
            // 프레임 준비가 안 됐다면 즉시 확인
            const HANDLE handle = state.m_engine->GetFrameLatencyWaitableObject();
            const DWORD result = WaitForSingleObject(handle, 0);

            if (result == WAIT_TIMEOUT)
            {
                // 지금은 준비되지 않음
                return S_OK;
            }
            if (result == WAIT_FAILED)
            {
                // 대기 API 오류
                return HRESULT_FROM_WIN32(GetLastError());
            }
            if (result != WAIT_OBJECT_0)
            {
                // 오류
                return E_FAIL;
            }
            
            // 프레임 준비 완료
            state.m_frameReady = true;
        }
        
        // 여기까지 온 경우면 이번 프레임을 실행할 조건이 갖춰진 것

        const double deltaSeconds = state.m_frameClock.Tick();

        // 업데이트나 렌더링 도중 발생하는 새 요청을 유지하도록 먼저 지운다.
        state.m_renderRequested = false;
        state.m_frameReady = false;

        // 다음 프레임도 그려야 하는 경우 true, 아니면 false
        const bool needsNextFrame = state.m_engine->Update(deltaSeconds);

        if (needsNextFrame)
        {
            state.m_renderRequested = true;
        }
        else
        {
            // 연속 업데이트가 끝났으므로 다음 시작 시 기준 시간을 다시 잡는다.
            state.m_clockRunning = false;
        }

        // 현재 프레임을 그린다.
        const HRESULT result = state.m_engine->Render();

        if (result == DXGI_STATUS_OCCLUDED)
        {
            state.m_occluded = true;
            state.m_renderRequested = true;
            state.m_nextOcclusionCheck = GetTickCount64() + OcclusionCheckIntervalMs;

            return S_OK;
        }

        return result;
    }

    void UpdatePan(HWND window, WindowState& state, POINT currentPosition)
    {
        const D3D11ImageView::Point2D viewDelta
        {
            static_cast<double>(currentPosition.x) - static_cast<double>(state.m_lastMousePosition.x),
            static_cast<double>(currentPosition.y) - static_cast<double>(state.m_lastMousePosition.y)
        };

        state.m_lastMousePosition = currentPosition;

        state.m_panVelocity.AddSample(
            {
                static_cast<double>(currentPosition.x),
                static_cast<double>(currentPosition.y)
            });

        if (state.m_engine != nullptr && state.m_engine->PanBy(viewDelta))
        {
            InvalidateRect(window, nullptr, FALSE);
        }
    }

    void StopPan(HWND window, WindowState& state)
    {
        // ReleaseCapture 중 메시지가 다시 들어올 수 있으므로 상태를 먼저 정리
        state.m_panning = false;
        state.m_panVelocity.Reset();

        if (GetCapture() == window)
        {
            ReleaseCapture();
        }
    }

    void CancelInteraction(HWND window, WindowState& state)
    {
        StopPan(window, state);
        if (state.m_engine != nullptr)
        {
            state.m_engine->StopAnimation();
        }

        // 다음 조작은 새 시간 기준으로 시작하고 현재 카메라 상태를 다시 그린다.
        state.m_clockRunning = false;
        state.m_renderRequested = true;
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

            if (state != nullptr)
            {
                // 실제 렌더링은 프레임 준비를 확인한 TryRender에서 수행한다.
                state->m_renderRequested = true;
            }

            EndPaint(window, &paint);

            return 0;
        }

        case WM_SIZE:
        {
            // 창 생성 중에는 아직 Engine이 연결되지 않을 수 있다.
            if (state == nullptr || engine == nullptr)
            {
                return 0;
            }

            if (wParam == SIZE_MINIMIZED)
            {
                CancelInteraction(window, *state);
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

            // WM_PAINT가 처리되기 전에도 타이머가 새 크기로 그릴 수 있게 한다.
            state->m_renderRequested = true;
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

            case 'V':
            {
                // 키를 누르고 있을 때 발생하는 자동 반복 입력은 무시한다.
                if ((lParam & (static_cast<LPARAM>(1) << 30)) != 0)
                {
                    return 0;
                }

                updated = engine->SetImageVisible(!engine->IsImageVisible());
                break;
            }

            default:
                return DefWindowProcW(window, message, wParam, lParam);
            }

            if (updated)
            {
                // 카메라 또는 레이어 표시 상태 변경을 화면에 반영한다.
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
            
            // 휠 한 칸에 확대, 축소되는 양
            const double factor = std::pow(1.15, wheelSteps);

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

            engine->StopAnimation();
            state->m_clockRunning = false;
            state->m_lastMousePosition = { GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam) };

            state->m_panVelocity.Reset();
            state->m_panVelocity.AddSample(
                {
                    static_cast<double>(state->m_lastMousePosition.x),
                    static_cast<double>(state->m_lastMousePosition.y)
                }
            );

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
            if (state == nullptr || !state->m_panning)
            {
                return 0;
            }

            if (GetCapture() != window)
            {
                StopPan(window, *state);
                return 0;
            }

            const POINT currentPosition
            {
                GET_X_LPARAM(lParam),
                GET_Y_LPARAM(lParam)
            };

            // 버튼을 놓은 위치와 시각까지 속도 계산에 포함한다.
            UpdatePan(window, *state, currentPosition);

            const D3D11ImageView::Point2D releaseVelocity = state->m_panVelocity.GetVelocity();

            // 기록을 지우기 전에 구한 속도는 지역 변수에 보관되어 있다.
            StopPan(window, *state);

            if (engine != nullptr && engine->StartPanInertia(releaseVelocity))
            {
                // 드래그 시간과 분리해서 관성의 시간 측정을 시작한다.
                state->m_clockRunning = false;
                state->m_renderRequested = true;
                InvalidateRect(window, nullptr, FALSE);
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
                state->m_panVelocity.Reset();
            }

            return 0;
        }

        case WM_CANCELMODE:
        {
            // 대화상자 표시 등으로 현재 입력 동작이 취소되면 종료
            if (state != nullptr)
            {
                CancelInteraction(window, *state);
            }

            return DefWindowProcW(window, message, wParam, lParam);
        }

        case WM_KILLFOCUS:
        {
            // 다른 창으로 포커스를 옮기면 종료
            if (state != nullptr)
            {
                CancelInteraction(window, *state);
            }

            return DefWindowProcW(window, message, wParam, lParam);
        }

        case WM_SHOWWINDOW:
        {
            if (state != nullptr)
            {
                if (wParam == FALSE)
                {
                    CancelInteraction(window, *state);
                }
                else
                {
                    state->m_clockRunning = false;
                    state->m_renderRequested = true;
                    InvalidateRect(window, nullptr, FALSE);
                }
            }
            return DefWindowProcW(window, message, wParam, lParam);
        }

        case WM_ENTERSIZEMOVE:
        {
            if (state != nullptr)
            {
                state->m_inSizeMove = true;
                if (SetTimer(window, SizeMoveTimerId, SizeMoveTimerIntervalMs, nullptr) == 0)
                {
                    state->m_inSizeMove = false;
                    std::fprintf(stderr, "Size-move timer creation failed.\n");
                    PostQuitMessage(1);
                }
            }
            return 0;
        }

        case WM_TIMER:
        {
            if (wParam != SizeMoveTimerId)
            {
                return DefWindowProcW(window, message, wParam, lParam);
            }
            if (state != nullptr && state->m_inSizeMove)
            {
                const HRESULT result = TryRender(window, *state);
                if (FAILED(result))
                {
                    KillTimer(window, SizeMoveTimerId);
                    state->m_inSizeMove = false;
                    std::fprintf(stderr, "Rendering failed (HRESULT: 0x%08lX).\n",
                        static_cast<unsigned long>(result));
                    PostQuitMessage(1);
                }
            }
            return 0;
        }

        case WM_EXITSIZEMOVE:
        {
            KillTimer(window, SizeMoveTimerId);
            if (state != nullptr)
            {
                state->m_inSizeMove = false;
                state->m_renderRequested = true;
            }
            InvalidateRect(window, nullptr, FALSE);
            return 0;
        }

        case WM_ERASEBKGND:
            // 배경 전체를 D3D로 그리므로 GDI 배경 지우기를 생략한다.
            return 1;

        case WM_DESTROY:
            KillTimer(window, SizeMoveTimerId);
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
    engine.SetZoomAnimationEnabled(true);
    engine.SetPanInertiaEnabled(true);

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

    HRESULT addLayerResult = S_OK;
    try
    {
        addLayerResult = engine.AddLayer(
            std::make_unique<D3D11ImageView::CustomLayer>());
    }
    catch (const std::bad_alloc&)
    {
        // AddLayer에 진입하기 전 객체 생성이 실패할 수 있다.
        addLayerResult = E_OUTOFMEMORY;
    }

    if (FAILED(addLayerResult))
    {
        std::fprintf(stderr,
            "Custom layer registration failed (HRESULT: 0x%08lX).\n",
            static_cast<unsigned long>(addLayerResult));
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

    const HANDLE frameLatencyWaitableObject = engine.GetFrameLatencyWaitableObject();

    MSG message{};
    int exitCode = 0;
    bool running = true;

    while (running)
    {
        // 대기 중 도착한 입력까지 반영한 뒤 렌더링 여부를 판단한다.
        while (PeekMessageW(&message, nullptr, 0, 0, PM_REMOVE))
        {
            if (message.message == WM_QUIT)
            {
                exitCode = static_cast<int>(message.wParam);
                running = false;
                break;
            }

            TranslateMessage(&message);
            DispatchMessageW(&message);
        }

        if (!running)
        {
            break;
        }

        const HRESULT renderResult = TryRender(window, windowState);
        if (FAILED(renderResult))
        {
            std::fprintf(stderr, "Rendering failed (HRESULT: 0x%08lX).\n",
                static_cast<unsigned long>(renderResult));
            exitCode = 1;
            break;
        }

        const bool canRender = IsWindowVisible(window) && !IsIconic(window);
        const bool waitForFrame = canRender && !windowState.m_occluded &&
            windowState.m_renderRequested && !windowState.m_frameReady;

        // 1: 프레임 준비 신호와 메시지를 함께 기다림.
        // 0 : 프레임 신호는 기다리지 않고 메시지만 기다림.
        const DWORD handleCount = waitForFrame ? 1u : 0u;
        DWORD timeout = INFINITE;
        if (canRender && windowState.m_occluded)
        {
            const ULONGLONG now = GetTickCount64();

            timeout = now >= windowState.m_nextOcclusionCheck
                ? 0u : static_cast<DWORD>(windowState.m_nextOcclusionCheck - now);
        }

        // 프레임 준비 신호 또는 메시지를 기다리는 곳
        const DWORD waitResult = MsgWaitForMultipleObjectsEx(
            handleCount,
            handleCount != 0 ? &frameLatencyWaitableObject : nullptr,
            timeout,
            QS_ALLINPUT,
            MWMO_INPUTAVAILABLE);

        if (waitResult == WAIT_FAILED)
        {
            ReportError("MsgWaitForMultipleObjectsEx", GetLastError());
            exitCode = 1;
            break;
        }

        if (handleCount == 1 && waitResult == WAIT_OBJECT_0)
        {
            // 프레임 준비 신호로 대기에서 깨어남.
            // 즉시 그리지 않고 루프 처음으로 돌아가 최신 입력부터 처리한다.
            windowState.m_frameReady = true;
        }
        else if (waitResult == WAIT_OBJECT_0 + handleCount)
        {
            // 메시지가 도착했으므로 다음 반복에서 처리한다.
        }
        else if (waitResult == WAIT_TIMEOUT)
        {
            // 다음 반복의 TryRender에서 표시 재개 여부를 확인한다.
        }
        else
        {
            std::fprintf(stderr,
                "Unexpected wait result: %lu.\n",
                static_cast<unsigned long>(waitResult));

            exitCode = 1;
            break;
        }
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
