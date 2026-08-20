#include "HidDiscovery.hpp"

#include <algorithm>
#include <iomanip>
#include <sstream>
#include <windows.h>
#include <hidsdi.h>
#include <hidpi.h>
#include <setupapi.h>

#include "WinRAII.hpp"

namespace hardware_monitor {
namespace {

std::uint16_t ParseHex(const std::wstring& value, const wchar_t* key) {
    const auto position = value.find(key);
    if (position == std::wstring::npos) return 0;
    const auto start = position + 4;
    if (start + 4 > value.size()) return 0;
    wchar_t* end = nullptr;
    const auto parsed = std::wcstoul(value.c_str() + start, &end, 16);
    return end == value.c_str() + start + 4 && parsed <= UINT16_MAX
        ? static_cast<std::uint16_t>(parsed) : 0;
}

std::string JsonEscape(std::wstring_view value) {
    std::string result;
    for (const wchar_t character : value) {
        if (character == L'\\' || character == L'"') result.push_back('\\');
        result.push_back(static_cast<char>(character));
    }
    return result;
}

} // namespace

std::vector<HidCapabilityDiscovery> HidDiscovery::Enumerate() {
    GUID guid{};
    HidD_GetHidGuid(&guid);
    raii::UniqueDevInfo list(SetupDiGetClassDevsW(
        &guid, nullptr, nullptr, DIGCF_DEVICEINTERFACE | DIGCF_PRESENT));
    if (!list) return {};

    std::vector<HidCapabilityDiscovery> result;
    for (DWORD index = 0;; ++index) {
        SP_DEVICE_INTERFACE_DATA interfaceData{sizeof(SP_DEVICE_INTERFACE_DATA)};
        if (!SetupDiEnumDeviceInterfaces(list.get(), nullptr, &guid, index, &interfaceData)) break;
        DWORD required = 0;
        SetupDiGetDeviceInterfaceDetailW(list.get(), &interfaceData, nullptr, 0, &required, nullptr);
        if (required == 0) continue;
        std::vector<std::uint8_t> detailBuffer(required);
        auto* detail = reinterpret_cast<SP_DEVICE_INTERFACE_DETAIL_DATA_W*>(detailBuffer.data());
        detail->cbSize = sizeof(SP_DEVICE_INTERFACE_DETAIL_DATA_W);
        if (!SetupDiGetDeviceInterfaceDetailW(list.get(), &interfaceData, detail, required,
                                              nullptr, nullptr)) continue;
        raii::UniqueHandle device(CreateFileW(detail->DevicePath, GENERIC_READ | GENERIC_WRITE,
            FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_EXISTING,
            FILE_ATTRIBUTE_NORMAL, nullptr));
        if (!device) continue;
        PHIDP_PREPARSED_DATA rawPreparsed = nullptr;
        if (!HidD_GetPreparsedData(device.get(), &rawPreparsed) || !rawPreparsed) continue;
        const auto freePreparsed = [&rawPreparsed] {
            if (rawPreparsed) HidD_FreePreparsedData(rawPreparsed);
        };
        HIDP_CAPS caps{};
        if (HidP_GetCaps(rawPreparsed, &caps) != HIDP_STATUS_SUCCESS) {
            freePreparsed();
            continue;
        }
        HidCapabilityDiscovery discovered{};
        discovered.devicePath = detail->DevicePath;
        discovered.vendorId = ParseHex(discovered.devicePath, L"VID_");
        discovered.productId = ParseHex(discovered.devicePath, L"PID_");
        discovered.usagePage = caps.UsagePage;
        discovered.usage = caps.Usage;
        discovered.inputReportLength = caps.InputReportByteLength;
        discovered.outputReportLength = caps.OutputReportByteLength;
        discovered.featureReportLength = caps.FeatureReportByteLength;

        USHORT valueCount = caps.NumberFeatureValueCaps;
        if (valueCount > 0) {
            std::vector<HIDP_VALUE_CAPS> values(valueCount);
            if (HidP_GetValueCaps(HidP_Feature, values.data(), &valueCount, rawPreparsed)
                == HIDP_STATUS_SUCCESS) {
                for (const auto& value : values) {
                    discovered.featureReportIds.push_back(value.ReportID);
                    discovered.featureUsages.push_back(value.IsRange
                        ? value.Range.UsageMin : value.NotRange.Usage);
                }
            }
        }
        USHORT buttonCount = caps.NumberFeatureButtonCaps;
        if (buttonCount > 0) {
            std::vector<HIDP_BUTTON_CAPS> buttons(buttonCount);
            if (HidP_GetButtonCaps(HidP_Feature, buttons.data(), &buttonCount, rawPreparsed)
                == HIDP_STATUS_SUCCESS) {
                for (const auto& button : buttons) {
                    discovered.buttonUsages.push_back(button.IsRange
                        ? button.Range.UsageMin : button.NotRange.Usage);
                }
            }
        }
        freePreparsed();
        result.push_back(std::move(discovered));
    }
    return result;
}

std::string HidDiscovery::FormatDevicesJson(
    const std::vector<HidCapabilityDiscovery>& devices) {
    std::ostringstream output;
    output << "{\"devices\":[";
    for (std::size_t index = 0; index < devices.size(); ++index) {
        if (index != 0) output << ',';
        const auto& device = devices[index];
        output << "{\"path\":\"" << JsonEscape(device.devicePath)
               << "\",\"vid\":\"" << std::hex << std::setw(4) << std::setfill('0')
               << device.vendorId << "\",\"pid\":\"" << std::setw(4) << device.productId
               << "\",\"usage_page\":" << std::dec << device.usagePage
               << ",\"usage\":" << device.usage
               << ",\"input_length\":" << device.inputReportLength
               << ",\"output_length\":" << device.outputReportLength
               << ",\"feature_length\":" << device.featureReportLength
               << ",\"feature_report_ids\":[";
        for (std::size_t id = 0; id < device.featureReportIds.size(); ++id) {
            if (id != 0) output << ',';
            output << static_cast<unsigned int>(device.featureReportIds[id]);
        }
        output << "],\"feature_usages\":[";
        for (std::size_t usage = 0; usage < device.featureUsages.size(); ++usage) {
            if (usage != 0) output << ',';
            output << device.featureUsages[usage];
        }
        output << "],\"button_usages\":[";
        for (std::size_t usage = 0; usage < device.buttonUsages.size(); ++usage) {
            if (usage != 0) output << ',';
            output << device.buttonUsages[usage];
        }
        output << "]}";
    }
    return output.str() + "]}\n";
}

} // namespace hardware_monitor
