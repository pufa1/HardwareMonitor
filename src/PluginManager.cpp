#include "PluginManager.hpp"

#include <windows.h>

#include "Logger.hpp"

namespace hardware_monitor {

struct PluginManager::Module {
    HMODULE handle = nullptr;
    OnPollTelemetryFn onPoll = nullptr;
    OnShutdownFn onShutdown = nullptr;

    ~Module() {
        if (onShutdown) {
            onShutdown();
        }
        if (handle) {
            FreeLibrary(handle);
        }
    }
};

PluginManager::PluginManager() = default;

void PluginManager::RegisterDevice(void* context, const PluginDeviceDescriptor* descriptor) {
    if (context && descriptor) {
        static_cast<PluginManager*>(context)->devices_.push_back(*descriptor);
    }
}

std::size_t PluginManager::LoadDirectory(const std::filesystem::path& directory) {
    if (!std::filesystem::exists(directory)) {
        return 0;
    }
    for (const auto& entry : std::filesystem::directory_iterator(directory)) {
        if (!entry.is_regular_file() || entry.path().extension() != L".dll") {
            continue;
        }
        HMODULE handle = LoadLibraryW(entry.path().c_str());
        if (!handle) {
            Logger::Instance().Log(L"Plugin load failed: " + entry.path().wstring());
            continue;
        }
        const auto version = reinterpret_cast<GetPluginVersionFn>(
            GetProcAddress(handle, "GetPluginVersion"));
        const auto registerDevices = reinterpret_cast<RegisterDevicesFn>(
            GetProcAddress(handle, "RegisterDevices"));
        auto module = std::make_unique<Module>();
        module->handle = handle;
        module->onPoll = reinterpret_cast<OnPollTelemetryFn>(
            GetProcAddress(handle, "OnPollTelemetry"));
        module->onShutdown = reinterpret_cast<OnShutdownFn>(
            GetProcAddress(handle, "OnShutdown"));
        if (!version || !registerDevices || version() != kPluginAbiVersion) {
            Logger::Instance().Log(L"Plugin rejected due to ABI mismatch: " + entry.path().wstring());
            modules_.push_back(std::move(module));
            modules_.pop_back();
            continue;
        }
        const PluginRegistrar registrar{this, &PluginManager::RegisterDevice};
        if (registerDevices(&registrar)) {
            modules_.push_back(std::move(module));
            Logger::Instance().Log(L"Plugin loaded: " + entry.path().wstring());
        } else {
            Logger::Instance().Log(L"Plugin registration failed: " + entry.path().wstring());
        }
    }
    return modules_.size();
}

void PluginManager::OnPollTelemetry(const PluginTelemetry& telemetry) const noexcept {
    for (const auto& module : modules_) {
        if (module->onPoll) {
            module->onPoll(&telemetry);
        }
    }
}

void PluginManager::Shutdown() noexcept {
    modules_.clear();
    devices_.clear();
}

std::size_t PluginManager::LoadedCount() const noexcept {
    return modules_.size();
}

const std::vector<PluginDeviceDescriptor>& PluginManager::Devices() const noexcept {
    return devices_;
}

PluginManager::~PluginManager() {
    Shutdown();
}

} // namespace hardware_monitor
