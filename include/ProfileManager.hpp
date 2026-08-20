#pragma once

#include <functional>
#include <stop_token>
#include <string>
#include <thread>

#include "ConfigManager.hpp"

namespace hardware_monitor {

class ProfileManager {
public:
    using ProfileCallback = std::function<void(ProfilePreset)>;

    ProfileManager(const ConfigManager& configManager, ProfileCallback callback);
    ~ProfileManager();

    ProfileManager(const ProfileManager&) = delete;
    ProfileManager& operator=(const ProfileManager&) = delete;

    void Start();
    void Stop();

private:
    void Monitor(std::stop_token stopToken);
    static std::wstring GetForegroundExecutable();
    static std::wstring NormalizeName(std::wstring value);

    const ConfigManager& configManager_;
    ProfileCallback callback_;
    std::jthread monitorThread_;
};

} // namespace hardware_monitor
