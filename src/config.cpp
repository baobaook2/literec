#include "config.h"
#include "common.h"

#include <shlobj.h>

namespace lr {

static std::wstring DefaultVideosDir() {
    PWSTR path = nullptr;
    if (SUCCEEDED(SHGetKnownFolderPath(FOLDERID_Videos, 0, nullptr, &path)) && path) {
        std::wstring result(path);
        CoTaskMemFree(path);
        return result;
    }
    return GetExeDirectory();
}

std::wstring AppConfig::GetIniPath() {
    return GetExeDirectory() + L"\\LiteRec.ini";
}

void AppConfig::Load() {
    const std::wstring ini = GetIniPath();
    resolutionPreset = static_cast<ResolutionPreset>(
        GetPrivateProfileIntW(L"Video", L"ResolutionPreset", 0, ini.c_str()));
    customWidth = GetPrivateProfileIntW(L"Video", L"CustomWidth", 1280, ini.c_str());
    customHeight = GetPrivateProfileIntW(L"Video", L"CustomHeight", 720, ini.c_str());
    fps = GetPrivateProfileIntW(L"Video", L"FPS", 30, ini.c_str());
    if (fps < 1) fps = 15;
    if (fps > 120) fps = 60;

    monitorIndex = GetPrivateProfileIntW(L"Capture", L"MonitorIndex", 0, ini.c_str());
    useRegion = GetPrivateProfileIntW(L"Capture", L"UseRegion", 0, ini.c_str()) != 0;
    regionRect.left = GetPrivateProfileIntW(L"Capture", L"RegionLeft", 0, ini.c_str());
    regionRect.top = GetPrivateProfileIntW(L"Capture", L"RegionTop", 0, ini.c_str());
    regionRect.right = GetPrivateProfileIntW(L"Capture", L"RegionRight", 0, ini.c_str());
    regionRect.bottom = GetPrivateProfileIntW(L"Capture", L"RegionBottom", 0, ini.c_str());

    recordSystemAudio = GetPrivateProfileIntW(L"Audio", L"SystemAudio", 1, ini.c_str()) != 0;
    recordMic = GetPrivateProfileIntW(L"Audio", L"Microphone", 0, ini.c_str()) != 0;
    minimizeToTrayOnRecord = GetPrivateProfileIntW(L"App", L"MinimizeToTray", 0, ini.c_str()) != 0;

    wchar_t dirBuf[MAX_PATH]{};
    GetPrivateProfileStringW(L"App", L"OutputDir", L"", dirBuf, MAX_PATH, ini.c_str());
    outputDir = dirBuf;
    while (!outputDir.empty() && (outputDir.back() == L' ' || outputDir.back() == L'\t' ||
           outputDir.back() == L'\r' || outputDir.back() == L'\n' || outputDir.back() == L'"')) {
        outputDir.pop_back();
    }
    while (!outputDir.empty() && (outputDir.front() == L' ' || outputDir.front() == L'"')) {
        outputDir.erase(outputDir.begin());
    }
    if (outputDir.empty()) {
        outputDir = DefaultVideosDir();
    }
}

void AppConfig::Save() const {
    const std::wstring ini = GetIniPath();
    auto writeInt = [&](const wchar_t* sec, const wchar_t* key, int val) {
        WritePrivateProfileStringW(sec, key, std::to_wstring(val).c_str(), ini.c_str());
    };

    writeInt(L"Video", L"ResolutionPreset", static_cast<int>(resolutionPreset));
    writeInt(L"Video", L"CustomWidth", customWidth);
    writeInt(L"Video", L"CustomHeight", customHeight);
    writeInt(L"Video", L"FPS", fps);

    writeInt(L"Capture", L"MonitorIndex", monitorIndex);
    writeInt(L"Capture", L"UseRegion", useRegion ? 1 : 0);
    writeInt(L"Capture", L"RegionLeft", regionRect.left);
    writeInt(L"Capture", L"RegionTop", regionRect.top);
    writeInt(L"Capture", L"RegionRight", regionRect.right);
    writeInt(L"Capture", L"RegionBottom", regionRect.bottom);

    writeInt(L"Audio", L"SystemAudio", recordSystemAudio ? 1 : 0);
    writeInt(L"Audio", L"Microphone", recordMic ? 1 : 0);
    writeInt(L"App", L"MinimizeToTray", minimizeToTrayOnRecord ? 1 : 0);
    WritePrivateProfileStringW(L"App", L"OutputDir", outputDir.c_str(), ini.c_str());
}

} // namespace lr
