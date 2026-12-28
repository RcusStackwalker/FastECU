#pragma once
#include <atomic>
#include <cstdint>
#include <mutex>
#include <optional>

#include "src/backend/flash/flash_executor.h"
#include "src/backend/ports/cancellation.h"
#include "src/backend/ports/error.h"
#include "src/core_api/fastecu_core.h"

namespace fastecu::core_api
{

// The cancellation of one session. Cancel() may be called from any thread; it
// also wakes a flash attempt that is waiting for the adapter.
class RunCancellation final : public ICancellationToken
{
  public:
    // Lets Cancel() reach `attempt` until this object is destroyed, which must
    // come before the attempt's own destruction.
    class Binding
    {
      public:
        Binding(RunCancellation& cancellation, flash::BoundFlashAttempt& attempt);
        ~Binding();
        Binding(const Binding&) = delete;
        Binding& operator=(const Binding&) = delete;

      private:
        RunCancellation& cancellation_;
    };

    bool Cancelled() const override;
    void Cancel();
    void Reset();

  private:
    std::atomic<bool> cancelled_{false};
    std::mutex mutex_; // guards attempt_; never held during a host callback
    flash::BoundFlashAttempt *attempt_ = nullptr;
};

struct RunResult
{
    std::int32_t outcome;       // FE_OUTCOME_
    std::optional<Error> error; // present for FE_OUTCOME_FAILED
};

// Runs `request` to its end on the calling thread.
RunResult RunFlash(const fe_host& host, const fe_request& request, RunCancellation& cancellation);

} // namespace fastecu::core_api
