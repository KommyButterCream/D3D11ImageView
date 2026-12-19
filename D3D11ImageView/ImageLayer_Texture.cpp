#include "ImageLayer.h"

#include <d3d11_1.h> // for ID3D11Device1
#include <cstddef> // for std::size_t
#include <cstdint> // for std::uint64_t
#include <new>     // for std::bad_alloc
#include <span>    // for std::span
#include <utility> // for std::move, std::swap

#pragma comment(lib, "OneCore.lib")

namespace D3D11ImageView
{
    namespace
    {
        bool IsSupportedImageTexture(const D3D11_TEXTURE2D_DESC& desc) noexcept
        {
            return desc.Width != 0 && desc.Height != 0 &&
                desc.MipLevels == 1 && desc.ArraySize == 1 &&
                desc.SampleDesc.Count == 1 && desc.SampleDesc.Quality == 0 &&
                (desc.Format == DXGI_FORMAT_B8G8R8A8_UNORM || desc.Format == DXGI_FORMAT_R8_UNORM);
        }
    }

    HRESULT ImageLayer::SetImageTexture(ID3D11DeviceContext& context, ID3D11Texture2D* texture)
    {
        if (!m_device)
        {
            return E_UNEXPECTED;
        }

        if (!texture)
        {
            return E_INVALIDARG;
        }

        D3D11_TEXTURE2D_DESC description{};
        texture->GetDesc(&description);

        // 일반 입력은 내용을 변경하지 않는 비공유 텍스처만 받는다.
        if ((description.Usage != D3D11_USAGE_DEFAULT &&
            description.Usage != D3D11_USAGE_IMMUTABLE) ||
            description.CPUAccessFlags != 0 ||
            description.MiscFlags != 0)
        {
            return E_INVALIDARG;
        }

        // 외부에서 직접 전달된 텍스처는 장치 일치 여부도 확인한다.
        Microsoft::WRL::ComPtr<ID3D11Device> sourceDevice;
        texture->GetDevice(sourceDevice.GetAddressOf());

        if (sourceDevice.Get() != m_device.Get() || !IsSupportedImageTexture(description))
        {
            return E_INVALIDARG;
        }

        return CopyImageTexture(context, *texture, description);
    }

    HRESULT ImageLayer::SetImageSharedTexture(
        ID3D11DeviceContext& context,
        HANDLE sharedHandle,
        UINT64 acquireKey,
        UINT64 releaseKey)
    {
        Microsoft::WRL::ComPtr<ID3D11Texture2D> texture;

        D3D11_TEXTURE2D_DESC description{};
        HRESULT result = OpenSharedTexture(sharedHandle, TextureHandleKind::Nt, texture, description);

        if (FAILED(result))
        {
            return result;
        }

        Microsoft::WRL::ComPtr<IDXGIKeyedMutex> keyedMutex;
        result = texture.As(&keyedMutex);

        if (FAILED(result))
        {
            return result;
        }

        return ProcessSharedTexture(&context, *texture.Get(), description, *keyedMutex.Get(), acquireKey, releaseKey);
    }

    HRESULT ImageLayer::RegisterTexturePool(
        std::uint64_t poolGeneration,
        std::span<const TexturePoolSlot> slots,
        TextureHandleKind kind) noexcept
    {
        if (!m_device || m_pool.m_generation != 0)
        {
            return E_UNEXPECTED;
        }

        if (poolGeneration == 0 || slots.empty())
        {
            return E_INVALIDARG;
        }

        try
        {
            TexturePool candidate;
            candidate.m_slots.reserve(slots.size());

            for (std::size_t index = 0; index < slots.size(); ++index)
            {
                const auto& source = slots[index];
                RegisteredTextureSlot slot;

                D3D11_TEXTURE2D_DESC description{};
                HRESULT result = OpenSharedTexture(source.m_sharedHandle, kind, slot.m_texture, description);

                if (FAILED(result))
                {
                    return result;
                }

                // 서로 다른 핸들 값이 같은 공유 리소스를 가리킬 수도 있다.
                for (std::size_t previous = 0; previous < index; ++previous)
                {
                    const HANDLE previousHandle = slots[previous].m_sharedHandle;
                    const bool duplicate = kind == TextureHandleKind::Legacy
                        ? source.m_sharedHandle == previousHandle
                        : CompareObjectHandles(source.m_sharedHandle, previousHandle) != FALSE;

                    if (duplicate)
                    {
                        return E_INVALIDARG;
                    }
                }

                if (index == 0)
                {
                    candidate.m_desc = description;
                }
                else if (description.Width != candidate.m_desc.Width ||
                    description.Height != candidate.m_desc.Height ||
                    description.Format != candidate.m_desc.Format)
                {
                    return E_INVALIDARG;
                }

                result = slot.m_texture.As(&slot.m_keyedMutex);

                if (FAILED(result))
                {
                    return result;
                }

                slot.m_acquireKey = source.m_acquireKey;
                slot.m_releaseKey = source.m_releaseKey;

                candidate.m_slots.push_back(std::move(slot));
            }

            candidate.m_generation = poolGeneration;
            m_pool = std::move(candidate);

            return S_OK;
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

    HRESULT ImageLayer::UnregisterTexturePool(std::uint64_t poolGeneration) noexcept
    {
        if (poolGeneration == 0 || poolGeneration != m_pool.m_generation)
        {
            return E_INVALIDARG;
        }

        m_pool = {};

        return S_OK;
    }

    FrameReturnInfo ImageLayer::CopyTextureFrame(
        ID3D11DeviceContext& context,
        const SharedFrameId& frame) noexcept
    {
        return ProcessTextureFrame(&context, frame, FrameReturnReason::Copied);
    }

    FrameReturnInfo ImageLayer::DiscardTextureFrame(
        const SharedFrameId& frame,
        FrameReturnReason reason) noexcept
    {
        return ProcessTextureFrame(nullptr, frame, reason);
    }

    FrameReturnInfo ImageLayer::ProcessTextureFrame(
        ID3D11DeviceContext* context,
        const SharedFrameId& frame,
        FrameReturnReason reason) noexcept
    {
        FrameReturnInfo info{};
        info.m_frame = frame;
        info.m_reason = FrameReturnReason::Failed;
        info.m_result = E_INVALIDARG;

        if ((reason != FrameReturnReason::Copied && reason != FrameReturnReason::Dropped && reason != FrameReturnReason::Canceled) ||
            (reason == FrameReturnReason::Copied && context == nullptr) ||
            frame.m_poolGeneration == 0 ||
            frame.m_poolGeneration != m_pool.m_generation ||
            frame.m_slotIndex >= m_pool.m_slots.size() ||
            frame.m_sequence == 0)
        {
            return info;
        }

        // 풀 격리 전에 접수된 프레임도 생산자에게 키를 돌려주되 화면에는 반영하지 않는다.
        if (FAILED(m_pool.m_syncError))
        {
            context = nullptr;
            reason = FrameReturnReason::Canceled;
        }

        auto& slot = m_pool.m_slots[frame.m_slotIndex];

        info.m_result = ProcessSharedTexture(
            context,
            *slot.m_texture.Get(),
            m_pool.m_desc,
            *slot.m_keyedMutex.Get(),
            slot.m_acquireKey,
            slot.m_releaseKey,
            &m_pool.m_syncError);

        if (SUCCEEDED(info.m_result))
        {
            info.m_reason = reason;
        }

        return info;
    }

    HRESULT ImageLayer::ProcessSharedTexture(
        ID3D11DeviceContext* context,
        ID3D11Texture2D& texture,
        const D3D11_TEXTURE2D_DESC& sourceDesc,
        IDXGIKeyedMutex& keyedMutex,
        UINT64 acquireKey,
        UINT64 releaseKey,
        HRESULT* poolSyncError) noexcept
    {
        constexpr DWORD AcquireTimeoutMilliseconds = 100;
        const HRESULT acquireResult = keyedMutex.AcquireSync(acquireKey, AcquireTimeoutMilliseconds);

        if (acquireResult == static_cast<HRESULT>(WAIT_TIMEOUT))
        {
            return HRESULT_FROM_WIN32(ERROR_TIMEOUT);
        }

        if (acquireResult == static_cast<HRESULT>(WAIT_ABANDONED))
        {
            return HRESULT_FROM_WIN32(ERROR_ABANDONED_WAIT_0);
        }

        if (acquireResult != S_OK)
        {
            return FAILED(acquireResult) ? acquireResult : E_FAIL;
        }

        // context가 없으면 복사만 생략한다. 획득한 접근 권한은 항상 반환한다.
        const HRESULT copyResult = context ? PrepareTextureCopy(*context, texture, sourceDesc) : S_OK;
        const HRESULT releaseResult = keyedMutex.ReleaseSync(releaseKey);

        // 생산자의 재사용에 영향을 주는 반환 실패를 우선 보고한다.
        if (releaseResult != S_OK)
        {
            const HRESULT error = FAILED(releaseResult) ? releaseResult : E_FAIL;

            if (poolSyncError && SUCCEEDED(*poolSyncError))
            {
                *poolSyncError = error;
            }

            return error;
        }

        if (context && SUCCEEDED(copyResult))
        {
            CommitTextureCopy();
        }

        return copyResult;
    }

    HRESULT ImageLayer::OpenSharedTexture(
        HANDLE sharedHandle,
        TextureHandleKind kind,
        Microsoft::WRL::ComPtr<ID3D11Texture2D>& texture,
        D3D11_TEXTURE2D_DESC& description)
    {
        if (!m_device)
        {
            return E_UNEXPECTED;
        }

        if (sharedHandle == nullptr || sharedHandle == INVALID_HANDLE_VALUE)
        {
            return E_INVALIDARG;
        }

        Microsoft::WRL::ComPtr<ID3D11Texture2D> openedTexture;
        HRESULT result = S_OK;

        if (kind == TextureHandleKind::Legacy)
        {
            result = m_device->OpenSharedResource(sharedHandle, IID_PPV_ARGS(openedTexture.GetAddressOf()));
        }
        else
        {
            Microsoft::WRL::ComPtr<ID3D11Device1> device1;
            result = m_device.As(&device1);

            if (FAILED(result))
            {
                return result;
            }

            result = device1->OpenSharedResource1(sharedHandle, IID_PPV_ARGS(openedTexture.GetAddressOf()));
        }

        if (FAILED(result))
        {
            return result;
        }

        openedTexture->GetDesc(&description);

        if (!IsSupportedImageTexture(description))
        {
            return E_INVALIDARG;
        }

        const UINT requiredFlags = kind == TextureHandleKind::Legacy
            ? static_cast<UINT>(D3D11_RESOURCE_MISC_SHARED_KEYEDMUTEX)
            : D3D11_RESOURCE_MISC_SHARED_NTHANDLE | D3D11_RESOURCE_MISC_SHARED_KEYEDMUTEX;

        // 두 형식 모두 keyed mutex가 있는 일반 공유 텍스처만 받는다.
        if (description.Usage != D3D11_USAGE_DEFAULT ||
            description.CPUAccessFlags != 0 ||
            description.MiscFlags != requiredFlags)
        {
            return E_INVALIDARG;
        }

        texture = std::move(openedTexture);

        return S_OK;
    }

    bool ImageLayer::IsCopyContextValid(ID3D11DeviceContext& context) const noexcept
    {
        Microsoft::WRL::ComPtr<ID3D11Device> device;
        context.GetDevice(device.GetAddressOf());

        return device.Get() == m_device.Get() && context.GetType() == D3D11_DEVICE_CONTEXT_IMMEDIATE;
    }

    HRESULT ImageLayer::CopyImageTexture(
        ID3D11DeviceContext& context,
        ID3D11Texture2D& texture,
        const D3D11_TEXTURE2D_DESC& sourceDesc) noexcept
    {
        if (m_imageTexture.Matches(sourceDesc))
        {
            if (!IsCopyContextValid(context))
            {
                return E_INVALIDARG;
            }

            context.CopyResource(m_imageTexture.m_texture.Get(), &texture);

            return m_device->GetDeviceRemovedReason();
        }

        const HRESULT result = PrepareTextureCopy(context, texture, sourceDesc);

        if (SUCCEEDED(result))
        {
            CommitTextureCopy();
        }

        return result;
    }

    HRESULT ImageLayer::PrepareTextureCopy(
        ID3D11DeviceContext& context,
        ID3D11Texture2D& texture,
        const D3D11_TEXTURE2D_DESC& sourceDesc) noexcept
    {
        if (!IsCopyContextValid(context))
        {
            return E_INVALIDARG;
        }

        if (m_copyTexture.Matches(sourceDesc))
        {
            context.CopyResource(m_copyTexture.m_texture.Get(), &texture);

            return m_device->GetDeviceRemovedReason();
        }

        m_copyTexture = {};

        // 최초 입력 또는 크기와 포맷 중 하나가 바뀌면 새 복사본을 준비한다.
        D3D11_TEXTURE2D_DESC description{};
        description.Width = sourceDesc.Width;
        description.Height = sourceDesc.Height;
        description.MipLevels = 1;
        description.ArraySize = 1;
        description.Format = sourceDesc.Format;
        description.SampleDesc.Count = 1;
        description.Usage = D3D11_USAGE_DEFAULT;
        description.BindFlags = D3D11_BIND_SHADER_RESOURCE;

        Microsoft::WRL::ComPtr<ID3D11Texture2D> copiedTexture;

        HRESULT result = m_device->CreateTexture2D(
            &description,
            nullptr,
            copiedTexture.GetAddressOf());

        if (FAILED(result))
        {
            return result;
        }

        Microsoft::WRL::ComPtr<ID3D11ShaderResourceView> imageSRV;

        result = m_device->CreateShaderResourceView(
            copiedTexture.Get(),
            nullptr,
            imageSRV.GetAddressOf());

        if (FAILED(result))
        {
            return result;
        }

        // 복사와 이후 그리기는 같은 immediate context의 순서로 실행한다.
        context.CopyResource(copiedTexture.Get(), &texture);

        // 현재 확인 가능한 장치 오류만 검사하며 GPU 완료를 기다리지는 않는다.
        result = m_device->GetDeviceRemovedReason();

        if (FAILED(result))
        {
            return result;
        }

        m_copyTexture = { description, std::move(copiedTexture), std::move(imageSRV) };

        return S_OK;
    }

    void ImageLayer::CommitTextureCopy() noexcept
    {
        if (!m_imageTexture.m_texture)
        {
            m_tileCache.ClearImage();
            m_lod = {};
        }

        // 완료된 복사본을 표시하고 이전 화면은 같은 규격의 다음 복사에 재사용한다.
        std::swap(m_imageTexture, m_copyTexture);
        m_imageFormat = m_imageTexture.m_desc.Format;
        m_imageWidth = m_imageTexture.m_desc.Width;
        m_imageHeight = m_imageTexture.m_desc.Height;

        if (!m_copyTexture.Matches(m_imageTexture.m_desc))
        {
            m_copyTexture = {};
        }
    }
}
