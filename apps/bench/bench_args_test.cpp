#include "src/backend/ports/testing/result_matchers.h"
#include "apps/bench/bench_args.h"

#include <gtest/gtest.h>

#include <string_view>
#include <vector>

namespace fastecu::bench
{
namespace
{

Result<ParsedCommandLine> Parse(std::vector<std::string_view> args)
{
    return ParseCommandLine(args);
}

TEST(BenchArgs, ParsesASingleStepWithItsArguments)
{
    const auto parsed = Parse({"read", "0x200", "1"});

    ASSERT_THAT(parsed, fastecu::testing::IsOk());
    ASSERT_EQ(parsed->steps.size(), 1U);
    EXPECT_EQ(parsed->steps[0].id, CommandId::kRead);
    EXPECT_EQ(parsed->steps[0].args, (std::vector<std::string>{"0x200", "1"}));
}

TEST(BenchArgs, SplitsChainedStepsOnTheColonSeparator)
{
    const auto parsed = Parse({"read", "0x200", "1", ":", "crc-check", "0x8000"});

    ASSERT_THAT(parsed, fastecu::testing::IsOk());
    ASSERT_EQ(parsed->steps.size(), 2U);
    EXPECT_EQ(parsed->steps[0].id, CommandId::kRead);
    EXPECT_EQ(parsed->steps[1].id, CommandId::kCrcCheck);
    EXPECT_EQ(parsed->steps[1].args, (std::vector<std::string>{"0x8000"}));
}

TEST(BenchArgs, RejectsADestructiveStepWithoutItsFlag)
{
    const auto parsed = Parse({"erase"});

    ASSERT_THAT(parsed, fastecu::testing::IsErr(ErrorKind::kInvalidConfig));
    EXPECT_THAT(parsed, fastecu::testing::IsErrWith(ErrorKind::kInvalidConfig, ::testing::HasSubstr("--destructive")));
}

TEST(BenchArgs, AcceptsADestructiveStepCarryingItsFlag)
{
    const auto parsed = Parse({"erase", "--destructive"});

    ASSERT_THAT(parsed, fastecu::testing::IsOk());
    ASSERT_EQ(parsed->steps.size(), 1U);
    EXPECT_TRUE(parsed->steps[0].destructive_ack);
}

TEST(BenchArgs, RejectsTheWholeChainWhenALaterStepIsUngated)
{
    // The gate must fire before the port opens, so an ungated third step
    // fails the whole parse rather than being discovered mid-session.
    ASSERT_THAT(Parse({"read", "0x200", "1", ":", "unlock", "--destructive", ":", "erase"}),
                fastecu::testing::IsErr(ErrorKind::kInvalidConfig));
}

TEST(BenchArgs, RejectsPortsChainedWithAnotherStep)
{
    // `ports` never opens a device: main.cpp relies on it being the only
    // step so it can be handled before any transport is constructed.
    const auto parsed = Parse({"ports", ":", "erase", "--destructive"});

    ASSERT_THAT(parsed, fastecu::testing::IsErr(ErrorKind::kInvalidConfig));
    EXPECT_THAT(parsed, fastecu::testing::IsErrWith(ErrorKind::kInvalidConfig, ::testing::HasSubstr("ports")));
}

TEST(BenchArgs, RejectsDestructiveFlagOnANonDestructiveStep)
{
    ASSERT_THAT(Parse({"read", "0x200", "1", "--destructive"}), fastecu::testing::IsErr(ErrorKind::kInvalidConfig));
}

TEST(BenchArgs, RejectsArbitraryDiagnosticPdusWithoutDestructiveAcknowledgement)
{
    const std::vector<std::vector<std::string_view>> command_lines = {
        {"send", "22", "f1", "90"},
        {"send-raw", "31", "e1", "02"},
    };

    for (const auto& command_line : command_lines)
    {
        SCOPED_TRACE(::testing::PrintToString(command_line));
        const auto parsed = Parse(command_line);
        ASSERT_THAT(parsed, fastecu::testing::IsErr(ErrorKind::kInvalidConfig));
        EXPECT_THAT(parsed,
                    fastecu::testing::IsErrWith(ErrorKind::kInvalidConfig, ::testing::HasSubstr("--destructive")));
    }
}

TEST(BenchArgs, AcceptsArbitraryDiagnosticPdusWithDestructiveAcknowledgement)
{
    const std::vector<std::vector<std::string_view>> command_lines = {
        {"send", "22", "f1", "90", "--destructive"},
        {"send-raw", "31", "e1", "02", "--destructive"},
    };

    for (const auto& command_line : command_lines)
    {
        SCOPED_TRACE(::testing::PrintToString(command_line));
        const auto parsed = Parse(command_line);
        ASSERT_THAT(parsed, fastecu::testing::IsOk());
        ASSERT_EQ(parsed->steps.size(), 1U);
        EXPECT_TRUE(parsed->steps[0].destructive_ack);
    }
}

TEST(BenchArgs, RejectsKnownDestructivePdusThroughDiagnosticCommands)
{
    const std::vector<std::vector<std::string_view>> command_lines = {
        {"send", "3b", "9a", "01", "--destructive"},
        {"send-raw", "31", "e0", "--destructive"},
        {"send", "34", "00", "80", "00", "00", "00", "00", "01", "--destructive"},
        {"send-raw", "36", "aa", "--destructive"},
    };

    for (const auto& command_line : command_lines)
    {
        SCOPED_TRACE(::testing::PrintToString(command_line));
        const auto parsed = Parse(command_line);
        ASSERT_THAT(parsed, fastecu::testing::IsErr(ErrorKind::kInvalidConfig));
        EXPECT_THAT(parsed, fastecu::testing::IsErrWith(ErrorKind::kInvalidConfig,
                                                        ::testing::HasSubstr("named destructive command")));
    }
}

TEST(BenchArgs, ParsesTheDriver)
{
    const auto unset = Parse({"connect"});
    ASSERT_THAT(unset, fastecu::testing::IsOk());
    EXPECT_EQ(unset->options.driver, AdapterDriver::kDesktop);

    const auto desktop = Parse({"--driver", "desktop", "connect"});
    ASSERT_THAT(desktop, fastecu::testing::IsOk());
    EXPECT_EQ(desktop->options.driver, AdapterDriver::kDesktop);

    const auto portable = Parse({"--driver", "portable", "connect"});
    ASSERT_THAT(portable, fastecu::testing::IsOk());
    EXPECT_EQ(portable->options.driver, AdapterDriver::kPortable);
}

TEST(BenchArgs, RejectsAnUnknownDriver)
{
    EXPECT_THAT(Parse({"--driver", "foo", "connect"}),
                fastecu::testing::IsErrWith(ErrorKind::kInvalidConfig, ::testing::HasSubstr("desktop or portable")));
}

TEST(BenchArgs, ParsesTheTracePath)
{
    const auto parsed = Parse({"--trace", "run.log", "connect"});

    ASSERT_THAT(parsed, fastecu::testing::IsOk());
    EXPECT_EQ(parsed->options.trace_path, "run.log");
}

TEST(BenchArgs, PassesUploadRoutineFromThroughAsOrdinaryArguments)
{
    const auto parsed = Parse({"upload-routine", "erase-combined", "--from", "custom.bin", "--destructive"});

    ASSERT_THAT(parsed, fastecu::testing::IsOk());
    ASSERT_EQ(parsed->steps.size(), 1U);
    EXPECT_EQ(parsed->steps[0].id, CommandId::kUploadRoutine);
    EXPECT_TRUE(parsed->steps[0].destructive_ack);
    EXPECT_EQ(parsed->steps[0].args, (std::vector<std::string>{"erase-combined", "--from", "custom.bin"}));
}

TEST(BenchArgs, RejectsUnknownCommands)
{
    ASSERT_THAT(Parse({"frobnicate"}), fastecu::testing::IsErr(ErrorKind::kInvalidConfig));
}

TEST(BenchArgs, RejectsWrongArgumentCounts)
{
    EXPECT_THAT(Parse({"read", "0x200"}), fastecu::testing::IsErr(fastecu::ErrorKind::kInvalidConfig));
    EXPECT_THAT(Parse({"read", "0x200", "1", "extra"}), fastecu::testing::IsErr(fastecu::ErrorKind::kInvalidConfig));
    EXPECT_THAT(Parse({"send", "31", "e1", "--destructive"}), fastecu::testing::IsOk());
}

TEST(BenchArgs, ParsesGlobalOptionsAnywhereInTheCommandLine)
{
    const auto parsed = Parse({"--port", "op2-1", "read", "0x200", "1", "--json", "--timeout", "1500"});

    ASSERT_THAT(parsed, fastecu::testing::IsOk());
    EXPECT_EQ(parsed->options.port_name, "op2-1");
    EXPECT_TRUE(parsed->options.json);
    EXPECT_EQ(parsed->options.timeout_ms, 1500);
    EXPECT_EQ(parsed->steps[0].args, (std::vector<std::string>{"0x200", "1"}));
}

TEST(BenchArgs, RejectsAnEmptyCommandLine)
{
    EXPECT_THAT(Parse({}), fastecu::testing::IsErr(fastecu::ErrorKind::kInvalidConfig));
}

TEST(BenchArgs, RejectsAnEmptyStepBetweenSeparators)
{
    EXPECT_THAT(Parse({"erase", "--destructive", ":", ":", "connect"}),
                fastecu::testing::IsErr(fastecu::ErrorKind::kInvalidConfig));
}

TEST(BenchArgs, RejectsGlobalOptionsMissingTheirValue)
{
    ASSERT_THAT(Parse({"--port"}), fastecu::testing::IsErr(ErrorKind::kInvalidConfig));

    ASSERT_THAT(Parse({"--timeout"}), fastecu::testing::IsErr(ErrorKind::kInvalidConfig));

    ASSERT_THAT(Parse({"--script"}), fastecu::testing::IsErr(ErrorKind::kInvalidConfig));
}

TEST(BenchArgs, RejectsANonNumericTimeoutValue)
{
    ASSERT_THAT(Parse({"--timeout", "abc"}), fastecu::testing::IsErr(ErrorKind::kInvalidConfig));
}

TEST(BenchArgs, RejectsTimeoutThatCannotFitDownstreamStorage)
{
    ASSERT_THAT(Parse({"--timeout", "65536", "send-raw", "22"}), fastecu::testing::IsErr(ErrorKind::kInvalidConfig));
}

TEST(BenchArgs, AcceptsLargestTimeoutThatFitsDownstreamStorage)
{
    const auto parsed = Parse({"--timeout", "65535", "send-raw", "22", "--destructive"});

    ASSERT_THAT(parsed, fastecu::testing::IsOk());
    EXPECT_EQ(parsed->options.timeout_ms, 65535);
}

TEST(BenchArgs, RejectsAScriptValueOtherThanStdin)
{
    ASSERT_THAT(Parse({"--script", "notstdin"}), fastecu::testing::IsErr(ErrorKind::kInvalidConfig));
}

TEST(BenchArgs, ParsesU32InHexAndDecimal)
{
    EXPECT_EQ(ParseU32("0x8056a8").value(), 0x8056a8U);
    EXPECT_EQ(ParseU32("0X10").value(), 0x10U);
    EXPECT_EQ(ParseU32("192").value(), 192U);
    EXPECT_THAT(ParseU32(""), fastecu::testing::IsErr(fastecu::ErrorKind::kInvalidConfig));
    EXPECT_THAT(ParseU32("0xzz"), fastecu::testing::IsErr(fastecu::ErrorKind::kInvalidConfig));
    EXPECT_THAT(ParseU32("12nonsense"), fastecu::testing::IsErr(fastecu::ErrorKind::kInvalidConfig));
    EXPECT_THAT(ParseU32("0x1ffffffff"), fastecu::testing::IsErr(fastecu::ErrorKind::kInvalidConfig));
}

TEST(BenchArgs, ParsesHexByteTokens)
{
    const std::vector<std::string> tokens{"31", "e0", "FF"};
    ASSERT_THAT(ParseHexBytes(tokens), fastecu::testing::IsOkAnd((bytes::Bytes{0x31, 0xE0, 0xFF})));
}

TEST(BenchArgs, RejectsMalformedHexByteTokens)
{
    const std::vector<std::string> too_wide{"1ff"};
    const std::vector<std::string> not_hex{"zz"};

    EXPECT_THAT(ParseHexBytes(too_wide), fastecu::testing::IsErr(fastecu::ErrorKind::kInvalidConfig));
    EXPECT_THAT(ParseHexBytes(not_hex), fastecu::testing::IsErr(fastecu::ErrorKind::kInvalidConfig));
}

TEST(BenchArgs, VendorExtDefaultsToOff)
{
    const std::vector<std::string_view> args{"read", "0x200", "1"};
    const Result<ParsedCommandLine> parsed = ParseCommandLine(args);

    ASSERT_THAT(parsed, fastecu::testing::IsOk());
    EXPECT_FALSE(parsed->options.vendor_ext);
}

TEST(BenchArgs, VendorExtFlagIsRecognisedAnywhereOnTheCommandLine)
{
    const std::vector<std::string_view> args{"read", "0x200", "1", "--vendor-ext"};
    const Result<ParsedCommandLine> parsed = ParseCommandLine(args);

    ASSERT_THAT(parsed, fastecu::testing::IsOk());
    EXPECT_TRUE(parsed->options.vendor_ext);
    // The flag is global, not a step argument: it must not reach the step.
    ASSERT_EQ(parsed->steps.size(), 1U);
    EXPECT_EQ(parsed->steps.front().args.size(), 2U);
}

TEST(BenchArgs, StatsFlagIsRecognised)
{
    const std::vector<std::string_view> args{"--stats", "read", "0x200", "1"};
    const Result<ParsedCommandLine> parsed = ParseCommandLine(args);

    ASSERT_THAT(parsed, fastecu::testing::IsOk());
    EXPECT_TRUE(parsed->options.stats);
}

} // namespace
} // namespace fastecu::bench
