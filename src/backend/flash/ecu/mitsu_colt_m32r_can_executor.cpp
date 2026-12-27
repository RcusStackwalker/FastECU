#include "src/backend/flash/ecu/mitsu_colt_m32r_can_executor.h"

#include <algorithm>
#include <cstdint>
#include <format>
#include <utility>

#include "src/algorithms/protocol/colt/mitsu_colt_can_protocol.h"
#include "src/algorithms/protocol/colt/mitsu_colt_can_vendor_ext_protocol.h"
#include "src/algorithms/protocol/bytes.h"
#include "src/algorithms/protocol/bytes_compose.h"
#include "src/algorithms/protocol/uds/uds_response.h"
#include "src/backend/flash/can_flash_uds_channel.h"
#include "src/backend/flash/ecu/flash_phase_progress.h"
#include "src/backend/flash/ecu/mitsu_colt_m32r_can_plan.h"
#include "src/backend/flash/ecu/uds_client_exchange_common.h"
#include "src/backend/protocol/uds/uds_client.h"

// Every exchange below cites the line of
// src/platform/desktop/common/flash/legacy/ecu/flash_ecu_mitsu_m32r_can_operation.cpp
// it was transcribed from. The legacy class calls the qt_colt.h "*Frame"
// shims (buildDiagnosticSessionFrame, buildChallengeSeedRequestFrame,
// keyToBytes, ...); those are QByteArray wrappers that delegate to the
// portable MitsuColtCan / MitsuColtCanVendorExt builders used here, so the
// bytes on the wire are identical.
namespace fastecu::flash
{
namespace
{
using namespace std::chrono_literals;

constexpr uds::ExchangePolicy kRoutineExchangePolicy{.read_timeout = 500ms};
constexpr uds::ExchangePolicy kSlowExchangePolicy{.read_timeout = 3000ms};
// The bootloader sends one responsePending and then stays silent for the whole
// erase sweep, so the wait after it has to outlast every block.
constexpr uds::ExchangePolicy kEraseExchangePolicy{.read_timeout = 3000ms, .pending_timeout = 20000ms};

// The two SecurityAccess levels this family uses, echoed back in the
// subfunction byte of each reply. Spelled as the bare 5 and 6 at the legacy
// comparison sites and by buildSecurityAccessSeedRequest /
// buildSecurityAccessKey.
constexpr bytes::Byte kSecurityAccessSeedLevel = 0x05;
constexpr bytes::Byte kSecurityAccessKeyLevel = 0x06;

// Every exchange goes through UdsClient over CanFlashUdsChannel, so the
// frames seen here start at the service id: the 4-byte CAN reply id is added
// and stripped by the channel, the positive-response echo is checked by the
// client, and NRC 0x78 is absorbed there too. What is left at each site below
// is the family-specific content check.
struct Ctx
{
    const ICancellationToken& cancellation;
    IEventSink& events;
    uds::UdsClient& uds;
};

// The plain FatalRequest every exchange below repeats when a matching SID
// echo is all it needs (RequestDownload, TransferData, the reflash unlock
// request, each ReadMemoryByAddress chunk): unlike FatalQuery below there is
// no expected_prefix to check, just ReportExchangeFailure's
// rejection-vs-cancellation wrapping on failure. `operation` drives both
// halves of that wrapping -- "{operation} rejected: " on an ECU rejection,
// "during {operation}" on a cancellation. Built the same way as FatalQuery
// -- a fresh UdsExchangeContext per call, since this family has no single
// fixed policy either.
Result<bytes::Bytes> FatalRequest(Ctx& ctx, bytes::ByteView pdu, const uds::ExchangePolicy& policy,
                                  std::string_view operation)
{
    return ::fastecu::flash::FatalRequest(UdsExchangeContext{ctx.uds, policy, ctx.cancellation, ctx.events}, pdu,
                                          std::format("{} rejected: ", operation), operation);
}

// The FatalRequest + expected-response-prefix check every exchange in
// connect_bootloader below repeats. Unlike the other three
// UdsExchangeContext-based CAN families, this one has no single fixed
// exchange policy or rejection prefix -- the vendor challenge block above
// uses its own prefixes per exchange, and erase/write (not shown here) use
// kSlowExchangePolicy -- so `policy` is built into a fresh UdsExchangeContext
// per call instead of a shared one, and rejection_prefix stays an explicit
// parameter. See uds_client_exchange_common.h's FatalQuery for what
// expected_prefix, subject, and min_payload_size mean.
Result<bytes::Bytes> FatalQuery(Ctx& ctx, bytes::ByteView pdu, bytes::ByteView expected_prefix,
                                const uds::ExchangePolicy& policy, std::string_view rejection_prefix,
                                std::string_view subject, std::optional<std::size_t> min_payload_size = std::nullopt)
{
    return ::fastecu::flash::FatalQuery(UdsExchangeContext{ctx.uds, policy, ctx.cancellation, ctx.events}, pdu,
                                        expected_prefix, rejection_prefix, subject, min_payload_size);
}

// The third-party challenge that gates the bootload session on ROMs carrying
// the vendor extension.
Status PassVendorChallenge(Ctx& ctx)
{
    using namespace mitsu_colt_can;

    LogInfo(ctx, "Starting basic diagnostic session for vendor authorization...");
    Result<bytes::Bytes> received =
        FatalQuery(ctx, BuildDiagnosticSession(kSessionBasic), bytes::Bytes{kSessionBasic}, kRoutineExchangePolicy,
                   "Wrong response from ECU: ", "basic diagnostic session");
    if (!received.has_value())
    {
        return std::unexpected(received.error());
    }
    LogInfo(ctx, "Basic diagnostic session ok");

    // The reply must carry the two selector bytes plus a 4-byte seed after
    // them (legacy "length > 10" on the enveloped frame).
    LogInfo(ctx, "Requesting vendor extension challenge seed...");
    received = FatalQuery(ctx, mitsu_colt_can_vendor_ext::BuildChallengeSeedRequest(),
                          bytes::Bytes{mitsu_colt_can_vendor_ext::kVendorChallengeSelector,
                                       mitsu_colt_can_vendor_ext::kVendorChallengeSeedSubfunction},
                          kRoutineExchangePolicy,
                          "Wrong vendor challenge response from ECU: ", "vendor challenge seed request", 6);
    if (!received.has_value())
    {
        return std::unexpected(received.error());
    }

    // Received.mid(7, 4) on the enveloped frame.
    const bytes::ByteView seed_bytes = uds::Payload(*received).subspan(2, 4);
    LogInfo(ctx, std::format("Received vendor seed: {}", bytes::ToHex(seed_bytes)));

    const std::uint32_t vendor_key =
        mitsu_colt_can_vendor_ext::ChallengeInverseTransform(mitsu_colt_can_vendor_ext::BytesToSeed(seed_bytes));
    const auto key_bytes = mitsu_colt_can_vendor_ext::KeyBytes(vendor_key);
    LogInfo(ctx, std::format("Calculated vendor key: {}", bytes::ToHex(key_bytes)));

    // Echoing the selector is not acceptance: only kVendorChallengeAccepted
    // grants the transition, so this stays a content check of its own.
    LogInfo(ctx, "Sending vendor key to ECU...");
    received = FatalQuery(ctx, mitsu_colt_can_vendor_ext::BuildChallengeKey(vendor_key),
                          bytes::Bytes{mitsu_colt_can_vendor_ext::kVendorChallengeSelector,
                                       mitsu_colt_can_vendor_ext::kVendorChallengeAccepted},
                          kRoutineExchangePolicy, "Vendor challenge key rejected: ", "vendor challenge key");
    if (!received.has_value())
    {
        return std::unexpected(received.error());
    }
    LogInfo(ctx, "Vendor challenge accepted");
    return {};
}

// The legacy `is_serial_port_open()` guard has no equivalent: execute() below
// opens the transport through the port and propagates that Status, so an
// unopened bus fails earlier and with a typed error instead of the legacy
// "ERROR: Serial port is not open." log line.
Status ConnectBootloader(Ctx& ctx, const MitsuColtM32rCanPlan& family)
{
    using namespace mitsu_colt_can;

    if (family.use_vendor_challenge)
    {
        if (const Status passed = PassVendorChallenge(ctx); !passed.has_value())
        {
            // The challenge is answered by code in the ROM's userspace, so an
            // ECU left in its bootloader by an interrupted write cannot pass it.
            if (passed.error().kind != ErrorKind::kCancelled)
            {
                LogError(ctx, "If an earlier write was interrupted, retry with the factory-security protocol of the "
                              "same capacity");
            }
            return passed;
        }
    }

    // Vendor-extension plans enter the basic session above only long enough
    // to authorize the transition. All reads and writes then enter the
    // bootload session and complete factory SecurityAccess.
    LogInfo(ctx, "Starting diagnostic session...");
    Result<bytes::Bytes> received =
        FatalQuery(ctx, BuildDiagnosticSession(family.session_id), bytes::Bytes{family.session_id},
                   kRoutineExchangePolicy, "Wrong response from ECU: ", "diagnostic session");
    if (!received.has_value())
    {
        return std::unexpected(received.error());
    }
    LogInfo(ctx, "Diagnostic session ok");

    // Only the bootload session needs factory security access.
    if (family.session_id != kSessionBootload)
    {
        return {};
    }

    // The seed level byte plus the 4 seed bytes behind it (legacy "length > 9"
    // on the enveloped frame).
    LogInfo(ctx, "Requesting security seed...");
    received = FatalQuery(ctx, BuildSecurityAccessSeedRequest(), bytes::Bytes{kSecurityAccessSeedLevel},
                          kRoutineExchangePolicy, "Wrong response from ECU: ", "security access seed request", 5);
    if (!received.has_value())
    {
        return std::unexpected(received.error());
    }

    // Received.mid(6, 4) on the enveloped frame.
    const bytes::ByteView seed = uds::Payload(*received).subspan(1, 4);
    LogInfo(ctx, std::format("Received seed: {}", bytes::ToHex(seed)));

    const auto key = SeedKey(seed);
    LogInfo(ctx, std::format("Calculated seed key: {}", bytes::ToHex(key)));

    LogInfo(ctx, "Sending seed key to ECU...");
    received = FatalQuery(ctx, BuildSecurityAccessKey(key), bytes::Bytes{kSecurityAccessKeyLevel},
                          kRoutineExchangePolicy, "Wrong response from ECU: ", "security access key");
    if (!received.has_value())
    {
        return std::unexpected(received.error());
    }
    LogInfo(ctx, "Security access ok");

    return {};
}

// One ReadMemoryByAddress round trip: sends the request for `chunk_len`
// bytes at `addr` and returns the reply's leading `chunk_len` payload
// bytes, or a typed error. Shared by read_flash_range (which accumulates
// every chunk into one buffer) and flash_range_matches (which only needs to
// inspect each chunk before deciding whether to ask for the next).
Result<bytes::Bytes> ReadOneChunk(Ctx& ctx, std::uint32_t addr, bytes::Byte chunk_len)
{
    using namespace mitsu_colt_can;

    Result<bytes::Bytes> received = FatalRequest(ctx, BuildReadMemoryByAddress(addr, chunk_len), kRoutineExchangePolicy,
                                                 std::format("the flash read at 0x{:x}", addr));
    if (!received.has_value())
    {
        return std::unexpected(received.error());
    }
    // The reply must carry the whole chunk it was asked for. A short one is
    // refused rather than padded -- silently accepting it would leave a hole in
    // the image the verify pass then blames on the flash write.
    const bytes::ByteView payload = uds::Payload(*received);
    if (payload.size() < chunk_len)
    {
        LogError(ctx, std::format("Wrong response from ECU at 0x{:x}: expected {} payload "
                                  "bytes, got {}",
                                  addr, static_cast<unsigned>(chunk_len), payload.size()));
        return Fail(ErrorKind::kBadResponse, "read chunk rejected");
    }

    // Received.mid(5, chunkLen) on the enveloped frame.
    return bytes::Bytes(payload.begin(), payload.begin() + chunk_len);
}

// Progress is reported as (bytes done, bytes total) rather than the legacy
// integer percentage; the dialog converts. This preserves the emission points
// exactly -- one per chunk, after the chunk is appended.
Result<bytes::Bytes> ReadFlashRange(Ctx& ctx, std::uint32_t start_addr, std::uint32_t length,
                                    PhaseReporter *progress = nullptr)
{
    using namespace mitsu_colt_can;

    bytes::Bytes data;
    data.reserve(length);
    const std::uint32_t end_addr = start_addr + length;

    for (std::uint32_t addr = start_addr; addr < end_addr;)
    {
        const std::uint32_t remaining = end_addr - addr;
        const auto chunk_len =
            static_cast<bytes::Byte>(remaining < kFlashReadBlockSize ? remaining : kFlashReadBlockSize);

        Result<bytes::Bytes> chunk = ReadOneChunk(ctx, addr, chunk_len);
        if (!chunk.has_value())
        {
            return std::unexpected(chunk.error());
        }

        data.insert(data.end(), chunk->begin(), chunk->end());
        addr += chunk_len;

        if (progress != nullptr)
        {
            progress->Update(static_cast<int>(addr - start_addr));
        }
    }

    return data;
}

// Compares `wanted.size()` bytes of ECU flash from `start_addr` against
// `wanted` chunk by chunk, stopping at the first mismatch instead of reading
// the whole range first and comparing after: the 128KB top region at
// kFlashReadBlockSize chunks is ~680 round trips, and a real edit is usually
// confined to part of the range, so this saves most of that whenever a
// top-region write actually turns out to be needed.
Result<bool> FlashRangeMatches(Ctx& ctx, std::uint32_t start_addr, bytes::ByteView wanted)
{
    using namespace mitsu_colt_can;

    const std::uint32_t length = static_cast<std::uint32_t>(wanted.size());
    const std::uint32_t end_addr = start_addr + length;
    for (std::uint32_t addr = start_addr; addr < end_addr;)
    {
        const std::uint32_t remaining = end_addr - addr;
        const auto chunk_len =
            static_cast<bytes::Byte>(remaining < kFlashReadBlockSize ? remaining : kFlashReadBlockSize);

        Result<bytes::Bytes> chunk = ReadOneChunk(ctx, addr, chunk_len);
        if (!chunk.has_value())
        {
            return std::unexpected(chunk.error());
        }

        if (const std::uint32_t offset = addr - start_addr;
            !std::ranges::equal(*chunk, wanted.subspan(offset, chunk_len)))
        {
            return false;
        }

        addr += chunk_len;
    }

    return true;
}

// What RoutineControl 225 checks once a block is in flash.
enum class CommitCheck
{
    // The block sum and, for flash, both userspace guard words.
    kFull,
    // The block sum only. The guard words are erased until userspace is
    // written, so the top region has to be committed this way.
    kSumOnly,
};

// `progress`, when given, advances from `progress_base` as payload is accepted;
// completing the phase is the caller's business.
Status UploadAndCommit(Ctx& ctx, std::uint32_t start, bytes::ByteView data, CommitCheck check = CommitCheck::kFull,
                       PhaseReporter *progress = nullptr, std::uint32_t progress_base = 0)
{
    using namespace mitsu_colt_can;

    Result<bytes::Bytes> received =
        FatalRequest(ctx, BuildRequestDownload(start, static_cast<std::uint32_t>(data.size())), kRoutineExchangePolicy,
                     std::format("RequestDownload to 0x{:x}", start));
    if (!received.has_value())
    {
        return std::unexpected(received.error());
    }

    std::uint32_t payload_done = 0;
    for (const bytes::Bytes& chunk : BuildTransferDataFrames(data))
    {
        received = FatalRequest(ctx, chunk, kRoutineExchangePolicy, std::format("TransferData to 0x{:x}", start));
        if (!received.has_value())
        {
            return std::unexpected(received.error());
        }
        payload_done += static_cast<std::uint32_t>(chunk.size() - 1);
        if (progress != nullptr)
        {
            progress->Update(static_cast<int>(progress_base + payload_done));
        }
    }

    received = FatalRequest(ctx, BuildRequestDownload(kCrcTransferAddress, kCrcTransferSize), kRoutineExchangePolicy,
                            "RequestDownload for the checksum");
    if (!received.has_value())
    {
        return std::unexpected(received.error());
    }

    // Big-endian 16-bit running sum, always exactly one TransferData frame
    // (kCrcTransferSize is 2, well under kTransferChunkSize).
    const std::uint16_t crc = Checksum(data);
    received = FatalRequest(ctx, BuildTransferDataFrames(bytes::ComposeBe(crc)).front(), kRoutineExchangePolicy,
                            "TransferData for the checksum");
    if (!received.has_value())
    {
        return std::unexpected(received.error());
    }

    // The CRC check gets the extra-long timeout. A matching SID echo alone
    // would not mean the CRC matched: RoutineControl 225's reply carries a
    // status byte after the routine-id echo (colt_commented.S ~0x5aa0-0x5ad4),
    // 0 only when can_flasher_current_block_calculated_crc equals the reference
    // CRC. FatalQuery's expected_prefix pins both bytes at once, so a reported
    // mismatch is rejected the same generic way as a malformed reply -- see the
    // vendor challenge key rejection above for the identical pattern and its
    // "not the legacy text" rationale.
    const auto crc_check = check == CommitCheck::kSumOnly ? BuildRoutineCheckBlockSum() : BuildRoutineCheckCrc(start);
    received = FatalQuery(ctx, crc_check, bytes::Bytes{kRoutineCheckCrc, 0x00}, kSlowExchangePolicy,
                          std::format("RoutineControl CRC check for 0x{:x} rejected: ", start),
                          std::format("CRC check for 0x{:x}", start));
    if (!received.has_value())
    {
        return std::unexpected(received.error());
    }

    return {};
}

Status UnlockAndErase(Ctx& ctx)
{
    using namespace mitsu_colt_can;

    Result<bytes::Bytes> received =
        FatalRequest(ctx, BuildRequestReflashUnlock(), kSlowExchangePolicy, "the reflash unlock request");
    if (!received.has_value())
    {
        return std::unexpected(received.error());
    }

    // A matching SID echo alone would not mean the erase happened:
    // RoutineControl 224's reply carries a status byte after the routine-id
    // echo (colt_commented.S ~0x59c8-0x5a38), and the bootloader reports
    // flasher_try_erase_range_call() failing via a positive reply with a
    // nonzero status instead of an NRC. FatalQuery's expected_prefix pins
    // both bytes at once, so that failure is rejected the same generic way
    // as a malformed reply -- see the vendor challenge key rejection in
    // connect_bootloader for the identical pattern.
    received = FatalQuery(ctx, BuildRoutineErase(), bytes::Bytes{kRoutineErase, 0x00}, kEraseExchangePolicy,
                          "Erase trigger rejected: ", "erase trigger");
    if (!received.has_value())
    {
        return std::unexpected(received.error());
    }

    return {};
}

// The portable replacement for the legacy mid-operation confirm() gates. A
// dialog-free executor cannot block for a human answer, so each gate became a
// ConfirmationSpec the desktop dialog answers BEFORE execute() runs: presence
// in plan.confirmations() means granted, absence means the operator declined or
// was never asked. Checked rather than assumed -- ValidateAndBuild does not
// require these specs, so a hand-built plan could otherwise reach the erase
// trigger ungated.
bool ConfirmationGranted(const FlashPlan& plan, ConfirmationSpec::Id id)
{
    return std::ranges::any_of(plan.Confirmations(), [id](const ConfirmationSpec& spec) { return spec.id == id; });
}

Status UploadRoutine(Ctx& ctx, std::string_view name, std::uint32_t ram_address, bytes::ByteView routine)
{
    LogInfo(ctx, std::format("Uploading {} routine to RAM 0x{:x}...", name, ram_address));
    if (const Status uploaded = UploadAndCommit(ctx, ram_address, routine); !uploaded.has_value())
    {
        LogError(ctx, std::format("Uploading the {} routine failed", name));
        return uploaded;
    }
    return {};
}

// Writes the top 128 KiB with kWriteTopRoutine already in RAM, then puts the
// stock write routine back for userspace. The address on the wire is
// kUserspaceStart because the bootloader accepts nothing at or above
// kTopRegionStart; the routine redirects it and points the bootloader's
// read-back at the same place, so every page is verified where it landed.
Status WriteTopRegion(Ctx& ctx, bytes::ByteView top, PhaseReporter& progress)
{
    using namespace mitsu_colt_can;

    LogInfo(ctx, std::format("Writing top 128KB 0x{:x}-0x{:x}...", kTopRegionStart, kTopRegionEnd));
    if (const Status written = UploadAndCommit(ctx, kUserspaceStart, top, CommitCheck::kSumOnly, &progress);
        !written.has_value())
    {
        LogError(ctx, "Top 128KB write failed");
        return written;
    }
    LogInfo(ctx, "Top 128KB written");
    return UploadRoutine(ctx, "write", kWriteRoutineRamAddr, kWritePageRoutine);
}

// The image's top 128 KiB if the ECU holds something else there, or an empty
// view if it already matches and can be left alone.
Result<bytes::ByteView> ChangedTopRegion(Ctx& ctx, bytes::ByteView rom, PhaseSequence& phases)
{
    using namespace mitsu_colt_can;

    PhaseReporter compare = phases.Start("Compare top region", 1);
    LogInfo(ctx, std::format("Checking top 128KB (0x{:x}-0x{:x})...", kTopRegionStart, kTopRegionEnd));
    const bytes::ByteView wanted = rom.subspan(kTopRegionStart, kTopRegionLength);
    const Result<bool> matches = FlashRangeMatches(ctx, kTopRegionStart, wanted);
    if (!matches.has_value())
    {
        return std::unexpected(matches.error());
    }
    LogInfo(ctx, *matches ? "Top 128KB already matches, leaving it alone"
                          : "Top 128KB differs, it will be erased and written");
    compare.Complete();
    return *matches ? bytes::ByteView{} : wanted;
}

// Uploads the erase and write routines. `with_top` picks the pair that also
// covers the top region in the same erase trigger as userspace.
Status UploadFlashRoutines(Ctx& ctx, bool with_top, PhaseSequence& phases)
{
    using namespace mitsu_colt_can;

    PhaseReporter prepare = phases.Start("Prepare flash", 2);
    if (const Status uploaded =
            UploadRoutine(ctx, "erase", kEraseRoutineRamAddr, with_top ? kEraseCombinedRoutine : kErasePageRoutine);
        !uploaded.has_value())
    {
        return uploaded;
    }
    prepare.Update(1);
    if (const Status uploaded =
            UploadRoutine(ctx, "write", kWriteRoutineRamAddr, with_top ? kWriteTopRoutine : kWritePageRoutine);
        !uploaded.has_value())
    {
        return uploaded;
    }
    prepare.Complete();
    return {};
}

Status WriteMem(Ctx& ctx, const FlashPlan& plan, bytes::ByteView rom, PhaseSequence& phases)
{
    using namespace mitsu_colt_can;

    const std::uint32_t writable_end = plan.TransferRegion().start + plan.TransferRegion().length;
    const bool includes_top_region = writable_end == kFullRomSize;
    const std::uint32_t page_write_end = includes_top_region ? kTopRegionStart : writable_end;

    // Empty unless this protocol reaches the top region and it differs.
    bytes::ByteView top;
    if (includes_top_region)
    {
        const Result<bytes::ByteView> changed = ChangedTopRegion(ctx, rom, phases);
        if (!changed.has_value())
        {
            return std::unexpected(changed.error());
        }
        top = *changed;
    }

    if (const Status prepared = UploadFlashRoutines(ctx, !top.empty(), phases); !prepared.has_value())
    {
        return prepared;
    }

    PhaseReporter erase = phases.Start("Erase flash", 1);

    // --- HIGH RISK STEP --- The 12-byte ServiceRequestReflash(0x3B) payload
    // UnlockAndErase sends below is carried over verbatim from
    // externals/livemonitor/obdsessionwidget.cpp:180-181, where the original
    // author's own comment reads "caused bootloader lockup" during their
    // testing. Only attempt this on a bench/spare ECU with a recovery path
    // available (see this project's boot-talk utility for bricked-ECU
    // recovery). Legacy gated it behind a QMessageBox; the portable gate is the
    // plan's EraseTrigger confirmation.
    if (!ConfirmationGranted(plan, ConfirmationSpec::Id::kEraseTrigger))
    {
        LogInfo(ctx, "Erase trigger canceled by user");
        return Fail(ErrorKind::kCancelled, "erase trigger was not confirmed");
    }
    if (const Status erased = UnlockAndErase(ctx); !erased.has_value())
    {
        return erased;
    }
    LogInfo(ctx, "Flash erased");
    erase.Complete();

    const bytes::ByteView userspace = rom.subspan(kUserspaceStart, page_write_end - kUserspaceStart);
    PhaseReporter write = phases.Start("Write flash", static_cast<int>(top.size() + userspace.size()) + 1);

    // The top region goes first: the high guard word, last in userspace, is
    // what lets the ECU leave its bootloader, so an interrupted write stays
    // recoverable.
    if (!top.empty())
    {
        if (const Status written = WriteTopRegion(ctx, top, write); !written.has_value())
        {
            return written;
        }
    }

    LogInfo(ctx, std::format("Writing ROM userspace 0x{:x}-0x{:x}...", kUserspaceStart, page_write_end));
    if (const Status written = UploadAndCommit(ctx, kUserspaceStart, userspace, CommitCheck::kFull, &write,
                                               static_cast<std::uint32_t>(top.size()));
        !written.has_value())
    {
        LogError(ctx, "ROM userspace write failed");
        return written;
    }
    write.Complete();
    LogInfo(ctx, "Userspace flash written");

    PhaseReporter verify = phases.Start("Verify userspace", static_cast<int>(userspace.size()) + 1);
    Result<bytes::Bytes> verify_userspace =
        ReadFlashRange(ctx, kUserspaceStart, page_write_end - kUserspaceStart, &verify);
    if (!verify_userspace.has_value())
    {
        return std::unexpected(verify_userspace.error());
    }
    if (!std::ranges::equal(*verify_userspace, userspace))
    {
        LogError(ctx, "Userspace verify failed after write");
        return Fail(ErrorKind::kBadResponse, "userspace verify mismatch");
    }
    LogInfo(ctx, "Userspace flash verified");
    verify.Complete();

    return {};
}

} // namespace

Result<Iso15765Config> MitsuColtM32rCanExecutor::Setup(const MitsuColtM32rCanPlan& family) const
{
    // ConfigureIso15765Can(serial, "500000", 0x7E0, 0x7E8). Transport lifetime
    // is owned by the caller; see ADR 0015.
    return Iso15765ConfigFrom(family);
}

Result<FlashExecutionResult> MitsuColtM32rCanExecutor::Run(const MitsuColtM32rCanPlan& family, const FlashPlan& plan,
                                                           ICanFlashTransport& transport, IClock& clock,
                                                           const ICancellationToken& cancellation, IEventSink& events)
{
    const std::uint32_t rom_end = plan.TransferRegion().start + plan.TransferRegion().length;
    const bool read = plan.Operation() == FlashOperation::kRead;
    PhaseSequence phases(events, read ? 2 : (rom_end == mitsu_colt_can::kFullRomSize ? 6 : 5));
    PhaseReporter connect = phases.Start(read ? "Connect to ECU" : "Connect", 1);

    // The channel owns the 4-byte CAN id envelope and the client owns the
    // exchange; both are stack-scoped here so they outlive every phase below.
    CanFlashUdsChannel channel(transport, family.request_id, family.response_id);
    uds::UdsClient uds_client(channel, clock, events);
    Ctx ctx{cancellation, events, uds_client};

    LogInfo(ctx, "Connecting to Mitsubishi Colt CZT M32R CAN bootloader, please wait...");
    if (const Status connected = ConnectBootloader(ctx, family); !connected.has_value())
    {
        return std::unexpected(connected.error());
    }
    connect.Complete();

    if (plan.Operation() == FlashOperation::kRead)
    {
        // The protocol plan supplies a zero-based, capacity-sized range; the
        // chunk loop itself remains generic.
        events.Notice("Reading ROM, please wait...");
        LogInfo(ctx, "Reading ROM from ECU using CAN");
        LogInfo(ctx, "Start reading ROM, please wait...");

        PhaseReporter read_phase = phases.Start("Read ROM", static_cast<int>(plan.TransferRegion().length));
        Result<bytes::Bytes> rom =
            ReadFlashRange(ctx, plan.TransferRegion().start, plan.TransferRegion().length, &read_phase);
        if (!rom.has_value())
        {
            return std::unexpected(rom.error());
        }
        read_phase.Complete();
        LogInfo(ctx, "ROM read complete");
        // Legacy's trailing progressChanged(100) is not reproduced: the final
        // chunk's own emission (read_flash_range above) already reports done ==
        // total, so repeating it would only duplicate the last progress pair.
        return FlashExecutionResult{
            .operation = FlashOperation::kRead,
            .read_bytes = std::move(*rom),
        };
    }

    // Legacy execute() dispatched on cmd_type "read"/"write" and silently
    // reported success for anything else. TestWrite is refused by
    // BuildMitsuColtM32rCanPlan; the guard is repeated here so a plan
    // built another way cannot turn a dry run into a real erase and write.
    if (plan.Operation() != FlashOperation::kWrite)
    {
        return Fail(ErrorKind::kUnsupported, "test_write is not supported by the Mitsu Colt M32R CAN family");
    }

    events.Notice("Writing ROM, please wait...");
    LogInfo(ctx, "Writing ROM to ECU using CAN");
    // ValidateAndBuild guarantees a Write plan carries an image; write_mem
    // re-checks its length, as the legacy write_mem did.
    if (const Status written = WriteMem(ctx, plan, plan.ImageOrEmpty(), phases); !written.has_value())
    {
        return std::unexpected(written.error());
    }
    return FlashExecutionResult{
        .operation = plan.Operation(),
        .read_bytes = std::nullopt,
    };
}

} // namespace fastecu::flash
