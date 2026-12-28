#include "apps/wire_server/simulated_pipe.h"

#include <array>
#include <chrono>
#include <string_view>

#include <gmock/gmock.h>
#include <gtest/gtest.h>

#include "src/algorithms/protocol/bytes.h"
#include "src/backend/ports/testing/result_matchers.h"

namespace
{

using namespace std::chrono_literals;
using namespace std::string_view_literals;
using fastecu::ErrorKind;
using fastecu::testing::IsErr;
using fastecu::testing::IsOk;
using wire_server::SimulatedPipe;

// Reads 4 bytes of memory at 0x012345.
constexpr std::string_view kReadMemory = "att6 9 0\r\n\x00\x00\x07\xe0\x23\x01\x23\x45\x04"sv;

bytes::Bytes Raw(std::string_view text)
{
    return {text.begin(), text.end()};
}

TEST(SimulatedPipe, ServesTheSyntheticRom)
{
    SimulatedPipe pipe({});
    ASSERT_THAT(pipe.Write(Raw(kReadMemory), 100ms), IsOk());
    std::array<std::uint8_t, 256> buffer{};
    const auto count = pipe.Read(buffer, 100ms);
    ASSERT_THAT(count, IsOk());

    // 0x12345 * 31 + 0x123, and 31 more for each next byte.
    const std::string_view reply(reinterpret_cast<const char *>(buffer.data()), *count);
    EXPECT_NE(reply.find("\x63\x7e\x9d\xbc\xdb"sv), std::string_view::npos);
}

TEST(SimulatedPipe, DisconnectsAfterTheGivenRequests)
{
    SimulatedPipe pipe({.disconnect_after = 2});
    std::array<std::uint8_t, 256> buffer{};
    ASSERT_THAT(pipe.Write(Raw(kReadMemory), 100ms), IsOk());
    ASSERT_THAT(pipe.Read(buffer, 100ms), IsOk());

    ASSERT_THAT(pipe.Write(Raw(kReadMemory), 100ms), IsOk());
    EXPECT_THAT(pipe.Read(buffer, 100ms), IsErr(ErrorKind::kDisconnected));
}

TEST(SimulatedPipe, DelaysEveryReply)
{
    SimulatedPipe pipe({.reply_delay = 20ms});
    const auto start = std::chrono::steady_clock::now();
    ASSERT_THAT(pipe.Write(Raw(kReadMemory), 100ms), IsOk());

    EXPECT_GE(std::chrono::steady_clock::now() - start, 20ms);
}

} // namespace
