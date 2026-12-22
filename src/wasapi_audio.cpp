#include "wasapi_audio.h"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <ks.h>
#include <ksmedia.h>

namespace lr {

WasapiAudio::~WasapiAudio() {
    Stop();
}

bool WasapiAudio::Start(bool loopback) {
    Stop();
    {
        std::lock_guard<std::mutex> lock(mutex_);
        pcmQueue_.clear();
    }
    resamplePos_ = 0.0;
    running_ = true;
    thread_ = std::thread(&WasapiAudio::CaptureLoop, this, loopback);
    return true;
}

void WasapiAudio::Stop() {
    running_ = false;
    if (thread_.joinable()) {
        thread_.join();
    }
    std::lock_guard<std::mutex> lock(mutex_);
    pcmQueue_.clear();
    pcmQueue_.shrink_to_fit();
}

size_t WasapiAudio::PopSamples(std::vector<int16_t>& dst, size_t maxFrames) {
    std::lock_guard<std::mutex> lock(mutex_);
    const size_t availFrames = pcmQueue_.size() / kChannels;
    const size_t takeFrames = std::min(availFrames, maxFrames);
    if (takeFrames == 0) {
        dst.clear();
        return 0;
    }
    const size_t takeSamples = takeFrames * kChannels;
    dst.assign(pcmQueue_.begin(), pcmQueue_.begin() + takeSamples);
    pcmQueue_.erase(pcmQueue_.begin(), pcmQueue_.begin() + takeSamples);
    return takeFrames;
}

static bool IsFloatFormat(const WAVEFORMATEX* fmt) {
    if (fmt->wFormatTag == WAVE_FORMAT_IEEE_FLOAT) return true;
    if (fmt->wFormatTag == WAVE_FORMAT_EXTENSIBLE) {
        const auto* ext = reinterpret_cast<const WAVEFORMATEXTENSIBLE*>(fmt);
        return IsEqualGUID(ext->SubFormat, KSDATAFORMAT_SUBTYPE_IEEE_FLOAT);
    }
    return false;
}

static inline int16_t FloatToInt16(float f) {
    f = std::max(-1.0f, std::min(1.0f, f));
    return static_cast<int16_t>(f * 32767.0f);
}

void WasapiAudio::ConvertAndPush(const BYTE* data, UINT32 frames, const WAVEFORMATEX* fmt) {
    if (frames == 0 || !fmt) return;

    const bool isFloat = IsFloatFormat(fmt);
    const UINT32 inCh = fmt->nChannels;
    const double srcRate = static_cast<double>(fmt->nSamplesPerSec);
    const double step = srcRate / static_cast<double>(kSampleRate);

    auto readStereo = [&](UINT32 idx, int16_t& outL, int16_t& outR) {
        if (!data) {
            outL = outR = 0;
            return;
        }
        if (isFloat && fmt->wBitsPerSample == 32) {
            const float* f = reinterpret_cast<const float*>(data) + idx * inCh;
            outL = FloatToInt16(f[0]);
            outR = (inCh > 1) ? FloatToInt16(f[1]) : outL;
        } else if (fmt->wBitsPerSample == 16) {
            const int16_t* s = reinterpret_cast<const int16_t*>(data) + idx * inCh;
            outL = s[0];
            outR = (inCh > 1) ? s[1] : outL;
        } else {
            outL = outR = 0;
        }
    };

    std::lock_guard<std::mutex> lock(mutex_);
    // Cap queue to ~1 second of audio to avoid unbounded memory growth
    constexpr size_t kMaxQueueSamples = kSampleRate * kChannels;
    if (pcmQueue_.size() > kMaxQueueSamples) {
        pcmQueue_.erase(pcmQueue_.begin(), pcmQueue_.begin() + (pcmQueue_.size() - kMaxQueueSamples / 2));
    }

    while (resamplePos_ < static_cast<double>(frames)) {
        UINT32 idx = static_cast<UINT32>(resamplePos_);
        int16_t l = 0, r = 0;
        readStereo(idx, l, r);
        pcmQueue_.push_back(l);
        pcmQueue_.push_back(r);
        resamplePos_ += step;
    }
    resamplePos_ -= static_cast<double>(frames);
}

void WasapiAudio::CaptureLoop(bool loopback) {
    HRESULT coHr = CoInitializeEx(nullptr, COINIT_MULTITHREADED);

    ComPtr<IMMDeviceEnumerator> enumerator;
    if (FAILED(CoCreateInstance(__uuidof(MMDeviceEnumerator), nullptr, CLSCTX_ALL,
                                IID_PPV_ARGS(&enumerator)))) {
        if (SUCCEEDED(coHr)) CoUninitialize();
        return;
    }

    ComPtr<IMMDevice> device;
    const EDataFlow flow = loopback ? eRender : eCapture;
    if (FAILED(enumerator->GetDefaultAudioEndpoint(flow, eConsole, &device))) {
        if (SUCCEEDED(coHr)) CoUninitialize();
        return;
    }

    ComPtr<IAudioClient> audioClient;
    if (FAILED(device->Activate(__uuidof(IAudioClient), CLSCTX_ALL, nullptr, &audioClient))) {
        if (SUCCEEDED(coHr)) CoUninitialize();
        return;
    }

    WAVEFORMATEX* mixFmt = nullptr;
    if (FAILED(audioClient->GetMixFormat(&mixFmt)) || !mixFmt) {
        if (SUCCEEDED(coHr)) CoUninitialize();
        return;
    }

    DWORD streamFlags = loopback ? AUDCLNT_STREAMFLAGS_LOOPBACK : 0;
    const REFERENCE_TIME bufferDuration = 1000000; // 100 ms
    if (FAILED(audioClient->Initialize(AUDCLNT_SHAREMODE_SHARED, streamFlags,
                                       bufferDuration, 0, mixFmt, nullptr))) {
        CoTaskMemFree(mixFmt);
        if (SUCCEEDED(coHr)) CoUninitialize();
        return;
    }

    ComPtr<IAudioCaptureClient> captureClient;
    if (FAILED(audioClient->GetService(IID_PPV_ARGS(&captureClient)))) {
        CoTaskMemFree(mixFmt);
        if (SUCCEEDED(coHr)) CoUninitialize();
        return;
    }

    if (FAILED(audioClient->Start())) {
        CoTaskMemFree(mixFmt);
        if (SUCCEEDED(coHr)) CoUninitialize();
        return;
    }

    while (running_) {
        Sleep(10);
        UINT32 packetLength = 0;
        while (SUCCEEDED(captureClient->GetNextPacketSize(&packetLength)) && packetLength > 0) {
            BYTE* data = nullptr;
            UINT32 numFrames = 0;
            DWORD flags = 0;
            if (FAILED(captureClient->GetBuffer(&data, &numFrames, &flags, nullptr, nullptr))) {
                break;
            }
            if (flags & AUDCLNT_BUFFERFLAGS_SILENT) {
                ConvertAndPush(nullptr, numFrames, mixFmt);
            } else {
                ConvertAndPush(data, numFrames, mixFmt);
            }
            captureClient->ReleaseBuffer(numFrames);
        }
    }

    audioClient->Stop();
    CoTaskMemFree(mixFmt);
    if (SUCCEEDED(coHr)) CoUninitialize();
}

} // namespace lr
