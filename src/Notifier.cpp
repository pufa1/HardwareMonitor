#include "Notifier.hpp"

#include <string>

#include <shellapi.h>

namespace hardware_monitor {

void Notifier::Attach(HWND window) noexcept {
    window_ = window;
}

void Notifier::Notify(std::wstring_view title, std::wstring_view message,
                      DWORD infoFlags) const noexcept {
    if (!window_) {
        return;
    }

    NOTIFYICONDATAW data{};
    data.cbSize = sizeof(data);
    data.hWnd = window_;
    data.uID = 1;
    data.uFlags = NIF_INFO;
    data.dwInfoFlags = infoFlags;
    const std::wstring titleText(title);
    const std::wstring messageText(message);
    wcsncpy_s(data.szInfoTitle, titleText.c_str(), _TRUNCATE);
    wcsncpy_s(data.szInfo, messageText.c_str(), _TRUNCATE);
    Shell_NotifyIconW(NIM_MODIFY, &data);
}

} // namespace hardware_monitor
