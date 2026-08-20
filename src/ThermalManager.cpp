#include "ThermalManager.hpp"

#include <algorithm>
#include <cwchar>
#include <pdh.h>
#include <PdhMsg.h>
#include <string>

#include "Logger.hpp"

namespace hardware_monitor {
namespace {

double ReadTemperature(PDH_HCOUNTER counter) {
    PDH_FMT_COUNTERVALUE value{};
    if (!counter || PdhGetFormattedCounterValue(counter, PDH_FMT_DOUBLE, nullptr, &value) != ERROR_SUCCESS) {
        return 0.0;
    }
    double temperature = value.doubleValue;
    if (temperature > 200.0) {
        temperature = temperature / 10.0 - 273.15;
    }
    return temperature >= 0.0 && temperature <= 150.0 ? temperature : 0.0;
}

} // namespace

ThermalManager::ThermalManager() {
    PDH_HQUERY query = nullptr;
    if (PdhOpenQueryW(nullptr, 0, &query) != ERROR_SUCCESS) {
        Logger::Instance().Log(L"Thermal sensor query unavailable; using utilization fallback.");
        return;
    }
    query_.reset(query);
    DWORD counterSize = 0;
    DWORD instanceSize = 0;
    if (PdhEnumObjectItemsW(nullptr, nullptr, L"Thermal Zone Information", nullptr,
                            &counterSize, nullptr, &instanceSize, PERF_DETAIL_WIZARD, 0) != PDH_MORE_DATA) {
        Logger::Instance().Log(L"Thermal PDH object unavailable; using utilization fallback.");
        return;
    }
    std::vector<wchar_t> counterBuffer(counterSize);
    std::vector<wchar_t> instanceBuffer(instanceSize);
    if (PdhEnumObjectItemsW(nullptr, nullptr, L"Thermal Zone Information",
                            counterBuffer.data(), &counterSize, instanceBuffer.data(), &instanceSize,
                            PERF_DETAIL_WIZARD, 0) != ERROR_SUCCESS) {
        return;
    }
    for (const wchar_t* instance = instanceBuffer.data(); instance && *instance != L'\0';
         instance += std::wcslen(instance) + 1) {
        const std::wstring path = L"\\Thermal Zone Information(" + std::wstring(instance) + L")\\Temperature";
        PDH_HCOUNTER counter = nullptr;
        if (PdhAddEnglishCounterW(query_.get(), path.c_str(), 0, &counter) == ERROR_SUCCESS) {
            counters_.emplace_back(counter);
        }
    }
    Logger::Instance().Log(L"Thermal PDH counters initialized: " + std::to_wstring(counters_.size()));
}

ThermalSample ThermalManager::Read(double cpuUsagePercent, std::size_t coreCount) {
    ThermalSample sample;
    if (driverBridge_.IsAvailable()) {
        const DriverSensorSnapshot driver = driverBridge_.ReadSensors(coreCount);
        if (driver.packageTemperatureCelsius > 0.0) {
            sample.packageTemperatureCelsius = driver.packageTemperatureCelsius;
            sample.coreTemperatureCelsius = driver.coreTemperaturesCelsius;
            sample.sensorAvailable = true;
            return sample;
        }
    }
    if (query_ && !counters_.empty() && PdhCollectQueryData(query_.get()) == ERROR_SUCCESS) {
        for (const auto& counter : counters_) {
            sample.packageTemperatureCelsius =
                (std::max)(sample.packageTemperatureCelsius, ReadTemperature(counter.get()));
        }
        sample.sensorAvailable = sample.packageTemperatureCelsius > 0.0;
    }
    if (!sample.sensorAvailable) {
        sample.packageTemperatureCelsius = std::clamp(35.0 + cpuUsagePercent * 0.45, 35.0, 100.0);
    }
    sample.coreTemperatureCelsius.assign(coreCount, sample.packageTemperatureCelsius);
    return sample;
}

} // namespace hardware_monitor
