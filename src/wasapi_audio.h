#pragma once

#include "common.h"

#include <audioclient.h>
#include <mmdeviceapi.h>
#include <thread>
#include <vector>

namespace lr {

// Captures WASAPI audio (system loopback or microphone) and outputs 48kHz stereo 16-bit PCM.
class WasapiAudio {
public:
    static constexpr uint32_t kSampleRate = 48000;
    static constexpr uint32_t kChannels = 2;

    WasapiAudio() = default;
    ~WasapiAudio();

    bool Start(bool loopback);
    void Stop();

    // Drains available interleaved 16-bit stereo samples into dst (returns sample frame count).
    size_t PopSamples(std::vector<int16_t>& dst, size_t maxFrames);

private:
    void CaptureLoop(bool loopback);
    void ConvertAndPush(const BYTE* data, UINT32 frames, const WAVEFORMATEX* fmt);

    std::atomic<bool> running_{false};
    std::thread thread_;
    std::mutex mutex_;
    std::vector<int16_t> pcmQueue_; // Interleaved stereo 16-bit @ 48kHz
    double resamplePos_ = 0.0;
};

} // namespace lr
