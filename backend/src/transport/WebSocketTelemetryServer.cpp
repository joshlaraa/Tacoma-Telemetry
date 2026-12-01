#include "tacoma/transport/WebSocketTelemetryServer.h"

#include "tacoma/transport/TelemetrySerializer.h"

#include <ixwebsocket/IXConnectionState.h>
#include <ixwebsocket/IXHttp.h>
#include <ixwebsocket/IXNetSystem.h>
#include <ixwebsocket/IXSocket.h>
#include <ixwebsocket/IXWebSocketMessage.h>
#include <ixwebsocket/IXWebSocketServer.h>

#include <chrono>
#include <condition_variable>
#include <deque>
#include <stdexcept>
#include <utility>

namespace tacoma::transport {

constexpr int kHandshakeTimeoutSeconds = 3;

class OriginCheckingServer final : public ix::WebSocketServer {
public:
    OriginCheckingServer(
        WebSocketTelemetryServer* owner,
        const WebSocketTelemetryServer::Config& config)
        : ix::WebSocketServer(
              config.port,
              config.host,
              ix::SocketServer::kDefaultTcpBacklog,
              config.max_clients,
              kHandshakeTimeoutSeconds),
          owner_(owner) {
        setMaxMessageSize(config.max_message_size);
        setOnConnectionCallback(
            [this](
                std::weak_ptr<ix::WebSocket> socket,
                std::shared_ptr<ix::ConnectionState> connection_state) {
                owner_->onConnection(socket, connection_state);
            });
    }

protected:
    void handleConnection(
        std::unique_ptr<ix::Socket> socket,
        std::shared_ptr<ix::ConnectionState> connection_state) override {
        const auto parsed = ix::Http::parseRequest(
            socket, kHandshakeTimeoutSeconds);
        if (!std::get<0>(parsed)) {
            connection_state->setTerminated();
            return;
        }

        const auto request = std::get<2>(parsed);
        const bool is_websocket =
            request->headers["Upgrade"] == "websocket";
        const bool allowed_origin =
            owner_->isOriginAllowed(request->headers["Origin"]);
        if (!is_websocket || !allowed_origin) {
            ix::WebSocketHttpHeaders response_headers;
            response_headers["Content-Length"] = "0";
            const auto response = std::make_shared<ix::HttpResponse>(
                allowed_origin ? 400 : 403,
                allowed_origin ? "Bad Request" : "Forbidden",
                ix::HttpErrorCode::Ok,
                response_headers,
                std::string{});
            (void)ix::Http::sendResponse(response, socket);
            connection_state->setTerminated();
            return;
        }

        handleUpgrade(std::move(socket), connection_state, request);
        connection_state->setTerminated();
    }

private:
    WebSocketTelemetryServer* const owner_;
};

struct WebSocketTelemetryServer::ClientState {
    ClientState(
        std::weak_ptr<ix::WebSocket> socket,
        std::size_t capacity)
        : socket(std::move(socket)), capacity(capacity) {}

    bool enqueue(std::string message) {
        std::lock_guard lock(mutex);
        if (stopping) {
            return false;
        }

        bool dropped = false;
        if (pending.size() >= capacity) {
            pending.pop_front();
            dropped = true;
        }
        pending.push_back(std::move(message));
        condition.notify_one();
        return dropped;
    }

    void mark_open() {
        std::lock_guard lock(mutex);
        opened = true;
        condition.notify_one();
    }

    void request_stop() {
        std::lock_guard lock(mutex);
        stopping = true;
        active = false;
        condition.notify_all();
    }

    bool is_active() const {
        std::lock_guard lock(mutex);
        return active;
    }

    std::weak_ptr<ix::WebSocket> socket;
    const std::size_t capacity;
    mutable std::mutex mutex;
    std::condition_variable condition;
    std::deque<std::string> pending;
    bool opened{false};
    bool active{true};
    bool stopping{false};
    std::thread sender;
};

WebSocketTelemetryServer::WebSocketTelemetryServer()
    : WebSocketTelemetryServer(Config{}) {}

WebSocketTelemetryServer::WebSocketTelemetryServer(Config config)
    : config_(std::move(config)) {
    if (config_.per_client_capacity == 0) {
        throw std::invalid_argument(
            "per-client telemetry capacity must be positive");
    }
    if (config_.max_clients == 0) {
        throw std::invalid_argument("maximum client count must be positive");
    }
    if (config_.max_message_size == 0) {
        throw std::invalid_argument(
            "maximum WebSocket message size must be positive");
    }
}

WebSocketTelemetryServer::~WebSocketTelemetryServer() {
    stop();
}

void WebSocketTelemetryServer::start() {
    std::lock_guard lifecycle_lock(lifecycle_mutex_);
    if (websocket_server_) {
        return;
    }

    ix::initNetSystem();
    auto server = std::make_unique<OriginCheckingServer>(this, config_);
    const auto listen_result = server->listen();
    if (!listen_result.first) {
        ix::uninitNetSystem();
        throw std::runtime_error(
            "failed to listen for telemetry WebSockets: " +
            listen_result.second);
    }

    server_start_ = std::chrono::steady_clock::now();
    websocket_server_ = std::move(server);
    running_.store(true, std::memory_order_release);
    websocket_server_->start();
}

void WebSocketTelemetryServer::stop() {
    std::lock_guard lifecycle_lock(lifecycle_mutex_);
    running_.store(false, std::memory_order_release);
    if (!websocket_server_) {
        return;
    }

    std::vector<std::shared_ptr<ClientState>> clients;
    {
        std::lock_guard clients_lock(clients_mutex_);
        clients.reserve(clients_.size());
        for (const auto& [id, client] : clients_) {
            static_cast<void>(id);
            clients.push_back(client);
        }
    }

    for (const auto& client : clients) {
        stopClient(client);
    }
    websocket_server_->stop();

    for (const auto& client : clients) {
        if (client->sender.joinable()) {
            client->sender.join();
        }
    }

    {
        std::lock_guard clients_lock(clients_mutex_);
        clients_.clear();
    }
    websocket_server_.reset();
    ix::uninitNetSystem();
}

void WebSocketTelemetryServer::broadcast(const core::TelemetryFrame& frame) {
    if (!running_.load(std::memory_order_acquire)) {
        return;
    }

    std::string message;
    try {
        message =
            TelemetrySerializer::serialize(frame, server_start_).dump();
    } catch (const std::exception&) {
        return;
    }

    broadcast_count_.fetch_add(1, std::memory_order_relaxed);

    std::vector<std::shared_ptr<ClientState>> clients;
    {
        std::lock_guard clients_lock(clients_mutex_);
        clients.reserve(clients_.size());
        for (const auto& [id, client] : clients_) {
            static_cast<void>(id);
            if (client->is_active()) {
                clients.push_back(client);
            }
        }
    }

    for (const auto& client : clients) {
        if (client->enqueue(message)) {
            client_drops_.fetch_add(1, std::memory_order_relaxed);
        }
    }
}

std::uint16_t WebSocketTelemetryServer::assignedPort() const {
    std::lock_guard lifecycle_lock(lifecycle_mutex_);
    if (!websocket_server_) {
        return 0;
    }
    return static_cast<std::uint16_t>(websocket_server_->getPort());
}

std::size_t WebSocketTelemetryServer::clientDropCount() const {
    return client_drops_.load(std::memory_order_relaxed);
}

std::size_t WebSocketTelemetryServer::broadcastCount() const {
    return broadcast_count_.load(std::memory_order_relaxed);
}

std::size_t WebSocketTelemetryServer::clientCount() const {
    std::lock_guard clients_lock(clients_mutex_);
    std::size_t active_count = 0;
    for (const auto& [id, client] : clients_) {
        static_cast<void>(id);
        if (client->is_active()) {
            ++active_count;
        }
    }
    return active_count;
}

void WebSocketTelemetryServer::onConnection(
    std::weak_ptr<ix::WebSocket> socket,
    const std::shared_ptr<ix::ConnectionState>& connection_state) {
    auto client = std::make_shared<ClientState>(
        std::move(socket), config_.per_client_capacity);

    client->sender = std::thread(
        [this, client] { sendPending(client); });

    auto socket_handle = client->socket;
    if (auto socket_ptr = socket_handle.lock()) {
        socket_ptr->setOnMessageCallback(
            [client](
                const ix::WebSocketMessagePtr& message) {
                if (message->type == ix::WebSocketMessageType::Open) {
                    client->mark_open();
                } else if (
                    message->type == ix::WebSocketMessageType::Close ||
                    message->type == ix::WebSocketMessageType::Error) {
                    client->request_stop();
                }
                // Incoming application messages are intentionally ignored.
            });
    } else {
        client->request_stop();
    }

    {
        std::lock_guard clients_lock(clients_mutex_);
        if (!running_.load(std::memory_order_acquire)) {
            client->request_stop();
            if (client->sender.joinable()) {
                client->sender.join();
            }
            return;
        }
        clients_[connection_state->getId()] = client;
    }
}

bool WebSocketTelemetryServer::isOriginAllowed(
    const std::string& origin) const {
    for (const auto& allowed_origin : config_.allowed_origins) {
        if (origin == allowed_origin) {
            return true;
        }
    }
    return false;
}

void WebSocketTelemetryServer::stopClient(
    const std::shared_ptr<ClientState>& client) {
    client->request_stop();
    if (auto socket = client->socket.lock()) {
        socket->close();
    }
}

void WebSocketTelemetryServer::sendPending(
    const std::shared_ptr<ClientState>& client) {
    while (true) {
        std::string message;
        {
            std::unique_lock client_lock(client->mutex);
            client->condition.wait(client_lock, [&client] {
                return client->stopping ||
                       (client->opened && !client->pending.empty());
            });

            if (client->stopping) {
                return;
            }
            if (client->pending.empty()) {
                continue;
            }

            message = std::move(client->pending.front());
            client->pending.pop_front();
        }

        if (auto socket = client->socket.lock()) {
            (void)socket->sendText(message);
        } else {
            client->request_stop();
            return;
        }
    }
}

}  // namespace tacoma::transport
