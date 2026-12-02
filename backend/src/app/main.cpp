#include "tacoma/app/CommandLineOptions.h"
#include "tacoma/core/TelemetryQueue.h"
#include "tacoma/sim/DriveProfile.h"
#include "tacoma/sim/TacomaSimulator.h"
#include "tacoma/transport/WebSocketTelemetryServer.h"

#include <atomic>
#include <chrono>
#include <condition_variable>
#include <csignal>
#include <iomanip>
#include <iostream>
#include <memory>
#include <mutex>
#include <pthread.h>
#include <thread>
#include <string_view>
#include <utility>
#include <vector>

int main(int argc, char* argv[]) {
    std::vector<std::string_view> arguments;
    arguments.reserve(argc > 1 ? static_cast<std::size_t>(argc - 1) : 0U);
    for (int index = 1; index < argc; ++index) {
        arguments.emplace_back(argv[index]);
    }

    const auto parse_result = tacoma::app::parse_command_line(arguments);
    if (parse_result.status == tacoma::app::ParseStatus::help) {
        tacoma::app::print_usage(std::cout);
        return 0;
    }
    if (parse_result.status == tacoma::app::ParseStatus::error) {
        std::cerr << "error: " << parse_result.error << "\n\n";
        tacoma::app::print_usage(std::cerr);
        return 2;
    }

    sigset_t signal_set;
    sigemptyset(&signal_set);
    sigaddset(&signal_set, SIGINT);
    // Block SIGINT in every thread so one dedicated waiter can receive it
    // synchronously; this avoids doing shutdown work inside a signal handler.
    if (pthread_sigmask(SIG_BLOCK, &signal_set, nullptr) != 0) {
        std::cerr << "failed to configure SIGINT handling\n";
        return 1;
    }

    tacoma::core::TelemetryQueue queue{32};
    tacoma::transport::WebSocketTelemetryServer server;
    try {
        server.start();
    } catch (const std::exception& error) {
        std::cerr << "failed to start telemetry server: " << error.what()
                  << '\n';
        return 1;
    }

    // These counters are shared by the simulator/consumer threads and main,
    // so atomics make the ownership boundary explicit without blocking frame
    // delivery.
    std::atomic<std::size_t> frames_produced{0};
    std::atomic<std::size_t> frames_consumed{0};
    const auto display_start = std::chrono::steady_clock::now();
    std::thread consumer(
        [&queue, &server, &frames_consumed, display_start] {
        while (const auto frame = queue.pop()) {
            frames_consumed.fetch_add(1, std::memory_order_relaxed);
            server.broadcast(*frame);
            const double elapsed_seconds =
                std::chrono::duration<double>(
                    frame->timestamp - display_start)
                    .count();
            std::cout << std::fixed << std::setprecision(1)
                      << "t=" << elapsed_seconds << "s"
                      << " speed=" << frame->speed_kmh << " km/h"
                      << " rpm=" << frame->rpm
                      << " coolant=" << frame->coolant_temp_c << " C"
                      << " throttle=" << frame->throttle_pct << "%"
                      << " load=" << frame->engine_load_pct << "%\n";
        }
        });

    std::shared_ptr<const tacoma::sim::IDriveProfile> profile =
        std::make_shared<tacoma::sim::NormalDriveProfile>();
    if (parse_result.options.scenario == tacoma::app::Scenario::mountain) {
        profile = std::make_shared<tacoma::sim::MountainClimbProfile>();
    }
    tacoma::sim::TacomaSimulator simulator(
        std::move(profile),
        parse_result.options.time_scale,
        parse_result.options.start_warm);
    // The simulator producer only enqueues here; formatting stays on the
    // consumer so a slow terminal cannot block the source callback.
    simulator.set_callback(
        [&queue, &frames_produced](
            const tacoma::core::TelemetryFrame& frame) {
            frames_produced.fetch_add(1, std::memory_order_relaxed);
            queue.push(frame);
    });

    // The signal waiter and main share this request without a data race.
    std::atomic<bool> shutdown_requested{false};
    std::mutex shutdown_mutex;
    std::condition_variable shutdown_condition;
    std::thread signal_waiter([&] {
        int received_signal = 0;
        // sigwait consumes the blocked signal without running user code from
        // an asynchronous signal context.
        // Treat a wait failure as a shutdown request too, so main cannot be
        // left waiting forever if the platform reports an unexpected error.
        (void)sigwait(&signal_set, &received_signal);
        shutdown_requested.store(true, std::memory_order_release);
        shutdown_condition.notify_one();
    });

    simulator.start();
    // SIGINT handling only records the request; main owns the ordered
    // stop-close-join sequence so the producer's final frames are retained.
    std::unique_lock shutdown_lock(shutdown_mutex);
    shutdown_condition.wait(shutdown_lock, [&] {
        return shutdown_requested.load(std::memory_order_acquire);
    });

    simulator.stop();
    queue.close();
    server.stop();
    consumer.join();
    signal_waiter.join();

    const auto queue_drops = queue.droppedCount();
    const auto client_drops = server.clientDropCount();
    std::cerr << "frames produced=" << frames_produced.load()
              << " consumed=" << frames_consumed.load()
              << " dropped=" << queue_drops + client_drops
              << " queue_dropped=" << queue_drops
              << " client_dropped=" << client_drops
              << " broadcast=" << server.broadcastCount() << '\n';
    return 0;
}
