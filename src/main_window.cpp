#include <algorithm>
#include "main_window.h"
#include "region_picker.h"
#include "window_capture.h"

#include <commctrl.h>
#include <shobjidl.h>

namespace lr {

enum ControlId : int {
    ID_BTN_RECORD = 101,
    ID_BTN_PAUSE = 102,
    ID_CMB_RES = 103,
    ID_EDT_W = 104,
    ID_EDT_H = 105,
    ID_CMB_FPS = 106,
    ID_CMB_MODE = 107,
    ID_CMB_MONITOR = 108,
    ID_BTN_PICK_TARGET = 109,
    ID_CHK_SYSAUDIO = 110,
    ID_CHK_MIC = 111,
    ID_CHK_TRAY = 112,
    ID_EDT_OUTDIR = 113,
    ID_BTN_BROWSE = 114,

    ID_TIMER_STATS = 201,
    ID_HOTKEY_REC = 301,
    ID_HOTKEY_PAUSE = 302,

    WM_TRAYICON = WM_APP + 10,
    ID_TRAY_SHOW = 401,
    ID_TRAY_REC = 402,
    ID_TRAY_PAUSE = 403,
    ID_TRAY_EXIT = 404
};

MainWindow::~MainWindow() {
    RemoveTrayIcon();
    if (font_) DeleteObject(font_);
    if (fontBold_) DeleteObject(fontBold_);
}

bool MainWindow::Create(HINSTANCE hInst, int nCmdShow) {
    hInst_ = hInst;
    config_.Load();
    monitors_ = DxgiCapture::EnumerateMonitors();

    const wchar_t* clsName = L"LiteRecMainWindow";
    WNDCLASSEXW wc{};
    wc.cbSize = sizeof(wc);
    wc.lpfnWndProc = MainWindow::WndProc;
    wc.hInstance = hInst;
    wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    wc.hbrBackground = CreateSolidBrush(RGB(245, 246, 248));
    wc.hIcon = LoadIconW(nullptr, IDI_APPLICATION);
    wc.lpszClassName = clsName;
    if (!RegisterClassExW(&wc)) return false;

    DWORD style = WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU | WS_MINIMIZEBOX;
    RECT rc{0, 0, 460, 385};
    AdjustWindowRect(&rc, style, FALSE);

    hwnd_ = CreateWindowExW(
        0, clsName, L"LiteRec - Quay màn hình siêu nhẹ",
        style, CW_USEDEFAULT, CW_USEDEFAULT,
        rc.right - rc.left, rc.bottom - rc.top,
        nullptr, nullptr, hInst, this);
    if (!hwnd_) return false;

    RegisterHotKey(hwnd_, ID_HOTKEY_REC, 0, VK_F9);
    RegisterHotKey(hwnd_, ID_HOTKEY_PAUSE, 0, VK_F10);

    ShowWindow(hwnd_, nCmdShow);
    UpdateWindow(hwnd_);
    return true;
}

int MainWindow::RunMessageLoop() {
    MSG msg{};
    while (GetMessageW(&msg, nullptr, 0, 0) > 0) {
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }
    return static_cast<int>(msg.wParam);
}

LRESULT CALLBACK MainWindow::WndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    MainWindow* self = nullptr;
    if (msg == WM_NCCREATE) {
        auto* cs = reinterpret_cast<CREATESTRUCTW*>(lParam);
        self = static_cast<MainWindow*>(cs->lpCreateParams);
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(self));
        self->hwnd_ = hwnd;
    } else {
        self = reinterpret_cast<MainWindow*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    }
    if (self) return self->HandleMessage(msg, wParam, lParam);
    return DefWindowProcW(hwnd, msg, wParam, lParam);
}

void MainWindow::CreateControls() {
    font_ = CreateFontW(-14, 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE,
                        DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS,
                        CLEARTYPE_QUALITY, DEFAULT_PITCH | FF_SWISS, L"Segoe UI");
    fontBold_ = CreateFontW(-15, 0, 0, 0, FW_SEMIBOLD, FALSE, FALSE, FALSE,
                            DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS,
                            CLEARTYPE_QUALITY, DEFAULT_PITCH | FF_SWISS, L"Segoe UI");

    auto make = [&](const wchar_t* cls, const wchar_t* text, DWORD style,
                    int x, int y, int w, int h, int id, bool bold = false) -> HWND {
        HWND ctl = CreateWindowExW(
            0, cls, text, WS_CHILD | WS_VISIBLE | style,
            x, y, w, h, hwnd_, reinterpret_cast<HMENU>(static_cast<INT_PTR>(id)), hInst_, nullptr);
        SendMessageW(ctl, WM_SETFONT, reinterpret_cast<WPARAM>(bold ? fontBold_ : font_), TRUE);
        return ctl;
    };

    lblStatus_ = make(L"STATIC", L"Sẵn sàng  |  F9: Quay/Dừng  |  F10: Tạm dừng", 0, 16, 12, 428, 22, 0, true);
    lblStats_ = make(L"STATIC", L"00:00:00   •   0 KB", 0, 16, 36, 428, 20, 0);

    btnRecord_ = make(L"BUTTON", L"Bắt đầu quay (F9)", BS_PUSHBUTTON, 16, 64, 210, 36, ID_BTN_RECORD, true);
    btnPause_ = make(L"BUTTON", L"Tạm dừng (F10)", BS_PUSHBUTTON, 234, 64, 210, 36, ID_BTN_PAUSE);

    make(L"STATIC", L"Độ phân giải:", 0, 16, 118, 100, 20, 0);
    cmbRes_ = make(L"COMBOBOX", L"", CBS_DROPDOWNLIST | WS_VSCROLL, 120, 114, 175, 160, ID_CMB_RES);
    SendMessageW(cmbRes_, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(L"Gốc (Native)"));
    SendMessageW(cmbRes_, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(L"1080p (FHD)"));
    SendMessageW(cmbRes_, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(L"720p (HD)"));
    SendMessageW(cmbRes_, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(L"480p (SD)"));
    SendMessageW(cmbRes_, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(L"Tùy chỉnh"));

    edtW_ = make(L"EDIT", L"1280", WS_BORDER | ES_NUMBER, 304, 114, 60, 24, ID_EDT_W);
    make(L"STATIC", L"×", SS_CENTER, 366, 117, 16, 20, 0);
    edtH_ = make(L"EDIT", L"720", WS_BORDER | ES_NUMBER, 384, 114, 60, 24, ID_EDT_H);

    make(L"STATIC", L"FPS:", 0, 16, 152, 100, 20, 0);
    cmbFps_ = make(L"COMBOBOX", L"", CBS_DROPDOWN | WS_VSCROLL, 120, 148, 100, 140, ID_CMB_FPS);
    const wchar_t* fpsList[] = {L"15", L"24", L"30", L"60"};
    for (auto* f : fpsList) SendMessageW(cmbFps_, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(f));

    make(L"STATIC", L"Chế độ quay:", 0, 16, 186, 100, 20, 0);
    cmbMode_ = make(L"COMBOBOX", L"", CBS_DROPDOWNLIST | WS_VSCROLL, 120, 182, 194, 120, ID_CMB_MODE);
    SendMessageW(cmbMode_, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(L"Toàn màn hình"));
    SendMessageW(cmbMode_, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(L"Vùng chọn"));
    SendMessageW(cmbMode_, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(L"Cửa sổ (1, 2, 3...)"));
    btnPickTarget_ = make(L"BUTTON", L"Chọn cửa sổ...", BS_PUSHBUTTON, 322, 181, 122, 26, ID_BTN_PICK_TARGET);

    make(L"STATIC", L"Màn hình:", 0, 16, 220, 100, 20, 0);
    cmbMonitor_ = make(L"COMBOBOX", L"", CBS_DROPDOWNLIST | WS_VSCROLL, 120, 216, 324, 140, ID_CMB_MONITOR);
    for (const auto& m : monitors_) {
        SendMessageW(cmbMonitor_, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(m.name.c_str()));
    }

    chkSysAudio_ = make(L"BUTTON", L"Âm thanh hệ thống (Loopback)", BS_AUTOCHECKBOX, 16, 252, 230, 22, ID_CHK_SYSAUDIO);
    chkMic_ = make(L"BUTTON", L"Microphone", BS_AUTOCHECKBOX, 256, 252, 160, 22, ID_CHK_MIC);
    chkTray_ = make(L"BUTTON", L"Thu nhỏ xuống khay hệ thống khi quay", BS_AUTOCHECKBOX, 16, 278, 320, 22, ID_CHK_TRAY);

    make(L"STATIC", L"Thư mục lưu:", 0, 16, 312, 100, 20, 0);
    edtOutDir_ = make(L"EDIT", L"", WS_BORDER | ES_AUTOHSCROLL | ES_READONLY, 16, 336, 344, 26, ID_EDT_OUTDIR);
    btnBrowse_ = make(L"BUTTON", L"Chọn...", BS_PUSHBUTTON, 368, 335, 76, 28, ID_BTN_BROWSE);
}

void MainWindow::ApplyConfigToUi() {
    SendMessageW(cmbRes_, CB_SETCURSEL, static_cast<WPARAM>(config_.resolutionPreset), 0);
    SetWindowTextW(edtW_, std::to_wstring(config_.customWidth).c_str());
    SetWindowTextW(edtH_, std::to_wstring(config_.customHeight).c_str());
    SetWindowTextW(cmbFps_, std::to_wstring(config_.fps).c_str());

    SendMessageW(cmbMode_, CB_SETCURSEL, static_cast<WPARAM>(config_.captureMode), 0);

    if (!monitors_.empty()) {
        int idx = config_.monitorIndex;
        if (idx < 0 || idx >= static_cast<int>(monitors_.size())) idx = 0;
        SendMessageW(cmbMonitor_, CB_SETCURSEL, idx, 0);
    }

    SendMessageW(chkSysAudio_, BM_SETCHECK, config_.recordSystemAudio ? BST_CHECKED : BST_UNCHECKED, 0);
    SendMessageW(chkMic_, BM_SETCHECK, config_.recordMic ? BST_CHECKED : BST_UNCHECKED, 0);
    SendMessageW(chkTray_, BM_SETCHECK, config_.minimizeToTrayOnRecord ? BST_CHECKED : BST_UNCHECKED, 0);
    SetWindowTextW(edtOutDir_, config_.outputDir.c_str());

    UpdateUiState();
}

void MainWindow::ReadUiToConfig() {
    int resIdx = static_cast<int>(SendMessageW(cmbRes_, CB_GETCURSEL, 0, 0));
    if (resIdx >= 0) config_.resolutionPreset = static_cast<ResolutionPreset>(resIdx);

    wchar_t buf[32]{};
    GetWindowTextW(edtW_, buf, 32);
    config_.customWidth = _wtoi(buf);
    if (config_.customWidth < 160) config_.customWidth = 1280;

    GetWindowTextW(edtH_, buf, 32);
    config_.customHeight = _wtoi(buf);
    if (config_.customHeight < 120) config_.customHeight = 720;

    GetWindowTextW(cmbFps_, buf, 32);
    config_.fps = _wtoi(buf);
    if (config_.fps < 1) config_.fps = 30;
    if (config_.fps > 120) config_.fps = 60;

    int modeIdx = static_cast<int>(SendMessageW(cmbMode_, CB_GETCURSEL, 0, 0));
    if (modeIdx >= 0) config_.captureMode = static_cast<CaptureMode>(modeIdx);
    config_.useRegion = (config_.captureMode == CaptureMode::Region);

    int monIdx = static_cast<int>(SendMessageW(cmbMonitor_, CB_GETCURSEL, 0, 0));
    config_.monitorIndex = (monIdx >= 0) ? monIdx : 0;

    config_.recordSystemAudio = SendMessageW(chkSysAudio_, BM_GETCHECK, 0, 0) == BST_CHECKED;
    config_.recordMic = SendMessageW(chkMic_, BM_GETCHECK, 0, 0) == BST_CHECKED;
    config_.minimizeToTrayOnRecord = SendMessageW(chkTray_, BM_GETCHECK, 0, 0) == BST_CHECKED;
}

void MainWindow::UpdateUiState() {
    const bool rec = recorder_.IsRecording();
    const bool customRes = (static_cast<ResolutionPreset>(
        SendMessageW(cmbRes_, CB_GETCURSEL, 0, 0)) == ResolutionPreset::Custom);
    const auto mode = static_cast<CaptureMode>(SendMessageW(cmbMode_, CB_GETCURSEL, 0, 0));

    SetWindowTextW(btnRecord_, rec ? L"Dừng quay (F9)" : L"Bắt đầu quay (F9)");
    SetWindowTextW(btnPause_, recorder_.IsPaused() ? L"Tiếp tục (F10)" : L"Tạm dừng (F10)");
    EnableWindow(btnPause_, rec);

    EnableWindow(cmbRes_, !rec);
    EnableWindow(edtW_, !rec && customRes);
    EnableWindow(edtH_, !rec && customRes);
    EnableWindow(cmbFps_, !rec);
    EnableWindow(cmbMode_, !rec);
    EnableWindow(cmbMonitor_, !rec && mode != CaptureMode::Windows);

    if (mode == CaptureMode::Region) {
        if (config_.regionRect.right > config_.regionRect.left) {
            wchar_t b[64]{};
            swprintf_s(b, L"Vùng %ld×%ld",
                       config_.regionRect.right - config_.regionRect.left,
                       config_.regionRect.bottom - config_.regionRect.top);
            SetWindowTextW(btnPickTarget_, b);
        } else {
            SetWindowTextW(btnPickTarget_, L"Chọn vùng...");
        }
        EnableWindow(btnPickTarget_, !rec);
    } else if (mode == CaptureMode::Windows) {
        // Prune closed windows from counter
        selectedWindows_.erase(
            std::remove_if(selectedWindows_.begin(), selectedWindows_.end(),
                           [](HWND h) { return !IsWindow(h); }),
            selectedWindows_.end());
        if (!selectedWindows_.empty()) {
            wchar_t b[64]{};
            swprintf_s(b, L"Đã chọn %zu cửa sổ", selectedWindows_.size());
            SetWindowTextW(btnPickTarget_, b);
        } else {
            SetWindowTextW(btnPickTarget_, L"Chọn cửa sổ...");
        }
        EnableWindow(btnPickTarget_, !rec);
    } else {
        SetWindowTextW(btnPickTarget_, L"—");
        EnableWindow(btnPickTarget_, FALSE);
    }

    EnableWindow(chkSysAudio_, !rec);
    EnableWindow(chkMic_, !rec);
    EnableWindow(btnBrowse_, !rec);
}

void MainWindow::UpdateStatusLabel() {
    if (!recorder_.IsRecording()) {
        SetWindowTextW(lblStatus_, L"Sẵn sàng  |  F9: Quay/Dừng  |  F10: Tạm dừng");
        return;
    }
    SetWindowTextW(lblStatus_, recorder_.IsPaused() ? L"Đang tạm dừng..." : L"● Đang quay...");
    std::wstring stats = FormatDuration(recorder_.GetElapsedSeconds()) +
                         L"   •   " + FormatBytes(recorder_.GetCurrentFileSize());
    SetWindowTextW(lblStats_, stats.c_str());
}

void MainWindow::StartOrStopRecording() {
    if (recorder_.IsRecording()) {
        KillTimer(hwnd_, ID_TIMER_STATS);
        recorder_.Stop();
        RestoreFromTray();
        UpdateUiState();
        std::wstring done = L"Đã lưu: " + recorder_.GetCurrentFilePath();
        SetWindowTextW(lblStatus_, L"Hoàn tất — đã lưu video MP4");
        SetWindowTextW(lblStats_, done.c_str());
        return;
    }

    ReadUiToConfig();
    config_.Save();

    if (monitors_.empty()) {
        monitors_ = DxgiCapture::EnumerateMonitors();
        if (monitors_.empty()) {
            MessageBoxW(hwnd_, L"Không tìm thấy màn hình nào để quay.", L"LiteRec", MB_ICONERROR);
            return;
        }
    }

    int idx = config_.monitorIndex;
    if (idx < 0 || idx >= static_cast<int>(monitors_.size())) idx = 0;

    std::wstring err;
    if (!recorder_.Start(config_, monitors_[idx], selectedWindows_, err)) {
        MessageBoxW(hwnd_, err.c_str(), L"LiteRec - Lỗi", MB_ICONERROR);
        return;
    }

    UpdateUiState();
    UpdateStatusLabel();
    SetTimer(hwnd_, ID_TIMER_STATS, 250, nullptr);

    if (config_.minimizeToTrayOnRecord) {
        AddTrayIcon();
        ShowWindow(hwnd_, SW_HIDE);
    }
}

void MainWindow::TogglePause() {
    if (!recorder_.IsRecording()) return;
    recorder_.TogglePause();
    UpdateUiState();
    UpdateStatusLabel();
}

void MainWindow::ChooseOutputFolder() {
    ComPtr<IFileOpenDialog> dlg;
    if (FAILED(CoCreateInstance(CLSID_FileOpenDialog, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&dlg)))) {
        return;
    }
    DWORD options = 0;
    dlg->GetOptions(&options);
    dlg->SetOptions(options | FOS_PICKFOLDERS | FOS_FORCEFILESYSTEM);
    dlg->SetTitle(L"Chọn thư mục lưu video");

    if (SUCCEEDED(dlg->Show(hwnd_))) {
        ComPtr<IShellItem> item;
        if (SUCCEEDED(dlg->GetResult(&item))) {
            PWSTR path = nullptr;
            if (SUCCEEDED(item->GetDisplayName(SIGDN_FILESYSPATH, &path)) && path) {
                config_.outputDir = path;
                SetWindowTextW(edtOutDir_, config_.outputDir.c_str());
                CoTaskMemFree(path);
                config_.Save();
            }
        }
    }
}

void MainWindow::ChooseRegion() {
    RECT sel{};
    if (PickScreenRegion(hwnd_, sel)) {
        config_.useRegion = true;
        config_.regionRect = sel;
        config_.Save();
    }
    UpdateUiState();
}

void MainWindow::ChooseWindows() {
    PickWindowsDialog(hwnd_, selectedWindows_);
    UpdateUiState();
}

void MainWindow::AddTrayIcon() {
    if (trayAdded_) return;
    nid_ = {};
    nid_.cbSize = sizeof(nid_);
    nid_.hWnd = hwnd_;
    nid_.uID = 1;
    nid_.uFlags = NIF_ICON | NIF_MESSAGE | NIF_TIP;
    nid_.uCallbackMessage = WM_TRAYICON;
    nid_.hIcon = LoadIconW(nullptr, IDI_APPLICATION);
    wcscpy_s(nid_.szTip, L"LiteRec - Đang quay màn hình (F9 dừng)");
    Shell_NotifyIconW(NIM_ADD, &nid_);
    trayAdded_ = true;
}

void MainWindow::RemoveTrayIcon() {
    if (!trayAdded_) return;
    Shell_NotifyIconW(NIM_DELETE, &nid_);
    trayAdded_ = false;
}

void MainWindow::RestoreFromTray() {
    RemoveTrayIcon();
    ShowWindow(hwnd_, SW_SHOW);
    SetForegroundWindow(hwnd_);
}

void MainWindow::ShowTrayMenu() {
    HMENU menu = CreatePopupMenu();
    AppendMenuW(menu, MF_STRING, ID_TRAY_SHOW, L"Hiện cửa sổ");
    AppendMenuW(menu, MF_STRING, ID_TRAY_REC, recorder_.IsRecording() ? L"Dừng quay (F9)" : L"Bắt đầu quay (F9)");
    if (recorder_.IsRecording()) {
        AppendMenuW(menu, MF_STRING, ID_TRAY_PAUSE, recorder_.IsPaused() ? L"Tiếp tục (F10)" : L"Tạm dừng (F10)");
    }
    AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
    AppendMenuW(menu, MF_STRING, ID_TRAY_EXIT, L"Thoát");

    POINT pt{};
    GetCursorPos(&pt);
    SetForegroundWindow(hwnd_);
    TrackPopupMenu(menu, TPM_RIGHTBUTTON, pt.x, pt.y, 0, hwnd_, nullptr);
    DestroyMenu(menu);
}

LRESULT MainWindow::HandleMessage(UINT msg, WPARAM wParam, LPARAM lParam) {
    switch (msg) {
        case WM_CREATE:
            CreateControls();
            ApplyConfigToUi();
            return 0;

        case WM_COMMAND: {
            int id = LOWORD(wParam);
            int code = HIWORD(wParam);
            if (id == ID_BTN_RECORD || id == ID_TRAY_REC) StartOrStopRecording();
            else if (id == ID_BTN_PAUSE || id == ID_TRAY_PAUSE) TogglePause();
            else if (id == ID_BTN_BROWSE) ChooseOutputFolder();
            else if (id == ID_BTN_PICK_TARGET) {
                auto mode = static_cast<CaptureMode>(SendMessageW(cmbMode_, CB_GETCURSEL, 0, 0));
                if (mode == CaptureMode::Region) ChooseRegion();
                else if (mode == CaptureMode::Windows) ChooseWindows();
            }
            else if ((id == ID_CMB_RES || id == ID_CMB_MODE) && code == CBN_SELCHANGE) UpdateUiState();
            else if (id == ID_TRAY_SHOW) RestoreFromTray();
            else if (id == ID_TRAY_EXIT) DestroyWindow(hwnd_);
            return 0;
        }

        case WM_HOTKEY:
            if (wParam == ID_HOTKEY_REC) StartOrStopRecording();
            else if (wParam == ID_HOTKEY_PAUSE) TogglePause();
            return 0;

        case WM_TIMER:
            if (wParam == ID_TIMER_STATS) UpdateStatusLabel();
            return 0;

        case WM_TRAYICON:
            if (lParam == WM_RBUTTONUP) ShowTrayMenu();
            else if (lParam == WM_LBUTTONDBLCLK) RestoreFromTray();
            return 0;

        case WM_SIZE:
            if (wParam == SIZE_MINIMIZED && recorder_.IsRecording()) {
                AddTrayIcon();
                ShowWindow(hwnd_, SW_HIDE);
            }
            return 0;

        case WM_CLOSE:
            ReadUiToConfig();
            config_.Save();
            if (recorder_.IsRecording()) {
                recorder_.Stop();
            }
            DestroyWindow(hwnd_);
            return 0;

        case WM_DESTROY:
            KillTimer(hwnd_, ID_TIMER_STATS);
            UnregisterHotKey(hwnd_, ID_HOTKEY_REC);
            UnregisterHotKey(hwnd_, ID_HOTKEY_PAUSE);
            RemoveTrayIcon();
            PostQuitMessage(0);
            return 0;
    }
    return DefWindowProcW(hwnd_, msg, wParam, lParam);
}

} // namespace lr
