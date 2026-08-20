#pragma once

#include <cstdint>
#include <string_view>
#include <vector>

namespace hardware_monitor {

enum class DeviceType : std::uint8_t {
    GenericHid = 0,
    MagneticKeyboard,
    OpticalMouse,
    FanController,
    PumpNode,
    LightingController
};

constexpr std::uint8_t DeviceCapabilityRgb = 1u << 3;

struct DeviceSettings {
    std::uint16_t rapidTriggerTenthsOfMillimeter = 10;
    std::uint8_t topDeadzoneTenthsOfMillimeter = 0;
    std::uint8_t bottomDeadzoneTenthsOfMillimeter = 0;
    std::uint16_t actuationKeyCode = 0;
    std::uint16_t bottomOutKeyCode = 0;
    struct KeyCalibration {
        std::uint16_t keyCode = 0;
        std::uint16_t sensitivityTenthsOfMillimeter = 10;
        std::uint8_t topDeadzoneTenthsOfMillimeter = 0;
        std::uint8_t bottomDeadzoneTenthsOfMillimeter = 0;
        std::uint16_t actuationKeyCode = 0;
        std::uint16_t bottomOutKeyCode = 0;
    };
    std::vector<KeyCalibration> keyCalibrations;
    std::uint8_t lodLevel = 1;
    bool persistOnboard = false;
    std::uint8_t pwmDutyPercent = 0;
    bool rgbEnabled = false;
    std::uint8_t rgbMode = 0;
    std::uint8_t rgbRed = 0;
    std::uint8_t rgbGreen = 0;
    std::uint8_t rgbBlue = 0;
    std::uint8_t rgbZone = 0;
};

struct DeviceSnapshot {
    std::uint16_t vendorId = 0;
    std::uint16_t productId = 0;
    bool connected = false;
    double primarySetting = 0.0;
    std::uint32_t healthFlags = 0;
    std::uint32_t rpm = 0;
};

class IHardwareDevice {
public:
    virtual ~IHardwareDevice() = default;
    virtual std::string_view GetName() const noexcept = 0;
    virtual std::uint16_t GetVID() const noexcept = 0;
    virtual std::uint16_t GetPID() const noexcept = 0;
    virtual DeviceType GetType() const noexcept = 0;
    virtual bool ApplyProfile(const DeviceSettings& settings) = 0;
    virtual bool PollTelemetry(DeviceSnapshot& snapshot) = 0;
};

} // namespace hardware_monitor
