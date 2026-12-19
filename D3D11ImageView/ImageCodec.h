#pragma once

#include "ImageData.h"

#include <wincodec.h>
#include <wrl/client.h>

#include <cstdint>    // for std::uint64_t
#include <stop_token> // for std::stop_token

namespace D3D11ImageView
{
    // COM 초기화와 해제 사이에 파일 작업 스레드에서만 사용한다.
    class ImageCodec
    {
    public:
        explicit ImageCodec(std::stop_token stop);
        void Load(const wchar_t* path, ImageData& output, std::uint64_t limit);
        void Save(const wchar_t* path, const ImageData& image);

    private:
        void Encode(const wchar_t* path, const ImageData& image, REFGUID container);
        Microsoft::WRL::ComPtr<IWICImagingFactory> m_factory;
        std::stop_token m_stop;
    };
}
