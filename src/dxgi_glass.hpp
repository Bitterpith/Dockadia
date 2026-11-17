#pragma once

#include <windows.h>
#include <atomic>
#include <thread>

struct DxgiGlassConfig {
    HWND notificationWindow;
    HWND compositionWindow;
    HMONITOR monitor;
    RECT source;
    SIZE destination;
    bool light;
    UINT message;
    WPARAM generation;
};

class DxgiGlass {
public:
    void Start(DxgiGlassConfig config);
    void Stop();
    unsigned FramesPresented() const { return framesPresented_.load(std::memory_order_relaxed); }

private:
    std::atomic_uint framesPresented_{};
    std::jthread worker_;
};
