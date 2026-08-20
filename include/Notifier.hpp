#pragma once

#include <string_view>

#include <windows.h>

namespace hardware_monitor {

class Notifier {
public:
    Notifier() = default;

    void Attach(HWND window) noexcept;
    void Notify(std::wstring_view title, std::wstring_view message,
                DWORD infoFlags = NIIF_INFO) const noexcept;

private:
    HWND window_ = nullptr;
};

} // namespace hardware_monitor
