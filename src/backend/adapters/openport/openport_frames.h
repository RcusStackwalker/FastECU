#pragma once
#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <variant>

#include "src/algorithms/protocol/bytes.h"
#include "src/backend/ports/result.h"

namespace fastecu::openport
{

// "ar<kind> <text>\r\n": 'o' acknowledge, 'e' error, 'i' version, and so on.
struct AdapterLine
{
    char kind{};
    std::string text; // trimmed

    bool operator==(const AdapterLine&) const = default;
};

// "ar<channel digit>", a length byte, a type byte, then the body.
struct ChannelFrame
{
    char channel{};
    std::uint8_t type{};
    bytes::Bytes body;

    bool operator==(const ChannelFrame&) const = default;
};

using AdapterEvent = std::variant<AdapterLine, ChannelFrame>;

// Splits the adapter's byte stream into events, however the bytes are chunked.
class FrameParser
{
  public:
    void Append(bytes::ByteView data);
    // nullopt: more bytes are needed. An error discards everything buffered.
    Result<std::optional<AdapterEvent>> Next();
    bool HasPartial() const;
    void Clear();

  private:
    Result<std::optional<AdapterEvent>> NextLine();
    Result<std::optional<AdapterEvent>> NextFrame();
    void Consume(std::size_t count);

    bytes::Bytes buffer_;
};

// Joins channel frames into whole ISO-15765 messages: a 4-byte CAN id and the
// UDS bytes.
class MessageAssembler
{
  public:
    // The message a frame completes, if any. An error discards the message.
    Result<std::optional<bytes::Bytes>> Accept(const ChannelFrame& frame);
    bool HasPartial() const;
    void Clear();

  private:
    Status AppendChunk(bytes::ByteView body);

    bytes::Bytes message_;
    bool started_ = false;
    bool has_chunk_ = false;
};

} // namespace fastecu::openport
