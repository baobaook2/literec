#include "recorder.h"

#include <mmsystem.h>
#include <shlobj.h>
#include <algorithm>
#include <cmath>
#include <ctime>
#include <vector>

namespace lr {

Recorder::~Recorder() {
    Stop();
}

void Recorder::ResolveOutputSize(const AppConfig& cfg, int srcW, int srcH, int& outW, int& outH) {
    if (srcW < 2) srcW = 1920;
    if (srcH < 2) srcH = 1080;
    const double aspect = static_cast<double>(srcW) / static_cast<double>(srcH);

    auto fitByHeight = [&](int targetH) {
        if (srcH <= targetH) {
            outW = MakeEven(srcW);
            outH = MakeEven(srcH);
        } else {
            outH = MakeEven(targetH);
            outW = MakeEven(static_cast<int>(std::lround(outH * aspect)));
        }
    };

    switch (cfg.resolutionPreset) {
        case ResolutionPreset::Native:
            outW = MakeEven(srcW);
            outH = MakeEven(srcH);
            break;
        case ResolutionPreset::P1080:
            fitByHeight(1080);
            break;
        case ResolutionPreset::P720:
            fitByHeight(720);
            break;
        case ResolutionPreset::P480:
            fitByHeight(480);
            break;
        case ResolutionPreset::Custom:
            outW = MakeEven(std::max(160, cfg.customWidth));
            outH = MakeEven(std::max(120, cfg.customHeight));
            break;
    }
}

std::wstring Recorder::BuildOutputFilePath(const std::wstring& dir) const {
    SYSTEMTIME st{};
    GetLocalTime(&st);
    wchar_t name[96]{};
    swprintf_s(name, L"LiteRec_%04d-%02d-%02d_%02d-%02d-%02d.mp4",
               st.wYear, st.wMonth, st.wDay, st.wHour, st.wMinute, st.wSecond);
    std::wstring base = dir;
    if (!base.empty() && base.back() != L'\\' && base.back() != L'/') {
        base += L'\\';
    }
    return base + name;
}

int64_t Recorder::NowAdjustedHns() const {
    auto now = std::chrono::steady_clock::now();
    int64_t elapsedUs = std::chrono::duration_cast<std::chrono::microseconds>(now - startTime_).count();
    elapsedUs -= pausedAccumUs_.load();
    if (elapsedUs < 0) elapsedUs = 0;
    return elapsedUs * 10; // microseconds -> 100-ns units
}

int64_t Recorder::GetElapsedSeconds() const {
    if (!recording_) return 0;
    return NowAdjustedHns() / 10000000LL;
}

uint64_t Recorder::GetCurrentFileSize() const {
    if (outputPath_.empty()) return 0;
    WIN32_FILE_ATTRIBUTE_DATA fad{};
    if (GetFileAttributesExW(outputPath_.c_str(), GetFileExInfoStandard, &fad)) {
        ULARGE_INTEGER sz{};
        sz.LowPart = fad.nFileSizeLow;
        sz.HighPart = fad.nFileSizeHigh;
        return sz.QuadPart;
    }
    return 0;
}

bool Recorder::Start(const AppConfig& config,
                     const MonitorInfo& monitor,
                     const std::vector<HWND>& targetWindows,
                     std::wstring& outError) {
    Stop();

    usingWindowCapture_ = (config.captureMode == CaptureMode::Windows);

    outputPath_ = BuildOutputFilePath(config.outputDir);
    int dirErr = SHCreateDirectoryExW(nullptr, config.outputDir.c_str(), nullptr);
    if (dirErr != ERROR_SUCCESS && dirErr != ERROR_ALREADY_EXISTS && dirErr != ERROR_FILE_EXISTS) {
        outError = L"Không thể tạo thư mục lưu file: " + config.outputDir;
        return false;
    }

    if (usingWindowCapture_) {
        if (targetWindows.empty()) {
            outError = L"Bạn chưa chọn cửa sổ nào để quay. Hãy bấm 'Chọn cửa sổ...'.";
            return false;
        }
        ResolveOutputSize(config, monitor.width, monitor.height, outWidth_, outHeight_);
        if (!windowCapture_.Initialize(targetWindows, outWidth_, outHeight_)) {
            outError = L"Không thể khởi tạo bộ quay cửa sổ (cửa sổ đã đóng hoặc không hợp lệ).";
            return false;
        }
    } else {
        RECT cropLocal{0, 0, monitor.width, monitor.height};
        if (config.captureMode == CaptureMode::Region &&
            config.useRegion &&
            config.regionRect.right > config.regionRect.left &&
            config.regionRect.bottom > config.regionRect.top) {
            cropLocal.left = config.regionRect.left - monitor.rect.left;
            cropLocal.top = config.regionRect.top - monitor.rect.top;
            cropLocal.right = config.regionRect.right - monitor.rect.left;
            cropLocal.bottom = config.regionRect.bottom - monitor.rect.top;
        }

        int cropW = std::max<LONG>(16, cropLocal.right - cropLocal.left);
        int cropH = std::max<LONG>(16, cropLocal.bottom - cropLocal.top);
        ResolveOutputSize(config, cropW, cropH, outWidth_, outHeight_);

        if (!capture_.Initialize(monitor.adapterIndex, monitor.outputIndex, cropLocal, outWidth_, outHeight_)) {
            outError = L"Không thể khởi tạo bộ quay màn hình: " + capture_.LastError();
            return false;
        }
    }

    const bool enableAudio = config.recordSystemAudio || config.recordMic;
    if (!encoder_.Start(outputPath_, outWidth_, outHeight_, config.fps, enableAudio,
                        WasapiAudio::kSampleRate, WasapiAudio::kChannels)) {
        capture_.Shutdown();
        windowCapture_.Shutdown();
        outError = L"Không thể khởi tạo H.264/MP4 Encoder: " + encoder_.LastError();
        return false;
    }

    // Strictly cap video ring buffer to 3 frames (~24 MB max @ 1080p, ~11 MB @ 720p)
    const size_t frameBytes = static_cast<size_t>(outWidth_) * static_cast<size_t>(outHeight_) * 4;
    ringBuffer_.Configure(3, frameBytes);

    paused_ = false;
    pausedAccumUs_ = 0;
    pauseStartUs_ = 0;
    startTime_ = std::chrono::steady_clock::now();
    recording_ = true;

    timeBeginPeriod(1); // High precision frame pacing only while recording

    const int64_t frameIntervalUs = 1000000LL / std::max(1, config.fps);
    const int64_t frameDurationHns = 10000000LL / std::max(1, config.fps);

    encodeThread_ = std::thread(&Recorder::EncodeThreadFunc, this, frameDurationHns);
    captureThread_ = std::thread(&Recorder::CaptureThreadFunc, this, config.fps, frameIntervalUs);

    if (enableAudio && encoder_.HasAudio()) {
        if (config.recordSystemAudio) sysAudio_.Start(true);
        if (config.recordMic) micAudio_.Start(false);
        audioThread_ = std::thread(&Recorder::AudioThreadFunc, this,
                                   config.recordSystemAudio, config.recordMic);
    }

    return true;
}

void Recorder::TogglePause() {
    if (!recording_) return;
    auto nowUs = std::chrono::duration_cast<std::chrono::microseconds>(
        std::chrono::steady_clock::now() - startTime_).count();

    if (!paused_) {
        pauseStartUs_ = nowUs;
        paused_ = true;
    } else {
        pausedAccumUs_ += (nowUs - pauseStartUs_);
        paused_ = false;
    }
}

void Recorder::Stop() {
    if (!recording_.exchange(false)) return;

    ringBuffer_.Close();
    if (captureThread_.joinable()) captureThread_.join();
    if (encodeThread_.joinable()) encodeThread_.join();

    if (audioThread_.joinable()) audioThread_.join();
    sysAudio_.Stop();
    micAudio_.Stop();

    encoder_.Finalize();
    capture_.Shutdown();
    windowCapture_.Shutdown();
    ringBuffer_.ReleaseMemory();

    timeEndPeriod(1);
    paused_ = false;
}

void Recorder::CaptureThreadFunc(int /*fps*/, int64_t frameIntervalUs) {
    HRESULT coHr = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    const size_t stride = static_cast<size_t>(outWidth_) * 4;
    auto nextTick = std::chrono::steady_clock::now();

    while (recording_) {
        if (paused_) {
            Sleep(25);
            nextTick = std::chrono::steady_clock::now() + std::chrono::microseconds(frameIntervalUs);
            continue;
        }

        int64_t tsHns = NowAdjustedHns();
        FramePacket* slot = ringBuffer_.BeginWrite(outWidth_, outHeight_, tsHns, true);
        if (slot) {
            bool ok = usingWindowCapture_
                ? windowCapture_.CaptureFrame(slot->data.data(), stride)
                : capture_.CaptureFrame(slot->data.data(), stride);
            if (ok) {
                ringBuffer_.CommitWrite();
            }
        }

        nextTick += std::chrono::microseconds(frameIntervalUs);
        auto now = std::chrono::steady_clock::now();
        if (nextTick > now) {
            std::this_thread::sleep_until(nextTick);
        } else {
            nextTick = now;
        }
    }

    if (SUCCEEDED(coHr)) CoUninitialize();
}

void Recorder::EncodeThreadFunc(int64_t frameDurationHns) {
    HRESULT coHr = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    FramePacket pkt;
    pkt.data.reserve(static_cast<size_t>(outWidth_) * static_cast<size_t>(outHeight_) * 4);

    while (ringBuffer_.Pop(pkt)) {
        if (!pkt.data.empty()) {
            encoder_.WriteVideoFrame(pkt.data.data(),
                                     static_cast<size_t>(pkt.width) * static_cast<size_t>(pkt.height) * 4,
                                     pkt.timestampHns,
                                     frameDurationHns);
            ringBuffer_.ReturnBuffer(pkt);
        }
    }

    if (SUCCEEDED(coHr)) CoUninitialize();
}

void Recorder::AudioThreadFunc(bool useSys, bool useMic) {
    HRESULT coHr = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    constexpr size_t kChunkFrames = 960; // 20 ms @ 48kHz
    std::vector<int16_t> sysBuf, micBuf, mixBuf;

    while (recording_) {
        if (paused_) {
            sysAudio_.PopSamples(sysBuf, kChunkFrames * 4);
            micAudio_.PopSamples(micBuf, kChunkFrames * 4);
            Sleep(20);
            continue;
        }

        size_t nSys = useSys ? sysAudio_.PopSamples(sysBuf, kChunkFrames) : 0;
        size_t nMic = useMic ? micAudio_.PopSamples(micBuf, kChunkFrames) : 0;
        size_t nFrames = std::max(nSys, nMic);

        if (nFrames == 0) {
            Sleep(10);
            continue;
        }

        mixBuf.resize(nFrames * WasapiAudio::kChannels);
        for (size_t i = 0; i < mixBuf.size(); ++i) {
            int32_t s = 0;
            if (i < sysBuf.size()) s += sysBuf[i];
            if (i < micBuf.size()) s += micBuf[i];
            mixBuf[i] = static_cast<int16_t>(std::max(-32768, std::min(32767, s)));
        }

        encoder_.WriteAudioSamples(mixBuf.data(), nFrames, NowAdjustedHns());
    }

    if (SUCCEEDED(coHr)) CoUninitialize();
}

} // namespace lr
