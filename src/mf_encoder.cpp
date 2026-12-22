#include "mf_encoder.h"

#include <algorithm>
#include <cstring>

namespace lr {

MfEncoder::~MfEncoder() {
    Finalize();
}

void MfEncoder::SetError(const wchar_t* step, HRESULT hr) {
    wchar_t buf[256]{};
    swprintf_s(buf, L"%s (HRESULT=0x%08X)", step, static_cast<unsigned>(hr));
    lastError_ = buf;
}

uint32_t MfEncoder::ComputeTargetBitrate(int width, int height, int fps) const {
    const double pixels = static_cast<double>(width) * static_cast<double>(height);
    const double fpsFactor = static_cast<double>(fps) / 30.0;
    double bps = pixels * 2.9 * fpsFactor;
    bps = std::max(800000.0, std::min(bps, 25000000.0));
    return static_cast<uint32_t>(bps);
}

bool MfEncoder::TryStartAttempt(const std::wstring& outputPath, int fps, bool enableHw, bool useNv12) {
    sinkWriter_.Reset();
    videoStreamIndex_ = 0;
    audioStreamIndex_ = 0;

    ComPtr<IMFAttributes> attrs;
    HRESULT hr = MFCreateAttributes(&attrs, 3);
    if (FAILED(hr)) { SetError(L"MFCreateAttributes", hr); return false; }

    attrs->SetUINT32(MF_READWRITE_ENABLE_HARDWARE_TRANSFORMS, enableHw ? TRUE : FALSE);
    attrs->SetUINT32(MF_SINK_WRITER_DISABLE_THROTTLING, TRUE);

    hr = MFCreateSinkWriterFromURL(outputPath.c_str(), nullptr, attrs.Get(), &sinkWriter_);
    if (FAILED(hr)) { SetError(L"MFCreateSinkWriterFromURL", hr); return false; }

    // 1. Video output stream (H.264 MP4)
    ComPtr<IMFMediaType> videoOutType;
    hr = MFCreateMediaType(&videoOutType);
    if (FAILED(hr)) { SetError(L"MFCreateMediaType(videoOut)", hr); return false; }
    videoOutType->SetGUID(MF_MT_MAJOR_TYPE, MFMediaType_Video);
    videoOutType->SetGUID(MF_MT_SUBTYPE, MFVideoFormat_H264);
    videoOutType->SetUINT32(MF_MT_AVG_BITRATE, ComputeTargetBitrate(width_, height_, fps));
    videoOutType->SetUINT32(MF_MT_INTERLACE_MODE, MFVideoInterlace_Progressive);
    MFSetAttributeSize(videoOutType.Get(), MF_MT_FRAME_SIZE, static_cast<UINT32>(width_), static_cast<UINT32>(height_));
    MFSetAttributeRatio(videoOutType.Get(), MF_MT_FRAME_RATE, static_cast<UINT32>(fps), 1);
    MFSetAttributeRatio(videoOutType.Get(), MF_MT_PIXEL_ASPECT_RATIO, 1, 1);

    hr = sinkWriter_->AddStream(videoOutType.Get(), &videoStreamIndex_);
    if (FAILED(hr)) { SetError(L"AddStream(H264)", hr); return false; }

    // 2. Video input stream (NV12 or RGB32)
    ComPtr<IMFMediaType> videoInType;
    hr = MFCreateMediaType(&videoInType);
    if (FAILED(hr)) { SetError(L"MFCreateMediaType(videoIn)", hr); return false; }
    videoInType->SetGUID(MF_MT_MAJOR_TYPE, MFMediaType_Video);
    videoInType->SetGUID(MF_MT_SUBTYPE, useNv12 ? MFVideoFormat_NV12 : MFVideoFormat_RGB32);
    videoInType->SetUINT32(MF_MT_INTERLACE_MODE, MFVideoInterlace_Progressive);
    MFSetAttributeSize(videoInType.Get(), MF_MT_FRAME_SIZE, static_cast<UINT32>(width_), static_cast<UINT32>(height_));
    MFSetAttributeRatio(videoInType.Get(), MF_MT_FRAME_RATE, static_cast<UINT32>(fps), 1);
    MFSetAttributeRatio(videoInType.Get(), MF_MT_PIXEL_ASPECT_RATIO, 1, 1);

    hr = sinkWriter_->SetInputMediaType(videoStreamIndex_, videoInType.Get(), nullptr);
    if (FAILED(hr)) { SetError(useNv12 ? L"SetInputMediaType(NV12)" : L"SetInputMediaType(RGB32)", hr); return false; }

    // 3. Optional Audio stream (AAC 128 kbps)
    if (hasAudio_) {
        ComPtr<IMFMediaType> audioOutType;
        hr = MFCreateMediaType(&audioOutType);
        if (FAILED(hr)) { SetError(L"MFCreateMediaType(audioOut)", hr); return false; }
        audioOutType->SetGUID(MF_MT_MAJOR_TYPE, MFMediaType_Audio);
        audioOutType->SetGUID(MF_MT_SUBTYPE, MFAudioFormat_AAC);
        audioOutType->SetUINT32(MF_MT_AUDIO_BITS_PER_SAMPLE, 16);
        audioOutType->SetUINT32(MF_MT_AUDIO_SAMPLES_PER_SECOND, sampleRate_);
        audioOutType->SetUINT32(MF_MT_AUDIO_NUM_CHANNELS, channels_);
        audioOutType->SetUINT32(MF_MT_AUDIO_AVG_BYTES_PER_SECOND, 16000);

        hr = sinkWriter_->AddStream(audioOutType.Get(), &audioStreamIndex_);
        if (FAILED(hr)) { SetError(L"AddStream(AAC)", hr); return false; }

        ComPtr<IMFMediaType> audioInType;
        hr = MFCreateMediaType(&audioInType);
        if (FAILED(hr)) { SetError(L"MFCreateMediaType(audioIn)", hr); return false; }
        audioInType->SetGUID(MF_MT_MAJOR_TYPE, MFMediaType_Audio);
        audioInType->SetGUID(MF_MT_SUBTYPE, MFAudioFormat_PCM);
        audioInType->SetUINT32(MF_MT_AUDIO_BITS_PER_SAMPLE, 16);
        audioInType->SetUINT32(MF_MT_AUDIO_SAMPLES_PER_SECOND, sampleRate_);
        audioInType->SetUINT32(MF_MT_AUDIO_NUM_CHANNELS, channels_);
        audioInType->SetUINT32(MF_MT_AUDIO_BLOCK_ALIGNMENT, channels_ * 2);
        audioInType->SetUINT32(MF_MT_AUDIO_AVG_BYTES_PER_SECOND, sampleRate_ * channels_ * 2);

        hr = sinkWriter_->SetInputMediaType(audioStreamIndex_, audioInType.Get(), nullptr);
        if (FAILED(hr)) { SetError(L"SetInputMediaType(PCM)", hr); return false; }
    }

    hr = sinkWriter_->BeginWriting();
    if (FAILED(hr)) {
        SetError(L"BeginWriting", hr);
        sinkWriter_.Reset();
        return false;
    }

    useNv12_ = useNv12;
    if (useNv12_) {
        nv12Buffer_.resize(static_cast<size_t>(width_) * static_cast<size_t>(height_) * 3 / 2);
    } else {
        nv12Buffer_.clear();
    }
    return true;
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
    lastError_.clear();

    // 4-tier fallback to guarantee compatibility across all Windows 10/11 GPUs & drivers:
    // 1. Hardware encoder + NV12 (most compatible GPU fast-path)
    // 2. Hardware encoder + RGB32
    // 3. Software H.264 encoder + NV12 (guaranteed fallback on Windows 10/11)
    // 4. Software H.264 encoder + RGB32
    if (TryStartAttempt(outputPath, fps, true, true)) return true;
    if (TryStartAttempt(outputPath, fps, true, false)) return true;
    if (TryStartAttempt(outputPath, fps, false, true)) return true;
    if (TryStartAttempt(outputPath, fps, false, false)) return true;

    sinkWriter_.Reset();
    return false;
}

static inline uint8_t ClampByte(int v) {
    if (v < 0) return 0;
    if (v > 255) return 255;
    return static_cast<uint8_t>(v);
}

// Fast integer BT.601 BGRA -> NV12 conversion (used only if NV12 path is active)
void MfEncoder::ConvertBgraToNv12(const uint8_t* bgra, uint8_t* nv12) const {
    uint8_t* yPlane = nv12;
    uint8_t* uvPlane = nv12 + static_cast<size_t>(width_) * static_cast<size_t>(height_);

    for (int y = 0; y < height_; ++y) {
        const uint8_t* row = bgra + static_cast<size_t>(y) * static_cast<size_t>(width_) * 4;
        uint8_t* yRow = yPlane + static_cast<size_t>(y) * static_cast<size_t>(width_);
        uint8_t* uvRow = uvPlane + static_cast<size_t>(y / 2) * static_cast<size_t>(width_);

        for (int x = 0; x < width_; ++x) {
            int b = row[x * 4 + 0];
            int g = row[x * 4 + 1];
            int r = row[x * 4 + 2];

            int Y = ((66 * r + 129 * g + 25 * b + 128) >> 8) + 16;
            yRow[x] = ClampByte(Y);

            if ((y & 1) == 0 && (x & 1) == 0) {
                int U = ((-38 * r - 74 * g + 112 * b + 128) >> 8) + 128;
                int V = ((112 * r - 94 * g - 18 * b + 128) >> 8) + 128;
                uvRow[x + 0] = ClampByte(U);
                uvRow[x + 1] = ClampByte(V);
            }
        }
    }
}

bool MfEncoder::WriteVideoFrame(const uint8_t* bgraData, size_t sizeBytes, int64_t timestampHns, int64_t durationHns) {
    if (!sinkWriter_ || !bgraData) return false;

    const uint8_t* srcPtr = bgraData;
    size_t writeBytes = sizeBytes;
    if (useNv12_) {
        ConvertBgraToNv12(bgraData, nv12Buffer_.data());
        srcPtr = nv12Buffer_.data();
        writeBytes = nv12Buffer_.size();
    }

    ComPtr<IMFMediaBuffer> buffer;
    if (FAILED(MFCreateMemoryBuffer(static_cast<DWORD>(writeBytes), &buffer))) return false;

    BYTE* dst = nullptr;
    if (FAILED(buffer->Lock(&dst, nullptr, nullptr))) return false;
    std::memcpy(dst, srcPtr, writeBytes);
    buffer->Unlock();
    buffer->SetCurrentLength(static_cast<DWORD>(writeBytes));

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
    nv12Buffer_.clear();
    nv12Buffer_.shrink_to_fit();
    return SUCCEEDED(hr);
}

} // namespace lr
