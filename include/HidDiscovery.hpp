#pragma once

#include <cstdint>
#include <string>
#include <vector>

namespace hardware_monitor {

struct HidCapabilityDiscovery {
    std::wstring devicePath;
    std::uint16_t vendorId = 0;
    std::uint16_t productId = 0;
    std::uint16_t usagePage = 0;
    std::uint16_t usage = 0;
    std::uint16_t inputReportLength = 0;
    std::uint16_t outputReportLength = 0;
    std::uint16_t featureReportLength = 0;
    std::vector<std::uint8_t> featureReportIds;
    std::vector<std::uint16_t> featureUsages;
    std::vector<std::uint16_t> buttonUsages;
};

class HidDiscovery {
public:
    static std::vector<HidCapabilityDiscovery> Enumerate();
    static std::string FormatDevicesJson(
        const std::vector<HidCapabilityDiscovery>& devices);
};

} // namespace hardware_monitor
