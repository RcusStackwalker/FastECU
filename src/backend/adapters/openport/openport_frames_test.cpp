#include "src/backend/adapters/openport/openport_frames.h"

#include <cstddef>
#include <optional>
#include <string>
#include <string_view>
#include <variant>
#include <vector>

#include <gmock/gmock.h>
#include <gtest/gtest.h>

#include "src/algorithms/protocol/bytes.h"
#include "src/algorithms/protocol/testing/byte_matchers.h"
#include "src/backend/ports/testing/result_matchers.h"
#include "src/backend/protocol/j2534/j2534_constants.h"

namespace fastecu::openport
{
namespace
{

using fastecu::testing::IsErr;
using fastecu::testing::IsOk;
using fastecu::testing::IsOkAnd;
using std::string_view_literals::operator""sv;
using ::testing::Eq;
using ::testing::Optional;

bytes::Bytes Raw(std::string_view text)
{
    return {text.begin(), text.end()};
}

// Every complete event in `chunks`, in order.
std::vector<AdapterEvent> Parse(const std::vector<bytes::Bytes>& chunks)
{
    FrameParser parser;
    std::vector<AdapterEvent> events;
    for (const bytes::Bytes& chunk : chunks)
    {
        SCOPED_TRACE(bytes::ToHex(chunk));
        parser.Append(chunk);
        while (true)
        {
            SCOPED_TRACE(events.size());
            const Result<std::optional<AdapterEvent>> event = parser.Next();
            EXPECT_THAT(event, IsOk());
            if (!event.has_value() || !event->has_value())
            {
                break;
            }
            events.push_back(**event);
        }
    }
    return events;
}

ChannelFrame Frame(std::uint8_t type, std::string_view body)
{
    return {.channel = '6', .type = type, .body = Raw(body)};
}

constexpr std::uint8_t kData = 0x00;
constexpr std::uint8_t kStart = 0x80;
constexpr std::uint8_t kEnd = 0x40;
constexpr std::string_view kTime = "\x01\x02\x03\x04"sv;
constexpr std::string_view kTimeAndId = "\x01\x02\x03\x04\x00\x00\x07\xe8"sv;

std::string Join(std::string_view head, std::string_view tail)
{
    return std::string(head) + std::string(tail);
}

TEST(OpenPortFrameParser, ParsesTextLines)
{
    EXPECT_EQ(Parse({Raw("aro\r\nari 1.17.4877\r\n")}),
              (std::vector<AdapterEvent>{AdapterLine{'o', ""}, AdapterLine{'i', "1.17.4877"}}));
}

TEST(OpenPortFrameParser, ParsesAChannelFrame)
{
    EXPECT_EQ(Parse({Raw("ar6\x07\x00\x01\x02\x03\x04\xaa\xbb"sv)}),
              (std::vector<AdapterEvent>{Frame(kData, "\x01\x02\x03\x04\xaa\xbb"sv)}));
}

TEST(OpenPortFrameParser, EverySplitGivesTheSameEvents)
{
    const bytes::Bytes all = Raw("aro\r\nari 1.17.4877\r\nar6\x07\x00\x01\x02\x03\x04\xaa\xbb"sv);
    const std::vector<AdapterEvent> whole = Parse({all});
    ASSERT_EQ(whole.size(), 3U);
    for (std::size_t split = 0; split <= all.size(); ++split)
    {
        SCOPED_TRACE(split);
        const auto middle = all.begin() + static_cast<std::ptrdiff_t>(split);
        EXPECT_EQ(Parse({{all.begin(), middle}, {middle, all.end()}}), whole);
    }
}

TEST(OpenPortFrameParser, PayloadMayLookLikeFraming)
{
    EXPECT_EQ(Parse({Raw("ar6\x0f\x00\x01\x02\x03\x04"
                         "ar6\r\naro\r\n"sv)}),
              (std::vector<AdapterEvent>{Frame(kData, Join(kTime, "ar6\r\naro\r\n"))}));
}

TEST(OpenPortFrameParser, LengthByteIsUnsigned)
{
    bytes::Bytes input = Raw("ar6\xff\x00"sv);
    input.resize(input.size() + 254, 0x5a);

    const std::vector<AdapterEvent> events = Parse({input});

    ASSERT_EQ(events.size(), 1U);
    const bytes::Bytes& body = std::get<ChannelFrame>(events[0]).body;
    EXPECT_EQ(body.size(), 254U);
    EXPECT_THAT(body, test_bytes::BytesFilledWith(0x5a));
}

TEST(OpenPortFrameParser, SkipsNoiseBeforeAnEvent)
{
    EXPECT_EQ(Parse({Raw("\0xaaro\r\n"sv)}), (std::vector<AdapterEvent>{AdapterLine{'o', ""}}));
}

TEST(OpenPortFrameParser, RejectsAZeroLengthFrame)
{
    FrameParser parser;
    parser.Append(Raw("ar6\0"sv));

    EXPECT_THAT(parser.Next(), IsErr(ErrorKind::kBadResponse));
}

TEST(OpenPortFrameParser, RejectsAnEndlessLine)
{
    FrameParser parser;
    parser.Append(Raw(Join("aro", std::string(200, 'x'))));

    EXPECT_THAT(parser.Next(), IsErr(ErrorKind::kBadResponse));
}

TEST(OpenPortFrameParser, ReportsAndClearsAPartialEvent)
{
    FrameParser parser;
    parser.Append(Raw("ar6\x07"sv));
    ASSERT_THAT(parser.Next(), IsOkAnd(Eq(std::nullopt)));
    EXPECT_TRUE(parser.HasPartial());

    parser.Clear();

    EXPECT_FALSE(parser.HasPartial());
}

// The last delivered message, or nullopt when none completed.
std::optional<bytes::Bytes> Assemble(MessageAssembler& assembler, const std::vector<ChannelFrame>& frames)
{
    std::optional<bytes::Bytes> message;
    for (const ChannelFrame& frame : frames)
    {
        SCOPED_TRACE(static_cast<int>(frame.type));
        Result<std::optional<bytes::Bytes>> result = assembler.Accept(frame);
        EXPECT_THAT(result, IsOk());
        if (result.has_value() && result->has_value())
        {
            EXPECT_EQ(message, std::nullopt) << "more than one message delivered";
            message = std::move(**result);
        }
    }
    return message;
}

TEST(OpenPortMessageAssembler, AssemblesASingleFrameReply)
{
    MessageAssembler assembler;

    EXPECT_THAT(
        Assemble(assembler, {Frame(kStart, kTime), Frame(kData, Join(kTimeAndId, "\x50\x85")), Frame(kEnd, kTime)}),
        Optional(Raw("\x00\x00\x07\xe8\x50\x85"sv)));
    EXPECT_FALSE(assembler.HasPartial());
}

TEST(OpenPortMessageAssembler, DropsTheRepeatedPrefixOfLaterChunks)
{
    MessageAssembler assembler;

    EXPECT_THAT(Assemble(assembler, {Frame(kStart, kTime), Frame(kData, Join(kTimeAndId, "\x63\x11")),
                                     Frame(kData, Join(kTimeAndId, "\x22")), Frame(kEnd, Join(kTimeAndId, "\x33"))}),
                Optional(Raw("\x00\x00\x07\xe8\x63\x11\x22\x33"sv)));
}

TEST(OpenPortMessageAssembler, AcceptsAFirstFrameIndication)
{
    MessageAssembler assembler;

    EXPECT_THAT(
        Assemble(assembler, {Frame(0x02, kTimeAndId), Frame(kData, Join(kTimeAndId, "\x63\x11")), Frame(kEnd, kTime)}),
        Optional(Raw("\x00\x00\x07\xe8\x63\x11"sv)));
}

TEST(OpenPortMessageAssembler, IgnoresTransmitFrames)
{
    MessageAssembler assembler;

    EXPECT_EQ(
        Assemble(assembler, {Frame(0x10, kTime), Frame(0x20, kTimeAndId), Frame(0xa0, kTime), Frame(0x60, kTime)}),
        std::nullopt);
    EXPECT_FALSE(assembler.HasPartial());
}

TEST(OpenPortMessageAssembler, AStartDiscardsAnUnfinishedMessage)
{
    MessageAssembler assembler;

    EXPECT_THAT(Assemble(assembler, {Frame(kStart, kTime), Frame(kData, Join(kTimeAndId, "\xaa")), Frame(kStart, kTime),
                                     Frame(kData, Join(kTimeAndId, "\x50\x85")), Frame(kEnd, kTime)}),
                Optional(Raw("\x00\x00\x07\xe8\x50\x85"sv)));
}

TEST(OpenPortMessageAssembler, AnEmptyMessageIsNotDelivered)
{
    MessageAssembler assembler;

    EXPECT_EQ(Assemble(assembler, {Frame(kStart, kTime), Frame(kEnd, kTime)}), std::nullopt);
    EXPECT_FALSE(assembler.HasPartial());
}

TEST(OpenPortMessageAssembler, RejectsAShortDataBody)
{
    MessageAssembler assembler;

    EXPECT_THAT(assembler.Accept(Frame(kData, "\x01\x02\x03")), IsErr(ErrorKind::kBadResponse));
}

TEST(OpenPortMessageAssembler, RejectsAnOversizedMessage)
{
    MessageAssembler assembler;
    const std::string chunk = Join(kTimeAndId, std::string(200, 'x'));
    Result<std::optional<bytes::Bytes>> result;
    std::size_t accepted = 0;
    while (accepted <= static_cast<std::size_t>(kJ2534PassthruMsgDataSize))
    {
        result = assembler.Accept(Frame(kData, chunk));
        if (!result.has_value())
        {
            break;
        }
        accepted += 200;
    }

    EXPECT_THAT(result, IsErr(ErrorKind::kBadResponse));
    EXPECT_FALSE(assembler.HasPartial());
}

} // namespace
} // namespace fastecu::openport
