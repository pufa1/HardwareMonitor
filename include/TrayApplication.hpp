#pragma once

#include <atomic>
#include <cstdint>
#include <mutex>
#include <string>
#include <string_view>
#include <functional>

#include <windows.h>

#include "ConfigManager.hpp"
#include "HIDManager.hpp"
#include "Notifier.hpp"
#include "SharedMemory.hpp"
#include "SessionRecorder.hpp"
#include "TelemetryManager.hpp"

namespace hardware_monitor {

class TrayApplication {
public:
    TrayApplication(HIDManager& hidManager, ConfigManager& configManager,
                    Notifier& notifier, SharedMemoryTelemetry& sharedMemory,
                    SessionRecorder& sessionRecorder);
    ~TrayApplication();

    TrayApplication(const TrayApplication&) = delete;
    TrayApplication& operator=(const TrayApplication&) = delete;

    bool IsReady() const noexcept;
    void UpdateTelemetry(const TelemetrySample& sample);
    void ApplyProfile(ProfilePreset profile);
    void SetPowerEventHandler(std::function<void(bool)> handler);
    static bool IsSuspendPowerEvent(WPARAM event) noexcept;
    static bool IsResumePowerEvent(WPARAM event) noexcept;
    std::string GetStatusJson() const;
    std::string HandleIpcCommand(std::string_view command);

private:
    static constexpr UINT kTrayEventMessage = WM_USER + 1;
    static constexpr UINT kTelemetryUpdatedMessage = WM_USER + 2;
    static constexpr UINT kApplyRapidTriggerCommand = 1001;
    static constexpr UINT kApplyLodCommand = 1002;
    static constexpr UINT kExitCommand = 1003;
    static constexpr UINT kStatusCommand = 1004;
    static constexpr UINT kStartWithWindowsCommand = 1005;
    static constexpr UINT kToggleRecordingCommand = 1006;
    static constexpr UINT kGamingProfileCommand = 1101;
    static constexpr UINT kProductivityProfileCommand = 1102;
    static constexpr int kGamingProfile = 0;
    static constexpr int kProductivityProfile = 1;

    struct TrayIcon {
        NOTIFYICONDATAW data{};
        bool installed = false;

        bool Install(HWND window);
        void Remove() noexcept;
        void UpdateTooltip(const std::wstring& tooltip);
        ~TrayIcon();
    };

    struct MessageWindow {
        HWND handle = nullptr;

        void Destroy() noexcept;
        ~MessageWindow();
    };

    struct DeviceNotification {
        HDEVNOTIFY handle = nullptr;

        bool Register(HWND window);
        void Unregister() noexcept;
        ~DeviceNotification();
    };

    static LRESULT CALLBACK WndProc(HWND window, UINT message, WPARAM wParam, LPARAM lParam);
    static ATOM RegisterWindowClass();

    bool CreateMessageWindow();
    void HandleTrayEvent(UINT event);
    void HandleDeviceChange(WPARAM event, LPARAM data);
    void ShowContextMenu();
    void HandleCommand(UINT command);
    void RefreshTooltip();
    void ApplyRapidTriggerProfile();
    void ApplyLodProfile();
    void ApplyConfiguredProfiles();
    void ToggleStartWithWindows();
    void SwitchProfile(int profile);
    void RegisterGlobalHotkeys();
    void UnregisterGlobalHotkeys();
    void RequestExit();

    HIDManager& hidManager_;
    ConfigManager& configManager_;
    Notifier& notifier_;
    SharedMemoryTelemetry& sharedMemory_;
    SessionRecorder& sessionRecorder_;
    MessageWindow messageWindow_;
    TrayIcon trayIcon_;
    DeviceNotification deviceNotification_;
    UINT taskbarCreatedMessage_ = 0;
    TelemetrySample latestSample_{};
    mutable std::mutex telemetryMutex_;
    std::atomic<int> activeProfile_{kProductivityProfile};
    std::atomic_bool cpuWarningActive_{false};
    std::atomic_bool gpuWarningActive_{false};
    bool ready_ = false;
    std::function<void(bool)> powerEventHandler_;
};

} // namespace hardware_monitor
