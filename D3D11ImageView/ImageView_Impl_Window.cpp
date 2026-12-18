#include "ImageView_Impl.h"

#include <mutex>     // for std::lock_guard, std::mutex
#include <climits>   // for INT_MAX
#include <cwchar>    // for std::swprintf
#include <exception> // for std::terminate

#pragma comment(lib, "User32.lib")

namespace D3D11ImageView
{

    // --- 생성 · 소멸 --- //
    ImageView_Impl::~ImageView_Impl() noexcept
    {
        // 살아 있는 HWND를 다른 스레드에서 파괴하면 콜백 수명을 보장할 수 없다.
        if (FAILED(Destroy()))
        {
            std::terminate();
        }
    }

    // --- 윈도우 · 상태 조회 --- //
    HRESULT ImageView_Impl::Create(HWND parent, const RECT& bounds, bool enableInput)
    {
        const HRESULT threadResult = CheckThread();
        if (FAILED(threadResult))
        {
            return threadResult;
        }

        if (m_window || m_lifecycleBusy || m_viewState == ViewState::Closing)
        {
            return E_UNEXPECTED;
        }

        if (!IsWindow(parent) || !ValidBounds(bounds, false))
        {
            return E_INVALIDARG;
        }

        if (GetWindowThreadProcessId(parent, nullptr) != m_threadId)
        {
            return RPC_E_WRONG_THREAD;
        }

        m_inputEnabled = enableInput;
        HRESULT result = ReleaseClass();
        if (FAILED(result))
        {
            return result;
        }

        if (!GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                                &ModuleAnchor, &m_module))
        {
            return HRESULT_FROM_WIN32(GetLastError());
        }

        // 인스턴스별 클래스로 등록해 DLL 언로드 전에 확실히 해제할 수 있게 한다.
        std::swprintf(m_className, 96, L"D3D11ImageView.ImageView.%p", static_cast<void*>(this));

        m_editMode = ROIEditMode::Select;
        m_editCapture = false;
        m_inspectorPoint = { -1, -1 };
        m_crosshairEnabled = false;
        m_crosshairColor = DefaultCrosshairColor;
        m_crosshairPoint = { -1, -1 };
        m_menuLayout = {};
        m_menuEnabled = true;
        m_menuCallback = nullptr;
        m_menuUserData = nullptr;
        m_menuOpen = false;
        m_dragStarted = false;

        WNDCLASSEXW description{};
        description.style = CS_DBLCLKS;
        description.cbSize = sizeof(description);
        description.hInstance = m_module;
        description.lpfnWndProc = WindowProc;
        description.hCursor = LoadCursorW(nullptr, IDC_ARROW);
        description.lpszClassName = m_className;
        m_classAtom = RegisterClassExW(&description);

        if (!m_classAtom)
        {
            return HRESULT_FROM_WIN32(GetLastError());
        }

        m_lastResult = S_OK;
        m_viewState = ViewState::Creating;
        m_lifecycleBusy = true;
        const HWND window = CreateWindowExW(0, m_className, L"D3D11ImageView",
                                            WS_CHILD | WS_VISIBLE | WS_CLIPSIBLINGS | WS_CLIPCHILDREN | WS_TABSTOP,
                                            bounds.left, bounds.top, bounds.right - bounds.left,
                                            bounds.bottom - bounds.top, parent, nullptr, m_module, this);
        m_lifecycleBusy = false;

        if (!window || window != m_window || m_viewState == ViewState::Closing)
        {
            const DWORD error = GetLastError();
            result = !window && error ? HRESULT_FROM_WIN32(error) : E_ABORT;
            if (m_viewState == ViewState::Closing)
            {
                FinishWindowCleanup();
            }
            else
            {
                CleanupWindow();
            }

            ReleaseClass();

            return result;
        }

        result = StartRenderThread(window);

        if (FAILED(result))
        {
            Destroy();
            m_lastResult = result;

            return result;
        }

        m_viewState = ViewState::Running;

        result = QueueRender();

        if (SUCCEEDED(result))
        {
            std::lock_guard<std::mutex> lock(m_commandMutex);
            result = m_asyncResult.load();

            if (SUCCEEDED(result))
            {
                m_renderThreadId = GetThreadId(m_renderThread.native_handle());

                if (m_renderThreadId == 0)
                {
                    result = HRESULT_FROM_WIN32(GetLastError());
                }
                else
                {
                    m_acceptingCommands = true;
                }
            }
        }

        if (FAILED(result))
        {
            Destroy();
            m_lastResult = result;
        }

        return result;
    }

    HRESULT ImageView_Impl::Destroy() noexcept
    {
        const HRESULT result = CheckThread();

        if (FAILED(result))
        {
            return result;
        }

        if (m_lifecycleBusy || m_viewState == ViewState::Closing)
        {
            return E_UNEXPECTED;
        }

        // 렌더 스레드가 HWND를 사용하는 동안에는 창을 유지한다.
        CleanupWindow();
        m_lifecycleBusy = true;

        HRESULT destroyResult = S_OK;
        if (m_window && !DestroyWindow(m_window))
        {
            destroyResult = HRESULT_FROM_WIN32(GetLastError());
        }

        if (SUCCEEDED(destroyResult))
        {
            destroyResult = ReleaseClass();
        }

        m_lifecycleBusy = false;

        return destroyResult;
    }

    HRESULT ImageView_Impl::SetBounds(const RECT& bounds) noexcept
    {
        const HRESULT result = CheckReady();

        if (FAILED(result))
        {
            return result;
        }

        if (!ValidBounds(bounds, true))
        {
            return E_INVALIDARG;
        }

        m_lastResult = S_OK;
        if (!SetWindowPos(m_window, nullptr, bounds.left, bounds.top, bounds.right - bounds.left,
                          bounds.bottom - bounds.top, SWP_NOZORDER | SWP_NOACTIVATE))
        {
            return HRESULT_FROM_WIN32(GetLastError());
        }

        return m_lastResult;
    }

    HWND ImageView_Impl::GetWindow() const noexcept
    {
        return m_window;
    }

    // --- 윈도우 수명 · 메시지 진입점 --- //
    void ImageView_Impl::CleanupWindow() noexcept
    {
        if (m_viewState == ViewState::Closed || m_viewState == ViewState::Empty ||
            m_viewState == ViewState::Closing)
        {
            return;
        }

        // 캡처 해제와 메시지 대기에서 재진입하기 전에 종료 상태를 확정한다.
        m_viewState = ViewState::Closing;
        RequestRenderStop();

        if (!m_lifecycleBusy)
        {
            FinishWindowCleanup();
        }
    }

    void ImageView_Impl::FinishWindowCleanup() noexcept
    {
        m_menuOpen = false;
        m_editCapture = false;
        StopPan();
        StopFile();
        StopRenderThread();
        m_renderErrorCallback = nullptr;
        m_renderErrorUserData = nullptr;

        {
            std::lock_guard<std::mutex> lock(m_commandMutex);
            ResetTexturePoolLocked();
        }

        const HRESULT asyncResult = m_asyncResult.load();
        if (FAILED(asyncResult) && asyncResult != E_ABORT)
        {
            m_lastResult = asyncResult;
        }

        m_asyncResult.store(S_OK);
        m_viewState = ViewState::Closed;
    }

    HRESULT ImageView_Impl::ReleaseClass() noexcept
    {
        if (m_classAtom)
        {
            if (!UnregisterClassW(m_className, m_module))
            {
                return HRESULT_FROM_WIN32(GetLastError());
            }

            m_classAtom = 0;
        }

        return S_OK;
    }

    bool ImageView_Impl::ValidBounds(const RECT& bounds, bool allowEmpty) noexcept
    {
        const auto width = static_cast<long long>(bounds.right) - bounds.left;
        const auto height = static_cast<long long>(bounds.bottom) - bounds.top;
        const int minimum = allowEmpty ? 0 : 1;

        return width >= minimum && height >= minimum && width <= INT_MAX && height <= INT_MAX;
    }

}
