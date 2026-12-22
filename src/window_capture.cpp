#include "window_capture.h"

#include <dwmapi.h>
#include <algorithm>
#include <cmath>
#include <cstring>
#include <unordered_set>

#ifndef PW_RENDERFULLCONTENT
#define PW_RENDERFULLCONTENT 0x00000002
#endif

namespace lr {

struct EnumCtx {
    HWND excludeOwner = nullptr;
    DWORD selfPid = 0;
    std::vector<WindowItem>* list = nullptr;
};

static BOOL CALLBACK EnumWindowsProc(HWND hwnd, LPARAM lParam) {
    auto* ctx = reinterpret_cast<EnumCtx*>(lParam);
    if (!IsWindowVisible(hwnd)) return TRUE;
    if (hwnd == ctx->excludeOwner) return TRUE;

    DWORD pid = 0;
    GetWindowThreadProcessId(hwnd, &pid);
    if (pid == ctx->selfPid) return TRUE;

    LONG exStyle = GetWindowLongW(hwnd, GWL_EXSTYLE);
    if (exStyle & WS_EX_TOOLWINDOW) return TRUE;

    int cloaked = 0;
    if (SUCCEEDED(DwmGetWindowAttribute(hwnd, DWMWA_CLOAKED, &cloaked, sizeof(cloaked))) && cloaked != 0) {
        return TRUE;
    }

    int len = GetWindowTextLengthW(hwnd);
    if (len <= 0) return TRUE;

    RECT rc{};
    if (!GetWindowRect(hwnd, &rc)) return TRUE;
    if ((rc.right - rc.left) < 80 || (rc.bottom - rc.top) < 60) return TRUE;

    std::wstring title(static_cast<size_t>(len) + 1, L'\0');
    GetWindowTextW(hwnd, &title[0], len + 1);
    title.resize(static_cast<size_t>(len));

    ctx->list->push_back({hwnd, title});
    return TRUE;
}

std::vector<WindowItem> EnumerateCapturableWindows(HWND excludeOwner) {
    std::vector<WindowItem> list;
    EnumCtx ctx{excludeOwner, GetCurrentProcessId(), &list};
    EnumWindows(EnumWindowsProc, reinterpret_cast<LPARAM>(&ctx));
    return list;
}

// ---------------- Modal multi-window checklist dialog ----------------

struct PickerDlgState {
    HWND owner = nullptr;
    HWND hwnd = nullptr;
    HWND listBox = nullptr;
    HFONT font = nullptr;
    bool done = false;
    bool accepted = false;
    std::vector<WindowItem> items;
    std::vector<HWND> selected;
};

static PickerDlgState g_wdlg;

enum PickerDlgIds : int {
    ID_WDLG_LIST = 601,
    ID_WDLG_REFRESH = 602,
    ID_WDLG_ALL = 603,
    ID_WDLG_NONE = 604,
    ID_WDLG_OK = IDOK,
    ID_WDLG_CANCEL = IDCANCEL
};

static void PopulateWindowList() {
    SendMessageW(g_wdlg.listBox, LB_RESETCONTENT, 0, 0);
    g_wdlg.items = EnumerateCapturableWindows(g_wdlg.owner);

    std::unordered_set<HWND> prev(g_wdlg.selected.begin(), g_wdlg.selected.end());
    for (int i = 0; i < static_cast<int>(g_wdlg.items.size()); ++i) {
        SendMessageW(g_wdlg.listBox, LB_ADDSTRING, 0,
                     reinterpret_cast<LPARAM>(g_wdlg.items[i].title.c_str()));
        if (prev.count(g_wdlg.items[i].hwnd)) {
            SendMessageW(g_wdlg.listBox, LB_SETSEL, TRUE, i);
        }
    }
}

static LRESULT CALLBACK PickerDlgProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    switch (msg) {
        case WM_CREATE: {
            g_wdlg.hwnd = hwnd;
            g_wdlg.font = CreateFontW(-14, 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE,
                                      DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS,
                                      CLEARTYPE_QUALITY, DEFAULT_PITCH | FF_SWISS, L"Segoe UI");
            auto make = [&](const wchar_t* cls, const wchar_t* text, DWORD style,
                            int x, int y, int w, int h, int id) -> HWND {
                HWND c = CreateWindowExW(
                    0, cls, text, WS_CHILD | WS_VISIBLE | style,
                    x, y, w, h, hwnd, reinterpret_cast<HMENU>(static_cast<INT_PTR>(id)),
                    GetModuleHandleW(nullptr), nullptr);
                SendMessageW(c, WM_SETFONT, reinterpret_cast<WPARAM>(g_wdlg.font), TRUE);
                return c;
            };

            make(L"STATIC", L"Chọn 1, 2, 3 hoặc nhiều cửa sổ cần quay (click để bật/tắt):",
                 0, 14, 12, 430, 20, 0);

            g_wdlg.listBox = make(L"LISTBOX", L"",
                                  WS_BORDER | WS_VSCROLL | LBS_MULTIPLESEL | LBS_NOINTEGRALHEIGHT,
                                  14, 36, 432, 230, ID_WDLG_LIST);

            make(L"BUTTON", L"Làm mới", BS_PUSHBUTTON, 14, 276, 86, 28, ID_WDLG_REFRESH);
            make(L"BUTTON", L"Chọn hết", BS_PUSHBUTTON, 106, 276, 86, 28, ID_WDLG_ALL);
            make(L"BUTTON", L"Bỏ chọn", BS_PUSHBUTTON, 198, 276, 86, 28, ID_WDLG_NONE);

            make(L"BUTTON", L"Hủy", BS_PUSHBUTTON, 294, 276, 72, 28, ID_WDLG_CANCEL);
            make(L"BUTTON", L"OK", BS_DEFPUSHBUTTON, 372, 276, 74, 28, ID_WDLG_OK);

            PopulateWindowList();
            return 0;
        }

        case WM_COMMAND: {
            int id = LOWORD(wParam);
            if (id == ID_WDLG_REFRESH) {
                PopulateWindowList();
            } else if (id == ID_WDLG_ALL) {
                int count = static_cast<int>(SendMessageW(g_wdlg.listBox, LB_GETCOUNT, 0, 0));
                for (int i = 0; i < count; ++i) SendMessageW(g_wdlg.listBox, LB_SETSEL, TRUE, i);
            } else if (id == ID_WDLG_NONE) {
                int count = static_cast<int>(SendMessageW(g_wdlg.listBox, LB_GETCOUNT, 0, 0));
                for (int i = 0; i < count; ++i) SendMessageW(g_wdlg.listBox, LB_SETSEL, FALSE, i);
            } else if (id == ID_WDLG_OK) {
                std::vector<HWND> picked;
                int count = static_cast<int>(SendMessageW(g_wdlg.listBox, LB_GETCOUNT, 0, 0));
                for (int i = 0; i < count; ++i) {
                    if (SendMessageW(g_wdlg.listBox, LB_GETSEL, i, 0) > 0 &&
                        i < static_cast<int>(g_wdlg.items.size())) {
                        picked.push_back(g_wdlg.items[i].hwnd);
                    }
                }
                if (picked.empty()) {
                    MessageBoxW(hwnd, L"Bạn hãy chọn ít nhất 1 cửa sổ để quay.", L"LiteRec", MB_ICONINFORMATION);
                    return 0;
                }
                g_wdlg.selected = std::move(picked);
                g_wdlg.accepted = true;
                g_wdlg.done = true;
                DestroyWindow(hwnd);
            } else if (id == ID_WDLG_CANCEL) {
                g_wdlg.accepted = false;
                g_wdlg.done = true;
                DestroyWindow(hwnd);
            }
            return 0;
        }

        case WM_CLOSE:
            g_wdlg.accepted = false;
            g_wdlg.done = true;
            DestroyWindow(hwnd);
            return 0;

        case WM_DESTROY:
            if (g_wdlg.font) {
                DeleteObject(g_wdlg.font);
                g_wdlg.font = nullptr;
            }
            g_wdlg.done = true;
            return 0;
    }
    return DefWindowProcW(hwnd, msg, wParam, lParam);
}

bool PickWindowsDialog(HWND owner, std::vector<HWND>& inOutSelected) {
    static bool registered = false;
    const wchar_t* clsName = L"LiteRecWindowPickerDlg";
    HINSTANCE hInst = GetModuleHandleW(nullptr);

    if (!registered) {
        WNDCLASSEXW wc{};
        wc.cbSize = sizeof(wc);
        wc.lpfnWndProc = PickerDlgProc;
        wc.hInstance = hInst;
        wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
        wc.hbrBackground = CreateSolidBrush(RGB(245, 246, 248));
        wc.lpszClassName = clsName;
        RegisterClassExW(&wc);
        registered = true;
    }

    g_wdlg = PickerDlgState{};
    g_wdlg.owner = owner;
    g_wdlg.selected = inOutSelected;

    DWORD style = WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU;
    RECT rc{0, 0, 460, 318};
    AdjustWindowRect(&rc, style, FALSE);

    int x = CW_USEDEFAULT, y = CW_USEDEFAULT;
    if (owner) {
        RECT orc{};
        GetWindowRect(owner, &orc);
        x = orc.left + 20;
        y = orc.top + 20;
    }

    HWND hwnd = CreateWindowExW(
        WS_EX_DLGMODALFRAME, clsName, L"Chọn cửa sổ cần quay",
        style, x, y, rc.right - rc.left, rc.bottom - rc.top,
        owner, nullptr, hInst, nullptr);
    if (!hwnd) return false;

    if (owner) EnableWindow(owner, FALSE);
    ShowWindow(hwnd, SW_SHOW);
    UpdateWindow(hwnd);

    MSG msg{};
    while (!g_wdlg.done && GetMessageW(&msg, nullptr, 0, 0) > 0) {
        if (msg.message == WM_KEYDOWN && msg.wParam == VK_ESCAPE) {
            SendMessageW(hwnd, WM_CLOSE, 0, 0);
            continue;
        }
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }

    if (owner) {
        EnableWindow(owner, TRUE);
        SetForegroundWindow(owner);
    }

    if (g_wdlg.accepted) {
        inOutSelected = g_wdlg.selected;
        return true;
    }
    return false;
}

// ---------------- WindowCapture compositor ----------------

WindowCapture::~WindowCapture() {
    Shutdown();
}

bool WindowCapture::Initialize(const std::vector<HWND>& windows, int outWidth, int outHeight) {
    Shutdown();
    windows_.clear();
    for (HWND h : windows) {
        if (IsWindow(h)) windows_.push_back(h);
    }
    if (windows_.empty()) return false;

    outWidth_ = MakeEven(outWidth);
    outHeight_ = MakeEven(outHeight);

    HDC screenDc = GetDC(nullptr);
    if (!screenDc) return false;
    canvasDc_ = CreateCompatibleDC(screenDc);
    scratchDc_ = CreateCompatibleDC(screenDc);
    ReleaseDC(nullptr, screenDc);
    if (!canvasDc_ || !scratchDc_) {
        Shutdown();
        return false;
    }

    BITMAPINFO bmi{};
    bmi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
    bmi.bmiHeader.biWidth = outWidth_;
    bmi.bmiHeader.biHeight = -outHeight_; // top-down BGRA
    bmi.bmiHeader.biPlanes = 1;
    bmi.bmiHeader.biBitCount = 32;
    bmi.bmiHeader.biCompression = BI_RGB;

    void* bits = nullptr;
    canvasBmp_ = CreateDIBSection(canvasDc_, &bmi, DIB_RGB_COLORS, &bits, nullptr, 0);
    if (!canvasBmp_ || !bits) {
        Shutdown();
        return false;
    }
    canvasBits_ = static_cast<uint8_t*>(bits);
    oldCanvasBmp_ = SelectObject(canvasDc_, canvasBmp_);
    SetStretchBltMode(canvasDc_, HALFTONE);
    SetBrushOrgEx(canvasDc_, 0, 0, nullptr);
    return true;
}

bool WindowCapture::CaptureSingleWindowToCell(HWND hwnd, int cellX, int cellY, int cellW, int cellH) {
    if (!IsWindow(hwnd) || IsIconic(hwnd)) return false;

    RECT rc{};
    if (!GetWindowRect(hwnd, &rc)) return false;
    int winW = rc.right - rc.left;
    int winH = rc.bottom - rc.top;
    if (winW < 16 || winH < 16) return false;

    // Recreate scratch bitmap only when window size changes
    if (!scratchBmp_ || winW != scratchW_ || winH != scratchH_) {
        if (oldScratchBmp_) {
            SelectObject(scratchDc_, oldScratchBmp_);
            oldScratchBmp_ = nullptr;
        }
        if (scratchBmp_) {
            DeleteObject(scratchBmp_);
            scratchBmp_ = nullptr;
        }
        HDC screenDc = GetDC(nullptr);
        scratchBmp_ = CreateCompatibleBitmap(screenDc, winW, winH);
        ReleaseDC(nullptr, screenDc);
        if (!scratchBmp_) return false;
        oldScratchBmp_ = SelectObject(scratchDc_, scratchBmp_);
        scratchW_ = winW;
        scratchH_ = winH;
    }

    // PW_RENDERFULLCONTENT works even for Chrome/Edge/DWM hardware-accelerated windows & covered windows
    BOOL ok = PrintWindow(hwnd, scratchDc_, PW_RENDERFULLCONTENT);
    if (!ok) {
        ok = PrintWindow(hwnd, scratchDc_, 0);
    }
    if (!ok) {
        HDC winDc = GetWindowDC(hwnd);
        if (winDc) {
            ok = BitBlt(scratchDc_, 0, 0, winW, winH, winDc, 0, 0, SRCCOPY);
            ReleaseDC(hwnd, winDc);
        }
    }
    if (!ok) return false;

    // Fit aspect ratio cleanly inside cell
    double scaleX = static_cast<double>(cellW) / static_cast<double>(winW);
    double scaleY = static_cast<double>(cellH) / static_cast<double>(winH);
    double scale = std::min(scaleX, scaleY);
    int dstW = std::max(1, static_cast<int>(std::lround(winW * scale)));
    int dstH = std::max(1, static_cast<int>(std::lround(winH * scale)));
    int dstX = cellX + (cellW - dstW) / 2;
    int dstY = cellY + (cellH - dstH) / 2;

    StretchBlt(canvasDc_, dstX, dstY, dstW, dstH, scratchDc_, 0, 0, winW, winH, SRCCOPY);
    return true;
}

bool WindowCapture::CaptureFrame(uint8_t* dstBuffer, size_t dstStrideBytes) {
    if (!canvasDc_ || !canvasBits_) return false;

    // Clear canvas with clean dark background (#14161A)
    RECT full{0, 0, outWidth_, outHeight_};
    HBRUSH bg = CreateSolidBrush(RGB(20, 22, 26));
    FillRect(canvasDc_, &full, bg);
    DeleteObject(bg);

    // Filter alive windows (preserve order)
    std::vector<HWND> alive;
    alive.reserve(windows_.size());
    for (HWND h : windows_) {
        if (IsWindow(h)) alive.push_back(h);
    }

    const int n = static_cast<int>(alive.size());
    if (n > 0) {
        int cols = 1, rows = 1;
        if (n == 1) { cols = 1; rows = 1; }
        else if (n == 2) { cols = 2; rows = 1; }
        else if (n <= 4) { cols = 2; rows = 2; }
        else if (n <= 6) { cols = 3; rows = 2; }
        else {
            cols = static_cast<int>(std::ceil(std::sqrt(static_cast<double>(n))));
            rows = (n + cols - 1) / cols;
        }

        const int gap = (n == 1) ? 0 : 4;
        const int cellW = (outWidth_ - gap * (cols + 1)) / cols;
        const int cellH = (outHeight_ - gap * (rows + 1)) / rows;

        for (int i = 0; i < n; ++i) {
            int r = i / cols;
            int c = i % cols;
            int cx = gap + c * (cellW + gap);
            int cy = gap + r * (cellH + gap);
            CaptureSingleWindowToCell(alive[i], cx, cy, cellW, cellH);
        }
    }

    const size_t rowBytes = static_cast<size_t>(outWidth_) * 4;
    if (dstStrideBytes == rowBytes) {
        std::memcpy(dstBuffer, canvasBits_, rowBytes * static_cast<size_t>(outHeight_));
    } else {
        for (int y = 0; y < outHeight_; ++y) {
            std::memcpy(dstBuffer + y * dstStrideBytes, canvasBits_ + y * rowBytes, rowBytes);
        }
    }
    return true;
}

void WindowCapture::Shutdown() {
    if (scratchDc_) {
        if (oldScratchBmp_) {
            SelectObject(scratchDc_, oldScratchBmp_);
            oldScratchBmp_ = nullptr;
        }
        if (scratchBmp_) {
            DeleteObject(scratchBmp_);
            scratchBmp_ = nullptr;
        }
        DeleteDC(scratchDc_);
        scratchDc_ = nullptr;
    }
    scratchW_ = scratchH_ = 0;

    if (canvasDc_) {
        if (oldCanvasBmp_) {
            SelectObject(canvasDc_, oldCanvasBmp_);
            oldCanvasBmp_ = nullptr;
        }
        if (canvasBmp_) {
            DeleteObject(canvasBmp_);
            canvasBmp_ = nullptr;
        }
        DeleteDC(canvasDc_);
        canvasDc_ = nullptr;
    }
    canvasBits_ = nullptr;
    windows_.clear();
}

} // namespace lr
