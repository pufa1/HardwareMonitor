#pragma once

#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace hardware_monitor {

class QrCode {
public:
    static QrCode Encode(std::string_view text);

    bool IsValid() const noexcept { return !modules_.empty(); }
    int Size() const noexcept { return size_; }
    bool Module(int x, int y) const noexcept;
    std::string RenderAnsi(int quietZone = 2) const;

private:
    int size_ = 0;
    std::vector<bool> modules_;
};

} // namespace hardware_monitor
