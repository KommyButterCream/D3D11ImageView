#include "ImageView_Impl.h"

#include <cstdint> // for std::uint8_t
#include <cstddef> // for std::size_t
#include <new>     // for std::bad_alloc
#include <memory>  // for std::unique_ptr
#include <span>    // for std::span
#include <utility> // for std::move
#include <cmath> // for std::isfinite

namespace D3D11ImageView
{
    HRESULT ImageView_Impl::GetLastResult() const noexcept
    {
        const HRESULT asyncResult = m_asyncResult.load();

        return FAILED(asyncResult) ? asyncResult : m_lastResult;
    }

    HRESULT ImageView_Impl::SetImageTexture(ID3D11Texture2D* texture)
    {
        const HRESULT readyResult = CheckReady();

        if (FAILED(readyResult))
        {
            return readyResult;
        }

        if (!texture)
        {
            return E_INVALIDARG;
        }

        RenderCommand command{};
        command.type = RenderCommand::Type::SetImageTexture;
        command.texture = texture; // ComPtr가 AddRef하여 DLL의 참조 확보

        return PostRenderCommand(std::move(command));
    }

    HRESULT ImageView_Impl::SetImageSharedTexture(HANDLE sharedHandle, UINT64 acquireKey, UINT64 releaseKey)
    {
        const HRESULT readyResult = CheckReady();

        if (FAILED(readyResult))
        {
            return readyResult;
        }

        if (sharedHandle == nullptr || sharedHandle == INVALID_HANDLE_VALUE)
        {
            return E_INVALIDARG;
        }

        const HANDLE process = GetCurrentProcess();
        HANDLE duplicatedHandle = nullptr;

        // 호출자의 핸들은 유지하고 DLL이 소유할 별도 핸들을 만든다.
        if (!DuplicateHandle(
            process,             // 원본 핸들이 유효한 프로세스
            sharedHandle,        // 호출자가 소유한 원본 핸들
            process,             // 복제 핸들을 사용할 프로세스
            &duplicatedHandle,   // 복제 결과
            0,                   // SAME_ACCESS 사용 시 무시됨
            FALSE,               // 자식 프로세스에 상속하지 않음
            DUPLICATE_SAME_ACCESS))
        {
            return HRESULT_FROM_WIN32(GetLastError());
        }

        UniqueHandle ownedHandle(duplicatedHandle);

        RenderCommand command{};
        command.type = RenderCommand::Type::SetImageSharedTexture;
        command.sharedHandle = std::move(ownedHandle);
        command.acquireKey = acquireKey;
        command.releaseKey = releaseKey;

        return PostRenderCommand(std::move(command));
    }

    HRESULT ImageView_Impl::SetImageBGRA8(UINT width, UINT height, UINT stride, std::span<const std::uint8_t> pixels)
    {
        return PostImageCommand(
            RenderCommand::Type::SetImageBGRA8,
            width,
            height,
            stride,
            pixels);
    }

    HRESULT ImageView_Impl::SetImageGray8(UINT width, UINT height, UINT stride, std::span<const std::uint8_t> pixels)
    {
        return PostImageCommand(
            RenderCommand::Type::SetImageGray8,
            width,
            height,
            stride,
            pixels);
    }

    HRESULT ImageView_Impl::ClearImage() noexcept
    {
        RenderCommand command{};
        command.type = RenderCommand::Type::ClearImage;

        return PostRenderCommand(std::move(command));
    }

    HRESULT ImageView_Impl::AddLayer(std::unique_ptr<Layer> layer)
    {
        const HRESULT ready = CheckReady();
        
        if (FAILED(ready))
        {
            return ready;
        }

        if (!layer)
        {
            return E_INVALIDARG;
        }

        RenderCommand command{};
        command.type = RenderCommand::Type::AddLayer;
        command.layer = std::move(layer);

        return PostRenderCommand(std::move(command));
    }

    HRESULT ImageView_Impl::SetImageVisible(bool visible) noexcept
    {
        RenderCommand command{};
        command.type = RenderCommand::Type::SetImageVisible;
        command.enabled = visible;

        return PostRenderCommand(std::move(command));
    }

    HRESULT ImageView_Impl::FitImage() noexcept
    {
        RenderCommand command{};
        command.type = RenderCommand::Type::FitImage;

        return PostRenderCommand(std::move(command));
    }

    HRESULT ImageView_Impl::ActualSize() noexcept
    {
        RenderCommand command{};
        command.type = RenderCommand::Type::ActualSize;

        return PostRenderCommand(std::move(command));
    }

    HRESULT ImageView_Impl::ZoomAt(Point2D viewPoint, double factor) noexcept
    {
        const HRESULT result = CheckReady();

        if (FAILED(result))
        {
            return result;
        }

        if (!std::isfinite(viewPoint.m_x) ||
            !std::isfinite(viewPoint.m_y) ||
            !std::isfinite(factor) ||
            factor <= 0.0)
        {
            return E_INVALIDARG;
        }

        RenderCommand command{};
        command.type = RenderCommand::Type::ZoomAt;
        command.viewPoint = viewPoint;
        command.factor = factor;

        return PostRenderCommand(std::move(command));
    }

    HRESULT ImageView_Impl::PanBy(Point2D viewDelta) noexcept
    {
        const HRESULT result = CheckReady();
        
        if (FAILED(result))
        {
            return result;
        }

        if (!std::isfinite(viewDelta.m_x) ||
            !std::isfinite(viewDelta.m_y))
        {
            return E_INVALIDARG;
        }

        RenderCommand command{};
        command.type = RenderCommand::Type::PanBy;
        command.viewDelta = viewDelta;

        return PostRenderCommand(std::move(command));
    }

    HRESULT ImageView_Impl::SetZoomAnimationEnabled(bool enabled) noexcept
    {
        const HRESULT threadResult = CheckThread();
        if (FAILED(threadResult))
        {
            return threadResult;
        }

        if (m_lifecycleBusy)
        {
            return E_UNEXPECTED;
        }

        if (m_ready)
        {
            RenderCommand command{};
            command.type = RenderCommand::Type::SetZoomAnimationEnabled;
            command.enabled = enabled;

            const HRESULT result = PostRenderCommand(std::move(command));
            if (FAILED(result))
            {
                return result;
            }
        }

        m_zoomAnimationEnabled = enabled;

        return S_OK;
    }

    HRESULT ImageView_Impl::SetPanInertiaEnabled(bool enabled) noexcept
    {
        const HRESULT threadResult = CheckThread();
        if (FAILED(threadResult))
        {
            return threadResult;
        }

        if (m_lifecycleBusy)
        {
            return E_UNEXPECTED;
        }

        if (m_ready)
        {
            RenderCommand command{};
            command.type = RenderCommand::Type::SetPanInertiaEnabled;
            command.enabled = enabled;

            const HRESULT result = PostRenderCommand(std::move(command));
            if (FAILED(result))
            {
                return result;
            }
        }

        m_panInertiaEnabled = enabled;

        return S_OK;
    }

    HRESULT ImageView_Impl::RequestRender() noexcept
    {
        return QueueRender();
    }

    HRESULT ImageView_Impl::CheckThread() const noexcept
    {
        return GetCurrentThreadId() == m_threadId ? S_OK : RPC_E_WRONG_THREAD;
    }

    HRESULT ImageView_Impl::PostImageCommand(
        RenderCommand::Type type,
        UINT width,
        UINT height,
        UINT stride,
        std::span<const std::uint8_t> pixels) noexcept
    {
        const HRESULT readyResult = CheckReady();
        if (FAILED(readyResult))
        {
            return readyResult;
        }

        UINT bytesPerPixel = 0;

        switch (type)
        {
        case RenderCommand::Type::SetImageBGRA8:
            bytesPerPixel = 4;
            break;

        case RenderCommand::Type::SetImageGray8:
            bytesPerPixel = 1;
            break;

        default:
            return E_INVALIDARG;
        }

        if (width == 0 || height == 0 ||
            width > D3D11_REQ_TEXTURE2D_U_OR_V_DIMENSION ||
            height > D3D11_REQ_TEXTURE2D_U_OR_V_DIMENSION)
        {
            return E_INVALIDARG;
        }

        const std::size_t rowBytes = static_cast<std::size_t>(width) * bytesPerPixel;

        if (stride < rowBytes || pixels.size() < rowBytes)
        {
            return E_INVALIDARG;
        }

        // 마지막 행 뒤의 여백은 필요 없다. 곱셈 전에 버퍼 범위를 검사한다.
        if ((height - 1) > (pixels.size() - rowBytes) / stride)
        {
            return E_INVALIDARG;
        }

        const std::size_t requiredBytes = static_cast<std::size_t>(stride) * (height - 1) + rowBytes;

        try
        {
            RenderCommand command{};
            command.type = type;
            command.width = width;
            command.height = height;
            command.stride = stride;

            const auto source = pixels.first(requiredBytes);
            command.pixels.assign(source.begin(), source.end());

            return PostRenderCommand(std::move(command));
        }
        catch (const std::bad_alloc&)
        {
            return E_OUTOFMEMORY;
        }
        catch (...)
        {
            return E_FAIL;
        }
    }

    HRESULT ImageView_Impl::CheckReady() const noexcept
    {
        const HRESULT result = CheckThread();

        if (FAILED(result))
        {
            return result;
        }

        return m_ready && !m_lifecycleBusy
            ? S_OK
            : E_UNEXPECTED;
    }

}
