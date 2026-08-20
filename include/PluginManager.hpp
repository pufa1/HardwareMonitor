#pragma once

#include <filesystem>
#include <memory>
#include <string>
#include <vector>

#include "IPlugin.hpp"

namespace hardware_monitor {

class PluginManager {
public:
    PluginManager();
    ~PluginManager();

    PluginManager(const PluginManager&) = delete;
    PluginManager& operator=(const PluginManager&) = delete;

    std::size_t LoadDirectory(const std::filesystem::path& directory);
    void OnPollTelemetry(const PluginTelemetry& telemetry) const noexcept;
    void Shutdown() noexcept;
    std::size_t LoadedCount() const noexcept;
    const std::vector<PluginDeviceDescriptor>& Devices() const noexcept;

private:
    struct Module;
    static void RegisterDevice(void* context, const PluginDeviceDescriptor* descriptor);

    std::vector<std::unique_ptr<Module>> modules_;
    std::vector<PluginDeviceDescriptor> devices_;
};

} // namespace hardware_monitor
