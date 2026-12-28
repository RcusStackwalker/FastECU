#pragma once
#include <chrono>

#include "src/backend/ports/clock.h"

namespace fastecu
{

// The process's own monotonic clock. A sleep blocks the calling thread and
// polls the token in short slices.
class SteadyClock final : public IClock
{
  public:
    std::chrono::steady_clock::time_point Now() const override;
    Status Sleep(std::chrono::milliseconds duration, const ICancellationToken& cancellation) override;
};

} // namespace fastecu
