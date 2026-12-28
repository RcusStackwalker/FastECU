#include "apps/bench/bench_format.h"

#include <cmath>
#include <format>
#include <iterator>
#include <optional>
#include <ranges>
#include <string>
#include <string_view>
#include <vector>

namespace fastecu::bench
{
namespace
{

std::string PackedHex(bytes::ByteView data)
{
    std::string out;
    out.reserve(data.size() * 2);
    for (const bytes::Byte byte : data)
    {
        std::format_to(std::back_inserter(out), "{:02x}", byte);
    }
    return out;
}

void AppendControlEscaped(std::string& out, char character)
{
    switch (character)
    {
    case '\n':
        out += "\\n";
        return;
    case '\r':
        out += "\\r";
        return;
    case '\t':
        out += "\\t";
        return;
    case '\b':
        out += "\\b";
        return;
    case '\f':
        out += "\\f";
        return;
    default:
        break;
    }
    // Cast through unsigned char first: char may be signed, and a negative
    // value would break the `< 0x20` test and the hex formatting below.
    if (const auto byte = static_cast<unsigned char>(character); byte < 0x20 || byte == 0x7F)
    {
        out += std::format("\\u{:04x}", byte);
        return;
    }
    out += character;
}

std::string JsonEscaped(std::string_view text)
{
    std::string out;
    out.reserve(text.size());
    for (const char character : text)
    {
        if (character == '"' || character == '\\')
        {
            out += '\\';
        }
        AppendControlEscaped(out, character);
    }
    return out;
}

std::optional<double> BytesPerSecond(const CommandOutcome& outcome)
{
    if (outcome.data.empty() || outcome.elapsed_ms == 0)
    {
        return std::nullopt;
    }
    return static_cast<double>(outcome.data.size()) * 1000.0 / static_cast<double>(outcome.elapsed_ms);
}

std::optional<double> MsPerExchange(const CommandOutcome& outcome)
{
    if (outcome.exchange_count == 0)
    {
        return std::nullopt;
    }
    return static_cast<double>(outcome.elapsed_ms) / static_cast<double>(outcome.exchange_count);
}

} // namespace

std::string EscapeControlCharacters(std::string_view text)
{
    std::string out;
    out.reserve(text.size());
    for (const char character : text)
    {
        AppendControlEscaped(out, character);
    }
    return out;
}

std::string FormatText(const CommandOutcome& outcome, bool stats)
{
    std::string out = std::format("{}\n", EscapeControlCharacters(outcome.step));
    out += std::format("  {} {} ({} ms)\n", outcome.exchange_count,
                       outcome.exchange_count == 1 ? "exchange" : "exchanges", outcome.elapsed_ms);
    if (outcome.exchange_count > 0)
    {
        out += std::format("  TX first {}\n", bytes::ToHex(outcome.tx));
        out += std::format("  RX first {}\n", bytes::ToHex(outcome.rx));
        out += std::format("  TX last {}\n", bytes::ToHex(outcome.last_tx));
        out += std::format("  RX last {}\n", bytes::ToHex(outcome.last_rx));
    }
    if (!outcome.data.empty())
    {
        out += std::format("  DATA {}\n", bytes::ToHex(outcome.data));
    }
    if (!outcome.note.empty())
    {
        out += std::format("  {}\n", EscapeControlCharacters(outcome.note));
    }
    if (outcome.vbatt.has_value())
    {
        out += std::format("  battery {:.3f} V\n", *outcome.vbatt);
    }
    if (stats)
    {
        std::vector<std::string> figures;
        if (const std::optional<double> rate = BytesPerSecond(outcome); rate.has_value())
        {
            figures.push_back(std::format("{:.1f} bytes/s", *rate));
        }
        if (const std::optional<double> per_exchange = MsPerExchange(outcome); per_exchange.has_value())
        {
            figures.push_back(std::format("{:.1f} ms/exchange", *per_exchange));
        }
        if (!figures.empty())
        {
            out += std::format("  {}\n", figures | std::views::join_with(std::string_view(", ")) |
                                             std::ranges::to<std::string>());
        }
    }
    out += outcome.ok ? std::format("  ok ({} ms)\n", outcome.elapsed_ms)
                      : std::format("  FAIL ({}) {}\n",
                                    outcome.error_kind.has_value() ? ToString(*outcome.error_kind) : "Internal",
                                    EscapeControlCharacters(outcome.error_detail));
    return out;
}

std::string FormatJson(const CommandOutcome& outcome, bool stats)
{
    std::string out = std::format(
        R"({{"step":"{}","exchanges":{},"tx":"{}","rx":"{}","last_tx":"{}","last_rx":"{}","data":"{}","ms":{},"ok":{})",
        JsonEscaped(outcome.step), outcome.exchange_count, PackedHex(outcome.tx), PackedHex(outcome.rx),
        PackedHex(outcome.last_tx), PackedHex(outcome.last_rx), PackedHex(outcome.data), outcome.elapsed_ms,
        outcome.ok ? "true" : "false");
    if (outcome.vbatt.has_value() && std::isfinite(*outcome.vbatt))
    {
        out += std::format(R"(,"vbatt":{:.3f})", *outcome.vbatt);
    }
    if (!outcome.note.empty())
    {
        out += std::format(R"(,"note":"{}")", JsonEscaped(outcome.note));
    }
    if (outcome.error_kind.has_value())
    {
        out += std::format(R"(,"error_kind":"{}","error_detail":"{}")", ToString(*outcome.error_kind),
                           JsonEscaped(outcome.error_detail));
    }
    if (stats)
    {
        if (const std::optional<double> rate = BytesPerSecond(outcome); rate.has_value())
        {
            out += std::format(R"(,"bytes_per_s":{:.1f})", *rate);
        }
        if (const std::optional<double> per_exchange = MsPerExchange(outcome); per_exchange.has_value())
        {
            out += std::format(R"(,"ms_per_exchange":{:.1f})", *per_exchange);
        }
    }
    out += "}";
    return out;
}

int ExitCodeFor(ErrorKind kind)
{
    switch (kind)
    {
    case ErrorKind::kInvalidConfig:
        return 2;
    case ErrorKind::kTimeout:
        return 3;
    case ErrorKind::kDisconnected:
        return 4;
    case ErrorKind::kBadResponse:
        return 5;
    case ErrorKind::kCancelled:
        return 6;
    case ErrorKind::kUnsupported:
        return 7;
    case ErrorKind::kInternal:
        return 8;
    }
    return 8;
}

} // namespace fastecu::bench
