#pragma once

#include "common.h"

#include <d3d11.h>
#include <dxgi1_2.h>
#include <string>
#include <vector>

namespace lr {

class DxgiCapture {
public:
    DxgiCapture() = default;
    ~DxgiCapture();

    static std::vector<MonitorInfo> EnumerateMonitors();

    bool Initialize(int adapterIndex, int outputIndex, RECT cropRect, int outWidth, int outHeight);
    void Shutdown();

    bool CaptureFrame(uint8_t* dstBuffer, size_t dstStrideBytes);

    int OutputWidth() const { return outWidth_; }
    int OutputHeight() const { return outHeight_; }
    bool IsUsingGdiFallback() const { return useGdiFallback_; }
    const std::wstring& LastError() const { return lastError_; }

private:
    bool InitDuplication();
    bool InitVideoProcessor(int srcW, int srcH);
    bool InitGdiFallback();
    bool CaptureGdiFrame(uint8_t* dstBuffer, size_t dstStrideBytes);
    bool ProcessGpuToStaging(ID3D11Texture2D* srcTex);
    bool ProcessCpuFallback(ID3D11Texture2D* srcTex);
    void SetError(const wchar_t* step, HRESULT hr);

    int adapterIndex_ = 0;
    int outputIndex_ = 0;
    RECT monitorRect_{};
    RECT cropRect_{};
    int desktopWidth_ = 0;
    int desktopHeight_ = 0;
    int outWidth_ = 0;
    int outHeight_ = 0;
    bool hasValidFrame_ = false;
    bool useVideoProcessor_ = false;
    bool useGdiFallback_ = false;
    std::wstring lastError_;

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

    // Staging texture strictly sized to outWidth_ x outHeight_
    ComPtr<ID3D11Texture2D> stagingTex_;
    ComPtr<ID3D11Texture2D> fullStagingTex_;

    // GDI BitBlt fallback (for hybrid GPUs, VMs, RDP, or DXGI unsupported drivers)
    HDC screenDc_ = nullptr;
    HDC memDc_ = nullptr;
    HBITMAP dibBitmap_ = nullptr;
    HGDIOBJ oldBitmap_ = nullptr;
    uint8_t* dibBits_ = nullptr;
};

} // namespace lr
