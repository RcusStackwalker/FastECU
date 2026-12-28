#pragma once
#include <chrono>
#include <cstdint>
#include <optional>
#include <vector>

#include "src/backend/ports/byte_pipe.h"
#include "src/core_api/testing/simulated_colt.h"

namespace wire_server
{

struct SimulationOptions
{
    std::chrono::milliseconds reply_delay{0}; // before every ECU reply
    std::optional<int> disconnect_after;      // this many ECU requests
    // This many ECU requests after an erase, once in the life of a SimulatedEcu.
    std::optional<int> disconnect_after_erase;
};

// What an ECU keeps between connections. Its first ROM is made up: the byte at
// address `a` is (a * 31 + (a >> 8)) & 0xFF. The Android tests compute the same
// pattern.
struct SimulatedEcu
{
    SimulatedEcu();

    std::vector<std::uint8_t> flash;
    bool disconnected_after_erase = false;
};

// One connection to a simulated OpenPort with `ecu` behind it. The flash goes
// back to `ecu`, which must outlive this, when the connection ends.
class SimulatedPipe final : public fastecu::IBytePipe
{
  public:
    SimulatedPipe(SimulatedEcu& ecu, const SimulationOptions& options);
    ~SimulatedPipe() override;
    SimulatedPipe(const SimulatedPipe&) = delete;
    SimulatedPipe& operator=(const SimulatedPipe&) = delete;

    fastecu::Result<std::size_t> Read(std::span<std::uint8_t> buffer, std::chrono::milliseconds timeout) override;
    fastecu::Status Write(std::span<const std::uint8_t> data, std::chrono::milliseconds timeout) override;

  private:
    SimulatedEcu& ecu_;
    int requests_after_erase_ = 0;
    core_api_testing::SimulatedColt colt_;
};

} // namespace wire_server
