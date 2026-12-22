#pragma once

#include "common.h"

#include <mfapi.h>
#include <mfidl.h>
#include <mfreadwrite.h>
#include <mutex>
#include <string>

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

private:
    uint32_t ComputeTargetBitrate(int width, int height, int fps) const;

    ComPtr<IMFSinkWriter> sinkWriter_;
    DWORD videoStreamIndex_ = 0;
    DWORD audioStreamIndex_ = 0;
    bool hasAudio_ = false;
    int width_ = 0;
    int height_ = 0;
    uint32_t sampleRate_ = 48000;
    uint32_t channels_ = 2;
    std::mutex writeMutex_;
};

} // namespace lr
