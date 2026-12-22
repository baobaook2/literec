#pragma once

#include "common.h"
#include "config.h"
#include "dxgi_capture.h"
#include "mf_encoder.h"
#include "wasapi_audio.h"
#include "window_capture.h"

#include <atomic>
#include <chrono>
#include <string>
#include <thread>
#include <vector>

namespace lr {

class Recorder {
public:
    Recorder() = default;
    ~Recorder();

    bool Start(const AppConfig& config,
               const MonitorInfo& monitor,
               const std::vector<HWND>& targetWindows,
               std::wstring& outError);
    void Stop();
    void TogglePause();

    bool IsRecording() const { return recording_.load(); }
    bool IsPaused() const { return paused_.load(); }
    int64_t GetElapsedSeconds() const;
    uint64_t GetCurrentFileSize() const;
    const std::wstring& GetCurrentFilePath() const { return outputPath_; }

    static void ResolveOutputSize(const AppConfig& cfg, int srcW, int srcH, int& outW, int& outH);

private:
    void CaptureThreadFunc(int fps, int64_t frameIntervalUs);
    void EncodeThreadFunc(int64_t frameDurationHns);
    void AudioThreadFunc(bool useSys, bool useMic);
    int64_t NowAdjustedHns() const;
    std::wstring BuildOutputFilePath(const std::wstring& dir) const;

    DxgiCapture capture_;
    WindowCapture windowCapture_;
    bool usingWindowCapture_ = false;

    MfEncoder encoder_;
    WasapiAudio sysAudio_;
    WasapiAudio micAudio_;
    FrameRingBuffer ringBuffer_;

    std::atomic<bool> recording_{false};
    std::atomic<bool> paused_{false};
    std::atomic<int64_t> pausedAccumUs_{0};
    int64_t pauseStartUs_ = 0;
    std::chrono::steady_clock::time_point startTime_;

    std::thread captureThread_;
    std::thread encodeThread_;
    std::thread audioThread_;

    std::wstring outputPath_;
    int outWidth_ = 0;
    int outHeight_ = 0;
};

} // namespace lr
