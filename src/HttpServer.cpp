#include "HttpServer.hpp"

#include <array>
#include <chrono>
#include <cstring>
#include <sstream>
#include <vector>
#include <regex>

#include <winsock2.h>
#include <ws2tcpip.h>
#include <bcrypt.h>
#include <windows.h>
#include <wincrypt.h>

#include "Logger.hpp"
#include "WebDashboard.hpp"

namespace hardware_monitor {
namespace {

constexpr char kWebSocketGuid[] = "258EAFA5-E914-47DA-95CA-C5AB0DC85B11";

std::string WebSocketAccept(const std::string& key) {
    BCRYPT_ALG_HANDLE algorithm = nullptr;
    BCRYPT_HASH_HANDLE hash = nullptr;
    DWORD objectSize = 0;
    DWORD resultSize = 0;
    if (BCryptOpenAlgorithmProvider(&algorithm, BCRYPT_SHA1_ALGORITHM, nullptr, 0) != 0
        || BCryptGetProperty(algorithm, BCRYPT_OBJECT_LENGTH,
                              reinterpret_cast<PUCHAR>(&objectSize), sizeof(objectSize),
                              &resultSize, 0) != 0) {
        if (algorithm) BCryptCloseAlgorithmProvider(algorithm, 0);
        return {};
    }
    std::vector<std::uint8_t> object(objectSize);
    std::array<std::uint8_t, 20> digest{};
    const std::string input = key + kWebSocketGuid;
    const bool valid = BCryptCreateHash(algorithm, &hash, object.data(), objectSize,
        nullptr, 0, 0) == 0
        && BCryptHashData(hash, reinterpret_cast<PUCHAR>(
            const_cast<char*>(input.data())), static_cast<ULONG>(input.size()), 0) == 0
        && BCryptFinishHash(hash, digest.data(), static_cast<ULONG>(digest.size()), 0) == 0;
    if (hash) BCryptDestroyHash(hash);
    BCryptCloseAlgorithmProvider(algorithm, 0);
    if (!valid) return {};
    DWORD encodedSize = 0;
    CryptBinaryToStringA(digest.data(), static_cast<DWORD>(digest.size()),
                         CRYPT_STRING_BASE64 | CRYPT_STRING_NOCRLF, nullptr, &encodedSize);
    std::string encoded(encodedSize, '\0');
    if (!CryptBinaryToStringA(digest.data(), static_cast<DWORD>(digest.size()),
        CRYPT_STRING_BASE64 | CRYPT_STRING_NOCRLF, encoded.data(), &encodedSize)) {
        return {};
    }
    encoded.resize(encodedSize);
    return encoded;
}

bool SendAll(SOCKET socket, const char* data, std::size_t size) {
    while (size != 0) {
        const int sent = send(socket, data, static_cast<int>(size), 0);
        if (sent <= 0) return false;
        data += sent;
        size -= static_cast<std::size_t>(sent);
    }
    return true;
}

std::string MakeFrame(const std::string& text) {
    std::string frame;
    frame.push_back(static_cast<char>(0x81));
    if (text.size() < 126) {
        frame.push_back(static_cast<char>(text.size()));
    } else {
        frame.push_back(126);
        frame.push_back(static_cast<char>((text.size() >> 8) & 0xFF));
        frame.push_back(static_cast<char>(text.size() & 0xFF));
    }
    frame += text;
    return frame;
}

} // namespace

HttpServer::HttpServer(SnapshotProvider metricsProvider, SnapshotProvider statusProvider,
                       std::uint16_t port, std::string bindAddress,
                       std::uint32_t websocketIntervalMilliseconds,
                       CommandHandler commandHandler, std::string authToken,
                       std::string allowedOrigins)
    : metricsProvider_(std::move(metricsProvider)), statusProvider_(std::move(statusProvider)),
      port_(port), bindAddress_(std::move(bindAddress)),
      websocketIntervalMilliseconds_(websocketIntervalMilliseconds),
      commandHandler_(std::move(commandHandler)),
      authToken_(std::move(authToken)),
      allowedOrigins_(std::move(allowedOrigins)),
      stopEvent_(CreateEventW(nullptr, TRUE, FALSE, nullptr)) {}

HttpServer::~HttpServer() {
    Stop();
    if (stopEvent_) CloseHandle(static_cast<HANDLE>(stopEvent_));
}

bool HttpServer::Start() {
    if (thread_.joinable() || !stopEvent_) return false;
    ResetEvent(static_cast<HANDLE>(stopEvent_));
    thread_ = std::jthread([this](std::stop_token token) { Serve(token); });
    return true;
}

void HttpServer::Stop() {
    if (!thread_.joinable()) return;
    thread_.request_stop();
    SetEvent(static_cast<HANDLE>(stopEvent_));
    thread_.join();
}

std::string HttpServer::MetricsFromSnapshot(const std::string& statusJson) {
    return "# HELP hardware_monitor_status_json Current telemetry JSON snapshot\n"
           "# TYPE hardware_monitor_status_json gauge\n"
           "hardware_monitor_status_json{value=\"" + statusJson + "\"} 1\n";
}

bool HttpServer::IsAuthorized(const std::string& request) const {
    const bool tokenValid = authToken_.empty()
        || request.find("Authorization: Bearer " + authToken_) != std::string::npos
        || request.find("?token=" + authToken_) != std::string::npos;
    const bool websocket = request.find("GET /ws") == 0;
    return tokenValid && (!websocket || IsOriginAllowed(request));
}

bool HttpServer::IsOriginAllowed(const std::string& request) const {
    if (allowedOrigins_.empty()) {
        return true;
    }
    const std::string marker = "Origin:";
    const auto begin = request.find(marker);
    if (begin == std::string::npos) {
        return false;
    }
    const auto end = request.find("\r\n", begin);
    const std::string origin = request.substr(begin + marker.size(),
        end == std::string::npos ? std::string::npos : end - begin - marker.size());
    std::string normalized = origin;
    const auto first = normalized.find_first_not_of(" \t");
    normalized = first == std::string::npos ? "" : normalized.substr(first);
    std::size_t start = 0;
    while (start < allowedOrigins_.size()) {
        const std::size_t originEnd = allowedOrigins_.find(',', start);
        const std::string allowed = allowedOrigins_.substr(
            start, originEnd == std::string::npos ? std::string::npos : originEnd - start);
        if (normalized == allowed
            || (normalized.size() > allowed.size()
                && normalized.compare(0, allowed.size(), allowed) == 0
                && normalized[allowed.size()] == ':')) {
            return true;
        }
        if (originEnd == std::string::npos) break;
        start = originEnd + 1;
    }
    return false;
}

void HttpServer::Serve(std::stop_token stopToken) {
    WSADATA data{};
    if (WSAStartup(MAKEWORD(2, 2), &data) != 0) return;
    SOCKET server = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    if (server == INVALID_SOCKET) {
        WSACleanup();
        return;
    }
    sockaddr_in address{};
    address.sin_family = AF_INET;
    address.sin_port = htons(port_);
    inet_pton(AF_INET, bindAddress_.c_str(), &address.sin_addr);
    if (bind(server, reinterpret_cast<const sockaddr*>(&address), sizeof(address)) == SOCKET_ERROR
        || listen(server, 8) == SOCKET_ERROR) {
        closesocket(server);
        WSACleanup();
        return;
    }
    Logger::Instance().Log(L"HTTP telemetry server started.");
    while (!stopToken.stop_requested()) {
        fd_set readSet{};
        FD_SET(server, &readSet);
        timeval timeout{0, 250000};
        if (select(0, &readSet, nullptr, nullptr, &timeout) <= 0) continue;
        SOCKET client = accept(server, nullptr, nullptr);
        if (client != INVALID_SOCKET) HandleClient(client, stopToken);
    }
    closesocket(server);
    WSACleanup();
}

void HttpServer::HandleClient(std::uintptr_t rawClient, std::stop_token stopToken) {
    const SOCKET client = static_cast<SOCKET>(rawClient);
    std::array<char, 8192> buffer{};
    const int received = recv(client, buffer.data(), static_cast<int>(buffer.size() - 1), 0);
    if (received <= 0) {
        closesocket(client);
        return;
    }
    const std::string request(buffer.data(), received);
    if (!IsAuthorized(request)) {
        const std::string response = "HTTP/1.1 401 Unauthorized\r\nConnection: close\r\n\r\n";
        SendAll(client, response.data(), response.size());
        closesocket(client);
        return;
    }
    const bool websocket = request.find("GET /ws") == 0;
    if (websocket) {
        const std::string marker = "Sec-WebSocket-Key:";
        const auto begin = request.find(marker);
        const auto end = request.find("\r\n", begin);
        const std::string key = begin == std::string::npos ? "" : request.substr(
            begin + marker.size(), end - begin - marker.size());
        const std::string accept = WebSocketAccept(
            key.substr(key.find_first_not_of(" \t")));
        const std::string response = "HTTP/1.1 101 Switching Protocols\r\n"
            "Upgrade: websocket\r\nConnection: Upgrade\r\nSec-WebSocket-Accept: "
            + accept + "\r\n\r\n";
        if (!SendAll(client, response.data(), response.size())) {
            closesocket(client);
            return;
        }
        u_long nonBlocking = 1;
        ioctlsocket(client, FIONBIO, &nonBlocking);
        while (!stopToken.stop_requested()) {
            std::array<unsigned char, 512> commandBuffer{};
            const int commandBytes = recv(client, reinterpret_cast<char*>(commandBuffer.data()),
                                          static_cast<int>(commandBuffer.size()), 0);
            if (commandBytes >= 2 && (commandBuffer[0] & 0x0F) == 1) {
                const std::size_t length = commandBuffer[1] & 0x7F;
                const bool masked = (commandBuffer[1] & 0x80) != 0;
                const std::size_t offset = masked ? 6 : 2;
                if (masked && length <= 125 && static_cast<std::size_t>(commandBytes) >= offset + length) {
                    std::string command(length, '\0');
                    for (std::size_t index = 0; index < length; ++index) {
                        command[index] = static_cast<char>(
                            commandBuffer[offset + index] ^ commandBuffer[2 + index % 4]);
                    }
                    std::smatch match;
                    std::string translated;
                    if (std::regex_search(command, match,
                        std::regex("\"action\"\\s*:\\s*\"([^\"]+)\""))) {
                        const std::string action = match[1].str();
                        if (action == "set_profile") {
                            std::regex profile("\"profile\"\\s*:\\s*\"([^\"]+)\"");
                            if (std::regex_search(command, match, profile)) {
                                translated = "profile " + match[1].str();
                            }
                        } else if (action == "set_rt") {
                            std::regex value("\"value\"\\s*:\\s*([0-9.]+)");
                            if (std::regex_search(command, match, value)) {
                                translated = "set --rt " + match[1].str();
                            }
                        } else if (action == "set_lod") {
                            std::regex level("\"value\"\\s*:\\s*\"([^\"]+)\"");
                            if (std::regex_search(command, match, level)) {
                                translated = "set --lod " + match[1].str();
                            }
                        } else if (action == "toggle_record") {
                            translated = "toggle_record";
                        } else if (action == "set_rgb") {
                            std::regex id("\"vid_pid\"\\s*:\\s*\"([^\"]+)\"");
                            std::regex zone("\"zone\"\\s*:\\s*([0-9]+)");
                            std::regex mode("\"mode\"\\s*:\\s*([0-9]+)");
                            std::regex red("\"red\"\\s*:\\s*([0-9]+)");
                            std::regex green("\"green\"\\s*:\\s*([0-9]+)");
                            std::regex blue("\"blue\"\\s*:\\s*([0-9]+)");
                            std::smatch idMatch, zoneMatch, modeMatch, redMatch, greenMatch, blueMatch;
                            if (std::regex_search(command, idMatch, id)
                                && std::regex_search(command, zoneMatch, zone)
                                && std::regex_search(command, modeMatch, mode)
                                && std::regex_search(command, redMatch, red)
                                && std::regex_search(command, greenMatch, green)
                                && std::regex_search(command, blueMatch, blue)) {
                                translated = "set-rgb " + idMatch[1].str()
                                    + " " + zoneMatch[1].str() + " " + modeMatch[1].str()
                                    + " " + redMatch[1].str() + " " + greenMatch[1].str()
                                    + " " + blueMatch[1].str();
                            }
                        } else if (action == "set_fan") {
                            std::regex id("\"vid_pid\"\\s*:\\s*\"([^\"]+)\"");
                            std::regex duty("\"duty\"\\s*:\\s*([0-9]+)");
                            std::smatch idMatch;
                            std::smatch dutyMatch;
                            if (std::regex_search(command, idMatch, id)
                                && std::regex_search(command, dutyMatch, duty)) {
                                translated = "set-fan " + idMatch[1].str()
                                    + " " + dutyMatch[1].str();
                            }
                        } else if (action == "set_fan_curve") {
                            std::regex channel("\"channel\"\\s*:\\s*\"([^\"]+)\"");
                            std::regex points("\"points\"\\s*:\\s*\"([^\"]+)\"");
                            std::regex hysteresis("\"hysteresis\"\\s*:\\s*([0-9.]+)");
                            std::regex step("\"step_up\"\\s*:\\s*([0-9]+)");
                            std::smatch channelMatch, pointsMatch, hysteresisMatch, stepMatch;
                            if (std::regex_search(command, channelMatch, channel)
                                && std::regex_search(command, pointsMatch, points)
                                && std::regex_search(command, hysteresisMatch, hysteresis)
                                && std::regex_search(command, stepMatch, step)) {
                                translated = "set-fan-curve " + channelMatch[1].str()
                                    + " " + pointsMatch[1].str() + " "
                                    + hysteresisMatch[1].str() + " " + stepMatch[1].str();
                            }
                        } else if (action == "set_curve_offset") {
                            std::regex core("\"core\"\\s*:\\s*([0-9]+)");
                            std::regex offsetRegex("\"offset_mv\"\\s*:\\s*(-?[0-9]+)");
                            std::smatch coreMatch, offsetMatch;
                            if (std::regex_search(command, coreMatch, core)
                                && std::regex_search(command, offsetMatch, offsetRegex)) {
                                translated = "set-curve-offset " + coreMatch[1].str()
                                    + " " + offsetMatch[1].str();
                            }
                        }
                    }
                    if (commandHandler_ && !translated.empty()) {
                        const std::string result = commandHandler_(translated);
                        const std::string reply = MakeFrame(result);
                        SendAll(client, reply.data(), reply.size());
                    }
                }
            }
            const std::string frame = MakeFrame(statusProvider_ ? statusProvider_() : "{}");
            if (!SendAll(client, frame.data(), frame.size())) break;
            std::this_thread::sleep_for(
                std::chrono::milliseconds(websocketIntervalMilliseconds_));
        }
    } else {
        const bool dashboard = request.find("GET / ") == 0
            || request.find("GET /dashboard") == 0;
        const bool manifest = request.find("GET /manifest.json") == 0;
        const bool serviceWorker = request.find("GET /service-worker.js") == 0;
        const bool metrics = request.find("GET /metrics") == 0;
        const std::string body = dashboard ? std::string(kWebDashboardHtml)
            : manifest ? std::string(kWebManifestJson)
            : serviceWorker ? std::string(kWebServiceWorkerJs)
            : metrics
            ? (metricsProvider_ ? metricsProvider_() : "")
            : (statusProvider_ ? statusProvider_() : "{}");
        const auto originBegin = request.find("Origin:");
        const auto originEnd = originBegin == std::string::npos
            ? std::string::npos : request.find("\r\n", originBegin);
        const std::string origin = originBegin == std::string::npos ? std::string()
            : request.substr(originBegin + 7,
                originEnd == std::string::npos ? std::string::npos : originEnd - originBegin - 7);
        const std::string response = "HTTP/1.1 200 OK\r\n"
            + (origin.empty() ? std::string() :
                "Access-Control-Allow-Origin: " + origin.substr(
                    origin.find_first_not_of(" \t")) + "\r\n")
            + "Content-Type: "
            + std::string(dashboard ? "text/html; charset=utf-8"
                : manifest ? "application/manifest+json"
                : serviceWorker ? "application/javascript"
                : metrics ? "text/plain" : "application/json")
            + "\r\nContent-Length: " + std::to_string(body.size())
            + "\r\nConnection: close\r\n\r\n" + body;
        SendAll(client, response.data(), response.size());
    }
    closesocket(client);
}

} // namespace hardware_monitor
