#include "src/backend/adapters/openport/openport_can_flash_transport.h"

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <format>
#include <span>
#include <string>
#include <utility>
#include <variant>

#include "src/backend/ports/manual_cancellation_token.h"
#include "src/backend/protocol/j2534/j2534_constants.h"

namespace fastecu::openport
{
namespace
{

using namespace std::chrono_literals;

constexpr auto kPollSlice = 50ms;
constexpr auto kDrainTimeout = 10ms;
constexpr int kMaxDrainReads = 100;
constexpr auto kReplyTimeout = 1000ms;
constexpr auto kCloseReplyTimeout = 50ms;
constexpr auto kResetSettleTime = 100ms;
constexpr auto kWriteTimeout = 1000ms;

// The adapter names a channel after its protocol.
constexpr int kChannel = kJ2534Iso15765;
constexpr char kChannelDigit = '0' + kChannel;

constexpr std::size_t kCanIdSize = 4;
constexpr std::size_t kMaxIsoTpPayload = 4095;

constexpr char kErrorLine = 'e';
constexpr char kVersionLine = 'i';

// Stops on the caller's cancellation or on RequestUnblock().
class StopToken final : public ICancellationToken
{
  public:
    StopToken(const ICancellationToken& cancellation, const std::atomic<bool>& unblock_requested)
        : cancellation_(cancellation), unblock_requested_(unblock_requested)
    {
    }
    bool Cancelled() const override
    {
        return unblock_requested_.load() || cancellation_.Cancelled();
    }

  private:
    const ICancellationToken& cancellation_;
    const std::atomic<bool>& unblock_requested_;
};

// "ato6 0 500000 6" -> "ato6", for messages.
std::string_view CommandName(std::string_view command)
{
    return command.substr(0, command.find_first_of(" \r"));
}

} // namespace

OpenPortCanFlashTransport::OpenPortCanFlashTransport(IBytePipe& pipe, IClock& clock, IEventSink& events)
    : pipe_(pipe), clock_(clock), events_(events)
{
}

OpenPortCanFlashTransport::~OpenPortCanFlashTransport()
{
    Shutdown();
}

Status OpenPortCanFlashTransport::ResetConnection()
{
    return Close();
}

Status OpenPortCanFlashTransport::Configure(const flash::Iso15765Config& config)
{
    config_ = config;
    return {};
}

Status OpenPortCanFlashTransport::Open()
{
    if (!config_.has_value())
    {
        return Fail(ErrorKind::kInvalidConfig, "OpenPort opened before it was configured");
    }
    if (open_)
    {
        return {};
    }
    open_ = true;
    const Status ready = SetUp(*config_);
    if (!ready.has_value())
    {
        Shutdown();
    }
    return ready;
}

Status OpenPortCanFlashTransport::SetUp(const flash::Iso15765Config& config)
{
    // Every byte below matches what the desktop driver sends.
    const int flags = config.extended_id ? kJ2534Can29BitId : 0;
    bytes::Bytes filter(kCanIdSize, 0xFF); // the mask
    bytes::AppendU32Be(filter, config.response_id);
    bytes::AppendU32Be(filter, config.request_id);

    return DiscardPendingInput()
        .and_then([&] { return Command("ata\r\n"); })
        .and_then([&] { return ReadVersion(); })
        .and_then([&] { return Command(std::format("ato{0} {1} {2} {0}\r\n", kChannel, flags, config.bitrate)); })
        .and_then([&] { return Command(std::format("ats{} {} 0\r\n", kChannel, kJ2534Loopback)); })
        .and_then(
            [&]
            {
                return Command(std::format("atf{} {} {} {}\r\n", kChannel, kJ2534FlowControlFilter,
                                           kJ2534Iso15765FramePad, kCanIdSize),
                               filter);
            });
}

Status OpenPortCanFlashTransport::DiscardPendingInput()
{
    const ManualCancellationToken never;
    for (int reads = 0; reads < kMaxDrainReads; ++reads)
    {
        const Result<bool> received = Receive(clock_.Now() + kDrainTimeout, never);
        if (!received.has_value())
        {
            return std::unexpected(received.error());
        }
        if (!*received)
        {
            break;
        }
    }
    ClearInput();
    return {};
}

Status OpenPortCanFlashTransport::ReadVersion()
{
    const ManualCancellationToken never;
    const StopToken stop(never, unblock_requested_);
    const TimePoint deadline = clock_.Now() + kReplyTimeout;
    // The blank lines finish any command a previous session left half-sent, so
    // replies to them may come first.
    if (const Status sent = Send("\r\n\r\nati\r\n"); !sent.has_value())
    {
        return sent;
    }
    while (true)
    {
        const Result<AdapterLine> line = WaitForLine("ati", deadline, stop);
        if (!line.has_value())
        {
            return std::unexpected(line.error());
        }
        if (line->kind == kVersionLine)
        {
            events_.Log(LogLevel::kInfo, std::format("OpenPort firmware {}", line->text));
            return {};
        }
    }
}

Status OpenPortCanFlashTransport::Command(std::string_view command, bytes::ByteView data)
{
    const ManualCancellationToken never;
    const StopToken stop(never, unblock_requested_);
    return Send(command, data)
        .and_then([&] { return WaitForLine(command, clock_.Now() + kReplyTimeout, stop); })
        .and_then(
            [&](const AdapterLine& line) -> Status
            {
                if (line.kind == kErrorLine)
                {
                    return Fail(ErrorKind::kBadResponse,
                                std::format("OpenPort rejected {}: {}", CommandName(command), line.text));
                }
                return {};
            });
}

Status OpenPortCanFlashTransport::Send(std::string_view command, bytes::ByteView data)
{
    bytes::Bytes output(command.begin(), command.end());
    output.insert(output.end(), data.begin(), data.end());
    return pipe_.Write(output, kWriteTimeout);
}

Result<AdapterLine> OpenPortCanFlashTransport::WaitForLine(std::string_view command, TimePoint deadline,
                                                           const ICancellationToken& cancellation)
{
    while (true)
    {
        Result<std::optional<AdapterEvent>> event = parser_.Next();
        if (!event.has_value())
        {
            return std::unexpected(event.error());
        }
        if (event->has_value())
        {
            if (AdapterLine *line = std::get_if<AdapterLine>(&**event))
            {
                return std::move(*line);
            }
            continue;
        }
        // Checked even while frames arrive, or a steady stream would postpone
        // the timeout for ever.
        if (clock_.Now() >= deadline)
        {
            return Fail(ErrorKind::kTimeout, std::format("OpenPort did not answer {}", CommandName(command)));
        }
        if (const Result<bool> received = Receive(deadline, cancellation); !received.has_value())
        {
            return std::unexpected(received.error());
        }
    }
}

Result<bool> OpenPortCanFlashTransport::Receive(TimePoint deadline, const ICancellationToken& cancellation)
{
    if (cancellation.Cancelled())
    {
        return Fail(ErrorKind::kCancelled, "OpenPort read cancelled");
    }
    const auto remaining = std::chrono::ceil<std::chrono::milliseconds>(deadline - clock_.Now());
    std::array<std::uint8_t, 512> buffer{};
    return pipe_
        .Read(buffer, std::clamp(remaining, std::chrono::milliseconds::zero(), std::chrono::milliseconds(kPollSlice)))
        .transform(
            [&](std::size_t count)
            {
                parser_.Append(std::span(buffer).first(count));
                return count > 0;
            });
}

void OpenPortCanFlashTransport::ClearInput()
{
    parser_.Clear();
    assembler_.Clear();
}

Status OpenPortCanFlashTransport::Close()
{
    Shutdown();
    return {};
}

void OpenPortCanFlashTransport::Shutdown()
{
    if (!open_)
    {
        return;
    }
    open_ = false;

    const ManualCancellationToken never;
    const auto finish = [&](std::string_view command)
    { return Send(command).and_then([&] { return WaitForLine(command, clock_.Now() + kCloseReplyTimeout, never); }); };
    const auto warn = [&](const Error& error)
    { events_.Log(LogLevel::kWarning, std::format("OpenPort close: {}", error.detail)); };

    const Result<AdapterLine> disconnected = finish(std::format("atc{}\r\n", kChannel));
    if (!disconnected.has_value())
    {
        warn(disconnected.error());
    }
    // A missing reply is no reason to leave the adapter configured; a missing
    // adapter is.
    if (disconnected.has_value() || disconnected.error().kind != ErrorKind::kDisconnected)
    {
        // The adapter restarts, so silence here is normal.
        if (const Result<AdapterLine> reset = finish("atz\r\n");
            !reset.has_value() && reset.error().kind != ErrorKind::kTimeout)
        {
            warn(reset.error());
        }
        if (const Status settled = clock_.Sleep(kResetSettleTime, never); !settled.has_value())
        {
            warn(settled.error());
        }
    }
    ClearInput();
}

void OpenPortCanFlashTransport::RequestUnblock() noexcept
{
    unblock_requested_.store(true);
}

Status OpenPortCanFlashTransport::Write(bytes::ByteView message, const ICancellationToken& cancellation)
{
    if (!open_)
    {
        return Fail(ErrorKind::kDisconnected, "OpenPort write before open");
    }
    if (StopToken(cancellation, unblock_requested_).Cancelled())
    {
        return Fail(ErrorKind::kCancelled, "OpenPort write cancelled");
    }
    if (message.size() <= kCanIdSize || message.size() > kCanIdSize + kMaxIsoTpPayload)
    {
        return Fail(ErrorKind::kInvalidConfig, std::format("cannot send a {}-byte CAN message", message.size()));
    }
    // The acknowledgement is read with the reply, as the desktop driver does.
    return Send(std::format("att{} {} {}\r\n", kChannel, message.size(), kJ2534Iso15765FramePad), message);
}

Result<std::optional<bytes::Bytes>> OpenPortCanFlashTransport::Read(std::chrono::milliseconds timeout,
                                                                    const ICancellationToken& cancellation)
{
    if (!open_)
    {
        return Fail(ErrorKind::kDisconnected, "OpenPort read before open");
    }
    const StopToken stop(cancellation, unblock_requested_);
    TimePoint deadline = clock_.Now() + timeout;
    while (true)
    {
        const Result<std::optional<AdapterEvent>> event = parser_.Next();
        if (!event.has_value())
        {
            assembler_.Clear();
            return std::unexpected(event.error());
        }
        if (event->has_value())
        {
            if (const auto *frame = std::get_if<ChannelFrame>(&**event))
            {
                if (frame->channel != kChannelDigit)
                {
                    continue; // another session's channel, still open on the adapter
                }
                Result<std::optional<bytes::Bytes>> message = assembler_.Accept(*frame);
                if (!message.has_value() || message->has_value())
                {
                    return message;
                }
            }
            else if (const auto& line = std::get<AdapterLine>(**event); line.kind == kErrorLine)
            {
                assembler_.Clear();
                return Fail(ErrorKind::kBadResponse, std::format("OpenPort reported error {}", line.text));
            }
            continue;
        }

        const Result<bool> received = Receive(deadline, stop);
        if (!received.has_value())
        {
            return std::unexpected(received.error());
        }
        if (*received)
        {
            deadline = clock_.Now() + timeout;
        }
        else if (clock_.Now() >= deadline)
        {
            if (parser_.HasPartial() || assembler_.HasPartial())
            {
                ClearInput();
                return Fail(ErrorKind::kTimeout, "OpenPort message was cut short");
            }
            return std::nullopt;
        }
    }
}

} // namespace fastecu::openport
