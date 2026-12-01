#pragma once

#include "tacoma/core/TelemetryFrame.h"

#include <atomic>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <unordered_map>
#include <vector>

namespace ix {
class ConnectionState;
class WebSocketServer;
class WebSocket;
}  // namespace ix

namespace tacoma::transport {

class OriginCheckingServer;

class WebSocketTelemetryServer final {
public:
    struct Config {
        std::string host{"127.0.0.1"};
        std::uint16_t port{8080};
        std::size_t per_client_capacity{32};
        std::vector<std::string> allowed_origins{"http://localhost:5173"};
        std::size_t max_clients{8};
        std::uint64_t max_message_size{4096};
    };

    WebSocketTelemetryServer();
    explicit WebSocketTelemetryServer(Config config);
    ~WebSocketTelemetryServer();

    WebSocketTelemetryServer(const WebSocketTelemetryServer&) = delete;
    WebSocketTelemetryServer& operator=(const WebSocketTelemetryServer&) =
        delete;

    // Binds and starts the IXWebSocket accept loop. Throws on bind failure.
    void start();

    // Stops accepting clients, closes active sockets, and joins sender threads.
    // Repeated calls are safe.
    void stop();

    // Called by the queue-consumer thread. It only serializes and enqueues;
    // per-client sender threads perform all potentially blocking network I/O.
    void broadcast(const core::TelemetryFrame& frame);

    std::uint16_t assignedPort() const;
    std::size_t clientDropCount() const;
    std::size_t broadcastCount() const;
    std::size_t clientCount() const;

private:
    struct ClientState;

    void onConnection(
        std::weak_ptr<ix::WebSocket> socket,
        const std::shared_ptr<ix::ConnectionState>& connection_state);
    bool isOriginAllowed(const std::string& origin) const;
    void stopClient(const std::shared_ptr<ClientState>& client);
    void sendPending(const std::shared_ptr<ClientState>& client);

    friend class OriginCheckingServer;

    const Config config_;
    mutable std::mutex lifecycle_mutex_;
    std::unique_ptr<ix::WebSocketServer> websocket_server_;

    // The main thread owns lifecycle calls. IXWebSocket connection callbacks
    // update clients under clients_mutex_. The queue consumer only calls
    // broadcast(), and each ClientState sender thread owns its socket sends.
    mutable std::mutex clients_mutex_;
    std::unordered_map<std::string, std::shared_ptr<ClientState>> clients_;
    std::atomic<bool> running_{false};
    std::chrono::steady_clock::time_point server_start_{};

    // These counters are read by the main thread after all producer/consumer
    // activity, while broadcast and client callback threads update them.
    std::atomic<std::size_t> client_drops_{0};
    std::atomic<std::size_t> broadcast_count_{0};
};

}  // namespace tacoma::transport
