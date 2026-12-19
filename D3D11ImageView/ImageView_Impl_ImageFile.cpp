#include "ImageView_Impl.h"
#include "ImageCodec.h"

#include <shobjidl.h>
#include <cstdint> // for std::uint64_t
#include <filesystem> // for std::filesystem::absolute
#include <memory> // for std::unique_ptr
#include <new> // for std::bad_alloc
#include <stop_token> // for std::stop_token
#include <thread> // for std::jthread
#include <utility> // for std::move

namespace D3D11ImageView
{
    namespace
    {
        struct Apartment
        {
            HRESULT result;

            ~Apartment()
            {
                if (SUCCEEDED(result))
                {
                    CoUninitialize();
                }
            }
        };
    }

    HRESULT ImageView_Impl::OpenImage(const wchar_t* path)
    {
        return StartFile(ImageFileOperation::Open, path);
    }

    HRESULT ImageView_Impl::SaveImage(const wchar_t* path)
    {
        return StartFile(ImageFileOperation::Save, path);
    }

    bool ImageView_Impl::IsFileOperationRunning() const noexcept
    {
        return m_fileUI.m_dialogOpen || m_file.m_thread.joinable();
    }

    HRESULT ImageView_Impl::GetLastFileResult() const noexcept
    {
        return IsFileOperationRunning() ? E_PENDING : m_fileUI.m_lastResult;
    }

    HRESULT ImageView_Impl::SetImageDecodeLimit(std::uint64_t bytes)
    {
        const HRESULT ready = CheckReady();

        if (FAILED(ready))
        {
            return ready;
        }

        if (IsFileOperationRunning())
        {
            return HRESULT_FROM_WIN32(ERROR_BUSY);
        }

        if (!bytes)
        {
            return E_INVALIDARG;
        }

        m_settings.m_decodeLimit = bytes;

        return S_OK;
    }

    HRESULT ImageView_Impl::SetImageFileCallback(ImageFileCallback callback, void* userData)
    {
        const HRESULT ready = CheckReady();

        if (FAILED(ready))
        {
            return ready;
        }

        if (IsFileOperationRunning())
        {
            return HRESULT_FROM_WIN32(ERROR_BUSY);
        }

        m_fileUI.m_callback = callback;
        m_fileUI.m_userData = userData;

        return S_OK;
    }

    HRESULT ImageView_Impl::StartFile(ImageFileOperation operation, const wchar_t* path)
    {
        const HRESULT ready = CheckReady();

        if (FAILED(ready))
        {
            return ready;
        }

        if (IsFileOperationRunning())
        {
            return HRESULT_FROM_WIN32(ERROR_BUSY);
        }

        if (!path || !*path)
        {
            return E_INVALIDARG;
        }

        SharedImage original;

        if (operation == ImageFileOperation::Save)
        {
            RenderCommand command(RenderCommand::Type::GetOriginalImage);
            const HRESULT result = PostRenderCommandAndWait(std::move(command), nullptr, &original);

            if (FAILED(result))
            {
                return result;
            }
        }

        // 완료 메시지 유실 또는 중첩 대기 중 처리가 보류된 경우만 보완한다.
        if (!SetTimer(m_window, FileTimer, 500, nullptr))
        {
            return E_FAIL;
        }

        m_file.m_type = operation;
        m_file.m_completed.store(false);
        ++m_fileUI.m_serial;

        try
        {
            m_file.m_thread = std::jthread(
                [&job = m_file, window = m_window, serial = m_fileUI.m_serial, limit = m_settings.m_decodeLimit,
                    file = std::filesystem::absolute(path), original = std::move(original)](std::stop_token stop)
                {
                    try
                    {
                        Apartment com{ CoInitializeEx(nullptr, COINIT_MULTITHREADED) };

                        if (FAILED(com.result))
                        {
                            throw com.result;
                        }

                        if (stop.stop_requested())
                        {
                            throw E_ABORT;
                        }

                        ImageCodec codec(stop);

                        if (original)
                        {
                            codec.Save(file.c_str(), *original);
                        }
                        else
                        {
                            codec.Load(file.c_str(), job.m_decoded, limit);
                        }

                        job.m_result = S_OK;
                    }
                    catch (HRESULT error)
                    {
                        job.m_result = error;
                    }
                    catch (const std::bad_alloc&)
                    {
                        job.m_result = E_OUTOFMEMORY;
                    }
                    catch (...)
                    {
                        job.m_result = E_FAIL;
                    }

                    job.m_completed.store(true);

                    if (!stop.stop_requested())
                    {
                        PostMessageW(window, FileCompleted, serial, 0);
                    }
                });

            return S_OK;
        }
        catch (...)
        {
            KillTimer(m_window, FileTimer);

            return E_FAIL;
        }
    }

    LRESULT ImageView_Impl::FinishFile(UINT_PTR serial)
    {
        // 이전 작업의 지연 메시지와 동기 대기 중 재진입을 거른다.
        if (serial != m_fileUI.m_serial ||
            m_lifecycleBusy || 
            !m_file.m_thread.joinable() ||
            !m_file.m_completed.load())
        {
            return 0;
        }

        KillTimer(m_window, FileTimer);

        // 완료 플래그 이후 작업자는 결과를 건드리지 않는다. 화면 반영까지 작업 중 상태를 유지한다.
        const auto operation = m_file.m_type;
        HRESULT result = m_file.m_result;

        if (SUCCEEDED(result) && operation == ImageFileOperation::Open)
        {
            try
            {
                RenderCommand command(m_file.m_decoded.m_format == DXGI_FORMAT_R8_UNORM
                    ? RenderCommand::Type::SetImageGray8 : RenderCommand::Type::SetImageBGRA8);
                command.Image() = std::move(m_file.m_decoded);
                result = PostRenderCommandAndWait(std::move(command));
            }
            catch (const std::bad_alloc&)
            {
                result = E_OUTOFMEMORY;
            }
            catch (...)
            {
                result = E_FAIL;
            }

            // 렌더 명령 대기 중 창이 파괴되면 StopFile이 이미 상태를 정리했다.
            if (m_viewState != ViewState::Running)
            {
                return 0;
            }
        }

        m_file.m_thread.join();
        m_file.m_decoded = {};
        m_fileUI.m_lastResult = result;

        if (m_fileUI.m_callback)
        {
            m_fileUI.m_callback(m_fileUI.m_userData, operation, result);
        }

        return 0;
    }

    void ImageView_Impl::StopFile() noexcept
    {
        if (m_file.m_thread.joinable())
        {
            if (m_window)
            {
                KillTimer(m_window, FileTimer);
            }

            m_file.m_thread.request_stop();
            m_file.m_thread.join();
        }

        m_file.m_decoded = {};
        m_fileUI.m_lastResult = S_FALSE;
        m_fileUI.m_callback = nullptr;
        m_fileUI.m_userData = nullptr;
    }

    HRESULT ImageView_Impl::ShowOpenImageDialog()
    {
        return ShowFileDialog(ImageFileOperation::Open);
    }

    HRESULT ImageView_Impl::ShowSaveImageDialog()
    {
        return ShowFileDialog(ImageFileOperation::Save);
    }

    static HRESULT SelectImagePath(HWND owner, ImageFileOperation operation, PWSTR& name) noexcept
    {
        Apartment com{ CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED) };

        if (FAILED(com.result))
        {
            return com.result;
        }

        const bool save = operation == ImageFileOperation::Save;
        Microsoft::WRL::ComPtr<IFileDialog> dialog;
        HRESULT result = CoCreateInstance(
            save ? CLSID_FileSaveDialog : CLSID_FileOpenDialog,
            nullptr, 
            CLSCTX_INPROC_SERVER,
            IID_PPV_ARGS(dialog.GetAddressOf()));

        if (FAILED(result))
        {
            return result;
        }

        const COMDLG_FILTERSPEC filters[] = {
            { L"PNG", L"*.png" }, { L"JPEG", L"*.jpg;*.jpeg" },
            { L"BMP", L"*.bmp" }, { L"TIFF", L"*.tif;*.tiff" }
        };

        const COMDLG_FILTERSPEC images{ L"이미지", L"*.png;*.jpg;*.jpeg;*.bmp;*.tif;*.tiff;*.gif" };
        result = save ? dialog->SetFileTypes(4, filters) : dialog->SetFileTypes(1, &images);

        if (SUCCEEDED(result) && save)
        {
            result = dialog->SetDefaultExtension(L"png");
        }

        FILEOPENDIALOGOPTIONS flags{};

        if (SUCCEEDED(result))
        {
            result = dialog->GetOptions(&flags);
        }

        if (SUCCEEDED(result))
        {
            result = dialog->SetOptions(flags | FOS_FORCEFILESYSTEM | FOS_NOCHANGEDIR);
        }

        if (FAILED(result))
        {
            return result;
        }

        if (!IsWindow(owner))
        {
            return E_ABORT;
        }

        result = dialog->Show(owner);

        if (result == HRESULT_FROM_WIN32(ERROR_CANCELLED))
        {
            return S_FALSE;
        }

        Microsoft::WRL::ComPtr<IShellItem> item;

        if (SUCCEEDED(result))
        {
            result = dialog->GetResult(item.GetAddressOf());
        }

        if (SUCCEEDED(result))
        {
            result = item->GetDisplayName(SIGDN_FILESYSPATH, &name);
        }

        return result;
    }

    HRESULT ImageView_Impl::ShowFileDialog(ImageFileOperation operation)
    {
        const HRESULT result = CheckReady();

        if (FAILED(result) || IsFileOperationRunning())
        {
            return FAILED(result) ? result : HRESULT_FROM_WIN32(ERROR_BUSY);
        }

        PWSTR name = nullptr;
        m_fileUI.m_dialogOpen = true;
        const HRESULT selected = SelectImagePath(GetAncestor(m_window, GA_ROOT), operation, name);
        m_fileUI.m_dialogOpen = false;
        std::unique_ptr<wchar_t, decltype(&CoTaskMemFree)> path(name, CoTaskMemFree);

        if (m_viewState != ViewState::Running)
        {
            return E_ABORT;
        }

        if (selected != S_OK)
        {
            return selected;
        }

        return StartFile(operation, path.get());
    }
}
