#include "src/backend/adapters/openport/openport_frames.h"

#include <algorithm>
#include <cstddef>
#include <format>
#include <span>
#include <string_view>
#include <utility>

#include "src/backend/protocol/j2534/j2534_constants.h"

namespace fastecu::openport
{
namespace
{

constexpr std::size_t kLineHeaderSize = 3;  // "ar<kind>"
constexpr std::size_t kFrameHeaderSize = 5; // "ar<channel>", length, type
constexpr std::size_t kMaxLineSize = 128;
constexpr std::size_t kMaxMessageSize = kJ2534PassthruMsgDataSize;

constexpr std::size_t kTimestampSize = 4;
constexpr std::size_t kLaterChunkPrefixSize = 8; // the timestamp and the repeated CAN id

enum class FrameType : std::uint8_t
{
    kData = 0x00,
    kFirstFrame = 0x02,
    kEnd = 0x40,
    kStart = 0x80,
};

constexpr bool IsLineKind(bytes::Byte value)
{
    return value >= 'a' && value <= 'z';
}

constexpr bool IsChannel(bytes::Byte value)
{
    return value >= '3' && value <= '6';
}

// Whether `data` is an event header, or could become one with more bytes.
bool MayStartEvent(bytes::ByteView data)
{
    return data[0] == 'a' && (data.size() < 2 || data[1] == 'r') &&
           (data.size() < 3 || IsLineKind(data[2]) || IsChannel(data[2]));
}

std::string Trimmed(bytes::ByteView data)
{
    const std::string text(data.begin(), data.end());
    constexpr std::string_view kSpace = " \t\r\n";
    const std::size_t first = text.find_first_not_of(kSpace);
    if (first == std::string::npos)
    {
        return {};
    }
    return text.substr(first, text.find_last_not_of(kSpace) - first + 1);
}

} // namespace

void FrameParser::Append(bytes::ByteView data)
{
    buffer_.insert(buffer_.end(), data.begin(), data.end());
}

bool FrameParser::HasPartial() const
{
    return !buffer_.empty();
}

void FrameParser::Clear()
{
    buffer_.clear();
}

void FrameParser::Consume(std::size_t count)
{
    buffer_.erase(buffer_.begin(), buffer_.begin() + static_cast<std::ptrdiff_t>(count));
}

Result<std::optional<AdapterEvent>> FrameParser::Next()
{
    std::size_t noise = 0;
    while (noise < buffer_.size() && !MayStartEvent(std::span(buffer_).subspan(noise)))
    {
        ++noise;
    }
    Consume(noise);

    if (buffer_.size() < kLineHeaderSize)
    {
        return std::nullopt;
    }
    return IsChannel(buffer_[2]) ? NextFrame() : NextLine();
}

Result<std::optional<AdapterEvent>> FrameParser::NextLine()
{
    const auto newline = std::ranges::find(buffer_, static_cast<bytes::Byte>('\n'));
    if (const auto length = static_cast<std::size_t>(newline - buffer_.begin()); length > kMaxLineSize)
    {
        Clear();
        return Fail(ErrorKind::kBadResponse, "adapter reply line is too long");
    }
    if (newline == buffer_.end())
    {
        return std::nullopt;
    }
    const auto size = static_cast<std::size_t>(newline - buffer_.begin()) + 1;
    AdapterLine line{.kind = static_cast<char>(buffer_[2]),
                     .text = Trimmed(std::span(buffer_).subspan(kLineHeaderSize, size - kLineHeaderSize))};
    Consume(size);
    return AdapterEvent{std::move(line)};
}

Result<std::optional<AdapterEvent>> FrameParser::NextFrame()
{
    if (buffer_.size() <= kLineHeaderSize)
    {
        return std::nullopt;
    }
    // The length covers the type byte and the body.
    const std::size_t length = buffer_[kLineHeaderSize];
    if (length == 0)
    {
        Clear();
        return Fail(ErrorKind::kBadResponse, "adapter frame has no type");
    }
    const std::size_t size = kFrameHeaderSize - 1 + length;
    if (buffer_.size() < size)
    {
        return std::nullopt;
    }
    const auto body = std::span(buffer_).subspan(kFrameHeaderSize, length - 1);
    ChannelFrame frame{.channel = static_cast<char>(buffer_[2]),
                       .type = buffer_[kFrameHeaderSize - 1],
                       .body = {body.begin(), body.end()}};
    Consume(size);
    return AdapterEvent{std::move(frame)};
}

Status MessageAssembler::AppendChunk(bytes::ByteView body)
{
    const std::size_t prefix = std::min(body.size(), has_chunk_ ? kLaterChunkPrefixSize : kTimestampSize);
    const bytes::ByteView payload = body.subspan(prefix);
    if (message_.size() + payload.size() > kMaxMessageSize)
    {
        Clear();
        return Fail(ErrorKind::kBadResponse, std::format("adapter message exceeds {} bytes", kMaxMessageSize));
    }
    message_.insert(message_.end(), payload.begin(), payload.end());
    return {};
}

Result<std::optional<bytes::Bytes>> MessageAssembler::Accept(const ChannelFrame& frame)
{
    switch (static_cast<FrameType>(frame.type))
    {
    case FrameType::kStart:
        Clear();
        started_ = true;
        return std::nullopt;
    case FrameType::kFirstFrame:
        message_.clear();
        [[fallthrough]];
    case FrameType::kData:
        if (frame.body.size() < kTimestampSize)
        {
            Clear();
            return Fail(ErrorKind::kBadResponse, "adapter data frame has no timestamp");
        }
        if (const Status appended = AppendChunk(frame.body); !appended.has_value())
        {
            return std::unexpected(appended.error());
        }
        started_ = true;
        has_chunk_ = true;
        return std::nullopt;
    case FrameType::kEnd:
    {
        if (const Status appended = AppendChunk(frame.body); !appended.has_value())
        {
            return std::unexpected(appended.error());
        }
        bytes::Bytes message = std::exchange(message_, {});
        Clear();
        if (message.empty())
        {
            return std::nullopt;
        }
        return message;
    }
    default: // transmit echoes and completions
        return std::nullopt;
    }
}

bool MessageAssembler::HasPartial() const
{
    return started_;
}

void MessageAssembler::Clear()
{
    message_.clear();
    started_ = false;
    has_chunk_ = false;
}

} // namespace fastecu::openport
