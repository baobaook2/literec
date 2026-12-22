#include "mf_encoder.h"

#include <shlwapi.h>
#include <algorithm>
#include <cstring>

namespace lr {

MfEncoder::~MfEncoder() {
    Finalize();
}

void MfEncoder::SetError(const wchar_t* step, HRESULT hr) {
    wchar_t buf[320]{};
    swprintf_s(buf, L"%s (0x%08X)", step, static_cast<unsigned>(hr));
    if (lastError_.empty()) {
        lastError_ = buf;
    } else {
        // Keep the first error plus any distinct subsequent summary
        if (lastError_.find(buf) == std::wstring::npos && lastError_.size() < 400) {
            lastError_ += L"\n" + std::wstring(buf);
        }
    }
}

uint32_t MfEncoder::ComputeTargetBitrate(int width, int height, int fps) const {
    const double pixels = static_cast<double>(width) * static_cast<double>(height);
    const double fpsFactor = static_cast<double>(fps) / 30.0;
    double bps = pixels * 2.9 * fpsFactor;
    bps = std::max(800000.0, std::min(bps, 25000000.0));
    return static_cast<uint32_t>(bps);
}

static HRESULT CreateVideoOutType(int width, int height, int fps, uint32_t bitrate, IMFMediaType** outType) {
    ComPtr<IMFMediaType> t;
    HRESULT hr = MFCreateMediaType(&t);
    if (FAILED(hr)) return hr;
    t->SetGUID(MF_MT_MAJOR_TYPE, MFMediaType_Video);
    t->SetGUID(MF_MT_SUBTYPE, MFVideoFormat_H264);
    t->SetUINT32(MF_MT_AVG_BITRATE, bitrate);
    t->SetUINT32(MF_MT_INTERLACE_MODE, MFVideoInterlace_Progressive);
    MFSetAttributeSize(t.Get(), MF_MT_FRAME_SIZE, static_cast<UINT32>(width), static_cast<UINT32>(height));
    MFSetAttributeRatio(t.Get(), MF_MT_FRAME_RATE, static_cast<UINT32>(fps), 1);
    MFSetAttributeRatio(t.Get(), MF_MT_PIXEL_ASPECT_RATIO, 1, 1);
    *outType = t.Detach();
    return S_OK;
}

static HRESULT CreateVideoInType(int width, int height, int fps, bool useNv12, IMFMediaType** outType) {
    ComPtr<IMFMediaType> t;
    HRESULT hr = MFCreateMediaType(&t);
    if (FAILED(hr)) return hr;
    t->SetGUID(MF_MT_MAJOR_TYPE, MFMediaType_Video);
    t->SetGUID(MF_MT_SUBTYPE, useNv12 ? MFVideoFormat_NV12 : MFVideoFormat_RGB32);
    t->SetUINT32(MF_MT_INTERLACE_MODE, MFVideoInterlace_Progressive);
    MFSetAttributeSize(t.Get(), MF_MT_FRAME_SIZE, static_cast<UINT32>(width), static_cast<UINT32>(height));
    MFSetAttributeRatio(t.Get(), MF_MT_FRAME_RATE, static_cast<UINT32>(fps), 1);
    MFSetAttributeRatio(t.Get(), MF_MT_PIXEL_ASPECT_RATIO, 1, 1);
    *outType = t.Detach();
    return S_OK;
}

static HRESULT CreateAudioOutType(uint32_t sampleRate, uint32_t channels, IMFMediaType** outType) {
    ComPtr<IMFMediaType> t;
    HRESULT hr = MFCreateMediaType(&t);
    if (FAILED(hr)) return hr;
    t->SetGUID(MF_MT_MAJOR_TYPE, MFMediaType_Audio);
    t->SetGUID(MF_MT_SUBTYPE, MFAudioFormat_AAC);
    t->SetUINT32(MF_MT_AUDIO_BITS_PER_SAMPLE, 16);
    t->SetUINT32(MF_MT_AUDIO_SAMPLES_PER_SECOND, sampleRate);
    t->SetUINT32(MF_MT_AUDIO_NUM_CHANNELS, channels);
    t->SetUINT32(MF_MT_AUDIO_AVG_BYTES_PER_SECOND, 16000);
    *outType = t.Detach();
    return S_OK;
}

static HRESULT CreateAudioInType(uint32_t sampleRate, uint32_t channels, IMFMediaType** outType) {
    ComPtr<IMFMediaType> t;
    HRESULT hr = MFCreateMediaType(&t);
    if (FAILED(hr)) return hr;
    t->SetGUID(MF_MT_MAJOR_TYPE, MFMediaType_Audio);
    t->SetGUID(MF_MT_SUBTYPE, MFAudioFormat_PCM);
    t->SetUINT32(MF_MT_AUDIO_BITS_PER_SAMPLE, 16);
    t->SetUINT32(MF_MT_AUDIO_SAMPLES_PER_SECOND, sampleRate);
    t->SetUINT32(MF_MT_AUDIO_NUM_CHANNELS, channels);
    t->SetUINT32(MF_MT_AUDIO_BLOCK_ALIGNMENT, channels * 2);
    t->SetUINT32(MF_MT_AUDIO_AVG_BYTES_PER_SECOND, sampleRate * channels * 2);
    *outType = t.Detach();
    return S_OK;
}

static void CleanupHandles(ComPtr<IMFSinkWriter>& sw, ComPtr<IMFMediaSink>& ms, ComPtr<IMFByteStream>& bs) {
    sw.Reset();
    if (ms) {
        ms->Shutdown();
        ms.Reset();
    }
    if (bs) {
        bs->Close();
        bs.Reset();
    }
}

bool MfEncoder::TryStartAttempt(const std::wstring& outputPath,
                                int fps,
                                bool enableHw,
                                bool useNv12,
                                bool withAudio,
                                bool useMediaSink) {
    CleanupHandles(sinkWriter_, mediaSink_, byteStream_);
    videoStreamIndex_ = 0;
    audioStreamIndex_ = 1;

    ComPtr<IMFAttributes> attrs;
    HRESULT hr = MFCreateAttributes(&attrs, 4);
    if (FAILED(hr)) { SetError(L"MFCreateAttributes", hr); return false; }

    attrs->SetUINT32(MF_READWRITE_ENABLE_HARDWARE_TRANSFORMS, enableHw ? TRUE : FALSE);
    attrs->SetUINT32(MF_SINK_WRITER_DISABLE_THROTTLING, TRUE);
    attrs->SetGUID(MF_TRANSCODE_CONTAINERTYPE, MFTranscodeContainerType_MPEG4);

    ComPtr<IMFMediaType> videoOutType;
    hr = CreateVideoOutType(width_, height_, fps, ComputeTargetBitrate(width_, height_, fps), &videoOutType);
    if (FAILED(hr)) { SetError(L"CreateVideoOutType", hr); return false; }

    ComPtr<IMFMediaType> audioOutType;
    if (withAudio) {
        hr = CreateAudioOutType(sampleRate_, channels_, &audioOutType);
        if (FAILED(hr)) { SetError(L"CreateAudioOutType", hr); return false; }
    }

    if (!useMediaSink) {
        hr = MFCreateSinkWriterFromURL(outputPath.c_str(), nullptr, attrs.Get(), &sinkWriter_);
        if (FAILED(hr)) {
            SetError(L"MFCreateSinkWriterFromURL", hr);
            return false;
        }
        hr = sinkWriter_->AddStream(videoOutType.Get(), &videoStreamIndex_);
        if (FAILED(hr)) {
            SetError(L"AddStream(H264)", hr);
            CleanupHandles(sinkWriter_, mediaSink_, byteStream_);
            return false;
        }
        if (withAudio) {
            hr = sinkWriter_->AddStream(audioOutType.Get(), &audioStreamIndex_);
            if (FAILED(hr)) {
                SetError(L"AddStream(AAC)", hr);
                CleanupHandles(sinkWriter_, mediaSink_, byteStream_);
                return false;
            }
        }
    } else {
        // Explicit Win32 IStream -> IMFByteStream -> MFCreateMPEG4MediaSink (no URL parser issues)
        ComPtr<IStream> fileStream;
        hr = SHCreateStreamOnFileEx(outputPath.c_str(),
                                    STGM_CREATE | STGM_READWRITE | STGM_SHARE_DENY_NONE,
                                    FILE_ATTRIBUTE_NORMAL, TRUE, nullptr, &fileStream);
        if (FAILED(hr)) {
            SetError(L"SHCreateStreamOnFileEx", hr);
            return false;
        }

        hr = MFCreateMFByteStreamOnStream(fileStream.Get(), &byteStream_);
        if (FAILED(hr)) {
            SetError(L"MFCreateMFByteStreamOnStream", hr);
            CleanupHandles(sinkWriter_, mediaSink_, byteStream_);
            return false;
        }

        hr = MFCreateMPEG4MediaSink(byteStream_.Get(), videoOutType.Get(),
                                    withAudio ? audioOutType.Get() : nullptr, &mediaSink_);
        if (FAILED(hr)) {
            SetError(L"MFCreateMPEG4MediaSink", hr);
            CleanupHandles(sinkWriter_, mediaSink_, byteStream_);
            return false;
        }

        hr = MFCreateSinkWriterFromMediaSink(mediaSink_.Get(), attrs.Get(), &sinkWriter_);
        if (FAILED(hr)) {
            SetError(L"MFCreateSinkWriterFromMediaSink", hr);
            CleanupHandles(sinkWriter_, mediaSink_, byteStream_);
            return false;
        }
        videoStreamIndex_ = 0;
        audioStreamIndex_ = 1;
    }

    ComPtr<IMFMediaType> videoInType;
    hr = CreateVideoInType(width_, height_, fps, useNv12, &videoInType);
    if (FAILED(hr)) {
        SetError(L"CreateVideoInType", hr);
        CleanupHandles(sinkWriter_, mediaSink_, byteStream_);
        return false;
    }

    hr = sinkWriter_->SetInputMediaType(videoStreamIndex_, videoInType.Get(), nullptr);
    if (FAILED(hr)) {
        SetError(useNv12 ? L"SetInputMediaType(NV12)" : L"SetInputMediaType(RGB32)", hr);
        CleanupHandles(sinkWriter_, mediaSink_, byteStream_);
        return false;
    }

    if (withAudio) {
        ComPtr<IMFMediaType> audioInType;
        hr = CreateAudioInType(sampleRate_, channels_, &audioInType);
        if (FAILED(hr)) {
            SetError(L"CreateAudioInType", hr);
            CleanupHandles(sinkWriter_, mediaSink_, byteStream_);
            return false;
        }
        hr = sinkWriter_->SetInputMediaType(audioStreamIndex_, audioInType.Get(), nullptr);
        if (FAILED(hr)) {
            SetError(L"SetInputMediaType(PCM)", hr);
            CleanupHandles(sinkWriter_, mediaSink_, byteStream_);
            return false;
        }
    }

    hr = sinkWriter_->BeginWriting();
    if (FAILED(hr)) {
        SetError(L"BeginWriting", hr);
        CleanupHandles(sinkWriter_, mediaSink_, byteStream_);
        return false;
    }

    hasAudio_ = withAudio;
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
    hasAudio_ = false;
    sampleRate_ = sampleRate;
    channels_ = channels;
    lastError_.clear();

    const bool audioAttempts[] = { enableAudio, false };
    const int audioCount = enableAudio ? 2 : 1;

    // Prefer explicit IStream/MediaSink first, then URL SinkWriter; HW then SW; NV12 then RGB32
    struct Mode { bool hw; bool nv12; bool mediaSink; };
    const Mode modes[] = {
        { true,  true,  true  },
        { false, true,  true  },
        { true,  false, true  },
        { false, false, true  },
        { true,  true,  false },
        { false, true,  false }
    };

    for (int a = 0; a < audioCount; ++a) {
        bool withAudio = audioAttempts[a];
        for (const auto& m : modes) {
            if (TryStartAttempt(outputPath, fps, m.hw, m.nv12, withAudio, m.mediaSink)) {
                return true;
            }
        }
    }

    CleanupHandles(sinkWriter_, mediaSink_, byteStream_);
    DeleteFileW(outputPath.c_str());
    lastError_ += L"\nĐường dẫn: " + outputPath;
    return false;
}

static inline uint8_t ClampByte(int v) {
    if (v < 0) return 0;
    if (v > 255) return 255;
    return static_cast<uint8_t>(v);
}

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
    HRESULT hr = S_OK;
    if (sinkWriter_) {
        hr = sinkWriter_->Finalize();
    }
    CleanupHandles(sinkWriter_, mediaSink_, byteStream_);
    nv12Buffer_.clear();
    nv12Buffer_.shrink_to_fit();
    return SUCCEEDED(hr);
}

} // namespace lr
