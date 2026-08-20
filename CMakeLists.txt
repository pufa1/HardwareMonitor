cmake_minimum_required(VERSION 3.20)
project(HardwareMonitor VERSION 1.0.0 LANGUAGES CXX)

execute_process(
    COMMAND git describe --tags --always --dirty
    WORKING_DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}"
    OUTPUT_VARIABLE HARDWARE_MONITOR_GIT_VERSION
    OUTPUT_STRIP_TRAILING_WHITESPACE
    ERROR_QUIET
    RESULT_VARIABLE HARDWARE_MONITOR_GIT_RESULT)
if(HARDWARE_MONITOR_GIT_RESULT OR NOT HARDWARE_MONITOR_GIT_VERSION)
    set(HARDWARE_MONITOR_GIT_VERSION "1.0.0")
endif()
string(TIMESTAMP HARDWARE_MONITOR_BUILD_TIMESTAMP "%Y-%m-%dT%H:%M:%SZ" UTC)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

# Include directories
include_directories(include)

# Source files
set(SOURCES
    src/main.cpp
    src/ConfigManager.cpp
    src/Logger.cpp
    src/IpcServer.cpp
    src/ProfileManager.cpp
    src/VerificationHarness.cpp
    src/ConsoleMonitor.cpp
    src/Notifier.cpp
    src/SharedMemory.cpp
    src/SessionRecorder.cpp
    src/FrameTimeTracker.cpp
    src/SessionAnalyzer.cpp
    src/GpuVendorBridge.cpp
    src/InputBenchmark.cpp
    src/HidDiscovery.cpp
    src/QrCode.cpp
    src/RuleEngine.cpp
    src/TelemetryManager.cpp
    src/HIDManager.cpp
    src/ThermalManager.cpp
    src/Watchdog.cpp
    src/DeviceRegistry.cpp
    src/PluginManager.cpp
    src/CrashHandler.cpp
    src/Benchmark.cpp
    src/DriverBridge.cpp
    src/HttpServer.cpp
    src/TrayApplication.cpp
    resources/HardwareMonitor.rc
)

add_library(HardwareMonitorOverlayCore STATIC
    overlay/OverlayClient.cpp)
target_include_directories(HardwareMonitorOverlayCore PUBLIC include)
target_compile_features(HardwareMonitorOverlayCore PUBLIC cxx_std_20)

add_executable(HardwareMonitorOverlay
    overlay/main.cpp)
target_link_libraries(HardwareMonitorOverlay PRIVATE HardwareMonitorOverlayCore)
target_include_directories(HardwareMonitorOverlay PRIVATE include)
target_compile_features(HardwareMonitorOverlay PRIVATE cxx_std_20)
add_custom_command(TARGET HardwareMonitorOverlay POST_BUILD
    COMMAND powershell.exe -NoProfile -ExecutionPolicy Bypass
        -File "${CMAKE_CURRENT_SOURCE_DIR}/scripts/Sign-Binary.ps1"
        -BinaryPath "$<TARGET_FILE:HardwareMonitorOverlay>"
    VERBATIM)

add_executable(HardwareMonitor WIN32 ${SOURCES})
target_compile_definitions(HardwareMonitor PRIVATE
    HARDWARE_MONITOR_VERSION="${HARDWARE_MONITOR_GIT_VERSION}"
    HARDWARE_MONITOR_BUILD_TIMESTAMP="${HARDWARE_MONITOR_BUILD_TIMESTAMP}")
add_custom_command(TARGET HardwareMonitor POST_BUILD
    COMMAND powershell.exe -NoProfile -ExecutionPolicy Bypass
        -File "${CMAKE_CURRENT_SOURCE_DIR}/scripts/Sign-Binary.ps1"
        -BinaryPath "$<TARGET_FILE:HardwareMonitor>"
    COMMAND ${CMAKE_COMMAND} -E copy_if_different
        "${CMAKE_CURRENT_SOURCE_DIR}/packaging/config.ini"
        "$<TARGET_FILE_DIR:HardwareMonitor>/config.ini"
    COMMAND ${CMAKE_COMMAND} -E copy_if_different
        "${CMAKE_CURRENT_SOURCE_DIR}/packaging/devices.json"
        "$<TARGET_FILE_DIR:HardwareMonitor>/devices.json"
    COMMAND ${CMAKE_COMMAND} -E copy_if_different
        "${CMAKE_CURRENT_SOURCE_DIR}/packaging/README.txt"
        "$<TARGET_FILE_DIR:HardwareMonitor>/README.txt"
    VERBATIM)

add_library(sample_fan_plugin SHARED
    plugins/sample_fan_plugin/sample_fan_plugin.cpp)
target_include_directories(sample_fan_plugin PRIVATE include)
target_compile_features(sample_fan_plugin PRIVATE cxx_std_20)
set_target_properties(sample_fan_plugin PROPERTIES OUTPUT_NAME "sample_fan_plugin")
add_custom_command(TARGET sample_fan_plugin POST_BUILD
    COMMAND powershell.exe -NoProfile -ExecutionPolicy Bypass
        -File "${CMAKE_CURRENT_SOURCE_DIR}/scripts/Sign-Binary.ps1"
        -BinaryPath "$<TARGET_FILE:sample_fan_plugin>"
    COMMAND ${CMAKE_COMMAND} -E make_directory
        "$<TARGET_FILE_DIR:HardwareMonitor>/plugins"
    COMMAND ${CMAKE_COMMAND} -E copy_if_different
        "$<TARGET_FILE:sample_fan_plugin>"
        "$<TARGET_FILE_DIR:HardwareMonitor>/plugins/sample_fan_plugin.dll"
    VERBATIM)

if(MSVC)
    target_compile_options(HardwareMonitor PRIVATE /W4 /WX /EHsc)
    target_compile_options(HardwareMonitorOverlayCore PRIVATE /W4 /WX /EHsc)
    target_compile_options(HardwareMonitorOverlay PRIVATE /W4 /WX /EHsc)
    target_compile_options(sample_fan_plugin PRIVATE /W4 /WX /EHsc)
endif()

# Link Win32 and Sensor/HID subsystem libraries
target_link_libraries(HardwareMonitor PRIVATE
    HardwareMonitorOverlayCore
    pdh
    setupapi
    hid
    user32
    shell32
    advapi32
    winmm
    dbghelp
    ole32
    ws2_32
    bcrypt
    crypt32
)
target_link_libraries(HardwareMonitorOverlay PRIVATE
    d3d11
    dxgi
    dwrite
    d2d1
)

install(TARGETS HardwareMonitor RUNTIME DESTINATION .)
install(TARGETS HardwareMonitorOverlay RUNTIME DESTINATION .)
install(TARGETS sample_fan_plugin RUNTIME DESTINATION plugins)
install(FILES
    packaging/config.ini
    packaging/devices.json
    packaging/README.txt
    DESTINATION .
)
install(DIRECTORY include/ DESTINATION include)
install(DIRECTORY plugins/sample_fan_plugin/ DESTINATION plugins/sample_fan_plugin)
install(FILES
    scripts/Deploy-Package.ps1
    scripts/Sign-Binary.ps1
    scripts/Sign-Binaries.ps1
    DESTINATION scripts)

add_custom_target(deploy_package
    COMMAND powershell.exe -NoProfile -ExecutionPolicy Bypass
        -File "${CMAKE_CURRENT_SOURCE_DIR}/scripts/Deploy-Package.ps1"
        -SourceDir "${CMAKE_BINARY_DIR}"
    DEPENDS HardwareMonitor HardwareMonitorOverlay sample_fan_plugin
    VERBATIM
)

add_custom_target(sign_target
    COMMAND powershell.exe -NoProfile -ExecutionPolicy Bypass
        -File "${CMAKE_CURRENT_SOURCE_DIR}/scripts/Sign-Binary.ps1"
        -BinaryPath "$<TARGET_FILE:HardwareMonitor>"
    DEPENDS HardwareMonitor
    VERBATIM
)

set(CPACK_PACKAGE_NAME "HardwareMonitor")
set(CPACK_PACKAGE_VERSION "1.0.0")
set(CPACK_PACKAGE_DESCRIPTION_SUMMARY "Windows hardware monitor tray daemon")
set(CPACK_PACKAGE_FILE_NAME "HardwareMonitor-1.0.0-release-portable")
set(CPACK_GENERATOR "ZIP")
set(CPACK_NSIS_DISPLAY_NAME "Hardware Monitor")
set(CPACK_NSIS_PACKAGE_NAME "Hardware Monitor")
set(CPACK_NSIS_ENABLE_UNINSTALL_BEFORE_INSTALL ON)
set(CPACK_NSIS_CREATE_START_MENU_SHORTCUTS HardwareMonitor)
set(CPACK_NSIS_EXTRA_INSTALL_COMMANDS
    "CreateDirectory '$APPDATA\\\\HardwareMonitor'; CreateDirectory '$APPDATA\\\\HardwareMonitor\\\\plugins'")
set(CPACK_NSIS_EXTRA_UNINSTALL_COMMANDS
    "RMDir /r '$APPDATA\\\\HardwareMonitor\\\\plugins'")
include(CPack)