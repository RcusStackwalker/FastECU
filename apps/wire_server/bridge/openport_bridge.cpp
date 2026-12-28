// Puts a real OpenPort on a local port, for the Android app in an emulator:
// macOS does not release the adapter to the emulator itself. Whoever connects
// controls the adapter, so it listens on this computer only.
#include <QCoreApplication>

#include <array>
#include <cstdint>
#include <iostream>
#include <span>
#include <string_view>

#include "apps/wire_server/loopback.h"
#include "apps/wire_server/options.h"
#include "src/platform/desktop/common/ports/serial_pipe/qt_serial_byte_pipe.h"

namespace
{

constexpr std::string_view kDevice = "--device";
constexpr std::string_view kPort = "--port";

} // namespace

int main(int argc, char **argv)
{
    const QCoreApplication application(argc, argv);
    const auto options = wire_server::ParseOptions(std::span(argv, static_cast<std::size_t>(argc)).subspan(1),
                                                   std::array{kDevice, kPort});
    const auto port = options.has_value() && options->contains(kPort)
                          ? wire_server::ParseNumber<std::uint16_t>(options->find(kPort)->second)
                          : std::nullopt;
    if (!port.has_value() || !options->contains(kDevice))
    {
        std::cerr << "usage: openport_bridge --device /dev/cu.usbmodem... --port N\n";
        return 2;
    }
    auto listener = wire_server::LoopbackListener::Open(*port);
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
        auto pipe = QtSerialBytePipe::Open(options->find(kDevice)->second);
        if (!pipe.has_value())
        {
            std::cerr << pipe.error().detail << '\n'; // the client sees a disconnect
            continue;
        }
        std::cout << "client connected" << '\n' << std::flush;
        const fastecu::Status ended = wire_server::Relay(std::move(*client), **pipe);
        std::cout << (ended.has_value() ? "client left" : ended.error().detail) << '\n' << std::flush;
    }
}
