#include "src/backend/adapters/openport/openport_can_flash_transport.h"

#include <chrono>
#include <cstdint>
#include <cstdlib>
#include <fstream>
#include <numeric>
#include <optional>
#include <sstream>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include <gmock/gmock.h>
#include <gtest/gtest.h>

#include "src/algorithms/protocol/bytes.h"
#include "src/backend/ports/testing/fake_cancellation_token.h"
#include "src/backend/ports/testing/fake_clock.h"
#include "src/backend/ports/testing/recording_event_sink.h"
#include "src/backend/ports/testing/result_matchers.h"
#include "src/backend/ports/testing/scripted_byte_pipe.h"

namespace fastecu::openport
{
namespace
{

using namespace std::chrono_literals;
using fastecu::testing::IsErr;
using fastecu::testing::IsErrWith;
using fastecu::testing::IsOk;
using fastecu::testing::IsOkAnd;
using fastecu::testing::ScriptedBytePipe;
using std::string_view_literals::operator""sv;
using ::testing::Contains;
using ::testing::Eq;
using ::testing::HasSubstr;
using ::testing::Optional;
using ::testing::Pair;

bytes::Bytes Raw(std::string_view text)
{
    return {text.begin(), text.end()};
}

constexpr flash::Iso15765Config kColtCan{
    .bitrate = 500000, .request_id = 0x7E0, .response_id = 0x7E8, .extended_id = false};

const bytes::Bytes kFilter = Raw("atf6 3 64 4\r\n\xff\xff\xff\xff\x00\x00\x07\xe8\x00\x00\x07\xe0"sv);
const bytes::Bytes kAck = Raw("aro\r\n");
const bytes::Bytes kSessionReply = Raw("ar6\x05\x80\x01\x02\x03\x04"
                                       "ar6\x0b\x00\x01\x02\x03\x04\x00\x00\x07\xe8\x50\x85"
                                       "ar6\x05\x40\x01\x02\x03\x04"sv);
const bytes::Bytes kSessionMessage = Raw("\x00\x00\x07\xe8\x50\x85"sv);

class OpenPortCanFlashTransportTest : public ::testing::Test
{
  protected:
    // Lets a test leave the adapter open: destroying the transport then finds
    // it gone instead of writing unexpected commands.
    void TearDown() override
    {
        pipe_.FailNextWrite({.kind = ErrorKind::kDisconnected, .detail = "test over"});
    }
    void ExpectSetup(std::string_view connect = "ato6 0 500000 6\r\n")
    {
        pipe_.ExpectWrite(Raw("ata\r\n"), {kAck});
        pipe_.ExpectWrite(Raw("\r\n\r\nati\r\n"), {Raw("ari 1.17.4877\r\n")});
        pipe_.ExpectWrite(Raw(connect), {kAck});
        pipe_.ExpectWrite(Raw("ats6 3 0\r\n"), {kAck});
        pipe_.ExpectWrite(kFilter, {Raw("arf6 0\r\n")});
    }
    void ExpectClose()
    {
        pipe_.ExpectWrite(Raw("atc6\r\n"), {kAck});
        pipe_.ExpectWrite(Raw("atz\r\n"));
    }
    void OpenAdapter()
    {
        ExpectSetup();
        ASSERT_THAT(transport_.Configure(kColtCan), IsOk());
        ASSERT_THAT(transport_.Open(), IsOk());
        ASSERT_TRUE(pipe_.Finished());
    }

    FakeClock clock_;
    ScriptedBytePipe pipe_{clock_};
    RecordingEventSink events_;
    FakeCancellationToken cancellation_;
    OpenPortCanFlashTransport transport_{pipe_, clock_, events_};
};

TEST_F(OpenPortCanFlashTransportTest, OpenSendsTheDesktopSetupSequence)
{
    OpenAdapter();

    EXPECT_THAT(events_.logs, Contains(Pair(LogLevel::kInfo, "OpenPort firmware 1.17.4877")));
}

TEST_F(OpenPortCanFlashTransportTest, OpenUses29BitFlags)
{
    ExpectSetup("ato6 256 500000 6\r\n");
    flash::Iso15765Config config = kColtCan;
    config.extended_id = true;

    ASSERT_THAT(transport_.Configure(config), IsOk());
    EXPECT_THAT(transport_.Open(), IsOk());
    EXPECT_TRUE(pipe_.Finished());
}

TEST_F(OpenPortCanFlashTransportTest, OpenBeforeConfigureIsRejected)
{
    EXPECT_THAT(transport_.Open(), IsErr(ErrorKind::kInvalidConfig));
}

TEST_F(OpenPortCanFlashTransportTest, OpenIgnoresBytesFromAnEarlierSession)
{
    pipe_.QueueRead(Raw("\x12"
                        "ar6\x20\x00zz"sv));

    OpenAdapter();
}

TEST_F(OpenPortCanFlashTransportTest, OpenReportsAnAdapterError)
{
    pipe_.ExpectWrite(Raw("ata\r\n"), {kAck});
    pipe_.ExpectWrite(Raw("\r\n\r\nati\r\n"), {Raw("ari 1.17.4877\r\n")});
    pipe_.ExpectWrite(Raw("ato6 0 500000 6\r\n"), {Raw("are 7\r\n")});
    ExpectClose();
    ASSERT_THAT(transport_.Configure(kColtCan), IsOk());

    EXPECT_THAT(transport_.Open(), IsErrWith(ErrorKind::kBadResponse, HasSubstr("ato6")));
    EXPECT_TRUE(pipe_.Finished());
}

TEST_F(OpenPortCanFlashTransportTest, OpenTimesOutWhenTheAdapterIsSilent)
{
    pipe_.ExpectWrite(Raw("ata\r\n"));
    ExpectClose();
    ASSERT_THAT(transport_.Configure(kColtCan), IsOk());

    EXPECT_THAT(transport_.Open(), IsErrWith(ErrorKind::kTimeout, HasSubstr("ata")));
    EXPECT_GE(clock_.Elapsed(), 1000ms);
    EXPECT_TRUE(pipe_.Finished());
}

TEST_F(OpenPortCanFlashTransportTest, OpenTimesOutWhileFramesKeepArriving)
{
    clock_.SetNowAutoAdvance(50ms);
    std::vector<bytes::Bytes> replies(100, Raw("ar6\x05\x10\x01\x02\x03\x04"sv));
    replies.push_back(kAck); // far too late
    pipe_.ExpectWrite(Raw("ata\r\n"), std::move(replies));
    ExpectClose();

    ASSERT_THAT(transport_.Configure(kColtCan), IsOk());
    EXPECT_THAT(transport_.Open(), IsErr(ErrorKind::kTimeout));
    EXPECT_TRUE(pipe_.Finished());
}

TEST_F(OpenPortCanFlashTransportTest, OpenSkipsRepliesBeforeTheVersion)
{
    pipe_.ExpectWrite(Raw("ata\r\n"), {kAck});
    pipe_.ExpectWrite(Raw("\r\n\r\nati\r\n"), {Raw("are\r\naro\r\nari 1.2\r\n")});
    pipe_.ExpectWrite(Raw("ato6 0 500000 6\r\n"), {kAck});
    pipe_.ExpectWrite(Raw("ats6 3 0\r\n"), {kAck});
    pipe_.ExpectWrite(kFilter, {kAck});
    ASSERT_THAT(transport_.Configure(kColtCan), IsOk());

    EXPECT_THAT(transport_.Open(), IsOk());
}

TEST_F(OpenPortCanFlashTransportTest, CloseResetsTheAdapterOnce)
{
    OpenAdapter();
    ExpectClose();

    EXPECT_THAT(transport_.Close(), IsOk());
    EXPECT_TRUE(pipe_.Finished());
    EXPECT_THAT(transport_.Close(), IsOk());
}

TEST_F(OpenPortCanFlashTransportTest, CloseSucceedsWhenTheAdapterIsGone)
{
    OpenAdapter();
    pipe_.FailNextWrite({.kind = ErrorKind::kDisconnected, .detail = "unplugged"});

    EXPECT_THAT(transport_.Close(), IsOk());
    EXPECT_THAT(events_.logs, Contains(Pair(LogLevel::kWarning, HasSubstr("unplugged"))));
}

TEST_F(OpenPortCanFlashTransportTest, DestructionClosesAnOpenAdapter)
{
    {
        OpenPortCanFlashTransport transport(pipe_, clock_, events_);
        ExpectSetup();
        ASSERT_THAT(transport.Configure(kColtCan), IsOk());
        ASSERT_THAT(transport.Open(), IsOk());
        ExpectClose();
    }

    EXPECT_TRUE(pipe_.Finished());
}

TEST_F(OpenPortCanFlashTransportTest, CanReopenAfterClose)
{
    OpenAdapter();
    ExpectClose();
    ASSERT_THAT(transport_.Close(), IsOk());

    OpenAdapter();
}

TEST_F(OpenPortCanFlashTransportTest, ResetConnectionClosesTheChannel)
{
    OpenAdapter();
    ExpectClose();

    EXPECT_THAT(transport_.ResetConnection(), IsOk());
    EXPECT_TRUE(pipe_.Finished());
}

TEST_F(OpenPortCanFlashTransportTest, WriteFramesTheMessage)
{
    OpenAdapter();
    pipe_.ExpectWrite(Raw("att6 6 64\r\n\x00\x00\x07\xe0\x10\x85"sv));

    EXPECT_THAT(transport_.Write(Raw("\x00\x00\x07\xe0\x10\x85"sv), cancellation_), IsOk());
    EXPECT_TRUE(pipe_.Finished());
}

TEST_F(OpenPortCanFlashTransportTest, WriteRejectsBadSizes)
{
    OpenAdapter();

    EXPECT_THAT(transport_.Write(bytes::Bytes(4), cancellation_), IsErr(ErrorKind::kInvalidConfig));
    EXPECT_THAT(transport_.Write(bytes::Bytes(4100), cancellation_), IsErr(ErrorKind::kInvalidConfig));
}

TEST_F(OpenPortCanFlashTransportTest, WriteReportsAPipeError)
{
    OpenAdapter();
    pipe_.FailNextWrite({.kind = ErrorKind::kDisconnected, .detail = "unplugged"});

    EXPECT_THAT(transport_.Write(bytes::Bytes(6), cancellation_), IsErr(ErrorKind::kDisconnected));
}

TEST_F(OpenPortCanFlashTransportTest, ReadReturnsOneMessage)
{
    OpenAdapter();
    pipe_.QueueRead(kAck);
    pipe_.QueueRead(Raw("ar6\x05\x10\x01\x02\x03\x04"sv));
    pipe_.QueueRead(kSessionReply);

    EXPECT_THAT(transport_.Read(500ms, cancellation_), IsOkAnd(Optional(kSessionMessage)));
}

// A channel left open by a killed logging session can still deliver frames.
TEST_F(OpenPortCanFlashTransportTest, ReadIgnoresFramesFromOtherChannels)
{
    OpenAdapter();
    pipe_.QueueRead(Raw("ar6\x05\x80\x01\x02\x03\x04"
                        "ar6\x0b\x00\x01\x02\x03\x04\x00\x00\x07\xe8\x50\x85"
                        "ar5\x0b\x00\x01\x02\x03\x04\x00\x00\x06\x31\xaa\xbb"
                        "ar6\x05\x40\x01\x02\x03\x04"sv));

    EXPECT_THAT(transport_.Read(500ms, cancellation_), IsOkAnd(Optional(kSessionMessage)));
}

TEST_F(OpenPortCanFlashTransportTest, ReadKeepsASecondMessageForTheNextRead)
{
    OpenAdapter();
    bytes::Bytes both = kSessionReply;
    both.insert(both.end(), kSessionReply.begin(), kSessionReply.end());
    pipe_.QueueRead(both);

    EXPECT_THAT(transport_.Read(500ms, cancellation_), IsOkAnd(Optional(kSessionMessage)));
    EXPECT_THAT(transport_.Read(500ms, cancellation_), IsOkAnd(Optional(kSessionMessage)));
}

TEST_F(OpenPortCanFlashTransportTest, ReadReturnsNothingOnSilence)
{
    OpenAdapter();
    const auto before = clock_.Elapsed();

    EXPECT_THAT(transport_.Read(500ms, cancellation_), IsOkAnd(Eq(std::nullopt)));
    EXPECT_EQ(clock_.Elapsed() - before, 500ms);
}

TEST_F(OpenPortCanFlashTransportTest, ReadReportsATruncatedMessage)
{
    OpenAdapter();
    pipe_.QueueRead(Raw("ar6\x05\x80\x01\x02\x03\x04"
                        "ar6\x0b\x00\x01\x02\x03\x04\x00\x00\x07\xe8\x50\x85"sv));

    EXPECT_THAT(transport_.Read(500ms, cancellation_), IsErr(ErrorKind::kTimeout));

    pipe_.QueueRead(kSessionReply);
    EXPECT_THAT(transport_.Read(500ms, cancellation_), IsOkAnd(Optional(kSessionMessage)));
}

TEST_F(OpenPortCanFlashTransportTest, ReadReportsAnAdapterError)
{
    OpenAdapter();
    pipe_.QueueRead(Raw("are 9\r\n"));

    EXPECT_THAT(transport_.Read(500ms, cancellation_), IsErrWith(ErrorKind::kBadResponse, HasSubstr("9")));
}

TEST_F(OpenPortCanFlashTransportTest, ReadReportsADisconnectAtOnce)
{
    OpenAdapter();
    pipe_.QueueReadError({.kind = ErrorKind::kDisconnected, .detail = "unplugged"});
    const auto before = clock_.Elapsed();

    EXPECT_THAT(transport_.Read(20000ms, cancellation_), IsErr(ErrorKind::kDisconnected));
    EXPECT_EQ(clock_.Elapsed(), before);
}

TEST_F(OpenPortCanFlashTransportTest, CancelInterruptsASlowRead)
{
    OpenAdapter();
    const auto cancel_at = clock_.Elapsed() + 1010ms;
    cancellation_.SetPredicate([&] { return clock_.Elapsed() >= cancel_at; });

    EXPECT_THAT(transport_.Read(20000ms, cancellation_), IsErr(ErrorKind::kCancelled));
    EXPECT_LE(clock_.Elapsed() - cancel_at, 50ms);

    ExpectClose();
    EXPECT_THAT(transport_.Close(), IsOk());
    EXPECT_TRUE(pipe_.Finished());
}

TEST_F(OpenPortCanFlashTransportTest, UnblockStopsFurtherIo)
{
    OpenAdapter();
    transport_.RequestUnblock();

    EXPECT_THAT(transport_.Read(500ms, cancellation_), IsErr(ErrorKind::kCancelled));
    EXPECT_THAT(transport_.Write(bytes::Bytes(6), cancellation_), IsErr(ErrorKind::kCancelled));

    ExpectClose();
    EXPECT_THAT(transport_.Close(), IsOk());
    EXPECT_TRUE(pipe_.Finished());
}

TEST_F(OpenPortCanFlashTransportTest, IoBeforeOpenIsRejected)
{
    EXPECT_THAT(transport_.Read(500ms, cancellation_), IsErr(ErrorKind::kDisconnected));
    EXPECT_THAT(transport_.Write(bytes::Bytes(6), cancellation_), IsErr(ErrorKind::kDisconnected));
}

struct RecordedExchange
{
    bytes::Bytes command;
    std::vector<bytes::Bytes> replies;
};

// "> <hex>" is a command to the adapter and "< <hex>" one chunk of its reply.
std::vector<RecordedExchange> LoadRecording(const char *path)
{
    std::vector<RecordedExchange> exchanges;
    std::ifstream file(path);
    std::string line;
    while (std::getline(file, line))
    {
        std::istringstream fields(line);
        char direction = 0;
        fields >> direction;
        bytes::Bytes data;
        for (unsigned value = 0; fields >> std::hex >> value;)
        {
            data.push_back(static_cast<bytes::Byte>(value));
        }
        if (direction == '>')
        {
            exchanges.push_back({.command = std::move(data), .replies = {}});
        }
        else if (!exchanges.empty())
        {
            exchanges.back().replies.push_back(std::move(data));
        }
    }
    return exchanges;
}

// A real OpenPort 2.0 and Colt ECU, recorded through the desktop driver on
// 2026-12-28. The security exchange is removed and memory is a counter.
TEST_F(OpenPortCanFlashTransportTest, ReplaysTheRecordedDesktopSession)
{
    const char *path = std::getenv("OPENPORT_COLT_SESSION");
    ASSERT_NE(path, nullptr);
    const std::vector<RecordedExchange> recording = LoadRecording(path);
    ASSERT_EQ(recording.size(), 7U);
    for (const RecordedExchange& exchange : recording)
    {
        pipe_.ExpectWrite(exchange.command, exchange.replies);
    }
    ExpectClose(); // not recorded: the desktop bench exits without closing

    ASSERT_THAT(transport_.Configure(kColtCan), IsOk());
    ASSERT_THAT(transport_.Open(), IsOk());

    ASSERT_THAT(transport_.Write(Raw("\x00\x00\x07\xe0\x10\x85"sv), cancellation_), IsOk());
    EXPECT_THAT(transport_.Read(500ms, cancellation_), IsOkAnd(Optional(kSessionMessage)));

    bytes::Bytes memory = Raw("\x00\x00\x07\xe8\x63"sv);
    memory.resize(memory.size() + 192);
    std::iota(memory.begin() + 5, memory.end(), std::uint8_t{0});
    ASSERT_THAT(transport_.Write(Raw("\x00\x00\x07\xe0\x23\x80\x56\xa8\xc0"sv), cancellation_), IsOk());
    EXPECT_THAT(transport_.Read(500ms, cancellation_), IsOkAnd(Optional(memory)));

    EXPECT_THAT(transport_.Close(), IsOk());
    EXPECT_TRUE(pipe_.Finished());
}

} // namespace
} // namespace fastecu::openport
