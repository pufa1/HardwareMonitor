#include "ProfileManager.hpp"

#include <chrono>
#include <filesystem>
#include <utility>

#include <windows.h>

#include "Logger.hpp"
#include "WinRAII.hpp"

namespace hardware_monitor {

ProfileManager::ProfileManager(const ConfigManager& configManager, ProfileCallback callback)
    : configManager_(configManager), callback_(std::move(callback)) {}

ProfileManager::~ProfileManager() {
    Stop();
}

void ProfileManager::Start() {
    if (!monitorThread_.joinable()) {
        monitorThread_ = std::jthread([this](std::stop_token stopToken) { Monitor(stopToken); });
    }
}

void ProfileManager::Stop() {
    if (monitorThread_.joinable()) {
        monitorThread_.request_stop();
        monitorThread_.join();
    }
}

void ProfileManager::Monitor(std::stop_token stopToken) {
    std::wstring candidate;
    std::wstring appliedProcess;
    int candidateSamples = 0;
    ProfilePreset appliedProfile = ProfilePreset::Productivity;
    bool hasAppliedProfile = false;

    while (!stopToken.stop_requested()) {
        const std::wstring foreground = GetForegroundExecutable();
        if (foreground == candidate) {
            ++candidateSamples;
        } else {
            candidate = foreground;
            candidateSamples = 1;
        }

        if (candidateSamples >= 2 && candidate != appliedProcess) {
            ProfilePreset desired = ProfilePreset::Productivity;
            const auto configuration = configManager_.Snapshot();
            for (const auto& mapping : configuration.autoProfiles) {
                if (NormalizeName(mapping.executableName) == NormalizeName(candidate)) {
                    desired = mapping.profile;
                    break;
                }
            }

            if (!hasAppliedProfile || desired != appliedProfile) {
                if (callback_) {
                    callback_(desired);
                }
                appliedProfile = desired;
                hasAppliedProfile = true;
            }
            appliedProcess = candidate;
        }

        std::this_thread::sleep_for(std::chrono::milliseconds(250));
    }
}

std::wstring ProfileManager::GetForegroundExecutable() {
    const HWND foreground = GetForegroundWindow();
    if (!foreground) {
        return {};
    }

    DWORD processId = 0;
    GetWindowThreadProcessId(foreground, &processId);
    if (processId == 0) {
        return {};
    }

    raii::UniqueHandle process(OpenProcess(
        PROCESS_QUERY_LIMITED_INFORMATION, FALSE, processId));
    if (!process) {
        return {};
    }

    std::wstring path(MAX_PATH, L'\0');
    for (;;) {
        DWORD length = static_cast<DWORD>(path.size());
        if (QueryFullProcessImageNameW(process.get(), 0, path.data(), &length)) {
            path.resize(length);
            return std::filesystem::path(path).filename().wstring();
        }
        if (GetLastError() != ERROR_INSUFFICIENT_BUFFER || path.size() >= 32768) {
            return {};
        }
        path.resize(path.size() * 2);
    }
}

std::wstring ProfileManager::NormalizeName(std::wstring value) {
    for (wchar_t& character : value) {
        character = static_cast<wchar_t>(towlower(character));
    }
    return value;
}

} // namespace hardware_monitor
