#pragma once
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <span>
#include <string>

#include "src/backend/ports/byte_pipe.h"
#include "src/backend/ports/result.h"

class QSerialPort;

// An adapter's serial port as raw bytes. Use it on the thread that opened it.
class QtSerialBytePipe final : public fastecu::IBytePipe
{
  public:
    // Accepts a bare port name or a "<port> - <description>" entry, as
    // CheckSerialPorts() lists them.
    static fastecu::Result<std::unique_ptr<QtSerialBytePipe>> Open(const std::string& port_entry);

    ~QtSerialBytePipe() override;

    fastecu::Result<std::size_t> Read(std::span<std::uint8_t> buffer, std::chrono::milliseconds timeout) override;
    fastecu::Status Write(std::span<const std::uint8_t> data, std::chrono::milliseconds timeout) override;

  private:
    explicit QtSerialBytePipe(std::unique_ptr<QSerialPort> port);

    std::unique_ptr<QSerialPort> port_;
};
