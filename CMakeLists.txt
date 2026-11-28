cmake_minimum_required(VERSION 3.24)
project(WacOSNotch LANGUAGES CXX RC)

add_executable(WacOSNotch WIN32
    src/standalone.cpp
    src/settings.rc
    src/lyrics.cpp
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
target_link_options(WacOSNotch PRIVATE "$<$<NOT:$<CONFIG:Debug>>:/OPT:REF;/OPT:ICF>")
target_link_libraries(WacOSNotch PRIVATE
    user32 gdi32 ole32 shell32 shlwapi d2d1 dwrite dwmapi shcore uuid advapi32
    d3d11 dxgi dcomp windowscodecs windowsapp iphlpapi winmm wtsapi32 winhttp
    wlanapi wbemuuid oleaut32 comctl32 comdlg32 uxtheme dxva2 version xmllite
)

add_executable(payload_packer src/installer/packer.cpp)
set_property(TARGET payload_packer PROPERTY MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")
target_compile_features(payload_packer PRIVATE cxx_std_20)
target_compile_definitions(payload_packer PRIVATE UNICODE _UNICODE)
target_compile_options(payload_packer PRIVATE "$<$<COMPILE_LANGUAGE:CXX>:/utf-8;/EHsc>")
target_link_libraries(payload_packer PRIVATE cabinet)

set(INSTALLER_OUT_DIR "${CMAKE_BINARY_DIR}/installer")
set(PAYLOAD_DIR "${CMAKE_CURRENT_BINARY_DIR}/payload/$<CONFIG>")
set(PAYLOAD_BIN "${PAYLOAD_DIR}/payload.bin")
set(SETUP_RC "${PAYLOAD_DIR}/setup.rc")
configure_file(src/installer/setup.rc "${CMAKE_CURRENT_BINARY_DIR}/setup.rc.in" @ONLY)

add_custom_command(
    OUTPUT "${SETUP_RC}" "${PAYLOAD_BIN}"
    COMMAND "${CMAKE_COMMAND}" -E make_directory "${PAYLOAD_DIR}"
    COMMAND payload_packer "${PAYLOAD_BIN}"
        "WacOSNotch.exe=$<TARGET_FILE:WacOSNotch>"
        "LICENSE=${CMAKE_SOURCE_DIR}/LICENSE"
    COMMAND "${CMAKE_COMMAND}" -E copy "${CMAKE_CURRENT_BINARY_DIR}/setup.rc.in" "${SETUP_RC}"
    DEPENDS payload_packer WacOSNotch "${CMAKE_CURRENT_BINARY_DIR}/setup.rc.in" "${CMAKE_CURRENT_SOURCE_DIR}/LICENSE"
    COMMENT "Packing compressed installer payload"
    VERBATIM
)

add_executable(WacOSNotchSetup WIN32
    src/installer/setup.cpp
    "${SETUP_RC}"
)
set_property(TARGET WacOSNotchSetup PROPERTY MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")
set_target_properties(WacOSNotchSetup PROPERTIES
    OUTPUT_NAME "WacOSNotch-Setup-x64"
    RUNTIME_OUTPUT_DIRECTORY "${INSTALLER_OUT_DIR}"
    RUNTIME_OUTPUT_DIRECTORY_RELEASE "${INSTALLER_OUT_DIR}"
)
target_compile_features(WacOSNotchSetup PRIVATE cxx_std_20)
target_compile_definitions(WacOSNotchSetup PRIVATE UNICODE _UNICODE)
target_compile_options(WacOSNotchSetup PRIVATE "$<$<COMPILE_LANGUAGE:CXX>:/utf-8;/EHsc;/Gy;/Gw>")
target_include_directories(WacOSNotchSetup PRIVATE "${PAYLOAD_DIR}" "${CMAKE_CURRENT_SOURCE_DIR}/src/installer")
target_link_options(WacOSNotchSetup PRIVATE "$<$<NOT:$<CONFIG:Debug>>:/OPT:REF;/OPT:ICF>")
target_link_libraries(WacOSNotchSetup PRIVATE
    user32 gdi32 ole32 shell32 comdlg32 d2d1 dwrite dwmapi cabinet uuid
)

include(CTest)
if(BUILD_TESTING)
    add_executable(notch_regressions tests/regressions.cpp src/quick_search.cpp)
    target_compile_features(notch_regressions PRIVATE cxx_std_20)
    target_compile_definitions(notch_regressions PRIVATE UNICODE _UNICODE)
    target_compile_options(notch_regressions PRIVATE /utf-8 /EHsc)
    target_include_directories(notch_regressions PRIVATE src)
    target_link_libraries(notch_regressions PRIVATE user32 shell32 shlwapi ole32 oleaut32 uuid advapi32 winhttp version)
    add_test(NAME ButtonLayout COMMAND notch_regressions layout)
    add_test(NAME QuickSearch COMMAND notch_regressions search)
    add_test(NAME InstallerLifecycle COMMAND powershell.exe -NoProfile -NonInteractive -ExecutionPolicy Bypass
        -File "${CMAKE_CURRENT_SOURCE_DIR}/tests/installer.ps1"
        -Setup "$<TARGET_FILE:WacOSNotchSetup>" -App "$<TARGET_FILE:WacOSNotch>")
    set_tests_properties(ButtonLayout QuickSearch InstallerLifecycle PROPERTIES TIMEOUT 60)
endif()
