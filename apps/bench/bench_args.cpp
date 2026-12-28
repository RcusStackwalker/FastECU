#include "apps/bench/bench_args.h"

#include <algorithm>
#include <array>
#include <charconv>
#include <format>
#include <limits>
#include <memory>

#include "src/algorithms/protocol/colt/mitsu_colt_can_protocol.h"

namespace fastecu::bench
{
namespace
{

Result<StepSpec> MakeStep(const std::vector<std::string>& tokens)
{
    if (tokens.empty())
    {
        return Fail(ErrorKind::kInvalidConfig, "empty step");
    }

    std::vector<std::string> args;
    bool destructive_ack = false;
    for (std::size_t index = 1; index < tokens.size(); ++index)
    {
        if (tokens[index] == "--destructive")
        {
            destructive_ack = true;
            continue;
        }
        // Every other token, including upload-routine's own "--from <path>",
        // passes through verbatim as an ordinary step argument -- only
        // --destructive is a flag at this layer.
        args.push_back(tokens[index]);
    }

    const CommandSpec *spec = FindCommand(tokens.front());
    if (spec == nullptr)
    {
        return Fail(ErrorKind::kInvalidConfig, std::format("unknown command: {}", tokens.front()));
    }
    StepSpec step{.id = spec->id, .args = std::move(args), .destructive_ack = destructive_ack};
    // Validated here, at parse time, rather than at execution: a chain whose
    // later step is ungated must fail before the port is opened, not after it
    // has already connected and unlocked.
    if (const Status valid = ValidateAgainstTable(*spec, step); !valid.has_value())
    {
        return std::unexpected(valid.error());
    }
    if (!spec->destructive && destructive_ack)
    {
        return Fail(ErrorKind::kInvalidConfig, std::format("{} is not destructive", spec->name));
    }
    if (spec->id == CommandId::kSend || spec->id == CommandId::kSendRaw)
    {
        const Result<bytes::Bytes> pdu = ParseHexBytes(step.args);
        if (!pdu.has_value())
        {
            return std::unexpected(pdu.error());
        }
        if (mitsu_colt_can::IsDestructiveRequest(*pdu))
        {
            return Fail(ErrorKind::kInvalidConfig,
                        std::format("{} cannot bypass a named destructive command", spec->name));
        }
    }

    return step;
}

// The flag is the template argument so each boolean option stays one table row.
template <bool GlobalOptions::*Flag> Status SetFlag(GlobalOptions& options, std::string_view)
{
    options.*Flag = true;
    return {};
}

Status ApplyPortOption(GlobalOptions& options, std::string_view value)
{
    options.port_name = value;
    return {};
}

Status SetDriver(GlobalOptions& options, std::string_view value)
{
    if (value == "desktop")
    {
        options.driver = AdapterDriver::kDesktop;
        return {};
    }
    if (value == "portable")
    {
        options.driver = AdapterDriver::kPortable;
        return {};
    }
    return Fail(ErrorKind::kInvalidConfig, std::format("--driver must be desktop or portable, not {}", value));
}

Status SetTimeout(GlobalOptions& options, std::string_view value)
{
    const Result<std::uint32_t> timeout = ParseU32(value);
    if (!timeout.has_value())
    {
        return std::unexpected(timeout.error());
    }
    if (*timeout > std::numeric_limits<std::uint16_t>::max())
    {
        return Fail(ErrorKind::kInvalidConfig, "timeout must not exceed 65535 ms");
    }
    options.timeout_ms = static_cast<int>(*timeout);
    return {};
}

Status SetTrace(GlobalOptions& options, std::string_view value)
{
    options.trace_path = value;
    return {};
}

Status SetScript(GlobalOptions& options, std::string_view value)
{
    if (value != "-")
    {
        return Fail(ErrorKind::kInvalidConfig, "--script only accepts '-' (stdin)");
    }
    options.script_stdin = true;
    return {};
}

// The option's value argument, consumed from `args` and advancing `index` past
// it. Empty for a flag.
Result<std::string_view> GlobalOptionValue(const GlobalOptionSpec& option, std::span<const std::string_view> args,
                                           std::size_t& index)
{
    if (!option.takes_value)
    {
        return std::string_view{};
    }
    if (index + 1 >= args.size())
    {
        return Fail(ErrorKind::kInvalidConfig, std::format("{} needs a value", args[index]));
    }
    return args[++index];
}

constexpr std::array kGlobalOptions{
    GlobalOptionSpec{.name = "--json", .apply = SetFlag<&GlobalOptions::json>},
    GlobalOptionSpec{.name = "--verbose", .apply = SetFlag<&GlobalOptions::verbose>},
    GlobalOptionSpec{.name = "--keep-going", .apply = SetFlag<&GlobalOptions::keep_going>},
    GlobalOptionSpec{.name = "--no-connect", .apply = SetFlag<&GlobalOptions::no_connect>},
    GlobalOptionSpec{.name = "--vendor-ext", .apply = SetFlag<&GlobalOptions::vendor_ext>},
    GlobalOptionSpec{.name = "--stats", .apply = SetFlag<&GlobalOptions::stats>},
    GlobalOptionSpec{.name = "--port", .takes_value = true, .apply = ApplyPortOption},
    GlobalOptionSpec{.name = "--driver", .takes_value = true, .apply = SetDriver},
    GlobalOptionSpec{.name = "--timeout", .takes_value = true, .apply = SetTimeout},
    GlobalOptionSpec{.name = "--trace", .takes_value = true, .apply = SetTrace},
    GlobalOptionSpec{.name = "--script", .takes_value = true, .apply = SetScript},
};

} // namespace

std::span<const GlobalOptionSpec> GlobalOptionTable()
{
    return kGlobalOptions;
}

const GlobalOptionSpec *FindGlobalOption(std::string_view token)
{
    const auto match = std::ranges::find(kGlobalOptions, token, &GlobalOptionSpec::name);
    return match == kGlobalOptions.end() ? nullptr : std::to_address(match);
}

Result<std::uint32_t> ParseU32(std::string_view text)
{
    int base = 10;
    if (text.starts_with("0x") || text.starts_with("0X"))
    {
        base = 16;
        text.remove_prefix(2);
    }
    if (text.empty())
    {
        return Fail(ErrorKind::kInvalidConfig, "empty number");
    }

    std::uint64_t value = 0;
    const auto *const end = text.data() + text.size();
    // NOLINTNEXTLINE(bugprone-suspicious-stringview-data-usage) -- from_chars takes [first,last); end has the length.
    const auto [stopped, error] = std::from_chars(text.data(), end, value, base);
    if (error != std::errc{} || stopped != end)
    {
        return Fail(ErrorKind::kInvalidConfig, std::format("not a number: {}", text));
    }
    if (value > 0xFFFFFFFFULL)
    {
        return Fail(ErrorKind::kInvalidConfig, std::format("does not fit in 32 bits: {}", text));
    }
    return static_cast<std::uint32_t>(value);
}

Result<bytes::Bytes> ParseHexBytes(std::span<const std::string> tokens)
{
    bytes::Bytes out;
    out.reserve(tokens.size());
    for (const std::string& token : tokens)
    {
        if (token.size() != 2)
        {
            return Fail(ErrorKind::kInvalidConfig, std::format("not a hex byte: {}", token));
        }
        std::uint32_t value = 0;
        const auto *const end = token.data() + token.size();
        const auto [stopped, error] = std::from_chars(token.data(), end, value, 16);
        if (error != std::errc{} || stopped != end)
        {
            return Fail(ErrorKind::kInvalidConfig, std::format("not a hex byte: {}", token));
        }
        out.push_back(static_cast<bytes::Byte>(value));
    }
    return out;
}

Result<ParsedCommandLine> ParseCommandLine(std::span<const std::string_view> args)
{
    ParsedCommandLine parsed;
    std::vector<std::vector<std::string>> groups{{}};

    for (std::size_t index = 0; index < args.size(); ++index)
    {
        const std::string_view arg = args[index];
        if (arg == kStepSeparator)
        {
            groups.emplace_back();
            continue;
        }
        if (const GlobalOptionSpec *const option = FindGlobalOption(arg); option != nullptr)
        {
            const Result<std::string_view> value = GlobalOptionValue(*option, args, index);
            if (!value.has_value())
            {
                return std::unexpected(value.error());
            }
            if (const Status applied = option->apply(parsed.options, *value); !applied.has_value())
            {
                return std::unexpected(applied.error());
            }
            continue;
        }

        groups.back().emplace_back(arg);
    }
    if (parsed.options.script_stdin)
    {
        // Steps come from stdin instead; main.cpp re-enters parse_command_line
        // per line. Any step tokens on the command line would be ambiguous.
        for (const std::vector<std::string>& group : groups)
        {
            if (!group.empty())
            {
                return Fail(ErrorKind::kInvalidConfig, "--script - takes no steps on the command line");
            }
        }
        return parsed;
    }

    for (const std::vector<std::string>& group : groups)
    {
        Result<StepSpec> step = MakeStep(group);
        if (!step.has_value())
        {
            return std::unexpected(step.error());
        }
        parsed.steps.push_back(std::move(*step));
    }
    if (parsed.steps.empty())
    {
        return Fail(ErrorKind::kInvalidConfig, "no steps given");
    }
    // main.cpp handles `ports` before any transport exists, which only works
    // if it is the sole step: chaining it with a step that needs a session
    // would otherwise open the device just to run a command that promises
    // never to.
    if (parsed.steps.size() > 1 &&
        std::ranges::any_of(parsed.steps, [](const StepSpec& step) { return step.id == CommandId::kPorts; }))
    {
        return Fail(ErrorKind::kInvalidConfig, "ports cannot be chained with other commands");
    }
    return parsed;
}

} // namespace fastecu::bench
