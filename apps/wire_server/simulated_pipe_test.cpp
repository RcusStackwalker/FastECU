#include "apps/wire_server/simulated_pipe.h"

#include <array>
#include <chrono>
#include <cstdint>
#include <string_view>
#include <vector>

#include <gmock/gmock.h>
#include <gtest/gtest.h>

#include "src/algorithms/protocol/bytes.h"
#include "src/backend/ports/testing/result_matchers.h"
#include "src/core_api/fastecu_core.h"

namespace
{

using namespace std::chrono_literals;
using namespace std::string_view_literals;
using fastecu::ErrorKind;
using fastecu::testing::IsErr;
using fastecu::testing::IsOk;
using wire_server::SimulatedEcu;
using wire_server::SimulatedPipe;
using wire_server::SimulationOptions;

// Reads 4 bytes of memory at 0x012345.
constexpr std::string_view kReadMemory = "att6 9 0\r\n\x00\x00\x07\xe0\x23\x01\x23\x45\x04"sv;

bytes::Bytes Raw(std::string_view text)
{
    return {text.begin(), text.end()};
}

TEST(SimulatedPipe, ServesTheSyntheticRom)
{
    SimulatedEcu ecu;
    SimulatedPipe pipe(ecu, {});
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
    SimulatedEcu ecu;
    SimulatedPipe pipe(ecu, {.disconnect_after = 2});
    std::array<std::uint8_t, 256> buffer{};
    ASSERT_THAT(pipe.Write(Raw(kReadMemory), 100ms), IsOk());
    ASSERT_THAT(pipe.Read(buffer, 100ms), IsOk());

    ASSERT_THAT(pipe.Write(Raw(kReadMemory), 100ms), IsOk());
    EXPECT_THAT(pipe.Read(buffer, 100ms), IsErr(ErrorKind::kDisconnected));
}

TEST(SimulatedPipe, DelaysEveryReply)
{
    SimulatedEcu ecu;
    SimulatedPipe pipe(ecu, {.reply_delay = 20ms});
    const auto start = std::chrono::steady_clock::now();
    ASSERT_THAT(pipe.Write(Raw(kReadMemory), 100ms), IsOk());

    EXPECT_GE(std::chrono::steady_clock::now() - start, 20ms);
}

// Writes `rom` through the real core and returns its FE_OUTCOME_ value.
std::int32_t WriteRom(SimulatedEcu& ecu, const SimulationOptions& options, const std::vector<std::uint8_t>& rom)
{
    SimulatedPipe pipe(ecu, options);
    const fe_host host{.ctx = &pipe,
                       .pipe_read =
                           [](void *ctx, std::uint8_t *buffer, std::uint32_t capacity, std::uint32_t timeout_ms)
                       {
                           const auto count = static_cast<SimulatedPipe *>(ctx)->Read(
                               {buffer, capacity}, std::chrono::milliseconds(timeout_ms));
                           return count.has_value() ? static_cast<std::int32_t>(*count) : -1;
                       },
                       .pipe_write =
                           [](void *ctx, const std::uint8_t *data, std::uint32_t size, std::uint32_t timeout_ms)
                       {
                           const auto sent = static_cast<SimulatedPipe *>(ctx)->Write(
                               {data, size}, std::chrono::milliseconds(timeout_ms));
                           return sent.has_value() ? 0 : -1;
                       },
                       .on_log = [](void *, std::int32_t, const char *) {},
                       .on_progress = [](void *, const fe_progress *) {},
                       .on_prompt = [](void *, const fe_prompt *) -> std::int32_t { return FE_RESPONSE_ACCEPT; },
                       .on_rom = [](void *, const std::uint8_t *, std::uint32_t) {}};
    fe_session *session = fe_session_create(&host, FE_ADAPTER_OPENPORT2);
    const fe_request request{.operation = FE_OPERATION_WRITE,
                             .protocol_id = "mitsu_ecu_m32r_can_512kb",
                             .rom = rom.data(),
                             .rom_len = static_cast<std::uint32_t>(rom.size())};
    const std::int32_t outcome = fe_run(session, &request, nullptr);
    fe_session_destroy(session);
    return outcome;
}

// All 0x55, but for the byte that says how much the checksum covers.
std::vector<std::uint8_t> NewRom()
{
    std::vector<std::uint8_t> rom(512UZ * 1024, 0x55);
    rom[0x3FFCB] = 0xC2;
    return rom;
}

TEST(SimulatedPipe, TheEcuKeepsWhatWasWritten)
{
    SimulatedEcu ecu;
    const std::vector<std::uint8_t> old = ecu.flash;

    EXPECT_EQ(WriteRom(ecu, {}, NewRom()), FE_OUTCOME_SUCCESS);

    EXPECT_EQ(ecu.flash[0x7FFF], old[0x7FFF]);
    EXPECT_EQ(ecu.flash[0x8000], 0x55);
    EXPECT_EQ(ecu.flash[0x7FFFF], 0x55);
}

TEST(SimulatedPipe, DisconnectsOnceAfterAnErase)
{
    SimulatedEcu ecu;
    const SimulationOptions options{.disconnect_after_erase = 100};

    EXPECT_EQ(WriteRom(ecu, options, NewRom()), FE_OUTCOME_FAILED);
    EXPECT_EQ(ecu.flash[0x8000], 0xFF);

    EXPECT_EQ(WriteRom(ecu, options, NewRom()), FE_OUTCOME_SUCCESS);
    EXPECT_EQ(ecu.flash[0x8000], 0x55);
}

} // namespace
