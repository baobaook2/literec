#pragma once

#include "common.h"

#include <string>
#include <vector>

namespace lr {

struct WindowItem {
    HWND hwnd = nullptr;
    std::wstring title;
};

// Enumerates visible top-level windows (excluding own process & cloaked background apps).
std::vector<WindowItem> EnumerateCapturableWindows(HWND excludeOwner);

// Opens a lightweight modal checklist dialog to select 1, 2, 3, or more windows.
// Returns true if user pressed OK and at least 1 window is selected.
bool PickWindowsDialog(HWND owner, std::vector<HWND>& inOutSelected);

// Captures 1 or more selected windows and composites them cleanly into a single BGRA frame.
class WindowCapture {
public:
    WindowCapture() = default;
    ~WindowCapture();

    bool Initialize(const std::vector<HWND>& windows, int outWidth, int outHeight);
    void Shutdown();

    bool CaptureFrame(uint8_t* dstBuffer, size_t dstStrideBytes);
    int OutputWidth() const { return outWidth_; }
    int OutputHeight() const { return outHeight_; }

private:
    bool CaptureSingleWindowToCell(HWND hwnd, int cellX, int cellY, int cellW, int cellH);

    std::vector<HWND> windows_;
    int outWidth_ = 0;
    int outHeight_ = 0;

    HDC canvasDc_ = nullptr;
    HBITMAP canvasBmp_ = nullptr;
    HGDIOBJ oldCanvasBmp_ = nullptr;
    uint8_t* canvasBits_ = nullptr;

    HDC scratchDc_ = nullptr;
    HBITMAP scratchBmp_ = nullptr;
    HGDIOBJ oldScratchBmp_ = nullptr;
    int scratchW_ = 0;
    int scratchH_ = 0;
};

} // namespace lr
