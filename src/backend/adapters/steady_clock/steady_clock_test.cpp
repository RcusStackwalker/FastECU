#include "src/backend/adapters/steady_clock/steady_clock.h"

#include <chrono>

#include <gmock/gmock.h>
#include <gtest/gtest.h>

#include "src/backend/ports/cancellation.h"
#include "src/backend/ports/manual_cancellation_token.h"
#include "src/backend/ports/testing/result_matchers.h"

namespace fastecu
{
namespace
{

using namespace std::chrono_literals;
using testing::IsErr;
using testing::IsOk;

// Reports a cancellation from its third poll.
class CancelsOnThirdPoll final : public ICancellationToken
{
  public:
    bool Cancelled() const override
    {
        return ++polls_ >= 3;
    }

  private:
    mutable int polls_ = 0;
};

TEST(SteadyClock, SleepLastsAtLeastTheDuration)
{
    SteadyClock clock;
    const ManualCancellationToken never;
    const auto start = clock.Now();

    EXPECT_THAT(clock.Sleep(20ms, never), IsOk());

    EXPECT_GE(clock.Now() - start, 20ms);
}

TEST(SteadyClock, ACancelledSleepReturnsPromptly)
{
    SteadyClock clock;
    ManualCancellationToken cancelled;
    cancelled.Cancel();
    const auto start = clock.Now();

    EXPECT_THAT(clock.Sleep(10s, cancelled), IsErr(ErrorKind::kCancelled));

    EXPECT_LT(clock.Now() - start, 1s);
}

TEST(SteadyClock, ACancelDuringSleepStopsIt)
{
    SteadyClock clock;
    const CancelsOnThirdPoll cancellation;
    const auto start = clock.Now();

    EXPECT_THAT(clock.Sleep(10s, cancellation), IsErr(ErrorKind::kCancelled));

    EXPECT_LT(clock.Now() - start, 1s);
}

TEST(SteadyClock, ANonPositiveSleepReturnsAtOnce)
{
    SteadyClock clock;
    const ManualCancellationToken never;

    EXPECT_THAT(clock.Sleep(0ms, never), IsOk());
    EXPECT_THAT(clock.Sleep(-1ms, never), IsOk());
}

} // namespace
} // namespace fastecu
