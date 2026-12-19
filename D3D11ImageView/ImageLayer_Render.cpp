#include "ImageLayer.h"

namespace D3D11ImageView
{
    HRESULT ImageLayer::Render(const FrameContext& frame)
    {
        m_lod.m_hasPendingUploads = false;

        // Initialize가 모든 자원 생성에 성공한 뒤에만 장치를 보관한다.
        if (!m_device)
        {
            return E_UNEXPECTED;
        }

        if (!IsVisible() || !HasImage())
        {
            return S_OK;
        }

        if (frame.m_viewWidth == 0 || frame.m_viewHeight == 0)
        {
            return E_INVALIDARG;
        }

        BindPipeline(frame.m_context);

        HRESULT result = S_OK;
        if (m_tileCache.HasImage())
        {
            result = RenderTiles(frame);
        }
        else
        {
            RenderTexture(frame);
        }

        // 빈 영역이나 그리기 실패를 포함해 레이어를 마칠 때 SRV를 한 번만 해제한다.
        ID3D11ShaderResourceView* emptyView = nullptr;
        frame.m_context.PSSetShaderResources(0, 1, &emptyView);

        return result;
    }

    ID3D11PixelShader* ImageLayer::ImagePixelShader() const noexcept
    {
        return GetImageFormat() == DXGI_FORMAT_R8_UNORM
            ? m_resources.m_grayPixelShader.Get() : m_resources.m_pixelShader.Get();
    }

    void ImageLayer::BindPipeline(ID3D11DeviceContext& context) const noexcept
    {
        ID3D11Buffer* transformBuffer = m_resources.m_transformBuffer.Get();
        context.VSSetConstantBuffers(0, 1, &transformBuffer);

        const UINT stride = static_cast<UINT>(sizeof(Vertex));
        const UINT offset = 0;

        ID3D11Buffer* vertexBuffer = m_resources.m_vertexBuffer.Get();

        context.IASetVertexBuffers(
            0,
            1,
            &vertexBuffer,
            &stride,
            &offset);

        context.IASetInputLayout(m_resources.m_inputLayout.Get());
        context.IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);

        context.VSSetShader(m_resources.m_vertexShader.Get(), nullptr, 0);

        context.PSSetShader(ImagePixelShader(), nullptr, 0);

        ID3D11SamplerState* imageSampler = m_resources.m_sampler.Get();
        context.PSSetSamplers(0, 1, &imageSampler);
    }

    void ImageLayer::RenderTexture(const FrameContext& frame) const noexcept
    {
        // 외부 입력은 텍스처 전체를 한 번에 그린다.
        const auto imageSize = GetImageSize();
        const ImageRegion region
        {
            { 0.0, 0.0 },
            { static_cast<double>(imageSize.m_width), static_cast<double>(imageSize.m_height) }
        };

        DrawImageRegion(frame, m_imageTexture.m_srv.Get(), region);
    }

    void ImageLayer::DrawImageRegion(
        const FrameContext& frame,
        ID3D11ShaderResourceView* imageView,
        const ImageRegion& region) const noexcept
    {
        auto& context = frame.m_context;
        const double viewWidth = frame.m_viewWidth;
        const double viewHeight = frame.m_viewHeight;
        const Point2D topLeft = frame.m_camera.ImageToView(region.m_topLeft);
        const Point2D bottomRight = frame.m_camera.ImageToView(region.m_bottomRight);

        // 뷰 좌표를 NDC로 바꿀 때 화면 아래쪽으로 증가하는 Y축을 뒤집는다.
        const ImageTransform transform
        {
            static_cast<float>(2.0 * (bottomRight.m_x - topLeft.m_x) / viewWidth),
            static_cast<float>(-2.0 * (bottomRight.m_y - topLeft.m_y) / viewHeight),
            static_cast<float>(2.0 * topLeft.m_x / viewWidth - 1.0),
            static_cast<float>(1.0 - 2.0 * topLeft.m_y / viewHeight),
            region.m_uvScaleX,
            region.m_uvScaleY,
            region.m_uvOffsetX,
            region.m_uvOffsetY
        };

        context.UpdateSubresource(
            m_resources.m_transformBuffer.Get(),
            0,
            nullptr,
            &transform,
            0,
            0);

        context.PSSetShaderResources(0, 1, &imageView);
        context.Draw(6, 0);

        if constexpr (renderWireFrame)
        {
            if (m_tileCache.HasImage())
            {
                DrawWireFrame(frame, transform);
            }
        }
    }

    void ImageLayer::DrawWireFrame(const FrameContext& frame, const ImageTransform& transform) const noexcept
    {
        auto& context = frame.m_context;
        // 기존 사각형 정점을 재사용해 타일 안쪽에 화면 1픽셀 두께의 띠 네 개를 그린다.
        // 삼각형 와이어프레임 모드와 달리 타일 내부의 대각선은 표시하지 않는다.
        const float pixelX = static_cast<float>(2.0 / frame.m_viewWidth);
        const float pixelY = static_cast<float>(2.0 / frame.m_viewHeight);
        const float width = transform.m_scaleX < pixelX ? transform.m_scaleX : pixelX;
        const float height = -transform.m_scaleY < pixelY ? -transform.m_scaleY : pixelY;

        const ImageTransform borders[]
        {
            { transform.m_scaleX, -height, transform.m_offsetX, transform.m_offsetY },
            { transform.m_scaleX, -height, transform.m_offsetX, transform.m_offsetY + transform.m_scaleY + height },
            { width, transform.m_scaleY, transform.m_offsetX, transform.m_offsetY },
            { width, transform.m_scaleY, transform.m_offsetX + transform.m_scaleX - width, transform.m_offsetY }
        };

        context.PSSetShader(m_resources.m_wirePixelShader.Get(), nullptr, 0);

        for (const auto& border : borders)
        {
            context.UpdateSubresource(m_resources.m_transformBuffer.Get(), 0, nullptr, &border, 0, 0);
            context.Draw(6, 0);
        }

        context.PSSetShader(ImagePixelShader(), nullptr, 0);
    }
}
