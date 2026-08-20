#pragma once

#include <functional>
#include <stop_token>
#include <string>
#include <string_view>
#include <thread>

#include <windows.h>

#include "WinRAII.hpp"

namespace hardware_monitor {

class IpcServer {
public:
    using CommandHandler = std::function<std::string(std::string_view)>;

    explicit IpcServer(CommandHandler commandHandler);
    ~IpcServer();

    IpcServer(const IpcServer&) = delete;
    IpcServer& operator=(const IpcServer&) = delete;

    void Start();
    void Stop();

    static bool SendCommand(std::string_view command, std::string& response);

private:
    void Serve(std::stop_token stopToken);
    bool WaitForConnect(HANDLE pipe, HANDLE connectEvent, std::stop_token stopToken);
    bool ReadRequest(HANDLE pipe, HANDLE readEvent, std::string& request,
                     std::stop_token stopToken);
    bool WriteResponse(HANDLE pipe, HANDLE writeEvent, std::string_view response,
                       std::stop_token stopToken);

    CommandHandler commandHandler_;
    raii::UniqueHandle stopEvent_;
    std::jthread serverThread_;
};

} // namespace hardware_monitor
