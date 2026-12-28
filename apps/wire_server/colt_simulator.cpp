// A simulated OpenPort and Colt on a local port, for the Android app's tests.
#include <array>
#include <chrono>
#include <cstdint>
#include <iostream>
#include <optional>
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
constexpr std::string_view kDisconnectAfterErase = "--disconnect-after-erase";
constexpr std::string_view kKeepFlash = "--keep-flash";

struct Settings
{
    std::uint16_t port = 0;
    bool keep_flash = false; // between connections
    wire_server::SimulationOptions simulation;
};

int Usage()
{
    std::cerr << "usage: colt_simulator [--port N] [--delay-ms N] [--disconnect-after REQUESTS]\n"
                 "                      [--disconnect-after-erase REQUESTS] [--keep-flash 0|1]\n";
    return 2;
}

bool Set(Settings& settings, std::string_view name, int value)
{
    if (name == kPort)
    {
        settings.port = static_cast<std::uint16_t>(value);
        return value <= 65535;
    }
    if (name == kKeepFlash)
    {
        settings.keep_flash = value == 1;
        return value <= 1;
    }
    if (name == kDelay)
    {
        settings.simulation.reply_delay = std::chrono::milliseconds(value);
    }
    else if (name == kDisconnectAfter)
    {
        settings.simulation.disconnect_after = value;
    }
    else
    {
        settings.simulation.disconnect_after_erase = value;
    }
    return true;
}

// Null when the arguments make no sense.
std::optional<Settings> ParseSettings(std::span<char *const> arguments)
{
    const auto options = wire_server::ParseOptions(
        arguments, std::array{kPort, kDelay, kDisconnectAfter, kDisconnectAfterErase, kKeepFlash});
    if (!options.has_value())
    {
        return std::nullopt;
    }
    Settings settings;
    for (const auto& [name, text] : *options)
    {
        const auto value = wire_server::ParseNumber<int>(text);
        if (!value.has_value() || !Set(settings, name, *value))
        {
            return std::nullopt;
        }
    }
    return settings;
}

} // namespace

int main(int argc, char **argv)
{
    const auto settings = ParseSettings(std::span(argv, static_cast<std::size_t>(argc)).subspan(1));
    if (!settings.has_value())
    {
        return Usage();
    }
    auto listener = wire_server::LoopbackListener::Open(settings->port);
    if (!listener.has_value())
    {
        std::cerr << listener.error().detail << '\n';
        return 1;
    }
    std::cout << "listening on 127.0.0.1:" << listener->Port() << '\n' << std::flush;
    wire_server::SimulatedEcu ecu;
    while (true)
    {
        auto client = listener->Accept();
        if (!client.has_value())
        {
            std::cerr << client.error().detail << '\n';
            return 1;
        }
        if (!settings->keep_flash)
        {
            ecu = {};
        }
        wire_server::SimulatedPipe pipe(ecu, settings->simulation);
        const fastecu::Status ended = wire_server::Relay(std::move(*client), pipe);
        std::cout << (ended.has_value() ? "client left" : ended.error().detail) << '\n' << std::flush;
    }
}
