#include "IpcServer.hpp"

#include <array>
#include <utility>

#include "Logger.hpp"

namespace hardware_monitor {
namespace {

constexpr wchar_t kPipeName[] = L"\\\\.\\pipe\\HardwareMonitor_IPC";
constexpr DWORD kPipeBufferSize = 8192;

raii::UniqueHandle CreateEventHandle() {
    return raii::UniqueHandle(CreateEventW(nullptr, TRUE, FALSE, nullptr));
}

bool IsStopSignaled(HANDLE stopEvent) {
    return WaitForSingleObject(stopEvent, 0) == WAIT_OBJECT_0;
}

} // namespace

IpcServer::IpcServer(CommandHandler commandHandler)
    : commandHandler_(std::move(commandHandler)),
      stopEvent_(CreateEventHandle()) {}

IpcServer::~IpcServer() {
    Stop();
}

void IpcServer::Start() {
    if (serverThread_.joinable() || !stopEvent_) {
        return;
    }
    ResetEvent(stopEvent_.get());
    serverThread_ = std::jthread([this](std::stop_token stopToken) { Serve(stopToken); });
    Logger::Instance().Log(L"IPC named pipe server started.");
}

void IpcServer::Stop() {
    if (!serverThread_.joinable()) {
        return;
    }
    serverThread_.request_stop();
    SetEvent(stopEvent_.get());
    serverThread_.join();
    Logger::Instance().Log(L"IPC named pipe server stopped.");
}

bool IpcServer::WaitForConnect(HANDLE pipe, HANDLE connectEvent, std::stop_token stopToken) {
    OVERLAPPED overlapped{};
    overlapped.hEvent = connectEvent;
    const BOOL connected = ConnectNamedPipe(pipe, &overlapped);
    if (connected == TRUE) {
        return true;
    }
    const DWORD connectError = GetLastError();
    if (connectError != ERROR_IO_PENDING) {
        return connectError == ERROR_PIPE_CONNECTED;
    }

    const HANDLE handles[] = {connectEvent, stopEvent_.get()};
    const DWORD result = WaitForMultipleObjects(2, handles, FALSE, INFINITE);
    if (result != WAIT_OBJECT_0 || stopToken.stop_requested()) {
        CancelIoEx(pipe, &overlapped);
        return false;
    }

    DWORD transferred = 0;
    return GetOverlappedResult(pipe, &overlapped, &transferred, FALSE) == TRUE;
}

bool IpcServer::ReadRequest(HANDLE pipe, HANDLE readEvent, std::string& request,
                            std::stop_token stopToken) {
    std::array<char, kPipeBufferSize> buffer{};
    OVERLAPPED overlapped{};
    overlapped.hEvent = readEvent;
    DWORD bytesRead = 0;
    const BOOL read = ReadFile(pipe, buffer.data(), static_cast<DWORD>(buffer.size() - 1),
                               &bytesRead, &overlapped);
    if (read == FALSE && GetLastError() != ERROR_IO_PENDING) {
        return false;
    }

    const HANDLE handles[] = {readEvent, stopEvent_.get()};
    const DWORD result = WaitForMultipleObjects(2, handles, FALSE, INFINITE);
    if (result != WAIT_OBJECT_0 || stopToken.stop_requested()) {
        CancelIoEx(pipe, &overlapped);
        return false;
    }
    if (read == FALSE && !GetOverlappedResult(pipe, &overlapped, &bytesRead, FALSE)) {
        return false;
    }

    request.assign(buffer.data(), bytesRead);
    return true;
}

bool IpcServer::WriteResponse(HANDLE pipe, HANDLE writeEvent, std::string_view response,
                              std::stop_token stopToken) {
    OVERLAPPED overlapped{};
    overlapped.hEvent = writeEvent;
    DWORD bytesWritten = 0;
    const BOOL written = WriteFile(pipe, response.data(), static_cast<DWORD>(response.size()),
                                   &bytesWritten, &overlapped);
    if (written == FALSE && GetLastError() != ERROR_IO_PENDING) {
        return false;
    }

    const HANDLE handles[] = {writeEvent, stopEvent_.get()};
    const DWORD result = WaitForMultipleObjects(2, handles, FALSE, INFINITE);
    if (result != WAIT_OBJECT_0 || stopToken.stop_requested()) {
        CancelIoEx(pipe, &overlapped);
        return false;
    }
    if (written == FALSE && !GetOverlappedResult(pipe, &overlapped, &bytesWritten, FALSE)) {
        return false;
    }
    return bytesWritten == response.size() || written == TRUE;
}

void IpcServer::Serve(std::stop_token stopToken) {
    while (!stopToken.stop_requested()) {
        raii::UniqueHandle pipe(CreateNamedPipeW(
            kPipeName, PIPE_ACCESS_DUPLEX | FILE_FLAG_OVERLAPPED,
            PIPE_TYPE_MESSAGE | PIPE_READMODE_MESSAGE | PIPE_WAIT,
            1, kPipeBufferSize, kPipeBufferSize, 0, nullptr));
        if (!pipe) {
            Logger::Instance().Log(L"IPC named pipe creation failed.");
            return;
        }

        raii::UniqueHandle connectEvent = CreateEventHandle();
        raii::UniqueHandle readEvent = CreateEventHandle();
        raii::UniqueHandle writeEvent = CreateEventHandle();
        if (!connectEvent || !readEvent || !writeEvent) {
            Logger::Instance().Log(L"IPC overlapped event creation failed.");
            return;
        }

        if (!WaitForConnect(pipe.get(), connectEvent.get(), stopToken)) {
            if (IsStopSignaled(stopEvent_.get())) {
                return;
            }
            continue;
        }

        std::string request;
        if (ReadRequest(pipe.get(), readEvent.get(), request, stopToken)) {
            Logger::Instance().Log(L"IPC command received.");
            const std::string response = commandHandler_ ? commandHandler_(request) : "error\n";
            WriteResponse(pipe.get(), writeEvent.get(), response, stopToken);
        }
        DisconnectNamedPipe(pipe.get());
    }
}

bool IpcServer::SendCommand(std::string_view command, std::string& response) {
    if (!WaitNamedPipeW(kPipeName, 2000)) {
        return false;
    }
    raii::UniqueHandle pipe(CreateFileW(
        kPipeName, GENERIC_READ | GENERIC_WRITE, 0, nullptr, OPEN_EXISTING, 0, nullptr));
    if (!pipe) {
        return false;
    }

    DWORD bytesWritten = 0;
    if (!WriteFile(pipe.get(), command.data(), static_cast<DWORD>(command.size()),
                   &bytesWritten, nullptr)) {
        return false;
    }

    std::array<char, kPipeBufferSize> buffer{};
    DWORD bytesRead = 0;
    if (!ReadFile(pipe.get(), buffer.data(), static_cast<DWORD>(buffer.size() - 1),
                  &bytesRead, nullptr)) {
        return false;
    }
    response.assign(buffer.data(), bytesRead);
    return true;
}

} // namespace hardware_monitor
