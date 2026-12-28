#pragma once
#include <chrono>
#include <cstdint>
#include <optional>

#include "src/backend/ports/byte_pipe.h"
#include "src/core_api/testing/simulated_colt.h"

namespace wire_server
{

struct SimulationOptions
{
    std::chrono::milliseconds reply_delay{0}; // before every ECU reply
    std::optional<int> disconnect_after;      // this many ECU requests
};

// A simulated OpenPort and Colt whose ROM is made up: the byte at address `a` is
// (a * 31 + (a >> 8)) & 0xFF. The Android tests compute the same pattern.
class SimulatedPipe final : public fastecu::IBytePipe
{
  public:
    explicit SimulatedPipe(const SimulationOptions& options);

    fastecu::Result<std::size_t> Read(std::span<std::uint8_t> buffer, std::chrono::milliseconds timeout) override;
    fastecu::Status Write(std::span<const std::uint8_t> data, std::chrono::milliseconds timeout) override;

  private:
    core_api_testing::SimulatedColt colt_;
};

} // namespace wire_server
