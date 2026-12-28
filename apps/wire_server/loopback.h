#pragma once
#include <cstdint>
#include <utility>

#include "src/backend/ports/byte_pipe.h"
#include "src/backend/ports/result.h"

namespace wire_server
{

// Owns one socket.
class Socket
{
  public:
    explicit Socket(int fd) : fd_(fd)
    {
    }
    ~Socket();
    Socket(Socket&& other) noexcept;
    Socket(const Socket&) = delete;
    Socket& operator=(const Socket&) = delete;
    Socket& operator=(Socket&&) = delete;

    int Fd() const
    {
        return fd_;
    }

  private:
    int fd_;
};

// Listens on 127.0.0.1 only, so nothing outside this computer can reach the
// adapter behind it. An Android emulator reaches it through `adb reverse`.
class LoopbackListener
{
  public:
    // Port 0 picks a free one.
    static fastecu::Result<LoopbackListener> Open(std::uint16_t port);

    std::uint16_t Port() const
    {
        return port_;
    }
    int Fd() const
    {
        return socket_.Fd();
    }
    // Waits for the next client.
    fastecu::Result<Socket> Accept() const;

  private:
    LoopbackListener(Socket socket, std::uint16_t port) : socket_(std::move(socket)), port_(port)
    {
    }

    Socket socket_;
    std::uint16_t port_;
};

// Copies bytes both ways on this thread. Succeeds when the client leaves, after
// passing on everything it sent; fails when the pipe does.
fastecu::Status Relay(Socket client, fastecu::IBytePipe& pipe);

} // namespace wire_server
