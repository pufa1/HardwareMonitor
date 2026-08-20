#include <chrono>
#include <cstdio>
#include <filesystem>
#include <iostream>
#include <string>
#include <string_view>
#include <optional>

#include <windows.h>
#include <shellapi.h>
#include <winsvc.h>
#include <algorithm>
#include <mutex>
#include <sstream>
#include <cstdio>

#include "ConfigManager.hpp"
#include "DriverBridge.hpp"
#include "Benchmark.hpp"
#include "CrashHandler.hpp"
#include "ConsoleMonitor.hpp"
#include "HIDManager.hpp"
#include "HttpServer.hpp"
#include "IpcServer.hpp"
#include "PluginManager.hpp"
#include "Logger.hpp"
#include "Notifier.hpp"
#include "ProfileManager.hpp"
#include "SharedMemory.hpp"
#include "SessionRecorder.hpp"
#include "SessionAnalyzer.hpp"
#include "FrameTimeTracker.hpp"
#include "InputBenchmark.hpp"
#include "HidDiscovery.hpp"
#include "RuleEngine.hpp"
#include "QrCode.hpp"
#include "TelemetryManager.hpp"
#include "TrayApplication.hpp"
#include "VerificationHarness.hpp"
#include "WinRAII.hpp"
#include "Watchdog.hpp"

namespace {

constexpr wchar_t kServiceName[] = L"HardwareMonitor";
SERVICE_STATUS_HANDLE g_serviceStatusHandle = nullptr;
SERVICE_STATUS g_serviceStatus{};
HANDLE g_serviceStopEvent = nullptr;

bool AttachToParentConsole() {
    const bool attached = AttachConsole(ATTACH_PARENT_PROCESS) == TRUE;
    const HANDLE standardOutput = GetStdHandle(STD_OUTPUT_HANDLE);
    if (standardOutput == nullptr || standardOutput == INVALID_HANDLE_VALUE
        || GetFileType(standardOutput) == FILE_TYPE_UNKNOWN) {
        if (!attached) {
            return false;
        }
        FILE* output = nullptr;
        FILE* error = nullptr;
        freopen_s(&output, "CONOUT$", "w", stdout);
        freopen_s(&error, "CONOUT$", "w", stderr);
    }
    std::cout.clear();
    std::cerr.clear();
    return attached || (standardOutput != nullptr && standardOutput != INVALID_HANDLE_VALUE);
}

std::string NarrowAscii(const wchar_t* text) {
    std::string result;
    while (*text != L'\0') {
        result.push_back(static_cast<char>(*text++));
    }

    return result;
}

bool ParseVidPid(std::wstring_view value, std::uint16_t& vid, std::uint16_t& pid) {
    const auto separator = value.find(L':');
    if (separator == std::wstring_view::npos) return false;
    try {
        const auto parsedVid = std::stoul(std::wstring(value.substr(0, separator)), nullptr, 16);
        const auto parsedPid = std::stoul(std::wstring(value.substr(separator + 1)), nullptr, 16);
        if (parsedVid > UINT16_MAX || parsedPid > UINT16_MAX) return false;
        vid = static_cast<std::uint16_t>(parsedVid);
        pid = static_cast<std::uint16_t>(parsedPid);
        return true;
    } catch (...) {
        return false;
    }
}

std::string HandleCurveOffsetCommand(hardware_monitor::DriverBridge& bridge,
                                     std::string_view command) {
    if (command.rfind("set-curve-offset ", 0) != 0) {
        return {};
    }
    std::istringstream stream(std::string(command.substr(17)));
    unsigned long core = 0;
    long offset = 0;
    std::string extra;
    if (!(stream >> core >> offset) || (stream >> extra)
        || core > UINT32_MAX || offset < -30 || offset > 0) {
        return "{\"ok\":false,\"error\":\"offset must be between -30mV and 0mV\"}";
    }
    const bool applied = bridge.ApplyVoltageCurveOffset(
        hardware_monitor::VoltageCurveOffset{
            static_cast<std::uint32_t>(core), static_cast<std::int32_t>(offset)});
    return applied ? "{\"ok\":true}" : "{\"ok\":false,\"error\":\"unsupported or unverified driver\"}";
}

int RunIpcClient(int argc, wchar_t** argv) {
    std::string command;
    if (argc == 2 && std::wstring(argv[1]) == L"--status") {
        command = "status";
    } else if (argc == 3 && std::wstring(argv[1]) == L"--rt") {
        command = "set --rt " + NarrowAscii(argv[2]);
    } else if (argc == 3 && std::wstring(argv[1]) == L"--lod") {
        command = "set --lod " + NarrowAscii(argv[2]);
    } else if (argc == 2 && std::wstring(argv[1]) == L"--reload-config") {
        command = "reload-config";
    } else if (argc == 2 && std::wstring(argv[1]) == L"--devices") {
        command = "devices";
    } else if (argc == 3 && std::wstring(argv[1]) == L"--device-status") {
        command = "device-status " + NarrowAscii(argv[2]);
    } else if (argc == 4 && std::wstring(argv[1]) == L"--set-fan") {
        command = "set-fan " + NarrowAscii(argv[2]) + " " + NarrowAscii(argv[3]);
    } else if (argc == 4 && std::wstring(argv[1]) == L"--set-curve-offset") {
        command = "set-curve-offset " + NarrowAscii(argv[2]) + " " + NarrowAscii(argv[3]);
    } else if (argc == 2 && std::wstring(argv[1]) == L"--export-metrics") {
        command = "metrics";
    } else {
        AttachToParentConsole();
        std::cerr << "Usage: HardwareMonitor.exe --status | --export-metrics | --devices | --discover-hid | --show-qr | --rt <mm> | --lod <low|medium|high> | --set-fan <vid:pid> <duty> | --set-curve-offset <core_id> <offset_mv> | --device-status <vid:pid> | --reload-config\n";
        return 2;
    }

    std::string response;
    if (!hardware_monitor::IpcServer::SendCommand(command, response)) {
        AttachToParentConsole();
        std::cerr << "Unable to connect to the Hardware Monitor IPC server.\n";
        return 1;
    }
    AttachToParentConsole();
    std::cout << response;
    return 0;
}

int RunSessionAnalysis(const wchar_t* path) {
    AttachToParentConsole();
    hardware_monitor::SessionAnalyzer analyzer;
    if (!analyzer.Load(path)) {
        std::cerr << "Unable to parse telemetry session.\n";
        return 1;
    }

    std::cout << analyzer.FormatTerminalReport();
    return 0;
}

int RunSessionGraph(const wchar_t* path) {
    AttachToParentConsole();
    hardware_monitor::SessionAnalyzer analyzer;
    if (!analyzer.Load(path)) {
        std::cerr << "Unable to parse telemetry session.\n";
        return 1;
    }

    std::cout << analyzer.FormatAnsiGraphs();
    std::filesystem::path svg(path);
    svg.replace_extension(L".svg");
    return analyzer.WriteSvgReport(svg) ? 0 : 1;
}

int RunInputPollingBenchmark(const wchar_t* target) {
    AttachToParentConsole();
    std::uint16_t vid = 0;
    std::uint16_t pid = 0;
    if (!ParseVidPid(target, vid, pid)) {
        std::cerr << "Expected VID:PID in hexadecimal.\n";
        return 2;
    }

    const auto report = hardware_monitor::InputBenchmark::Run(vid, pid);
    std::cout << hardware_monitor::InputBenchmark::FormatReport(report);
    return 0;
}

int RunHidDiscovery() {
    AttachToParentConsole();
    const auto devices = hardware_monitor::HidDiscovery::Enumerate();
    std::cout << hardware_monitor::HidDiscovery::FormatDevicesJson(devices);
    return 0;
}

int RunShowQr() {
    AttachToParentConsole();
    hardware_monitor::ConfigManager config;
    config.Load();
    hardware_monitor::DriverBridge driverBridge;
    const auto tuningSettings = config.Snapshot();
    for (const auto& offset : tuningSettings.voltageCurveOffsets) {
        driverBridge.ApplyVoltageCurveOffset(offset, tuningSettings.unsafePowerTuningOverride);
    }
    driverBridge.ApplyPowerLimits(tuningSettings.powerLimits);
    const auto settings = config.Snapshot();
    wchar_t hostName[MAX_COMPUTERNAME_LENGTH + 1]{};
    DWORD hostLength = ARRAYSIZE(hostName);
    GetComputerNameW(hostName, &hostLength);
    std::string host;
    for (DWORD index = 0; index < hostLength; ++index) {
        host.push_back(static_cast<char>(hostName[index]));
    }
    if (host.empty()) host = "localhost";
    const std::string token = settings.httpAuthToken.empty()
        ? std::string{} : "?token=" + NarrowAscii(settings.httpAuthToken.c_str());
    const std::string url = "http://" + host + ":" + std::to_string(settings.httpPort) + "/" + token;
    const auto qr = hardware_monitor::QrCode::Encode(url);
    std::cout << "Hardware Monitor dashboard URL:\n  " << url << "\n\n";
    if (!qr.IsValid()) {
        std::cerr << "Dashboard URL is too long for the built-in QR encoder.\n";
        return 1;
    }
    std::cout << qr.RenderAnsi();
    return 0;
}

bool SetServiceState(DWORD state, DWORD win32ExitCode = NO_ERROR) {
    g_serviceStatus.dwCurrentState = state;
    g_serviceStatus.dwWin32ExitCode = win32ExitCode;
    g_serviceStatus.dwControlsAccepted =
        state == SERVICE_RUNNING ? SERVICE_ACCEPT_STOP | SERVICE_ACCEPT_SHUTDOWN : 0;
    return SetServiceStatus(g_serviceStatusHandle, &g_serviceStatus) == TRUE;
}

std::wstring ModulePath() {
    std::vector<wchar_t> buffer(MAX_PATH);
    for (;;) {
        const DWORD length = GetModuleFileNameW(nullptr, buffer.data(),
            static_cast<DWORD>(buffer.size()));
        if (length == 0) {
            return {};
        }
        if (length < buffer.size() - 1) {
            return std::wstring(buffer.data(), length);
        }
        buffer.resize(buffer.size() * 2);
    }
}

int InstallService() {
    AttachToParentConsole();
    SC_HANDLE manager = OpenSCManagerW(nullptr, nullptr, SC_MANAGER_CREATE_SERVICE);
    const std::wstring path = ModulePath();
    if (!manager || path.empty()) {
        if (manager) {
            CloseServiceHandle(manager);
        }
        return 1;
    }
    const std::wstring command = L"\"" + path + L"\"";
    SC_HANDLE service = CreateServiceW(manager, kServiceName, L"Hardware Monitor",
        SERVICE_QUERY_STATUS | SERVICE_START | SERVICE_STOP | DELETE,
        SERVICE_WIN32_OWN_PROCESS, SERVICE_AUTO_START, SERVICE_ERROR_NORMAL,
        command.c_str(), nullptr, nullptr, nullptr, nullptr, nullptr);
    if (!service) {
        if (GetLastError() == ERROR_SERVICE_EXISTS) {
            std::cout << "Service already installed.\n";
            CloseServiceHandle(manager);
            return 0;
        }
        return 1;
    }
    DeleteService(service);
    CloseServiceHandle(service);
    CloseServiceHandle(manager);
    std::cout << "Service installed.\n";
    return 0;
}

int UninstallService() {
    AttachToParentConsole();
    SC_HANDLE manager = OpenSCManagerW(nullptr, nullptr, SC_MANAGER_CONNECT);
    if (!manager) {
        return 1;
    }
    SC_HANDLE service = OpenServiceW(manager, kServiceName,
        SERVICE_STOP | DELETE | SERVICE_QUERY_STATUS);
    if (!service) {
        CloseServiceHandle(manager);
        return GetLastError() == ERROR_SERVICE_DOES_NOT_EXIST ? 0 : 1;
    }
    SERVICE_STATUS status{};
    ControlService(service, SERVICE_CONTROL_STOP, &status);
    const bool removed = DeleteService(service) == TRUE;
    CloseServiceHandle(service);
    CloseServiceHandle(manager);
    return removed ? 0 : 1;
}

std::string ServiceStatusJson(const hardware_monitor::SharedTelemetryData& data) {
    std::ostringstream status;
    status << "{\"cpu_percent\":" << data.cpuUsagePercent
           << ",\"gpu_percent\":" << data.gpuUtilizationPercent
           << ",\"ram_free_mb\":" << data.availableMemoryBytes / (1024.0 * 1024.0)
           << ",\"ram_total_mb\":" << data.totalMemoryBytes / (1024.0 * 1024.0)
           << ",\"temperature_c\":" << data.packageTemperatureCelsius
           << ",\"health_flags\":" << data.healthFlags
           << ",\"pdh_errors\":" << data.pdhErrorCount << "}";
    return status.str();
}

int RunHeadlessRuntime(HANDLE stopEvent) {
    HANDLE mutexHandle = CreateMutexW(nullptr, FALSE, L"Local\\HardwareMonitor_SingleInstance_Mutex");
    if (!mutexHandle || GetLastError() == ERROR_ALREADY_EXISTS) {
        if (mutexHandle) {
            CloseHandle(mutexHandle);
        }
        return 0;
    }
    raii::UniqueHandle mutex(mutexHandle);
    hardware_monitor::ConfigManager config;
    config.Load();
    hardware_monitor::DriverBridge driverBridge;
    hardware_monitor::HIDManager hid;
    hardware_monitor::SharedMemoryTelemetry shared;
    hardware_monitor::SessionRecorder recorder;
    hardware_monitor::FrameTimeTracker frameTracker;
    frameTracker.Start();
    hardware_monitor::PluginManager plugins;
    plugins.LoadDirectory(config.Path().parent_path() / L"plugins");
    std::mutex sampleMutex;
    hardware_monitor::SharedTelemetryData latest{};

    auto publish = [&](const hardware_monitor::TelemetrySample& sample) {
        hardware_monitor::TelemetrySample publishedSample = sample;
        const auto frameMetrics = frameTracker.Snapshot();
        publishedSample.framesPerSecond = frameMetrics.framesPerSecond;
        publishedSample.frameTimeMilliseconds = frameMetrics.frameTimeMilliseconds;
        publishedSample.onePercentLowFps = frameMetrics.onePercentLowFps;
        publishedSample.zeroPointOnePercentLowFps = frameMetrics.zeroPointOnePercentLowFps;
        publishedSample.displayLatencyMilliseconds = frameMetrics.displayLatencyMilliseconds;
        publishedSample.hidErrorCount = hid.ErrorCount();
        if (hid.CommunicationHealthy()) {
            publishedSample.healthFlags |= hardware_monitor::HealthHidOnline;
        } else {
            publishedSample.healthFlags &= ~hardware_monitor::HealthHidOnline;
        }
        plugins.OnPollTelemetry(hardware_monitor::PluginTelemetry{
            publishedSample.cpuUsagePercent, publishedSample.gpuUtilizationPercent,
            publishedSample.packageTemperatureCelsius});
        const auto settings = config.Snapshot();
        std::vector<hardware_monitor::SharedTargetState> targets;
        const auto devices = hid.EnumerateDevices();
        for (const auto& target : settings.targets) {
            const bool connected = std::any_of(devices.begin(), devices.end(),
                [&target](const hardware_monitor::HidDeviceInfo& device) {
                    return device.vendorId == target.vendorId && device.productId == target.productId;
                });
            targets.push_back({target.vendorId, target.productId,
                               static_cast<std::uint8_t>(connected), 0});
        }
        shared.Publish(publishedSample, settings.rapidTriggerTenthsOfMillimeter,
                       settings.lodLevel, targets);
        recorder.Record(publishedSample, settings.rapidTriggerTenthsOfMillimeter,
                        settings.lodLevel, targets);
        hardware_monitor::DeviceSettings reactiveLighting{};
        const double thermalRatio = std::clamp(
            (publishedSample.packageTemperatureCelsius - 40.0) / 60.0, 0.0, 1.0);
        reactiveLighting.rgbEnabled = true;
        reactiveLighting.rgbMode = 3;
        reactiveLighting.rgbRed = static_cast<std::uint8_t>(thermalRatio * 255.0);
        reactiveLighting.rgbGreen = static_cast<std::uint8_t>((1.0 - thermalRatio) * 255.0);
        for (const auto& device : hid.ActiveDevices()) {
            if (device->GetType() == hardware_monitor::DeviceType::LightingController) {
                device->ApplyProfile(reactiveLighting);
            }
        }
        std::lock_guard lock(sampleMutex);
        shared.ReadSnapshot(latest);
    };

    hardware_monitor::TelemetryManager telemetry(publish,
        std::chrono::milliseconds(config.Snapshot().pollingIntervalMilliseconds));
    auto commandHandler = [&](std::string_view command) {
        if (const auto tuningResponse = HandleCurveOffsetCommand(driverBridge, command);
            !tuningResponse.empty()) {
            return tuningResponse;
        }
        if (command == "status") {
            std::lock_guard lock(sampleMutex);
            return ServiceStatusJson(latest);
        }
        if (command == "metrics") {
            std::lock_guard lock(sampleMutex);
            return hardware_monitor::HttpServer::MetricsFromSnapshot(ServiceStatusJson(latest));
        }
        if (command == "reload-config") {
            return config.Load() ? std::string("{\"ok\":true}") : std::string("{\"ok\":false}");
        }
        if (command == "toggle_record") {
            const bool recording = recorder.Toggle();
            return std::string("{\"recording\":") + (recording ? "true}" : "false}");
        }
        if (command == "profile Gaming" || command == "profile Productivity") {
            const auto value = command == "profile Gaming" ? 2u : 10u;
            return config.SetRapidTriggerTenthsOfMillimeter(
                static_cast<std::uint16_t>(value))
                ? std::string("{\"ok\":true}") : std::string("{\"ok\":false}");
        }
        if (command.rfind("set --rt ", 0) == 0) {
            try {
                const auto value = static_cast<std::uint16_t>(std::stod(std::string(command.substr(9))) * 10.0);
                return config.SetRapidTriggerTenthsOfMillimeter(value)
                    ? std::string("{\"ok\":true}") : std::string("{\"ok\":false}");
            } catch (...) {
                return std::string("{\"ok\":false}");
            }
        }
        if (command.rfind("set --lod ", 0) == 0) {
            const std::string value(command.substr(10));
            const std::uint8_t level = value == "low" ? 0 : value == "medium" ? 1 : 2;
            return config.SetLodLevel(level) ? std::string("{\"ok\":true}") : std::string("{\"ok\":false}");
        }
        if (command == "devices") {
            std::ostringstream result;
            result << "{\"devices\":[";
            const auto& devices = hid.ActiveDevices();
            for (std::size_t index = 0; index < devices.size(); ++index) {
                hardware_monitor::DeviceSnapshot snapshot{};
                devices[index]->PollTelemetry(snapshot);
                if (index != 0) result << ',';
                result << "{\"name\":\"" << devices[index]->GetName()
                       << "\",\"vid\":" << devices[index]->GetVID()
                       << ",\"pid\":" << devices[index]->GetPID()
                       << ",\"type\":" << static_cast<int>(devices[index]->GetType())
                       << ",\"connected\":" << (snapshot.connected ? "true" : "false") << '}';
            }
            result << "]}";
            return result.str();
        }
        if (command.rfind("set-fan ", 0) == 0) {
            const std::string commandText(command);
            unsigned int vid = 0;
            unsigned int pid = 0;
            unsigned int duty = 0;
            if (sscanf_s(commandText.c_str() + 8, "%x:%x %u", &vid, &pid, &duty) != 3
                || duty > 100) {
                return std::string("{\"ok\":false}");
            }
            hardware_monitor::DeviceSettings settings{};
            settings.pwmDutyPercent = static_cast<std::uint8_t>(duty);
            bool applied = false;
            for (const auto& device : hid.ActiveDevices()) {
                if (device->GetVID() == vid && device->GetPID() == pid) {
                    applied = device->ApplyProfile(settings) || applied;
                }
            }
            return applied ? std::string("{\"ok\":true}") : std::string("{\"ok\":false}");
        }
        if (command.rfind("set-rgb ", 0) == 0) {
            unsigned int vid = 0, pid = 0, zone = 0, mode = 0;
            unsigned int red = 0, green = 0, blue = 0;
            const std::string commandText(command);
            if (sscanf_s(commandText.c_str() + 8, "%x:%x %u %u %u %u %u",
                         &vid, &pid, &zone, &mode, &red, &green, &blue) != 7
                || zone > 255 || mode > 255 || red > 255 || green > 255 || blue > 255) {
                return std::string("{\"ok\":false}");
            }
            hardware_monitor::DeviceSettings settings{};
            settings.rgbEnabled = true;
            settings.rgbZone = static_cast<std::uint8_t>(zone);
            settings.rgbMode = static_cast<std::uint8_t>(mode);
            settings.rgbRed = static_cast<std::uint8_t>(red);
            settings.rgbGreen = static_cast<std::uint8_t>(green);
            settings.rgbBlue = static_cast<std::uint8_t>(blue);
            bool applied = false;
            for (const auto& device : hid.ActiveDevices()) {
                if (device->GetVID() == vid && device->GetPID() == pid
                    && device->GetType() == hardware_monitor::DeviceType::LightingController) {
                    applied = device->ApplyProfile(settings) || applied;
                }
            }
            return applied ? std::string("{\"ok\":true}") : std::string("{\"ok\":false}");
        }
        return std::string("{\"error\":\"unknown command\"}");
    };
    hardware_monitor::IpcServer ipc(commandHandler);
    const auto httpSettings = config.Snapshot();
    hardware_monitor::HttpServer httpServer(
        [&sampleMutex, &latest] {
            std::lock_guard lock(sampleMutex);
            return hardware_monitor::HttpServer::MetricsFromSnapshot(
                ServiceStatusJson(latest));
        },
        [&sampleMutex, &latest] {
            std::lock_guard lock(sampleMutex);
            return ServiceStatusJson(latest);
        },
        httpSettings.httpPort, NarrowAscii(httpSettings.httpBind.c_str()),
        httpSettings.websocketIntervalMilliseconds, commandHandler,
        NarrowAscii(httpSettings.httpAuthToken.c_str()),
        NarrowAscii(httpSettings.httpAllowedOrigins.c_str()));
    telemetry.Start();
    ipc.Start();
    if (httpSettings.enableHttpServer) httpServer.Start();
    WaitForSingleObject(stopEvent, INFINITE);
    ipc.Stop();
    httpServer.Stop();
    telemetry.Stop();
    frameTracker.Stop();
    config.Save();
    return 0;
}

DWORD WINAPI ServiceControlHandler(DWORD control, DWORD, void*, void*) {
    if ((control == SERVICE_CONTROL_STOP || control == SERVICE_CONTROL_SHUTDOWN) && g_serviceStopEvent) {
        SetEvent(g_serviceStopEvent);
        SetServiceState(SERVICE_STOP_PENDING);
    }
    return NO_ERROR;
}

void WINAPI ServiceMain(DWORD, LPWSTR*) {
    g_serviceStatusHandle = RegisterServiceCtrlHandlerExW(
        kServiceName, ServiceControlHandler, nullptr);
    if (!g_serviceStatusHandle) {
        return;
    }
    g_serviceStatus = {};
    g_serviceStatus.dwServiceType = SERVICE_WIN32_OWN_PROCESS;
    g_serviceStatus.dwControlsAccepted = 0;
    SetServiceState(SERVICE_START_PENDING);
    g_serviceStopEvent = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    if (!g_serviceStopEvent) {
        SetServiceState(SERVICE_STOPPED, GetLastError());
        return;
    }
    SetServiceState(SERVICE_RUNNING);
    RunHeadlessRuntime(g_serviceStopEvent);
    CloseHandle(g_serviceStopEvent);
    g_serviceStopEvent = nullptr;
    SetServiceState(SERVICE_STOPPED);
}

bool TryRunAsService() {
    SERVICE_TABLE_ENTRYW table[] = {
        {const_cast<LPWSTR>(kServiceName), ServiceMain},
        {nullptr, nullptr}
    };
    if (StartServiceCtrlDispatcherW(table)) {
        return true;
    }
    return GetLastError() != ERROR_FAILED_SERVICE_CONTROLLER_CONNECT;
}

} // namespace

int WINAPI wWinMain(HINSTANCE, HINSTANCE, PWSTR, int) {
    hardware_monitor::CrashHandler::Install();
    int argumentCount = 0;
    wchar_t** arguments = CommandLineToArgvW(GetCommandLineW(), &argumentCount);
    if (arguments) {
        if (argumentCount > 1) {
            int result = 0;
            if (argumentCount == 2 && std::wstring(arguments[1]) == L"--install-service") {
                result = InstallService();
            } else if (argumentCount == 2 && std::wstring(arguments[1]) == L"--uninstall-service") {
                result = UninstallService();
            } else if (argumentCount >= 2 && (std::wstring(arguments[1]) == L"--verify"
                       || std::wstring(arguments[1]) == L"--release-check")) {
                AttachToParentConsole();
                bool releaseCheck = false;
                for (int index = 1; index < argumentCount; ++index) {
                    if (std::wstring(arguments[index]) == L"--release-check") {
                        releaseCheck = true;
                    }
                }
                result = hardware_monitor::RunVerificationHarness(releaseCheck);
            } else if (argumentCount == 2 && std::wstring(arguments[1]) == L"--monitor") {
                AttachToParentConsole();
                result = hardware_monitor::ConsoleMonitor{}.Run();
            } else if (argumentCount == 2 && std::wstring(arguments[1]) == L"--benchmark") {
                AttachToParentConsole();
                result = hardware_monitor::RunBenchmark();
            } else if (argumentCount == 3
                       && std::wstring(arguments[1]) == L"--analyze-session") {
                result = RunSessionAnalysis(arguments[2]);
            } else if (argumentCount == 3
                       && std::wstring(arguments[1]) == L"--graph-session") {
                result = RunSessionGraph(arguments[2]);
            } else if (argumentCount == 3
                       && std::wstring(arguments[1]) == L"--test-hid-polling") {
                result = RunInputPollingBenchmark(arguments[2]);
            } else if (argumentCount == 2
                       && std::wstring(arguments[1]) == L"--discover-hid") {
                result = RunHidDiscovery();
            } else if (argumentCount == 2
                       && std::wstring(arguments[1]) == L"--show-qr") {
                result = RunShowQr();
            } else {
                result = RunIpcClient(argumentCount, arguments);
            }
            LocalFree(arguments);
            return result;
        }
        LocalFree(arguments);
    }

    if (TryRunAsService()) {
        return 0;
    }

    HANDLE mutexHandle = CreateMutexW(nullptr, FALSE, L"Local\\HardwareMonitor_SingleInstance_Mutex");
    const DWORD mutexStatus = GetLastError();
    if (!mutexHandle) {
        return 1;
    }
    raii::UniqueHandle singleInstanceMutex(mutexHandle);
    if (mutexStatus == ERROR_ALREADY_EXISTS) {
        return 0;
    }

    hardware_monitor::Logger::Instance().Log(L"Hardware Monitor service startup.");

    hardware_monitor::ConfigManager configManager;
    if (!configManager.Load()) {
        hardware_monitor::Logger::Instance().Log(L"Configuration load failed.");
        MessageBoxW(nullptr, L"Failed to load Hardware Monitor configuration.",
                    L"Hardware Monitor", MB_OK | MB_ICONWARNING);
    }

    hardware_monitor::DriverBridge driverBridge;
    const auto tuningSettings = configManager.Snapshot();
    for (const auto& offset : tuningSettings.voltageCurveOffsets) {
        driverBridge.ApplyVoltageCurveOffset(offset, tuningSettings.unsafePowerTuningOverride);
    }
    driverBridge.ApplyPowerLimits(tuningSettings.powerLimits);

    hardware_monitor::HIDManager hidManager;
    hardware_monitor::Notifier notifier;
    hardware_monitor::SharedMemoryTelemetry sharedMemory;
    hardware_monitor::SessionRecorder sessionRecorder;
    hardware_monitor::FrameTimeTracker frameTracker;
    frameTracker.Start();
    hardware_monitor::PluginManager plugins;
    plugins.LoadDirectory(configManager.Path().parent_path() / L"plugins");
    hardware_monitor::TrayApplication trayApplication(
        hidManager, configManager, notifier, sharedMemory, sessionRecorder);
    if (!trayApplication.IsReady()) {
        hardware_monitor::Logger::Instance().Log(L"Tray application initialization failed.");
        MessageBoxW(nullptr, L"Failed to initialize the system tray application.",
                    L"Hardware Monitor", MB_OK | MB_ICONERROR);
        return 1;
    }
    hardware_monitor::RuleEngine ruleEngine(
        configManager.Path(),
        [&trayApplication](std::string_view action) {
            trayApplication.HandleIpcCommand(action);
        });
    ruleEngine.Load();

    hardware_monitor::TelemetryManager telemetryManager(
        [&trayApplication, &plugins, &frameTracker, &ruleEngine, &hidManager](
            const hardware_monitor::TelemetrySample& sample) {
            auto publishedSample = sample;
            const auto frameMetrics = frameTracker.Snapshot();
            publishedSample.framesPerSecond = frameMetrics.framesPerSecond;
            publishedSample.frameTimeMilliseconds = frameMetrics.frameTimeMilliseconds;
            publishedSample.onePercentLowFps = frameMetrics.onePercentLowFps;
            publishedSample.zeroPointOnePercentLowFps = frameMetrics.zeroPointOnePercentLowFps;
            publishedSample.displayLatencyMilliseconds = frameMetrics.displayLatencyMilliseconds;
            publishedSample.fanRpm.clear();
            for (const auto& device : hidManager.ActiveDevices()) {
                if (device->GetType() != hardware_monitor::DeviceType::FanController
                    && device->GetType() != hardware_monitor::DeviceType::PumpNode) {
                    continue;
                }
                hardware_monitor::DeviceSnapshot deviceSnapshot{};
                if (device->PollTelemetry(deviceSnapshot)) {
                    publishedSample.fanRpm.push_back(deviceSnapshot.rpm);
                }
            }
            trayApplication.UpdateTelemetry(publishedSample);
            ruleEngine.Evaluate(publishedSample, {}, std::chrono::seconds(0));
            plugins.OnPollTelemetry(hardware_monitor::PluginTelemetry{
                publishedSample.cpuUsagePercent, publishedSample.gpuUtilizationPercent,
                publishedSample.packageTemperatureCelsius});
        },
        std::chrono::milliseconds(configManager.Snapshot().pollingIntervalMilliseconds));
    telemetryManager.SetFanCurve(configManager.Snapshot().fanCurves);
    telemetryManager.SetFanDutyCallback([&trayApplication](std::size_t, std::uint8_t duty) {
        trayApplication.HandleIpcCommand("set-fan-all " + std::to_string(duty));
    });
    trayApplication.SetPowerEventHandler([&hidManager, &telemetryManager, &trayApplication,
                                          &configManager](
                                             bool resumed) {
        if (!resumed) {
            hidManager.Pause();
            return;
        }
        hidManager.Resume();
        telemetryManager.RequestReinitialize();
        trayApplication.ApplyProfile(
            configManager.Snapshot().rapidTriggerTenthsOfMillimeter <= 2
                ? hardware_monitor::ProfilePreset::Gaming
                : hardware_monitor::ProfilePreset::Productivity);
    });
    telemetryManager.Start();

    auto commandHandler = [&trayApplication, &telemetryManager, &configManager, &driverBridge](
                              std::string_view command) {
        if (const auto tuningResponse = HandleCurveOffsetCommand(driverBridge, command);
            !tuningResponse.empty()) {
            return tuningResponse;
        }
        const std::string response = trayApplication.HandleIpcCommand(command);
        if (command.rfind("set-fan-curve ", 0) == 0
            && response.find("\"ok\":true") != std::string::npos) {
            telemetryManager.SetFanCurve(configManager.Snapshot().fanCurves);
        }
        return response;
    };
    hardware_monitor::IpcServer ipcServer(commandHandler);
    const auto httpSettings = configManager.Snapshot();
    hardware_monitor::HttpServer httpServer(
        [&trayApplication] {
            return hardware_monitor::HttpServer::MetricsFromSnapshot(
                trayApplication.GetStatusJson());
        },
        [&trayApplication] { return trayApplication.GetStatusJson(); },
        httpSettings.httpPort, NarrowAscii(httpSettings.httpBind.c_str()),
        httpSettings.websocketIntervalMilliseconds, commandHandler,
        NarrowAscii(httpSettings.httpAuthToken.c_str()),
        NarrowAscii(httpSettings.httpAllowedOrigins.c_str()));
    ipcServer.Start();
    if (httpSettings.enableHttpServer) {
        httpServer.Start();
    }

    hardware_monitor::ProfileManager profileManager(
        configManager,
        [&trayApplication](hardware_monitor::ProfilePreset profile) {
            trayApplication.ApplyProfile(profile);
        });
    profileManager.Start();

    MSG message{};
    while (GetMessageW(&message, nullptr, 0, 0) > 0) {
        TranslateMessage(&message);
        DispatchMessageW(&message);
    }

    profileManager.Stop();
    ipcServer.Stop();
    httpServer.Stop();
    telemetryManager.Stop();
    frameTracker.Stop();
    configManager.Save();
    hardware_monitor::Logger::Instance().Log(L"Hardware Monitor service shutdown.");
    return 0;
}
