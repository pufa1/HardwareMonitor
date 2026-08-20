#include "ConfigManager.hpp"

#include <cmath>
#include <algorithm>
#include <cwchar>
#include <fstream>
#include <sstream>
#include <string>
#include <utility>
#include <vector>

#include <windows.h>

#include "Logger.hpp"
#include "DeviceRegistry.hpp"

namespace hardware_monitor {
namespace {

constexpr wchar_t kRunKeyPath[] = L"Software\\Microsoft\\Windows\\CurrentVersion\\Run";
constexpr wchar_t kRunValueName[] = L"HardwareMonitor";

class RegistryKey {
public:
    RegistryKey() = default;
    ~RegistryKey() {
        if (handle_) {
            RegCloseKey(handle_);
        }
    }

    RegistryKey(const RegistryKey&) = delete;
    RegistryKey& operator=(const RegistryKey&) = delete;

    HKEY* put() noexcept {
        return &handle_;
    }

    HKEY get() const noexcept {
        return handle_;
    }

private:
    HKEY handle_ = nullptr;
};

std::wstring GetExecutablePath() {
    std::vector<wchar_t> buffer(MAX_PATH);
    for (;;) {
        const DWORD length = GetModuleFileNameW(nullptr, buffer.data(),
                                                static_cast<DWORD>(buffer.size()));
        if (length == 0) {
            return {};
        }
        if (length < buffer.size() - 1) {
            return std::wstring(buffer.data(), length);
        }
        buffer.resize(buffer.size() * 2);
    }
}

std::wstring Trim(std::wstring value) {
    const auto first = value.find_first_not_of(L" \t\r\n");
    if (first == std::wstring::npos) {
        return {};
    }
    const auto last = value.find_last_not_of(L" \t\r\n");
    return value.substr(first, last - first + 1);
}

std::string Narrow(std::wstring_view value) {
    std::string result;
    result.reserve(value.size());
    for (const wchar_t character : value) {
        result.push_back(static_cast<char>(character));
    }
    return result;
}

bool ParseUnsigned(const std::wstring& value, unsigned long& result) {
    std::wistringstream stream(value);
    stream >> result;
    return !stream.fail() && stream.eof();
}

bool ParseDouble(const std::wstring& value, double& result) {
    wchar_t* end = nullptr;
    result = std::wcstod(value.c_str(), &end);
    return end != value.c_str() && *end == L'\0' && std::isfinite(result);
}

bool ParseFanCurve(const std::wstring& value, std::vector<FanCurvePoint>& points) {
    std::wistringstream stream(value);
    std::wstring item;
    while (std::getline(stream, item, L',')) {
        const auto separator = item.find(L':');
        if (separator == std::wstring::npos) return false;
        double temperature = 0.0;
        double duty = 0.0;
        if (!ParseDouble(Trim(item.substr(0, separator)), temperature)
            || !ParseDouble(Trim(item.substr(separator + 1)), duty)
            || temperature < -40.0 || temperature > 150.0
            || duty < 0.0 || duty > 100.0) {
            return false;
        }
        points.push_back(FanCurvePoint{temperature,
            static_cast<std::uint8_t>(std::lround(duty))});
    }
    return points.size() >= 2;
}

} // namespace

ConfigManager::ConfigManager(std::filesystem::path path)
    : path_(path.empty() ? GetConfigPath() : std::move(path)) {}

bool ConfigManager::Load() {
    LoadDeviceProfiles();
    std::wifstream file(path_);
    if (!file) {
        return true;
    }

    MonitorConfiguration loaded{};
    std::wstring line;
    std::wstring section;
    while (std::getline(file, line)) {
        line = Trim(std::move(line));
        if (line.empty() || line.front() == L'#' || line.front() == L';') {
            continue;
        }
        if (line.front() == L'[' && line.back() == L']') {
            section = line.substr(1, line.size() - 2);
            continue;
        }

        const auto separator = line.find(L'=');
        if (separator == std::wstring::npos) {
            continue;
        }

        const std::wstring key = Trim(line.substr(0, separator));
        const std::wstring value = Trim(line.substr(separator + 1));
        if (section == L"PowerTuning") {
            double numeric = 0.0;
            if (key.rfind(L"curve_offset_core_", 0) == 0
                && ParseDouble(value, numeric)) {
                unsigned long core = 0;
                if (ParseUnsigned(key.substr(18), core)
                    && core <= UINT32_MAX
                    && DriverBridge::IsSafeVoltageOffset(
                        static_cast<std::int32_t>(std::lround(numeric)),
                        loaded.unsafePowerTuningOverride)) {
                    loaded.voltageCurveOffsets.push_back(
                        VoltageCurveOffset{static_cast<std::uint32_t>(core),
                            static_cast<std::int32_t>(std::lround(numeric))});
                }
            } else if (key == L"unsafe_override") {
                loaded.unsafePowerTuningOverride = value == L"1" || value == L"true";
            } else if (ParseDouble(value, numeric) && numeric >= 0.0 && numeric <= 1000.0) {
                if (key == L"ppt_watts") loaded.powerLimits.packagePowerLimitWatts = numeric;
                else if (key == L"tdc_amps") loaded.powerLimits.sustainedCurrentLimitAmps = numeric;
                else if (key == L"edc_amps") loaded.powerLimits.burstCurrentLimitAmps = numeric;
                else if (key == L"pl1_watts") loaded.powerLimits.longDurationPowerLimitWatts = numeric;
                else if (key == L"pl2_watts") loaded.powerLimits.shortDurationPowerLimitWatts = numeric;
            }
            continue;
        }
        if (section == L"FanCurves") {
            auto channel = std::find_if(loaded.fanCurves.begin(), loaded.fanCurves.end(),
                [&key](const FanCurveChannel& entry) { return entry.name == Narrow(key); });
            if (key.find(L"_hysteresis") != std::wstring::npos
                || key.find(L"_step_up") != std::wstring::npos) {
                const bool isHysteresis = key.find(L"_hysteresis") != std::wstring::npos;
                const wchar_t* suffix = isHysteresis ? L"_hysteresis" : L"_step_up";
                const std::wstring name = key.substr(0, key.size() - std::wcslen(suffix));
                channel = std::find_if(loaded.fanCurves.begin(), loaded.fanCurves.end(),
                    [&name](const FanCurveChannel& entry) {
                        return entry.name == Narrow(name);
                    });
                if (channel == loaded.fanCurves.end()) {
                    loaded.fanCurves.push_back(FanCurveChannel{});
                    channel = std::prev(loaded.fanCurves.end());
                    channel->name = Narrow(name);
                }
                double numeric = 0.0;
                if (ParseDouble(value, numeric)) {
                    if (isHysteresis) {
                        channel->hysteresisCelsius = numeric;
                    } else if (numeric >= 0.0 && numeric <= 100.0) {
                        channel->maxStepUpPercent = static_cast<std::uint8_t>(numeric);
                    }
                }
            } else {
                std::vector<FanCurvePoint> points;
                if (ParseFanCurve(value, points)) {
                    if (channel == loaded.fanCurves.end()) {
                        loaded.fanCurves.push_back(FanCurveChannel{});
                        channel = std::prev(loaded.fanCurves.end());
                        channel->name = Narrow(key);
                    }
                    channel->points = std::move(points);
                }
            }
            continue;
        }
        if (section == L"AutoProfiles") {
            ProfilePreset profile = ProfilePreset::Productivity;
            if (value == L"Gaming") {
                profile = ProfilePreset::Gaming;
            } else if (value != L"Productivity") {
                Logger::Instance().Log(L"Invalid auto-profile preset in configuration.");
                continue;
            }
            loaded.autoProfiles.push_back(AutoProfileMapping{key, profile});
            continue;
        }
        unsigned long numericValue = 0;
        if (key == L"polling_interval_ms" && ParseUnsigned(value, numericValue)
            && numericValue > 0 && numericValue <= 60000) {
            loaded.pollingIntervalMilliseconds = static_cast<std::uint32_t>(numericValue);
        } else if (key == L"rapid_trigger_tenths_mm" && ParseUnsigned(value, numericValue)
                   && numericValue <= UINT16_MAX) {
            loaded.rapidTriggerTenthsOfMillimeter = static_cast<std::uint16_t>(numericValue);
        } else if (key == L"lod_level" && ParseUnsigned(value, numericValue)
                   && numericValue <= UINT8_MAX) {
            loaded.lodLevel = static_cast<std::uint8_t>(numericValue);
        } else if (key == L"cpu_warning_percent") {
            if (!ParseDouble(value, loaded.cpuWarningPercent)) {
                Logger::Instance().Log(L"Invalid CPU warning threshold in configuration.");
            }
        } else if (key == L"gpu_warning_percent") {
            if (!ParseDouble(value, loaded.gpuWarningPercent)) {
                Logger::Instance().Log(L"Invalid GPU warning threshold in configuration.");
            }
        } else if (key == L"persist_onboard_profiles") {
            loaded.persistOnboardProfiles = value == L"1" || value == L"true";
        } else if (key == L"enable_http_server") {
            loaded.enableHttpServer = value == L"1" || value == L"true";
        } else if (key == L"http_port" && ParseUnsigned(value, numericValue)
                   && numericValue > 0 && numericValue <= UINT16_MAX) {
            loaded.httpPort = static_cast<std::uint16_t>(numericValue);
        } else if (key == L"http_bind") {
            loaded.httpBind = value;
        } else if (key == L"websocket_interval_ms" && ParseUnsigned(value, numericValue)
                   && numericValue > 0 && numericValue <= 60000) {
            loaded.websocketIntervalMilliseconds = static_cast<std::uint32_t>(numericValue);
        } else if (key == L"http_auth_token") {
            loaded.httpAuthToken = value;
        } else if (key == L"http_allowed_origins") {
            loaded.httpAllowedOrigins = value;
        } else if (key == L"target") {
            std::wistringstream targetStream(value);
            unsigned long vendorId = 0;
            unsigned long productId = 0;
            int rapidTrigger = 1;
            int lod = 1;
            wchar_t separatorOne = L'\0';
            wchar_t separatorTwo = L'\0';
            if (targetStream >> std::hex >> vendorId >> separatorOne >> productId
                >> separatorTwo >> rapidTrigger >> separatorTwo >> lod
                && separatorOne == L':' && separatorTwo == L':'
                && vendorId <= UINT16_MAX && productId <= UINT16_MAX) {
                loaded.targets.push_back(DeviceTarget{
                    static_cast<std::uint16_t>(vendorId),
                    static_cast<std::uint16_t>(productId),
                    rapidTrigger != 0,
                    lod != 0});
            }
        }
    }

    {
        std::lock_guard lock(mutex_);
        configuration_ = std::move(loaded);
    }
    return true;
}

bool ConfigManager::LoadDeviceProfiles() {
    const auto devicesPath = path_.parent_path() / L"devices.json";
    auto& registry = DeviceRegistry::Instance();
    if (!std::filesystem::exists(devicesPath)) {
        return registry.EnsureDefaultJson(devicesPath);
    }
    registry.Clear();
    return registry.LoadJson(devicesPath);
}

bool ConfigManager::Save() const {
    MonitorConfiguration configuration;
    {
        std::lock_guard lock(mutex_);
        configuration = configuration_;
    }

    std::error_code error;
    std::filesystem::create_directories(path_.parent_path(), error);
    if (error) {
        return false;
    }

    std::wofstream file(path_, std::ios::trunc);
    if (!file) {
        return false;
    }

    file << L"polling_interval_ms=" << configuration.pollingIntervalMilliseconds << L'\n';
    file << L"rapid_trigger_tenths_mm=" << configuration.rapidTriggerTenthsOfMillimeter << L'\n';
    file << L"lod_level=" << static_cast<unsigned int>(configuration.lodLevel) << L'\n';
    file << L"cpu_warning_percent=" << configuration.cpuWarningPercent << L'\n';
    file << L"gpu_warning_percent=" << configuration.gpuWarningPercent << L'\n';
    file << L"persist_onboard_profiles=" << (configuration.persistOnboardProfiles ? 1 : 0) << L'\n';
    file << L"enable_http_server=" << (configuration.enableHttpServer ? 1 : 0) << L'\n';
    file << L"http_port=" << configuration.httpPort << L'\n';
    file << L"http_bind=" << configuration.httpBind << L'\n';
    file << L"websocket_interval_ms=" << configuration.websocketIntervalMilliseconds << L'\n';
    file << L"http_auth_token=" << configuration.httpAuthToken << L'\n';
    file << L"http_allowed_origins=" << configuration.httpAllowedOrigins << L'\n';
    file << L"\n[PowerTuning]\n";
    file << L"unsafe_override=" << (configuration.unsafePowerTuningOverride ? 1 : 0) << L'\n';
    file << L"ppt_watts=" << configuration.powerLimits.packagePowerLimitWatts << L'\n';
    file << L"tdc_amps=" << configuration.powerLimits.sustainedCurrentLimitAmps << L'\n';
    file << L"edc_amps=" << configuration.powerLimits.burstCurrentLimitAmps << L'\n';
    file << L"pl1_watts=" << configuration.powerLimits.longDurationPowerLimitWatts << L'\n';
    file << L"pl2_watts=" << configuration.powerLimits.shortDurationPowerLimitWatts << L'\n';
    for (const auto& offset : configuration.voltageCurveOffsets) {
        file << L"curve_offset_core_" << offset.coreId << L'=' << offset.offsetMillivolts << L'\n';
    }
    for (const auto& target : configuration.targets) {
        file << L"target=" << std::hex << target.vendorId << L':' << target.productId
             << L':' << (target.rapidTriggerEnabled ? 1 : 0)
             << L':' << (target.lodEnabled ? 1 : 0) << std::dec << L'\n';
    }
    if (!configuration.autoProfiles.empty()) {
        file << L"[AutoProfiles]\n";
        for (const auto& mapping : configuration.autoProfiles) {
            file << mapping.executableName << L'='
                 << (mapping.profile == ProfilePreset::Gaming ? L"Gaming" : L"Productivity")
                 << L'\n';
        }
        if (!configuration.fanCurves.empty()) {
            file << L"[FanCurves]\n";
            for (const auto& channel : configuration.fanCurves) {
                file << std::wstring(channel.name.begin(), channel.name.end()) << L'=';
                for (std::size_t index = 0; index < channel.points.size(); ++index) {
                    if (index != 0) file << L',';
                    file << channel.points[index].temperatureCelsius << L':'
                         << static_cast<unsigned int>(channel.points[index].dutyPercent);
                }
                file << L'\n';
                file << std::wstring(channel.name.begin(), channel.name.end())
                     << L"_hysteresis=" << channel.hysteresisCelsius << L'\n';
                file << std::wstring(channel.name.begin(), channel.name.end())
                     << L"_step_up=" << static_cast<unsigned int>(channel.maxStepUpPercent) << L'\n';
            }
        }
    }
    return file.good();
}

bool ConfigManager::SetFanCurve(FanCurveChannel channel) {
    if (channel.name.empty() || channel.points.size() < 2) return false;
    {
        std::lock_guard lock(mutex_);
        auto existing = std::find_if(configuration_.fanCurves.begin(),
            configuration_.fanCurves.end(), [&channel](const FanCurveChannel& item) {
                return item.name == channel.name;
            });
        if (existing == configuration_.fanCurves.end()) {
            configuration_.fanCurves.push_back(std::move(channel));
        } else {
            *existing = std::move(channel);
        }
    }
    return Save();
}

bool ConfigManager::IsStartWithWindowsEnabled() const {
    RegistryKey key;
    if (RegOpenKeyExW(HKEY_CURRENT_USER, kRunKeyPath, 0, KEY_QUERY_VALUE, key.put())
        != ERROR_SUCCESS) {
        return false;
    }

    DWORD type = 0;
    DWORD byteCount = 0;
    if (RegQueryValueExW(key.get(), kRunValueName, nullptr, &type, nullptr, &byteCount)
        != ERROR_SUCCESS || (type != REG_SZ && type != REG_EXPAND_SZ) || byteCount == 0) {
        return false;
    }

    std::vector<wchar_t> value(byteCount / sizeof(wchar_t) + 1);
    if (RegQueryValueExW(key.get(), kRunValueName, nullptr, &type,
                         reinterpret_cast<LPBYTE>(value.data()), &byteCount) != ERROR_SUCCESS) {
        return false;
    }
    return !value.empty() && value.front() != L'\0';
}

bool ConfigManager::SetStartWithWindows(bool enabled) const {
    RegistryKey key;
    if (RegCreateKeyExW(HKEY_CURRENT_USER, kRunKeyPath, 0, nullptr, 0, KEY_SET_VALUE,
                        nullptr, key.put(), nullptr) != ERROR_SUCCESS) {
        Logger::Instance().Log(L"Failed to open the Windows startup registry key.");
        return false;
    }

    if (!enabled) {
        const LSTATUS status = RegDeleteValueW(key.get(), kRunValueName);
        if (status != ERROR_SUCCESS && status != ERROR_FILE_NOT_FOUND) {
            Logger::Instance().Log(L"Failed to remove the Windows startup registry value.");
            return false;
        }
        return true;
    }

    const std::wstring executablePath = GetExecutablePath();
    if (executablePath.empty()) {
        Logger::Instance().Log(L"Failed to resolve the executable path for startup registration.");
        return false;
    }

    const std::wstring command = L"\"" + executablePath + L"\"";
    const DWORD byteCount = static_cast<DWORD>((command.size() + 1) * sizeof(wchar_t));
    return RegSetValueExW(key.get(), kRunValueName, 0, REG_SZ,
                          reinterpret_cast<const BYTE*>(command.c_str()), byteCount) == ERROR_SUCCESS;
}

MonitorConfiguration ConfigManager::Snapshot() const {
    std::lock_guard lock(mutex_);
    return configuration_;
}

bool ConfigManager::SetRapidTriggerTenthsOfMillimeter(std::uint16_t value) {
    if (value == 0) {
        Logger::Instance().Log(L"Rejected zero Rapid Trigger sensitivity.");
        return false;
    }
    {
        std::lock_guard lock(mutex_);
        configuration_.rapidTriggerTenthsOfMillimeter = value;
    }
    return Save();
}

bool ConfigManager::SetLodLevel(std::uint8_t value) {
    if (value > 2) {
        Logger::Instance().Log(L"Rejected invalid LOD level.");
        return false;
    }
    {
        std::lock_guard lock(mutex_);
        configuration_.lodLevel = value;
    }
    return Save();
}

const std::filesystem::path& ConfigManager::Path() const noexcept {
    return path_;
}

std::filesystem::path ConfigManager::GetConfigPath() {
    wchar_t appData[MAX_PATH]{};
    const DWORD length = GetEnvironmentVariableW(L"APPDATA", appData, ARRAYSIZE(appData));
    if (length > 0 && length < ARRAYSIZE(appData)) {
        return std::filesystem::path(appData) / L"HardwareMonitor" / L"config.ini";
    }
    return std::filesystem::current_path() / L"config.ini";
}

} // namespace hardware_monitor
