#include "src/backend/adapters/steady_clock/steady_clock.h"

#include <algorithm>
#include <thread>

namespace fastecu
{

std::chrono::steady_clock::time_point SteadyClock::Now() const
{
    return std::chrono::steady_clock::now();
}

Status SteadyClock::Sleep(std::chrono::milliseconds duration, const ICancellationToken& cancellation)
{
    constexpr std::chrono::milliseconds kSlice{10};
    const auto deadline = Now() + duration;
    for (auto now = Now(); now < deadline; now = Now())
    {
        if (cancellation.Cancelled())
        {
            return Fail(ErrorKind::kCancelled, "sleep cancelled");
        }
        std::this_thread::sleep_until(std::min(now + kSlice, deadline));
    }
    return {};
}

} // namespace fastecu
