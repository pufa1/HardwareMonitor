#pragma once

#include <cstdint>
#include <filesystem>
#include <mutex>
#include <string_view>

namespace hardware_monitor {

class Logger {
public:
    static Logger& Instance() noexcept;

    void Log(std::wstring_view message) noexcept;
    const std::filesystem::path& Path() const noexcept;

private:
    Logger();

    void RotateIfNeeded() noexcept;

    static constexpr std::uintmax_t kMaximumLogBytes = 2 * 1024 * 1024;

    std::filesystem::path path_;
    std::mutex mutex_;
};

} // namespace hardware_monitor
