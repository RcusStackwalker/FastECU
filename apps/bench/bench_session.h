#pragma once
#include <chrono>
#include <memory>
#include <optional>
#include <ostream>
#include <string_view>

#include "apps/bench/bench_session_interface.h"
#include "src/backend/flash/can_flash_uds_channel.h"
#include "src/backend/flash/flash_executor.h"
#include "src/backend/ports/cancellation.h"
#include "src/backend/ports/clock.h"
#include "src/backend/ports/event_sink.h"
#include "src/backend/protocol/uds/uds_client.h"

namespace fastecu::bench
{

// Owns the transport, recording channel and UDS client. Connect mirrors the
// desktop executor's three exchanges and validates its session/security
// echoes; the recording layer preserves traffic evidence on UDS failures.
class BenchSession final : public IBenchSession
{
  public:
    BenchSession(std::unique_ptr<flash::ICanFlashTransport> transport, std::uint32_t request_id,
                 std::uint32_t response_id, IClock& clock, IEventSink& events, const ICancellationToken& cancellation,
                 bool vendor_challenge = false, std::ostream *trace = nullptr);

    Status Connect() override;
    Result<bytes::Bytes> Exchange(bytes::ByteView pdu, const uds::ExchangePolicy& policy) override;
    Result<bytes::Bytes> ExchangeRaw(bytes::ByteView pdu, int timeout_ms) override;
    const TrafficEvidence& LastTraffic() const override;
    Result<double> Vbatt() override;

  private:
    class RecordingChannel final : public uds::IUdsChannel
    {
      public:
        RecordingChannel(uds::IUdsChannel& inner, IClock& clock, std::ostream *trace);
        Status Send(bytes::ByteView pdu, const ICancellationToken& cancellation) override;
        Result<std::optional<bytes::Bytes>> Receive(std::chrono::milliseconds timeout,
                                                    const ICancellationToken& cancellation) override;
        void Reset();
        const bytes::Bytes& LastRx() const;

      private:
        void Trace(std::string_view direction, bytes::ByteView pdu);

        uds::IUdsChannel& inner_;
        IClock& clock_;
        std::ostream *trace_;
        bytes::Bytes last_rx_;
    };

    Result<bytes::Bytes> RequestOnce(bytes::ByteView pdu, const uds::ExchangePolicy& policy);

    std::unique_ptr<flash::ICanFlashTransport> transport_;
    flash::CanFlashUdsChannel channel_;
    RecordingChannel recording_channel_;
    IClock& clock_;
    uds::UdsClient client_;
    const ICancellationToken& cancellation_;
    TrafficEvidence last_traffic_;
    bool vendor_challenge_;
};

} // namespace fastecu::bench
