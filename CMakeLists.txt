cmake_minimum_required(VERSION 3.24)
project(WacOSNotch LANGUAGES CXX RC)

add_executable(WacOSNotch WIN32
    src/standalone.cpp
    src/settings.rc
    src/lyrics.cpp
    src/quick_apps.cpp
    src/quick_controls.cpp
    src/quick_devices.cpp
    src/quick_search.cpp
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
    wlanapi wbemuuid oleaut32 comctl32 comdlg32 uxtheme dxva2 version
)

add_executable(payload_packer src/installer/packer.cpp)
set_property(TARGET payload_packer PROPERTY MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")
target_compile_features(payload_packer PRIVATE cxx_std_20)
target_compile_definitions(payload_packer PRIVATE UNICODE _UNICODE)
target_compile_options(payload_packer PRIVATE "$<$<COMPILE_LANGUAGE:CXX>:/utf-8;/EHsc>")
target_link_libraries(payload_packer PRIVATE cabinet)

set(INSTALLER_OUT_DIR "${CMAKE_BINARY_DIR}/installer")
set(PAYLOAD_BIN "${INSTALLER_OUT_DIR}/payload.bin")

add_custom_command(
    OUTPUT "${PAYLOAD_BIN}"
    COMMAND payload_packer "${PAYLOAD_BIN}"
        "WacOSNotch.exe=$<TARGET_FILE:WacOSNotch>"
        "LICENSE=${CMAKE_SOURCE_DIR}/LICENSE"
    DEPENDS payload_packer WacOSNotch "${CMAKE_SOURCE_DIR}/LICENSE"
    COMMENT "Packing compressed installer payload"
)
add_custom_target(pack_installer_payload DEPENDS "${PAYLOAD_BIN}")

add_executable(WacOSNotchSetup WIN32
    src/installer/setup.cpp
    src/installer/setup.rc
)
add_dependencies(WacOSNotchSetup pack_installer_payload)
set_property(TARGET WacOSNotchSetup PROPERTY MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")
set_target_properties(WacOSNotchSetup PROPERTIES
    OUTPUT_NAME "WacOSNotch-Setup-x64"
    RUNTIME_OUTPUT_DIRECTORY "${INSTALLER_OUT_DIR}"
    RUNTIME_OUTPUT_DIRECTORY_RELEASE "${INSTALLER_OUT_DIR}"
    RUNTIME_OUTPUT_DIRECTORY_DEBUG "${INSTALLER_OUT_DIR}"
)
target_compile_features(WacOSNotchSetup PRIVATE cxx_std_20)
target_compile_definitions(WacOSNotchSetup PRIVATE UNICODE _UNICODE)
target_compile_options(WacOSNotchSetup PRIVATE "$<$<COMPILE_LANGUAGE:CXX>:/utf-8;/EHsc;/Gy;/Gw>")
target_include_directories(WacOSNotchSetup PRIVATE "${INSTALLER_OUT_DIR}" "${CMAKE_SOURCE_DIR}/src/installer")
target_link_options(WacOSNotchSetup PRIVATE /OPT:REF /OPT:ICF)
target_link_libraries(WacOSNotchSetup PRIVATE
    user32 gdi32 ole32 shell32 comdlg32 d2d1 dwrite dwmapi cabinet uuid
)
