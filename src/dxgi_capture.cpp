#include "dxgi_capture.h"

#include <algorithm>
#include <cstring>

namespace lr {

DxgiCapture::~DxgiCapture() {
    Shutdown();
}

void DxgiCapture::SetError(const wchar_t* step, HRESULT hr) {
    wchar_t buf[256]{};
    swprintf_s(buf, L"%s (HRESULT=0x%08X)", step, static_cast<unsigned>(hr));
    lastError_ = buf;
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
    useGdiFallback_ = false;
    lastError_.clear();

    ComPtr<IDXGIFactory1> factory;
    HRESULT hr = CreateDXGIFactory1(IID_PPV_ARGS(&factory));
    if (FAILED(hr)) {
        SetError(L"CreateDXGIFactory1 thất bại", hr);
        return InitGdiFallback();
    }

    ComPtr<IDXGIAdapter1> adapter;
    hr = factory->EnumAdapters1(static_cast<UINT>(adapterIndex_), &adapter);
    if (FAILED(hr)) {
        SetError(L"EnumAdapters1 thất bại", hr);
        return InitGdiFallback();
    }

    // Grab monitor virtual coordinates up front in case we fall back to GDI
    {
        ComPtr<IDXGIOutput> out;
        if (SUCCEEDED(adapter->EnumOutputs(static_cast<UINT>(outputIndex_), &out))) {
            DXGI_OUTPUT_DESC desc{};
            if (SUCCEEDED(out->GetDesc(&desc))) {
                monitorRect_ = desc.DesktopCoordinates;
                desktopWidth_ = monitorRect_.right - monitorRect_.left;
                desktopHeight_ = monitorRect_.bottom - monitorRect_.top;
            }
        }
    }

    D3D_FEATURE_LEVEL featureLevels[] = {
        D3D_FEATURE_LEVEL_11_1,
        D3D_FEATURE_LEVEL_11_0,
        D3D_FEATURE_LEVEL_10_1,
        D3D_FEATURE_LEVEL_10_0
    };

    UINT flags = D3D11_CREATE_DEVICE_BGRA_SUPPORT | D3D11_CREATE_DEVICE_VIDEO_SUPPORT;
    hr = D3D11CreateDevice(
        adapter.Get(), D3D_DRIVER_TYPE_UNKNOWN, nullptr, flags,
        featureLevels, ARRAYSIZE(featureLevels), D3D11_SDK_VERSION,
        &device_, nullptr, &context_);

    if (FAILED(hr)) {
        flags = D3D11_CREATE_DEVICE_BGRA_SUPPORT;
        hr = D3D11CreateDevice(
            adapter.Get(), D3D_DRIVER_TYPE_UNKNOWN, nullptr, flags,
            featureLevels, ARRAYSIZE(featureLevels), D3D11_SDK_VERSION,
            &device_, nullptr, &context_);
    }

    // Try DXGI Desktop Duplication first
    if (SUCCEEDED(hr) && InitDuplication()) {
        // Clamp cropRect to desktop bounds
        if (cropRect_.right <= cropRect_.left || cropRect_.bottom <= cropRect_.top) {
            cropRect_ = {0, 0, desktopWidth_, desktopHeight_};
        } else {
            cropRect_.left = std::max<LONG>(0, std::min<LONG>(cropRect_.left, desktopWidth_ - 2));
            cropRect_.top = std::max<LONG>(0, std::min<LONG>(cropRect_.top, desktopHeight_ - 2));
            cropRect_.right = std::max<LONG>(cropRect_.left + 2, std::min<LONG>(cropRect_.right, desktopWidth_));
            cropRect_.bottom = std::max<LONG>(cropRect_.top + 2, std::min<LONG>(cropRect_.bottom, desktopHeight_));
        }

        D3D11_TEXTURE2D_DESC sd{};
        sd.Width = static_cast<UINT>(outWidth_);
        sd.Height = static_cast<UINT>(outHeight_);
        sd.MipLevels = 1;
        sd.ArraySize = 1;
        sd.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
        sd.SampleDesc.Count = 1;
        sd.Usage = D3D11_USAGE_STAGING;
        sd.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
        if (SUCCEEDED(device_->CreateTexture2D(&sd, nullptr, &stagingTex_))) {
            useVideoProcessor_ = InitVideoProcessor(desktopWidth_, desktopHeight_);
            return true;
        }
    }

    // Seamless fallback to GDI BitBlt (works on hybrid laptops, VMs, RDP, Windows 10/11)
    duplication_.Reset();
    context_.Reset();
    device_.Reset();
    return InitGdiFallback();
}

bool DxgiCapture::InitDuplication() {
    duplication_.Reset();

    ComPtr<IDXGIDevice> dxgiDevice;
    HRESULT hr = device_.As(&dxgiDevice);
    if (FAILED(hr)) { SetError(L"Query IDXGIDevice thất bại", hr); return false; }

    ComPtr<IDXGIAdapter> adapter;
    hr = dxgiDevice->GetAdapter(&adapter);
    if (FAILED(hr)) { SetError(L"GetAdapter thất bại", hr); return false; }

    ComPtr<IDXGIOutput> output;
    hr = adapter->EnumOutputs(static_cast<UINT>(outputIndex_), &output);
    if (FAILED(hr)) { SetError(L"EnumOutputs thất bại", hr); return false; }

    DXGI_OUTPUT_DESC outDesc{};
    output->GetDesc(&outDesc);
    monitorRect_ = outDesc.DesktopCoordinates;
    desktopWidth_ = outDesc.DesktopCoordinates.right - outDesc.DesktopCoordinates.left;
    desktopHeight_ = outDesc.DesktopCoordinates.bottom - outDesc.DesktopCoordinates.top;

    ComPtr<IDXGIOutput1> output1;
    hr = output.As(&output1);
    if (FAILED(hr)) { SetError(L"Query IDXGIOutput1 thất bại", hr); return false; }

    hr = output1->DuplicateOutput(device_.Get(), &duplication_);
    if (FAILED(hr)) {
        SetError(L"DuplicateOutput thất bại", hr);
        return false;
    }
    return true;
}

bool DxgiCapture::InitGdiFallback() {
    if (desktopWidth_ <= 0 || desktopHeight_ <= 0) {
        monitorRect_.left = 0;
        monitorRect_.top = 0;
        desktopWidth_ = GetSystemMetrics(SM_CXSCREEN);
        desktopHeight_ = GetSystemMetrics(SM_CYSCREEN);
        monitorRect_.right = desktopWidth_;
        monitorRect_.bottom = desktopHeight_;
    }

    if (cropRect_.right <= cropRect_.left || cropRect_.bottom <= cropRect_.top) {
        cropRect_ = {0, 0, desktopWidth_, desktopHeight_};
    } else {
        cropRect_.left = std::max<LONG>(0, std::min<LONG>(cropRect_.left, desktopWidth_ - 2));
        cropRect_.top = std::max<LONG>(0, std::min<LONG>(cropRect_.top, desktopHeight_ - 2));
        cropRect_.right = std::max<LONG>(cropRect_.left + 2, std::min<LONG>(cropRect_.right, desktopWidth_));
        cropRect_.bottom = std::max<LONG>(cropRect_.top + 2, std::min<LONG>(cropRect_.bottom, desktopHeight_));
    }

    screenDc_ = GetDC(nullptr);
    if (!screenDc_) {
        lastError_ = L"Không thể lấy Desktop DC (GDI fallback).";
        return false;
    }

    memDc_ = CreateCompatibleDC(screenDc_);
    if (!memDc_) {
        ReleaseDC(nullptr, screenDc_);
        screenDc_ = nullptr;
        lastError_ = L"CreateCompatibleDC thất bại.";
        return false;
    }

    BITMAPINFO bmi{};
    bmi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
    bmi.bmiHeader.biWidth = outWidth_;
    bmi.bmiHeader.biHeight = -outHeight_; // Negative height = top-down BGRA
    bmi.bmiHeader.biPlanes = 1;
    bmi.bmiHeader.biBitCount = 32;
    bmi.bmiHeader.biCompression = BI_RGB;

    void* bits = nullptr;
    dibBitmap_ = CreateDIBSection(memDc_, &bmi, DIB_RGB_COLORS, &bits, nullptr, 0);
    if (!dibBitmap_ || !bits) {
        DeleteDC(memDc_);
        ReleaseDC(nullptr, screenDc_);
        memDc_ = nullptr;
        screenDc_ = nullptr;
        lastError_ = L"CreateDIBSection thất bại.";
        return false;
    }

    dibBits_ = static_cast<uint8_t*>(bits);
    oldBitmap_ = SelectObject(memDc_, dibBitmap_);
    SetStretchBltMode(memDc_, HALFTONE);
    SetBrushOrgEx(memDc_, 0, 0, nullptr);
    useGdiFallback_ = true;
    return true;
}

bool DxgiCapture::CaptureGdiFrame(uint8_t* dstBuffer, size_t dstStrideBytes) {
    if (!screenDc_ || !memDc_ || !dibBits_) return false;

    const int srcX = monitorRect_.left + cropRect_.left;
    const int srcY = monitorRect_.top + cropRect_.top;
    const int srcW = cropRect_.right - cropRect_.left;
    const int srcH = cropRect_.bottom - cropRect_.top;

    BOOL ok = FALSE;
    if (srcW == outWidth_ && srcH == outHeight_) {
        ok = BitBlt(memDc_, 0, 0, outWidth_, outHeight_, screenDc_, srcX, srcY, SRCCOPY | CAPTUREBLT);
    } else {
        ok = StretchBlt(memDc_, 0, 0, outWidth_, outHeight_, screenDc_, srcX, srcY, srcW, srcH, SRCCOPY | CAPTUREBLT);
    }
    if (!ok) return false;

    const size_t rowBytes = static_cast<size_t>(outWidth_) * 4;
    if (dstStrideBytes == rowBytes) {
        std::memcpy(dstBuffer, dibBits_, rowBytes * static_cast<size_t>(outHeight_));
    } else {
        for (int y = 0; y < outHeight_; ++y) {
            std::memcpy(dstBuffer + y * dstStrideBytes, dibBits_ + y * rowBytes, rowBytes);
        }
    }
    return true;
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
    if (useGdiFallback_) {
        return CaptureGdiFrame(dstBuffer, dstStrideBytes);
    }

    if (!duplication_ && !InitDuplication()) {
        return false;
    }

    ComPtr<IDXGIResource> desktopResource;
    DXGI_OUTDUPL_FRAME_INFO frameInfo{};
    HRESULT hr = duplication_->AcquireNextFrame(16, &frameInfo, &desktopResource);

    if (hr == DXGI_ERROR_ACCESS_LOST || hr == DXGI_ERROR_INVALID_CALL) {
        duplication_.Reset();
        InitDuplication();
        return hasValidFrame_;
    }

    if (hr == DXGI_ERROR_WAIT_TIMEOUT) {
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

    if (memDc_) {
        if (oldBitmap_) {
            SelectObject(memDc_, oldBitmap_);
            oldBitmap_ = nullptr;
        }
        if (dibBitmap_) {
            DeleteObject(dibBitmap_);
            dibBitmap_ = nullptr;
        }
        DeleteDC(memDc_);
        memDc_ = nullptr;
    }
    if (screenDc_) {
        ReleaseDC(nullptr, screenDc_);
        screenDc_ = nullptr;
    }
    dibBits_ = nullptr;

    hasValidFrame_ = false;
    useVideoProcessor_ = false;
    useGdiFallback_ = false;
}

} // namespace lr
