cmake_minimum_required(VERSION 3.16)
project(LiteRec LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

# Static link MSVC runtime (/MT) so no VC++ Redistributable is needed on target PCs
if(MSVC)
    set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")
endif()

add_executable(LiteRec WIN32
    src/main.cpp
    src/config.cpp
    src/dxgi_capture.cpp
    src/wasapi_audio.cpp
    src/mf_encoder.cpp
    src/recorder.cpp
    src/region_picker.cpp
    src/window_capture.cpp
    src/main_window.cpp
)

target_include_directories(LiteRec PRIVATE src)

target_compile_definitions(LiteRec PRIVATE
    UNICODE
    _UNICODE
    WIN32_LEAN_AND_MEAN
    NOMINMAX
    _WIN32_WINNT=0x0A00
)

if(MSVC)
    target_compile_options(LiteRec PRIVATE /W4 /O2 /permissive- /utf-8)
else()
    target_compile_options(LiteRec PRIVATE -Wall -Wextra -O2 -static)
    target_link_options(LiteRec PRIVATE -static -static-libgcc -static-libstdc++ -municode)
endif()

target_link_libraries(LiteRec PRIVATE
    d3d11
    dxgi
    mfplat
    mfreadwrite
    mfuuid
    mf
    ole32
    oleaut32
    uuid
    comctl32
    comdlg32
    shell32
    shlwapi
    user32
    gdi32
    winmm
    propsys
    avrt
    dwmapi
)
