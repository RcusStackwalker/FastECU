#include "src/core_api/testing/simulated_colt.h"

#include <algorithm>
#include <chrono>
#include <cstddef>
#include <iterator>
#include <numeric>
#include <thread>
#include <utility>

namespace core_api_testing
{
namespace
{

using Bytes = std::vector<std::uint8_t>;

constexpr std::uint32_t kUserspaceStart = 0x8000;
constexpr std::uint32_t kTopStart = 0x60000;
constexpr std::uint32_t kTopSize = 0x20000;
constexpr std::uint32_t kChecksumAddress = 0x200000;
constexpr std::size_t kMaxChunk = 200;

const Bytes kTimestamp{0x00, 0x01, 0x02, 0x03};
const Bytes kReplyId{0x00, 0x00, 0x07, 0xe8};

std::uint32_t ReadU24(const Bytes& bytes, std::size_t offset)
{
    return (std::uint32_t{bytes.at(offset)} << 16U) | (std::uint32_t{bytes.at(offset + 1)} << 8U) |
           std::uint32_t{bytes.at(offset + 2)};
}

Bytes Joined(Bytes head, const Bytes& tail)
{
    head.insert(head.end(), tail.begin(), tail.end());
    return head;
}

Bytes Negative(std::uint8_t sid, std::uint8_t nrc)
{
    return {0x7f, sid, nrc};
}

} // namespace

SimulatedColt::SimulatedColt(std::vector<std::uint8_t> flash, std::uint32_t capacity)
    : flash_(std::move(flash)), capacity_(capacity)
{
}

std::int32_t SimulatedColt::Read(std::uint8_t *buffer, std::uint32_t capacity, std::uint32_t timeout_ms)
{
    if (disconnected_)
    {
        return -1;
    }
    if (output_.empty())
    {
        std::this_thread::sleep_for(std::chrono::milliseconds(std::min(timeout_ms, 5U)));
        return 0;
    }
    const std::size_t count = std::min<std::size_t>(capacity, output_.size());
    const auto end = output_.begin() + static_cast<std::ptrdiff_t>(count);
    std::copy(output_.begin(), end, buffer);
    output_.erase(output_.begin(), end);
    return static_cast<std::int32_t>(count);
}

std::int32_t SimulatedColt::Write(const std::uint8_t *data, std::uint32_t size)
{
    if (disconnected_)
    {
        return -1;
    }
    input_.insert(input_.end(), data, data + size);
    while (!disconnected_ && TakeCommand())
    {
    }
    return 0;
}

void SimulatedColt::OnRequest(std::function<void(std::uint8_t sid)> hook)
{
    on_request_ = std::move(hook);
}

void SimulatedColt::RejectService(std::uint8_t sid, std::uint8_t nrc)
{
    rejected_[sid] = nrc;
}

void SimulatedColt::Disconnect()
{
    disconnected_ = true;
}

const std::vector<std::uint8_t>& SimulatedColt::Flash() const
{
    return flash_;
}

int SimulatedColt::Requests() const
{
    return requests_;
}

int SimulatedColt::Erases() const
{
    return erases_;
}

bool SimulatedColt::AdapterClosed() const
{
    return channel_closed_ && reset_;
}

// One "at...\r\n" line, and for att and atf the bytes it announces.
bool SimulatedColt::TakeCommand()
{
    const auto end = std::ranges::find(input_, std::uint8_t{'\n'});
    if (end == input_.end())
    {
        return false;
    }
    std::string command(input_.begin(), end);
    std::erase(command, '\r');
    std::size_t extra = 0;
    if (command.starts_with("atf"))
    {
        extra = 12;
    }
    else if (command.starts_with("att"))
    {
        extra = std::stoul(command.substr(command.find(' ')));
    }
    const std::size_t line = static_cast<std::size_t>(std::distance(input_.begin(), end)) + 1;
    if (input_.size() < line + extra)
    {
        return false;
    }
    const auto body = input_.begin() + static_cast<std::ptrdiff_t>(line);
    const Payload message(body, body + static_cast<std::ptrdiff_t>(extra));
    input_.erase(input_.begin(), body + static_cast<std::ptrdiff_t>(extra));
    if (command.starts_with("att"))
    {
        Answer(message);
    }
    else
    {
        RunCommand(command);
    }
    return true;
}

void SimulatedColt::RunCommand(const std::string& command)
{
    if (command.empty())
    {
        return;
    }
    channel_closed_ = channel_closed_ || command == "atc6";
    reset_ = reset_ || (channel_closed_ && command == "atz");
    SendLine(command == "ati" ? "ari simulated 1.0" : "aro");
}

void SimulatedColt::Answer(const Payload& request)
{
    SendLine("aro");
    const Payload uds(request.begin() + 4, request.end()); // after the CAN id
    ++requests_;
    if (on_request_)
    {
        on_request_(uds.at(0));
    }
    if (const auto rejection = rejected_.find(uds.at(0)); rejection != rejected_.end())
    {
        SendMessage(Negative(rejection->first, rejection->second));
        return;
    }
    SendMessage(Respond(uds));
}

SimulatedColt::Payload SimulatedColt::Respond(const Payload& request)
{
    switch (request.at(0))
    {
    case 0x10:
        return {0x50, request.at(1)};
    case 0x27:
        return SecurityAccess(request);
    case 0x23:
        return ReadMemory(request);
    case 0x34:
        return StartBlock(request);
    case 0x36:
        return AppendBlock(request);
    case 0x3b:
        unlocked_ = true;
        return {0x7b, 0x9a};
    case 0x31:
        return Routine(request);
    default:
        return Negative(request.at(0), 0x11);
    }
}

SimulatedColt::Payload SimulatedColt::SecurityAccess(const Payload& request) const
{
    if (request.at(1) == 0x05)
    {
        return {0x67, 0x05, 0x12, 0x34, 0x00, 0x00};
    }
    const Payload key{0x27, 0x06, 0x9f, 0x72, 0x06, 0x06};
    return request == key ? Payload{0x67, 0x06, 0x34} : Negative(0x27, 0x35);
}

SimulatedColt::Payload SimulatedColt::ReadMemory(const Payload& request) const
{
    const std::size_t address = ReadU24(request, 1);
    const std::size_t length = request.at(4);
    if (address + length > flash_.size())
    {
        return Negative(0x23, 0x31);
    }
    const auto start = flash_.begin() + static_cast<std::ptrdiff_t>(address);
    return Joined({0x63}, Payload(start, start + static_cast<std::ptrdiff_t>(length)));
}

SimulatedColt::Payload SimulatedColt::StartBlock(const Payload& request)
{
    block_ = {.address = ReadU24(request, 1), .size = ReadU24(request, 5), .data = {}};
    return {0x74, 0x01, 0x01};
}

SimulatedColt::Payload SimulatedColt::AppendBlock(const Payload& request)
{
    if (block_.address == kUserspaceStart && !erased_)
    {
        return Negative(0x36, 0x22);
    }
    block_.data.insert(block_.data.end(), request.begin() + 1, request.end());
    if (block_.address != kChecksumAddress)
    {
        data_ = block_;
    }
    return {0x76};
}

SimulatedColt::Payload SimulatedColt::Routine(const Payload& request)
{
    return request.at(1) == 0xe0 ? Erase() : CommitBlock();
}

SimulatedColt::Payload SimulatedColt::CommitBlock()
{
    const std::uint32_t sum = std::accumulate(data_.data.begin(), data_.data.end(), std::uint32_t{0}) & 0xffffU;
    const Payload expected{static_cast<std::uint8_t>(sum >> 8U), static_cast<std::uint8_t>(sum & 0xffU)};
    if (block_.data != expected || data_.data.size() != data_.size)
    {
        return {0x71, 0xe1, 0x01};
    }
    if (data_.address == kUserspaceStart)
    {
        const std::uint32_t target = data_.size == kTopSize ? kTopStart : kUserspaceStart;
        std::ranges::copy(data_.data, flash_.begin() + static_cast<std::ptrdiff_t>(target));
    }
    return {0x71, 0xe1, 0x00, 0xff, 0xff, 0xff};
}

SimulatedColt::Payload SimulatedColt::Erase()
{
    if (!unlocked_)
    {
        return Negative(0x31, 0x22);
    }
    SendMessage(Negative(0x31, 0x78));
    std::fill(flash_.begin() + static_cast<std::ptrdiff_t>(kUserspaceStart),
              flash_.begin() + static_cast<std::ptrdiff_t>(capacity_), std::uint8_t{0xff});
    erased_ = true;
    ++erases_;
    return {0x71, 0xe0, 0x00};
}

void SimulatedColt::SendLine(const std::string& line)
{
    output_.insert(output_.end(), line.begin(), line.end());
    output_.push_back('\r');
    output_.push_back('\n');
}

void SimulatedColt::SendFrame(std::uint8_t type, const Payload& body)
{
    const std::string prefix = "ar6";
    output_.insert(output_.end(), prefix.begin(), prefix.end());
    output_.push_back(static_cast<std::uint8_t>(body.size() + 1));
    output_.push_back(type);
    output_.insert(output_.end(), body.begin(), body.end());
}

// Start, chunks that each repeat the CAN id, end.
void SimulatedColt::SendMessage(const Payload& response)
{
    SendFrame(0x80, kTimestamp);
    for (std::size_t offset = 0; offset < response.size(); offset += kMaxChunk)
    {
        const std::size_t size = std::min(kMaxChunk, response.size() - offset);
        const auto start = response.begin() + static_cast<std::ptrdiff_t>(offset);
        SendFrame(0x00,
                  Joined(Joined(kTimestamp, kReplyId), Payload(start, start + static_cast<std::ptrdiff_t>(size))));
    }
    SendFrame(0x40, kTimestamp);
}

} // namespace core_api_testing
