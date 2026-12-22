#pragma once

#include <windows.h>
#include <string>

namespace lr {

enum class ResolutionPreset : int {
    Native = 0,
    P1080 = 1,
    P720 = 2,
    P480 = 3,
    Custom = 4
};

enum class CaptureMode : int {
    FullScreen = 0,
    Region = 1,
    Windows = 2
};

struct AppConfig {
    ResolutionPreset resolutionPreset = ResolutionPreset::Native;
    int customWidth = 1280;
    int customHeight = 720;
    int fps = 30;
    int monitorIndex = 0;
    CaptureMode captureMode = CaptureMode::FullScreen;
    bool useRegion = false;
    RECT regionRect{};
    bool recordSystemAudio = true;
    bool recordMic = false;
    bool minimizeToTrayOnRecord = false;
    std::wstring outputDir;

    void Load();
    void Save() const;
    static std::wstring GetIniPath();
};

} // namespace lr
