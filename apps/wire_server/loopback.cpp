#include "apps/wire_server/loopback.h"

#include <arpa/inet.h>
#include <netinet/in.h>
#include <poll.h>
#include <sys/socket.h>
#include <unistd.h>

#include <array>
#include <cerrno>
#include <chrono>
#include <format>
#include <span>
#include <string_view>
#include <system_error>

namespace wire_server
{
namespace
{

using fastecu::ErrorKind;
using fastecu::Fail;
using fastecu::Result;
using fastecu::Status;

// Short, because a request from the client waits for the read to end.
constexpr std::chrono::milliseconds kReadTimeout{2};
constexpr std::chrono::milliseconds kWriteTimeout{1000};

// A client that has left makes send() fail instead of raising SIGPIPE.
#ifdef MSG_NOSIGNAL
constexpr int kSendFlags = MSG_NOSIGNAL;
#else
constexpr int kSendFlags = 0;
#endif

std::unexpected<fastecu::Error> SocketFailure(ErrorKind kind, std::string_view action)
{
    return Fail(kind, std::format("cannot {}: {}", action, std::generic_category().message(errno)));
}

bool Readable(const Socket& socket)
{
    pollfd entry{.fd = socket.Fd(), .events = POLLIN, .revents = 0};
    return poll(&entry, 1, 0) > 0;
}

bool SendAll(const Socket& socket, std::span<const std::uint8_t> data)
{
    while (!data.empty())
    {
        const ssize_t count = send(socket.Fd(), data.data(), data.size(), kSendFlags);
        if (count <= 0)
        {
            return false;
        }
        data = data.subspan(static_cast<std::size_t>(count));
    }
    return true;
}

} // namespace

Socket::~Socket()
{
    if (fd_ >= 0)
    {
        close(fd_);
    }
}

Socket::Socket(Socket&& other) noexcept : fd_(std::exchange(other.fd_, -1))
{
}

Result<LoopbackListener> LoopbackListener::Open(std::uint16_t port)
{
    Socket listener(socket(AF_INET, SOCK_STREAM, 0));
    if (listener.Fd() < 0)
    {
        return SocketFailure(ErrorKind::kInternal, "create a socket");
    }
    const int on = 1;
    setsockopt(listener.Fd(), SOL_SOCKET, SO_REUSEADDR, &on, sizeof(on));
    sockaddr_in address{};
    address.sin_family = AF_INET;
    address.sin_port = htons(port);
    address.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    socklen_t size = sizeof(address);
    if (auto *const generic = reinterpret_cast<sockaddr *>(&address); bind(listener.Fd(), generic, size) != 0 ||
                                                                      listen(listener.Fd(), 1) != 0 ||
                                                                      getsockname(listener.Fd(), generic, &size) != 0)
    {
        return SocketFailure(ErrorKind::kInvalidConfig, std::format("listen on port {}", port));
    }
    return LoopbackListener(std::move(listener), ntohs(address.sin_port));
}

Result<Socket> LoopbackListener::Accept() const
{
    while (true)
    {
        if (Socket client(accept(socket_.Fd(), nullptr, nullptr)); client.Fd() >= 0)
        {
#ifdef SO_NOSIGPIPE
            const int on = 1;
            setsockopt(client.Fd(), SOL_SOCKET, SO_NOSIGPIPE, &on, sizeof(on));
#endif
            return client;
        }
        if (errno != EINTR && errno != ECONNABORTED)
        {
            return SocketFailure(ErrorKind::kInternal, "accept a client");
        }
    }
}

Status Relay(Socket client, fastecu::IBytePipe& pipe)
{
    std::array<std::uint8_t, 4096> buffer{};
    while (true)
    {
        if (Readable(client))
        {
            const ssize_t count = recv(client.Fd(), buffer.data(), buffer.size(), 0);
            if (count <= 0)
            {
                return {};
            }
            const auto data = std::span(buffer).first(static_cast<std::size_t>(count));
            if (Status written = pipe.Write(data, kWriteTimeout); !written.has_value())
            {
                return written;
            }
        }
        const Result<std::size_t> count = pipe.Read(buffer, kReadTimeout);
        if (!count.has_value())
        {
            return std::unexpected(count.error());
        }
        if (!SendAll(client, std::span(buffer).first(*count)))
        {
            return {};
        }
    }
}

} // namespace wire_server
