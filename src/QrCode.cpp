#include "QrCode.hpp"

#include <algorithm>
#include <array>
#include <cstdlib>
#include <utility>

namespace hardware_monitor {
namespace {

struct VersionInfo {
    int version;
    int dataCodewords;
    int eccCodewords;
};

constexpr std::array<VersionInfo, 5> kVersions{{
    {1, 19, 7}, {2, 34, 10}, {3, 55, 15}, {4, 80, 20}, {5, 108, 26}}};

std::uint8_t GfMultiply(std::uint8_t left, std::uint8_t right) {
    std::uint8_t result = 0;
    while (right != 0) {
        if (right & 1) result ^= left;
        const bool carry = (left & 0x80) != 0;
        left = static_cast<std::uint8_t>(left << 1);
        if (carry) left ^= 0x1D;
        right = static_cast<std::uint8_t>(right >> 1);
    }
    return result;
}

std::vector<std::uint8_t> ReedSolomon(
    const std::vector<std::uint8_t>& data, int eccCount) {
    std::vector<std::uint8_t> generator(eccCount + 1);
    generator[0] = 1;
    std::uint8_t root = 1;
    for (int degree = 0; degree < eccCount; ++degree) {
        for (int index = degree + 1; index > 0; --index) {
            generator[index] ^= GfMultiply(generator[index - 1], root);
        }
        root = GfMultiply(root, 2);
    }
    std::vector<std::uint8_t> remainder(eccCount);
    for (const auto byte : data) {
        const std::uint8_t factor = static_cast<std::uint8_t>(byte ^ remainder.front());
        std::move(remainder.begin() + 1, remainder.end(), remainder.begin());
        remainder.back() = 0;
        for (int index = 0; index < eccCount; ++index) {
            remainder[index] ^= GfMultiply(generator[index + 1], factor);
        }
    }
    return remainder;
}

void AppendBits(std::vector<bool>& bits, unsigned int value, int count) {
    for (int index = count - 1; index >= 0; --index) {
        bits.push_back(((value >> index) & 1u) != 0);
    }
}

int BchRemainder(int value, int polynomial) {
    for (int valueDegree = 0; valueDegree <= 10; ++valueDegree) {
        if ((value & (1 << (14 - valueDegree))) != 0) {
            value ^= polynomial << (10 - valueDegree);
        }
    }
    return value;
}

} // namespace

QrCode QrCode::Encode(std::string_view text) {
    QrCode result;
    const VersionInfo* selected = nullptr;
    for (const auto& version : kVersions) {
        const int headerBits = 4 + 8;
        if (headerBits + static_cast<int>(text.size()) * 8 <= version.dataCodewords * 8) {
            selected = &version;
            break;
        }
    }
    if (!selected) return result;

    std::vector<bool> bits;
    AppendBits(bits, 0b0100, 4);
    AppendBits(bits, static_cast<unsigned int>(text.size()), 8);
    for (const unsigned char character : text) AppendBits(bits, character, 8);
    const int capacity = selected->dataCodewords * 8;
    AppendBits(bits, 0, (std::min)(4, capacity - static_cast<int>(bits.size())));
    while ((bits.size() & 7u) != 0) bits.push_back(false);
    std::vector<std::uint8_t> data;
    for (std::size_t index = 0; index < bits.size(); index += 8) {
        std::uint8_t byte = 0;
        for (int bit = 0; bit < 8; ++bit) byte = static_cast<std::uint8_t>(
            (byte << 1) | (bits[index + bit] ? 1 : 0));
        data.push_back(byte);
    }
    for (std::uint8_t pad = 0xEC; data.size() < static_cast<std::size_t>(selected->dataCodewords);
         pad = pad == 0xEC ? 0x11 : 0xEC) {
        data.push_back(pad);
    }
    const auto ecc = ReedSolomon(data, selected->eccCodewords);
    data.insert(data.end(), ecc.begin(), ecc.end());

    result.size_ = 17 + selected->version * 4;
    result.modules_.assign(static_cast<std::size_t>(result.size_ * result.size_), false);
    std::vector<bool> reserved(result.modules_.size(), false);
    const auto setFunction = [&](int x, int y, bool value) {
        if (x >= 0 && y >= 0 && x < result.size_ && y < result.size_) {
            result.modules_[static_cast<std::size_t>(y * result.size_ + x)] = value;
            reserved[static_cast<std::size_t>(y * result.size_ + x)] = true;
        }
    };
    const auto drawFinder = [&](int centerX, int centerY) {
        for (int y = -4; y <= 4; ++y) {
            for (int x = -4; x <= 4; ++x) {
                const int distance = (std::max)(std::abs(x), std::abs(y));
                setFunction(centerX + x, centerY + y, distance != 2 && distance != 4);
            }
        }
    };
    drawFinder(3, 3);
    drawFinder(result.size_ - 4, 3);
    drawFinder(3, result.size_ - 4);
    for (int index = 8; index < result.size_ - 8; ++index) {
        if (!reserved[static_cast<std::size_t>(6 * result.size_ + index)]) {
            setFunction(index, 6, (index & 1) == 0);
        }
        if (!reserved[static_cast<std::size_t>(index * result.size_ + 6)]) {
            setFunction(6, index, (index & 1) == 0);
        }
    }
    if (selected->version > 1) {
        const int center = 6 + (selected->version - 1) * 4;
        for (int y = -2; y <= 2; ++y) {
            for (int x = -2; x <= 2; ++x) {
                setFunction(center + x, center + y,
                    (std::max)(std::abs(x), std::abs(y)) != 1);
            }
        }
    }
    const int formatData = (0b01 << 3);
    const int formatBits = (formatData << 10) | BchRemainder(formatData << 10, 0x537);
    const int maskedFormat = formatBits ^ 0x5412;
    for (int index = 0; index < 15; ++index) {
        const bool bit = ((maskedFormat >> index) & 1) != 0;
        if (index < 6) setFunction(8, index, bit);
        else if (index < 8) setFunction(8, index + 1, bit);
        else setFunction(8, result.size_ - 15 + index, bit);
        if (index < 8) setFunction(result.size_ - index - 1, 8, bit);
        else if (index < 9) setFunction(15 - index, 8, bit);
        else setFunction(15 - index - 1, 8, bit);
    }
    setFunction(8, result.size_ - 8, true);

    std::vector<bool> codeBits;
    for (const auto byte : data) AppendBits(codeBits, byte, 8);
    std::size_t bitIndex = 0;
    int column = result.size_ - 1;
    bool upward = true;
    while (column > 0) {
        if (column == 6) --column;
        for (int offset = 0; offset < result.size_; ++offset) {
            const int y = upward ? result.size_ - 1 - offset : offset;
            for (int x = column; x >= column - 1; --x) {
                const auto position = static_cast<std::size_t>(y * result.size_ + x);
                if (reserved[position]) continue;
                bool value = bitIndex < codeBits.size() ? codeBits[bitIndex++] : false;
                if ((x + y) % 2 == 0) value = !value;
                result.modules_[position] = value;
                reserved[position] = true;
            }
        }
        upward = !upward;
        column -= 2;
    }
    return result;
}

bool QrCode::Module(int x, int y) const noexcept {
    return IsValid() && x >= 0 && y >= 0 && x < size_ && y < size_
        && modules_[static_cast<std::size_t>(y * size_ + x)];
}

std::string QrCode::RenderAnsi(int quietZone) const {
    if (!IsValid()) return {};
    std::string output;
    const int border = (std::max)(0, quietZone);
    const auto row = [&](int y) {
        output.append(static_cast<std::size_t>(border), ' ');
        for (int x = -border; x < size_ + border; ++x) {
            output += Module(x, y) ? "\xE2\x96\x88\xE2\x96\x88" : "  ";
        }
        output.push_back('\n');
    };
    for (int y = -border; y < size_ + border; ++y) row(y);
    return output;
}

} // namespace hardware_monitor
