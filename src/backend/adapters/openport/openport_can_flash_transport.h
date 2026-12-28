#pragma once
#include <atomic>
#include <chrono>
#include <optional>
#include <string_view>

#include "src/algorithms/protocol/bytes.h"
#include "src/backend/adapters/openport/openport_frames.h"
#include "src/backend/flash/flash_executor.h"
#include "src/backend/ports/byte_pipe.h"
#include "src/backend/ports/cancellation.h"
#include "src/backend/ports/clock.h"
#include "src/backend/ports/event_sink.h"
#include "src/backend/ports/result.h"

namespace fastecu::openport
{

// ISO-15765 flashing through an OpenPort 2.0, spoken directly over its serial
// protocol. Sends what the desktop driver sends, but reports adapter errors.
//
// Borrows all three constructor arguments, which must outlive it. The caller
// opens the pipe before Open() and closes it after Close().
class OpenPortCanFlashTransport final : public flash::ICanFlashTransport
{
  public:
    OpenPortCanFlashTransport(IBytePipe& pipe, IClock& clock, IEventSink& events);
    // Closes the channel if it is still open.
    ~OpenPortCanFlashTransport() override;

    Status ResetConnection() override;
    Status Configure(const flash::Iso15765Config& config) override;
    Status Open() override;
    // Always succeeds: a finished flash must not fail because the adapter
    // would not say goodbye. Problems are logged as warnings.
    Status Close() override;
    Status Write(bytes::ByteView message, const ICancellationToken& cancellation) override;
    // `timeout` bounds silence, and restarts whenever the adapter sends bytes.
    Result<std::optional<bytes::Bytes>> Read(std::chrono::milliseconds timeout,
                                             const ICancellationToken& cancellation) override;
    // Stops this transport's I/O for good, except for Close().
    void RequestUnblock() noexcept override;

  private:
    using TimePoint = std::chrono::steady_clock::time_point;

    Status SetUp(const flash::Iso15765Config& config);
    void Shutdown();
    Status DiscardPendingInput();
    Status ReadVersion();
    // Sends `command` and waits for the adapter to accept it.
    Status Command(std::string_view command, bytes::ByteView data = {});
    Status Send(std::string_view command, bytes::ByteView data = {});
    // The next text reply; channel frames before it are dropped.
    Result<AdapterLine> WaitForLine(std::string_view command, TimePoint deadline,
                                    const ICancellationToken& cancellation);
    // One bounded wait for bytes; false when none arrived.
    Result<bool> Receive(TimePoint deadline, const ICancellationToken& cancellation);
    void ClearInput();

    IBytePipe& pipe_;
    IClock& clock_;
    IEventSink& events_;
    std::optional<flash::Iso15765Config> config_;
    FrameParser parser_;
    MessageAssembler assembler_;
    bool open_ = false;
    std::atomic<bool> unblock_requested_{false};
};

} // namespace fastecu::openport
