#pragma once
#include <string>
#include <string_view>

#include "apps/bench/bench_types.h"
#include "src/backend/ports/error.h"

namespace fastecu::bench
{

// `text` with every control character written as its JSON escape (\n, \u001b).
// Operator input reaches messages verbatim, so this keeps it from forging a
// line or driving the terminal. Quotes and backslashes are left alone.
std::string EscapeControlCharacters(std::string_view text);

// Human-readable rendering: one step per block, first/last tx/rx as spaced hex.
// With `stats`, appends an indented derived-throughput line.
std::string FormatText(const CommandOutcome& outcome, bool stats = false);

// One flat JSON object per step, including first/last traffic, count and
// elapsed time. Hex has no separators so an agent can slice it directly.
// Emitted on stdout; all logging goes to stderr. With `stats`, adds
// "bytes_per_s" and "ms_per_exchange" -- each omitted when its inputs are
// absent, so a missing key means "not measurable", never "zero".
std::string FormatJson(const CommandOutcome& outcome, bool stats = false);

// Distinct non-zero code per ErrorKind so an agent branches on the exit status
// without parsing prose. 0 is reserved for success.
int ExitCodeFor(ErrorKind kind);

} // namespace fastecu::bench
