#include "src/core_api/fastecu_core.h"

#include <algorithm>
#include <atomic>
#include <cstddef>
#include <iterator>
#include <new>
#include <string_view>

#include "src/backend/ports/error.h"
#include "src/core_api/flash_run.h"

struct fe_session
{
    fe_host host;
    std::atomic<bool> running{false};
    fastecu::core_api::RunCancellation cancellation;
};

namespace
{

using fastecu::ErrorKind;

// Written out, so renumbering ErrorKind cannot change the C interface.
std::int32_t ErrorCode(ErrorKind kind)
{
    switch (kind)
    {
    case ErrorKind::kInvalidConfig:
        return FE_ERROR_INVALID_CONFIG;
    case ErrorKind::kTimeout:
        return FE_ERROR_TIMEOUT;
    case ErrorKind::kDisconnected:
        return FE_ERROR_DISCONNECTED;
    case ErrorKind::kBadResponse:
        return FE_ERROR_BAD_RESPONSE;
    case ErrorKind::kCancelled:
        return FE_ERROR_CANCELLED;
    case ErrorKind::kUnsupported:
        return FE_ERROR_UNSUPPORTED;
    case ErrorKind::kInternal:
        return FE_ERROR_INTERNAL;
    }
    return FE_ERROR_INTERNAL;
}

// The longest prefix of `text` that fits, ending between UTF-8 characters.
std::string_view Fitting(std::string_view text, std::size_t limit)
{
    if (text.size() <= limit)
    {
        return text;
    }
    std::size_t end = limit;
    while (end > 0 && (static_cast<unsigned char>(text[end]) & 0xC0U) == 0x80U)
    {
        --end;
    }
    return text.substr(0, end);
}

void Report(fe_error *out, std::int32_t kind, std::string_view detail)
{
    if (out == nullptr)
    {
        return;
    }
    out->kind = kind;
    const std::string_view fitting = Fitting(detail, std::size(out->detail) - 1);
    *std::ranges::copy(fitting, std::begin(out->detail)).out = '\0';
}

std::int32_t Refuse(fe_error *out, std::string_view detail)
{
    Report(out, FE_ERROR_INVALID_CONFIG, detail);
    return FE_OUTCOME_FAILED;
}

// Ends the session's run however RunFlash returns.
class RunScope
{
  public:
    explicit RunScope(fe_session& session) : session_(session)
    {
    }
    ~RunScope()
    {
        session_.cancellation.Reset();
        session_.running.store(false);
    }
    RunScope(const RunScope&) = delete;
    RunScope& operator=(const RunScope&) = delete;

  private:
    fe_session& session_;
};

bool Complete(const fe_host& host)
{
    return host.pipe_read != nullptr && host.pipe_write != nullptr && host.on_log != nullptr &&
           host.on_progress != nullptr && host.on_prompt != nullptr && host.on_rom != nullptr;
}

} // namespace

uint32_t fe_api_version(void)
{
    return FE_API_VERSION;
}

fe_session *fe_session_create(const fe_host *host, int32_t adapter_kind)
{
    if (host == nullptr || !Complete(*host) || adapter_kind != FE_ADAPTER_OPENPORT2)
    {
        return nullptr;
    }
    return new (std::nothrow) fe_session{.host = *host};
}

int32_t fe_run(fe_session *session, const fe_request *request, fe_error *out)
{
    if (session == nullptr || request == nullptr)
    {
        return Refuse(out, "fe_run needs a session and a request");
    }
    if (session->running.exchange(true))
    {
        return Refuse(out, "this session is already running");
    }
    const RunScope scope(*session);
    try
    {
        const fastecu::core_api::RunResult result =
            fastecu::core_api::RunFlash(session->host, *request, session->cancellation);
        if (result.error.has_value())
        {
            Report(out, ErrorCode(result.error->kind), result.error->detail);
        }
        else
        {
            Report(out, FE_ERROR_NONE, "");
        }
        return result.outcome;
    }
    catch (...)
    {
        Report(out, FE_ERROR_INTERNAL, "unexpected exception in the core");
        return FE_OUTCOME_FAILED;
    }
}

void fe_cancel(fe_session *session)
{
    if (session != nullptr)
    {
        session->cancellation.Cancel();
    }
}

void fe_session_destroy(fe_session *session)
{
    delete session;
}
