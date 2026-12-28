#include "src/algorithms/protocol/testing/byte_matchers.h"
#include <gtest/gtest.h>
#include <concepts>
#include "src/algorithms/protocol/colt/mitsu_colt_can_protocol.h"
#include "src/algorithms/protocol/testing/byte_test_utils.h"
using namespace mitsu_colt_can;

using test_bytes::BytesFromHex;

TEST(TestMitsuColtCanProtocol, seed_key_word_matches_known_vectors)
{
    // sk = (pk * 135 + 1542) mod 65536, hand-computed from
    // externals/livemonitor/obdengine.cpp's ObdSessionInitCommandSequence.
    ASSERT_EQ(SeedKeyWord(0x0000), std::uint16_t(0x0606));
    ASSERT_EQ(SeedKeyWord(0x1234), std::uint16_t(0x9F72));
    ASSERT_EQ(SeedKeyWord(0xFFFF), std::uint16_t(0x057F));
}
TEST(TestMitsuColtCanProtocol, seed_key_accepts_byte_view_and_returns_fixed_array)
{
    const bytes::Bytes seed = BytesFromHex("12340000");
    ASSERT_EQ(SeedKey(seed), (std::array<bytes::Byte, 4>{0x9F, 0x72, 0x06, 0x06}));
}
TEST(TestMitsuColtCanProtocol, checksum_sums_every_byte_with_wraparound)
{
    ASSERT_EQ(Checksum(BytesFromHex("01020304")), std::uint16_t(0x000A));
    ASSERT_EQ(Checksum(bytes::Bytes(200, 0xFF)), std::uint16_t(0xC738));
}
TEST(TestMitsuColtCanProtocol, request_download_frame_layout)
{
    static_assert(std::same_as<decltype(BuildRequestDownload(0, 0)), std::array<bytes::Byte, 8>>);
    EXPECT_THAT(BuildRequestDownload(0x008000, 0x000100), test_bytes::BytesEq(BytesFromHex("3400800000000100")));
}
TEST(TestMitsuColtCanProtocol, transfer_data_frames_chunk_at_256_bytes)
{
    bytes::Bytes payload(300, bytes::Byte{0x5A});
    const std::vector<bytes::Bytes> frames = BuildTransferDataFrames(payload);
    bytes::Bytes expected_first_frame(257, bytes::Byte{0x5A}); // SID + 256 bytes
    expected_first_frame.front() = kServiceTransferData;
    bytes::Bytes expected_second_frame(45, bytes::Byte{0x5A}); // SID + 44 remaining bytes
    expected_second_frame.front() = kServiceTransferData;
    EXPECT_THAT(frames, ::testing::ElementsAre(test_bytes::BytesEq(expected_first_frame),
                                               test_bytes::BytesEq(expected_second_frame)));
}
TEST(TestMitsuColtCanProtocol, routine_check_crc_selects_flash_vs_memory)
{
    static_assert(std::same_as<decltype(BuildRoutineCheckCrc(0)), std::array<bytes::Byte, 3>>);
    EXPECT_THAT(BuildRoutineCheckCrc(0x008000), test_bytes::BytesEq(BytesFromHex("31E102"))); // < 0x800000 -> flash (2)
    EXPECT_THAT(BuildRoutineCheckCrc(0x805568),
                test_bytes::BytesEq(BytesFromHex("31E101"))); // >= 0x800000 -> memory (1)
}
TEST(TestMitsuColtCanProtocol, routine_check_block_sum_frame_uses_the_selector_without_the_integrity_check)
{
    static_assert(std::same_as<decltype(BuildRoutineCheckBlockSum()), std::array<bytes::Byte, 3>>);
    EXPECT_THAT(BuildRoutineCheckBlockSum(), test_bytes::BytesEq(BytesFromHex("31E101")));
}
TEST(TestMitsuColtCanProtocol, single_erase_helpers_carry_the_checksums_the_bootloader_requires)
{
    // The bootloader sums each RAM slot and compares it with a ROM constant
    // (colt_commented.S 0x5bd4 and 0x5c54, constants at 0xa48).
    EXPECT_EQ(Checksum(kEraseCombinedRoutine), Checksum(kErasePageRoutine));
    EXPECT_EQ(Checksum(kWriteTopRoutine), Checksum(kWritePageRoutine));
    EXPECT_EQ(Checksum(kEraseCombinedRoutine), 0x4486);
    EXPECT_EQ(Checksum(kWriteTopRoutine), 0x4C41);
}
TEST(TestMitsuColtCanProtocol, routine_erase_frame_is_two_bytes_no_selector)
{
    static_assert(std::same_as<decltype(BuildRoutineErase()), std::array<bytes::Byte, 2>>);
    EXPECT_THAT(BuildRoutineErase(), test_bytes::BytesEq(BytesFromHex("31E0")));
}
TEST(TestMitsuColtCanProtocol, request_reflash_unlock_frame_matches_source_bytes)
{
    static_assert(std::same_as<decltype(BuildRequestReflashUnlock()), std::array<bytes::Byte, 12>>);
    EXPECT_THAT(BuildRequestReflashUnlock(), test_bytes::BytesEq(BytesFromHex("3B9A01015263757330300001")));
}
TEST(TestMitsuColtCanProtocol, read_memory_by_address_frame_layout)
{
    static_assert(std::same_as<decltype(BuildReadMemoryByAddress(0, 0)), std::array<bytes::Byte, 5>>);
    EXPECT_THAT(BuildReadMemoryByAddress(0x008000, 192), test_bytes::BytesEq(BytesFromHex("23008000C0")));
}
TEST(TestMitsuColtCanProtocol, diagnostic_session_frame_layout)
{
    static_assert(std::same_as<decltype(BuildDiagnosticSession(0)), std::array<bytes::Byte, 2>>);
    EXPECT_THAT(BuildDiagnosticSession(kSessionBootload), test_bytes::BytesEq(BytesFromHex("1085")));
    EXPECT_THAT(BuildDiagnosticSession(kSessionBasic), test_bytes::BytesEq(BytesFromHex("1081")));
}
TEST(TestMitsuColtCanProtocol, security_access_frame_layout)
{
    static_assert(std::same_as<decltype(BuildSecurityAccessSeedRequest()), std::array<bytes::Byte, 2>>);
    EXPECT_THAT(BuildSecurityAccessSeedRequest(), test_bytes::BytesEq(BytesFromHex("2705")));
    const bytes::Bytes key = BytesFromHex("9F720606");
    static_assert(std::same_as<decltype(BuildSecurityAccessKey(key)), std::array<bytes::Byte, 6>>);
    EXPECT_THAT(BuildSecurityAccessKey(key), test_bytes::BytesEq(BytesFromHex("27069F720606")));
}
TEST(TestMitsuColtCanProtocol, erase_and_write_page_routines_match_colt_flasher_xml_sizes)
{
    ASSERT_EQ(sizeof(kErasePageRoutine), size_t(160));
    ASSERT_EQ(sizeof(kWritePageRoutine), size_t(176));
    ASSERT_EQ(kErasePageRoutine[0], std::uint8_t(0x94));
    ASSERT_EQ(kWritePageRoutine[0], std::uint8_t(0x94));
}
TEST(TestMitsuColtCanProtocol, erase_and_write_redirect_routines_match_reflash_dir_checksums)
{
    // Checksums verified against mmc-patches/m32r/47110032/reflash/
    // build output -- see
    // docs/superpowers/specs/2026-07-11-z37a-top128k-can-reflash-design.md
    // in the parent claude-hobby project.
    ASSERT_EQ(sizeof(kEraseRedirectRoutine), size_t(160));
    ASSERT_EQ(sizeof(kWriteRedirectRoutine), size_t(176));
    ASSERT_EQ(Checksum(kEraseRedirectRoutine), std::uint16_t(0x5079));
    ASSERT_EQ(Checksum(kWriteRedirectRoutine), std::uint16_t(0x4eae));
}
