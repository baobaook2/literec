#include "dxgi_capture.h"

#include <algorithm>
#include <cstring>

namespace lr {

DxgiCapture::~DxgiCapture() {
    Shutdown();
}

std::vector<MonitorInfo> DxgiCapture::EnumerateMonitors() {
    std::vector<MonitorInfo> result;
    ComPtr<IDXGIFactory1> factory;
    if (FAILED(CreateDXGIFactory1(IID_PPV_ARGS(&factory)))) {
        return result;
    }

    int displayNum = 1;
    for (UINT a = 0;; ++a) {
        ComPtr<IDXGIAdapter1> adapter;
        if (factory->EnumAdapters1(a, &adapter) == DXGI_ERROR_NOT_FOUND) break;

        for (UINT o = 0;; ++o) {
            ComPtr<IDXGIOutput> output;
            if (adapter->EnumOutputs(o, &output) == DXGI_ERROR_NOT_FOUND) break;

            DXGI_OUTPUT_DESC desc{};
            if (SUCCEEDED(output->GetDesc(&desc)) && desc.AttachedToDesktop) {
                MonitorInfo mi;
                mi.adapterIndex = static_cast<int>(a);
                mi.outputIndex = static_cast<int>(o);
                mi.rect = desc.DesktopCoordinates;
                mi.width = desc.DesktopCoordinates.right - desc.DesktopCoordinates.left;
                mi.height = desc.DesktopCoordinates.bottom - desc.DesktopCoordinates.top;
                wchar_t label[128]{};
                swprintf_s(label, L"Màn hình %d (%dx%d)", displayNum++, mi.width, mi.height);
                mi.name = label;
                result.push_back(mi);
            }
        }
    }
    return result;
}

bool DxgiCapture::Initialize(int adapterIndex, int outputIndex, RECT cropRect, int outWidth, int outHeight) {
    Shutdown();
    adapterIndex_ = adapterIndex;
    outputIndex_ = outputIndex;
    cropRect_ = cropRect;
    outWidth_ = MakeEven(outWidth);
    outHeight_ = MakeEven(outHeight);
    hasValidFrame_ = false;
    useVideoProcessor_ = false;

    ComPtr<IDXGIFactory1> factory;
    if (FAILED(CreateDXGIFactory1(IID_PPV_ARGS(&factory)))) {
        return false;
    }

    ComPtr<IDXGIAdapter1> adapter;
    if (FAILED(factory->EnumAdapters1(static_cast<UINT>(adapterIndex_), &adapter))) {
        return false;
    }

    D3D_FEATURE_LEVEL featureLevels[] = {
        D3D_FEATURE_LEVEL_11_1,
        D3D_FEATURE_LEVEL_11_0
    };
    UINT flags = D3D11_CREATE_DEVICE_BGRA_SUPPORT | D3D11_CREATE_DEVICE_VIDEO_SUPPORT;
    HRESULT hr = D3D11CreateDevice(
        adapter.Get(),
        D3D_DRIVER_TYPE_UNKNOWN,
        nullptr,
        flags,
        featureLevels,
        ARRAYSIZE(featureLevels),
        D3D11_SDK_VERSION,
        &device_,
        nullptr,
        &context_);

    if (FAILED(hr)) {
        // Retry without video support flag on older drivers
        flags = D3D11_CREATE_DEVICE_BGRA_SUPPORT;
        hr = D3D11CreateDevice(
            adapter.Get(),
            D3D_DRIVER_TYPE_UNKNOWN,
            nullptr,
            flags,
            featureLevels,
            ARRAYSIZE(featureLevels),
            D3D11_SDK_VERSION,
            &device_,
            nullptr,
            &context_);
        if (FAILED(hr)) return false;
    }

    if (!InitDuplication()) {
        return false;
    }

    // Clamp cropRect to desktop bounds
    if (cropRect_.right <= cropRect_.left || cropRect_.bottom <= cropRect_.top) {
        cropRect_ = {0, 0, desktopWidth_, desktopHeight_};
    } else {
        cropRect_.left = std::max<LONG>(0, std::min<LONG>(cropRect_.left, desktopWidth_ - 2));
        cropRect_.top = std::max<LONG>(0, std::min<LONG>(cropRect_.top, desktopHeight_ - 2));
        cropRect_.right = std::max<LONG>(cropRect_.left + 2, std::min<LONG>(cropRect_.right, desktopWidth_));
        cropRect_.bottom = std::max<LONG>(cropRect_.top + 2, std::min<LONG>(cropRect_.bottom, desktopHeight_));
    }

    // Small staging texture sized to OUTPUT resolution
    D3D11_TEXTURE2D_DESC sd{};
    sd.Width = static_cast<UINT>(outWidth_);
    sd.Height = static_cast<UINT>(outHeight_);
    sd.MipLevels = 1;
    sd.ArraySize = 1;
    sd.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
    sd.SampleDesc.Count = 1;
    sd.Usage = D3D11_USAGE_STAGING;
    sd.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
    if (FAILED(device_->CreateTexture2D(&sd, nullptr, &stagingTex_))) {
        return false;
    }

    // Attempt GPU scaling/crop via D3D11 Video Processor
    useVideoProcessor_ = InitVideoProcessor(desktopWidth_, desktopHeight_);
    return true;
}

bool DxgiCapture::InitDuplication() {
    duplication_.Reset();

    ComPtr<IDXGIDevice> dxgiDevice;
    if (FAILED(device_.As(&dxgiDevice))) return false;

    ComPtr<IDXGIAdapter> adapter;
    if (FAILED(dxgiDevice->GetAdapter(&adapter))) return false;

    ComPtr<IDXGIOutput> output;
    if (FAILED(adapter->EnumOutputs(static_cast<UINT>(outputIndex_), &output))) return false;

    DXGI_OUTPUT_DESC outDesc{};
    output->GetDesc(&outDesc);
    desktopWidth_ = outDesc.DesktopCoordinates.right - outDesc.DesktopCoordinates.left;
    desktopHeight_ = outDesc.DesktopCoordinates.bottom - outDesc.DesktopCoordinates.top;

    ComPtr<IDXGIOutput1> output1;
    if (FAILED(output.As(&output1))) return false;

    HRESULT hr = output1->DuplicateOutput(device_.Get(), &duplication_);
    return SUCCEEDED(hr);
}

bool DxgiCapture::InitVideoProcessor(int srcW, int srcH) {
    if (FAILED(device_.As(&videoDevice_)) || FAILED(context_.As(&videoContext_))) {
        return false;
    }

    D3D11_VIDEO_PROCESSOR_CONTENT_DESC desc{};
    desc.InputFrameFormat = D3D11_VIDEO_FRAME_FORMAT_PROGRESSIVE;
    desc.InputWidth = static_cast<UINT>(srcW);
    desc.InputHeight = static_cast<UINT>(srcH);
    desc.OutputWidth = static_cast<UINT>(outWidth_);
    desc.OutputHeight = static_cast<UINT>(outHeight_);
    desc.Usage = D3D11_VIDEO_USAGE_PLAYBACK_NORMAL;

    if (FAILED(videoDevice_->CreateVideoProcessorEnumerator(&desc, &vpEnum_))) return false;
    if (FAILED(videoDevice_->CreateVideoProcessor(vpEnum_.Get(), 0, &videoProcessor_))) return false;

    D3D11_TEXTURE2D_DESC td{};
    td.Width = static_cast<UINT>(outWidth_);
    td.Height = static_cast<UINT>(outHeight_);
    td.MipLevels = 1;
    td.ArraySize = 1;
    td.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
    td.SampleDesc.Count = 1;
    td.Usage = D3D11_USAGE_DEFAULT;
    td.BindFlags = D3D11_BIND_RENDER_TARGET;
    if (FAILED(device_->CreateTexture2D(&td, nullptr, &gpuScaledTex_))) return false;

    D3D11_VIDEO_PROCESSOR_OUTPUT_VIEW_DESC ovd{};
    ovd.ViewDimension = D3D11_VPOV_DIMENSION_TEXTURE2D;
    ovd.Texture2D.MipSlice = 0;
    if (FAILED(videoDevice_->CreateVideoProcessorOutputView(
            gpuScaledTex_.Get(), vpEnum_.Get(), &ovd, &vpOutView_))) {
        return false;
    }

    videoContext_->VideoProcessorSetStreamSourceRect(videoProcessor_.Get(), 0, TRUE, &cropRect_);
    RECT dstRect{0, 0, outWidth_, outHeight_};
    videoContext_->VideoProcessorSetStreamDestRect(videoProcessor_.Get(), 0, TRUE, &dstRect);
    videoContext_->VideoProcessorSetOutputTargetRect(videoProcessor_.Get(), TRUE, &dstRect);
    return true;
}

bool DxgiCapture::ProcessGpuToStaging(ID3D11Texture2D* srcTex) {
    D3D11_VIDEO_PROCESSOR_INPUT_VIEW_DESC ivd{};
    ivd.FourCC = 0;
    ivd.ViewDimension = D3D11_VPIV_DIMENSION_TEXTURE2D;
    ivd.Texture2D.MipSlice = 0;
    ivd.Texture2D.ArraySlice = 0;

    ComPtr<ID3D11VideoProcessorInputView> inView;
    if (FAILED(videoDevice_->CreateVideoProcessorInputView(srcTex, vpEnum_.Get(), &ivd, &inView))) {
        return false;
    }

    D3D11_VIDEO_PROCESSOR_STREAM stream{};
    stream.Enable = TRUE;
    stream.pInputSurface = inView.Get();

    if (FAILED(videoContext_->VideoProcessorBlt(videoProcessor_.Get(), vpOutView_.Get(), 0, 1, &stream))) {
        return false;
    }

    context_->CopyResource(stagingTex_.Get(), gpuScaledTex_.Get());
    return true;
}

bool DxgiCapture::ProcessCpuFallback(ID3D11Texture2D* srcTex) {
    if (!fullStagingTex_) {
        D3D11_TEXTURE2D_DESC sd{};
        srcTex->GetDesc(&sd);
        sd.MipLevels = 1;
        sd.ArraySize = 1;
        sd.SampleDesc.Count = 1;
        sd.Usage = D3D11_USAGE_STAGING;
        sd.BindFlags = 0;
        sd.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
        sd.MiscFlags = 0;
        if (FAILED(device_->CreateTexture2D(&sd, nullptr, &fullStagingTex_))) {
            return false;
        }
    }
    context_->CopyResource(fullStagingTex_.Get(), srcTex);
    return true;
}

bool DxgiCapture::CaptureFrame(uint8_t* dstBuffer, size_t dstStrideBytes) {
    if (!duplication_ && !InitDuplication()) {
        return false;
    }

    ComPtr<IDXGIResource> desktopResource;
    DXGI_OUTDUPL_FRAME_INFO frameInfo{};
    HRESULT hr = duplication_->AcquireNextFrame(16, &frameInfo, &desktopResource);

    if (hr == DXGI_ERROR_ACCESS_LOST || hr == DXGI_ERROR_INVALID_CALL) {
        duplication_.Reset();
        InitDuplication();
        return hasValidFrame_; // Reuse last frame while recovering
    }

    if (hr == DXGI_ERROR_WAIT_TIMEOUT) {
        // Screen didn't change — reuse previous staging texture to save GPU/CPU!
        if (!hasValidFrame_) return true;
    } else if (SUCCEEDED(hr)) {
        ComPtr<ID3D11Texture2D> acquiredTex;
        if (SUCCEEDED(desktopResource.As(&acquiredTex))) {
            if (useVideoProcessor_ && ProcessGpuToStaging(acquiredTex.Get())) {
                hasValidFrame_ = true;
            } else if (ProcessCpuFallback(acquiredTex.Get())) {
                useVideoProcessor_ = false;
                hasValidFrame_ = true;
            }
        }
        duplication_->ReleaseFrame();
    } else {
        return false;
    }

    if (!hasValidFrame_) return true;

    if (useVideoProcessor_) {
        D3D11_MAPPED_SUBRESOURCE mapped{};
        if (SUCCEEDED(context_->Map(stagingTex_.Get(), 0, D3D11_MAP_READ, 0, &mapped))) {
            const size_t rowBytes = static_cast<size_t>(outWidth_) * 4;
            const uint8_t* src = static_cast<const uint8_t*>(mapped.pData);
            for (int y = 0; y < outHeight_; ++y) {
                std::memcpy(dstBuffer + y * dstStrideBytes, src + y * mapped.RowPitch, rowBytes);
            }
            context_->Unmap(stagingTex_.Get(), 0);
            return true;
        }
        return false;
    }

    // Nearest-neighbor crop + scale fallback (very lightweight CPU usage)
    D3D11_MAPPED_SUBRESOURCE mapped{};
    if (SUCCEEDED(context_->Map(fullStagingTex_.Get(), 0, D3D11_MAP_READ, 0, &mapped))) {
        const uint8_t* srcBase = static_cast<const uint8_t*>(mapped.pData);
        const int cropW = cropRect_.right - cropRect_.left;
        const int cropH = cropRect_.bottom - cropRect_.top;
        for (int y = 0; y < outHeight_; ++y) {
            int sy = cropRect_.top + (y * cropH) / outHeight_;
            const uint32_t* srcRow = reinterpret_cast<const uint32_t*>(srcBase + sy * mapped.RowPitch);
            uint32_t* dstRow = reinterpret_cast<uint32_t*>(dstBuffer + y * dstStrideBytes);
            if (cropW == outWidth_) {
                std::memcpy(dstRow, srcRow + cropRect_.left, static_cast<size_t>(outWidth_) * 4);
            } else {
                for (int x = 0; x < outWidth_; ++x) {
                    int sx = cropRect_.left + (x * cropW) / outWidth_;
                    dstRow[x] = srcRow[sx];
                }
            }
        }
        context_->Unmap(fullStagingTex_.Get(), 0);
        return true;
    }
    return false;
}

void DxgiCapture::Shutdown() {
    fullStagingTex_.Reset();
    stagingTex_.Reset();
    vpOutView_.Reset();
    gpuScaledTex_.Reset();
    videoProcessor_.Reset();
    vpEnum_.Reset();
    videoContext_.Reset();
    videoDevice_.Reset();
    duplication_.Reset();
    context_.Reset();
    device_.Reset();
    hasValidFrame_ = false;
    useVideoProcessor_ = false;
}

} // namespace lr
