cmake_minimum_required(VERSION 3.24)
project(WacOSNotch LANGUAGES CXX RC)

add_executable(WacOSNotch WIN32
    src/standalone.cpp
    src/settings.rc
    src/lyrics.cpp
    src/shell/ilha.cpp
    src/shell/ui.cpp
    src/shell/anim.cpp
    src/shell/liquid.cpp
)
set_property(TARGET WacOSNotch PROPERTY MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")
target_compile_features(WacOSNotch PRIVATE cxx_std_20)
target_compile_definitions(WacOSNotch PRIVATE UNICODE _UNICODE)
target_compile_options(WacOSNotch PRIVATE "$<$<COMPILE_LANGUAGE:CXX>:/utf-8;/EHsc;/Gy;/Gw>")
target_link_options(WacOSNotch PRIVATE /OPT:REF /OPT:ICF)
target_link_libraries(WacOSNotch PRIVATE
    user32 gdi32 ole32 shell32 shlwapi d2d1 dwrite dwmapi shcore uuid advapi32
    d3d11 dxgi dcomp windowscodecs windowsapp iphlpapi winmm wtsapi32 winhttp
)
