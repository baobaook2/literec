#include "main_window.h"

#include <commctrl.h>
#include <mfapi.h>

int WINAPI wWinMain(HINSTANCE hInstance, HINSTANCE, PWSTR, int nCmdShow) {
    // Enable Per-Monitor DPI awareness so DXGI capture coordinates match physical pixels
    SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);

    // Single-instance guard
    HANDLE mutex = CreateMutexW(nullptr, TRUE, L"LiteRec_SingleInstance_Mutex");
    if (mutex && GetLastError() == ERROR_ALREADY_EXISTS) {
        CloseHandle(mutex);
        return 0;
    }

    HRESULT coHr = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    if (FAILED(coHr)) {
        if (mutex) CloseHandle(mutex);
        return 1;
    }

    HRESULT mfHr = MFStartup(MF_VERSION);
    if (FAILED(mfHr)) {
        CoUninitialize();
        if (mutex) CloseHandle(mutex);
        return 1;
    }

    INITCOMMONCONTROLSEX icc{sizeof(icc), ICC_STANDARD_CLASSES};
    InitCommonControlsEx(&icc);

    int exitCode = 0;
    {
        lr::MainWindow window;
        if (window.Create(hInstance, nCmdShow)) {
            exitCode = window.RunMessageLoop();
        } else {
            exitCode = 1;
        }
    }

    MFShutdown();
    CoUninitialize();
    if (mutex) CloseHandle(mutex);
    return exitCode;
}
