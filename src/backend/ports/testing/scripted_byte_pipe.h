#pragma once
#include <algorithm>
#include <deque>
#include <optional>
#include <utility>
#include <variant>
#include <vector>

#include <gtest/gtest.h>

#include "src/algorithms/protocol/bytes.h"
#include "src/backend/ports/byte_pipe.h"
#include "src/backend/ports/manual_cancellation_token.h"
#include "src/backend/ports/testing/fake_clock.h"

namespace fastecu::testing
{

// An adapter that expects exact writes in order and answers with scripted
// chunks. A read with nothing queued spends its whole timeout on `clock`.
class ScriptedBytePipe final : public IBytePipe
{
  public:
    explicit ScriptedBytePipe(FakeClock& clock) : clock_(clock)
    {
    }

    // The next write must equal `expected`; its replies become readable chunks.
    void ExpectWrite(bytes::Bytes expected, std::vector<bytes::Bytes> replies = {})
    {
        expected_.push_back({std::move(expected), std::move(replies)});
    }
    void QueueRead(bytes::Bytes chunk)
    {
        reads_.emplace_back(std::move(chunk));
    }
    void QueueReadError(Error error)
    {
        reads_.emplace_back(std::move(error));
    }
    // Refuses one write, leaving the expected writes as they were.
    void FailNextWrite(Error error)
    {
        write_error_ = std::move(error);
    }
    // Every expected write was seen.
    bool Finished() const
    {
        return expected_.empty();
    }

    Result<std::size_t> Read(std::span<std::uint8_t> buffer, std::chrono::milliseconds timeout) override
    {
        if (reads_.empty())
        {
            return clock_.Sleep(timeout, never_).transform([] { return std::size_t{0}; });
        }
        if (Error *error = std::get_if<Error>(&reads_.front()))
        {
            Error result = std::move(*error);
            reads_.pop_front();
            return std::unexpected(std::move(result));
        }
        auto& chunk = std::get<bytes::Bytes>(reads_.front());
        const std::size_t count = std::min(buffer.size(), chunk.size());
        const auto end = chunk.begin() + static_cast<std::ptrdiff_t>(count);
        std::copy(chunk.begin(), end, buffer.begin());
        chunk.erase(chunk.begin(), end);
        if (chunk.empty())
        {
            reads_.pop_front();
        }
        return count;
    }

    Status Write(std::span<const std::uint8_t> data, std::chrono::milliseconds /*timeout*/) override
    {
        if (write_error_.has_value())
        {
            return std::unexpected(*std::exchange(write_error_, std::nullopt));
        }
        if (expected_.empty())
        {
            ADD_FAILURE() << "unexpected write: " << bytes::ToHex(data);
            return {};
        }
        Exchange exchange = std::move(expected_.front());
        expected_.pop_front();
        EXPECT_EQ(bytes::ToHex(data), bytes::ToHex(exchange.expected));
        for (bytes::Bytes& reply : exchange.replies)
        {
            QueueRead(std::move(reply));
        }
        return {};
    }

  private:
    struct Exchange
    {
        bytes::Bytes expected;
        std::vector<bytes::Bytes> replies;
    };

    FakeClock& clock_;
    ManualCancellationToken never_;
    std::deque<Exchange> expected_;
    std::deque<std::variant<bytes::Bytes, Error>> reads_;
    std::optional<Error> write_error_;
};

} // namespace fastecu::testing
