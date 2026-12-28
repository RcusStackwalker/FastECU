#pragma once
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <span>

#include "src/backend/ports/result.h"

namespace fastecu
{

// Raw bytes to and from an adapter, whatever carries them. The owner opens the
// underlying device before handing out the pipe and closes it afterwards.
class IBytePipe
{
  public:
    virtual ~IBytePipe() = default;
    // Bytes placed in `buffer`; 0 when `timeout` passes with no data.
    virtual Result<std::size_t> Read(std::span<std::uint8_t> buffer, std::chrono::milliseconds timeout) = 0;
    // Succeeds once every byte is accepted.
    virtual Status Write(std::span<const std::uint8_t> data, std::chrono::milliseconds timeout) = 0;
};

} // namespace fastecu
