#include "apps/bench/bench_commands.h"

#include <algorithm>
#include <cstdint>
#include <format>

#include "src/algorithms/protocol/bytes_compose.h"
#include "src/algorithms/protocol/colt/mitsu_colt_can_protocol.h"
#include "src/algorithms/protocol/uds/uds_response.h"

namespace fastecu::bench
{
namespace
{
using namespace std::chrono_literals;

constexpr uds::ExchangePolicy kRoutinePolicy{.read_timeout = 500ms};
constexpr uds::ExchangePolicy kSlowPolicy{.read_timeout = 3000ms};
// The bootloader sends one responsePending and then stays silent for the whole
// erase sweep, so the wait after it has to outlast every block.
constexpr uds::ExchangePolicy kErasePolicy{.read_timeout = 3000ms, .pending_timeout = 20000ms};
constexpr std::uint64_t kMaxWireU24 = 0xFFFFFF;

Status ValidateWireRange(std::uint32_t address, std::uint64_t length, std::string_view subject)
{
    if (length == 0)
    {
        return Fail(ErrorKind::kInvalidConfig, std::format("{} length must not be zero", subject));
    }
    if (address > kMaxWireU24)
    {
        return Fail(ErrorKind::kInvalidConfig,
                    std::format("{} address 0x{:x} does not fit the 24-bit wire field", subject, address));
    }
    if (length > kMaxWireU24)
    {
        return Fail(ErrorKind::kInvalidConfig,
                    std::format("{} length {} does not fit the 24-bit wire field", subject, length));
    }
    if (const std::uint64_t last = static_cast<std::uint64_t>(address) + length - 1; last > kMaxWireU24)
    {
        return Fail(ErrorKind::kInvalidConfig,
                    std::format("{} range 0x{:x}..0x{:x} exceeds the 24-bit address space", subject, address, last));
    }
    return {};
}

Result<bytes::Bytes> Exchange(BenchContext& context, CommandOutcome& outcome, bytes::ByteView pdu,
                              const uds::ExchangePolicy& policy)
{
    Result<bytes::Bytes> result = context.session.Exchange(pdu, policy);
    AppendTraffic(outcome, context.session.LastTraffic());
    return result;
}

Result<bytes::Bytes> ExchangeRaw(BenchContext& context, CommandOutcome& outcome, bytes::ByteView pdu, int timeout_ms)
{
    Result<bytes::Bytes> result = context.session.ExchangeRaw(pdu, timeout_ms);
    AppendTraffic(outcome, context.session.LastTraffic());
    return result;
}

Status Connect(BenchContext& context, CommandOutcome& outcome)
{
    Status result = context.session.Connect();
    AppendTraffic(outcome, context.session.LastTraffic());
    return result;
}

// Shared by Read and Dump: chunks [addr, addr+len) at
// mitsu_colt_can::kFlashReadBlockSize, filling outcome.data/note and traffic. A reply
// shorter than the requested chunk is rejected rather than padded, since a
// silently truncated read would look like a shorter-than-requested memory
// region instead of the protocol error it is.
Status ReadIntoOutcome(BenchContext& context, const PreparedStep& prepared, CommandOutcome& outcome)
{
    const std::uint32_t addr = prepared.address;
    const std::uint32_t len = prepared.length;
    // Re-checked at the wire, not re-parsed: prepare_step decoded these, but an
    // address-window guard is worth keeping at the last gate before the ECU.
    if (const Status valid = ValidateWireRange(addr, len, "read"); !valid.has_value())
    {
        return valid;
    }

    outcome.data.reserve(len);
    std::uint32_t offset = 0;
    int chunk_count = 0;
    while (offset < len)
    {
        const std::uint32_t remaining = len - offset;
        const auto chunk_len =
            static_cast<bytes::Byte>(std::min<std::uint32_t>(remaining, mitsu_colt_can::kFlashReadBlockSize));
        const auto pdu = mitsu_colt_can::BuildReadMemoryByAddress(addr + offset, chunk_len);
        const Result<bytes::Bytes> reply = Exchange(context, outcome, pdu, kRoutinePolicy);
        if (!reply.has_value())
        {
            return std::unexpected(reply.error());
        }
        const bytes::ByteView payload = uds::Payload(*reply);
        if (payload.size() < chunk_len)
        {
            return Fail(ErrorKind::kBadResponse,
                        std::format("short reply: expected {} bytes, got {}", chunk_len, payload.size()));
        }
        outcome.data.insert(outcome.data.end(), payload.begin(), payload.begin() + chunk_len);

        offset += chunk_len;
        ++chunk_count;
    }
    outcome.note = std::format("{} chunks", chunk_count);
    return {};
}

// The RAM-resident helper array plus its slot address for one named routine.
struct RoutineSlot
{
    std::string_view name;
    bytes::ByteView bytes;
    std::uint32_t ram_address;
    // Uploading this routine is what arms `erase`; see the erase prerequisite
    // chain in bench_driver.
    bool erase_helper = false;
    // The write routine counterpart; see PreparedStep::provides_write_helper.
    bool write_helper = false;
};

Result<RoutineSlot> FindRoutineSlot(std::string_view name)
{
    using namespace mitsu_colt_can;
    if (name == "erase-page")
    {
        return RoutineSlot{name, kErasePageRoutine, kEraseRoutineRamAddr, true};
    }
    if (name == "erase-combined")
    {
        return RoutineSlot{name, kEraseCombinedRoutine, kEraseRoutineRamAddr, true};
    }
    if (name == "write-page")
    {
        return RoutineSlot{name, kWritePageRoutine, kWriteRoutineRamAddr, false, true};
    }
    if (name == "write-top")
    {
        return RoutineSlot{name, kWriteTopRoutine, kWriteRoutineRamAddr, false, true};
    }
    return Fail(ErrorKind::kInvalidConfig, std::format("unknown routine: {}", name));
}

// Shared by Download and UploadRoutine: RequestDownload, every TransferData
// frame, a second RequestDownload/TransferData pair carrying the running
// checksum at kCrcTransferAddress, then a RoutineControl 225 CRC check on
// `addr`. RequestDownload and TransferData match the desktop executor's 500ms
// policy; only the final CRC check uses the 3000ms slow policy.
Status Upload(BenchContext& context, CommandOutcome& outcome, std::uint32_t addr, bytes::ByteView payload,
              bool sum_only)
{
    if (const Status valid = ValidateWireRange(addr, payload.size(), "download"); !valid.has_value())
    {
        return valid;
    }
    // RequestDownload for the block, then its TransferData frames. The payload
    // and the checksum go the same way, so they go through the same sequence.
    const auto transfer = [&](std::uint32_t at, bytes::ByteView block) -> Status
    {
        const auto request = mitsu_colt_can::BuildRequestDownload(at, static_cast<std::uint32_t>(block.size()));
        if (const Result<bytes::Bytes> reply = Exchange(context, outcome, request, kRoutinePolicy); !reply.has_value())
        {
            return std::unexpected(reply.error());
        }
        for (const bytes::Bytes& frame : mitsu_colt_can::BuildTransferDataFrames(block))
        {
            if (const Result<bytes::Bytes> reply = Exchange(context, outcome, frame, kRoutinePolicy);
                !reply.has_value())
            {
                return std::unexpected(reply.error());
            }
        }
        return {};
    };

    if (const Status sent = transfer(addr, payload); !sent.has_value())
    {
        return sent;
    }
    // kCrcTransferSize bytes by construction: checksum() is a uint16_t.
    const auto checksum_bytes = bytes::ComposeBe(mitsu_colt_can::Checksum(payload));
    if (const Status sent = transfer(mitsu_colt_can::kCrcTransferAddress, checksum_bytes); !sent.has_value())
    {
        return sent;
    }

    const auto crc_check =
        sum_only ? mitsu_colt_can::BuildRoutineCheckBlockSum() : mitsu_colt_can::BuildRoutineCheckCrc(addr);
    const Result<bytes::Bytes> crc_reply = Exchange(context, outcome, crc_check, kSlowPolicy);
    if (!crc_reply.has_value())
    {
        return std::unexpected(crc_reply.error());
    }
    if (const bytes::ByteView crc_payload = uds::Payload(*crc_reply);
        crc_payload.size() < 2 || crc_payload[0] != mitsu_colt_can::kRoutineCheckCrc || crc_payload[1] != 0)
    {
        return Fail(ErrorKind::kBadResponse, DecodeCrcReply(crc_payload));
    }
    return {};
}

// RoutineControl whose reply carries [routine-id][status]: exchange on the slow
// policy, record the decoded reply as the note, and fail on any status but 0.
// Shared by crc-check and erase, whose replies differ only in which routine id
// they echo and how the status decodes.
template <typename Decode>
Status RoutineWithStatus(BenchContext& context, CommandOutcome& outcome, bytes::ByteView pdu, bytes::Byte routine,
                         Decode decode, const uds::ExchangePolicy& policy = kSlowPolicy)
{
    const Result<bytes::Bytes> reply = Exchange(context, outcome, pdu, policy);
    if (!reply.has_value())
    {
        return std::unexpected(reply.error());
    }
    const bytes::ByteView payload = uds::Payload(*reply);
    outcome.note = decode(payload);
    if (payload.size() < 2 || payload[0] != routine || payload[1] != 0)
    {
        return Fail(ErrorKind::kBadResponse, outcome.note);
    }
    return {};
}

} // namespace

std::string RenderStep(const StepSpec& step)
{
    const CommandSpec *const spec = FindCommand(step.id);
    std::string text{spec == nullptr ? std::string_view{} : spec->name};
    for (const std::string& arg : step.args)
    {
        text += ' ';
        text += arg;
    }
    return text;
}

std::string DecodeEraseReply(bytes::ByteView payload)
{
    if (payload.size() < 2)
    {
        return "no status byte in reply";
    }
    if (payload[0] != mitsu_colt_can::kRoutineErase)
    {
        return std::format("wrong routine echo: expected 0x{:02x}, got 0x{:02x}", mitsu_colt_can::kRoutineErase,
                           payload[0]);
    }
    if (payload[1] == 0)
    {
        return "status=0x00 (erase reported success)";
    }
    // colt_commented.S writes cobd_data[2] = 1 at 0x5a28, reachable from the
    // pre-erase gate at 0x59b0 (!(fp58_f16 & 0x40) && !flash200_u8 -- the
    // erase is never attempted) and from the post-erase branch at 0x5a14
    // (flasher_try_erase_range_call returned 3). The reply carries nothing
    // that separates them, so the note says so rather than guessing.
    return std::format("status=0x{:02x} -> colt_commented.S 0x5a28, reachable from the pre-erase gate "
                       "(0x59b0) or erase-routine failure (0x5a14); ambiguous",
                       payload[1]);
}

std::string DecodeCrcReply(bytes::ByteView payload)
{
    if (payload.size() < 2)
    {
        return "no status byte in reply";
    }
    if (payload[0] != mitsu_colt_can::kRoutineCheckCrc)
    {
        return std::format("wrong routine echo: expected 0x{:02x}, got 0x{:02x}", mitsu_colt_can::kRoutineCheckCrc,
                           payload[0]);
    }
    return payload[1] == 0 ? "status=0x00 (CRC matched)" : std::format("status=0x{:02x} (CRC mismatch)", payload[1]);
}

namespace
{
// read/dump <address> <length>.
Result<PreparedStep> PrepareRange(const StepSpec& step, PreparedStep prepared)
{
    const Result<std::uint32_t> address = ParseU32(step.args[0]);
    if (!address.has_value())
    {
        return std::unexpected(address.error());
    }
    const Result<std::uint32_t> length = ParseU32(step.args[1]);
    if (!length.has_value())
    {
        return std::unexpected(length.error());
    }
    if (const Status valid = ValidateWireRange(*address, *length, "read"); !valid.has_value())
    {
        return std::unexpected(valid.error());
    }
    prepared.address = *address;
    prepared.length = *length;
    return prepared;
}

Status CheckCrcAddress(std::uint32_t address)
{
    if (address > kMaxWireU24)
    {
        return Fail(ErrorKind::kInvalidConfig,
                    std::format("CRC address 0x{:x} does not fit the 24-bit address space", address));
    }
    return {};
}

Result<PreparedStep> PrepareCrc(const StepSpec& step, PreparedStep prepared)
{
    const Result<std::uint32_t> address = ParseU32(step.args[0]);
    if (!address.has_value())
    {
        return std::unexpected(address.error());
    }
    if (const Status valid = CheckCrcAddress(*address); !valid.has_value())
    {
        return std::unexpected(valid.error());
    }
    prepared.address = *address;
    return prepared;
}

Status CheckNotDestructive(const CommandSpec& spec, bytes::ByteView pdu)
{
    if (mitsu_colt_can::IsDestructiveRequest(pdu))
    {
        return Fail(ErrorKind::kInvalidConfig, std::format("{} cannot bypass a named destructive command", spec.name));
    }
    return {};
}

Result<PreparedStep> PreparePdu(const CommandSpec& spec, const StepSpec& step, PreparedStep prepared)
{
    Result<bytes::Bytes> pdu = ParseHexBytes(step.args);
    if (!pdu.has_value())
    {
        return std::unexpected(pdu.error());
    }
    if (const Status valid = CheckNotDestructive(spec, *pdu); !valid.has_value())
    {
        return std::unexpected(valid.error());
    }
    prepared.pdu = std::move(*pdu);
    return prepared;
}

Result<PreparedStep> PrepareDownload(IBenchFiles& files, const StepSpec& step, PreparedStep prepared)
{
    if (step.args.size() == 3 && step.args[2] != "--sum-only")
    {
        return Fail(ErrorKind::kInvalidConfig, "download's extra argument must be --sum-only");
    }
    prepared.sum_only = step.args.size() == 3;
    const Result<std::uint32_t> address = ParseU32(step.args[0]);
    if (!address.has_value())
    {
        return std::unexpected(address.error());
    }
    Result<bytes::Bytes> data = files.Load(step.args[1]);
    if (!data.has_value())
    {
        return std::unexpected(data.error());
    }
    if (const Status valid = ValidateWireRange(*address, data->size(), "download"); !valid.has_value())
    {
        return std::unexpected(valid.error());
    }
    prepared.address = *address;
    prepared.upload_payload = std::move(*data);
    return prepared;
}

// upload-routine <slot> [--from <path>]. Only the built-in bytes are a known
// erase helper; a file could hold anything, so it never arms erase.
Result<PreparedStep> PrepareRoutine(IBenchFiles& files, const CommandSpec& spec, const StepSpec& step,
                                    PreparedStep prepared)
{
    const Result<RoutineSlot> slot = FindRoutineSlot(step.args[0]);
    if (!slot.has_value())
    {
        return std::unexpected(slot.error());
    }
    bytes::Bytes payload(slot->bytes.begin(), slot->bytes.end());
    const bool from_file = step.args.size() > 1;
    if (from_file)
    {
        if (step.args.size() != 3 || step.args[1] != "--from")
        {
            return Fail(ErrorKind::kInvalidConfig,
                        std::format("{}'s extra arguments must be --from <path>", spec.name));
        }
        Result<bytes::Bytes> loaded = files.Load(step.args[2]);
        if (!loaded.has_value())
        {
            return std::unexpected(loaded.error());
        }
        payload = std::move(*loaded);
    }
    if (const Status valid = ValidateWireRange(slot->ram_address, payload.size(), "download"); !valid.has_value())
    {
        return std::unexpected(valid.error());
    }
    prepared.address = slot->ram_address;
    prepared.upload_payload = std::move(payload);
    prepared.provides_erase_helper = slot->erase_helper && !from_file;
    prepared.provides_write_helper = slot->write_helper && !from_file;
    return prepared;
}

// Looks up and validates the step's command; repeated at execution so a
// StepSpec built another way cannot reach the wire ungated.
Result<const CommandSpec *> CheckedSpec(const StepSpec& step)
{
    const CommandSpec *const spec = FindCommand(step.id);
    if (spec == nullptr)
    {
        return Fail(ErrorKind::kInternal, "step has no command spec");
    }
    if (const Status valid = ValidateAgainstTable(*spec, step); !valid.has_value())
    {
        return std::unexpected(valid.error());
    }
    return spec;
}

Status ExecuteRead(BenchContext& context, const PreparedStep& prepared, CommandOutcome& outcome)
{
    if (const Status result = ReadIntoOutcome(context, prepared, outcome); !result.has_value())
    {
        return result;
    }
    if (prepared.spec.id == CommandId::kDump)
    {
        return context.files.Save(prepared.spec.args[2], outcome.data);
    }
    return {};
}

// exchange_raw bypasses SID/NRC validation entirely -- whatever comes back is
// the observation the operator asked for, not something to classify as
// success or failure by content. A genuine transport error (nothing arrived
// at all) still propagates like every other command's Result does.
Status ExecuteSend(BenchContext& context, const CommandSpec& spec, const PreparedStep& prepared,
                   CommandOutcome& outcome)
{
    // Gated at parse and prepare time as well; repeated here so no PDU
    // reaches the wire without passing the one destructive predicate.
    if (const Status valid = CheckNotDestructive(spec, prepared.pdu); !valid.has_value())
    {
        return valid;
    }
    if (const Result<bytes::Bytes> reply =
            prepared.spec.id == CommandId::kSend
                ? Exchange(context, outcome, prepared.pdu, kRoutinePolicy)
                : ExchangeRaw(context, outcome, prepared.pdu, context.options.timeout_ms);
        !reply.has_value())
    {
        return std::unexpected(reply.error());
    }
    return {};
}

Status ExecuteUpload(BenchContext& context, const PreparedStep& prepared, CommandOutcome& outcome)
{
    if (!prepared.upload_payload.has_value())
    {
        return Fail(ErrorKind::kInternal, "prepared upload has no payload");
    }
    if (const Status uploaded = Upload(context, outcome, prepared.address, *prepared.upload_payload, prepared.sum_only);
        !uploaded.has_value())
    {
        return uploaded;
    }
    outcome.note = std::format("uploaded {} {}bytes to 0x{:06x}", prepared.upload_payload->size(),
                               prepared.spec.id == CommandId::kUploadRoutine ? "routine " : "", prepared.address);
    return {};
}

Status ExecuteUnlock(BenchContext& context, CommandOutcome& outcome)
{
    const auto pdu = mitsu_colt_can::BuildRequestReflashUnlock();
    if (const Result<bytes::Bytes> reply = Exchange(context, outcome, pdu, kSlowPolicy); !reply.has_value())
    {
        return std::unexpected(reply.error());
    }
    return {};
}
} // namespace

Result<PreparedStep> PrepareStep(IBenchFiles& files, const StepSpec& step)
{
    const Result<const CommandSpec *> spec = CheckedSpec(step);
    if (!spec.has_value())
    {
        return std::unexpected(spec.error());
    }
    PreparedStep prepared{.spec = step};
    switch (step.id)
    {
    case CommandId::kRead:
    case CommandId::kDump:
        return PrepareRange(step, std::move(prepared));
    case CommandId::kCrcCheck:
        return PrepareCrc(step, std::move(prepared));
    case CommandId::kSend:
    case CommandId::kSendRaw:
        return PreparePdu(**spec, step, std::move(prepared));
    case CommandId::kDownload:
        return PrepareDownload(files, step, std::move(prepared));
    case CommandId::kUploadRoutine:
        return PrepareRoutine(files, **spec, step, std::move(prepared));
    case CommandId::kPorts:
    case CommandId::kConnect:
    case CommandId::kUnlock:
    case CommandId::kErase:
        return prepared;
    }
    return Fail(ErrorKind::kInternal, "unhandled command during validation");
}

Status ExecuteStep(BenchContext& context, const PreparedStep& prepared, CommandOutcome& outcome)
{
    const Result<const CommandSpec *> spec = CheckedSpec(prepared.spec);
    if (!spec.has_value())
    {
        return std::unexpected(spec.error());
    }
    switch (prepared.spec.id)
    {
    case CommandId::kRead:
    case CommandId::kDump:
        return ExecuteRead(context, prepared, outcome);
    case CommandId::kCrcCheck:
        // Re-checked at the wire, not re-parsed: prepare_step decoded the
        // address, but an address-window guard belongs at the last gate too.
        if (const Status valid = CheckCrcAddress(prepared.address); !valid.has_value())
        {
            return valid;
        }
        return RoutineWithStatus(context, outcome, mitsu_colt_can::BuildRoutineCheckCrc(prepared.address),
                                 mitsu_colt_can::kRoutineCheckCrc, DecodeCrcReply);
    case CommandId::kSend:
    case CommandId::kSendRaw:
        return ExecuteSend(context, **spec, prepared, outcome);
    case CommandId::kConnect:
        return Connect(context, outcome);
    case CommandId::kPorts:
        // main.cpp (Task 7) handles `ports` before any session exists.
        return Fail(ErrorKind::kUnsupported, "ports does not use a session");
    case CommandId::kUnlock:
        return ExecuteUnlock(context, outcome);
    case CommandId::kErase:
        return RoutineWithStatus(context, outcome, mitsu_colt_can::BuildRoutineErase(), mitsu_colt_can::kRoutineErase,
                                 DecodeEraseReply, kErasePolicy);
    case CommandId::kDownload:
    case CommandId::kUploadRoutine:
        return ExecuteUpload(context, prepared, outcome);
    }
    return {};
}

CommandOutcome RunStep(BenchContext& context, const PreparedStep& prepared)
{
    CommandOutcome outcome;
    outcome.step = RenderStep(prepared.spec);

    if (const Status result = ExecuteStep(context, prepared, outcome); !result.has_value())
    {
        outcome.ok = false;
        outcome.error_kind = result.error().kind;
        outcome.error_detail = result.error().detail;
    }

    if (const Result<double> battery = context.session.Vbatt(); battery.has_value())
    {
        outcome.vbatt = *battery;
    }
    return outcome;
}

CommandOutcome RunStep(BenchContext& context, const StepSpec& step)
{
    const Result<PreparedStep> prepared = PrepareStep(context.files, step);
    if (prepared.has_value())
    {
        return RunStep(context, *prepared);
    }

    CommandOutcome outcome{.step = RenderStep(step),
                           .ok = false,
                           .error_kind = prepared.error().kind,
                           .error_detail = prepared.error().detail};
    if (const Result<double> battery = context.session.Vbatt(); battery.has_value())
    {
        outcome.vbatt = *battery;
    }
    return outcome;
}

} // namespace fastecu::bench
