#include "apps/wire_server/loopback.h"

#include <arpa/inet.h>
#include <netinet/in.h>
#include <sys/socket.h>
#include <sys/time.h>
#include <unistd.h>

#include <array>
#include <future>
#include <optional>
#include <string>
#include <string_view>

#include <gmock/gmock.h>
#include <gtest/gtest.h>

#include "src/algorithms/protocol/bytes.h"
#include "src/backend/ports/testing/result_matchers.h"
#include "src/backend/ports/testing/scripted_byte_pipe.h"

namespace
{

using fastecu::ErrorKind;
using fastecu::FakeClock;
using fastecu::Status;
using fastecu::testing::IsErr;
using fastecu::testing::IsOk;
using fastecu::testing::ScriptedBytePipe;
using wire_server::LoopbackListener;
using wire_server::Relay;
using wire_server::Socket;

bytes::Bytes Raw(std::string_view text)
{
    return {text.begin(), text.end()};
}

// Fails instead of hanging when nothing arrives.
Socket Connect(std::uint16_t port)
{
    Socket client(socket(AF_INET, SOCK_STREAM, 0));
    if (client.Fd() < 0)
    {
        ADD_FAILURE() << "no socket";
        return client;
    }
    const timeval limit{.tv_sec = 5, .tv_usec = 0};
    setsockopt(client.Fd(), SOL_SOCKET, SO_RCVTIMEO, &limit, sizeof(limit));
    sockaddr_in address{};
    address.sin_family = AF_INET;
    address.sin_port = htons(port);
    address.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    EXPECT_EQ(connect(client.Fd(), reinterpret_cast<const sockaddr *>(&address), sizeof(address)), 0);
    return client;
}

void Send(const Socket& client, std::string_view text)
{
    EXPECT_EQ(send(client.Fd(), text.data(), text.size(), 0), static_cast<ssize_t>(text.size()));
}

// Reads until `size` bytes or the end.
std::string Receive(const Socket& client, std::size_t size)
{
    std::string text;
    std::array<char, 64> buffer{};
    while (text.size() < size)
    {
        const ssize_t count = recv(client.Fd(), buffer.data(), buffer.size(), 0);
        if (count <= 0)
        {
            break;
        }
        text.append(buffer.data(), static_cast<std::size_t>(count));
    }
    return text;
}

bool Ended(const Socket& client)
{
    char byte = 0;
    return recv(client.Fd(), &byte, 1, 0) == 0;
}

class LoopbackTest : public ::testing::Test
{
  protected:
    void SetUp() override
    {
        auto listener = LoopbackListener::Open(0);
        ASSERT_THAT(listener, IsOk());
        listener_.emplace(std::move(*listener));
    }

    // Serves the next client on another thread.
    std::future<Status> Serve()
    {
        return std::async(std::launch::async,
                          [this]
                          {
                              return listener_->Accept().and_then([this](Socket client)
                                                                  { return Relay(std::move(client), pipe_); });
                          });
    }

    std::optional<LoopbackListener> listener_;
    FakeClock clock_;
    ScriptedBytePipe pipe_{clock_};
};

TEST_F(LoopbackTest, ListensOnLoopbackOnly)
{
    sockaddr_in address{};
    socklen_t size = sizeof(address);
    ASSERT_EQ(getsockname(listener_->Fd(), reinterpret_cast<sockaddr *>(&address), &size), 0);

    EXPECT_EQ(ntohl(address.sin_addr.s_addr), INADDR_LOOPBACK);
    EXPECT_EQ(ntohs(address.sin_port), listener_->Port());
    EXPECT_NE(listener_->Port(), 0);
}

TEST_F(LoopbackTest, CopiesBytesBothWays)
{
    pipe_.ExpectWrite(Raw("ati\r\n"), {Raw("ari "), Raw("1.0\r\n")});
    std::future<Status> served = Serve();
    {
        const Socket client = Connect(listener_->Port());
        Send(client, "ati\r\n");
        EXPECT_EQ(Receive(client, 9), "ari 1.0\r\n");
    }
    EXPECT_THAT(served.get(), IsOk());
    EXPECT_TRUE(pipe_.Finished());
}

TEST_F(LoopbackTest, PassesOnWhatTheClientSentBeforeLeaving)
{
    pipe_.ExpectWrite(Raw("atz\r\n"));
    Send(Connect(listener_->Port()), "atz\r\n");

    EXPECT_THAT(Serve().get(), IsOk());
    EXPECT_TRUE(pipe_.Finished());
}

TEST_F(LoopbackTest, ClosesTheClientWhenThePipeDisconnects)
{
    pipe_.QueueRead(Raw("last"));
    pipe_.QueueReadError({.kind = ErrorKind::kDisconnected, .detail = "unplugged"});
    std::future<Status> served = Serve();
    const Socket client = Connect(listener_->Port());

    EXPECT_THAT(served.get(), IsErr(ErrorKind::kDisconnected));
    EXPECT_EQ(Receive(client, 4), "last");
    EXPECT_TRUE(Ended(client));
}

TEST_F(LoopbackTest, ServesASecondClientAfterTheFirst)
{
    for (const std::string_view name : {"one", "two"})
    {
        SCOPED_TRACE(name);
        pipe_.ExpectWrite(Raw(name), {Raw(name)});
        std::future<Status> served = Serve();
        {
            const Socket client = Connect(listener_->Port());
            Send(client, name);
            EXPECT_EQ(Receive(client, name.size()), name);
        }
        EXPECT_THAT(served.get(), IsOk());
    }
}

TEST_F(LoopbackTest, APortInUseIsReported)
{
    EXPECT_THAT(LoopbackListener::Open(listener_->Port()), IsErr(ErrorKind::kInvalidConfig));
}

} // namespace
