#pragma once
#include "src/algorithms/protocol/bytes.h"

#include <array>
#include <cstdint>
#include <vector>

// Mitsubishi Colt CZT (Z37A, ROM 47110032) CAN reflash protocol.
// Ported from externals/livemonitor/obdengine.cpp + colt_flasher.xml.
// Request CAN ID 0x7E0, reply CAN ID 0x7E8 (ISO 15765 / UDS-style OBD).
// Pure, hardware-independent frame builders only — no I/O here.
namespace mitsu_colt_can
{

constexpr bytes::Byte kServiceDiagnosticSession = 0x10;
constexpr bytes::Byte kServiceSecurityAccess = 0x27;
constexpr bytes::Byte kServiceReadMemoryByAddress = 0x23;
constexpr bytes::Byte kServiceRequestDownload = 0x34;
constexpr bytes::Byte kServiceTransferData = 0x36;
constexpr bytes::Byte kServiceRoutineControl = 0x31;
constexpr bytes::Byte kServiceRequestReflash = 0x3B;

constexpr bytes::Byte kSessionBasic = 0x81;
constexpr bytes::Byte kSessionBootload = 0x85;

constexpr std::uint32_t kCrcTransferAddress = 0x200000;
constexpr std::uint32_t kCrcTransferSize = 2;
constexpr bytes::Byte kRoutineCheckCrc = 225;
constexpr bytes::Byte kRoutineErase = 224;

constexpr std::uint32_t kUserspaceStart = 0x008000;
constexpr std::uint32_t kUserspaceEnd = 0x060000;
constexpr std::uint32_t kProtectedPrefixLength = kUserspaceStart;
constexpr std::uint32_t kFullRomSize = 0x080000;
constexpr std::uint32_t kWritableLength = kFullRomSize - kProtectedPrefixLength;
constexpr std::uint32_t kFlashReadBlockSize = 192;
constexpr std::uint32_t kTransferChunkSize = 256;

constexpr std::uint32_t kTopRegionStart = 0x060000;
constexpr std::uint32_t kTopRegionEnd = kFullRomSize;
constexpr std::uint32_t kTopRegionLength = kTopRegionEnd - kTopRegionStart;

constexpr std::uint32_t kEraseRoutineRamAddr = 0x805568;
constexpr std::uint32_t kWriteRoutineRamAddr = 0x8054AC;

constexpr std::size_t kEraseRoutineSize = 160;
constexpr std::size_t kWriteRoutineSize = 176;

// RAM-resident erase/write helper routines, carried over verbatim (not
// recompiled) from externals/livemonitor/colt_flasher.xml. Valid only for
// ROM 47110032 (Colt CZT, Z37A).
extern const std::array<bytes::Byte, kEraseRoutineSize> kErasePageRoutine;
extern const std::array<bytes::Byte, kWriteRoutineSize> kWritePageRoutine;

// RAM-resident redirect erase/write helpers. Structural siblings of
// kErasePageRoutine/kWritePageRoutine above (same RAM slots, same command
// sequences), each with a fixed +0x058000 (kTopRegionStart-kUserspaceStart)
// added to the target address before touching flash -- baked into the
// assembled bytes below, not recomputed at runtime. The bootloader's
// RequestDownload handler hard-validates write targets to
// [kUserspaceStart, kUserspaceEnd) (see colt_commented.S ~0x5d4c), and its
// erase-trigger (RoutineControl 224) always sweeps that entire hardcoded
// range regardless of any declared RequestDownload window (~0x59b4), so a
// client-declared carrier address in
// [kUserspaceStart, kUserspaceStart+kTopRegionLength) is what actually
// reaches the otherwise-unwritable kTopRegionStart-kTopRegionEnd range.
// See docs/superpowers/specs/2026-07-11-z37a-top128k-can-reflash-design.md
// in the parent claude-hobby project. erase_redirect32170.S additionally
// bounds-checks the incoming address (only redirects addresses below
// kUserspaceStart+kTopRegionLength; everything else no-ops) since the
// erase-trigger's hardcoded sweep would otherwise walk past the physical
// 512KB flash boundary. Built from
// mmc-patches/m32r/47110032/reflash/{erase,write}_redirect32170.S.
extern const std::array<bytes::Byte, kEraseRoutineSize> kEraseRedirectRoutine;
extern const std::array<bytes::Byte, kWriteRoutineSize> kWriteRedirectRoutine;

// Single-erase 512 KiB helpers. The erase sweep calls kEraseCombinedRoutine
// once per userspace block; the first two calls also erase the two top blocks.
// kWriteTopRoutine programs logical [0x8000,0x28000) at +0x58000 and points the
// bootloader's own read-back and block sum at that physical address, so no
// carrier copy is needed. Both match the stock slot sizes and checksums, which
// the bootloader requires. Built from
// mmc-patches/m32r/47110032/reflash/{erase_combined,write_top}32170.S.
extern const std::array<bytes::Byte, kEraseRoutineSize> kEraseCombinedRoutine;
extern const std::array<bytes::Byte, kWriteRoutineSize> kWriteTopRoutine;

// sk = (pk * 135 + 1542) mod 65536. Mitsubishi-specific; ported from
// ObdSessionInitCommandSequence::messageCallbackCustomAction in
// externals/livemonitor/obdengine.cpp. Different from (and not compatible
// with) the table-based algorithms used by the Subaru-targeted modules in
// this codebase.
std::uint16_t SeedKeyWord(std::uint16_t seed_word);

// Applies seedKeyWord() to both 16-bit halves of a 4-byte seed (big-endian
// in, big-endian out): seed = [pk1_hi, pk1_lo, pk2_hi, pk2_lo].
std::array<bytes::Byte, 4> SeedKey(bytes::ByteView seed);

// 16-bit running sum of every raw byte, with natural wraparound. Matches
// get_crc() in externals/livemonitor/obdengine.cpp — not a real CRC.
std::uint16_t Checksum(bytes::ByteView data);

// SID 0x34: [SID][start>>16][start>>8][start][0x00][size>>16][size>>8][size].
std::array<bytes::Byte, 8> BuildRequestDownload(std::uint32_t start, std::uint32_t size);

// True for a request that erases or writes flash: RequestReflash, RequestDownload,
// TransferData, or RoutineControl 224 (erase). Callers that gate raw PDU entry
// against the named destructive commands share this one definition, so a service
// added here closes every such gate at once.
bool IsDestructiveRequest(bytes::ByteView pdu);

// SID 0x36, chunked at kTransferChunkSize bytes per frame: [SID][up to 256 payload bytes].
std::vector<bytes::Bytes> BuildTransferDataFrames(bytes::ByteView payload);

// SID 0x31/225: [SID][225][selector]. selector = 2 if targetStart < 0x800000
// ("flash"), else 1 ("memory") — matches obdengine.cpp's "flash/memory fun".
std::array<bytes::Byte, 3> BuildRoutineCheckCrc(std::uint32_t target_start);

// SID 0x31/225 selector 1 after a flash block: compares the block sum only.
// Selector 2 also requires both userspace guard words, so it fails while
// userspace is erased (colt_commented.S 0x5b08).
std::array<bytes::Byte, 3> BuildRoutineCheckBlockSum();

// SID 0x31/224, bare 2 bytes, no selector byte. Source comment: "causes reflash".
std::array<bytes::Byte, 2> BuildRoutineErase();

// SID 0x3B, 12-byte payload ported verbatim from
// externals/livemonitor/obdsessionwidget.cpp:180-181. KNOWN RISK: the
// original author's comment on this exact payload reads "caused bootloader
// lockup" during their own testing. Treat any call site as the highest-risk
// step in this protocol; never send without an explicit confirmation gate
// on a bench/spare ECU.
std::array<bytes::Byte, 12> BuildRequestReflashUnlock();

// SID 0x23: [SID][addr>>16][addr>>8][addr][len].
std::array<bytes::Byte, 5> BuildReadMemoryByAddress(std::uint32_t addr, bytes::Byte len);

// SID 0x10: [SID][sessionId].
std::array<bytes::Byte, 2> BuildDiagnosticSession(bytes::Byte session_id);

// SID 0x27/5 (seed request): [SID][0x05].
std::array<bytes::Byte, 2> BuildSecurityAccessSeedRequest();

// SID 0x27/6 (key answer): [SID][0x06][4-byte key].
std::array<bytes::Byte, 6> BuildSecurityAccessKey(bytes::ByteView key);

} // namespace mitsu_colt_can
