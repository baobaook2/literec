#include "region_picker.h"

#include <algorithm>

namespace lr {

struct PickerState {
    bool dragging = false;
    bool selected = false;
    bool done = false;
    POINT start{};
    POINT current{};
    RECT result{};
};

static PickerState g_picker;

static LRESULT CALLBACK PickerWndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    switch (msg) {
        case WM_LBUTTONDOWN:
            g_picker.dragging = true;
            GetCursorPos(&g_picker.start);
            g_picker.current = g_picker.start;
            SetCapture(hwnd);
            InvalidateRect(hwnd, nullptr, FALSE);
            return 0;

        case WM_MOUSEMOVE:
            if (g_picker.dragging) {
                GetCursorPos(&g_picker.current);
                InvalidateRect(hwnd, nullptr, FALSE);
            }
            return 0;

        case WM_LBUTTONUP:
            if (g_picker.dragging) {
                g_picker.dragging = false;
                ReleaseCapture();
                GetCursorPos(&g_picker.current);
                LONG l = std::min(g_picker.start.x, g_picker.current.x);
                LONG t = std::min(g_picker.start.y, g_picker.current.y);
                LONG r = std::max(g_picker.start.x, g_picker.current.x);
                LONG b = std::max(g_picker.start.y, g_picker.current.y);
                if ((r - l) >= 16 && (b - t) >= 16) {
                    g_picker.result = {l, t, r, b};
                    g_picker.selected = true;
                }
                g_picker.done = true;
                DestroyWindow(hwnd);
            }
            return 0;

        case WM_KEYDOWN:
            if (wParam == VK_ESCAPE) {
                g_picker.selected = false;
                g_picker.done = true;
                DestroyWindow(hwnd);
            }
            return 0;

        case WM_PAINT: {
            PAINTSTRUCT ps{};
            HDC hdc = BeginPaint(hwnd, &ps);
            RECT rc{};
            GetClientRect(hwnd, &rc);

            HBRUSH bg = CreateSolidBrush(RGB(15, 18, 24));
            FillRect(hdc, &rc, bg);
            DeleteObject(bg);

            if (g_picker.dragging) {
                POINT p1 = g_picker.start;
                POINT p2 = g_picker.current;
                ScreenToClient(hwnd, &p1);
                ScreenToClient(hwnd, &p2);
                RECT sel{std::min(p1.x, p2.x), std::min(p1.y, p2.y),
                         std::max(p1.x, p2.x), std::max(p1.y, p2.y)};

                HBRUSH clearBr = CreateSolidBrush(RGB(60, 120, 220));
                FillRect(hdc, &sel, clearBr);
                DeleteObject(clearBr);

                HPEN pen = CreatePen(PS_SOLID, 2, RGB(88, 166, 255));
                HGDIOBJ oldPen = SelectObject(hdc, pen);
                HGDIOBJ oldBr = SelectObject(hdc, GetStockObject(NULL_BRUSH));
                Rectangle(hdc, sel.left, sel.top, sel.right, sel.bottom);
                SelectObject(hdc, oldBr);
                SelectObject(hdc, oldPen);
                DeleteObject(pen);
            }

            EndPaint(hwnd, &ps);
            return 0;
        }
        case WM_DESTROY:
            g_picker.done = true;
            return 0;
    }
    return DefWindowProcW(hwnd, msg, wParam, lParam);
}

bool PickScreenRegion(HWND owner, RECT& outRect) {
    static bool registered = false;
    HINSTANCE hInst = GetModuleHandleW(nullptr);
    const wchar_t* clsName = L"LiteRecRegionPicker";

    if (!registered) {
        WNDCLASSEXW wc{};
        wc.cbSize = sizeof(wc);
        wc.lpfnWndProc = PickerWndProc;
        wc.hInstance = hInst;
        wc.hCursor = LoadCursorW(nullptr, IDC_CROSS);
        wc.lpszClassName = clsName;
        RegisterClassExW(&wc);
        registered = true;
    }

    g_picker = PickerState{};

    int vx = GetSystemMetrics(SM_XVIRTUALSCREEN);
    int vy = GetSystemMetrics(SM_YVIRTUALSCREEN);
    int vw = GetSystemMetrics(SM_CXVIRTUALSCREEN);
    int vh = GetSystemMetrics(SM_CYVIRTUALSCREEN);

    if (owner) ShowWindow(owner, SW_HIDE);
    Sleep(120);

    HWND hwnd = CreateWindowExW(
        WS_EX_TOPMOST | WS_EX_LAYERED | WS_EX_TOOLWINDOW,
        clsName, L"", WS_POPUP,
        vx, vy, vw, vh,
        nullptr, nullptr, hInst, nullptr);

    if (!hwnd) {
        if (owner) ShowWindow(owner, SW_SHOW);
        return false;
    }

    SetLayeredWindowAttributes(hwnd, 0, 110, LWA_ALPHA);
    ShowWindow(hwnd, SW_SHOW);
    UpdateWindow(hwnd);

    MSG msg{};
    while (!g_picker.done && GetMessageW(&msg, nullptr, 0, 0) > 0) {
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }

    if (owner) {
        ShowWindow(owner, SW_SHOW);
        SetForegroundWindow(owner);
    }

    if (g_picker.selected) {
        outRect = g_picker.result;
        return true;
    }
    return false;
}

} // namespace lr
