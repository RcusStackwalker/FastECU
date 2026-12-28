#include "src/core_api/flash_run.h"

#include <algorithm>
#include <array>
#include <format>
#include <string_view>
#include <utility>

#include "src/backend/ports/result.h"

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

RunResult RunFlash(const fe_host& /*host*/, const fe_request& request, RunCancellation& cancellation)
{
    if (Status valid = CheckRequest(request); !valid.has_value())
    {
        return Failed(std::move(valid).error());
    }
    if (cancellation.Cancelled())
    {
        return {.outcome = FE_OUTCOME_CANCELLED, .error = std::nullopt};
    }
    return Failed({.kind = ErrorKind::kUnsupported, .detail = "not implemented"});
}

} // namespace fastecu::core_api
