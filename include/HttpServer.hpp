#pragma once

#include <cstdint>
#include <functional>
#include <stop_token>
#include <string>
#include <string_view>
#include <thread>

namespace hardware_monitor {

class HttpServer {
public:
    using SnapshotProvider = std::function<std::string()>;
    using CommandHandler = std::function<std::string(std::string_view)>;

    HttpServer(SnapshotProvider metricsProvider, SnapshotProvider statusProvider,
               std::uint16_t port, std::string bindAddress,
               std::uint32_t websocketIntervalMilliseconds = 250,
               CommandHandler commandHandler = {},
               std::string authToken = {},
               std::string allowedOrigins = {});
    ~HttpServer();

    HttpServer(const HttpServer&) = delete;
    HttpServer& operator=(const HttpServer&) = delete;

    bool Start();
    void Stop();
    static std::string MetricsFromSnapshot(const std::string& statusJson);

private:
    void Serve(std::stop_token stopToken);
    void HandleClient(std::uintptr_t client, std::stop_token stopToken);
    bool IsAuthorized(const std::string& request) const;
    bool IsOriginAllowed(const std::string& request) const;

    SnapshotProvider metricsProvider_;
    SnapshotProvider statusProvider_;
    std::uint16_t port_;
    std::string bindAddress_;
    std::uint32_t websocketIntervalMilliseconds_;
    CommandHandler commandHandler_;
    std::string authToken_;
    std::string allowedOrigins_;
    std::jthread thread_;
    void* stopEvent_ = nullptr;
};

} // namespace hardware_monitor
