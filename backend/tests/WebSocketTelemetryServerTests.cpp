#include "tacoma/transport/WebSocketTelemetryServer.h"

#include <gtest/gtest.h>

#include <ixwebsocket/IXNetSystem.h>
#include <ixwebsocket/IXWebSocket.h>
#include <ixwebsocket/IXWebSocketMessage.h>

#include <nlohmann/json.hpp>

#include <chrono>
#include <condition_variable>
#include <cstddef>
#include <cstdint>
#include <mutex>
#include <string>
#include <vector>

namespace {

using tacoma::core::TelemetryFrame;
using tacoma::transport::WebSocketTelemetryServer;

constexpr auto kTestTimeout = std::chrono::seconds{5};

WebSocketTelemetryServer::Config test_config() {
    WebSocketTelemetryServer::Config config;
    config.port = 0;
    return config;
}

struct ClientCapture {
    std::mutex mutex;
    std::condition_variable condition;
    bool opened{false};
    bool closed{false};
    std::vector<nlohmann::json> messages;
};

template <typename Predicate>
bool wait_for(ClientCapture& capture, Predicate predicate) {
    std::unique_lock lock(capture.mutex);
    return capture.condition.wait_for(lock, kTestTimeout, predicate);
}

void configure_client(
    ix::WebSocket& client,
    ClientCapture& capture,
    std::uint16_t port,
    const std::string& origin = "http://localhost:5173") {
    client.setUrl("ws://127.0.0.1:" + std::to_string(port));
    ix::WebSocketHttpHeaders headers;
    headers["Origin"] = origin;
    client.setExtraHeaders(headers);
    client.setOnMessageCallback(
        [&capture](const ix::WebSocketMessagePtr& message) {
            {
                std::lock_guard lock(capture.mutex);
                if (message->type == ix::WebSocketMessageType::Open) {
                    capture.opened = true;
                } else if (
                    message->type == ix::WebSocketMessageType::Message) {
                    capture.messages.push_back(
                        nlohmann::json::parse(message->str));
                } else if (
                    message->type == ix::WebSocketMessageType::Close ||
                    message->type == ix::WebSocketMessageType::Error) {
                    capture.closed = true;
                }
            }
            capture.condition.notify_all();
        });
}

TelemetryFrame frame_at(
    std::chrono::steady_clock::time_point timestamp) {
    TelemetryFrame frame;
    frame.timestamp = timestamp;
    frame.speed_kmh = 40.0;
    frame.rpm = 2000.0;
    frame.coolant_temp_c = 88.0;
    frame.throttle_pct = 30.0;
    frame.engine_load_pct = 42.0;
    return frame;
}

void stop_server_and_client(
    WebSocketTelemetryServer& server,
    ix::WebSocket& client) {
    client.stop();
    server.stop();
}

}  // namespace

TEST(WebSocketTelemetryServerTest, DefaultConfigUsesProductionPort) {
    EXPECT_EQ(WebSocketTelemetryServer::Config{}.port, 8080);
}

TEST(WebSocketTelemetryServerTest, DeliversFramesWithIncreasingTimestamps) {
    WebSocketTelemetryServer server(test_config());
    server.start();

    ClientCapture capture;
    ix::WebSocket client;
    configure_client(client, capture, server.assignedPort());
    client.start();
    ASSERT_TRUE(wait_for(capture, [&capture] { return capture.opened; }));

    const auto first_timestamp =
        std::chrono::steady_clock::now() + std::chrono::seconds{1};
    constexpr std::size_t frame_count = 5;
    for (std::size_t index = 0; index < frame_count; ++index) {
        server.broadcast(frame_at(
            first_timestamp + std::chrono::milliseconds{
                                  static_cast<int>(index) + 1}));
    }

    ASSERT_TRUE(wait_for(capture, [&capture] {
        return capture.messages.size() >= frame_count;
    }));
    ASSERT_EQ(capture.messages.size(), frame_count);
    for (std::size_t index = 1; index < capture.messages.size(); ++index) {
        EXPECT_LT(
            capture.messages[index - 1].at("timestamp").get<double>(),
            capture.messages[index].at("timestamp").get<double>());
    }

    stop_server_and_client(server, client);
}

TEST(WebSocketTelemetryServerTest, ContinuesBroadcastingAfterClientDisconnects) {
    WebSocketTelemetryServer server(test_config());
    server.start();

    ClientCapture first_capture;
    ix::WebSocket first_client;
    configure_client(first_client, first_capture, server.assignedPort());
    first_client.start();
    ASSERT_TRUE(
        wait_for(first_capture, [&first_capture] { return first_capture.opened; }));

    ClientCapture second_capture;
    ix::WebSocket second_client;
    configure_client(second_client, second_capture, server.assignedPort());
    second_client.start();
    ASSERT_TRUE(wait_for(
        second_capture, [&second_capture] { return second_capture.opened; }));

    const auto timestamp =
        std::chrono::steady_clock::now() + std::chrono::seconds{1};
    server.broadcast(frame_at(timestamp));
    ASSERT_TRUE(wait_for(first_capture, [&first_capture] {
        return first_capture.messages.size() == 1;
    }));
    ASSERT_TRUE(wait_for(second_capture, [&second_capture] {
        return second_capture.messages.size() == 1;
    }));

    first_client.stop();
    server.broadcast(frame_at(timestamp + std::chrono::milliseconds{1}));
    ASSERT_TRUE(wait_for(second_capture, [&second_capture] {
        return second_capture.messages.size() == 2;
    }));
    {
        std::lock_guard lock(first_capture.mutex);
        EXPECT_EQ(first_capture.messages.size(), 1U);
    }

    second_client.stop();
    server.stop();
}

TEST(WebSocketTelemetryServerTest, ShutsDownWithConnectedClient) {
    WebSocketTelemetryServer server(test_config());
    server.start();

    ClientCapture capture;
    ix::WebSocket client;
    configure_client(client, capture, server.assignedPort());
    client.start();
    ASSERT_TRUE(wait_for(capture, [&capture] { return capture.opened; }));

    server.stop();

    EXPECT_TRUE(wait_for(capture, [&capture] { return capture.closed; }));
    client.stop();
}

TEST(WebSocketTelemetryServerTest, RejectsDisallowedOrigin) {
    WebSocketTelemetryServer server(test_config());
    server.start();

    ClientCapture capture;
    ix::WebSocket client;
    configure_client(
        client, capture, server.assignedPort(), "http://evil.example");
    client.start();

    EXPECT_TRUE(wait_for(capture, [&capture] { return capture.closed; }));
    EXPECT_EQ(server.clientCount(), 0U);
    client.stop();
    server.stop();
}

TEST(WebSocketTelemetryServerTest, IgnoresInboundMessages) {
    WebSocketTelemetryServer server(test_config());
    server.start();

    ClientCapture capture;
    ix::WebSocket client;
    configure_client(client, capture, server.assignedPort());
    client.start();
    ASSERT_TRUE(wait_for(capture, [&capture] { return capture.opened; }));

    client.sendText("this is ignored");
    server.broadcast(frame_at(
        std::chrono::steady_clock::now() + std::chrono::seconds{1}));

    ASSERT_TRUE(wait_for(capture, [&capture] {
        return capture.messages.size() == 1;
    }));
    {
        std::lock_guard lock(capture.mutex);
        EXPECT_EQ(capture.messages.front().at("v"), 1);
    }

    stop_server_and_client(server, client);
}

TEST(WebSocketTelemetryServerTest, EnforcesMaximumInboundMessageSize) {
    auto config = test_config();
    config.max_message_size = 32;
    WebSocketTelemetryServer server(config);
    server.start();

    ClientCapture capture;
    ix::WebSocket client;
    configure_client(client, capture, server.assignedPort());
    client.start();
    ASSERT_TRUE(wait_for(capture, [&capture] { return capture.opened; }));

    client.sendText(std::string(128, 'x'));
    EXPECT_TRUE(wait_for(capture, [&capture] { return capture.closed; }));

    client.stop();
    server.stop();
}

TEST(WebSocketTelemetryServerTest, CapsConcurrentClients) {
    auto config = test_config();
    config.max_clients = 1;
    WebSocketTelemetryServer server(config);
    server.start();

    ClientCapture first_capture;
    ix::WebSocket first_client;
    configure_client(first_client, first_capture, server.assignedPort());
    first_client.start();
    ASSERT_TRUE(
        wait_for(first_capture, [&first_capture] { return first_capture.opened; }));

    ClientCapture second_capture;
    ix::WebSocket second_client;
    configure_client(second_client, second_capture, server.assignedPort());
    second_client.start();
    ASSERT_TRUE(wait_for(
        second_capture, [&second_capture] { return second_capture.closed; }));
    {
        std::lock_guard lock(second_capture.mutex);
        EXPECT_FALSE(second_capture.opened);
    }

    second_client.stop();
    first_client.stop();
    server.stop();
}
