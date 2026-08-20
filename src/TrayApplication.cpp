#include "TrayApplication.hpp"

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <cstdio>
#include <iomanip>
#include <sstream>

#include <dbt.h>
#include <hidclass.h>
#include <hidsdi.h>
#include <shellapi.h>

#include "Logger.hpp"
#include "HttpServer.hpp"
#include "Watchdog.hpp"

namespace hardware_monitor {
namespace {

constexpr wchar_t kWindowClassName[] = L"HardwareMonitor.TrayWindow";
constexpr wchar_t kWindowTitle[] = L"Hardware Monitor";
constexpr GUID kHidInterfaceGuid{
    0x4D1E55B2L, 0xF16F, 0x11CF, {0x88, 0xCB, 0x00, 0x11, 0x11, 0x00, 0x00, 0x30}};

std::wstring FormatTooltip(const TelemetrySample& sample) {
    constexpr double bytesPerMegabyte = 1024.0 * 1024.0;
    std::wostringstream tooltip;
    tooltip << std::fixed << std::setprecision(1)
            << L"CPU: " << sample.cpuUsagePercent << L"% | RAM free: "
            << sample.availableMemoryBytes / bytesPerMegabyte << L" MB | Temp: "
            << sample.packageTemperatureCelsius << L" C";
    return tooltip.str();
}

std::wstring FormatMenuStatus(const TelemetrySample& sample) {
    constexpr double bytesPerMegabyte = 1024.0 * 1024.0;
    std::wostringstream status;
    status << std::fixed << std::setprecision(1)
           << L"CPU " << sample.cpuUsagePercent << L"% | RAM free "
           << sample.availableMemoryBytes / bytesPerMegabyte << L" MB";
    return status.str();
}

class PopupMenu {
public:
    PopupMenu() : handle_(CreatePopupMenu()) {}
    ~PopupMenu() {
        if (handle_) {
            DestroyMenu(handle_);
        }
    }

    PopupMenu(const PopupMenu&) = delete;
    PopupMenu& operator=(const PopupMenu&) = delete;

    HMENU get() const noexcept {
        return handle_;
    }

    HMENU release() noexcept {
        HMENU handle = handle_;
        handle_ = nullptr;
        return handle;
    }

private:
    HMENU handle_ = nullptr;
};

} // namespace

bool TrayApplication::TrayIcon::Install(HWND window) {
    data = {};
    data.cbSize = sizeof(data);
    data.hWnd = window;
    data.uID = 1;
    data.uFlags = NIF_MESSAGE | NIF_ICON | NIF_TIP;
    data.uCallbackMessage = TrayApplication::kTrayEventMessage;
    data.hIcon = LoadIconW(nullptr, MAKEINTRESOURCEW(32512));
    wcscpy_s(data.szTip, L"Hardware Monitor");

    installed = Shell_NotifyIconW(NIM_ADD, &data) == TRUE;
    if (installed) {
        data.uVersion = NOTIFYICON_VERSION_4;
        Shell_NotifyIconW(NIM_SETVERSION, &data);
    }
    return installed;
}

void TrayApplication::TrayIcon::Remove() noexcept {
    if (installed) {
        Shell_NotifyIconW(NIM_DELETE, &data);
        installed = false;
    }
}

void TrayApplication::TrayIcon::UpdateTooltip(const std::wstring& tooltip) {
    if (!installed) {
        return;
    }
    wcsncpy_s(data.szTip, tooltip.c_str(), _TRUNCATE);
    data.uFlags = NIF_TIP;
    Shell_NotifyIconW(NIM_MODIFY, &data);
}

TrayApplication::TrayIcon::~TrayIcon() {
    Remove();
}

void TrayApplication::MessageWindow::Destroy() noexcept {
    if (handle) {
        DestroyWindow(handle);
        handle = nullptr;
    }
}

TrayApplication::MessageWindow::~MessageWindow() {
    Destroy();
}

bool TrayApplication::DeviceNotification::Register(HWND window) {
    DEV_BROADCAST_DEVICEINTERFACE_W filter{};
    filter.dbcc_size = sizeof(filter);
    filter.dbcc_devicetype = DBT_DEVTYP_DEVICEINTERFACE;
    filter.dbcc_classguid = kHidInterfaceGuid;
    handle = RegisterDeviceNotificationW(window, &filter, DEVICE_NOTIFY_WINDOW_HANDLE);
    return handle != nullptr;
}

void TrayApplication::DeviceNotification::Unregister() noexcept {
    if (handle) {
        UnregisterDeviceNotification(handle);
        handle = nullptr;
    }
}

TrayApplication::DeviceNotification::~DeviceNotification() {
    Unregister();
}

TrayApplication::TrayApplication(HIDManager& hidManager, ConfigManager& configManager,
                                 Notifier& notifier, SharedMemoryTelemetry& sharedMemory,
                                 SessionRecorder& sessionRecorder)
    : hidManager_(hidManager), configManager_(configManager), notifier_(notifier),
      sharedMemory_(sharedMemory), sessionRecorder_(sessionRecorder) {
    taskbarCreatedMessage_ = RegisterWindowMessageW(L"TaskbarCreated");
    const auto configuration = configManager_.Snapshot();
    activeProfile_.store(configuration.rapidTriggerTenthsOfMillimeter == 2
        ? kGamingProfile : configuration.rapidTriggerTenthsOfMillimeter == 10
        ? kProductivityProfile : -1);
    ready_ = CreateMessageWindow()
        && trayIcon_.Install(messageWindow_.handle)
        && deviceNotification_.Register(messageWindow_.handle);
    if (ready_) {
        notifier_.Attach(messageWindow_.handle);
        RegisterGlobalHotkeys();
    }
    if (!ready_) {
        messageWindow_.Destroy();
    }
}

TrayApplication::~TrayApplication() {
    UnregisterGlobalHotkeys();
    ready_ = false;
}

bool TrayApplication::IsReady() const noexcept {
    return ready_;
}

void TrayApplication::SetPowerEventHandler(std::function<void(bool)> handler) {
    powerEventHandler_ = std::move(handler);
}

bool TrayApplication::IsSuspendPowerEvent(WPARAM event) noexcept {
    return event == PBT_APMSUSPEND;
}

bool TrayApplication::IsResumePowerEvent(WPARAM event) noexcept {
    return event == PBT_APMRESUMEAUTOMATIC || event == PBT_APMRESUMESUSPEND
        || event == PBT_POWERSETTINGCHANGE;
}

void TrayApplication::UpdateTelemetry(const TelemetrySample& sample) {
    TelemetrySample publishedSample = sample;
    publishedSample.hidErrorCount = hidManager_.ErrorCount();
    if (hidManager_.CommunicationHealthy()) {
        publishedSample.healthFlags |= HealthHidOnline;
    } else {
        publishedSample.healthFlags &= ~HealthHidOnline;
    }
    {
        std::lock_guard lock(telemetryMutex_);
        latestSample_ = publishedSample;
    }

    if (messageWindow_.handle) {
        PostMessageW(messageWindow_.handle, kTelemetryUpdatedMessage, 0, 0);
    }

    const auto configuration = configManager_.Snapshot();
    const auto devices = hidManager_.EnumerateDevices();
    std::vector<SharedTargetState> targetStates;
    targetStates.reserve(configuration.targets.size());
    for (const auto& target : configuration.targets) {
        const bool connected = std::any_of(devices.begin(), devices.end(),
            [&target](const HidDeviceInfo& device) {
                return device.vendorId == target.vendorId && device.productId == target.productId;
            });
        targetStates.push_back(SharedTargetState{
            target.vendorId, target.productId, static_cast<std::uint8_t>(connected ? 1 : 0), 0});
    }
    sharedMemory_.Publish(publishedSample, configuration.rapidTriggerTenthsOfMillimeter,
                          configuration.lodLevel, targetStates);
    sessionRecorder_.Record(publishedSample, configuration.rapidTriggerTenthsOfMillimeter,
                            configuration.lodLevel, targetStates);
    const auto& lightingDevices = hidManager_.ActiveDevices();
    const double thermalRatio = std::clamp(
        (publishedSample.packageTemperatureCelsius - 40.0) / 60.0, 0.0, 1.0);
    DeviceSettings reactiveLighting{};
    reactiveLighting.rgbEnabled = true;
    reactiveLighting.rgbMode = 3;
    reactiveLighting.rgbRed = static_cast<std::uint8_t>(thermalRatio * 255.0);
    reactiveLighting.rgbGreen = static_cast<std::uint8_t>((1.0 - thermalRatio) * 255.0);
    for (const auto& device : lightingDevices) {
        if (device->GetType() == DeviceType::LightingController) {
            device->ApplyProfile(reactiveLighting);
        }
    }

    const bool cpuWarning = sample.cpuUsagePercent >= configuration.cpuWarningPercent;
    const bool gpuWarning = sample.gpuUtilizationPercent >= configuration.gpuWarningPercent;
    if (cpuWarning && !cpuWarningActive_.exchange(true)) {
        notifier_.Notify(L"Hardware Monitor", L"CPU load warning threshold exceeded.", NIIF_WARNING);
    } else if (!cpuWarning) {
        cpuWarningActive_.store(false);
    }
    if (gpuWarning && !gpuWarningActive_.exchange(true)) {
        notifier_.Notify(L"Hardware Monitor", L"GPU 3D load warning threshold exceeded.", NIIF_WARNING);
    } else if (!gpuWarning) {
        gpuWarningActive_.store(false);
    }
}

void TrayApplication::ApplyProfile(ProfilePreset profile) {
    SwitchProfile(profile == ProfilePreset::Gaming ? kGamingProfile : kProductivityProfile);
}

ATOM TrayApplication::RegisterWindowClass() {
    static ATOM windowClass = [] {
        WNDCLASSEXW windowClassData{};
        windowClassData.cbSize = sizeof(windowClassData);
        windowClassData.hInstance = GetModuleHandleW(nullptr);
        windowClassData.lpfnWndProc = &TrayApplication::WndProc;
        windowClassData.lpszClassName = kWindowClassName;
        return RegisterClassExW(&windowClassData);
    }();
    return windowClass;
}

bool TrayApplication::CreateMessageWindow() {
    if (RegisterWindowClass() == 0) {
        return false;
    }

    messageWindow_.handle = CreateWindowExW(
        0, kWindowClassName, kWindowTitle, 0, 0, 0, 0, 0, HWND_MESSAGE,
        nullptr, GetModuleHandleW(nullptr), this);
    return messageWindow_.handle != nullptr;
}

LRESULT CALLBACK TrayApplication::WndProc(HWND window, UINT message, WPARAM wParam, LPARAM lParam) {
    auto* application = reinterpret_cast<TrayApplication*>(
        GetWindowLongPtrW(window, GWLP_USERDATA));

    if (message == WM_NCCREATE) {
        const auto* createData = reinterpret_cast<const CREATESTRUCTW*>(lParam);
        application = static_cast<TrayApplication*>(createData->lpCreateParams);
        SetWindowLongPtrW(window, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(application));
    }

    if (application) {
        if (message == application->taskbarCreatedMessage_) {
            application->trayIcon_.Remove();
            application->trayIcon_.Install(window);
            application->RefreshTooltip();
            return 0;
        }
        if (message == kTrayEventMessage) {
            application->HandleTrayEvent(static_cast<UINT>(lParam));
            return 0;
        }
        if (message == kTelemetryUpdatedMessage) {
            application->RefreshTooltip();
            return 0;
        }
        if (message == WM_DEVICECHANGE) {
            application->HandleDeviceChange(wParam, lParam);
            return TRUE;
        }
        if (message == WM_POWERBROADCAST) {
            if (IsSuspendPowerEvent(wParam)) {
                Logger::Instance().Log(L"System suspend detected; pausing telemetry peripherals.");
                application->sessionRecorder_.Flush();
                if (application->powerEventHandler_) application->powerEventHandler_(false);
                return TRUE;
            }
            if (IsResumePowerEvent(wParam)) {
                Logger::Instance().Log(L"System resume/power setting change detected.");
                if (application->powerEventHandler_) application->powerEventHandler_(true);
                application->ApplyConfiguredProfiles();
                return TRUE;
            }
        }
        if (message == WM_HOTKEY) {
            if (wParam == 1) {
                application->SwitchProfile(kGamingProfile);
            } else if (wParam == 2) {
                application->SwitchProfile(kProductivityProfile);
            } else if (wParam == 3) {
                application->sessionRecorder_.Toggle();
            }
            return 0;
        }
        if (message == WM_COMMAND) {
            application->HandleCommand(LOWORD(wParam));
            return 0;
        }
        if (message == WM_CLOSE) {
            DestroyWindow(window);
            return 0;
        }
        if (message == WM_DESTROY) {
            PostQuitMessage(0);
            return 0;
        }
    }

    return DefWindowProcW(window, message, wParam, lParam);
}

void TrayApplication::HandleTrayEvent(UINT event) {
    if (event == WM_RBUTTONUP || event == WM_CONTEXTMENU) {
        ShowContextMenu();
    } else if (event == WM_LBUTTONUP) {
        RefreshTooltip();
    }
}

void TrayApplication::HandleDeviceChange(WPARAM event, LPARAM data) {
    if (event != DBT_DEVICEARRIVAL && event != DBT_DEVICEREMOVECOMPLETE) {
        return;
    }

    const auto* header = data != 0
        ? reinterpret_cast<const DEV_BROADCAST_HDR*>(data) : nullptr;
    if (header) {
        if (header->dbch_devicetype != DBT_DEVTYP_DEVICEINTERFACE) {
            return;
        }
    }

    std::wostringstream eventLog;
    eventLog << L"HID device "
             << (event == DBT_DEVICEARRIVAL ? L"arrival" : L"removal");
    if (header && header->dbch_devicetype == DBT_DEVTYP_DEVICEINTERFACE) {
        const auto* interfaceData = reinterpret_cast<const DEV_BROADCAST_DEVICEINTERFACE_W*>(data);
        if (interfaceData->dbcc_name[0] != L'\0') {
            eventLog << L": " << interfaceData->dbcc_name;
        }
    }
    Logger::Instance().Log(eventLog.str());
    hidManager_.RefreshDrivers();
    notifier_.Notify(L"Hardware Monitor",
                     event == DBT_DEVICEARRIVAL
                         ? L"Target device connected."
                         : L"Target device disconnected.",
                     event == DBT_DEVICEARRIVAL ? NIIF_INFO : NIIF_WARNING);

    if (event == DBT_DEVICEARRIVAL) {
        const auto devices = hidManager_.EnumerateDevices();
        for (const auto& target : configManager_.Snapshot().targets) {
            const bool matched = std::any_of(devices.begin(), devices.end(),
                [&target](const HidDeviceInfo& device) {
                    return device.vendorId == target.vendorId && device.productId == target.productId;
                });
            std::wostringstream matchLog;
            matchLog << L"HID target VID_" << std::hex << target.vendorId
                     << L" PID_" << target.productId << L" matched="
                     << (matched ? L"true" : L"false");
            Logger::Instance().Log(matchLog.str());
        }
        ApplyConfiguredProfiles();
    }
}

void TrayApplication::ShowContextMenu() {
    PopupMenu menu;
    if (!menu.get()) {
        return;
    }

    TelemetrySample sample;
    {
        std::lock_guard lock(telemetryMutex_);
        sample = latestSample_;
    }

    const std::wstring status = FormatMenuStatus(sample);
    AppendMenuW(menu.get(), MF_STRING | MF_DISABLED | MF_GRAYED, kStatusCommand, status.c_str());
    AppendMenuW(menu.get(), MF_SEPARATOR, 0, nullptr);
    AppendMenuW(menu.get(), MF_STRING, kApplyRapidTriggerCommand, L"Apply Rapid Trigger profile");
    AppendMenuW(menu.get(), MF_STRING, kApplyLodCommand, L"Apply LOD profile");
    AppendMenuW(menu.get(), MF_SEPARATOR, 0, nullptr);
    PopupMenu profiles;
    if (profiles.get()) {
        const int activeProfile = activeProfile_.load();
        AppendMenuW(profiles.get(), MF_STRING | (activeProfile == kGamingProfile ? MF_CHECKED : 0),
                    kGamingProfileCommand, L"Gaming (0.2 mm)");
        AppendMenuW(profiles.get(), MF_STRING | (activeProfile == kProductivityProfile ? MF_CHECKED : 0),
                    kProductivityProfileCommand, L"Productivity (1.0 mm)");
        AppendMenuW(menu.get(), MF_POPUP, reinterpret_cast<UINT_PTR>(profiles.release()), L"Profiles");
    }
    AppendMenuW(menu.get(), MF_SEPARATOR, 0, nullptr);
    const UINT startupFlags = MF_STRING
        | (configManager_.IsStartWithWindowsEnabled() ? MF_CHECKED : MF_UNCHECKED);
    AppendMenuW(menu.get(), startupFlags, kStartWithWindowsCommand, L"Start with Windows");
    AppendMenuW(menu.get(), MF_STRING | (sessionRecorder_.IsRecording() ? MF_CHECKED : 0),
                kToggleRecordingCommand, L"Record telemetry session");
    AppendMenuW(menu.get(), MF_SEPARATOR, 0, nullptr);
    AppendMenuW(menu.get(), MF_STRING, kExitCommand, L"Exit");

    POINT cursorPosition{};
    GetCursorPos(&cursorPosition);
    SetForegroundWindow(messageWindow_.handle);
    const UINT selected = TrackPopupMenu(
        menu.get(), TPM_RETURNCMD | TPM_NONOTIFY | TPM_RIGHTBUTTON,
        cursorPosition.x, cursorPosition.y, 0, messageWindow_.handle, nullptr);
    PostMessageW(messageWindow_.handle, WM_NULL, 0, 0);
    if (selected != 0) {
        HandleCommand(selected);
    }
}

void TrayApplication::HandleCommand(UINT command) {
    switch (command) {
    case kApplyRapidTriggerCommand:
        ApplyRapidTriggerProfile();
        break;
    case kApplyLodCommand:
        ApplyLodProfile();
        break;
    case kStartWithWindowsCommand:
        ToggleStartWithWindows();
        break;
    case kToggleRecordingCommand:
        sessionRecorder_.Toggle();
        break;
    case kGamingProfileCommand:
        SwitchProfile(kGamingProfile);
        break;
    case kProductivityProfileCommand:
        SwitchProfile(kProductivityProfile);
        break;
    case kExitCommand:
        RequestExit();
        break;
    default:
        break;
    }
}

void TrayApplication::RefreshTooltip() {
    TelemetrySample sample;
    {
        std::lock_guard lock(telemetryMutex_);
        sample = latestSample_;
    }
    trayIcon_.UpdateTooltip(FormatTooltip(sample));
}

void TrayApplication::ApplyRapidTriggerProfile() {
    const auto configuration = configManager_.Snapshot();
    const auto report = HIDManager::CreateKeyboardRapidTriggerReport(
        1, configuration.rapidTriggerTenthsOfMillimeter, configuration.persistOnboardProfiles);

    if (configuration.targets.empty()) {
        for (const auto& device : hidManager_.EnumerateDevices()) {
            hidManager_.SendFeatureReport(device, report.payload);
        }
    } else {
        for (const auto& target : configuration.targets) {
            if (!target.rapidTriggerEnabled) {
                continue;
            }
            for (const auto& device : hidManager_.EnumerateDevices(target.vendorId, target.productId)) {
                hidManager_.SendFeatureReport(device, report.payload);
            }
        }
    }
    configManager_.Save();
}

void TrayApplication::ApplyLodProfile() {
    const auto configuration = configManager_.Snapshot();
    const auto report = HIDManager::CreateMouseLodReport(
        1, configuration.lodLevel, configuration.persistOnboardProfiles);

    if (configuration.targets.empty()) {
        for (const auto& device : hidManager_.EnumerateDevices()) {
            hidManager_.SendFeatureReport(device, report.payload);
        }
    } else {
        for (const auto& target : configuration.targets) {
            if (!target.lodEnabled) {
                continue;
            }
            for (const auto& device : hidManager_.EnumerateDevices(target.vendorId, target.productId)) {
                hidManager_.SendFeatureReport(device, report.payload);
            }
        }
    }
    configManager_.Save();
}

void TrayApplication::ApplyConfiguredProfiles() {
    ApplyRapidTriggerProfile();
    ApplyLodProfile();
}

void TrayApplication::ToggleStartWithWindows() {
    const bool enabled = !configManager_.IsStartWithWindowsEnabled();
    if (configManager_.SetStartWithWindows(enabled)) {
        Logger::Instance().Log(enabled
            ? L"Start with Windows enabled."
            : L"Start with Windows disabled.");
    }
}

void TrayApplication::SwitchProfile(int profile) {
        const std::uint16_t sensitivity = profile == kGamingProfile ? 2 : 10;
        if (configManager_.SetRapidTriggerTenthsOfMillimeter(sensitivity)) {
            activeProfile_.store(profile);
            ApplyRapidTriggerProfile();
            Logger::Instance().Log(profile == kGamingProfile
                ? L"Gaming profile activated." : L"Productivity profile activated.");
            notifier_.Notify(L"Hardware Monitor",
                profile == kGamingProfile
                    ? L"Switched to Gaming Profile: RT 0.2mm"
                    : L"Switched to Productivity Profile: RT 1.0mm");
        }
}

void TrayApplication::RegisterGlobalHotkeys() {
        if (!RegisterHotKey(messageWindow_.handle, 1, MOD_CONTROL | MOD_SHIFT, VK_F11)) {
            Logger::Instance().Log(L"Failed to register the gaming profile hotkey.");
        }
        if (!RegisterHotKey(messageWindow_.handle, 2, MOD_CONTROL | MOD_SHIFT, VK_F12)) {
            Logger::Instance().Log(L"Failed to register the productivity profile hotkey.");
        }
        if (!RegisterHotKey(messageWindow_.handle, 3, MOD_CONTROL | MOD_SHIFT, VK_F9)) {
            Logger::Instance().Log(L"Failed to register the session recording hotkey.");
        }
}

void TrayApplication::UnregisterGlobalHotkeys() {
    if (messageWindow_.handle) {
        UnregisterHotKey(messageWindow_.handle, 1);
        UnregisterHotKey(messageWindow_.handle, 2);
        UnregisterHotKey(messageWindow_.handle, 3);
    }
}

std::string TrayApplication::GetStatusJson() const {
    constexpr double bytesPerMegabyte = 1024.0 * 1024.0;
    TelemetrySample sample;
    {
        std::lock_guard lock(telemetryMutex_);
        sample = latestSample_;
    }

    const auto configuration = configManager_.Snapshot();
    const auto devices = hidManager_.EnumerateDevices();
    std::ostringstream status;
    status << std::fixed << std::setprecision(2)
           << "{\"cpu_percent\":" << sample.cpuUsagePercent
           << ",\"ram_free_mb\":" << sample.availableMemoryBytes / bytesPerMegabyte
           << ",\"ram_total_mb\":" << sample.totalMemoryBytes / bytesPerMegabyte
           << ",\"gpu_percent\":" << sample.gpuUtilizationPercent
           << ",\"temperature_c\":" << sample.packageTemperatureCelsius
           << ",\"frametime_ms\":" << sample.frameTimeMilliseconds
           << ",\"fan_rpm\":[";
    for (std::size_t index = 0; index < sample.fanRpm.size(); ++index) {
        if (index != 0) status << ',';
        status << sample.fanRpm[index];
    }
    status << "],\"per_core\":[";
    for (std::size_t index = 0; index < sample.perCoreCpuUsagePercent.size(); ++index) {
        if (index != 0) {
            status << ',';
        }
        status << sample.perCoreCpuUsagePercent[index];
    }
    status << "],\"targets\":[";
    for (std::size_t index = 0; index < configuration.targets.size(); ++index) {
        const auto& target = configuration.targets[index];
        const bool connected = std::any_of(devices.begin(), devices.end(),
            [&target](const HidDeviceInfo& device) {
                return device.vendorId == target.vendorId && device.productId == target.productId;
            });
        if (index != 0) {
            status << ',';
        }
        status << "{\"vid\":" << target.vendorId
               << ",\"pid\":" << target.productId
               << ",\"connected\":" << (connected ? "true" : "false") << '}';
    }
    status << "]}";
    return status.str();
}

std::string TrayApplication::HandleIpcCommand(std::string_view command) {
    const std::string request(command);
    if (request == "status") {
        return GetStatusJson() + '\n';
    }
    if (request == "metrics") {
        return HttpServer::MetricsFromSnapshot(GetStatusJson());
    }
    if (request == "profile Gaming" || request == "profile Productivity") {
        SwitchProfile(request == "profile Gaming" ? kGamingProfile : kProductivityProfile);
        return "{\"ok\":true}\n";
    }
    if (request == "toggle_record") {
        const bool recording = sessionRecorder_.Toggle();
        return std::string("{\"recording\":") + (recording ? "true}\n" : "false}\n");
    }
    if (request.rfind("set-rgb ", 0) == 0) {
        unsigned int vid = 0;
        unsigned int pid = 0;
        unsigned int zone = 0;
        unsigned int mode = 0;
        unsigned int red = 0;
        unsigned int green = 0;
        unsigned int blue = 0;
        if (sscanf_s(request.c_str() + 8, "%x:%x %u %u %u %u %u",
                     &vid, &pid, &zone, &mode, &red, &green, &blue) != 7
            || zone > 255 || mode > 255 || red > 255 || green > 255 || blue > 255) {
            return "{\"ok\":false,\"error\":\"invalid RGB command\"}\n";
        }
        DeviceSettings settings{};
        settings.rgbEnabled = true;
        settings.rgbZone = static_cast<std::uint8_t>(zone);
        settings.rgbMode = static_cast<std::uint8_t>(mode);
        settings.rgbRed = static_cast<std::uint8_t>(red);
        settings.rgbGreen = static_cast<std::uint8_t>(green);
        settings.rgbBlue = static_cast<std::uint8_t>(blue);
        bool applied = false;
        for (const auto& device : hidManager_.ActiveDevices()) {
            if (device->GetVID() == vid && device->GetPID() == pid
                && device->GetType() == DeviceType::LightingController) {
                applied = device->ApplyProfile(settings) || applied;
            }
        }
        return applied ? "{\"ok\":true}\n" : "{\"ok\":false,\"error\":\"lighting device not found\"}\n";
    }

    if (request == "devices") {
        std::ostringstream result;
        result << "{\"devices\":[";
        const auto& devices = hidManager_.ActiveDevices();
        for (std::size_t index = 0; index < devices.size(); ++index) {
            DeviceSnapshot snapshot{};
            devices[index]->PollTelemetry(snapshot);
            if (index != 0) result << ',';
            result << "{\"name\":\"" << devices[index]->GetName()
                   << "\",\"vid\":" << devices[index]->GetVID()
                   << ",\"pid\":" << devices[index]->GetPID()
                   << ",\"type\":" << static_cast<int>(devices[index]->GetType())
                   << ",\"connected\":" << (snapshot.connected ? "true" : "false") << '}';
        }
        result << "]}\n";
        return result.str();
    }

    if (request.rfind("set-fan ", 0) == 0) {
        unsigned int vid = 0;
        unsigned int pid = 0;
        unsigned int duty = 0;
        if (sscanf_s(request.c_str() + 8, "%x:%x %u", &vid, &pid, &duty) != 3
            || duty > 100) {
            return "{\"ok\":false,\"error\":\"invalid fan command\"}\n";
        }
        DeviceSettings settings{};
        settings.pwmDutyPercent = static_cast<std::uint8_t>(duty);
        bool applied = false;
        for (const auto& device : hidManager_.ActiveDevices()) {
            if (device->GetVID() == vid && device->GetPID() == pid
                && (device->GetType() == DeviceType::FanController
                    || device->GetType() == DeviceType::PumpNode)) {
                applied = device->ApplyProfile(settings) || applied;
            }
        }
        return applied ? "{\"ok\":true}\n" : "{\"ok\":false,\"error\":\"device not found\"}\n";
    }

    if (request.rfind("set-fan-curve ", 0) == 0) {
        std::istringstream input(request.substr(14));
        FanCurveChannel channel{};
        std::string pointsText;
        double hysteresis = 3.0;
        unsigned int step = 10;
        if (!(input >> channel.name >> pointsText >> hysteresis >> step)
            || channel.name.empty() || step > 100) {
            return "{\"ok\":false,\"error\":\"invalid fan curve\"}\n";
        }
        std::istringstream points(pointsText);
        std::string point;
        try {
            while (std::getline(points, point, ',')) {
                const auto separator = point.find(':');
                if (separator == std::string::npos) {
                    return "{\"ok\":false,\"error\":\"invalid fan curve\"}\n";
                }
                const double temperature = std::stod(point.substr(0, separator));
                const auto duty = std::stoul(point.substr(separator + 1));
                if (temperature < -40.0 || temperature > 150.0 || duty > 100) {
                    return "{\"ok\":false,\"error\":\"invalid fan curve\"}\n";
                }
                channel.points.push_back(FanCurvePoint{
                    temperature, static_cast<std::uint8_t>(duty)});
            }
        } catch (const std::exception&) {
            return "{\"ok\":false,\"error\":\"invalid fan curve\"}\n";
        }
        channel.hysteresisCelsius = hysteresis;
        channel.maxStepUpPercent = static_cast<std::uint8_t>(step);
        return configManager_.SetFanCurve(std::move(channel))
            ? "{\"ok\":true}\n" : "{\"ok\":false,\"error\":\"configuration save failed\"}\n";
    }

    if (request.rfind("set-fan-all ", 0) == 0) {
        unsigned int duty = 0;
        if (sscanf_s(request.c_str() + 12, "%u", &duty) != 1 || duty > 100) {
            return "{\"ok\":false,\"error\":\"invalid fan command\"}\n";
        }
        DeviceSettings settings{};
        settings.pwmDutyPercent = static_cast<std::uint8_t>(duty);
        bool applied = false;
        for (const auto& device : hidManager_.ActiveDevices()) {
            if (device->GetType() == DeviceType::FanController
                || device->GetType() == DeviceType::PumpNode) {
                applied = device->ApplyProfile(settings) || applied;
            }
        }
        return applied ? "{\"ok\":true}\n" : "{\"ok\":false,\"error\":\"no cooling device\"}\n";
    }

    if (request.rfind("set-rgb-all ", 0) == 0) {
        const std::string mode(request.substr(12));
        DeviceSettings settings{};
        settings.rgbEnabled = true;
        settings.rgbMode = mode == "SolidRed" || mode == "solidred" ? 1 : 0;
        settings.rgbRed = settings.rgbMode == 1 ? 255 : 0;
        settings.rgbGreen = 0;
        settings.rgbBlue = 0;
        bool applied = false;
        for (const auto& device : hidManager_.ActiveDevices()) {
            if (device->GetType() == DeviceType::LightingController) {
                applied = device->ApplyProfile(settings) || applied;
            }
        }
        return applied ? "{\"ok\":true}\n" : "{\"ok\":false,\"error\":\"no lighting device\"}\n";
    }

    if (request.rfind("device-status ", 0) == 0) {
        unsigned int vid = 0;
        unsigned int pid = 0;
        if (sscanf_s(request.c_str() + 14, "%x:%x", &vid, &pid) != 2) {
            return "{\"ok\":false,\"error\":\"invalid device id\"}\n";
        }
        for (const auto& device : hidManager_.ActiveDevices()) {
            if (device->GetVID() == vid && device->GetPID() == pid) {
                DeviceSnapshot snapshot{};
                device->PollTelemetry(snapshot);
                std::ostringstream result;
                result << "{\"name\":\"" << device->GetName()
                       << "\",\"vid\":" << vid << ",\"pid\":" << pid
                       << ",\"connected\":" << (snapshot.connected ? "true" : "false")
                       << ",\"rpm\":" << snapshot.rpm
                       << ",\"health_flags\":" << snapshot.healthFlags << "}\n";
                return result.str();
            }
        }
        return "{\"ok\":false,\"error\":\"device not found\"}\n";
    }

    if (request.rfind("set --rt ", 0) == 0) {
        const std::string valueText = request.substr(9);
        char* end = nullptr;
        const double millimeters = std::strtod(valueText.c_str(), &end);
        if (end == valueText.c_str() || *end != '\0'
            || !std::isfinite(millimeters) || millimeters < 0.1 || millimeters > 6553.5) {
            return "{\"ok\":false,\"error\":\"invalid rapid trigger value\"}\n";
        }
        const auto tenths = static_cast<std::uint16_t>(std::lround(millimeters * 10.0));
        if (!configManager_.SetRapidTriggerTenthsOfMillimeter(tenths)) {
            return "{\"ok\":false,\"error\":\"configuration save failed\"}\n";
        }
        activeProfile_.store(tenths == 2 ? kGamingProfile : tenths == 10 ? kProductivityProfile : -1);
        ApplyRapidTriggerProfile();
        return "{\"ok\":true,\"rapid_trigger_tenths_mm\":" + std::to_string(tenths) + "}\n";
    }

    if (request.rfind("set --lod ", 0) == 0) {
        const std::string value = request.substr(10);
        std::uint8_t level = 0;
        if (value == "low") {
            level = 0;
        } else if (value == "medium") {
            level = 1;
        } else if (value == "high") {
            level = 2;
        } else {
            return "{\"ok\":false,\"error\":\"invalid lod value\"}\n";
        }
        if (!configManager_.SetLodLevel(level)) {
            return "{\"ok\":false,\"error\":\"configuration save failed\"}\n";
        }
        ApplyLodProfile();
        return "{\"ok\":true,\"lod\":\"" + value + "\"}\n";
    }

    if (request == "reload-config") {
        if (!configManager_.Load()) {
            return "{\"ok\":false,\"error\":\"configuration load failed\"}\n";
        }
        const auto configuration = configManager_.Snapshot();
        activeProfile_.store(configuration.rapidTriggerTenthsOfMillimeter == 2
            ? kGamingProfile : configuration.rapidTriggerTenthsOfMillimeter == 10
            ? kProductivityProfile : -1);
        ApplyConfiguredProfiles();
        return "{\"ok\":true}\n";
    }

    return "{\"ok\":false,\"error\":\"unknown command\"}\n";
}

void TrayApplication::RequestExit() {
    if (messageWindow_.handle) {
        PostMessageW(messageWindow_.handle, WM_CLOSE, 0, 0);
    }
}

} // namespace hardware_monitor
