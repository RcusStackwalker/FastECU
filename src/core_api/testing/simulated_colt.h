#pragma once
#include <cstdint>
#include <deque>
#include <functional>
#include <map>
#include <string>
#include <vector>

namespace core_api_testing
{

// An OpenPort 2.0 with a Colt bootloader behind it, driven through the bytes a
// native app's pipe carries. It includes no core header on purpose: it states
// the wire behaviour any implementation of fastecu_core.h must work with.
class SimulatedColt
{
  public:
    // `flash` is all 512 KiB. An erase clears 0x8000 up to `capacity`.
    SimulatedColt(std::vector<std::uint8_t> flash, std::uint32_t capacity);

    // The host's pipe_read and pipe_write.
    std::int32_t Read(std::uint8_t *buffer, std::uint32_t capacity, std::uint32_t timeout_ms);
    std::int32_t Write(const std::uint8_t *data, std::uint32_t size);

    // Called with the service id of each request before it is answered.
    void OnRequest(std::function<void(std::uint8_t sid)> hook);
    void RejectService(std::uint8_t sid, std::uint8_t nrc);
    // Every later read and write fails, as after an unplug.
    void Disconnect();

    const std::vector<std::uint8_t>& Flash() const;
    int Requests() const;
    int Erases() const;
    // The adapter was told to close its channel and then to reset.
    bool AdapterClosed() const;

  private:
    using Payload = std::vector<std::uint8_t>;

    struct Block
    {
        std::uint32_t address = 0;
        std::uint32_t size = 0;
        Payload data;
    };

    bool TakeCommand();
    void RunCommand(const std::string& command);
    void Answer(const Payload& request);
    Payload Respond(const Payload& request);
    Payload SecurityAccess(const Payload& request) const;
    Payload ReadMemory(const Payload& request) const;
    Payload StartBlock(const Payload& request);
    Payload AppendBlock(const Payload& request);
    Payload Routine(const Payload& request);
    Payload CommitBlock();
    Payload Erase();
    void SendLine(const std::string& line);
    void SendFrame(std::uint8_t type, const Payload& body);
    void SendMessage(const Payload& response);

    std::vector<std::uint8_t> flash_;
    std::uint32_t capacity_;
    Payload input_;
    std::deque<std::uint8_t> output_;
    std::function<void(std::uint8_t)> on_request_;
    std::map<std::uint8_t, std::uint8_t> rejected_;
    Block block_; // being received
    Block data_;  // received, waiting for its checksum
    bool disconnected_ = false;
    bool unlocked_ = false;
    bool erased_ = false;
    bool channel_closed_ = false;
    bool reset_ = false;
    int requests_ = 0;
    int erases_ = 0;
};

} // namespace core_api_testing
