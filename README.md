# LiteRec — Phần mềm quay màn hình Windows siêu nhẹ (C++17 / Win32)

Phần mềm quay màn hình portable (1 file `.exe`), sử dụng:
- **Win32 API thuần** (không Electron, Python, WebView2 hay Qt)
- **DXGI Desktop Duplication + D3D11 Video Processor** (crop & scale trực tiếp trên GPU)
- **Windows Media Foundation** (`IMFSinkWriter` + `MF_READWRITE_ENABLE_HARDWARE_TRANSFORMS` tự động dùng NVENC / Intel QSV / AMD AMF, tự fallback về CPU H.264)
- **WASAPI Loopback & Capture** (tùy chọn bật/tắt; tắt thì không tạo thread audio)
- **Ring buffer cố định 3 frame** (giới hạn chặt bộ nhớ RAM)

## Cấu trúc thư mục
```
LiteRec/
├── CMakeLists.txt
├── README.md
└── src/
    ├── main.cpp
    ├── common.h
    ├── config.h / config.cpp
    ├── dxgi_capture.h / dxgi_capture.cpp
    ├── wasapi_audio.h / wasapi_audio.cpp
    ├── mf_encoder.h / mf_encoder.cpp
    ├── recorder.h / recorder.cpp
    ├── region_picker.h / region_picker.cpp
    └── main_window.h / main_window.cpp
```

## Hướng dẫn build trên Windows (ra 1 file `.exe` portable)

### Yêu cầu
- Windows 10/11
- Visual Studio 2019/2022 (hoặc **Build Tools for Visual Studio**) có workload **Desktop development with C++** và Windows 10/11 SDK
- CMake >= 3.16 (đi kèm Visual Studio hoặc cài riêng)

### Các bước build (Release, link static `/MT`)
Mở **x64 Native Tools Command Prompt for VS 2022** tại thư mục `LiteRec`:

```bat
cmake -B build -A x64
cmake --build build --config Release
```

File kết quả nằm tại: `build\Release\LiteRec.exe` — copy đi bất kỳ máy Windows 10/11 nào chạy thẳng không cần cài đặt hay VC++ Redistributable.

## Phím tắt & cấu hình
- **F9:** Bắt đầu / Dừng quay
- **F10:** Tạm dừng / Tiếp tục
- Cấu hình được lưu tự động tại `LiteRec.ini` ngay cạnh file `.exe`.

## Các kỹ thuật tối ưu RAM/CPU đã áp dụng
1. **Zero-idle overhead:** Không có timer, không có thread phụ khi chờ.
2. **Reuse unchanged frames:** Khi `AcquireNextFrame` trả về `DXGI_ERROR_WAIT_TIMEOUT`, dùng lại staging texture cũ thay vì copy lại từ GPU.
3. **Staging texture theo kích thước đầu ra:** Nếu quay 720p trên màn hình 4K, D3D11 Video Processor scale ngay trên GPU rồi chỉ readback đúng 1280×720 về RAM.
4. **Ring buffer giới hạn 3 slot + `swap()` zero-copy:** RAM video bị khóa cứng tối đa ~24 MB (1080p) hoặc ~11 MB (720p) và giải phóng sạch khi dừng quay.
5. **`timeBeginPeriod(1)` có điều kiện:** Chỉ bật khi đang quay và trả lại ngay khi dừng.
6. **Hardware Encode + Streaming Mux:** Đẩy thẳng H.264/AAC vào MP4 trên đĩa, không buffer toàn bộ video trong RAM.
