#include <QCoreApplication>

#include <cstddef>
#include <format>
#include <fstream>
#include <functional>
#include <iostream>
#include <memory>
#include <optional>
#include <ranges>
#include <span>
#include <string>
#include <string_view>
#include <vector>

#include "apps/bench/bench_driver.h"
#include "apps/bench/bench_files.h"
#include "apps/bench/bench_session.h"
#include "apps/bench/sigint_cancellation_token.h"
#include "src/backend/adapters/openport/openport_can_flash_transport.h"
#include "src/backend/flash/flash_executor.h"
#include "src/backend/ports/event_sink.h"
#include "src/platform/desktop/common/ports/qt_clock.h"
#include "src/platform/desktop/common/ports/serial_pipe/qt_serial_byte_pipe.h"
#include "src/platform/desktop/common/serial/desktop_serial_factory.h"
#include "src/platform/desktop/common/transport/desktop_transport_factory.h"

namespace
{

using fastecu::Error;
using fastecu::Result;
using fastecu::Status;
using fastecu::bench::AdapterDriver;
using fastecu::bench::BenchSession;
using fastecu::bench::GlobalOptions;
using fastecu::bench::IBenchEnvironment;
using fastecu::bench::IBenchSession;
using fastecu::bench::SigintCancellationToken;
using fastecu::bench::TrafficEvidence;

// fastecu-bench always drives the local adapter.
fastecu::flash::DesktopCanTransportConfig DirectTransportConfig()
{
    fastecu::flash::DesktopCanTransportConfig config;
    config.backend_factory = MakeSerialBackendFactory();
    return config;
}

class StderrEventSink final : public fastecu::IEventSink
{
  public:
    void Log(fastecu::LogLevel /*level*/, std::string_view message) override
    {
        std::cerr << message << '\n';
    }
    void Progress(int /*done*/, int /*total*/) override
    {
    }
    void Notice(std::string_view message) override
    {
        std::cerr << message << '\n';
    }
};

class DesktopBenchEnvironment final : public IBenchEnvironment
{
  public:
    explicit DesktopBenchEnvironment(const fastecu::ICancellationToken& cancellation) : cancellation_(cancellation)
    {
    }

    Result<std::vector<std::string>> ListPorts(const GlobalOptions&) override
    {
        return fastecu::flash::ListDesktopSerialPorts(DirectTransportConfig());
    }

    Result<std::reference_wrapper<IBenchSession>> Session(const GlobalOptions& options,
                                                          bool connect_implicitly) override
    {
        if (session_.has_value())
        {
            return std::ref(static_cast<IBenchSession&>(*session_));
        }

        last_setup_traffic_ = {};
        fastecu::flash::DesktopCanTransportConfig transport_config = DirectTransportConfig();
        transport_config.port_name = options.port_name;
        constexpr fastecu::flash::Iso15765Config kCanConfig{
            .bitrate = 500000, .request_id = 0x7E0, .response_id = 0x7E8, .extended_id = false};
        Result<std::unique_ptr<fastecu::flash::ICanFlashTransport>> transport =
            options.driver == AdapterDriver::kPortable
                ? OpenPortableTransport(transport_config, kCanConfig)
                : fastecu::flash::OpenDesktopCanFlashTransport(transport_config, kCanConfig);
        if (!transport.has_value())
        {
            return std::unexpected(transport.error());
        }

        if (!options.trace_path.empty())
        {
            trace_.open(options.trace_path, std::ios::trunc);
            if (!trace_.is_open())
            {
                return fastecu::Fail(fastecu::ErrorKind::kInvalidConfig,
                                     std::format("cannot open trace file: {}", options.trace_path));
            }
        }

        session_.emplace(std::move(*transport), kCanConfig.request_id, kCanConfig.response_id, clock_, events_,
                         cancellation_, options.vendor_ext, trace_.is_open() ? &trace_ : nullptr);
        if (connect_implicitly)
        {
            const Status connected = session_->Connect();
            last_setup_traffic_ = session_->LastTraffic();
            if (!connected.has_value())
            {
                const Error error = connected.error();
                session_.reset();
                return std::unexpected(error);
            }
        }
        return std::ref(static_cast<IBenchSession&>(*session_));
    }

    const TrafficEvidence& LastSetupTraffic() const override
    {
        return last_setup_traffic_;
    }

  private:
    Result<std::unique_ptr<fastecu::flash::ICanFlashTransport>>
    OpenPortableTransport(const fastecu::flash::DesktopCanTransportConfig& config,
                          const fastecu::flash::Iso15765Config& can)
    {
        const Result<std::string> port = fastecu::flash::SelectDesktopAdapterPort(config);
        if (!port.has_value())
        {
            return std::unexpected(port.error());
        }
        pipe_.reset(); // release the port before opening it again
        Result<std::unique_ptr<QtSerialBytePipe>> pipe = QtSerialBytePipe::Open(*port);
        if (!pipe.has_value())
        {
            return std::unexpected(pipe.error());
        }
        pipe_ = std::move(*pipe);
        auto transport = std::make_unique<fastecu::openport::OpenPortCanFlashTransport>(*pipe_, clock_, events_);
        return transport->Configure(can)
            .and_then([&] { return transport->Open(); })
            .transform([&] { return std::unique_ptr<fastecu::flash::ICanFlashTransport>(std::move(transport)); });
    }

    const fastecu::ICancellationToken& cancellation_;
    StderrEventSink events_;
    QtClock clock_;
    std::ofstream trace_;
    std::unique_ptr<QtSerialBytePipe> pipe_; // outlives the session driving it
    std::optional<BenchSession> session_;
    TrafficEvidence last_setup_traffic_;
};

} // namespace

int main(int argc, char *argv[])
{
    const QCoreApplication app(argc, argv);

    const std::span<char *> raw_args(argv, argc > 0 ? static_cast<std::size_t>(argc) : std::size_t{0});
    const std::vector<std::string_view> args =
        raw_args | std::views::drop(1) | std::ranges::to<std::vector<std::string_view>>();

    SigintCancellationToken cancellation;

    DesktopBenchEnvironment environment(cancellation);
    fastecu::bench::BenchFiles files;
    return fastecu::bench::RunCli(environment, files, args, std::cin, std::cout, std::cerr);
}
