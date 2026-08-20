#include "InputBenchmark.hpp"

#include <algorithm>
#include <cmath>
#include <cwchar>
#include <iomanip>
#include <numeric>
#include <sstream>

#include <windows.h>

namespace hardware_monitor {
namespace {

struct RawInputContext {
    std::uint16_t vendorId = 0;
    std::uint16_t productId = 0;
    std::int64_t frequency = 0;
    std::int64_t lastQpc = 0;
    std::vector<double> intervals;
};

bool MatchesDevice(HANDLE device, std::uint16_t vid, std::uint16_t pid) {
    UINT size = 0;
    if (GetRawInputDeviceInfoW(device, RIDI_DEVICENAME, nullptr, &size) == static_cast<UINT>(-1)
        || size == 0) return false;
    std::wstring name(size, L'\0');
    if (GetRawInputDeviceInfoW(device, RIDI_DEVICENAME, name.data(), &size) == static_cast<UINT>(-1)) {
        return false;
    }
    std::wstringstream stream(name);
    std::wstring normalized;
    std::getline(stream, normalized);
    const auto vidPosition = normalized.find(L"VID_");
    const auto pidPosition = normalized.find(L"PID_");
    if (vidPosition == std::wstring::npos || pidPosition == std::wstring::npos) return false;
    const auto parsed = [](const std::wstring& value, std::size_t position) {
        return static_cast<unsigned long>(std::wcstoul(value.c_str() + position + 4, nullptr, 16));
    };
    return parsed(normalized, vidPosition) == vid && parsed(normalized, pidPosition) == pid;
}

LRESULT CALLBACK RawInputWndProc(HWND window, UINT message, WPARAM wParam, LPARAM lParam) {
    auto* context = reinterpret_cast<RawInputContext*>(
        GetWindowLongPtrW(window, GWLP_USERDATA));
    if (message == WM_NCCREATE) {
        const auto* create = reinterpret_cast<const CREATESTRUCTW*>(lParam);
        context = static_cast<RawInputContext*>(create->lpCreateParams);
        SetWindowLongPtrW(window, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(context));
    }
    if (context && message == WM_INPUT) {
        UINT size = 0;
        GetRawInputData(reinterpret_cast<HRAWINPUT>(lParam), RID_INPUT, nullptr, &size,
                        sizeof(RAWINPUTHEADER));
        std::vector<std::uint8_t> buffer(size);
        if (GetRawInputData(reinterpret_cast<HRAWINPUT>(lParam), RID_INPUT, buffer.data(), &size,
                            sizeof(RAWINPUTHEADER)) == size) {
            const auto* raw = reinterpret_cast<const RAWINPUT*>(buffer.data());
            if (MatchesDevice(raw->header.hDevice, context->vendorId, context->productId)) {
                LARGE_INTEGER now{};
                QueryPerformanceCounter(&now);
                if (context->lastQpc != 0) {
                    context->intervals.push_back((now.QuadPart - context->lastQpc)
                        * 1000.0 / static_cast<double>(context->frequency));
                }
                context->lastQpc = now.QuadPart;
            }
        }
        return 0;
    }
    return DefWindowProcW(window, message, wParam, lParam);
}

} // namespace

InputPollingReport InputBenchmark::AnalyzeIntervals(
    std::uint16_t vendorId, std::uint16_t productId,
    const std::vector<double>& intervalsMilliseconds) {
    InputPollingReport report{vendorId, productId, intervalsMilliseconds.size()};
    if (intervalsMilliseconds.empty()) return report;
    const double mean = std::accumulate(intervalsMilliseconds.begin(),
        intervalsMilliseconds.end(), 0.0) / intervalsMilliseconds.size();
    double variance = 0.0;
    for (const double interval : intervalsMilliseconds) {
        variance += (interval - mean) * (interval - mean);
        if (interval > mean * 1.5) ++report.delayedPackets;
    }
    report.meanIntervalMilliseconds = mean;
    report.jitterSigmaMilliseconds = std::sqrt(variance / intervalsMilliseconds.size());
    report.activeFrequencyHz = mean > 0.0 ? 1000.0 / mean : 0.0;
    report.histogram.assign(8, 0);
    for (const double interval : intervalsMilliseconds) {
        const auto bucket = static_cast<std::size_t>(
            std::clamp(interval / 0.125, 0.0, 7.999));
        ++report.histogram[bucket];
    }
    return report;
}

std::string InputBenchmark::FormatReport(const InputPollingReport& report) {
    std::ostringstream output;
    output << std::fixed << std::setprecision(2)
           << "HID " << std::hex << report.vendorId << ':' << report.productId << std::dec << '\n'
           << "Packets: " << report.packetCount << '\n'
           << "Active frequency: " << report.activeFrequencyHz << " Hz\n"
           << "Mean interval: " << report.meanIntervalMilliseconds << " ms\n"
           << "Jitter sigma: " << report.jitterSigmaMilliseconds << " ms\n"
           << "Delayed packets: " << report.delayedPackets << "\nHistogram: ";
    for (const auto bucket : report.histogram) output << bucket << ' ';
    return output.str() + '\n';
}

InputPollingReport InputBenchmark::Run(std::uint16_t vendorId, std::uint16_t productId,
                                       std::uint32_t durationMilliseconds) {
    RawInputContext context{vendorId, productId};
    LARGE_INTEGER frequency{};
    QueryPerformanceFrequency(&frequency);
    context.frequency = frequency.QuadPart;
    const wchar_t className[] = L"HardwareMonitor.RawInputBenchmark";
    WNDCLASSW windowClass{};
    windowClass.lpfnWndProc = RawInputWndProc;
    windowClass.hInstance = GetModuleHandleW(nullptr);
    windowClass.lpszClassName = className;
    RegisterClassW(&windowClass);
    HWND window = CreateWindowExW(0, className, L"", 0, 0, 0, 0, 0,
        HWND_MESSAGE, nullptr, windowClass.hInstance, &context);
    if (!window) return AnalyzeIntervals(vendorId, productId, {});
    RAWINPUTDEVICE devices[] = {
        {0x01, 0x02, RIDEV_INPUTSINK, window},
        {0x01, 0x06, RIDEV_INPUTSINK, window}
    };
    RegisterRawInputDevices(devices, 2, sizeof(RAWINPUTDEVICE));
    const auto deadline = GetTickCount64() + durationMilliseconds;
    MSG message{};
    while (GetTickCount64() < deadline) {
        while (PeekMessageW(&message, window, 0, 0, PM_REMOVE)) {
            TranslateMessage(&message);
            DispatchMessageW(&message);
        }
        Sleep(1);
    }
    DestroyWindow(window);
    return AnalyzeIntervals(vendorId, productId, context.intervals);
}

} // namespace hardware_monitor
