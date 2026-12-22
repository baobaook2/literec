#include "mf_encoder.h"

#include <algorithm>
#include <cstring>
#include <codecapi.h>

namespace lr {

MfEncoder::~MfEncoder() {
    Finalize();
}

uint32_t MfEncoder::ComputeTargetBitrate(int width, int height, int fps) const {
    const double pixels = static_cast<double>(width) * static_cast<double>(height);
    const double fpsFactor = static_cast<double>(fps) / 30.0;
    // Balanced crisp bitrate (e.g., ~6 Mbps for 1080p30, ~3 Mbps for 720p30)
    double bps = pixels * 2.9 * fpsFactor;
    bps = std::max(800000.0, std::min(bps, 25000000.0));
    return static_cast<uint32_t>(bps);
}

bool MfEncoder::Start(const std::wstring& outputPath,
                      int width,
                      int height,
                      int fps,
                      bool enableAudio,
                      uint32_t sampleRate,
                      uint32_t channels) {
    Finalize();

    width_ = MakeEven(width);
    height_ = MakeEven(height);
    hasAudio_ = enableAudio;
    sampleRate_ = sampleRate;
    channels_ = channels;

    ComPtr<IMFAttributes> attrs;
    if (FAILED(MFCreateAttributes(&attrs, 4))) return false;
    // Automatically picks NVENC / Intel QSV / AMD AMF MFTs when available; falls back to SW H.264 MFT.
    attrs->SetUINT32(MF_READWRITE_ENABLE_HARDWARE_TRANSFORMS, TRUE);
    attrs->SetUINT32(MF_LOW_LATENCY, TRUE);
    attrs->SetUINT32(MF_SINK_WRITER_DISABLE_THROTTLING, TRUE);

    HRESULT hr = MFCreateSinkWriterFromURL(outputPath.c_str(), nullptr, attrs.Get(), &sinkWriter_);
    if (FAILED(hr)) return false;

    // 1. Video output stream (H.264 MP4)
    ComPtr<IMFMediaType> videoOutType;
    if (FAILED(MFCreateMediaType(&videoOutType))) return false;
    videoOutType->SetGUID(MF_MT_MAJOR_TYPE, MFMediaType_Video);
    videoOutType->SetGUID(MF_MT_SUBTYPE, MFVideoFormat_H264);
    videoOutType->SetUINT32(MF_MT_AVG_BITRATE, ComputeTargetBitrate(width_, height_, fps));
    videoOutType->SetUINT32(MF_MT_INTERLACE_MODE, MFVideoInterlace_Progressive);
    MFSetAttributeSize(videoOutType.Get(), MF_MT_FRAME_SIZE, static_cast<UINT32>(width_), static_cast<UINT32>(height_));
    MFSetAttributeRatio(videoOutType.Get(), MF_MT_FRAME_RATE, static_cast<UINT32>(fps), 1);
    MFSetAttributeRatio(videoOutType.Get(), MF_MT_PIXEL_ASPECT_RATIO, 1, 1);

    if (FAILED(sinkWriter_->AddStream(videoOutType.Get(), &videoStreamIndex_))) return false;

    // 2. Video input stream (Top-down BGRA / RGB32)
    ComPtr<IMFMediaType> videoInType;
    if (FAILED(MFCreateMediaType(&videoInType))) return false;
    videoInType->SetGUID(MF_MT_MAJOR_TYPE, MFMediaType_Video);
    videoInType->SetGUID(MF_MT_SUBTYPE, MFVideoFormat_RGB32);
    videoInType->SetUINT32(MF_MT_INTERLACE_MODE, MFVideoInterlace_Progressive);
    videoInType->SetUINT32(MF_MT_DEFAULT_STRIDE, static_cast<UINT32>(width_ * 4));
    MFSetAttributeSize(videoInType.Get(), MF_MT_FRAME_SIZE, static_cast<UINT32>(width_), static_cast<UINT32>(height_));
    MFSetAttributeRatio(videoInType.Get(), MF_MT_FRAME_RATE, static_cast<UINT32>(fps), 1);
    MFSetAttributeRatio(videoInType.Get(), MF_MT_PIXEL_ASPECT_RATIO, 1, 1);

    if (FAILED(sinkWriter_->SetInputMediaType(videoStreamIndex_, videoInType.Get(), nullptr))) {
        return false;
    }

    // 3. Optional Audio stream (AAC 128 kbps)
    if (hasAudio_) {
        ComPtr<IMFMediaType> audioOutType;
        if (FAILED(MFCreateMediaType(&audioOutType))) return false;
        audioOutType->SetGUID(MF_MT_MAJOR_TYPE, MFMediaType_Audio);
        audioOutType->SetGUID(MF_MT_SUBTYPE, MFAudioFormat_AAC);
        audioOutType->SetUINT32(MF_MT_AUDIO_BITS_PER_SAMPLE, 16);
        audioOutType->SetUINT32(MF_MT_AUDIO_SAMPLES_PER_SECOND, sampleRate_);
        audioOutType->SetUINT32(MF_MT_AUDIO_NUM_CHANNELS, channels_);
        audioOutType->SetUINT32(MF_MT_AUDIO_AVG_BYTES_PER_SECOND, 16000); // 128 kbps

        if (FAILED(sinkWriter_->AddStream(audioOutType.Get(), &audioStreamIndex_))) return false;

        ComPtr<IMFMediaType> audioInType;
        if (FAILED(MFCreateMediaType(&audioInType))) return false;
        audioInType->SetGUID(MF_MT_MAJOR_TYPE, MFMediaType_Audio);
        audioInType->SetGUID(MF_MT_SUBTYPE, MFAudioFormat_PCM);
        audioInType->SetUINT32(MF_MT_AUDIO_BITS_PER_SAMPLE, 16);
        audioInType->SetUINT32(MF_MT_AUDIO_SAMPLES_PER_SECOND, sampleRate_);
        audioInType->SetUINT32(MF_MT_AUDIO_NUM_CHANNELS, channels_);
        audioInType->SetUINT32(MF_MT_AUDIO_BLOCK_ALIGNMENT, channels_ * 2);
        audioInType->SetUINT32(MF_MT_AUDIO_AVG_BYTES_PER_SECOND, sampleRate_ * channels_ * 2);

        if (FAILED(sinkWriter_->SetInputMediaType(audioStreamIndex_, audioInType.Get(), nullptr))) {
            return false;
        }
    }

    return SUCCEEDED(sinkWriter_->BeginWriting());
}

bool MfEncoder::WriteVideoFrame(const uint8_t* bgraData, size_t sizeBytes, int64_t timestampHns, int64_t durationHns) {
    if (!sinkWriter_ || !bgraData) return false;

    ComPtr<IMFMediaBuffer> buffer;
    if (FAILED(MFCreateMemoryBuffer(static_cast<DWORD>(sizeBytes), &buffer))) return false;

    BYTE* dst = nullptr;
    if (FAILED(buffer->Lock(&dst, nullptr, nullptr))) return false;
    std::memcpy(dst, bgraData, sizeBytes);
    buffer->Unlock();
    buffer->SetCurrentLength(static_cast<DWORD>(sizeBytes));

    ComPtr<IMFSample> sample;
    if (FAILED(MFCreateSample(&sample))) return false;
    sample->AddBuffer(buffer.Get());
    sample->SetSampleTime(timestampHns);
    sample->SetSampleDuration(durationHns);

    std::lock_guard<std::mutex> lock(writeMutex_);
    return SUCCEEDED(sinkWriter_->WriteSample(videoStreamIndex_, sample.Get()));
}

bool MfEncoder::WriteAudioSamples(const int16_t* pcmData, size_t frameCount, int64_t timestampHns) {
    if (!sinkWriter_ || !hasAudio_ || !pcmData || frameCount == 0) return false;

    const size_t sizeBytes = frameCount * channels_ * sizeof(int16_t);
    ComPtr<IMFMediaBuffer> buffer;
    if (FAILED(MFCreateMemoryBuffer(static_cast<DWORD>(sizeBytes), &buffer))) return false;

    BYTE* dst = nullptr;
    if (FAILED(buffer->Lock(&dst, nullptr, nullptr))) return false;
    std::memcpy(dst, pcmData, sizeBytes);
    buffer->Unlock();
    buffer->SetCurrentLength(static_cast<DWORD>(sizeBytes));

    const int64_t durationHns = (static_cast<int64_t>(frameCount) * 10000000LL) / sampleRate_;
    ComPtr<IMFSample> sample;
    if (FAILED(MFCreateSample(&sample))) return false;
    sample->AddBuffer(buffer.Get());
    sample->SetSampleTime(timestampHns);
    sample->SetSampleDuration(durationHns);

    std::lock_guard<std::mutex> lock(writeMutex_);
    return SUCCEEDED(sinkWriter_->WriteSample(audioStreamIndex_, sample.Get()));
}

bool MfEncoder::Finalize() {
    std::lock_guard<std::mutex> lock(writeMutex_);
    if (!sinkWriter_) return true;
    HRESULT hr = sinkWriter_->Finalize();
    sinkWriter_.Reset();
    return SUCCEEDED(hr);
}

} // namespace lr
