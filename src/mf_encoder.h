#pragma once

#include "common.h"

#include <mfapi.h>
#include <mfidl.h>
#include <mfreadwrite.h>
#include <mutex>
#include <string>
#include <vector>

namespace lr {

class MfEncoder {
public:
    MfEncoder() = default;
    ~MfEncoder();

    bool Start(const std::wstring& outputPath,
               int width,
               int height,
               int fps,
               bool enableAudio,
               uint32_t sampleRate = 48000,
               uint32_t channels = 2);

    bool WriteVideoFrame(const uint8_t* bgraData, size_t sizeBytes, int64_t timestampHns, int64_t durationHns);
    bool WriteAudioSamples(const int16_t* pcmData, size_t frameCount, int64_t timestampHns);
    bool Finalize();

    const std::wstring& LastError() const { return lastError_; }
    bool IsUsingNv12() const { return useNv12_; }
    bool HasAudio() const { return hasAudio_; }

private:
    bool TryStartAttempt(const std::wstring& outputPath, int fps, bool enableHw, bool useNv12, bool withAudio, bool useMediaSink);
    void ConvertBgraToNv12(const uint8_t* bgra, uint8_t* nv12) const;
    uint32_t ComputeTargetBitrate(int width, int height, int fps) const;
    void SetError(const wchar_t* step, HRESULT hr);

    ComPtr<IMFSinkWriter> sinkWriter_;
    ComPtr<IMFMediaSink> mediaSink_;
    ComPtr<IMFByteStream> byteStream_;
    DWORD videoStreamIndex_ = 0;
    DWORD audioStreamIndex_ = 0;
    bool hasAudio_ = false;
    bool useNv12_ = false;
    int width_ = 0;
    int height_ = 0;
    uint32_t sampleRate_ = 48000;
    uint32_t channels_ = 2;
    std::vector<uint8_t> nv12Buffer_;
    std::wstring lastError_;
    std::mutex writeMutex_;
};

} // namespace lr
