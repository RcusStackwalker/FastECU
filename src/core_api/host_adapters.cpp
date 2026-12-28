#include "src/core_api/host_adapters.h"

#include <algorithm>
#include <limits>
#include <string>
#include <utility>

#include "src/backend/adapters/openport/openport_can_flash_transport.h"
#include "src/backend/ports/duration_cast.h"
#include "src/backend/ports/result.h"
#include "src/core_api/plain_text.h"

namespace fastecu::core_api
{
namespace
{

// The C interface counts bytes read in an int32_t.
constexpr std::size_t kMaxTransfer = std::numeric_limits<std::int32_t>::max();

// Many USB libraries take a zero timeout as "wait for ever".
std::uint32_t HostTimeout(std::chrono::milliseconds timeout)
{
    return std::max(SaturatingMs<std::uint32_t>(timeout), std::uint32_t{1});
}

std::int32_t LogCode(LogLevel level)
{
    switch (level)
    {
    case LogLevel::kError:
        return FE_LOG_ERROR;
    case LogLevel::kWarning:
        return FE_LOG_WARNING;
    case LogLevel::kInfo:
        return FE_LOG_INFO;
    case LogLevel::kDebug:
        return FE_LOG_DEBUG;
    }
    return FE_LOG_INFO;
}

} // namespace

HostBytePipe::HostBytePipe(const fe_host& host) : host_(host)
{
}

Result<std::size_t> HostBytePipe::Read(std::span<std::uint8_t> buffer, std::chrono::milliseconds timeout)
{
    const auto capacity = static_cast<std::uint32_t>(std::min(buffer.size(), kMaxTransfer));
    const std::int32_t count = host_.pipe_read(host_.ctx, buffer.data(), capacity, HostTimeout(timeout));
    if (count < 0)
    {
        return Fail(ErrorKind::kDisconnected, "the adapter was disconnected during a read");
    }
    if (std::cmp_greater(count, capacity))
    {
        return Fail(ErrorKind::kInternal, "pipe_read reported more bytes than it was given room for");
    }
    return static_cast<std::size_t>(count);
}

Status HostBytePipe::Write(std::span<const std::uint8_t> data, std::chrono::milliseconds timeout)
{
    if (data.size() > kMaxTransfer)
    {
        return Fail(ErrorKind::kInternal, "adapter write is too large");
    }
    if (host_.pipe_write(host_.ctx, data.data(), static_cast<std::uint32_t>(data.size()), HostTimeout(timeout)) != 0)
    {
        return Fail(ErrorKind::kDisconnected, "the adapter was disconnected during a write");
    }
    return {};
}

HostEventSink::HostEventSink(const fe_host& host) : host_(host)
{
}

void HostEventSink::Log(LogLevel level, std::string_view message)
{
    host_.on_log(host_.ctx, LogCode(level), PlainText(message).c_str());
}

void HostEventSink::Progress(int done, int total)
{
    PhaseProgress({.phase_name = "", .phase_index = 1, .phase_count = 1, .done = done, .total = total});
}

void HostEventSink::PhaseProgress(const PhaseProgressEvent& event)
{
    const std::string phase = PlainText(event.phase_name);
    const fe_progress progress{.phase = phase.c_str(),
                               .phase_index = event.phase_index,
                               .phase_count = event.phase_count,
                               .done = event.done,
                               .total = event.total};
    host_.on_progress(host_.ctx, &progress);
}

void HostEventSink::Notice(std::string_view message)
{
    Log(LogLevel::kInfo, message);
}

HostTransportSource::HostTransportSource(IBytePipe& pipe, IClock& clock, IEventSink& events)
    : pipe_(pipe), clock_(clock), events_(events)
{
}

std::unique_ptr<flash::IKlineFlashTransport> HostTransportSource::MakeKline()
{
    return nullptr;
}

std::unique_ptr<flash::ICanFlashTransport> HostTransportSource::MakeCan()
{
    return std::make_unique<openport::OpenPortCanFlashTransport>(pipe_, clock_, events_);
}

std::unique_ptr<flash::IMixedCanFlashTransport> HostTransportSource::MakeMixedCan()
{
    return nullptr;
}

bool HostTransportSource::SuppliesProgrammingVoltage() const
{
    return false;
}

} // namespace fastecu::core_api
