#include "src/core_api/flash_run.h"

#include <algorithm>
#include <array>
#include <format>
#include <memory>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <variant>
#include <vector>

#include "src/algorithms/checksum/checksum_result.h"
#include "src/algorithms/protocol/bytes.h"
#include "src/backend/adapters/steady_clock/steady_clock.h"
#include "src/backend/checksum/checksum_selection.h"
#include "src/backend/checksum/dispatch.h"
#include "src/backend/config/builtin_catalog.h"
#include "src/backend/config/catalog.h"
#include "src/backend/flash/workflow/flash_workflow.h"
#include "src/backend/ports/file_repository.h"
#include "src/backend/ports/result.h"
#include "src/core_api/host_adapters.h"

namespace fastecu::core_api
{
namespace
{

// The Colt protocols with hardware write evidence. The vendor-extension ones
// have none.
constexpr std::array<std::string_view, 2> kProtocols{"mitsu_ecu_m32r_can", "mitsu_ecu_m32r_can_512kb"};

Status CheckRequest(const fe_request& request)
{
    if (request.protocol_id == nullptr)
    {
        return Fail(ErrorKind::kInvalidConfig, "the request names no protocol");
    }
    const bool has_rom = request.rom != nullptr && request.rom_len > 0;
    const bool no_rom = request.rom == nullptr && request.rom_len == 0;
    switch (request.operation)
    {
    case FE_OPERATION_READ:
        if (!no_rom)
        {
            return Fail(ErrorKind::kInvalidConfig, "a read request must not carry a ROM");
        }
        break;
    case FE_OPERATION_WRITE:
        if (!has_rom)
        {
            return Fail(ErrorKind::kInvalidConfig, "a write request must carry a ROM");
        }
        break;
    default:
        return Fail(ErrorKind::kInvalidConfig, std::format("unknown operation {}", request.operation));
    }
    if (!std::ranges::contains(kProtocols, std::string_view(request.protocol_id)))
    {
        return Fail(ErrorKind::kUnsupported, std::format("unsupported protocol {}", request.protocol_id));
    }
    return {};
}

RunResult Failed(Error error)
{
    return {.outcome = FE_OUTCOME_FAILED, .error = std::move(error)};
}

std::int32_t OutcomeCode(flash::FlashWorkflowOutcome outcome)
{
    switch (outcome)
    {
    case flash::FlashWorkflowOutcome::kSucceeded:
        return FE_OUTCOME_SUCCESS;
    case flash::FlashWorkflowOutcome::kCancelled:
        return FE_OUTCOME_CANCELLED;
    case flash::FlashWorkflowOutcome::kDiscarded:
        return FE_OUTCOME_DISCARDED;
    case flash::FlashWorkflowOutcome::kFailed:
        return FE_OUTCOME_FAILED;
    }
    return FE_OUTCOME_FAILED;
}

// The code of a prompt the C interface has, or nullopt.
std::optional<std::int32_t> PromptCode(flash::FlashPromptKind kind)
{
    if (kind == flash::FlashPromptKind::kBegin)
    {
        return FE_PROMPT_BEGIN;
    }
    if (kind == flash::FlashPromptKind::kColtEraseTrigger)
    {
        return FE_PROMPT_COLT_ERASE;
    }
    return std::nullopt;
}

// The core opens no files, and the accepted protocols need none.
class NoFiles final : public IFileRepository
{
  public:
    Result<std::vector<std::uint8_t>> Read(std::string_view handle) override
    {
        return Fail(ErrorKind::kUnsupported, std::format("the core cannot read file {}", handle));
    }
    Status Write(std::string_view handle, std::span<const std::uint8_t> /*data*/) override
    {
        return Fail(ErrorKind::kUnsupported, std::format("the core cannot write file {}", handle));
    }
};

struct CorrectedRom
{
    bytes::Bytes file;
    bool changed;
};

// A copy of `file` with the checksum the ECU needs. An error unless the ROM's
// checksum is known to be right: the app has no one to ask about the rest.
Result<CorrectedRom> CorrectChecksum(const config::ProtocolSpec& protocol, bytes::Bytes file)
{
    const auto image = config::PlaceRomFile(&protocol, std::move(file));
    if (!image.has_value())
    {
        return Fail(ErrorKind::kInvalidConfig,
                    std::format("the ROM file does not fit this protocol: {}", image.error().detail));
    }
    checksum::ChecksumCorrectionOutcome outcome = checksum::ApplyChecksumCorrection(
        *image, {.make = "Mitsubishi",
                 .checksum_flag = std::string(config::ChecksumFlag(protocol.checksum)),
                 .flash_method = std::string(protocol.name),
                 .mcu_type = std::string(protocol.mcu),
                 .rom_id = {}});
    if (!outcome.family_result.has_value())
    {
        return Fail(ErrorKind::kInvalidConfig, "the ROM's checksum could not be checked");
    }
    // Ok() also covers kDisabled, where the ROM's checksum area is unknown.
    const ChecksumResult::Status status = outcome.family_result->status;
    if ((status != ChecksumResult::Status::kUnchanged && status != ChecksumResult::Status::kCorrected) ||
        !outcome.corrected_file.has_value())
    {
        return Fail(ErrorKind::kInvalidConfig,
                    std::format("the ROM's checksum could not be corrected: {}", outcome.family_result->message));
    }
    return CorrectedRom{.file = *std::move(outcome.corrected_file),
                        .changed = status == ChecksumResult::Status::kCorrected};
}

// Steps one workflow to its end, taking its prompts and attempts to the host.
class WorkflowRunner
{
  public:
    WorkflowRunner(const fe_host& host, RunCancellation& cancellation, bool checksum_corrected)
        : host_(host), cancellation_(cancellation), checksum_corrected_(checksum_corrected)
    {
    }

    RunResult Run(flash::FlashWorkflowRequest request)
    {
        const std::unique_ptr<flash::FlashWorkflow> workflow = flash::FlashWorkflowFactory::TryCreate(
            std::move(request), {.files = std::make_unique<NoFiles>(),
                                 .transports = std::make_unique<HostTransportSource>(pipe_, clock_, events_)});
        if (workflow == nullptr)
        {
            return Failed({.kind = ErrorKind::kUnsupported, .detail = "no flash workflow for this protocol"});
        }
        while (true)
        {
            flash::FlashWorkflowStep step = workflow->Next();
            if (const auto *prompt = std::get_if<flash::FlashPromptStep>(&step))
            {
                workflow->Submit(Ask(*prompt));
            }
            else if (const auto *attempt = std::get_if<flash::FlashAttempt>(&step))
            {
                workflow->Submit(Attempt(*attempt->attempt));
            }
            else if (auto *failure = std::get_if<flash::FlashFailureStep>(&step))
            {
                return Failed(std::move(failure->error));
            }
            else
            {
                return Complete(std::get<flash::FlashCompletedStep>(step));
            }
        }
    }

  private:
    flash::FlashPromptResponse Ask(const flash::FlashPromptStep& prompt)
    {
        if (cancellation_.Cancelled())
        {
            return flash::FlashPromptResponse::kDecline; // no question after a cancel
        }
        const std::optional<std::int32_t> kind = PromptCode(prompt.kind);
        if (!kind.has_value())
        {
            events_.Log(LogLevel::kError, "declined a prompt the C interface has no code for");
            return flash::FlashPromptResponse::kDecline;
        }
        std::vector<fe_argument> arguments;
        arguments.reserve(prompt.arguments.size() + 1);
        for (const auto& [key, value] : prompt.arguments)
        {
            arguments.push_back({.key = key.c_str(), .value = value.c_str()});
        }
        if (*kind == FE_PROMPT_COLT_ERASE)
        {
            arguments.push_back({.key = "checksum_corrected", .value = checksum_corrected_ ? "yes" : "no"});
        }
        const fe_prompt question{.kind = *kind,
                                 .arguments = arguments.data(),
                                 .argument_count = static_cast<std::uint32_t>(arguments.size())};
        const bool accepted = host_.on_prompt(host_.ctx, &question) == FE_RESPONSE_ACCEPT;
        // The operator may have cancelled while the prompt was open.
        return accepted && !cancellation_.Cancelled() ? flash::FlashPromptResponse::kAccept
                                                      : flash::FlashPromptResponse::kDecline;
    }

    flash::FlashAttemptResult Attempt(flash::BoundFlashAttempt& attempt)
    {
        const RunCancellation::Binding binding(cancellation_, attempt);
        Result<flash::FlashExecutionResult> result = attempt.Run(clock_, cancellation_, events_);
        if (!result.has_value())
        {
            return {.success = false, .error_kind = result.error().kind, .error_detail = result.error().detail};
        }
        return {.success = true, .read_bytes = std::move(result->read_bytes), .rom_id = std::move(result->rom_id)};
    }

    RunResult Complete(const flash::FlashCompletedStep& step)
    {
        if (step.outcome == flash::FlashWorkflowOutcome::kSucceeded && step.accepted_read_bytes.has_value())
        {
            const bytes::Bytes& rom = *step.accepted_read_bytes;
            host_.on_rom(host_.ctx, rom.data(), static_cast<std::uint32_t>(rom.size()));
        }
        return {.outcome = OutcomeCode(step.outcome), .error = std::nullopt};
    }

    const fe_host& host_;
    RunCancellation& cancellation_;
    bool checksum_corrected_;
    SteadyClock clock_;
    HostBytePipe pipe_{host_};
    HostEventSink events_{host_};
};

} // namespace

RunCancellation::Binding::Binding(RunCancellation& cancellation, flash::BoundFlashAttempt& attempt)
    : cancellation_(cancellation)
{
    const std::scoped_lock lock(cancellation_.mutex_);
    cancellation_.attempt_ = &attempt;
}

RunCancellation::Binding::~Binding()
{
    const std::scoped_lock lock(cancellation_.mutex_);
    cancellation_.attempt_ = nullptr;
}

bool RunCancellation::Cancelled() const
{
    return cancelled_.load();
}

void RunCancellation::Cancel()
{
    const std::scoped_lock lock(mutex_);
    cancelled_.store(true);
    if (attempt_ != nullptr)
    {
        attempt_->RequestUnblock();
    }
}

void RunCancellation::Reset()
{
    cancelled_.store(false);
}

RunResult RunFlash(const fe_host& host, const fe_request& request, RunCancellation& cancellation)
{
    if (Status valid = CheckRequest(request); !valid.has_value())
    {
        return Failed(std::move(valid).error());
    }
    const config::ProtocolSpec *protocol = config::BuiltinCatalog().FindProtocol(request.protocol_id);
    if (protocol == nullptr)
    {
        return Failed({.kind = ErrorKind::kInternal, .detail = "the protocol is missing from the catalog"});
    }
    flash::FlashWorkflowRequest workflow{.operation = flash::FlashOperation::kRead,
                                         .protocol = *protocol,
                                         .image = std::nullopt,
                                         .paths = {},
                                         .display_filename = {}};
    bool checksum_corrected = false;
    if (request.operation == FE_OPERATION_WRITE)
    {
        Result<CorrectedRom> rom = CorrectChecksum(*protocol, bytes::Bytes(request.rom, request.rom + request.rom_len));
        if (!rom.has_value())
        {
            return Failed(std::move(rom).error());
        }
        workflow.operation = flash::FlashOperation::kWrite;
        workflow.image = std::move(rom->file);
        checksum_corrected = rom->changed;
    }
    return WorkflowRunner(host, cancellation, checksum_corrected).Run(std::move(workflow));
}

} // namespace fastecu::core_api
