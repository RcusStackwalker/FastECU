#include "src/platform/desktop/common/ports/serial_pipe/qt_serial_byte_pipe.h"

#include <QSerialPort>
#include <QString>

#include <format>
#include <utility>

#include "src/backend/ports/duration_cast.h"

namespace
{

using fastecu::ErrorKind;
using fastecu::Fail;

// The adapter ignores the rate, but this is what the desktop driver asks for.
constexpr qint32 kBaudRate = 4800;

std::unexpected<fastecu::Error> PortFailure(const char *action, const QSerialPort& port)
{
    return Fail(ErrorKind::kDisconnected,
                std::format("serial port {} failed: {}", action, port.errorString().toStdString()));
}

// Why a wait failed. A vanished peer can end the wait with NoError, so only an
// explicit timeout counts as one.
bool IsTimeout(const QSerialPort& port)
{
    return port.error() == QSerialPort::TimeoutError;
}

} // namespace

QtSerialBytePipe::QtSerialBytePipe(std::unique_ptr<QSerialPort> port) : port_(std::move(port))
{
}

QtSerialBytePipe::~QtSerialBytePipe() = default;

fastecu::Result<std::unique_ptr<QtSerialBytePipe>> QtSerialBytePipe::Open(const std::string& port_entry)
{
    const std::string name = port_entry.substr(0, port_entry.find(" - "));
    auto port = std::make_unique<QSerialPort>();
    port->setPortName(QString::fromStdString(name));
    port->setBaudRate(kBaudRate);
    port->setDataBits(QSerialPort::Data8);
    port->setStopBits(QSerialPort::OneStop);
    port->setParity(QSerialPort::NoParity);
    port->setFlowControl(QSerialPort::NoFlowControl);
    if (!port->open(QIODevice::ReadWrite))
    {
        return Fail(ErrorKind::kDisconnected,
                    std::format("cannot open {}: {}", name, port->errorString().toStdString()));
    }
    port->clear();
    return std::unique_ptr<QtSerialBytePipe>(new QtSerialBytePipe(std::move(port)));
}

fastecu::Result<std::size_t> QtSerialBytePipe::Read(std::span<std::uint8_t> buffer, std::chrono::milliseconds timeout)
{
    if (port_->bytesAvailable() == 0)
    {
        port_->clearError();
        if (!port_->waitForReadyRead(fastecu::SaturatingMs<int>(timeout)))
        {
            if (IsTimeout(*port_))
            {
                return std::size_t{0};
            }
            return PortFailure("read", *port_);
        }
    }
    const qint64 count = port_->read(reinterpret_cast<char *>(buffer.data()), static_cast<qint64>(buffer.size()));
    if (count < 0)
    {
        return PortFailure("read", *port_);
    }
    return static_cast<std::size_t>(count);
}

fastecu::Status QtSerialBytePipe::Write(std::span<const std::uint8_t> data, std::chrono::milliseconds timeout)
{
    port_->clearError();
    if (port_->write(reinterpret_cast<const char *>(data.data()), static_cast<qint64>(data.size())) !=
        static_cast<qint64>(data.size()))
    {
        return PortFailure("write", *port_);
    }
    while (port_->bytesToWrite() > 0)
    {
        if (!port_->waitForBytesWritten(fastecu::SaturatingMs<int>(timeout)))
        {
            if (IsTimeout(*port_))
            {
                return Fail(ErrorKind::kTimeout, "serial port write timed out");
            }
            return PortFailure("write", *port_);
        }
    }
    return {};
}
