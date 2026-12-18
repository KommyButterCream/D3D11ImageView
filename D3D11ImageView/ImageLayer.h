#pragma once
#include "ImageData.h"

#include "Layer.h"
#include "TexturePoolTypes.h"
#include "TileCache.h"

#include <dxgi.h> // for IDXGIKeyedMutex
#include <d3d11.h> // for ID3D11Device, ID3D11DeviceContext, ID3D11Texture2D, ID3D11VertexShader, ID3D11PixelShader, ID3D11Buffer, ID3D11InputLayout, ID3D11ShaderResourceView, ID3D11SamplerState, DXGI_FORMAT, HRESULT
#include <wrl/client.h> // for Microsoft::WRL::ComPtr

#include <vector> // for std::vector
#include <cstdint> // for std::uint8_t, std::uint32_t, std::uint64_t
#include <span>    // for std::span
#include <optional> // for std::optional

namespace D3D11ImageView
{
    class ImageLayer final : public Layer
    {
    public:
        ImageLayer() = default;
        ~ImageLayer() noexcept override;

        HRESULT Initialize(ID3D11Device& device) override;
        HRESULT Render(const FrameContext& frameContext) override;
        void Shutdown() noexcept override;

        [[nodiscard]] HRESULT SetLodWakeEvent(HANDLE wakeEvent) noexcept;

        [[nodiscard]] HRESULT CollectLodResults(bool& changed) noexcept;

        [[nodiscard]] bool HasPendingTileUploads() const noexcept
        {
            return IsVisible() && m_tileCache.HasImage() && m_hasPendingTileUploads;
        }

        HRESULT SetImageTexture(ID3D11DeviceContext& context, ID3D11Texture2D* texture);

        HRESULT SetImageSharedTexture(ID3D11DeviceContext& context, HANDLE sharedHandle, UINT64 acquireKey, UINT64 releaseKey);

        HRESULT RegisterTexturePool(std::uint64_t poolGeneration, std::span<const TexturePoolSlot> slots, TextureHandleKind kind) noexcept;

        [[nodiscard]] FrameReturnInfo CopyTextureFrame(ID3D11DeviceContext& context, const SharedFrameId& frame) noexcept;

        [[nodiscard]] FrameReturnInfo DiscardTextureFrame(const SharedFrameId& frame, FrameReturnReason reason) noexcept;

        [[nodiscard]] HRESULT GetPoolSyncError() const noexcept { return m_poolSyncError; }
        HRESULT UnregisterTexturePool(std::uint64_t poolGeneration) noexcept;

        void SetCpuLodBudgetBytes(std::optional<std::uint64_t> bytes) noexcept
        {
            m_tileCache.SetCpuLodBudgetBytes(bytes);
        }

        HRESULT SetOwnedImage(ImageData image);
        SharedImage OriginalImage() const noexcept;

        HRESULT SetImageBGRA8(
            std::uint32_t width,
            std::uint32_t height,
            std::uint32_t stride,
            std::span<const std::uint8_t> pixels);

        HRESULT SetImageGray8(
            std::uint32_t width,
            std::uint32_t height,
            std::uint32_t stride,
            std::span<const std::uint8_t> pixels);

        void ClearImage() noexcept;

        [[nodiscard]] bool HasImage() const noexcept
        {
            return m_tileCache.HasImage() || m_imageSRV.Get() != nullptr;
        }

        bool TryReadPixel(Point2D point, PixelSample& pixel) const noexcept
        {
            if (!IsVisible() || !(point.m_x >= 0 && point.m_x < m_tileCache.GetImageWidth() &&
                point.m_y >= 0 && point.m_y < m_tileCache.GetImageHeight()))
            {
                return false;
            }

            return m_tileCache.TryReadPixel(static_cast<UINT>(point.m_x), static_cast<UINT>(point.m_y), pixel);
        }

        [[nodiscard]] std::uint32_t GetImageWidth() const noexcept
        {
            return m_imageWidth;
        }

        [[nodiscard]] std::uint32_t GetImageHeight() const noexcept
        {
            return m_imageHeight;
        }

    private:
        // 내부 검증에서만 LOD 선택 상태를 관찰한다.
        friend struct ImageLayerTestAccess;

        struct RegisteredTextureSlot
        {
            Microsoft::WRL::ComPtr<ID3D11Texture2D> m_texture;
            Microsoft::WRL::ComPtr<IDXGIKeyedMutex> m_keyedMutex;

            std::uint64_t m_acquireKey = 1;
            std::uint64_t m_releaseKey = 0;
        };

        FrameReturnInfo ProcessTextureFrame(ID3D11DeviceContext* context,
            const SharedFrameId& frame, FrameReturnReason reason) noexcept;

        // context가 nullptr이면 복사 없이 공유 접근 권한만 반환한다.
        HRESULT ProcessSharedTexture(ID3D11DeviceContext* context,
            ID3D11Texture2D& texture, const D3D11_TEXTURE2D_DESC& sourceDesc,
            IDXGIKeyedMutex& keyedMutex,
            UINT64 acquireKey, UINT64 releaseKey, HRESULT* poolSyncError = nullptr) noexcept;

        HRESULT OpenSharedTexture(HANDLE sharedHandle, TextureHandleKind kind,
            Microsoft::WRL::ComPtr<ID3D11Texture2D>& texture, D3D11_TEXTURE2D_DESC& description);

        [[nodiscard]] bool IsCopyContextValid(ID3D11DeviceContext& context) const noexcept;
        HRESULT CopyImageTexture(ID3D11DeviceContext& context,
            ID3D11Texture2D& texture, const D3D11_TEXTURE2D_DESC& sourceDesc) noexcept;

        HRESULT PrepareTextureCopy(ID3D11DeviceContext& context,
            ID3D11Texture2D& texture, const D3D11_TEXTURE2D_DESC& sourceDesc) noexcept;
        void CommitTextureCopy() noexcept;
        void ClearTexturePool() noexcept;

        // 화면 배율에 맞는 기본 LOD를 구한다. 픽셀이나 GPU 자원은 생성하지 않는다.
        [[nodiscard]] std::uint32_t SelectLod(double zoom) noexcept;

        HRESULT UploadImage(
            std::uint32_t width,
            std::uint32_t height,
            std::uint32_t stride,
            std::span<const std::uint8_t> pixels,
            DXGI_FORMAT format);

    private:
        // 초기화에 사용한 장치의 참조를 보관해 이후 이미지 업로드에 사용한다.
        Microsoft::WRL::ComPtr<ID3D11Device> m_device;

        // 렌더 스레드에서만 접근하는 등록된 GPU 리소스다.
        std::vector<RegisteredTextureSlot> m_poolSlots;
        std::uint64_t m_poolGeneration = 0;
        HRESULT m_poolSyncError = S_OK;
        D3D11_TEXTURE2D_DESC m_poolTextureDesc{};

        Microsoft::WRL::ComPtr<ID3D11VertexShader> m_vertexShader;
        Microsoft::WRL::ComPtr<ID3D11PixelShader> m_pixelShader;
        Microsoft::WRL::ComPtr<ID3D11PixelShader> m_grayPixelShader;
        Microsoft::WRL::ComPtr<ID3D11PixelShader> m_wirePixelShader;

        Microsoft::WRL::ComPtr<ID3D11Buffer> m_vertexBuffer;
        Microsoft::WRL::ComPtr<ID3D11InputLayout> m_inputLayout;
        Microsoft::WRL::ComPtr<ID3D11Buffer> m_transformBuffer;

        TileCache m_tileCache;
        std::optional<std::uint32_t> m_selectedLod;
        // 목표와 별개로 화면에 실제 표시하는 단계다. GPU 준비가 끝나야 교체한다.
        std::optional<std::uint32_t> m_displayedLod;
        // 빠른 줌아웃에 대비해 준비된 저해상도 단계 하나를 유지한다.
        std::optional<std::uint32_t> m_fallbackLod;

        // 이번 렌더링에서 예산 때문에 미룬 GPU 타일이 있는지 나타낸다.
        bool m_hasPendingTileUploads = false;

        // 입력 풀과 독립적으로 마지막 복사본을 유지한다.
        // 표시 영역과 실제 복사 대상의 크기는 다를 수 있다.
        // 공유 키 반환이 성공하기 전에는 현재 화면용 텍스처를 덮어쓰지 않는다.
        D3D11_TEXTURE2D_DESC m_copyDesc{};
        Microsoft::WRL::ComPtr<ID3D11Texture2D> m_copyTexture;
        Microsoft::WRL::ComPtr<ID3D11ShaderResourceView> m_copySRV;
        D3D11_TEXTURE2D_DESC m_imageTextureDesc{};
        Microsoft::WRL::ComPtr<ID3D11Texture2D> m_imageTexture;
        Microsoft::WRL::ComPtr<ID3D11ShaderResourceView> m_imageSRV;
        Microsoft::WRL::ComPtr<ID3D11SamplerState> m_imageSampler;

        DXGI_FORMAT m_imageFormat = DXGI_FORMAT_UNKNOWN;
        std::uint32_t m_imageWidth = 0;
        std::uint32_t m_imageHeight = 0;
    };
}
