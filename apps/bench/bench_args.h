#pragma once
#include <cstdint>
#include <span>
#include <string>
#include <string_view>
#include <vector>

#include "apps/bench/bench_types.h"
#include "src/algorithms/protocol/bytes.h"
#include "src/backend/ports/result.h"

namespace fastecu::bench
{

// The separator between chained steps. Steps chain inside one process because
// each process establishes one bootloader session: reconnecting re-runs 0x10
// and 0x27, so `unlock` and `erase` as two invocations would not reproduce
// what the desktop app does.
inline constexpr std::string_view kStepSeparator = ":";

// What speaks to the adapter: the desktop application's own driver, or the
// Qt-free OpenPort driver meant for the phone applications.
enum class AdapterDriver
{
    kDesktop,
    kPortable,
};

struct GlobalOptions
{
    std::string port_name;
    AdapterDriver driver = AdapterDriver::kDesktop;
    bool json = false;
    bool verbose = false;
    int timeout_ms = 500;
    bool keep_going = false;
    bool no_connect = false;
    // Runs the third-party vendor diagnostic challenge before the bootload
    // session. Required by ROMs carrying that extension, which do not answer
    // a bare 0x10 0x85; stock ROMs must not be sent it.
    bool vendor_ext = false;
    bool script_stdin = false;
    // Prints derived throughput figures alongside each outcome.
    bool stats = false;
    // Writes every request and reply, timestamped, to this file.
    std::string trace_path;
};

// An option that applies to the whole invocation rather than to one step.
// The parser and the script-line rejection in bench_driver both read this
// table, so a new global option cannot be silently accepted -- and then
// ignored -- on a script line.
struct GlobalOptionSpec
{
    std::string_view name;
    bool takes_value = false;
    // `value` is empty unless takes_value.
    Status (*apply)(GlobalOptions& options, std::string_view value) = nullptr;
};

std::span<const GlobalOptionSpec> GlobalOptionTable();

const GlobalOptionSpec *FindGlobalOption(std::string_view token);

struct ParsedCommandLine
{
    GlobalOptions options;
    std::vector<StepSpec> steps;
};

// `args` excludes argv[0]. Global options may appear anywhere; everything else
// is grouped into steps split on kStepSeparator.
Result<ParsedCommandLine> ParseCommandLine(std::span<const std::string_view> args);

// Accepts "0x"-prefixed hex or plain decimal. Rejects empty input, trailing
// junk, and anything exceeding 32 bits.
Result<std::uint32_t> ParseU32(std::string_view text);

// Each token is exactly two hex digits.
Result<bytes::Bytes> ParseHexBytes(std::span<const std::string> tokens);

} // namespace fastecu::bench
