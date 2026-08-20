#include "GpuVendorBridge.hpp"

#include <windows.h>

#include "Logger.hpp"

namespace hardware_monitor {

GpuVendorBridge::Module::~Module() {
    if (handle) {
        FreeLibrary(handle);
        handle = nullptr;
    }
}

GpuVendorBridge::GpuVendorBridge() {
    Initialize();
}

GpuVendorBridge::~GpuVendorBridge() = default;

bool GpuVendorBridge::Initialize() {
    if (initialized_) return api_ != GpuVendorApi::None;
    initialized_ = true;
    nvapi_.handle = LoadLibraryW(L"nvapi64.dll");
    if (nvapi_.handle && GetProcAddress(nvapi_.handle, "nvapi_QueryInterface")) {
        api_ = GpuVendorApi::Nvapi;
        Logger::Instance().Log(L"NVAPI GPU vendor bridge detected.");
        return true;
    }
    if (nvapi_.handle) {
        FreeLibrary(nvapi_.handle);
        nvapi_.handle = nullptr;
    }

    const wchar_t* amdNames[] = {L"amdadlx64.dll", L"amd_ags_x64.dll"};
    for (const auto* name : amdNames) {
        amdAdlx_.handle = LoadLibraryW(name);
        if (amdAdlx_.handle && (GetProcAddress(amdAdlx_.handle, "ADLX_Initialize")
            || GetProcAddress(amdAdlx_.handle, "agsInitialize"))) {
            api_ = GpuVendorApi::AmdAdlx;
            Logger::Instance().Log(L"AMD ADLX/AGS GPU vendor bridge detected.");
            return true;
        }
        if (amdAdlx_.handle) {
            FreeLibrary(amdAdlx_.handle);
            amdAdlx_.handle = nullptr;
        }
    }
    Logger::Instance().Log(L"No GPU vendor SDK detected; using PDH GPU telemetry fallback.");
    return false;
}

bool GpuVendorBridge::Query(GpuVendorTelemetry& telemetry) const {
    telemetry = {};
    telemetry.api = api_;
    // Vendor SDK structures are versioned and intentionally not guessed. A vendor
    // adapter can populate this POD when the corresponding SDK is installed.
    return false;
}

bool GpuVendorBridge::SetFanPercent(std::uint8_t percent) const {
    if (percent > 100 || !IsAvailable()) return false;
    Logger::Instance().Log(L"GPU vendor fan override is unavailable for this SDK adapter.");
    return false;
}

bool GpuVendorBridge::IsAvailable() const noexcept {
    return api_ != GpuVendorApi::None;
}

GpuVendorApi GpuVendorBridge::Api() const noexcept {
    return api_;
}

std::string GpuVendorBridge::ProviderName() const {
    return api_ == GpuVendorApi::Nvapi ? "NVAPI"
        : api_ == GpuVendorApi::AmdAdlx ? "AMD ADLX/AGS" : "PDH fallback";
}

} // namespace hardware_monitor
