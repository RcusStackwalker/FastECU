#include "apps/wire_server/simulated_pipe.h"

#include <thread>
#include <vector>

#include "src/backend/ports/duration_cast.h"

namespace wire_server
{
namespace
{

using fastecu::ErrorKind;
using fastecu::Fail;

constexpr std::uint32_t kRomSize = 512 * 1024;

std::vector<std::uint8_t> SyntheticRom()
{
    std::vector<std::uint8_t> rom(kRomSize);
    for (std::uint32_t address = 0; address < kRomSize; ++address)
    {
        rom[address] = static_cast<std::uint8_t>((address * 31U + (address >> 8U)) & 0xffU);
    }
    return rom;
}

} // namespace

SimulatedPipe::SimulatedPipe(const SimulationOptions& options) : colt_(SyntheticRom(), kRomSize)
{
    colt_.OnRequest(
        [this, options](std::uint8_t)
        {
            std::this_thread::sleep_for(options.reply_delay);
            if (options.disconnect_after.has_value() && colt_.Requests() >= *options.disconnect_after)
            {
                colt_.Disconnect();
            }
        });
}

fastecu::Result<std::size_t> SimulatedPipe::Read(std::span<std::uint8_t> buffer, std::chrono::milliseconds timeout)
{
    const std::int32_t count = colt_.Read(buffer.data(), static_cast<std::uint32_t>(buffer.size()),
                                          fastecu::SaturatingMs<std::uint32_t>(timeout));
    if (count < 0)
    {
        return Fail(ErrorKind::kDisconnected, "simulated disconnect");
    }
    return static_cast<std::size_t>(count);
}

fastecu::Status SimulatedPipe::Write(std::span<const std::uint8_t> data, std::chrono::milliseconds /*timeout*/)
{
    if (colt_.Write(data.data(), static_cast<std::uint32_t>(data.size())) < 0)
    {
        return Fail(ErrorKind::kDisconnected, "simulated disconnect");
    }
    return {};
}

} // namespace wire_server
