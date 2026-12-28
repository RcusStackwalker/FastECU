#pragma once
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <span>
#include <string_view>

#include "src/backend/flash/flash_transport_source.h"
#include "src/backend/ports/byte_pipe.h"
#include "src/backend/ports/clock.h"
#include "src/backend/ports/event_sink.h"
#include "src/core_api/fastecu_core.h"

// The backend's ports over a host's callbacks. Each borrows what it is given.
namespace fastecu::core_api
{

class HostBytePipe final : public IBytePipe
{
  public:
    explicit HostBytePipe(const fe_host& host);
    Result<std::size_t> Read(std::span<std::uint8_t> buffer, std::chrono::milliseconds timeout) override;
    Status Write(std::span<const std::uint8_t> data, std::chrono::milliseconds timeout) override;

  private:
    const fe_host& host_;
};

class HostEventSink final : public IEventSink
{
  public:
    explicit HostEventSink(const fe_host& host);
    void Log(LogLevel level, std::string_view message) override;
    void Progress(int done, int total) override;
    void PhaseProgress(const PhaseProgressEvent& event) override;
    void Notice(std::string_view message) override;

  private:
    const fe_host& host_;
};

// Makes OpenPort 2.0 CAN transports. The protocols the C interface accepts use
// no other kind, so the others are null.
class HostTransportSource final : public flash::IFlashTransportSource
{
  public:
    HostTransportSource(IBytePipe& pipe, IClock& clock, IEventSink& events);
    std::unique_ptr<flash::IKlineFlashTransport> MakeKline() override;
    std::unique_ptr<flash::ICanFlashTransport> MakeCan() override;
    std::unique_ptr<flash::IMixedCanFlashTransport> MakeMixedCan() override;
    bool SuppliesProgrammingVoltage() const override;

  private:
    IBytePipe& pipe_;
    IClock& clock_;
    IEventSink& events_;
};

} // namespace fastecu::core_api
