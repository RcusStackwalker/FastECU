#include "src/platform/desktop/common/transport/desktop_transport_factory.h"

#include <QString>
#include <QStringList>

#include <algorithm>
#include <format>
#include <iterator>
#include <ranges>
#include <utility>

#include "src/platform/desktop/common/serial/j2534_driver_selection.h"
#include "src/platform/desktop/common/serial/facade/serial_port_actions.h"
#include "src/platform/desktop/common/transport/desktop_can_flash_transport.h"

namespace fastecu::flash
{
namespace
{

Result<std::unique_ptr<SerialPortActions>> MakeSerial(const DesktopCanTransportConfig& config)
{
    if (!config.backend_factory)
    {
        return Fail(ErrorKind::kInvalidConfig, "no serial backend factory");
    }
    return std::make_unique<SerialPortActions>(config.backend_factory);
}

// The detected entry to drive: the one named, or the first adapter.
Result<QString> SelectAdapterEntry(SerialPortActions& serial, const std::string& port_name)
{
    const QStringList detected = serial.CheckSerialPorts();
    if (detected.isEmpty())
    {
        return Fail(ErrorKind::kDisconnected, "no serial ports detected");
    }

    QString wanted;
    if (port_name.empty())
    {
        // Not detected.front(): check_serial_ports() returns every serial
        // port sorted alphabetically, so on macOS the first entry is
        // cu.Bluetooth-Incoming-Port. open_serial_port() would then degrade
        // it to a plain serial port and report success, and every ISO-15765
        // exchange would time out against a port with no ECU behind it.
        const auto adapter = std::ranges::find_if(detected, IsJ2534CapableEntry);
        if (adapter == detected.end())
        {
            // Distinct from the empty-list case above: ports were found, none
            // of them is an adapter. Different user action -- plug the adapter
            // in, rather than check the cable.
            return Fail(ErrorKind::kDisconnected,
                        std::format("no J2534 adapter among {} detected serial ports", detected.size()));
        }
        wanted = *adapter;
    }
    else
    {
        // An absent *named* device is a configuration mistake, not a missing
        // adapter -- the adapter set was read successfully, the request just
        // did not match it. Kept distinct from the empty-list case above so an
        // agent can tell "plug something in" from "you typed the wrong name".
        wanted = QString::fromStdString(port_name);
        if (!detected.contains(wanted))
        {
            return Fail(ErrorKind::kInvalidConfig,
                        std::format("no such device: {} (detected {})", wanted.toStdString(), detected.size()));
        }
        // Accepting a named non-J2534 port only buys one read timeout per
        // exchange: ISO-15765 cannot run over a plain serial port.
        if (!IsJ2534CapableEntry(wanted))
        {
            return Fail(ErrorKind::kInvalidConfig, std::format("not a J2534 adapter: {}", wanted.toStdString()));
        }
    }
    return wanted;
}

} // namespace

Result<std::string> SelectDesktopAdapterPort(const DesktopCanTransportConfig& config)
{
    const auto made = MakeSerial(config);
    if (!made.has_value())
    {
        return std::unexpected(made.error());
    }
    return SelectAdapterEntry(**made, config.port_name)
        .transform([](const QString& entry) { return entry.toStdString(); });
}

Result<std::vector<std::string>> ListDesktopSerialPorts(const DesktopCanTransportConfig& config)
{
    auto made = MakeSerial(config);
    if (!made.has_value())
    {
        return std::unexpected(made.error());
    }
    std::unique_ptr<SerialPortActions> serial = std::move(*made);
    const auto serial_ports = serial->CheckSerialPorts();
    return serial_ports | std::views::transform([](const QString& port) { return port.toStdString(); }) |
           std::ranges::to<std::vector<std::string>>();
}

Result<std::unique_ptr<ICanFlashTransport>> OpenDesktopCanFlashTransport(const DesktopCanTransportConfig& config,
                                                                         const Iso15765Config& can)
{
    auto made = MakeSerial(config);
    if (!made.has_value())
    {
        return std::unexpected(made.error());
    }
    std::unique_ptr<SerialPortActions> serial = std::move(*made);

    const Result<QString> selected = SelectAdapterEntry(*serial, config.port_name);
    if (!selected.has_value())
    {
        return std::unexpected(selected.error());
    }
    const QString& wanted = *selected;
    // open_serial_port() consumes the selected UI-style entry from
    // serial_port_list.at(0), including the adapter description used to select
    // the J2534 path. set_serial_port() only updates a separate scalar and
    // leaves that list empty, which makes the direct backend assert on open.
    if (!serial->SetSerialPortList(QStringList{wanted}))
    {
        return Fail(ErrorKind::kInvalidConfig, std::format("set_serial_port_list({}) failed", wanted.toStdString()));
    }

    auto transport = std::make_unique<DesktopCanFlashTransport>(std::move(serial));
    return transport->Configure(can)
        .and_then([&] { return transport->Open(); })
        .transform([&] { return std::unique_ptr<ICanFlashTransport>(std::move(transport)); });
}

} // namespace fastecu::flash
