#include "DeviceRegistry.hpp"

#include <fstream>
#include <algorithm>
#include <charconv>
#include <regex>
#include <sstream>

namespace hardware_monitor {

DeviceRegistry& DeviceRegistry::Instance() {
    static DeviceRegistry registry;
    return registry;
}

void DeviceRegistry::Clear() {
    descriptors_.clear();
}

void DeviceRegistry::Register(DeviceDescriptor descriptor) {
    descriptors_.push_back(std::move(descriptor));
}

const DeviceDescriptor* DeviceRegistry::Find(
    std::uint16_t vendorId, std::uint16_t productId) const noexcept {
    for (const auto& descriptor : descriptors_) {
        if (descriptor.vendorId == vendorId && descriptor.productId == productId) {
            return &descriptor;
        }
    }
    return nullptr;
}

const std::vector<DeviceDescriptor>& DeviceRegistry::Descriptors() const noexcept {
    return descriptors_;
}

bool DeviceRegistry::LoadJson(const std::filesystem::path& path) {
    std::ifstream file(path);
    if (!file) {
        return false;
    }
    std::stringstream contents;
    contents << file.rdbuf();
    const std::string text = contents.str();
    const std::regex objectPattern(R"(\{([^{}]*)\})");
    const std::regex numberPattern("\"([A-Za-z_]+)\"\\s*:\\s*(\\d+)");
    const std::regex stringPattern("\"([A-Za-z_]+)\"\\s*:\\s*\"([^\"]*)\"");
    for (std::sregex_iterator it(text.begin(), text.end(), objectPattern), end; it != end; ++it) {
        const std::string object = (*it)[1].str();
        DeviceDescriptor descriptor{};
        for (std::sregex_iterator number(object.begin(), object.end(), numberPattern), numberEnd;
             number != numberEnd; ++number) {
            const auto key = (*number)[1].str();
            const auto value = static_cast<unsigned long>(std::stoul((*number)[2].str()));
            if (key == "vid") descriptor.vendorId = static_cast<std::uint16_t>(value);
            else if (key == "pid") descriptor.productId = static_cast<std::uint16_t>(value);
            else if (key == "usage_page") descriptor.usagePage = static_cast<std::uint16_t>(value);
            else if (key == "usage") descriptor.usage = static_cast<std::uint16_t>(value);
            else if (key == "rt_report_id") descriptor.layout.rapidTriggerReportId = static_cast<std::uint8_t>(value);
            else if (key == "lod_report_id") descriptor.layout.lodReportId = static_cast<std::uint8_t>(value);
            else if (key == "rt_length") descriptor.layout.rapidTriggerPayloadLength = static_cast<std::uint8_t>(value);
            else if (key == "lod_length") descriptor.layout.lodPayloadLength = static_cast<std::uint8_t>(value);
            else if (key == "rt_offset") descriptor.layout.rapidTriggerOffset = static_cast<std::uint8_t>(value);
            else if (key == "lod_offset") descriptor.layout.lodOffset = static_cast<std::uint8_t>(value);
            else if (key == "capabilities") descriptor.layout.capabilityFlags = static_cast<std::uint8_t>(value);
            else if (key == "rpm_report_id") descriptor.layout.rpmReportId = static_cast<std::uint8_t>(value);
            else if (key == "pwm_report_id") descriptor.layout.pwmReportId = static_cast<std::uint8_t>(value);
            else if (key == "rpm_offset") descriptor.layout.rpmOffset = static_cast<std::uint8_t>(value);
            else if (key == "pwm_offset") descriptor.layout.pwmOffset = static_cast<std::uint8_t>(value);
            else if (key == "rgb_report_id") descriptor.layout.rgbReportId = static_cast<std::uint8_t>(value);
            else if (key == "rgb_length") descriptor.layout.rgbPayloadLength = static_cast<std::uint8_t>(value);
            else if (key == "rgb_offset") descriptor.layout.rgbOffset = static_cast<std::uint8_t>(value);
            else if (key == "calibration_report_id") descriptor.layout.calibrationReportId = static_cast<std::uint8_t>(value);
            else if (key == "calibration_length") descriptor.layout.calibrationPayloadLength = static_cast<std::uint8_t>(value);
            else if (key == "top_deadzone_tenths_mm") descriptor.topDeadzoneTenthsOfMillimeter = static_cast<std::uint8_t>((std::min)(value, 5ul));
            else if (key == "bottom_deadzone_tenths_mm") descriptor.bottomDeadzoneTenthsOfMillimeter = static_cast<std::uint8_t>((std::min)(value, 5ul));
        }
        for (std::sregex_iterator string(object.begin(), object.end(), stringPattern), stringEnd;
             string != stringEnd; ++string) {
            const auto key = (*string)[1].str();
            const auto& value = (*string)[2].str();
            if (key == "name") descriptor.friendlyName = value;
            else if (key == "key_overrides") {
                std::stringstream overrides(value);
                std::string item;
                while (std::getline(overrides, item, ';')) {
                    const auto separator = item.find(':');
                    if (separator == std::string::npos) continue;
                    const std::string keyText = item.substr(0, separator);
                    const std::string sensitivityText = item.substr(separator + 1);
                    unsigned int keyCode = 0;
                    unsigned int sensitivity = 0;
                    const auto keyResult = std::from_chars(
                        keyText.data(), keyText.data() + keyText.size(), keyCode);
                    const auto sensitivityResult = std::from_chars(
                        sensitivityText.data(), sensitivityText.data() + sensitivityText.size(),
                        sensitivity);
                    if (keyResult.ec == std::errc{} && keyResult.ptr == keyText.data() + keyText.size()
                        && sensitivityResult.ec == std::errc{}
                        && sensitivityResult.ptr == sensitivityText.data() + sensitivityText.size()
                        && keyCode <= UINT16_MAX && sensitivity <= UINT16_MAX) {
                        descriptor.keyOverrides.push_back(
                            MagneticKeyOverride{static_cast<std::uint16_t>(keyCode),
                                static_cast<std::uint16_t>(sensitivity)});
                    }
                }
            }
            else if (key == "type") {
                descriptor.type = value == "magnetic_keyboard" ? DeviceType::MagneticKeyboard
                    : value == "optical_mouse" ? DeviceType::OpticalMouse
                    : value == "fan_controller" ? DeviceType::FanController
                    : value == "pump_node" ? DeviceType::PumpNode
                    : value == "lighting_controller" || value == "rgb_controller"
                        ? DeviceType::LightingController : DeviceType::GenericHid;
            }
        }
        if (descriptor.vendorId != 0 && descriptor.productId != 0) {
            descriptors_.push_back(std::move(descriptor));
        }
    }
    return !descriptors_.empty();
}

bool DeviceRegistry::EnsureDefaultJson(const std::filesystem::path& path) const {
    if (std::filesystem::exists(path)) {
        return true;
    }
    std::error_code error;
    std::filesystem::create_directories(path.parent_path(), error);
    if (error) {
        return false;
    }
    std::ofstream file(path);
    if (!file) {
        return false;
    }
    file << "{\n"
         << "  \"devices\": [\n"
         << "    {\"vid\":0,\"pid\":0,\"usage_page\":1,\"usage\":6,\"name\":\"Magnetic Keyboard\","
            "\"type\":\"magnetic_keyboard\",\"rt_report_id\":1,\"rt_length\":4,\"rt_offset\":1,"
            "\"calibration_report_id\":5,\"calibration_length\":11,"
            "\"top_deadzone_tenths_mm\":0,\"bottom_deadzone_tenths_mm\":0,"
            "\"key_overrides\":\"30:10;31:8\",\"capabilities\":3},\n"
         << "    {\"vid\":0,\"pid\":0,\"usage_page\":1,\"usage\":2,\"name\":\"Optical Gaming Mouse\","
            "\"type\":\"optical_mouse\",\"lod_report_id\":1,\"lod_length\":3,\"lod_offset\":1,"
            "\"capabilities\":4},\n"
         << "    {\"vid\":0,\"pid\":0,\"usage_page\":65280,\"usage\":1,\"name\":\"RGB Lighting Controller\","
            "\"type\":\"lighting_controller\",\"rgb_report_id\":4,\"rgb_length\":7,\"rgb_offset\":1,"
            "\"capabilities\":8}\n"
         << "  ]\n}\n";
    return file.good();
}

} // namespace hardware_monitor
