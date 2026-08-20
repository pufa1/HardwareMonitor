#include "CrashHandler.hpp"

#include <atomic>
#include <chrono>
#include <filesystem>
#include <iomanip>
#include <sstream>

#include <windows.h>
#include <dbghelp.h>
#include <shlobj.h>

#include "Logger.hpp"

namespace hardware_monitor {
namespace {

std::atomic_bool g_installed{false};
std::atomic_bool g_handling{false};

std::filesystem::path CrashDirectory() {
    PWSTR appData = nullptr;
    std::filesystem::path result;
    if (SUCCEEDED(SHGetKnownFolderPath(FOLDERID_RoamingAppData, 0, nullptr, &appData))) {
        result = std::filesystem::path(appData) / L"HardwareMonitor" / L"crashdumps";
        CoTaskMemFree(appData);
    }
    return result;
}

LONG WINAPI UnhandledException(EXCEPTION_POINTERS* exceptionInfo) {
    if (g_handling.exchange(true)) {
        return EXCEPTION_EXECUTE_HANDLER;
    }
    const auto directory = CrashDirectory();
    std::error_code error;
    std::filesystem::create_directories(directory, error);
    const auto now = std::chrono::system_clock::now();
    const auto seconds = std::chrono::time_point_cast<std::chrono::seconds>(now);
    const auto stamp = seconds.time_since_epoch().count();
    const auto path = directory / (L"HardwareMonitor-" + std::to_wstring(stamp) + L".dmp");

    HANDLE file = CreateFileW(path.c_str(), GENERIC_WRITE, FILE_SHARE_READ, nullptr,
                               CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (file != INVALID_HANDLE_VALUE) {
        MINIDUMP_EXCEPTION_INFORMATION info{};
        info.ThreadId = GetCurrentThreadId();
        info.ExceptionPointers = exceptionInfo;
        info.ClientPointers = FALSE;
        MiniDumpWriteDump(GetCurrentProcess(), GetCurrentProcessId(), file,
                          static_cast<MINIDUMP_TYPE>(
                              MiniDumpWithThreadInfo | MiniDumpWithIndirectlyReferencedMemory),
                          exceptionInfo ? &info : nullptr, nullptr, nullptr);
        CloseHandle(file);
    }
    std::wostringstream message;
    message << L"Unhandled exception captured. code=0x" << std::hex
            << (exceptionInfo && exceptionInfo->ExceptionRecord
                    ? exceptionInfo->ExceptionRecord->ExceptionCode : 0u)
            << L" dump=" << path.wstring();
    Logger::Instance().Log(message.str());
    return EXCEPTION_EXECUTE_HANDLER;
}

} // namespace

bool CrashHandler::Install() {
    SetUnhandledExceptionFilter(UnhandledException);
    g_installed.store(true);
    Logger::Instance().Log(L"Crash handler installed.");
    return true;
}

bool CrashHandler::IsInstalled() noexcept {
    return g_installed.load();
}

} // namespace hardware_monitor
