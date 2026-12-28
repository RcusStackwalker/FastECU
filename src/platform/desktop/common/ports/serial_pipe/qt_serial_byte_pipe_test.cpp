#include "src/platform/desktop/common/ports/serial_pipe/qt_serial_byte_pipe.h"

#include <array>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <numeric>
#include <string>
#include <vector>

#include <gmock/gmock.h>
#include <gtest/gtest.h>

#if defined(__linux__)
#include <pty.h> // openpty
#else
#include <util.h> // openpty
#endif
#include <poll.h>
#include <unistd.h>

#include "src/backend/ports/testing/result_matchers.h"
#include "src/platform/desktop/common/testing/core_application_environment.h"

namespace
{

using namespace std::chrono_literals;
using fastecu::ErrorKind;
using fastecu::testing::IsErr;
using fastecu::testing::IsOk;
using fastecu::testing::IsOkAnd;
using ::testing::ElementsAre;
using ::testing::Eq;

using Bytes = std::vector<std::uint8_t>;

// The master end of a pseudo-terminal plays the adapter.
class QtSerialBytePipeTest : public ::testing::Test
{
  protected:
    void SetUp() override
    {
        std::array<char, 256> name{};
        ASSERT_EQ(openpty(&master_, &slave_, name.data(), nullptr, nullptr), 0);
        path_ = name.data();
    }
    void TearDown() override
    {
        ::close(slave_);
        CloseMaster();
    }
    void CloseMaster()
    {
        if (master_ >= 0)
        {
            ::close(master_);
            master_ = -1;
        }
    }
    std::unique_ptr<QtSerialBytePipe> OpenPipe() const
    {
        auto pipe = QtSerialBytePipe::Open(path_);
        EXPECT_THAT(pipe, IsOk());
        return pipe.has_value() ? std::move(*pipe) : nullptr;
    }
    void Send(const Bytes& data) const
    {
        ASSERT_EQ(::write(master_, data.data(), data.size()), static_cast<ssize_t>(data.size()));
    }
    Bytes Sent(std::size_t count) const
    {
        Bytes sent;
        pollfd fd{master_, POLLIN, 0};
        std::array<std::uint8_t, 256> buffer{};
        while (sent.size() < count && ::poll(&fd, 1, 1000) > 0)
        {
            const auto n = ::read(master_, buffer.data(), buffer.size());
            if (n <= 0)
            {
                break;
            }
            sent.insert(sent.end(), buffer.begin(), buffer.begin() + n);
        }
        return sent;
    }

    int master_ = -1;
    int slave_ = -1;
    std::string path_;
};

TEST_F(QtSerialBytePipeTest, OpensAnEntryWithADescription)
{
    EXPECT_THAT(QtSerialBytePipe::Open(path_ + " - OpenPort 2.0"), IsOk());
}

TEST_F(QtSerialBytePipeTest, ReportsAMissingPort)
{
    EXPECT_THAT(QtSerialBytePipe::Open("/dev/fastecu-no-such-port"), IsErr(ErrorKind::kDisconnected));
}

TEST_F(QtSerialBytePipeTest, WritesEveryByte)
{
    const auto pipe = OpenPipe();
    ASSERT_NE(pipe, nullptr);
    Bytes data(300);
    std::iota(data.begin(), data.end(), std::uint8_t{0});

    ASSERT_THAT(pipe->Write(data, 1000ms), IsOk());

    EXPECT_EQ(Sent(data.size()), data);
}

TEST_F(QtSerialBytePipeTest, ReadReturnsAvailableBytes)
{
    const auto pipe = OpenPipe();
    ASSERT_NE(pipe, nullptr);
    Send({1, 0, 3});
    std::array<std::uint8_t, 64> buffer{};

    ASSERT_THAT(pipe->Read(buffer, 1000ms), IsOkAnd(Eq(3U)));

    EXPECT_THAT(std::span(buffer).first(3), ElementsAre(1, 0, 3));
}

TEST_F(QtSerialBytePipeTest, ReadReturnsZeroOnTimeout)
{
    const auto pipe = OpenPipe();
    ASSERT_NE(pipe, nullptr);
    std::array<std::uint8_t, 64> buffer{};

    EXPECT_THAT(pipe->Read(buffer, 10ms), IsOkAnd(Eq(0U)));
    EXPECT_THAT(pipe->Read(buffer, 0ms), IsOkAnd(Eq(0U)));

    Send({7});
    EXPECT_THAT(pipe->Read(buffer, 1000ms), IsOkAnd(Eq(1U)));
}

TEST_F(QtSerialBytePipeTest, ReportsAClosedPeer)
{
    const auto pipe = OpenPipe();
    ASSERT_NE(pipe, nullptr);
    CloseMaster();
    std::array<std::uint8_t, 64> buffer{};

    EXPECT_THAT(pipe->Read(buffer, 1000ms), IsErr(ErrorKind::kDisconnected));
}

const auto *const kApplicationEnvironment =
    ::testing::AddGlobalTestEnvironment(new fastecu::testing::CoreApplicationEnvironment());

} // namespace
