#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include "dxgi_glass.hpp"
#include "dxgi_glass_shaders.hpp"

#include <d3d11.h>
#include <d3dcompiler.h>
#include <dcomp.h>
#include <dxgi1_2.h>
#include <wrl/client.h>

#include <algorithm>
#include <chrono>
#include <cstring>
#include <new>
#include <vector>

namespace {
using Microsoft::WRL::ComPtr;
using Clock = std::chrono::steady_clock;
using namespace std::chrono_literals;

constexpr auto FrameInterval = 33ms;

void Check(HRESULT status) {
    if (FAILED(status)) {
        throw status;
    }
}

bool Overlaps(const RECT& first, const RECT& second) {
    return first.left < second.right && first.right > second.left &&
           first.top < second.bottom && first.bottom > second.top;
}

struct MonitorOutput {
    ComPtr<IDXGIAdapter1> adapter;
    ComPtr<IDXGIOutput1> output;
    DXGI_OUTPUT_DESC description;
};

MonitorOutput FindOutput(IDXGIFactory2* factory, HMONITOR monitor) {
    for (UINT index = 0;; ++index) {
        ComPtr<IDXGIAdapter1> adapter;
        const auto status = factory->EnumAdapters1(index, &adapter);
        if (status == DXGI_ERROR_NOT_FOUND) {
            break;
        }
        Check(status);
        for (UINT outputIndex = 0;; ++outputIndex) {
            ComPtr<IDXGIOutput> output;
            const auto outputStatus = adapter->EnumOutputs(outputIndex, &output);
            if (outputStatus == DXGI_ERROR_NOT_FOUND) {
                break;
            }
            Check(outputStatus);
            DXGI_OUTPUT_DESC description{};
            Check(output->GetDesc(&description));
            if (description.AttachedToDesktop && description.Monitor == monitor) {
                ComPtr<IDXGIOutput1> captureOutput;
                Check(output.As(&captureOutput));
                return {adapter, captureOutput, description};
            }
        }
    }
    throw DXGI_ERROR_NOT_FOUND;
}

ComPtr<ID3DBlob> Compile(const char* entry, const char* profile) {
    ComPtr<ID3DBlob> bytecode, errors;
    const auto result = D3DCompile(DxgiGlassShaders, std::strlen(DxgiGlassShaders), "TaskbarGlass",
                                   nullptr, nullptr, entry, profile,
                                   D3DCOMPILE_ENABLE_STRICTNESS | D3DCOMPILE_OPTIMIZATION_LEVEL3, 0,
                                   &bytecode, &errors);
    if (FAILED(result) && errors) {
        OutputDebugStringA(static_cast<const char*>(errors->GetBufferPointer()));
    }
    Check(result);
    return bytecode;
}

struct Texture {
    ComPtr<ID3D11Texture2D> texture;
    ComPtr<ID3D11ShaderResourceView> input;
    ComPtr<ID3D11RenderTargetView> output;
};

struct Parameters {
    int sourceWidth, sourceHeight;
    int sampleWidth, sampleHeight;
    int glassWidth, glassHeight;
    int light, horizontal;
};
static_assert(sizeof(Parameters) == 32);

class Renderer {
public:
    explicit Renderer(const DxgiGlassConfig& config) {
        ComPtr<IDXGIFactory2> factory;
        Check(CreateDXGIFactory1(IID_PPV_ARGS(&factory)));
        const auto output = FindOutput(factory.Get(), config.monitor);
        if (output.description.Rotation != DXGI_MODE_ROTATION_IDENTITY) {
            throw DXGI_ERROR_UNSUPPORTED;
        }
        crop_ = config.source;
        OffsetRect(&crop_, -output.description.DesktopCoordinates.left, -output.description.DesktopCoordinates.top);
        const auto bounds = output.description.DesktopCoordinates;
        if (crop_.left < 0 || crop_.top < 0 || crop_.right > bounds.right - bounds.left ||
            crop_.bottom > bounds.bottom - bounds.top || IsRectEmpty(&crop_)) {
            throw E_INVALIDARG;
        }

        const int width = crop_.right - crop_.left;
        const int height = crop_.bottom - crop_.top;
        params_ = {width, height, std::clamp((width + 7) / 8, 1, 1024), std::clamp((height + 7) / 8, 4, 28),
                   config.destination.cx, config.destination.cy, config.light ? 1 : 0, 0};

        const D3D_FEATURE_LEVEL levels[] = {D3D_FEATURE_LEVEL_11_0};
        Check(D3D11CreateDevice(output.adapter.Get(), D3D_DRIVER_TYPE_UNKNOWN, nullptr, D3D11_CREATE_DEVICE_BGRA_SUPPORT,
                                levels, ARRAYSIZE(levels), D3D11_SDK_VERSION, &device_, nullptr, &context_));
        Check(output.output->DuplicateOutput(device_.Get(), &duplication_));
        CreateComposition(factory.Get(), config.compositionWindow);
        CreatePipeline();
    }

    HRESULT RenderNext(std::stop_token stop, bool firstFrame, bool& presented) {
        presented = false;
        DXGI_OUTDUPL_FRAME_INFO frame{};
        ComPtr<IDXGIResource> resource;
        const auto acquired = duplication_->AcquireNextFrame(100, &frame, &resource);
        if (acquired == DXGI_ERROR_WAIT_TIMEOUT) {
            return S_OK;
        }
        if (FAILED(acquired)) {
            return acquired;
        }
        if (!stop.stop_requested() && (firstFrame || HasChangedSource(frame))) {
            // Keep the latest acquired image while waiting for the next allowed submission.
            std::this_thread::sleep_until(nextFrame_);
            if (!stop.stop_requested()) {
                ComPtr<ID3D11Texture2D> desktop;
                const auto textureResult = resource.As(&desktop);
                if (FAILED(textureResult)) {
                    duplication_->ReleaseFrame();
                    return textureResult;
                }
                const auto submitted = RenderFrame(desktop.Get(), stop, firstFrame);
                if (FAILED(submitted)) {
                    duplication_->ReleaseFrame();
                    return submitted;
                }
                presented = submitted == S_OK;
                if (presented) {
                    nextFrame_ = Clock::now() + FrameInterval;
                }
            }
        }
        return duplication_->ReleaseFrame();
    }

private:
    void CreateComposition(IDXGIFactory2* factory, HWND window) {
        DXGI_SWAP_CHAIN_DESC1 swap{};
        swap.Width = static_cast<UINT>(params_.glassWidth);
        swap.Height = static_cast<UINT>(params_.glassHeight);
        swap.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
        swap.SampleDesc.Count = 1;
        swap.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
        swap.BufferCount = 2;
        swap.Scaling = DXGI_SCALING_STRETCH;
        swap.SwapEffect = DXGI_SWAP_EFFECT_FLIP_SEQUENTIAL;
        swap.AlphaMode = DXGI_ALPHA_MODE_PREMULTIPLIED;
        Check(factory->CreateSwapChainForComposition(device_.Get(), &swap, nullptr, &swapChain_));
        ComPtr<ID3D11Texture2D> buffer;
        Check(swapChain_->GetBuffer(0, IID_PPV_ARGS(&buffer)));
        Check(device_->CreateRenderTargetView(buffer.Get(), nullptr, &targetView_));

        ComPtr<IDXGIDevice> dxgiDevice;
        Check(device_.As(&dxgiDevice));
        Check(DCompositionCreateDevice(dxgiDevice.Get(), IID_PPV_ARGS(&composition_)));
        Check(composition_->CreateTargetForHwnd(window, TRUE, &compositionTarget_));
        Check(composition_->CreateVisual(&visual_));
        Check(visual_->SetContent(swapChain_.Get()));
        Check(compositionTarget_->SetRoot(visual_.Get()));
        Check(composition_->Commit());
    }

    void CreatePipeline() {
        static const auto vertex = Compile("Vertex", "vs_5_0");
        static const auto downsample = Compile("Downsample", "ps_5_0");
        static const auto blur = Compile("SmallBlur", "ps_5_0");
        static const auto glass = Compile("Glass", "ps_5_0");
        static const auto changed = Compile("MarkChanged", "ps_5_0");
        Check(device_->CreateVertexShader(vertex->GetBufferPointer(), vertex->GetBufferSize(), nullptr, &vertex_));
        downsample_ = CreatePixelShader(downsample.Get());
        blur_ = CreatePixelShader(blur.Get());
        glass_ = CreatePixelShader(glass.Get());
        changed_ = CreatePixelShader(changed.Get());

        cropped_ = CreateTexture(params_.sourceWidth, params_.sourceHeight, DXGI_FORMAT_B8G8R8A8_UNORM, false);
        sampled_ = CreateTexture(params_.sampleWidth, params_.sampleHeight, DXGI_FORMAT_R8G8B8A8_UNORM, true);
        previous_ = CreateTexture(params_.sampleWidth, params_.sampleHeight, DXGI_FORMAT_R8G8B8A8_UNORM, false);
        first_ = CreateTexture(params_.sampleWidth, params_.sampleHeight, DXGI_FORMAT_R8G8B8A8_UNORM, true);
        second_ = CreateTexture(params_.sampleWidth, params_.sampleHeight, DXGI_FORMAT_R8G8B8A8_UNORM, true);

        D3D11_BUFFER_DESC buffer{};
        buffer.ByteWidth = sizeof(Parameters);
        buffer.Usage = D3D11_USAGE_DEFAULT;
        buffer.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
        Check(device_->CreateBuffer(&buffer, nullptr, &constants_));
        const D3D11_QUERY_DESC query{D3D11_QUERY_OCCLUSION, 0};
        Check(device_->CreateQuery(&query, &changedPixels_));
        context_->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
        context_->VSSetShader(vertex_.Get(), nullptr, 0);
        context_->PSSetConstantBuffers(0, 1, constants_.GetAddressOf());
    }

    ComPtr<ID3D11PixelShader> CreatePixelShader(ID3DBlob* bytecode) const {
        ComPtr<ID3D11PixelShader> shader;
        Check(device_->CreatePixelShader(bytecode->GetBufferPointer(), bytecode->GetBufferSize(), nullptr, &shader));
        return shader;
    }

    Texture CreateTexture(int width, int height, DXGI_FORMAT format, bool output) const {
        D3D11_TEXTURE2D_DESC description{};
        description.Width = static_cast<UINT>(width);
        description.Height = static_cast<UINT>(height);
        description.MipLevels = 1;
        description.ArraySize = 1;
        description.Format = format;
        description.SampleDesc.Count = 1;
        description.BindFlags = D3D11_BIND_SHADER_RESOURCE | (output ? D3D11_BIND_RENDER_TARGET : 0);
        Texture texture;
        Check(device_->CreateTexture2D(&description, nullptr, &texture.texture));
        Check(device_->CreateShaderResourceView(texture.texture.Get(), nullptr, &texture.input));
        if (output) {
            Check(device_->CreateRenderTargetView(texture.texture.Get(), nullptr, &texture.output));
        }
        return texture;
    }

    bool HasChangedSource(const DXGI_OUTDUPL_FRAME_INFO& info) {
        if (info.LastPresentTime.QuadPart == 0) {
            return false;
        }
        if (info.TotalMetadataBufferSize == 0) {
            return true;
        }
        const UINT bytes = info.TotalMetadataBufferSize;
        dirty_.resize((bytes + sizeof(RECT) - 1) / sizeof(RECT));
        moves_.resize((bytes + sizeof(DXGI_OUTDUPL_MOVE_RECT) - 1) / sizeof(DXGI_OUTDUPL_MOVE_RECT));
        UINT dirtyBytes{}, moveBytes{};
        if (FAILED(duplication_->GetFrameDirtyRects(bytes, dirty_.data(), &dirtyBytes)) ||
            FAILED(duplication_->GetFrameMoveRects(bytes, moves_.data(), &moveBytes))) {
            return true;
        }
        for (std::size_t i = 0; i < dirtyBytes / sizeof(RECT); ++i) {
            if (Overlaps(dirty_[i], crop_)) {
                return true;
            }
        }
        for (std::size_t i = 0; i < moveBytes / sizeof(DXGI_OUTDUPL_MOVE_RECT); ++i) {
            const auto& move = moves_[i];
            const auto& dest = move.DestinationRect;
            const RECT origin{move.SourcePoint.x, move.SourcePoint.y,
                              move.SourcePoint.x + dest.right - dest.left, move.SourcePoint.y + dest.bottom - dest.top};
            if (Overlaps(origin, crop_) || Overlaps(dest, crop_)) {
                return true;
            }
        }
        return false;
    }

    void Draw(ID3D11PixelShader* shader, ID3D11ShaderResourceView* input, ID3D11RenderTargetView* output,
              int width, int height) {
        const D3D11_VIEWPORT viewport{0, 0, static_cast<float>(width), static_cast<float>(height), 0, 1};
        context_->RSSetViewports(1, &viewport);
        context_->OMSetRenderTargets(1, &output, nullptr);
        context_->PSSetShader(shader, nullptr, 0);
        context_->PSSetShaderResources(0, 1, &input);
        context_->Draw(3, 0);
        ID3D11ShaderResourceView* empty = nullptr;
        context_->PSSetShaderResources(0, 1, &empty);
    }

    HRESULT RenderFrame(ID3D11Texture2D* desktop, std::stop_token stop, bool firstFrame) {
        const D3D11_BOX region{static_cast<UINT>(crop_.left), static_cast<UINT>(crop_.top), 0,
                               static_cast<UINT>(crop_.right), static_cast<UINT>(crop_.bottom), 1};
        context_->CopySubresourceRegion(cropped_.texture.Get(), 0, 0, 0, 0, desktop, 0, &region);
        params_.horizontal = 1;
        context_->UpdateSubresource(constants_.Get(), 0, nullptr, &params_, 0, 0);
        Draw(downsample_.Get(), cropped_.input.Get(), sampled_.output.Get(), params_.sampleWidth, params_.sampleHeight);
        if (!firstFrame) {
            const auto changes = CheckForPixelChanges(stop);
            if (changes != S_OK) {
                return changes;
            }
        }
        Draw(blur_.Get(), sampled_.input.Get(), first_.output.Get(), params_.sampleWidth, params_.sampleHeight);
        params_.horizontal = 0;
        context_->UpdateSubresource(constants_.Get(), 0, nullptr, &params_, 0, 0);
        Draw(blur_.Get(), first_.input.Get(), second_.output.Get(), params_.sampleWidth, params_.sampleHeight);
        Draw(glass_.Get(), second_.input.Get(), targetView_.Get(), params_.glassWidth, params_.glassHeight);
        context_->OMSetRenderTargets(0, nullptr, nullptr);
        const auto submitted = Submit(stop);
        if (submitted == S_OK) {
            context_->CopyResource(previous_.texture.Get(), sampled_.texture.Get());
        }
        return submitted;
    }

    HRESULT CheckForPixelChanges(std::stop_token stop) {
        // The compositor can report a large dirty rectangle even when the sampled strip is unchanged.
        // Keep the pixels on the GPU and query only whether any sampled pixel passed the difference test.
        context_->PSSetShaderResources(1, 1, previous_.input.GetAddressOf());
        context_->Begin(changedPixels_.Get());
        Draw(changed_.Get(), sampled_.input.Get(), first_.output.Get(), params_.sampleWidth, params_.sampleHeight);
        context_->End(changedPixels_.Get());
        ID3D11ShaderResourceView* empty = nullptr;
        context_->PSSetShaderResources(1, 1, &empty);
        context_->Flush();
        while (!stop.stop_requested()) {
            UINT64 count{};
            const auto result = context_->GetData(changedPixels_.Get(), &count, sizeof(count), D3D11_ASYNC_GETDATA_DONOTFLUSH);
            if (result == S_OK) {
                return count == 0 ? S_FALSE : S_OK;
            }
            if (FAILED(result)) {
                return result;
            }
            std::this_thread::sleep_for(1ms);
        }
        return S_FALSE;
    }

    HRESULT Submit(std::stop_token stop) const {
        for (int attempt = 0; attempt != 12 && !stop.stop_requested(); ++attempt) {
            const auto status = swapChain_->Present(0, DXGI_PRESENT_DO_NOT_WAIT);
            if (status != DXGI_ERROR_WAS_STILL_DRAWING) {
                return status;
            }
            std::this_thread::sleep_for(1ms);
        }
        return S_FALSE;
    }

    RECT crop_{};
    Parameters params_{};
    Clock::time_point nextFrame_{};
    std::vector<RECT> dirty_;
    std::vector<DXGI_OUTDUPL_MOVE_RECT> moves_;
    ComPtr<ID3D11Device> device_;
    ComPtr<ID3D11DeviceContext> context_;
    ComPtr<IDXGIOutputDuplication> duplication_;
    ComPtr<IDXGISwapChain1> swapChain_;
    ComPtr<IDCompositionDevice> composition_;
    ComPtr<IDCompositionTarget> compositionTarget_;
    ComPtr<IDCompositionVisual> visual_;
    ComPtr<ID3D11RenderTargetView> targetView_;
    ComPtr<ID3D11VertexShader> vertex_;
    ComPtr<ID3D11PixelShader> downsample_, blur_, glass_, changed_;
    ComPtr<ID3D11Buffer> constants_;
    ComPtr<ID3D11Query> changedPixels_;
    Texture cropped_, sampled_, previous_, first_, second_;
};
}

void DxgiGlass::Start(DxgiGlassConfig config) {
    Stop();
    framesPresented_.store(0, std::memory_order_relaxed);
    worker_ = std::jthread([this, config](std::stop_token stop) {
        const auto initialized = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
        HRESULT result = initialized;
        try {
            Check(initialized);
            Renderer renderer(config);
            bool firstFrame = true;
            while (!stop.stop_requested()) {
                bool presented = false;
                Check(renderer.RenderNext(stop, firstFrame, presented));
                if (presented) {
                    framesPresented_.fetch_add(1, std::memory_order_relaxed);
                    if (firstFrame) {
                        firstFrame = false;
                        PostMessageW(config.notificationWindow, config.message, config.generation, S_OK);
                    }
                }
            }
        } catch (HRESULT status) {
            result = status;
        } catch (const std::bad_alloc&) {
            result = E_OUTOFMEMORY;
        }
        if (SUCCEEDED(initialized)) {
            CoUninitialize();
        }
        if (FAILED(result) && !stop.stop_requested()) {
            PostMessageW(config.notificationWindow, config.message, config.generation, result);
        }
    });
}

void DxgiGlass::Stop() {
    if (worker_.joinable()) {
        worker_.request_stop();
        worker_.join();
    }
}
