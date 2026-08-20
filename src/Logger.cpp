#include "Logger.hpp"

#include <chrono>
#include <filesystem>
#include <fstream>
#include <iomanip>
#include <sstream>

#include <windows.h>

namespace hardware_monitor {
namespace {

std::filesystem::path GetLogPath() {
    wchar_t appData[MAX_PATH]{};
    const DWORD length = GetEnvironmentVariableW(L"APPDATA", appData, ARRAYSIZE(appData));
    if (length > 0 && length < ARRAYSIZE(appData)) {
        return std::filesystem::path(appData) / L"HardwareMonitor" / L"service.log";
    }
    return std::filesystem::current_path() / L"service.log";
}

std::wstring FormatTimestamp() {
    const auto now = std::chrono::system_clock::now();
    const auto time = std::chrono::system_clock::to_time_t(now);
    std::tm localTime{};
    localtime_s(&localTime, &time);

    std::wostringstream timestamp;
    timestamp << std::put_time(&localTime, L"%Y-%m-%d %H:%M:%S");
    return timestamp.str();
}

} // namespace

Logger& Logger::Instance() noexcept {
    static Logger logger;
    return logger;
}

Logger::Logger()
    : path_(GetLogPath()) {}

const std::filesystem::path& Logger::Path() const noexcept {
    return path_;
}

void Logger::RotateIfNeeded() noexcept {
    std::error_code error;
    if (!std::filesystem::exists(path_, error)
        || std::filesystem::file_size(path_, error) < kMaximumLogBytes) {
        return;
    }

    const auto backupPath = path_.parent_path() / L"service.log.1";
    std::filesystem::remove(backupPath, error);
    error.clear();
    std::filesystem::rename(path_, backupPath, error);
    if (error) {
        std::wofstream truncate(path_, std::ios::trunc);
    }
}

void Logger::Log(std::wstring_view message) noexcept {
    std::lock_guard lock(mutex_);
    std::error_code error;
    std::filesystem::create_directories(path_.parent_path(), error);
    if (error) {
        return;
    }

    RotateIfNeeded();
    std::wofstream file(path_, std::ios::app);
    if (!file) {
        return;
    }
    file << L'[' << FormatTimestamp() << L"] " << message << L'\n';
}

} // namespace hardware_monitor
