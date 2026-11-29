#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include <wincodec.h>
#include <wrl/client.h>

#include "sprite_pixels.hpp"

#include <algorithm>
#include <cmath>

namespace dockadia {
namespace {

using Microsoft::WRL::ComPtr;
bool DecodePng(IWICImagingFactory& factory, int id, unsigned width, unsigned height,
               std::span<std::uint32_t> pixels) {
    const HMODULE module = GetModuleHandleW(nullptr);
    const HRSRC resource = FindResourceW(module, MAKEINTRESOURCEW(id), RT_RCDATA);
    const HGLOBAL data = resource ? LoadResource(module, resource) : nullptr;
    auto* bytes = data ? static_cast<BYTE*>(LockResource(data)) : nullptr;
    if (!bytes) {
        return false;
    }
    ComPtr<IWICStream> stream;
    ComPtr<IWICBitmapDecoder> decoder;
    ComPtr<IWICBitmapFrameDecode> frame;
    ComPtr<IWICFormatConverter> converter;
    UINT actualWidth{}, actualHeight{};
    return SUCCEEDED(factory.CreateStream(&stream)) &&
           SUCCEEDED(stream->InitializeFromMemory(bytes, SizeofResource(module, resource))) &&
           SUCCEEDED(factory.CreateDecoderFromStream(stream.Get(), nullptr, WICDecodeMetadataCacheOnLoad, &decoder)) &&
           SUCCEEDED(decoder->GetFrame(0, &frame)) && SUCCEEDED(frame->GetSize(&actualWidth, &actualHeight)) &&
           actualWidth == width && actualHeight == height && SUCCEEDED(factory.CreateFormatConverter(&converter)) &&
           SUCCEEDED(converter->Initialize(frame.Get(), GUID_WICPixelFormat32bppPBGRA, WICBitmapDitherTypeNone,
                                           nullptr, 0, WICBitmapPaletteTypeCustom)) &&
           SUCCEEDED(converter->CopyPixels(nullptr, width * 4, static_cast<UINT>(pixels.size_bytes()),
                                           reinterpret_cast<BYTE*>(pixels.data())));
}

std::uint32_t Over(std::uint32_t src, std::uint32_t dst) {
    if (src == 0) {
        return dst;
    }
    const auto weight = 255u - (src >> 24);
    const auto scale = [weight](std::uint32_t color) {
        const auto scaled = (color & 0x00ff00ffu) * weight + 0x00800080u;
        return ((scaled + ((scaled >> 8) & 0x00ff00ffu)) >> 8) & 0x00ff00ffu;
    };
    return src + scale(dst) + (scale(dst >> 8) << 8);
}

std::uint32_t AreaPixel(std::span<const std::uint32_t> atlas, int stride, PixelRect sprite,
                       float left, float top, float right, float bottom) {
    const int x0 = std::max(0, static_cast<int>(std::floor(left)));
    const int x1 = std::min(sprite.width, static_cast<int>(std::ceil(right)));
    const int y0 = std::max(0, static_cast<int>(std::floor(top)));
    const int y1 = std::min(sprite.height, static_cast<int>(std::ceil(bottom)));
    float red{}, green{}, blue{}, alpha{};
    for (int y = y0; y < y1; ++y) {
        const float weightY = std::min(bottom, static_cast<float>(y + 1)) -
                              std::max(top, static_cast<float>(y));
        for (int x = x0; x < x1; ++x) {
            const float weight = weightY * (std::min(right, static_cast<float>(x + 1)) -
                                            std::max(left, static_cast<float>(x)));
            const auto pixel = atlas[(sprite.y + y) * stride + sprite.x + x];
            blue += (pixel & 255u) * weight;
            green += ((pixel >> 8) & 255u) * weight;
            red += ((pixel >> 16) & 255u) * weight;
            alpha += (pixel >> 24) * weight;
        }
    }
    // The full footprint includes transparent space beyond the sprite. Averaging
    // premultiplied colors along with alpha keeps the edge free of dark fringes.
    const float area = (right - left) * (bottom - top);
    const auto channel = [area](float value) {
        return static_cast<std::uint32_t>(std::clamp(value / area + .5f, 0.f, 255.f));
    };
    return channel(blue) | (channel(green) << 8) | (channel(red) << 16) | (channel(alpha) << 24);
}

}

bool LoadSpritePng(unsigned id, unsigned width, unsigned height, std::span<std::uint32_t> pixels) {
    const HRESULT init = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    if (FAILED(init) && init != RPC_E_CHANGED_MODE) return false;
    bool loaded{};
    {
        ComPtr<IWICImagingFactory> factory;
        loaded = SUCCEEDED(CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&factory))) &&
                 DecodePng(*factory.Get(), id, width, height, pixels);
    }
    if (SUCCEEDED(init)) CoUninitialize();
    return loaded;
}

std::vector<std::byte> EncodeSpritePng(unsigned width, unsigned height, std::span<std::uint32_t> straightBgra) {
    if (!width || !height || width > 4096 || height > 4096 || straightBgra.size() !=
        static_cast<std::size_t>(width) * height) return {};
    const HRESULT init = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    if (FAILED(init) && init != RPC_E_CHANGED_MODE) return {};
    struct Uninitialize {
        HRESULT result;
        ~Uninitialize() { if (SUCCEEDED(result)) CoUninitialize(); }
    } apartment{init};

    ComPtr<IWICImagingFactory> factory;
    ComPtr<IStream> stream;
    ComPtr<IWICBitmapEncoder> encoder;
    ComPtr<IWICBitmapFrameEncode> frame;
    auto format = GUID_WICPixelFormat32bppBGRA;
    if (FAILED(CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&factory))) ||
        FAILED(CreateStreamOnHGlobal(nullptr, TRUE, &stream)) ||
        FAILED(factory->CreateEncoder(GUID_ContainerFormatPng, nullptr, &encoder)) ||
        FAILED(encoder->Initialize(stream.Get(), WICBitmapEncoderNoCache)) ||
        FAILED(encoder->CreateNewFrame(&frame, nullptr)) || FAILED(frame->Initialize(nullptr)) ||
        FAILED(frame->SetSize(width, height)) || FAILED(frame->SetPixelFormat(&format)) ||
        !IsEqualGUID(format, GUID_WICPixelFormat32bppBGRA) ||
        FAILED(frame->WritePixels(height, width * 4, static_cast<UINT>(straightBgra.size_bytes()),
                                  reinterpret_cast<BYTE*>(straightBgra.data()))) ||
        FAILED(frame->Commit()) || FAILED(encoder->Commit())) return {};
    STATSTG info{};
    LARGE_INTEGER offset{};
    if (FAILED(stream->Stat(&info, STATFLAG_NONAME)) || info.cbSize.HighPart ||
        FAILED(stream->Seek(offset, STREAM_SEEK_SET, nullptr))) return {};
    std::vector<std::byte> bytes(info.cbSize.LowPart);
    ULONG read{};
    if (FAILED(stream->Read(bytes.data(), info.cbSize.LowPart, &read)) || read != info.cbSize.LowPart) return {};
    return bytes;
}

void BlendSprite(std::span<std::uint32_t> output, int width, int height, std::span<const std::uint32_t> atlas,
          int stride, PixelRect sprite, float x, float y, float w, float h, bool flip, SpriteSampling sampling) {
    const int x0 = std::max(0, static_cast<int>(std::floor(x - 1.f)));
    const int x1 = std::min(width, static_cast<int>(std::ceil(x + w + 1.f)));
    const int y0 = std::max(0, static_cast<int>(std::floor(y - 1.f)));
    const int y1 = std::min(height, static_cast<int>(std::ceil(y + h + 1.f)));
    const float stepX = sprite.width / w;
    const float stepY = sprite.height / h;
    if (sampling == SpriteSampling::Area && (stepX > 1.f || stepY > 1.f)) {
        const float halfX = std::max(1.f, stepX) * .5f;
        const float halfY = std::max(1.f, stepY) * .5f;
        for (int row = y0; row < y1; ++row) {
            const float centerY = (row + .5f - y) * stepY;
            auto* target = output.data() + row * width;
            for (int col = x0; col < x1; ++col) {
                const float u = (col + .5f - x) * stepX;
                const float centerX = flip ? sprite.width - u : u;
                target[col] = Over(AreaPixel(atlas, stride, sprite, centerX - halfX, centerY - halfY,
                                             centerX + halfX, centerY + halfY), target[col]);
            }
        }
        return;
    }
    const auto texel = [&](int x, int y) {
        return x >= 0 && x < sprite.width && y >= 0 && y < sprite.height ?
               atlas[(sprite.y + y) * stride + sprite.x + x] : 0u;
    };
    if (sampling == SpriteSampling::Nearest) {
        for (int row = y0; row < y1; ++row) {
            const int sourceY = static_cast<int>(std::floor((row + .5f - y) * stepY));
            if (sourceY < 0 || sourceY >= sprite.height) continue;
            auto* target = output.data() + row * width;
            for (int col = x0; col < x1; ++col) {
                int sourceX = static_cast<int>(std::floor((col + .5f - x) * stepX));
                if (flip) sourceX = sprite.width - 1 - sourceX;
                target[col] = Over(texel(sourceX, sourceY), target[col]);
            }
        }
        return;
    }
    for (int row = y0; row < y1; ++row) {
        const float sy = (row + .5f - y) * stepY - .5f;
        if (sy < -1.f || sy >= sprite.height) continue;
        const int top = static_cast<int>(std::floor(sy));
        const auto fy = static_cast<unsigned>((sy - top) * 256.f);
        auto* target = output.data() + row * width;
        for (int col = x0; col < x1; ++col) {
            const float u = (col + .5f - x) * stepX;
            const float sx = (flip ? sprite.width - u : u) - .5f;
            if (sx < -1.f || sx >= sprite.width) continue;
            const int left = static_cast<int>(std::floor(sx));
            const auto fx = static_cast<unsigned>((sx - left) * 256.f);
            const auto upper = InterpolatePixel(texel(left, top), texel(left + 1, top), fx);
            const auto lower = InterpolatePixel(texel(left, top + 1), texel(left + 1, top + 1), fx);
            target[col] = Over(InterpolatePixel(upper, lower, fy), target[col]);
        }
    }
}

}
