// Boundary tests: they include no core header but fastecu_core.h, so any
// library that implements it can be linked in its place.
#include "src/core_api/fastecu_core.h"

#include <cstdint>
#include <functional>
#include <map>
#include <memory>
#include <string>
#include <utility>
#include <vector>

#include <gmock/gmock.h>
#include <gtest/gtest.h>

namespace
{

using ::testing::IsEmpty;

constexpr const char *kProtocol384 = "mitsu_ecu_m32r_can";

struct Prompt
{
    std::int32_t kind;
    std::map<std::string, std::string> arguments;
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
                .on_progress = [](void *ctx, std::int32_t done, std::int32_t total)
                { Self(ctx).progress.emplace_back(done, total); },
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
    std::vector<std::pair<std::int32_t, std::int32_t>> progress;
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

TEST(FastEcuCore, LongDetailIsCutAtACharacter)
{
    const std::string e_acute = "\xc3\xa9";
    std::string protocol;
    for (int i = 0; i < 600; ++i)
    {
        protocol += e_acute;
    }
    RecordingHost host;
    const Session session = OpenSession(host);
    ASSERT_NE(session, nullptr);

    // One more leading byte moves the cut to the other half of a character.
    for (const std::string& id : {protocol, "x" + protocol})
    {
        SCOPED_TRACE(id.substr(0, 1));
        const fe_request request = ReadRequest(id.c_str());
        const std::string detail = RunToEnd(session.get(), &request).detail;

        ASSERT_GE(detail.size(), 510U);
        ASSERT_LT(detail.size(), 512U);
        EXPECT_EQ(detail.substr(detail.size() - 2), e_acute);
    }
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
    EXPECT_EQ(host.pipe_calls, 0);
}

} // namespace
