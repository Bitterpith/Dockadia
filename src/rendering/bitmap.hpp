#pragma once

#include <windows.h>

#include <cstdint>
#include <span>

class Bitmap {
public:
    Bitmap() = default;
    Bitmap(const Bitmap&) = delete;
    Bitmap& operator=(const Bitmap&) = delete;
    ~Bitmap() { Release(); }

    bool Resize(HDC compatible, int width, int height) {
        if (dc_ && width_ == width && height_ == height) {
            return true;
        }
        Release();
        BITMAPINFO info{};
        info.bmiHeader.biSize = sizeof(info.bmiHeader);
        info.bmiHeader.biWidth = width;
        info.bmiHeader.biHeight = -height;
        info.bmiHeader.biPlanes = 1;
        info.bmiHeader.biBitCount = 32;
        info.bmiHeader.biCompression = BI_RGB;
        void* bits = nullptr;
        dc_ = CreateCompatibleDC(compatible);
        if (!dc_) {
            return false;
        }
        bitmap_ = CreateDIBSection(compatible, &info, DIB_RGB_COLORS, &bits, nullptr, 0);
        if (!bitmap_) {
            Release();
            return false;
        }
        original_ = SelectObject(dc_, bitmap_);
        if (!original_ || original_ == HGDI_ERROR) {
            original_ = nullptr;
            Release();
            return false;
        }
        pixels_ = static_cast<std::uint32_t*>(bits);
        width_ = width;
        height_ = height;
        return true;
    }

    HDC Dc() const { return dc_; }
    int Width() const { return width_; }
    std::span<std::uint32_t> Pixels() const {
        return {pixels_, static_cast<std::size_t>(width_) * height_};
    }

    void Release() {
        if (original_) {
            SelectObject(dc_, original_);
        }
        if (bitmap_) {
            DeleteObject(bitmap_);
        }
        if (dc_) {
            DeleteDC(dc_);
        }
        original_ = nullptr;
        bitmap_ = nullptr;
        dc_ = nullptr;
        pixels_ = nullptr;
        width_ = 0;
        height_ = 0;
    }

private:
    HDC dc_{};
    HBITMAP bitmap_{};
    HGDIOBJ original_{};
    std::uint32_t* pixels_{};
    int width_ = 0;
    int height_ = 0;
};
