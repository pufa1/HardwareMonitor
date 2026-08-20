#include "HIDManager.hpp"

#include <algorithm>
#include <cwchar>
#include <iomanip>
#include <sstream>
#include <hidsdi.h>
#include <hidclass.h>
#include <setupapi.h>

#include "Logger.hpp"
#include "DeviceRegistry.hpp"
#include "WinRAII.hpp"

namespace hardware_monitor {
namespace {

constexpr DWORD kHidIoTimeoutMilliseconds = 50;

class GenericHidDevice final : public IHardwareDevice {
public:
    GenericHidDevice(HIDManager& manager, HidDeviceInfo device, std::string name,
                     DeviceType type, DeviceReportLayout layout,
                     std::uint8_t topDeadzone, std::uint8_t bottomDeadzone,
                     std::vector<MagneticKeyOverride> keyOverrides)
        : manager_(manager), device_(std::move(device)), name_(std::move(name)),
          type_(type), layout_(layout), topDeadzone_(topDeadzone),
          bottomDeadzone_(bottomDeadzone), keyOverrides_(std::move(keyOverrides)) {}

    std::string_view GetName() const noexcept override { return name_; }
    std::uint16_t GetVID() const noexcept override { return device_.vendorId; }
    std::uint16_t GetPID() const noexcept override { return device_.productId; }
    DeviceType GetType() const noexcept override { return type_; }

    bool ApplyProfile(const DeviceSettings& settings) override {
        bool applied = true;
        if (type_ == DeviceType::FanController || type_ == DeviceType::PumpNode) {
            const auto report = HIDManager::CreatePwmReport(layout_.pwmReportId, settings.pwmDutyPercent);
            return manager_.SendFeatureReport(device_, report.payload);
        }
        if (type_ == DeviceType::LightingController || settings.rgbEnabled) {
            const auto report = HIDManager::CreateRgbReport(
                layout_.rgbReportId, settings.rgbZone, settings.rgbMode,
                settings.rgbRed, settings.rgbGreen, settings.rgbBlue);
            return manager_.SendFeatureReport(device_, report.payload);
        }
        if (type_ != DeviceType::OpticalMouse) {
            const auto report = HIDManager::CreateKeyboardRapidTriggerReport(
                layout_.rapidTriggerReportId, settings.rapidTriggerTenthsOfMillimeter,
                settings.persistOnboard);
            applied = manager_.SendFeatureReport(device_, report.payload) && applied;
            if (type_ == DeviceType::MagneticKeyboard) {
                std::vector<DeviceSettings::KeyCalibration> calibrations = settings.keyCalibrations;
                if (calibrations.empty()) {
                    for (const auto& override : keyOverrides_) {
                        calibrations.push_back(DeviceSettings::KeyCalibration{
                            override.keyCode, override.sensitivityTenthsOfMillimeter,
                            topDeadzone_, bottomDeadzone_, settings.actuationKeyCode,
                            settings.bottomOutKeyCode});
                    }
                }
                for (const auto& calibration : calibrations) {
                    const auto calibrationReport = HIDManager::CreateKeyboardCalibrationReport(
                        layout_.calibrationReportId, calibration);
                    applied = manager_.SendFeatureReport(device_, calibrationReport.payload) && applied;
                }
            }
        }
        if (type_ != DeviceType::MagneticKeyboard) {
            const auto report = HIDManager::CreateMouseLodReport(
                1, settings.lodLevel, settings.persistOnboard);
            applied = manager_.SendFeatureReport(device_, report.payload) && applied;
        }
        return applied;
    }

    bool PollTelemetry(DeviceSnapshot& snapshot) override {
        snapshot.vendorId = device_.vendorId;
        snapshot.productId = device_.productId;
        snapshot.connected = !manager_.EnumerateDevices(device_.vendorId, device_.productId).empty();
        snapshot.healthFlags = snapshot.connected ? 1u : 0u;
        return snapshot.connected;
    }

private:
    HIDManager& manager_;
    HidDeviceInfo device_;
    std::string name_;
    DeviceType type_;
    DeviceReportLayout layout_{};
    std::uint8_t topDeadzone_ = 0;
    std::uint8_t bottomDeadzone_ = 0;
    std::vector<MagneticKeyOverride> keyOverrides_;
};

std::uint16_t ParseHexComponent(const std::wstring& instanceId, const wchar_t* key) {
    const std::size_t position = instanceId.find(key);
    if (position == std::wstring::npos) {
        return 0;
    }

    const std::size_t valueStart = position + 4;
    if (valueStart + 4 > instanceId.size()) {
        return 0;
    }

    wchar_t* end = nullptr;
    const unsigned long value = std::wcstoul(instanceId.c_str() + valueStart, &end, 16);
    if (end != instanceId.c_str() + valueStart + 4 || value > UINT16_MAX) {
        return 0;
    }
    return static_cast<std::uint16_t>(value);
}

bool MatchesFilter(const HidDeviceInfo& device, std::uint16_t vendorId, std::uint16_t productId) {
    return (vendorId == 0 || device.vendorId == vendorId)
        && (productId == 0 || device.productId == productId);
}

} // namespace

HIDManager::HIDManager()
    : dispatchThread_([this](std::stop_token stopToken) { DispatchLoop(stopToken); }) {
    RefreshDrivers();
}

HIDManager::~HIDManager() {
    dispatchThread_.request_stop();
    queueCondition_.notify_all();
}

std::uint32_t HIDManager::ErrorCount() const noexcept {
    return errorCount_.load();
}

bool HIDManager::CommunicationHealthy() const noexcept {
    return errorCount_.load() == 0;
}

void HIDManager::RefreshDrivers() {
    activeDevices_.clear();
    for (const auto& device : EnumerateDevices()) {
        const DeviceDescriptor* descriptor =
            DeviceRegistry::Instance().Find(device.vendorId, device.productId);
        const std::string name = descriptor && !descriptor->friendlyName.empty()
            ? descriptor->friendlyName : "Generic HID device";
        const DeviceType type = descriptor ? descriptor->type : DeviceType::GenericHid;
        activeDevices_.push_back(std::make_unique<GenericHidDevice>(
            *this, device, name, type, descriptor ? descriptor->layout : DeviceReportLayout{},
            descriptor ? descriptor->topDeadzoneTenthsOfMillimeter : std::uint8_t{0},
            descriptor ? descriptor->bottomDeadzoneTenthsOfMillimeter : std::uint8_t{0},
            descriptor ? descriptor->keyOverrides : std::vector<MagneticKeyOverride>{}));
    }
}

void HIDManager::Pause() {
    paused_.store(true);
    std::lock_guard lock(queueMutex_);
    queue_.clear();
}

void HIDManager::Resume() {
    paused_.store(false);
    RefreshDrivers();
}

const std::vector<std::unique_ptr<IHardwareDevice>>& HIDManager::ActiveDevices() const noexcept {
    return activeDevices_;
}

bool FeatureReport::HasValidChecksum() const noexcept {
    return payload.size() >= 2
        && payload.back() == HIDManager::CalculateChecksum(
            std::span<const std::uint8_t>(payload.data(), payload.size() - 1));
}

std::vector<HidDeviceInfo> HIDManager::EnumerateDevices(std::uint16_t vendorId,
                                                        std::uint16_t productId) const {
    GUID hidGuid{};
    HidD_GetHidGuid(&hidGuid);

    raii::UniqueDevInfo deviceList(
        SetupDiGetClassDevsW(&hidGuid, nullptr, nullptr, DIGCF_DEVICEINTERFACE | DIGCF_PRESENT));
    if (!deviceList) {
        return {};
    }

    std::vector<HidDeviceInfo> devices;
    for (DWORD index = 0;; ++index) {
        SP_DEVICE_INTERFACE_DATA interfaceData{};
        interfaceData.cbSize = sizeof(interfaceData);
        if (!SetupDiEnumDeviceInterfaces(deviceList.get(), nullptr, &hidGuid, index, &interfaceData)) {
            break;
        }

        DWORD requiredSize = 0;
        SetupDiGetDeviceInterfaceDetailW(deviceList.get(), &interfaceData, nullptr, 0, &requiredSize, nullptr);
        if (requiredSize == 0) {
            continue;
        }

        std::vector<std::uint8_t> detailBuffer(requiredSize);
        auto* detailData = reinterpret_cast<SP_DEVICE_INTERFACE_DETAIL_DATA_W*>(detailBuffer.data());
        detailData->cbSize = sizeof(SP_DEVICE_INTERFACE_DETAIL_DATA_W);

        SP_DEVINFO_DATA deviceInfoData{};
        deviceInfoData.cbSize = sizeof(deviceInfoData);
        if (!SetupDiGetDeviceInterfaceDetailW(deviceList.get(), &interfaceData, detailData, requiredSize,
                                              nullptr, &deviceInfoData)) {
            continue;
        }

        wchar_t instanceId[MAX_PATH]{};
        if (!SetupDiGetDeviceInstanceIdW(deviceList.get(), &deviceInfoData, instanceId,
                                         MAX_PATH, nullptr)) {
            continue;
        }

        HidDeviceInfo device{};
        device.devicePath = detailData->DevicePath;
        device.instanceId = instanceId;
        device.vendorId = ParseHexComponent(device.instanceId, L"VID_");
        device.productId = ParseHexComponent(device.instanceId, L"PID_");
        if (MatchesFilter(device, vendorId, productId)) {
            devices.push_back(std::move(device));
        }
    }

    return devices;
}

bool HIDManager::SendFeatureReport(const HidDeviceInfo& device,
                                   std::span<const std::uint8_t> report) const {
    if (paused_.load()) {
        return false;
    }
    if (report.empty()) {
        Logger::Instance().Log(L"HID feature report rejected: empty payload.");
        return false;
    }

    auto* self = const_cast<HIDManager*>(this);
    {
        std::lock_guard lock(self->queueMutex_);
        self->queue_.push_back(PendingReport{device, std::vector<std::uint8_t>(report.begin(), report.end())});
    }
    self->queueCondition_.notify_one();
    Logger::Instance().Log(L"HID feature report queued for asynchronous dispatch.");
    return true;
}

void HIDManager::DispatchLoop(std::stop_token stopToken) {
    while (!stopToken.stop_requested()) {
        PendingReport pending;
        {
            std::unique_lock lock(queueMutex_);
            queueCondition_.wait(lock, stopToken, [this] { return !queue_.empty(); });
            if (stopToken.stop_requested() && queue_.empty()) {
                return;
            }
            pending = std::move(queue_.front());
            queue_.pop_front();
        }
        SendFeatureReportNow(pending.device, pending.report);
    }
}

bool HIDManager::SendFeatureReportNow(const HidDeviceInfo& device,
                                      std::span<const std::uint8_t> report) {
    if (paused_.load()) {
        return false;
    }
    raii::UniqueHandle deviceHandle(CreateFileW(
        device.devicePath.c_str(), GENERIC_READ | GENERIC_WRITE,
        FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_EXISTING,
        FILE_FLAG_OVERLAPPED, nullptr));
    if (!deviceHandle) {
        errorCount_.fetch_add(1);
        std::wostringstream message;
        message << L"HID feature report open failed for VID_" << std::hex << device.vendorId
                << L" PID_" << device.productId;
        Logger::Instance().Log(message.str());
        return false;
    }

    raii::UniqueHandle event(CreateEventW(nullptr, TRUE, FALSE, nullptr));
    if (!event) {
        errorCount_.fetch_add(1);
        return false;
    }
    OVERLAPPED overlapped{};
    overlapped.hEvent = event.get();
    DWORD transferred = 0;
    const BOOL submitted = DeviceIoControl(
        deviceHandle.get(), IOCTL_HID_SET_FEATURE,
        const_cast<std::uint8_t*>(report.data()), static_cast<DWORD>(report.size()),
        nullptr, 0, &transferred, &overlapped);
    bool sent = submitted == TRUE;
    if (!sent && GetLastError() == ERROR_IO_PENDING) {
        const DWORD waitResult = WaitForSingleObject(event.get(), kHidIoTimeoutMilliseconds);
        if (waitResult == WAIT_OBJECT_0) {
            sent = GetOverlappedResult(deviceHandle.get(), &overlapped, &transferred, FALSE) == TRUE;
        } else {
            CancelIoEx(deviceHandle.get(), &overlapped);
            Logger::Instance().Log(L"HID feature report timed out and was cancelled.");
        }
    }
    std::wostringstream message;
    message << L"HID feature report " << (sent ? L"sent" : L"failed")
            << L" for VID_" << std::hex << device.vendorId
            << L" PID_" << device.productId << L", bytes=" << std::dec << report.size();
    Logger::Instance().Log(message.str());
    if (!sent) {
        errorCount_.fetch_add(1);
    }
    return sent;
}

FeatureReport HIDManager::CreateKeyboardRapidTriggerReport(
    std::uint8_t reportId, std::uint16_t actuationTenthsOfMillimeter, bool persistOnboard) {
    FeatureReport report{{reportId,
                          static_cast<std::uint8_t>(actuationTenthsOfMillimeter & 0xFF),
                          static_cast<std::uint8_t>((actuationTenthsOfMillimeter >> 8) & 0xFF)},
                         persistOnboard};
    if (persistOnboard) {
        report.payload.insert(report.payload.begin() + 1, 1);
    }

    report.payload.push_back(CalculateChecksum(report.payload));
    return report;
}

FeatureReport HIDManager::CreateKeyboardCalibrationReport(
    std::uint8_t reportId, const DeviceSettings::KeyCalibration& calibration) {
    FeatureReport report;
    report.payload = {
        reportId,
        static_cast<std::uint8_t>(calibration.keyCode & 0xFF),
        static_cast<std::uint8_t>(calibration.keyCode >> 8),
        static_cast<std::uint8_t>(calibration.sensitivityTenthsOfMillimeter & 0xFF),
        static_cast<std::uint8_t>((std::min)(calibration.topDeadzoneTenthsOfMillimeter,
                                             static_cast<std::uint8_t>(5))),
        static_cast<std::uint8_t>((std::min)(calibration.bottomDeadzoneTenthsOfMillimeter,
                                             static_cast<std::uint8_t>(5))),
        static_cast<std::uint8_t>(calibration.actuationKeyCode & 0xFF),
        static_cast<std::uint8_t>(calibration.actuationKeyCode >> 8),
        static_cast<std::uint8_t>(calibration.bottomOutKeyCode & 0xFF),
        static_cast<std::uint8_t>(calibration.bottomOutKeyCode >> 8),
        0};
    report.payload.back() = CalculateChecksum(
        std::span<const std::uint8_t>(report.payload.data(), report.payload.size() - 1));
    return report;
}

std::vector<FeatureReport> HIDManager::CreateKeyboardCalibrationReports(
    std::uint8_t reportId, std::span<const DeviceSettings::KeyCalibration> calibrations) {
    std::vector<FeatureReport> reports;
    reports.reserve(calibrations.size());
    for (const auto& calibration : calibrations) {
        reports.push_back(CreateKeyboardCalibrationReport(reportId, calibration));
    }
    return reports;
}

FeatureReport HIDManager::CreateMouseLodReport(
    std::uint8_t reportId, std::uint8_t lodLevel, bool persistOnboard) {
    FeatureReport report{{reportId, lodLevel}, persistOnboard};
    if (persistOnboard) {
        report.payload.insert(report.payload.begin() + 1, 1);
    }
    report.payload.push_back(CalculateChecksum(report.payload));
    return report;
}

FeatureReport HIDManager::CreatePwmReport(std::uint8_t reportId, std::uint8_t dutyPercent) {
    FeatureReport report{{reportId, dutyPercent}};
    report.payload.push_back(CalculateChecksum(report.payload));
    return report;
}

FeatureReport HIDManager::CreateRgbReport(std::uint8_t reportId, std::uint8_t zone,
                                          std::uint8_t mode, std::uint8_t red,
                                          std::uint8_t green, std::uint8_t blue) {
    FeatureReport report{{reportId, zone, mode, red, green, blue}};
    report.payload.push_back(CalculateChecksum(report.payload));
    return report;
}

std::uint8_t HIDManager::CalculateChecksum(std::span<const std::uint8_t> payload) noexcept {
    std::uint8_t checksum = 0;
    for (const std::uint8_t value : payload) {
        checksum = static_cast<std::uint8_t>(checksum + value);
    }
    return checksum;
}

} // namespace hardware_monitor
