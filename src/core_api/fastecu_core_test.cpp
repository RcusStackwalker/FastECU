// Boundary tests: they include no core header but fastecu_core.h, so any
// library that implements it can be linked in its place.
#include "src/core_api/fastecu_core.h"

#include <algorithm>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <map>
#include <memory>
#include <ranges>
#include <string>
#include <thread>
#include <utility>
#include <vector>

#include <gmock/gmock.h>
#include <gtest/gtest.h>

#include "src/core_api/testing/simulated_colt.h"

namespace
{

using core_api_testing::SimulatedColt;
using ::testing::Contains;
using ::testing::ElementsAre;
using ::testing::Field;
using ::testing::HasSubstr;
using ::testing::IsEmpty;

constexpr const char *kProtocol384 = "mitsu_ecu_m32r_can";
constexpr const char *kProtocol512 = "mitsu_ecu_m32r_can_512kb";
constexpr std::uint32_t kCapacity384 = 0x60000;
constexpr std::uint32_t kCapacity512 = 0x80000;

struct Prompt
{
    std::int32_t kind;
    std::map<std::string, std::string> arguments;
};

struct Progress
{
    std::string phase;
    std::int32_t index;
    std::int32_t count;
    std::int32_t done;
    std::int32_t total;
};

// Records every callback. The pipe and the operator can be replaced.
class RecordingHost
{
  public:
    fe_host Callbacks()
    {
        return {.ctx = this,
                .pipe_read =
                    [](void *ctx, std::uint8_t *buf, std::uint32_t cap, std::uint32_t timeout_ms)
                {
                    ++Self(ctx).pipe_calls;
                    return Self(ctx).read(buf, cap, timeout_ms);
                },
                .pipe_write =
                    [](void *ctx, const std::uint8_t *buf, std::uint32_t len, std::uint32_t /*timeout_ms*/)
                {
                    ++Self(ctx).pipe_calls;
                    return Self(ctx).write(buf, len);
                },
                .on_log = [](void *ctx, std::int32_t /*level*/, const char *text)
                { Self(ctx).logs.emplace_back(text); },
                .on_progress =
                    [](void *ctx, const fe_progress *event)
                {
                    Self(ctx).progress.push_back({.phase = event->phase,
                                                  .index = event->phase_index,
                                                  .count = event->phase_count,
                                                  .done = event->done,
                                                  .total = event->total});
                },
                .on_prompt = [](void *ctx, const fe_prompt *prompt) { return Self(ctx).Ask(*prompt); },
                .on_rom = [](void *ctx, const std::uint8_t *rom, std::uint32_t len)
                { Self(ctx).roms.emplace_back(rom, rom + len); }};
    }

    std::function<std::int32_t(std::uint8_t *, std::uint32_t, std::uint32_t)> read = [](auto...) { return -1; };
    std::function<std::int32_t(const std::uint8_t *, std::uint32_t)> write = [](auto...) { return -1; };
    std::function<std::int32_t(const Prompt&)> answer = [](const Prompt&) { return FE_RESPONSE_ACCEPT; };

    int pipe_calls = 0;
    std::vector<Prompt> prompts;
    std::vector<std::string> logs;
    std::vector<Progress> progress;
    std::vector<std::vector<std::uint8_t>> roms;

  private:
    static RecordingHost& Self(void *ctx)
    {
        return *static_cast<RecordingHost *>(ctx);
    }

    std::int32_t Ask(const fe_prompt& prompt)
    {
        Prompt recorded{.kind = prompt.kind, .arguments = {}};
        for (std::uint32_t i = 0; i < prompt.argument_count; ++i)
        {
            recorded.arguments.emplace(prompt.arguments[i].key, prompt.arguments[i].value);
        }
        prompts.push_back(recorded);
        return answer(recorded);
    }
};

using Session = std::unique_ptr<fe_session, decltype(&fe_session_destroy)>;

Session OpenSession(RecordingHost& host)
{
    const fe_host callbacks = host.Callbacks();
    return {fe_session_create(&callbacks, FE_ADAPTER_OPENPORT2), &fe_session_destroy};
}

struct RunReport
{
    std::int32_t outcome;
    std::int32_t error;
    std::string detail;
};

RunReport RunToEnd(fe_session *session, const fe_request *request)
{
    fe_error error{};
    const std::int32_t outcome = fe_run(session, request, &error);
    return {outcome, error.kind, error.detail};
}

fe_request ReadRequest(const char *protocol = kProtocol384)
{
    return {.operation = FE_OPERATION_READ, .protocol_id = protocol, .rom = nullptr, .rom_len = 0};
}

TEST(FastEcuCore, ReportsTheVersionItWasBuiltWith)
{
    EXPECT_EQ(fe_api_version(), FE_API_VERSION);
}

TEST(FastEcuCore, CreateRejectsAnIncompleteHost)
{
    EXPECT_EQ(fe_session_create(nullptr, FE_ADAPTER_OPENPORT2), nullptr);

    RecordingHost host;
    const std::map<std::string, std::function<void(fe_host&)>> removals{
        {"pipe_read", [](fe_host& h) { h.pipe_read = nullptr; }},
        {"pipe_write", [](fe_host& h) { h.pipe_write = nullptr; }},
        {"on_log", [](fe_host& h) { h.on_log = nullptr; }},
        {"on_progress", [](fe_host& h) { h.on_progress = nullptr; }},
        {"on_prompt", [](fe_host& h) { h.on_prompt = nullptr; }},
        {"on_rom", [](fe_host& h) { h.on_rom = nullptr; }},
    };
    for (const auto& [name, remove] : removals)
    {
        SCOPED_TRACE(name);
        fe_host callbacks = host.Callbacks();
        remove(callbacks);
        EXPECT_EQ(fe_session_create(&callbacks, FE_ADAPTER_OPENPORT2), nullptr);
    }
}

TEST(FastEcuCore, CreateRejectsAnUnknownAdapter)
{
    RecordingHost host;
    const fe_host callbacks = host.Callbacks();

    EXPECT_EQ(fe_session_create(&callbacks, 0), nullptr);
    EXPECT_EQ(fe_session_create(&callbacks, 2), nullptr);
}

TEST(FastEcuCore, NullSessionsAreHarmless)
{
    fe_cancel(nullptr);
    fe_session_destroy(nullptr);

    const fe_request request = ReadRequest();
    const RunReport report = RunToEnd(nullptr, &request);

    EXPECT_EQ(report.outcome, FE_OUTCOME_FAILED);
    EXPECT_EQ(report.error, FE_ERROR_INVALID_CONFIG);
}

TEST(FastEcuCore, RejectsAMalformedRequest)
{
    const std::vector<std::uint8_t> rom(16);
    fe_request read_with_rom = ReadRequest();
    read_with_rom.rom = rom.data();
    read_with_rom.rom_len = 16;
    fe_request write_without_rom = ReadRequest();
    write_without_rom.operation = FE_OPERATION_WRITE;
    fe_request no_operation = ReadRequest();
    no_operation.operation = 0;
    fe_request unknown_operation = ReadRequest();
    unknown_operation.operation = 3;
    const fe_request no_protocol = ReadRequest(nullptr);
    const std::map<std::string, const fe_request *> malformed{
        {"no request", nullptr},
        {"no protocol", &no_protocol},
        {"operation 0", &no_operation},
        {"operation 3", &unknown_operation},
        {"read with a ROM", &read_with_rom},
        {"write without a ROM", &write_without_rom},
    };
    RecordingHost host;
    const Session session = OpenSession(host);
    ASSERT_NE(session, nullptr);

    for (const auto& [name, request] : malformed)
    {
        SCOPED_TRACE(name);
        const RunReport report = RunToEnd(session.get(), request);
        EXPECT_EQ(report.outcome, FE_OUTCOME_FAILED);
        EXPECT_EQ(report.error, FE_ERROR_INVALID_CONFIG);
        EXPECT_NE(report.detail, "");
        EXPECT_EQ(fe_run(session.get(), request, nullptr), FE_OUTCOME_FAILED);
    }
    EXPECT_THAT(host.prompts, IsEmpty());
    EXPECT_EQ(host.pipe_calls, 0);
}

TEST(FastEcuCore, RejectsOtherProtocols)
{
    RecordingHost host;
    const Session session = OpenSession(host);
    ASSERT_NE(session, nullptr);

    for (const char *protocol : {"mitsu_ecu_m32r_can_vendor_ext", "mitsu_ecu_m32r_can_vendor_ext_512kb",
                                 "sub_ecu_hitachi_m32r_can", "nonsense", ""})
    {
        SCOPED_TRACE(protocol);
        const fe_request request = ReadRequest(protocol);
        const RunReport report = RunToEnd(session.get(), &request);
        EXPECT_EQ(report.outcome, FE_OUTCOME_FAILED);
        EXPECT_EQ(report.error, FE_ERROR_UNSUPPORTED);
    }
    EXPECT_THAT(host.prompts, IsEmpty());
    EXPECT_EQ(host.pipe_calls, 0);
}

TEST(FastEcuCore, LongDetailIsCutToFit)
{
    const std::string protocol(600, 'x');
    RecordingHost host;
    const Session session = OpenSession(host);
    ASSERT_NE(session, nullptr);
    const fe_request request = ReadRequest(protocol.c_str());

    const std::string detail = RunToEnd(session.get(), &request).detail;

    EXPECT_EQ(detail.size(), sizeof(fe_error::detail) - 1);
    EXPECT_TRUE(detail.ends_with("xxx"));
}

TEST(FastEcuCore, DetailIsPlainAscii)
{
    RecordingHost host;
    const Session session = OpenSession(host);
    ASSERT_NE(session, nullptr);
    const fe_request request = ReadRequest("a\xff\xc3\xa9\x01z");

    EXPECT_TRUE(RunToEnd(session.get(), &request).detail.ends_with("a????z"));
}

TEST(FastEcuCore, ACancelBeforeTheRunStopsIt)
{
    RecordingHost host;
    const Session session = OpenSession(host);
    ASSERT_NE(session, nullptr);
    const fe_request request = ReadRequest();

    fe_cancel(session.get());
    const RunReport report = RunToEnd(session.get(), &request);

    EXPECT_EQ(report.outcome, FE_OUTCOME_CANCELLED);
    EXPECT_EQ(report.error, FE_ERROR_NONE);
    EXPECT_THAT(host.prompts, IsEmpty());
    EXPECT_EQ(host.pipe_calls, 0);
}

// Bytes that differ between neighbours and between pages.
std::vector<std::uint8_t> CounterPattern(std::uint32_t size)
{
    return std::views::iota(std::uint32_t{0}, size) |
           std::views::transform([](std::uint32_t i)
                                 { return static_cast<std::uint8_t>(i + (i >> 8U) + (i >> 16U)); }) |
           std::ranges::to<std::vector>();
}

auto KindIs(std::int32_t kind)
{
    return Field("kind", &Prompt::kind, kind);
}

// A session whose pipe leads to a simulated adapter and ECU.
class FastEcuCoreSession : public ::testing::Test
{
  protected:
    void Connect(SimulatedColt& colt)
    {
        host_.read = [&colt](std::uint8_t *buf, std::uint32_t cap, std::uint32_t timeout_ms)
        { return colt.Read(buf, cap, timeout_ms); };
        host_.write = [&colt](const std::uint8_t *buf, std::uint32_t len) { return colt.Write(buf, len); };
    }

    RunReport Execute(const fe_request& request)
    {
        return RunToEnd(session_.get(), &request);
    }

    void SetUp() override
    {
        ASSERT_NE(session_, nullptr);
        Connect(colt_);
    }

    RecordingHost host_;
    Session session_ = OpenSession(host_);
    SimulatedColt colt_{CounterPattern(kCapacity512), kCapacity384};
};

TEST_F(FastEcuCoreSession, ReadsBothCapacities)
{
    const std::vector<std::pair<const char *, std::uint32_t>> cases{{kProtocol384, kCapacity384},
                                                                    {kProtocol512, kCapacity512}};
    for (const auto& [protocol, capacity] : cases)
    {
        SCOPED_TRACE(protocol);
        SimulatedColt colt(CounterPattern(kCapacity512), capacity);
        Connect(colt);
        host_.roms.clear();

        const RunReport report = Execute(ReadRequest(protocol));

        EXPECT_EQ(report.outcome, FE_OUTCOME_SUCCESS);
        EXPECT_EQ(report.error, FE_ERROR_NONE) << report.detail;
        ASSERT_EQ(host_.roms.size(), 1U);
        EXPECT_TRUE(host_.roms[0] == CounterPattern(capacity));
        EXPECT_TRUE(colt.AdapterClosed());
    }
}

TEST_F(FastEcuCoreSession, AReadAsksBeforeTouchingTheAdapter)
{
    int pipe_calls_at_prompt = -1;
    host_.answer = [&](const Prompt&)
    {
        pipe_calls_at_prompt = host_.pipe_calls;
        return FE_RESPONSE_ACCEPT;
    };

    EXPECT_EQ(Execute(ReadRequest()).outcome, FE_OUTCOME_SUCCESS);

    EXPECT_THAT(host_.prompts, ElementsAre(KindIs(FE_PROMPT_BEGIN)));
    EXPECT_THAT(host_.prompts[0].arguments, IsEmpty());
    EXPECT_EQ(pipe_calls_at_prompt, 0);
}

TEST_F(FastEcuCoreSession, ADeclinedPromptSendsNothing)
{
    for (const std::int32_t response : std::vector<std::int32_t>{FE_RESPONSE_DECLINE, 2, -1})
    {
        SCOPED_TRACE(response);
        host_.answer = [response](const Prompt&) { return response; };
        EXPECT_EQ(Execute(ReadRequest()).outcome, FE_OUTCOME_CANCELLED);
    }
    EXPECT_EQ(host_.pipe_calls, 0);
    EXPECT_THAT(host_.roms, IsEmpty());
}

TEST_F(FastEcuCoreSession, ACancelDuringAPromptSendsNothing)
{
    host_.answer = [this](const Prompt&)
    {
        fe_cancel(session_.get());
        return FE_RESPONSE_ACCEPT;
    };

    EXPECT_EQ(Execute(ReadRequest()).outcome, FE_OUTCOME_CANCELLED);

    EXPECT_EQ(host_.pipe_calls, 0);
}

TEST_F(FastEcuCoreSession, ACancelFromAnotherThreadStopsARead)
{
    colt_.OnRequest(
        [this](std::uint8_t)
        {
            if (colt_.Requests() == 100)
            {
                // Joined here: fe_cancel must not wait for the callback it interrupts.
                std::thread([this] { fe_cancel(session_.get()); }).join();
            }
        });

    EXPECT_EQ(Execute(ReadRequest()).outcome, FE_OUTCOME_CANCELLED);

    EXPECT_EQ(colt_.Requests(), 100);
    EXPECT_TRUE(colt_.AdapterClosed());
    EXPECT_THAT(host_.roms, IsEmpty());
}

// The run went through `phases` in order. Each started at 0, only moved forward
// and ended complete.
void ExpectCompleteProgress(const std::vector<Progress>& progress, const std::vector<std::string>& phases)
{
    std::vector<std::string> entered;
    Progress last{.phase = "", .index = 0, .count = 0, .done = 0, .total = 0};
    for (const Progress& next : progress)
    {
        SCOPED_TRACE(next.phase + " " + std::to_string(next.done));
        if (next.index != last.index)
        {
            EXPECT_EQ(last.done, last.total);
            EXPECT_EQ(next.index, last.index + 1);
            EXPECT_EQ(next.done, 0);
            entered.push_back(next.phase);
        }
        else
        {
            EXPECT_GE(next.done, last.done);
        }
        EXPECT_EQ(next.count, static_cast<std::int32_t>(phases.size()));
        last = next;
    }
    EXPECT_EQ(last.done, last.total);
    EXPECT_EQ(entered, phases);
}

TEST_F(FastEcuCoreSession, ACancelEndsTheRunWhileFramesKeepArriving)
{
    using Clock = std::chrono::steady_clock;
    std::uint32_t shortest_timeout = 1000;
    Clock::time_point cancelled_at;
    host_.read = [&](std::uint8_t *buf, std::uint32_t cap, std::uint32_t timeout_ms)
    {
        shortest_timeout = std::min(shortest_timeout, timeout_ms);
        if (cancelled_at == Clock::time_point{} || Clock::now() - cancelled_at > std::chrono::seconds(10))
        {
            return colt_.Read(buf, cap, timeout_ms);
        }
        // Another piece of a reply that never ends.
        std::this_thread::sleep_for(std::chrono::milliseconds(2));
        const std::string frame("ar6\x05\x00\x01\x02\x03\x04", 9);
        std::ranges::copy(frame, buf);
        return static_cast<std::int32_t>(frame.size());
    };
    colt_.OnRequest(
        [&](std::uint8_t)
        {
            if (colt_.Requests() == 10)
            {
                cancelled_at = Clock::now();
                fe_cancel(session_.get());
            }
        });

    EXPECT_EQ(Execute(ReadRequest()).outcome, FE_OUTCOME_CANCELLED);

    EXPECT_LT(Clock::now() - cancelled_at, std::chrono::seconds(5));
    EXPECT_GE(shortest_timeout, 1U);
}

TEST_F(FastEcuCoreSession, LogsGarbledAdapterTextAsPlainAscii)
{
    bool garbled = false;
    host_.read = [&](std::uint8_t *buf, std::uint32_t cap, std::uint32_t timeout_ms)
    {
        const std::int32_t count = colt_.Read(buf, cap, timeout_ms);
        const std::string text(buf, buf + std::max(count, 0));
        if (const std::size_t at = text.find("simulated"); at != std::string::npos)
        {
            buf[at] = 0xff;
            garbled = true;
        }
        return count;
    };

    EXPECT_EQ(Execute(ReadRequest()).outcome, FE_OUTCOME_SUCCESS);

    EXPECT_TRUE(garbled);
    EXPECT_THAT(host_.logs, Contains(HasSubstr("?imulated 1.0")));
}

TEST_F(FastEcuCoreSession, ReportsProgressByPhase)
{
    EXPECT_EQ(Execute(ReadRequest()).outcome, FE_OUTCOME_SUCCESS);

    ExpectCompleteProgress(host_.progress, {"Connect to ECU", "Read ROM"});
}

TEST_F(FastEcuCoreSession, AnUnpluggedAdapterIsDisconnected)
{
    colt_.OnRequest(
        [this](std::uint8_t)
        {
            if (colt_.Requests() == 50)
            {
                colt_.Disconnect();
            }
        });

    const RunReport report = Execute(ReadRequest());

    EXPECT_EQ(report.outcome, FE_OUTCOME_FAILED);
    EXPECT_EQ(report.error, FE_ERROR_DISCONNECTED) << report.detail;
    EXPECT_THAT(host_.roms, IsEmpty());
}

TEST_F(FastEcuCoreSession, AFailedPipeWriteIsDisconnected)
{
    host_.write = [](auto...) { return -1; };

    EXPECT_EQ(Execute(ReadRequest()).error, FE_ERROR_DISCONNECTED);
}

TEST_F(FastEcuCoreSession, ASilentAdapterTimesOut)
{
    host_.read = [](std::uint8_t *, std::uint32_t, std::uint32_t timeout_ms)
    {
        std::this_thread::sleep_for(std::chrono::milliseconds(timeout_ms));
        return 0;
    };
    const auto start = std::chrono::steady_clock::now();

    const RunReport report = Execute(ReadRequest());

    EXPECT_EQ(report.outcome, FE_OUTCOME_FAILED);
    EXPECT_EQ(report.error, FE_ERROR_TIMEOUT) << report.detail;
    EXPECT_LT(std::chrono::steady_clock::now() - start, std::chrono::seconds(5));
}

TEST_F(FastEcuCoreSession, ARejectedReadIsABadResponse)
{
    colt_.RejectService(0x23, 0x22);

    const RunReport report = Execute(ReadRequest());

    EXPECT_EQ(report.outcome, FE_OUTCOME_FAILED);
    EXPECT_EQ(report.error, FE_ERROR_BAD_RESPONSE) << report.detail;
    EXPECT_TRUE(colt_.AdapterClosed());
}

TEST_F(FastEcuCoreSession, AnImpossibleReadCountFails)
{
    host_.read = [](std::uint8_t *, std::uint32_t cap, std::uint32_t) { return static_cast<std::int32_t>(cap) + 1; };

    const RunReport report = Execute(ReadRequest());

    EXPECT_EQ(report.outcome, FE_OUTCOME_FAILED);
    EXPECT_EQ(report.error, FE_ERROR_INTERNAL) << report.detail;
}

TEST_F(FastEcuCoreSession, ASessionRunsAgain)
{
    host_.answer = [this](const Prompt&)
    {
        fe_cancel(session_.get());
        return FE_RESPONSE_DECLINE;
    };
    EXPECT_EQ(Execute(ReadRequest()).outcome, FE_OUTCOME_CANCELLED);
    host_.answer = [](const Prompt&) { return FE_RESPONSE_ACCEPT; };

    EXPECT_EQ(Execute(ReadRequest()).outcome, FE_OUTCOME_SUCCESS);

    EXPECT_EQ(host_.roms.size(), 1U);
}

TEST_F(FastEcuCoreSession, ASecondRunIsRefused)
{
    RunReport inner{};
    host_.answer = [&](const Prompt&)
    {
        inner = Execute(ReadRequest());
        return FE_RESPONSE_ACCEPT;
    };

    EXPECT_EQ(Execute(ReadRequest()).outcome, FE_OUTCOME_SUCCESS);

    EXPECT_EQ(inner.outcome, FE_OUTCOME_FAILED);
    EXPECT_EQ(inner.error, FE_ERROR_INVALID_CONFIG);
}

constexpr std::size_t kBalanceWord = 0x3FFC0;
constexpr std::size_t kAreaCode = 0x3FFCB;

std::uint32_t WordAt(const std::vector<std::uint8_t>& rom, std::size_t offset)
{
    return (std::uint32_t{rom[offset]} << 24U) | (std::uint32_t{rom[offset + 1]} << 16U) |
           (std::uint32_t{rom[offset + 2]} << 8U) | std::uint32_t{rom[offset + 3]};
}

// What the ECU compares with 0x5AA55AA5: every word below 0x60000, without the
// 22 correction bytes at 0x3FFCE.
std::uint32_t RomChecksum(std::vector<std::uint8_t> rom)
{
    std::fill_n(rom.begin() + 0x3FFCE, 22, std::uint8_t{0});
    std::uint32_t sum = 0xFFFFU - 5U;
    for (std::size_t offset = 0; offset < 0x60000; offset += 4)
    {
        sum += WordAt(rom, offset);
    }
    return sum;
}

// `rom` with the word that the correction may change set as the ECU needs it.
std::vector<std::uint8_t> Balanced(std::vector<std::uint8_t> rom)
{
    const std::uint32_t word = WordAt(rom, kBalanceWord) + 0x5AA55AA5U - RomChecksum(rom);
    rom[kBalanceWord] = static_cast<std::uint8_t>(word >> 24U);
    rom[kBalanceWord + 1] = static_cast<std::uint8_t>(word >> 16U);
    rom[kBalanceWord + 2] = static_cast<std::uint8_t>(word >> 8U);
    rom[kBalanceWord + 3] = static_cast<std::uint8_t>(word);
    return rom;
}

// A synthetic ROM that differs from the simulated ECU's flash in every byte
// but the one that says how much the checksum covers.
std::vector<std::uint8_t> NewRom(std::uint32_t size)
{
    std::vector<std::uint8_t> rom = CounterPattern(size);
    std::ranges::for_each(rom, [](std::uint8_t& byte) { byte ^= 0x55U; });
    rom[kAreaCode] = 0xC2;
    return rom;
}

// The flash after writing `rom`: the bootloader below 0x8000 and everything
// past the ROM's end stay as they were.
std::vector<std::uint8_t> FlashAfterWriting(const std::vector<std::uint8_t>& rom)
{
    std::vector<std::uint8_t> flash = CounterPattern(kCapacity512);
    std::copy(rom.begin() + 0x8000, rom.end(), flash.begin() + 0x8000);
    return flash;
}

fe_request WriteRequest(const std::vector<std::uint8_t>& rom, const char *protocol = kProtocol384)
{
    return {.operation = FE_OPERATION_WRITE,
            .protocol_id = protocol,
            .rom = rom.data(),
            .rom_len = static_cast<std::uint32_t>(rom.size())};
}

struct WriteCase
{
    const char *protocol;
    std::uint32_t capacity;
    std::string capacity_kib;
    std::string rom_end;
};

std::vector<WriteCase> WriteCases()
{
    return {{kProtocol384, kCapacity384, "384", "0x60000"}, {kProtocol512, kCapacity512, "512", "0x80000"}};
}

TEST_F(FastEcuCoreSession, WritesBothCapacitiesWithACorrectedChecksum)
{
    for (const WriteCase& test : WriteCases())
    {
        SCOPED_TRACE(test.protocol);
        const std::vector<std::uint8_t> rom = NewRom(test.capacity);
        std::vector<std::uint8_t> sent = rom;
        SimulatedColt colt(CounterPattern(kCapacity512), test.capacity);
        Connect(colt);
        host_.progress.clear();

        const RunReport report = Execute(WriteRequest(sent, test.protocol));

        EXPECT_EQ(report.outcome, FE_OUTCOME_SUCCESS);
        EXPECT_EQ(report.error, FE_ERROR_NONE) << report.detail;
        EXPECT_EQ(colt.Erases(), 1);
        EXPECT_TRUE(colt.Flash() == FlashAfterWriting(Balanced(rom)));
        EXPECT_TRUE(sent == rom) << "the caller's ROM was changed";
        EXPECT_TRUE(colt.AdapterClosed());
        ExpectCompleteProgress(host_.progress, {"Connect", "Prepare flash", "Erase flash", "Write flash"});
    }
    EXPECT_THAT(host_.roms, IsEmpty());
}

TEST_F(FastEcuCoreSession, TheErasePromptSaysWhatWillBeWritten)
{
    for (const WriteCase& test : WriteCases())
    {
        SCOPED_TRACE(test.protocol);
        for (const bool correct : {false, true})
        {
            SCOPED_TRACE(correct);
            const std::vector<std::uint8_t> rom = correct ? Balanced(NewRom(test.capacity)) : NewRom(test.capacity);
            host_.prompts.clear();
            host_.answer = [](const Prompt& prompt)
            { return prompt.kind == FE_PROMPT_BEGIN ? FE_RESPONSE_ACCEPT : FE_RESPONSE_DECLINE; };

            EXPECT_EQ(Execute(WriteRequest(rom, test.protocol)).outcome, FE_OUTCOME_CANCELLED);

            ASSERT_THAT(host_.prompts, ElementsAre(KindIs(FE_PROMPT_BEGIN), KindIs(FE_PROMPT_COLT_ERASE)));
            const std::map<std::string, std::string> expected{{"capacity_kib", test.capacity_kib},
                                                              {"writable_start_hex", "0x8000"},
                                                              {"rom_end_hex", test.rom_end},
                                                              {"checksum_corrected", correct ? "no" : "yes"}};
            EXPECT_EQ(host_.prompts[1].arguments, expected);
        }
    }
    EXPECT_EQ(host_.pipe_calls, 0);
}

TEST_F(FastEcuCoreSession, ACancelDuringTheFirstPromptSkipsTheErasePrompt)
{
    host_.answer = [this](const Prompt&)
    {
        fe_cancel(session_.get());
        return FE_RESPONSE_ACCEPT;
    };

    EXPECT_EQ(Execute(WriteRequest(NewRom(kCapacity384))).outcome, FE_OUTCOME_CANCELLED);

    EXPECT_THAT(host_.prompts, ElementsAre(KindIs(FE_PROMPT_BEGIN)));
    EXPECT_EQ(host_.pipe_calls, 0);
}

TEST_F(FastEcuCoreSession, RejectsAWrongSizeRom)
{
    for (const WriteCase& test : WriteCases())
    {
        SCOPED_TRACE(test.protocol);
        for (const std::uint32_t size : {test.capacity - 1, test.capacity + 1})
        {
            SCOPED_TRACE(size);
            const RunReport report = Execute(WriteRequest(NewRom(size), test.protocol));
            EXPECT_EQ(report.outcome, FE_OUTCOME_FAILED);
            EXPECT_EQ(report.error, FE_ERROR_INVALID_CONFIG) << report.detail;
        }
    }
    EXPECT_THAT(host_.prompts, IsEmpty());
    EXPECT_EQ(host_.pipe_calls, 0);
}

TEST_F(FastEcuCoreSession, RefusesARomWithoutAKnownChecksum)
{
    std::vector<std::uint8_t> rom = NewRom(kCapacity384);
    rom[kAreaCode] = 0x00;

    const RunReport report = Execute(WriteRequest(rom));

    EXPECT_EQ(report.outcome, FE_OUTCOME_FAILED);
    EXPECT_EQ(report.error, FE_ERROR_INVALID_CONFIG) << report.detail;
    EXPECT_THAT(host_.prompts, IsEmpty());
    EXPECT_EQ(host_.pipe_calls, 0);
}

// Runs `action` once, at the given request after the erase.
void AtRequestAfterErase(SimulatedColt& colt, int request, std::function<void()> action)
{
    colt.OnRequest(
        [&colt, request, action = std::move(action), seen = 0](std::uint8_t) mutable
        {
            if (colt.Erases() > 0 && ++seen == request)
            {
                action();
            }
        });
}

TEST_F(FastEcuCoreSession, ARejectedPageFailsTheWrite)
{
    AtRequestAfterErase(colt_, 20, [this] { colt_.RejectService(0x36, 0x22); });

    const RunReport report = Execute(WriteRequest(NewRom(kCapacity384)));

    EXPECT_EQ(report.outcome, FE_OUTCOME_FAILED);
    EXPECT_EQ(report.error, FE_ERROR_BAD_RESPONSE) << report.detail;
    EXPECT_TRUE(colt_.AdapterClosed());
}

TEST_F(FastEcuCoreSession, ACancelAfterTheEraseStopsTheWrite)
{
    int requests_at_cancel = 0;
    AtRequestAfterErase(colt_, 20,
                        [&]
                        {
                            requests_at_cancel = colt_.Requests();
                            fe_cancel(session_.get());
                        });

    EXPECT_EQ(Execute(WriteRequest(NewRom(kCapacity384))).outcome, FE_OUTCOME_CANCELLED);

    EXPECT_EQ(colt_.Requests(), requests_at_cancel);
    EXPECT_TRUE(colt_.AdapterClosed());
}

TEST_F(FastEcuCoreSession, AnUnplugMidWriteCanBeRecovered)
{
    const std::vector<std::uint8_t> rom = NewRom(kCapacity384);
    AtRequestAfterErase(colt_, 100, [this] { colt_.Disconnect(); });

    const RunReport unplugged = Execute(WriteRequest(rom));

    EXPECT_EQ(unplugged.outcome, FE_OUTCOME_FAILED);
    EXPECT_EQ(unplugged.error, FE_ERROR_DISCONNECTED) << unplugged.detail;

    SimulatedColt replugged(colt_.Flash(), kCapacity384);
    Connect(replugged);
    const Session session = OpenSession(host_);
    ASSERT_NE(session, nullptr);
    const fe_request request = WriteRequest(rom);
    EXPECT_EQ(RunToEnd(session.get(), &request).outcome, FE_OUTCOME_SUCCESS);
    EXPECT_TRUE(replugged.Flash() == FlashAfterWriting(Balanced(rom)));
}

} // namespace
