#pragma once

#include "common.h"
#include "config.h"
#include "recorder.h"

#include <shellapi.h>
#include <vector>

namespace lr {

class MainWindow {
public:
    MainWindow() = default;
    ~MainWindow();

    bool Create(HINSTANCE hInst, int nCmdShow);
    int RunMessageLoop();

private:
    static LRESULT CALLBACK WndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam);
    LRESULT HandleMessage(UINT msg, WPARAM wParam, LPARAM lParam);

    void CreateControls();
    void ApplyConfigToUi();
    void ReadUiToConfig();
    void UpdateUiState();
    void StartOrStopRecording();
    void TogglePause();
    void ChooseOutputFolder();
    void ChooseRegion();
    void UpdateStatusLabel();
    void AddTrayIcon();
    void RemoveTrayIcon();
    void ShowTrayMenu();
    void RestoreFromTray();

    HINSTANCE hInst_ = nullptr;
    HWND hwnd_ = nullptr;
    HFONT font_ = nullptr;
    HFONT fontBold_ = nullptr;

    // Controls
    HWND lblStatus_ = nullptr;
    HWND lblStats_ = nullptr;
    HWND btnRecord_ = nullptr;
    HWND btnPause_ = nullptr;
    HWND cmbRes_ = nullptr;
    HWND edtW_ = nullptr;
    HWND edtH_ = nullptr;
    HWND cmbFps_ = nullptr;
    HWND cmbMonitor_ = nullptr;
    HWND btnRegion_ = nullptr;
    HWND chkSysAudio_ = nullptr;
    HWND chkMic_ = nullptr;
    HWND chkTray_ = nullptr;
    HWND edtOutDir_ = nullptr;
    HWND btnBrowse_ = nullptr;

    NOTIFYICONDATAW nid_{};
    bool trayAdded_ = false;

    AppConfig config_;
    std::vector<MonitorInfo> monitors_;
    Recorder recorder_;
};

} // namespace lr
