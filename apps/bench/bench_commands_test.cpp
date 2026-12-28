#include "src/algorithms/protocol/testing/byte_matchers.h"
#include "apps/bench/bench_commands.h"

#include <gmock/gmock.h>
#include <gtest/gtest.h>

#include "apps/bench/bench_args.h"
#include "apps/bench/testing/fake_bench_files.h"
#include "apps/bench/testing/fake_bench_session.h"
#include "src/algorithms/protocol/colt/mitsu_colt_can_protocol.h"

namespace fastecu::bench
{
namespace
{
using namespace std::chrono_literals;

using ::testing::_;
using testing::FakeBenchFiles;
using testing::FakeBenchSession;
using ::testing::IsEmpty;
using ::testing::Optional;

struct Harness
{
    FakeBenchSession session;
    FakeBenchFiles files;
    GlobalOptions options;

    CommandOutcome Run(const StepSpec& step)
    {
        BenchContext context{session, files, options};
        return RunStep(context, step);
    }
};

StepSpec Step(CommandId id, std::vector<std::string> args = {})
{
    return StepSpec{.id = id, .args = std::move(args), .destructive_ack = false};
}

StepSpec DestructiveStep(CommandId id, std::vector<std::string> args = {})
{
    return StepSpec{.id = id, .args = std::move(args), .destructive_ack = true};
}

TEST(BenchCommands, ReadBuildsReadMemoryByAddressAndReturnsThePayload)
{
    Harness harness;
    harness.session.replies = {bytes::Bytes{0x63, 0xAB}};

    const auto outcome = harness.Run(Step(CommandId::kRead, {"0x200", "1"}));

    ASSERT_TRUE(outcome.ok) << outcome.error_detail;
    EXPECT_TRUE(outcome.ok);
    EXPECT_THAT(harness.session.requests.at(0), test_bytes::BytesEq((bytes::Bytes{0x23, 0x00, 0x02, 0x00, 0x01})));
    EXPECT_THAT(outcome.data, test_bytes::BytesEq((bytes::Bytes{0xAB})));
}

TEST(BenchCommands, ReadChunksLongRangesAtTheFlashReadBlockSize)
{
    Harness harness;
    harness.session.replies = {bytes::Bytes(193, 0x11), bytes::Bytes(9, 0x22)};

    const auto outcome = harness.Run(Step(CommandId::kRead, {"0x8056a8", "200"}));

    ASSERT_TRUE(outcome.ok) << outcome.error_detail;
    ASSERT_EQ(harness.session.requests.size(), 2U);
    // 192-byte first chunk, 8-byte remainder.
    EXPECT_EQ(harness.session.requests[0].back(), 192);
    EXPECT_EQ(harness.session.requests[1].back(), 8);
    EXPECT_EQ(outcome.data.size(), 200U);
    EXPECT_NE(outcome.note.find("2 chunks"), std::string::npos);
}

TEST(BenchCommands, MultiExchangeEvidenceKeepsFirstAndLastTrafficAndElapsedTime)
{
    Harness harness;
    harness.session.replies = {bytes::Bytes(193, 0x11), bytes::Bytes(9, 0x22)};

    const auto outcome = harness.Run(Step(CommandId::kRead, {"0x8056a8", "200"}));

    ASSERT_TRUE(outcome.ok) << outcome.error_detail;
    EXPECT_EQ(outcome.exchange_count, 2U);
    EXPECT_THAT(outcome.tx, test_bytes::BytesEq(harness.session.requests.front()));
    EXPECT_THAT(outcome.rx, test_bytes::BytesEq(harness.session.replies.front().value()));
    EXPECT_THAT(outcome.last_tx, test_bytes::BytesEq(harness.session.requests.back()));
    EXPECT_THAT(outcome.last_rx, test_bytes::BytesEq(harness.session.replies.back().value()));
    EXPECT_GT(outcome.elapsed_ms, 0U);
}

TEST(BenchCommands, ReadRejectsAShortReplyRatherThanPaddingIt)
{
    Harness harness;
    harness.session.replies = {bytes::Bytes{0x63}};

    const auto outcome = harness.Run(Step(CommandId::kRead, {"0x200", "4"}));

    ASSERT_FALSE(outcome.ok);
    EXPECT_EQ(outcome.error_kind, ErrorKind::kBadResponse);
}

TEST(BenchCommands, ReadRejectsAddressesAndRangesOutsideTheTwentyFourBitWireField)
{
    for (const std::vector<std::string>& args :
         {std::vector<std::string>{"0x1000000", "1"}, std::vector<std::string>{"0xffffff", "2"},
          std::vector<std::string>{"0xfffffff0", "0x40"}})
    {
        SCOPED_TRACE(::testing::PrintToString(args));
        Harness harness;
        const auto outcome = harness.Run(Step(CommandId::kRead, args));

        ASSERT_FALSE(outcome.ok);
        EXPECT_EQ(outcome.error_kind, ErrorKind::kInvalidConfig);
        EXPECT_THAT(harness.session.requests, IsEmpty());
    }
}

TEST(BenchCommands, DumpRejectsAnOverflowedRangeBeforeWritingOrIo)
{
    Harness harness;

    const auto outcome = harness.Run(Step(CommandId::kDump, {"0xfffff0", "32", "out.bin"}));

    ASSERT_FALSE(outcome.ok);
    EXPECT_EQ(outcome.error_kind, ErrorKind::kInvalidConfig);
    EXPECT_THAT(harness.session.requests, IsEmpty());
    EXPECT_THAT(harness.files.saved, IsEmpty());
}

TEST(BenchCommands, DumpWritesTheReadBytesToTheNamedFile)
{
    Harness harness;
    harness.session.replies = {bytes::Bytes{0x63, 0x01, 0x02}};

    const auto outcome = harness.Run(Step(CommandId::kDump, {"0x200", "2", "out.bin"}));

    ASSERT_TRUE(outcome.ok) << outcome.error_detail;
    EXPECT_THAT(harness.files.saved.at("out.bin"), test_bytes::BytesEq((bytes::Bytes{0x01, 0x02})));
}

TEST(BenchCommands, AcknowledgedSendForwardsASafeRawHexPdu)
{
    Harness harness;
    harness.session.replies = {bytes::Bytes{0x62, 0xF1, 0x90}};

    const auto outcome = harness.Run(DestructiveStep(CommandId::kSend, {"22", "f1", "90"}));

    ASSERT_TRUE(outcome.ok) << outcome.error_detail;
    EXPECT_THAT(harness.session.requests.at(0), test_bytes::BytesEq((bytes::Bytes{0x22, 0xF1, 0x90})));
    EXPECT_THAT(outcome.tx, test_bytes::BytesEq((bytes::Bytes{0x22, 0xF1, 0x90})));
}

TEST(BenchCommands, CrcCheckReportsAZeroStatusAsSuccess)
{
    Harness harness;
    harness.session.replies = {bytes::Bytes{0x71, 0xE1, 0x00}};

    const auto outcome = harness.Run(Step(CommandId::kCrcCheck, {"0x8000"}));

    ASSERT_TRUE(outcome.ok) << outcome.error_detail;
    EXPECT_TRUE(outcome.ok);
}

TEST(BenchCommands, CrcCheckReportsANonZeroStatusAsFailure)
{
    Harness harness;
    harness.session.replies = {bytes::Bytes{0x71, 0xE1, 0x01}};

    const auto outcome = harness.Run(Step(CommandId::kCrcCheck, {"0x8000"}));

    ASSERT_FALSE(outcome.ok);
    EXPECT_EQ(outcome.error_kind, ErrorKind::kBadResponse);
}

TEST(BenchCommands, CrcCheckRejectsAWrongRoutineEcho)
{
    Harness harness;
    harness.session.replies = {bytes::Bytes{0x71, 0xE0, 0x00}};

    const auto outcome = harness.Run(Step(CommandId::kCrcCheck, {"0x8000"}));

    ASSERT_FALSE(outcome.ok);
    EXPECT_EQ(outcome.error_kind, ErrorKind::kBadResponse);
}

TEST(BenchCommands, CrcCheckRejectsAnAddressOutsideTheTwentyFourBitSpaceBeforeIo)
{
    Harness harness;

    const auto outcome = harness.Run(Step(CommandId::kCrcCheck, {"0x1000000"}));

    ASSERT_FALSE(outcome.ok);
    EXPECT_EQ(outcome.error_kind, ErrorKind::kInvalidConfig);
    EXPECT_THAT(harness.session.requests, IsEmpty());
}

TEST(BenchCommands, WrongPositiveReplyReturnsAFailureOutcomeWithTrafficEvidence)
{
    Harness harness;
    harness.session.replies = {bytes::Bytes{0x71, 0xE0, 0x00}};

    const CommandOutcome outcome = harness.Run(Step(CommandId::kCrcCheck, {"0x8000"}));

    EXPECT_FALSE(outcome.ok);
    ASSERT_EQ(outcome.error_kind, ErrorKind::kBadResponse);
    EXPECT_THAT(outcome.tx, test_bytes::BytesEq((bytes::Bytes{0x31, 0xE1, 0x02})));
    EXPECT_THAT(outcome.rx, test_bytes::BytesEq((bytes::Bytes{0x71, 0xE0, 0x00})));
    EXPECT_EQ(outcome.exchange_count, 1U);
    EXPECT_GT(outcome.elapsed_ms, 0U);
}

TEST(BenchCommands, SessionFailureAfterIoRetainsTheObservedResponse)
{
    Harness harness;
    harness.session.replies = {Fail(ErrorKind::kBadResponse, "negative response")};
    harness.session.received_on_error = {bytes::Bytes{0x7F, 0x22, 0x31}};

    const CommandOutcome outcome = harness.Run(DestructiveStep(CommandId::kSend, {"22", "f1", "90"}));

    EXPECT_FALSE(outcome.ok);
    EXPECT_THAT(outcome.tx, test_bytes::BytesEq((bytes::Bytes{0x22, 0xF1, 0x90})));
    EXPECT_THAT(outcome.rx, test_bytes::BytesEq((bytes::Bytes{0x7F, 0x22, 0x31})));
    EXPECT_EQ(outcome.exchange_count, 1U);
}

TEST(BenchCommands, EveryStepRecordsTheBatteryVoltage)
{
    Harness harness;
    harness.session.replies = {bytes::Bytes{0x63, 0xAB}};
    harness.session.battery = 11.676;

    const auto outcome = harness.Run(Step(CommandId::kRead, {"0x200", "1"}));

    ASSERT_TRUE(outcome.ok) << outcome.error_detail;
    ASSERT_THAT(outcome.vbatt, Optional(_));
    EXPECT_NEAR(*outcome.vbatt, 11.676, 0.0005);
}

TEST(BenchDecode, EraseStatusZeroReadsAsSuccess)
{
    const std::string note = DecodeEraseReply(bytes::Bytes{0xE0, 0x00});

    EXPECT_NE(note.find("status=0x00"), std::string::npos);
    EXPECT_EQ(note.find("0x5a28"), std::string::npos);
}

TEST(BenchDecode, EraseStatusOneNamesBothReachablePathsAsAmbiguous)
{
    // colt_commented.S 0x5a28 is reached from the pre-erase gate (0x59b0) and
    // from the post-erase ret==3 branch (0x5a14). The reply cannot tell them
    // apart, and saying so is the point of the note.
    const std::string note = DecodeEraseReply(bytes::Bytes{0xE0, 0x01});

    EXPECT_NE(note.find("status=0x01"), std::string::npos);
    EXPECT_NE(note.find("0x5a28"), std::string::npos);
    EXPECT_NE(note.find("0x59b0"), std::string::npos);
    EXPECT_NE(note.find("0x5a14"), std::string::npos);
    EXPECT_NE(note.find("ambiguous"), std::string::npos);
}

TEST(BenchDecode, EraseReplyWithoutAStatusByteSaysSo)
{
    EXPECT_NE(DecodeEraseReply(bytes::Bytes{0xE0}).find("no status byte"), std::string::npos);
}

TEST(BenchCommands, UnlockSendsTheTwelveByteReflashPayload)
{
    Harness harness;
    harness.session.replies = {bytes::Bytes{0x7B, 0x00}};

    const auto outcome = harness.Run(DestructiveStep(CommandId::kUnlock));

    ASSERT_TRUE(outcome.ok) << outcome.error_detail;
    EXPECT_THAT(harness.session.requests.at(0), test_bytes::BytesEq(mitsu_colt_can::BuildRequestReflashUnlock()));
}

TEST(BenchCommands, EraseSendsRoutineControl224AndAcceptsAZeroStatus)
{
    Harness harness;
    harness.session.replies = {bytes::Bytes{0x71, 0xE0, 0x00}};

    const auto outcome = harness.Run(DestructiveStep(CommandId::kErase));

    ASSERT_TRUE(outcome.ok) << outcome.error_detail;
    EXPECT_TRUE(outcome.ok);
    EXPECT_THAT(harness.session.requests.at(0), test_bytes::BytesEq((bytes::Bytes{0x31, 0xE0})));
}

TEST(BenchCommands, EraseTreatsANonZeroStatusAsAFailureCarryingTheAmbiguityNote)
{
    Harness harness;
    harness.session.replies = {bytes::Bytes{0x71, 0xE0, 0x01}};

    const auto outcome = harness.Run(DestructiveStep(CommandId::kErase));

    ASSERT_FALSE(outcome.ok);
    EXPECT_EQ(outcome.error_kind, ErrorKind::kBadResponse);
    EXPECT_NE(outcome.error_detail.find("0x5a28"), std::string::npos);
}

TEST(BenchCommands, EraseRejectsAReplyWithNoStatusByte)
{
    Harness harness;
    harness.session.replies = {bytes::Bytes{0x71, 0xE0}};

    const auto outcome = harness.Run(DestructiveStep(CommandId::kErase));

    ASSERT_FALSE(outcome.ok);
    EXPECT_EQ(outcome.error_kind, ErrorKind::kBadResponse);
}

TEST(BenchCommands, EraseRejectsAWrongRoutineEcho)
{
    Harness harness;
    harness.session.replies = {bytes::Bytes{0x71, 0xE1, 0x00}};

    const auto outcome = harness.Run(DestructiveStep(CommandId::kErase));

    ASSERT_FALSE(outcome.ok);
    EXPECT_EQ(outcome.error_kind, ErrorKind::kBadResponse);
}

TEST(BenchCommands, DownloadSendsRequestDownloadThenTransferDataThenTheChecksum)
{
    Harness harness;
    harness.files.contents["blob.bin"] = bytes::Bytes{0xAA, 0xBB};
    harness.session.replies = {
        bytes::Bytes{0x74},             // RequestDownload for the payload
        bytes::Bytes{0x76},             // TransferData
        bytes::Bytes{0x74},             // RequestDownload for the checksum
        bytes::Bytes{0x76},             // TransferData for the checksum
        bytes::Bytes{0x71, 0xE1, 0x00}, // CRC check
    };

    const auto outcome = harness.Run(DestructiveStep(CommandId::kDownload, {"0x8000", "blob.bin"}));

    ASSERT_TRUE(outcome.ok) << outcome.error_detail;
    // 0xAA + 0xBB = 0x0165, big-endian.
    EXPECT_THAT(harness.session.requests,
                ::testing::ElementsAre(test_bytes::BytesEq(mitsu_colt_can::BuildRequestDownload(0x8000, 2)),
                                       test_bytes::BytesEq((bytes::Bytes{0x36, 0xAA, 0xBB})),
                                       test_bytes::BytesEq(mitsu_colt_can::BuildRequestDownload(
                                           mitsu_colt_can::kCrcTransferAddress, mitsu_colt_can::kCrcTransferSize)),
                                       test_bytes::BytesEq((bytes::Bytes{0x36, 0x01, 0x65})),
                                       test_bytes::BytesEq(mitsu_colt_can::BuildRoutineCheckCrc(0x8000))));
}

TEST(BenchCommands, DownloadUsesDesktopTimingAndReservesTheSlowPolicyForFinalCrc)
{
    Harness harness;
    harness.files.contents["blob.bin"] = bytes::Bytes{0xAA, 0xBB};
    harness.session.replies = {bytes::Bytes{0x74}, bytes::Bytes{0x76}, bytes::Bytes{0x74}, bytes::Bytes{0x76},
                               bytes::Bytes{0x71, 0xE1, 0x00}};

    const auto outcome = harness.Run(DestructiveStep(CommandId::kDownload, {"0x8000", "blob.bin"}));

    ASSERT_TRUE(outcome.ok) << outcome.error_detail;
    ASSERT_EQ(harness.session.policies.size(), 5U);
    EXPECT_EQ(harness.session.policies[0].read_timeout, 500ms);
    EXPECT_EQ(harness.session.policies[1].read_timeout, 500ms);
    EXPECT_EQ(harness.session.policies[2].read_timeout, 500ms);
    EXPECT_EQ(harness.session.policies[3].read_timeout, 500ms);
    EXPECT_EQ(harness.session.policies[4].read_timeout, 3000ms);
}

TEST(BenchCommands, DownloadFailsWhenTheCrcCheckReportsAMismatch)
{
    Harness harness;
    harness.files.contents["blob.bin"] = bytes::Bytes{0xAA};
    harness.session.replies = {bytes::Bytes{0x74}, bytes::Bytes{0x76}, bytes::Bytes{0x74}, bytes::Bytes{0x76},
                               bytes::Bytes{0x71, 0xE1, 0x01}};

    const auto outcome = harness.Run(DestructiveStep(CommandId::kDownload, {"0x8000", "blob.bin"}));

    ASSERT_FALSE(outcome.ok);
    EXPECT_EQ(outcome.error_kind, ErrorKind::kBadResponse);
}

TEST(BenchCommands, DownloadFailsWhenTheCrcCheckEchoesTheWrongRoutine)
{
    Harness harness;
    harness.files.contents["blob.bin"] = bytes::Bytes{0xAA};
    harness.session.replies = {bytes::Bytes{0x74}, bytes::Bytes{0x76}, bytes::Bytes{0x74}, bytes::Bytes{0x76},
                               bytes::Bytes{0x71, 0xE0, 0x00}};

    const auto outcome = harness.Run(DestructiveStep(CommandId::kDownload, {"0x8000", "blob.bin"}));

    ASSERT_FALSE(outcome.ok);
    EXPECT_EQ(outcome.error_kind, ErrorKind::kBadResponse);
    EXPECT_THAT(outcome.last_rx, test_bytes::BytesEq((bytes::Bytes{0x71, 0xE0, 0x00})));
}

TEST(BenchCommands, DownloadFailsWhenTheFileIsMissing)
{
    Harness harness;

    const auto outcome = harness.Run(DestructiveStep(CommandId::kDownload, {"0x8000", "absent.bin"}));

    ASSERT_FALSE(outcome.ok);
    EXPECT_EQ(outcome.error_kind, ErrorKind::kInvalidConfig);
}

TEST(BenchCommands, DownloadRejectsEmptyAndOutOfRangePayloadsBeforeIo)
{
    Harness harness;
    harness.files.contents["empty.bin"] = {};
    harness.files.contents["two.bin"] = {0xAA, 0xBB};

    const auto empty = harness.Run(DestructiveStep(CommandId::kDownload, {"0x8000", "empty.bin"}));
    ASSERT_FALSE(empty.ok);
    EXPECT_EQ(empty.error_kind, ErrorKind::kInvalidConfig);

    const auto address = harness.Run(DestructiveStep(CommandId::kDownload, {"0x1000000", "two.bin"}));
    ASSERT_FALSE(address.ok);
    EXPECT_EQ(address.error_kind, ErrorKind::kInvalidConfig);

    const auto range = harness.Run(DestructiveStep(CommandId::kDownload, {"0xffffff", "two.bin"}));
    ASSERT_FALSE(range.ok);
    EXPECT_EQ(range.error_kind, ErrorKind::kInvalidConfig);
    EXPECT_THAT(harness.session.requests, IsEmpty());
}

TEST(BenchCommands, DownloadRejectsAPayloadLargerThanTheTwentyFourBitLengthField)
{
    Harness harness;
    harness.files.contents["too-large.bin"] = bytes::Bytes(0x1000000, 0xAA);

    const auto outcome = harness.Run(DestructiveStep(CommandId::kDownload, {"0", "too-large.bin"}));

    ASSERT_FALSE(outcome.ok);
    EXPECT_EQ(outcome.error_kind, ErrorKind::kInvalidConfig);
    EXPECT_THAT(harness.session.requests, IsEmpty());
}

TEST(BenchCommands, DownloadChunksAPayloadLargerThanTheTransferChunkSize)
{
    Harness harness;
    const bytes::Bytes big_file(257, 0xAB);
    harness.files.contents["big.bin"] = big_file;
    harness.session.replies = {
        bytes::Bytes{0x74},             // RequestDownload for the payload
        bytes::Bytes{0x76},             // TransferData, 256-byte frame
        bytes::Bytes{0x76},             // TransferData, 1-byte remainder frame
        bytes::Bytes{0x74},             // RequestDownload for the checksum
        bytes::Bytes{0x76},             // TransferData for the checksum
        bytes::Bytes{0x71, 0xE1, 0x00}, // CRC check
    };

    const auto outcome = harness.Run(DestructiveStep(CommandId::kDownload, {"0x8000", "big.bin"}));

    ASSERT_TRUE(outcome.ok) << outcome.error_detail;
    bytes::Bytes expected_first_frame(257, 0xAB); // SID + 256 payload bytes
    expected_first_frame.front() = 0x36;
    const bytes::Bytes expected_second_frame{0x36, 0xAB}; // SID + 1 payload byte
    EXPECT_THAT(harness.session.requests,
                ::testing::ElementsAre(::testing::_, test_bytes::BytesEq(expected_first_frame),
                                       test_bytes::BytesEq(expected_second_frame), ::testing::_, ::testing::_,
                                       ::testing::_));
}

TEST(BenchCommands, SumOnlyDownloadChecksTheBlockSumWithoutTheIntegrityCheck)
{
    Harness harness;
    harness.files.contents["top.bin"] = bytes::Bytes{0x11, 0x22};
    harness.session.replies = {bytes::Bytes{0x74}, bytes::Bytes{0x76}, bytes::Bytes{0x74}, bytes::Bytes{0x76},
                               bytes::Bytes{0x71, 0xE1, 0x00}};

    const auto outcome = harness.Run(DestructiveStep(CommandId::kDownload, {"0x8000", "top.bin", "--sum-only"}));

    ASSERT_TRUE(outcome.ok) << outcome.error_detail;
    EXPECT_THAT(harness.session.requests.back(), test_bytes::BytesEq(mitsu_colt_can::BuildRoutineCheckBlockSum()));
}

TEST(BenchCommands, DownloadRejectsAnUnknownThirdArgumentBeforeIo)
{
    Harness harness;
    harness.files.contents["top.bin"] = bytes::Bytes{0x11};

    const auto outcome = harness.Run(DestructiveStep(CommandId::kDownload, {"0x8000", "top.bin", "--sumonly"}));

    ASSERT_FALSE(outcome.ok);
    EXPECT_EQ(outcome.error_kind, ErrorKind::kInvalidConfig);
    EXPECT_THAT(harness.session.requests, IsEmpty());
}

TEST(BenchCommands, EraseWaitsLongerThanTheDefaultAfterAPendingReply)
{
    // One responsePending covers the whole sweep, top blocks included.
    Harness harness;
    harness.session.replies = {bytes::Bytes{0x71, 0xE0, 0x00}};

    const auto outcome = harness.Run(DestructiveStep(CommandId::kErase));

    ASSERT_TRUE(outcome.ok) << outcome.error_detail;
    EXPECT_EQ(harness.session.policies.at(0).pending_timeout, 20000ms);
}

TEST(BenchCommands, RedirectRoutineNamesAreGone)
{
    for (const char *name : {"erase-redirect", "write-redirect"})
    {
        SCOPED_TRACE(name);
        Harness harness;
        const auto outcome = harness.Run(DestructiveStep(CommandId::kUploadRoutine, {name}));
        ASSERT_FALSE(outcome.ok);
        EXPECT_EQ(outcome.error_kind, ErrorKind::kInvalidConfig);
        EXPECT_THAT(harness.session.requests, IsEmpty());
    }
}

TEST(BenchCommands, UploadRoutineSendsTheBakedArrayToItsRamSlot)
{
    Harness harness;
    // upload() makes exactly 5 exchanges for a routine this size (one
    // TransferData frame each way, same as Download): RequestDownload,
    // TransferData, RequestDownload (checksum), TransferData (checksum),
    // then the CRC check. The 6th scripted reply is intentionally never
    // consumed -- see the over-scripted-test note in the task brief.
    harness.session.replies = {
        bytes::Bytes{0x74}, bytes::Bytes{0x76}, bytes::Bytes{0x74}, bytes::Bytes{0x76}, bytes::Bytes{0x71, 0xE1, 0x00},
        bytes::Bytes{0x76}};

    const auto outcome = harness.Run(DestructiveStep(CommandId::kUploadRoutine, {"erase-combined"}));

    ASSERT_TRUE(outcome.ok) << outcome.error_detail;
    EXPECT_THAT(harness.session.requests.at(0),
                test_bytes::BytesEq(mitsu_colt_can::BuildRequestDownload(mitsu_colt_can::kEraseRoutineRamAddr,
                                                                         mitsu_colt_can::kEraseRoutineSize)));
}

TEST(BenchCommands, UploadRoutineSendsWriteRoutinesToTheWriteRamSlot)
{
    Harness harness;
    harness.session.replies = {
        bytes::Bytes{0x74}, bytes::Bytes{0x76}, bytes::Bytes{0x74}, bytes::Bytes{0x76}, bytes::Bytes{0x71, 0xE1, 0x00},
        bytes::Bytes{0x76}};

    const auto outcome = harness.Run(DestructiveStep(CommandId::kUploadRoutine, {"write-top"}));

    ASSERT_TRUE(outcome.ok) << outcome.error_detail;
    EXPECT_THAT(harness.session.requests.at(0),
                test_bytes::BytesEq(mitsu_colt_can::BuildRequestDownload(mitsu_colt_can::kWriteRoutineRamAddr,
                                                                         mitsu_colt_can::kWriteRoutineSize)));
}

TEST(BenchCommands, UploadRoutineFromFileSendsTheFilesBytesInsteadOfTheBakedArray)
{
    // Provenance: --from substitutes the payload bytes but not the RAM
    // address, which still comes from the routine name's slot.
    Harness harness;
    harness.files.contents["custom_erase.bin"] = bytes::Bytes{0x11, 0x22, 0x33, 0x44};
    harness.session.replies = {bytes::Bytes{0x74}, bytes::Bytes{0x76}, bytes::Bytes{0x74}, bytes::Bytes{0x76},
                               bytes::Bytes{0x71, 0xE1, 0x00}};

    const auto outcome =
        harness.Run(DestructiveStep(CommandId::kUploadRoutine, {"erase-combined", "--from", "custom_erase.bin"}));

    ASSERT_TRUE(outcome.ok) << outcome.error_detail;
    EXPECT_THAT(harness.session.requests.at(0),
                test_bytes::BytesEq(mitsu_colt_can::BuildRequestDownload(mitsu_colt_can::kEraseRoutineRamAddr, 4)));
    EXPECT_THAT(harness.session.requests.at(1), test_bytes::BytesEq((bytes::Bytes{0x36, 0x11, 0x22, 0x33, 0x44})));
    // 0x11+0x22+0x33+0x44 = 0x00AA, big-endian.
    EXPECT_THAT(harness.session.requests.at(3), test_bytes::BytesEq((bytes::Bytes{0x36, 0x00, 0xAA})));
}

TEST(BenchCommands, UploadRoutineFromFilePropagatesAMissingFileError)
{
    Harness harness;

    const auto outcome =
        harness.Run(DestructiveStep(CommandId::kUploadRoutine, {"erase-combined", "--from", "absent.bin"}));

    ASSERT_FALSE(outcome.ok);
    EXPECT_EQ(outcome.error_kind, ErrorKind::kInvalidConfig);
    EXPECT_THAT(harness.session.requests, IsEmpty());
}

TEST(BenchCommands, UploadRoutineRejectsAnEmptyFromFileBeforeIo)
{
    Harness harness;
    harness.files.contents["empty.bin"] = {};

    const auto outcome = harness.Run(DestructiveStep(CommandId::kUploadRoutine, {"erase-page", "--from", "empty.bin"}));

    ASSERT_FALSE(outcome.ok);
    EXPECT_EQ(outcome.error_kind, ErrorKind::kInvalidConfig);
    EXPECT_THAT(harness.session.requests, IsEmpty());
}

TEST(BenchCommands, UploadRoutineRejectsATypoedFromFlag)
{
    Harness harness;
    harness.files.contents["custom.bin"] = bytes::Bytes{0x99};

    const auto outcome =
        harness.Run(DestructiveStep(CommandId::kUploadRoutine, {"erase-combined", "--form", "custom.bin"}));

    ASSERT_FALSE(outcome.ok);
    EXPECT_EQ(outcome.error_kind, ErrorKind::kInvalidConfig);
    EXPECT_THAT(harness.session.requests, IsEmpty());
}

TEST(BenchCommands, UploadRoutineRejectsAFromValueWithoutTheFlag)
{
    Harness harness;
    harness.files.contents["custom.bin"] = bytes::Bytes{0x99};

    const auto outcome = harness.Run(DestructiveStep(CommandId::kUploadRoutine, {"erase-combined", "custom.bin"}));

    ASSERT_FALSE(outcome.ok);
    EXPECT_EQ(outcome.error_kind, ErrorKind::kInvalidConfig);
    EXPECT_THAT(harness.session.requests, IsEmpty());
}

TEST(BenchCommands, UploadRoutineRejectsAnUnknownRoutineName)
{
    Harness harness;

    const auto outcome = harness.Run(DestructiveStep(CommandId::kUploadRoutine, {"not-a-routine"}));

    ASSERT_FALSE(outcome.ok);
    EXPECT_EQ(outcome.error_kind, ErrorKind::kInvalidConfig);
}

TEST(BenchCommands, RunStepRefusesADestructiveStepThatLostItsAcknowledgement)
{
    // Defence in depth: bench_args gates at parse time, but a StepSpec built
    // another way must not reach the wire ungated.
    Harness harness;
    harness.session.replies = {bytes::Bytes{0x71, 0xE0, 0x00}};

    const auto outcome = harness.Run(Step(CommandId::kErase));

    ASSERT_FALSE(outcome.ok);
    EXPECT_EQ(outcome.error_kind, ErrorKind::kInvalidConfig);
    EXPECT_THAT(harness.session.requests, IsEmpty());
}

TEST(BenchCommands, RunStepRejectsAMalformedProgrammaticStepBeforeIndexingArguments)
{
    Harness harness;

    const auto outcome = harness.Run(Step(CommandId::kRead));

    ASSERT_FALSE(outcome.ok);
    EXPECT_EQ(outcome.error_kind, ErrorKind::kInvalidConfig);
    EXPECT_THAT(harness.session.requests, IsEmpty());
}

TEST(BenchCommands, AcknowledgedSendRawForwardsTheExactSafePduAndHonoursItsTimeout)
{
    Harness harness;
    harness.options.timeout_ms = 1234;
    harness.session.replies = {bytes::Bytes{0x7F, 0x22, 0x31}};

    const auto outcome = harness.Run(DestructiveStep(CommandId::kSendRaw, {"22", "f1", "90"}));

    ASSERT_TRUE(outcome.ok) << outcome.error_detail;
    EXPECT_THAT(harness.session.requests,
                ::testing::ElementsAre(test_bytes::BytesEq((bytes::Bytes{0x22, 0xF1, 0x90}))));
    EXPECT_EQ(harness.session.raw_timeouts, (std::vector<int>{1234}));
}

TEST(BenchCommands, AcknowledgementDoesNotLetSendCommandsBypassNamedDestructivePdus)
{
    for (const CommandId id : {CommandId::kSend, CommandId::kSendRaw})
    {
        SCOPED_TRACE(static_cast<int>(id));
        Harness harness;

        const auto outcome = harness.Run(DestructiveStep(id, {"31", "e0"}));

        ASSERT_FALSE(outcome.ok);
        EXPECT_EQ(outcome.error_kind, ErrorKind::kInvalidConfig);
        EXPECT_THAT(harness.session.requests, IsEmpty());
    }
}

} // namespace
} // namespace fastecu::bench
