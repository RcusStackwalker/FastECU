// A simulated OpenPort and Colt on a local port, for the Android app's tests.
#include <array>
#include <chrono>
#include <cstdint>
#include <iostream>
#include <span>
#include <string_view>

#include "apps/wire_server/loopback.h"
#include "apps/wire_server/options.h"
#include "apps/wire_server/simulated_pipe.h"
#include "src/backend/ports/result.h"

namespace
{

constexpr std::string_view kPort = "--port";
constexpr std::string_view kDelay = "--delay-ms";
constexpr std::string_view kDisconnectAfter = "--disconnect-after";

int Usage()
{
    std::cerr << "usage: colt_simulator [--port N] [--delay-ms N] [--disconnect-after REQUESTS]\n";
    return 2;
}

} // namespace

int main(int argc, char **argv)
{
    const auto options = wire_server::ParseOptions(std::span(argv, static_cast<std::size_t>(argc)).subspan(1),
                                                   std::array{kPort, kDelay, kDisconnectAfter});
    if (!options.has_value())
    {
        return Usage();
    }
    std::uint16_t port = 0;
    wire_server::SimulationOptions simulation;
    for (const auto& [name, text] : *options)
    {
        const auto value = wire_server::ParseNumber<int>(text);
        if (!value.has_value() || (name == kPort && *value > 65535))
        {
            return Usage();
        }
        if (name == kPort)
        {
            port = static_cast<std::uint16_t>(*value);
        }
        else if (name == kDelay)
        {
            simulation.reply_delay = std::chrono::milliseconds(*value);
        }
        else
        {
            simulation.disconnect_after = *value;
        }
    }
    auto listener = wire_server::LoopbackListener::Open(port);
    if (!listener.has_value())
    {
        std::cerr << listener.error().detail << '\n';
        return 1;
    }
    std::cout << "listening on 127.0.0.1:" << listener->Port() << '\n' << std::flush;
    while (true)
    {
        auto client = listener->Accept();
        if (!client.has_value())
        {
            std::cerr << client.error().detail << '\n';
            return 1;
        }
        // Every client gets a fresh ECU.
        wire_server::SimulatedPipe pipe(simulation);
        const fastecu::Status ended = wire_server::Relay(std::move(*client), pipe);
        std::cout << (ended.has_value() ? "client left" : ended.error().detail) << '\n' << std::flush;
    }
}
