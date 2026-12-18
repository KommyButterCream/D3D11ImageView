#include "ImageView_Impl.h"
#include "ImageCodec.h"

#include <shobjidl.h>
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
        return m_fileBusy;
    }

    HRESULT ImageView_Impl::GetLastFileResult() const noexcept
    {
        return m_fileBusy ? E_PENDING : m_lastFileResult;
    }

    HRESULT ImageView_Impl::SetImageFileCallback(ImageFileCallback callback, void* userData)
    {
        const HRESULT ready = CheckReady();

        if (FAILED(ready))
        {
            return ready;
        }

        m_fileCallback = callback;
        m_fileUserData = userData;

        return S_OK;
    }

    HRESULT ImageView_Impl::StartFile(ImageFileOperation operation, const wchar_t* path)
    {
        const HRESULT ready = CheckReady();

        if (FAILED(ready))
        {
            return ready;
        }

        if (m_fileBusy)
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
            RenderCommand command{};
            command.type = RenderCommand::Type::GetOriginalImage;
            const HRESULT result = PostRenderCommandAndWait(std::move(command), nullptr, &original);

            if (FAILED(result))
            {
                return result;
            }
        }

        if (!SetTimer(m_window, FileTimer, 25, nullptr))
        {
            return E_FAIL;
        }

        m_operation = operation;
        m_fileBusy = true;

        try
        {
            m_fileThread = std::jthread(
                [this, file = std::filesystem::absolute(path), original = std::move(original)](std::stop_token stop)
                {
                    Apartment com{ CoInitializeEx(nullptr, COINIT_MULTITHREADED) };
                    m_fileResult = com.result;

                    if (FAILED(com.result))
                    {
                        return;
                    }

                    try
                    {
                        ImageCodec codec(stop);

                        if (original)
                        {
                            codec.Save(file.c_str(), *original);
                        }
                        else
                        {
                            codec.Load(file.c_str(), m_decoded);
                        }

                        m_fileResult = S_OK;
                    }
                    catch (HRESULT error)
                    {
                        m_fileResult = error;
                    }
                    catch (const std::bad_alloc&)
                    {
                        m_fileResult = E_OUTOFMEMORY;
                    }
                    catch (...)
                    {
                        m_fileResult = E_FAIL;
                    }
                });

            return S_OK;
        }
        catch (...)
        {
            KillTimer(m_window, FileTimer);
            m_fileBusy = false;

            return E_FAIL;
        }
    }

    void ImageView_Impl::FinishFile()
    {
        // 모달 대화상자와 동기 렌더 대기 중에는 완료 처리를 재진입하지 않는다.
        if (!m_fileThread.joinable() || m_lifecycleBusy ||
            WaitForSingleObject(m_fileThread.native_handle(), 0) != WAIT_OBJECT_0)
        {
            return;
        }

        KillTimer(m_window, FileTimer);
        m_fileThread.join();
        HRESULT result = m_fileResult;

        if (SUCCEEDED(result) && m_operation == ImageFileOperation::Open)
        {
            RenderCommand command{};
            command.type = m_decoded.m_format == DXGI_FORMAT_R8_UNORM
                ? RenderCommand::Type::SetImageGray8 : RenderCommand::Type::SetImageBGRA8;
            command.width = m_decoded.m_size.m_width;
            command.height = m_decoded.m_size.m_height;
            command.stride = m_decoded.m_stride;
            command.pixels = std::move(m_decoded.m_pixels);
            result = PostRenderCommandAndWait(std::move(command));
        }

        m_decoded = {};
        m_lastFileResult = result;
        m_fileBusy = false;

        if (m_fileCallback)
        {
            m_fileCallback(m_fileUserData, m_operation, result);
        }
    }

    void ImageView_Impl::StopFile() noexcept
    {
        if (m_fileThread.joinable())
        {
            if (m_window)
            {
                KillTimer(m_window, FileTimer);
            }

            m_fileThread.request_stop();
            m_fileThread.join();
        }

        m_decoded = {};
        m_fileBusy = false;
        m_lastFileResult = S_FALSE;
        m_fileCallback = nullptr;
        m_fileUserData = nullptr;
    }

    HRESULT ImageView_Impl::ShowOpenImageDialog()
    {
        return ShowFileDialog(ImageFileOperation::Open);
    }

    HRESULT ImageView_Impl::ShowSaveImageDialog()
    {
        return ShowFileDialog(ImageFileOperation::Save);
    }

    HRESULT ImageView_Impl::ShowFileDialog(ImageFileOperation operation)
    {
        HRESULT result = CheckReady();

        if (FAILED(result) || m_fileBusy)
        {
            return FAILED(result) ? result : HRESULT_FROM_WIN32(ERROR_BUSY);
        }

        Apartment com{ CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED) };

        if (FAILED(com.result))
        {
            return com.result;
        }

        const bool save = operation == ImageFileOperation::Save;
        Microsoft::WRL::ComPtr<IFileDialog> dialog;
        result = CoCreateInstance(save ? CLSID_FileSaveDialog : CLSID_FileOpenDialog,
            nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(dialog.GetAddressOf()));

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

        m_fileBusy = true;
        result = dialog->Show(GetAncestor(m_window, GA_ROOT));
        m_fileBusy = false;

        if (result == HRESULT_FROM_WIN32(ERROR_CANCELLED))
        {
            return S_FALSE;
        }

        Microsoft::WRL::ComPtr<IShellItem> item;

        if (SUCCEEDED(result))
        {
            result = dialog->GetResult(item.GetAddressOf());
        }

        PWSTR name = nullptr;

        if (SUCCEEDED(result))
        {
            result = item->GetDisplayName(SIGDN_FILESYSPATH, &name);
        }

        if (FAILED(result))
        {
            return result;
        }

        std::unique_ptr<wchar_t, decltype(&CoTaskMemFree)> path(name, CoTaskMemFree);

        return StartFile(operation, path.get());
    }
}
