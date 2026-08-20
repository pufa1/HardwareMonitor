#pragma once

#include <cstdint>
#include <functional>
#include <filesystem>
#include <memory>
#include <string>
#include <vector>

#include "IHardwareDevice.hpp"

namespace hardware_monitor {

struct DeviceReportLayout {
    std::uint8_t rapidTriggerReportId = 1;
    std::uint8_t lodReportId = 1;
    std::uint8_t rapidTriggerPayloadLength = 4;
    std::uint8_t lodPayloadLength = 3;
    std::uint8_t rapidTriggerOffset = 1;
    std::uint8_t lodOffset = 1;
    std::uint8_t capabilityFlags = 0;
    std::uint8_t rpmReportId = 2;
    std::uint8_t pwmReportId = 3;
    std::uint8_t rpmOffset = 1;
    std::uint8_t pwmOffset = 1;
    std::uint8_t rgbReportId = 4;
    std::uint8_t rgbPayloadLength = 7;
    std::uint8_t rgbOffset = 1;
    std::uint8_t calibrationReportId = 5;
    std::uint8_t calibrationPayloadLength = 11;
};

struct MagneticKeyOverride {
    std::uint16_t keyCode = 0;
    std::uint16_t sensitivityTenthsOfMillimeter = 10;
};

struct DeviceDescriptor {
    std::uint16_t vendorId = 0;
    std::uint16_t productId = 0;
    std::uint16_t usagePage = 0;
    std::uint16_t usage = 0;
    std::string friendlyName;
    DeviceType type = DeviceType::GenericHid;
    DeviceReportLayout layout{};
    std::uint8_t topDeadzoneTenthsOfMillimeter = 0;
    std::uint8_t bottomDeadzoneTenthsOfMillimeter = 0;
    std::vector<MagneticKeyOverride> keyOverrides;
    std::function<std::unique_ptr<IHardwareDevice>(
        std::wstring, std::uint16_t, std::uint16_t, std::string, DeviceType, DeviceReportLayout)> factory;
};

class DeviceRegistry {
public:
    static DeviceRegistry& Instance();

    void Clear();
    void Register(DeviceDescriptor descriptor);
    const DeviceDescriptor* Find(std::uint16_t vendorId, std::uint16_t productId) const noexcept;
    const std::vector<DeviceDescriptor>& Descriptors() const noexcept;

    bool LoadJson(const std::filesystem::path& path);
    bool EnsureDefaultJson(const std::filesystem::path& path) const;

private:
    std::vector<DeviceDescriptor> descriptors_;
};

} // namespace hardware_monitor
