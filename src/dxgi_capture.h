#pragma once

#include "common.h"

#include <d3d11.h>
#include <dxgi1_2.h>
#include <vector>

namespace lr {

class DxgiCapture {
public:
    DxgiCapture() = default;
    ~DxgiCapture();

    static std::vector<MonitorInfo> EnumerateMonitors();

    bool Initialize(int adapterIndex, int outputIndex, RECT cropRect, int outWidth, int outHeight);
    void Shutdown();

    // Captures current desktop frame (or reuses cached scaled texture if desktop unchanged).
    // Copies tightly packed BGRA pixels into dstBuffer (size >= outWidth * outHeight * 4).
    // Returns false only on unrecoverable error; timeout reuses last valid frame.
    bool CaptureFrame(uint8_t* dstBuffer, size_t dstStrideBytes);

    int OutputWidth() const { return outWidth_; }
    int OutputHeight() const { return outHeight_; }

private:
    bool InitDuplication();
    bool InitVideoProcessor(int srcW, int srcH);
    bool ProcessGpuToStaging(ID3D11Texture2D* srcTex);
    bool ProcessCpuFallback(ID3D11Texture2D* srcTex);

    int adapterIndex_ = 0;
    int outputIndex_ = 0;
    RECT cropRect_{};
    int desktopWidth_ = 0;
    int desktopHeight_ = 0;
    int outWidth_ = 0;
    int outHeight_ = 0;
    bool hasValidFrame_ = false;
    bool useVideoProcessor_ = false;

    ComPtr<ID3D11Device> device_;
    ComPtr<ID3D11DeviceContext> context_;
    ComPtr<IDXGIOutputDuplication> duplication_;

    // GPU scaling pipeline (D3D11 Video Processor)
    ComPtr<ID3D11VideoDevice> videoDevice_;
    ComPtr<ID3D11VideoContext> videoContext_;
    ComPtr<ID3D11VideoProcessorEnumerator> vpEnum_;
    ComPtr<ID3D11VideoProcessor> videoProcessor_;
    ComPtr<ID3D11Texture2D> gpuScaledTex_;
    ComPtr<ID3D11VideoProcessorOutputView> vpOutView_;

    // Staging texture strictly sized to outWidth_ x outHeight_ (minimizes RAM/bandwidth)
    ComPtr<ID3D11Texture2D> stagingTex_;
    // CPU fallback staging texture (created only if GPU VideoProcessor unavailable)
    ComPtr<ID3D11Texture2D> fullStagingTex_;
};

} // namespace lr
