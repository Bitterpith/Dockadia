#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include <audioclient.h>
#include <audioclientactivationparams.h>
#include <mmdeviceapi.h>
#include <mmreg.h>
#include <ks.h>
#include <ksmedia.h>
#include <wrl/client.h>
#include <wrl/implements.h>

#include "playback_audio.hpp"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <memory>
#include <string>
#include <system_error>
#include <vector>

namespace dockadia {
namespace {

using Microsoft::WRL::ComPtr;
using UniqueEvent = std::unique_ptr<void, decltype(&CloseHandle)>;
constexpr auto RetryMs = 750u;
constexpr auto CheckEndpointMs = 1000u;

class ProcessLoopbackActivation final : public Microsoft::WRL::RuntimeClass<
    Microsoft::WRL::RuntimeClassFlags<Microsoft::WRL::ClassicCom>, Microsoft::WRL::FtmBase,
    IActivateAudioInterfaceCompletionHandler> {
public:
    ComPtr<IAudioClient> Open(HANDLE stopped) {
        if (!ready_) return {};
        params_.ActivationType = AUDIOCLIENT_ACTIVATION_TYPE_PROCESS_LOOPBACK;
        params_.ProcessLoopbackParams = {GetCurrentProcessId(), PROCESS_LOOPBACK_MODE_EXCLUDE_TARGET_PROCESS_TREE};
        request_.vt = VT_BLOB;
        request_.blob.cbSize = sizeof(params_);
        request_.blob.pBlobData = reinterpret_cast<BYTE*>(&params_);
        ComPtr<IActivateAudioInterfaceAsyncOperation> operation;
        // Hold the activation parameters and event until the callback, even when stopping the worker.
        AddRef();
        if (FAILED(ActivateAudioInterfaceAsync(VIRTUAL_AUDIO_DEVICE_PROCESS_LOOPBACK,
                    __uuidof(IAudioClient), &request_, this, &operation))) {
            Release();
            return {};
        }
        const HANDLE handles[]{stopped, ready_.get()};
        if (WaitForMultipleObjects(ARRAYSIZE(handles), handles, FALSE, 1500) != WAIT_OBJECT_0 + 1)
            return {};
        return client_;
    }

    HRESULT STDMETHODCALLTYPE ActivateCompleted(IActivateAudioInterfaceAsyncOperation* operation) override {
        HRESULT status{};
        ComPtr<IUnknown> result;
        if (SUCCEEDED(operation->GetActivateResult(&status, &result)) && SUCCEEDED(status) && result)
            result.As(&client_);
        SetEvent(ready_.get());
        Release();
        return S_OK;
    }

private:
    UniqueEvent ready_{CreateEventW(nullptr, FALSE, FALSE, nullptr), CloseHandle};
    AUDIOCLIENT_ACTIVATION_PARAMS params_{};
    PROPVARIANT request_{};
    ComPtr<IAudioClient> client_;
};

bool CopyCapturePacket(BYTE* destination, const BYTE* source, std::size_t bytes) noexcept {
    __try {
        std::memcpy(destination, source, bytes);
        return true;
    } __except ((GetExceptionCode() == EXCEPTION_ACCESS_VIOLATION &&
                 GetExceptionInformation()->ExceptionRecord->ExceptionInformation[0] == 0)
                    ? EXCEPTION_EXECUTE_HANDLER : EXCEPTION_CONTINUE_SEARCH) {
        return false;
    }
}

template<class Sample>
Sample ReadSample(const BYTE* bytes) {
    Sample value{};
    std::memcpy(&value, bytes, sizeof(value));
    return value;
}

enum class SampleFormat { Float32, Pcm8, Pcm16, Pcm24, Pcm32 };

float DecodeSample(const BYTE* bytes, SampleFormat format) {
    switch (format) {
    case SampleFormat::Float32: {
        const auto value = ReadSample<float>(bytes);
        return std::isfinite(value) ? std::clamp(value, -1.f, 1.f) : 0.f;
    }
    case SampleFormat::Pcm8: return (static_cast<float>(*bytes) - 128.f) / 128.f;
    case SampleFormat::Pcm16: return ReadSample<std::int16_t>(bytes) / 32768.f;
    case SampleFormat::Pcm24: {
        const int value = bytes[0] | (bytes[1] << 8) | (bytes[2] << 16);
        return static_cast<float>((value ^ 0x800000) - 0x800000) / 8388608.f;
    }
    case SampleFormat::Pcm32: return static_cast<float>(ReadSample<std::int32_t>(bytes)) / 2147483648.f;
    }
    return 0.f;
}

class PlaybackMeter {
public:
    bool Configure(const WAVEFORMATEX& format, UINT32 bufferFrames) {
        WORD tag = format.wFormatTag;
        if (tag == WAVE_FORMAT_EXTENSIBLE) {
            if (format.cbSize < sizeof(WAVEFORMATEXTENSIBLE) - sizeof(WAVEFORMATEX)) return false;
            const auto& subtype = reinterpret_cast<const WAVEFORMATEXTENSIBLE&>(format).SubFormat;
            if (IsEqualGUID(subtype, KSDATAFORMAT_SUBTYPE_IEEE_FLOAT)) tag = WAVE_FORMAT_IEEE_FLOAT;
            else if (IsEqualGUID(subtype, KSDATAFORMAT_SUBTYPE_PCM)) tag = WAVE_FORMAT_PCM;
        }
        if (tag == WAVE_FORMAT_IEEE_FLOAT && format.wBitsPerSample == 32) {
            format_ = SampleFormat::Float32;
        } else if (tag == WAVE_FORMAT_PCM) {
            switch (format.wBitsPerSample) {
            case 8: format_ = SampleFormat::Pcm8; break;
            case 16: format_ = SampleFormat::Pcm16; break;
            case 24: format_ = SampleFormat::Pcm24; break;
            case 32: format_ = SampleFormat::Pcm32; break;
            default: return false;
            }
        } else {
            return false;
        }
        sampleBytes_ = format.wBitsPerSample / 8;
        frameBytes_ = format.nBlockAlign;
        if (!bufferFrames || !format.nSamplesPerSec || !format.nChannels ||
            frameBytes_ < sampleBytes_ * format.nChannels)
            return false;
        channels_ = format.nChannels;
        sampleRate_ = format.nSamplesPerSec;
        leftWeight_ = 1.f / static_cast<float>((format.nChannels + 1) / 2);
        rightWeight_ = 1.f / static_cast<float>(std::max(1, format.nChannels / 2));
        packet_.resize(static_cast<std::size_t>(bufferFrames) * frameBytes_);
        return true;
    }

    bool Drain(IAudioCaptureClient& capture, bool analyzeSpectrum, bool analyzeLightPad,
               PlaybackLevels& levels, bool& updated) {
        if (analyzeSpectrum && !analyzingSpectrum_) spectrum_.Configure(sampleRate_);
        if (analyzeLightPad && !analyzingLightPad_) lightPad_.Configure(sampleRate_);
        analyzingLightPad_ = analyzeLightPad;
        analyzingSpectrum_ = analyzeSpectrum;
        const bool analyze = analyzeSpectrum || analyzeLightPad;
        unsigned samples{};
        float overall{};
        for (;;) {
            UINT32 available{};
            if (FAILED(capture.GetNextPacketSize(&available))) return false;
            if (!available) break;
            BYTE* data{};
            UINT32 frames{};
            DWORD flags{};
            if (FAILED(capture.GetBuffer(&data, &frames, &flags, nullptr, nullptr))) return false;

            const bool hasSamples = analyze && data && !(flags & AUDCLNT_BUFFERFLAGS_SILENT);
            if (hasSamples) {
                const auto bytes = static_cast<std::size_t>(frames) * frameBytes_;
                if (bytes > packet_.size() || !CopyCapturePacket(packet_.data(), data, bytes)) {
                    capture.ReleaseBuffer(0);
                    return false;
                }
            }
            if (FAILED(capture.ReleaseBuffer(frames))) return false;

            if (analyzeLightPad && (flags & AUDCLNT_BUFFERFLAGS_DATA_DISCONTINUITY))
                lightPad_.Configure(sampleRate_);
            if (analyzeSpectrum && (flags & AUDCLNT_BUFFERFLAGS_DATA_DISCONTINUITY)) spectrum_.Reset();
            if (hasSamples) {
                const BYTE* frameData = packet_.data();
                for (UINT32 frame = 0; frame < frames; ++frame, frameData += frameBytes_) {
                    const BYTE* sample = frameData;
                    float sides[2]{};
                    for (unsigned i = 0; i < channels_; ++i) {
                        const float value = DecodeSample(sample, format_);
                        sample += sampleBytes_;
                        if (analyzeSpectrum) overall += value * value;
                        sides[i & 1u] += value;
                    }
                    Push(sides[0]*leftWeight_, channels_ == 1 ? sides[0] : sides[1]*rightWeight_);
                }
            } else if (analyze) {
                for (UINT32 frame = 0; frame < frames; ++frame) Push(0.f, 0.f);
            }
            samples += frames * channels_;
        }
        updated = samples != 0;
        if (updated && analyzeSpectrum) {
            const float count = static_cast<float>(samples);
            const float rms = std::sqrt(overall / count);
            const float seconds = count/(static_cast<float>(sampleRate_)*static_cast<float>(channels_));
            levels = {rms, spectrum_.Levels(), reference_.Advance(rms, seconds)};
        }
        return true;
    }

    const audio::LightPadFrame& LightPadFrame() const { return lightPad_.Frame(); }

private:
    void Push(float left, float right) {
        if (analyzingLightPad_) lightPad_.Push(left, right);
        if (analyzingSpectrum_) spectrum_.Push(left, right);
    }

    PlaybackSpectrum spectrum_;
    audio::LightPadAnalysis lightPad_;
    PlaybackReference reference_;
    std::vector<BYTE> packet_;
    SampleFormat format_{};
    unsigned sampleBytes_{}, frameBytes_{}, sampleRate_{}, channels_{};
    float leftWeight_{}, rightWeight_{};
    bool analyzingSpectrum_{}, analyzingLightPad_{};
};

std::wstring EndpointId(IMMDeviceEnumerator& enumerator, ComPtr<IMMDevice>& endpoint) {
    if (FAILED(enumerator.GetDefaultAudioEndpoint(eRender, eMultimedia, &endpoint))) return {};
    wchar_t* id{};
    if (FAILED(endpoint->GetId(&id))) return {};
    const std::unique_ptr<wchar_t, decltype(&CoTaskMemFree)> text(id, CoTaskMemFree);
    return text ? text.get() : L"";
}

bool ReadStream(IAudioClient& client, const WAVEFORMATEX& format, DWORD streamFlags, HANDLE stopped,
                std::atomic<PlaybackLevels>& levels, std::atomic<std::uint64_t>& sampledAt,
                const std::atomic_bool& spectrumEnabled,
                const std::atomic_bool& lightPadEnabled, audio::LightPadFrame& lightPad, std::mutex& lightPadMutex,
                IMMDeviceEnumerator* endpoints = nullptr,
                const std::wstring& deviceId = {}) {
    ComPtr<IAudioCaptureClient> capture;
    const UniqueEvent ready(CreateEventW(nullptr, FALSE, FALSE, nullptr), CloseHandle);
    PlaybackMeter meter;
    UINT32 bufferFrames{};
    if (!ready ||
        FAILED(client.Initialize(AUDCLNT_SHAREMODE_SHARED,
            AUDCLNT_STREAMFLAGS_LOOPBACK | AUDCLNT_STREAMFLAGS_EVENTCALLBACK | streamFlags, 0, 0, &format, nullptr)) ||
        FAILED(client.GetBufferSize(&bufferFrames)) || !meter.Configure(format, bufferFrames) ||
        FAILED(client.SetEventHandle(ready.get())) ||
        FAILED(client.GetService(IID_PPV_ARGS(&capture))) || FAILED(client.Start())) return false;

    const HANDLE handles[]{stopped, ready.get()};
    auto checkEndpoint = GetTickCount64() + CheckEndpointMs;
    for (;;) {
        const auto now = GetTickCount64();
        if (endpoints && now >= checkEndpoint) {
            ComPtr<IMMDevice> current;
            if (EndpointId(*endpoints, current) != deviceId) break;
            checkEndpoint = now + CheckEndpointMs;
        }
        const auto timeout = endpoints ? static_cast<DWORD>(checkEndpoint - now) : CheckEndpointMs;
        const auto wait = WaitForMultipleObjects(ARRAYSIZE(handles), handles, FALSE,
                                                  timeout);
        if (wait != WAIT_OBJECT_0 + 1 && wait != WAIT_TIMEOUT) break;
        PlaybackLevels value;
        bool updated{};
        const bool spectrum = spectrumEnabled.load(std::memory_order_relaxed);
        const bool pad = lightPadEnabled.load(std::memory_order_relaxed);
        if (!meter.Drain(*capture.Get(), spectrum, pad, value, updated)) break;
        if (updated) {
            if (spectrum) levels.store(value, std::memory_order_relaxed);
            sampledAt.store(GetTickCount64(), std::memory_order_release);
            if (pad) {
                const std::lock_guard lock(lightPadMutex);
                lightPad = meter.LightPadFrame();
                lightPad.sampledAtMs = GetTickCount64();
            }
        }
    }
    client.Stop();
    return true;
}

void ReadPlayback(HANDLE stopped, std::atomic<PlaybackLevels>& levels, std::atomic<std::uint64_t>& sampledAt,
                  const std::atomic_bool& spectrumEnabled,
                  const std::atomic_bool& lightPadEnabled, audio::LightPadFrame& lightPad, std::mutex& lightPadMutex) {
    constexpr WAVEFORMATEX processFormats[]{
        {WAVE_FORMAT_IEEE_FLOAT, 2, 48000, 384000, 8, 32, 0},
        {WAVE_FORMAT_PCM, 2, 44100, 176400, 4, 16, 0},
    };
    for (const auto& format : processFormats) {
        if (WaitForSingleObject(stopped, 0) != WAIT_TIMEOUT) return;
        const auto activation = Microsoft::WRL::Make<ProcessLoopbackActivation>();
        if (!activation) break;
        const auto client = activation->Open(stopped);
        if (!client) break;
        if (ReadStream(*client.Get(), format, AUDCLNT_STREAMFLAGS_AUTOCONVERTPCM, stopped,
                       levels, sampledAt, spectrumEnabled, lightPadEnabled, lightPad, lightPadMutex)) return;
    }
    if (WaitForSingleObject(stopped, 0) != WAIT_TIMEOUT) return;

    ComPtr<IMMDeviceEnumerator> enumerator;
    ComPtr<IMMDevice> endpoint;
    ComPtr<IAudioClient> client;
    if (FAILED(CoCreateInstance(__uuidof(MMDeviceEnumerator), nullptr, CLSCTX_INPROC_SERVER,
                                 IID_PPV_ARGS(&enumerator)))) return;
    const auto id = EndpointId(*enumerator.Get(), endpoint);
    if (id.empty() || FAILED(endpoint->Activate(__uuidof(IAudioClient), CLSCTX_ALL, nullptr,
                                               reinterpret_cast<void**>(client.GetAddressOf())))) return;
    WAVEFORMATEX* rawFormat{};
    if (FAILED(client->GetMixFormat(&rawFormat))) return;
    const std::unique_ptr<WAVEFORMATEX, decltype(&CoTaskMemFree)> format(rawFormat, CoTaskMemFree);
    ReadStream(*client.Get(), *format, 0, stopped, levels, sampledAt, spectrumEnabled, lightPadEnabled, lightPad, lightPadMutex, enumerator.Get(), id);
}

struct AudioMonitor {
    PlaybackAudio playback;
    unsigned listeners{}, spectrumListeners{}, lightPadListeners{};
};

AudioMonitor& SharedAudio() {
    static AudioMonitor monitor;
    return monitor;
}

}

PlaybackListener::~PlaybackListener() {
    SetListening(false);
}

void PlaybackListener::SetListening(bool listening) {
    if (listening_ == listening) return;
    listening_ = listening;
    auto& monitor = SharedAudio();
    auto& specific = analysis_ == Analysis::LightPad ? monitor.lightPadListeners : monitor.spectrumListeners;
    if (listening) {
        if (specific++ == 0) {
            if (analysis_ == Analysis::LightPad) monitor.playback.SetLightPadEnabled(true);
            else monitor.playback.SetSpectrumEnabled(true);
        }
        if (monitor.listeners++ == 0) monitor.playback.SetPlaying(true);
    } else {
        if (--specific == 0) {
            if (analysis_ == Analysis::LightPad) monitor.playback.SetLightPadEnabled(false);
            else monitor.playback.SetSpectrumEnabled(false);
        }
        if (--monitor.listeners == 0) monitor.playback.SetPlaying(false);
    }
}

PlaybackLevels PlaybackListener::Levels() const {
    return listening_ ? SharedAudio().playback.Levels() : PlaybackLevels{};
}

audio::LightPadFrame PlaybackListener::LightPadLevels() const {
    return listening_ ? SharedAudio().playback.LightPadLevels() : audio::LightPadFrame{};
}

audio::LightPadFrame PlaybackAudio::LightPadLevels() const {
    const std::lock_guard lock(lightPadMutex_);
    const auto at = sampledAt_.load(std::memory_order_acquire);
    return at && lightPad_.sampledAtMs && GetTickCount64() - lightPad_.sampledAtMs <= 180 ? lightPad_ : audio::LightPadFrame{};
}

void PlaybackAudio::SetPlaying(bool playing) {
    if (playing && !worker_.joinable()) {
        try {
            worker_ = std::jthread([this](std::stop_token stop) { Run(stop); });
        } catch (const std::system_error&) {
            OutputDebugStringW(L"Dockadia: could not start playback audio monitor\n");
        }
    } else if (!playing && worker_.joinable()) {
        worker_.request_stop();
        worker_.join();
        sampledAt_.store(0, std::memory_order_release);
    }
}

PlaybackLevels PlaybackAudio::Levels() const {
    const auto at = sampledAt_.load(std::memory_order_acquire);
    return at && GetTickCount64() - at <= 180 ? levels_.load(std::memory_order_relaxed) : PlaybackLevels{};
}

void PlaybackAudio::Run(std::stop_token stop) {
    if (FAILED(CoInitializeEx(nullptr, COINIT_MULTITHREADED))) return;
    try {
        const UniqueEvent stopped(CreateEventW(nullptr, TRUE, FALSE, nullptr), CloseHandle);
        if (stopped) {
            const std::stop_callback wakeOnStop(stop, [handle = stopped.get()] { SetEvent(handle); });
            while (!stop.stop_requested()) {
                ReadPlayback(stopped.get(), levels_, sampledAt_, spectrumEnabled_, lightPadEnabled_, lightPad_, lightPadMutex_);
                sampledAt_.store(0, std::memory_order_release);
                if (WaitForSingleObject(stopped.get(), RetryMs) != WAIT_TIMEOUT) break;
            }
        }
    } catch (...) {
        sampledAt_.store(0, std::memory_order_release);
        OutputDebugStringW(L"Dockadia: playback audio monitor stopped\n");
    }
    CoUninitialize();
}

}

