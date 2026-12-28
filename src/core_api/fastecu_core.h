#pragma once

/*
 * The whole contract between a native app and the flashing core. Plain C, so
 * that the app and the core can each be replaced without the other.
 *
 * Threads: the core creates none. fe_run blocks its caller and makes every
 * callback on that thread. Only fe_cancel may be called from another thread.
 * Text from the core is NUL-terminated printable ASCII. A callback must not throw or unwind into
 * the core.
 */

#ifdef __cplusplus
#include <cstdint>
extern "C"
{
#else
#include <stdint.h>
#endif

/* An app must not start a run unless fe_api_version() returns this value. */
#define FE_API_VERSION 1U

    enum
    {
        FE_ADAPTER_OPENPORT2 = 1
    };

    enum
    {
        FE_OPERATION_READ = 1,
        FE_OPERATION_WRITE = 2
    };

    enum
    {
        FE_LOG_ERROR = 1,
        FE_LOG_WARNING = 2,
        FE_LOG_INFO = 3,
        FE_LOG_DEBUG = 4
    };

    /*
     * Prompts carry a code and arguments; the app owns the wording and must
     * decline a kind it does not know.
     */
    enum
    {
        /* Ready to start. No arguments. */
        FE_PROMPT_BEGIN = 1,
        /*
         * About to write a Colt, which erases it first. Arguments: "capacity_kib",
         * "writable_start_hex", "rom_end_hex", and "checksum_corrected" ("yes" when
         * the core changed the ROM's checksum, otherwise "no").
         *
         * Once this is accepted, any outcome but success may leave the ECU needing
         * another write. The app must tell the operator so.
         */
        FE_PROMPT_COLT_ERASE = 2
    };

    /* Any answer but FE_RESPONSE_ACCEPT declines. */
    enum
    {
        FE_RESPONSE_DECLINE = 0,
        FE_RESPONSE_ACCEPT = 1
    };

    enum
    {
        FE_OUTCOME_SUCCESS = 0,
        FE_OUTCOME_CANCELLED = 1,
        FE_OUTCOME_DISCARDED = 2,
        FE_OUTCOME_FAILED = 3
    };

    enum
    {
        FE_ERROR_NONE = 0,
        FE_ERROR_INVALID_CONFIG = 1,
        FE_ERROR_TIMEOUT = 2,
        FE_ERROR_DISCONNECTED = 3,
        FE_ERROR_BAD_RESPONSE = 4,
        FE_ERROR_CANCELLED = 5,
        FE_ERROR_UNSUPPORTED = 6,
        FE_ERROR_INTERNAL = 7
    };

    typedef struct fe_argument
    {
        const char *key;
        const char *value;
    } fe_argument;

    /* Valid only during the callback. */
    typedef struct fe_prompt
    {
        int32_t kind;
        const fe_argument *arguments;
        uint32_t argument_count;
    } fe_prompt;

    /*
     * A run has phase_count phases, numbered from 1. done starts at 0 in each
     * and never falls within one. Valid only during the callback.
     */
    typedef struct fe_progress
    {
        const char *phase; /* English name, such as "Erase flash" */
        int32_t phase_index;
        int32_t phase_count;
        int32_t done;
        int32_t total;
    } fe_progress;

    typedef struct fe_error
    {
        int32_t kind;
        char detail[512]; /* English, for the log; cut short if it does not fit */
    } fe_error;

    typedef struct fe_request
    {
        int32_t operation;
        /* "mitsu_ecu_m32r_can" (384 KiB) or "mitsu_ecu_m32r_can_512kb". */
        const char *protocol_id;
        /* The ROM file to write; NULL and 0 for a read. Never modified. */
        const uint8_t *rom;
        uint32_t rom_len;
    } fe_request;

    /* Every callback is required. ctx is passed back unchanged and may be NULL. */
    typedef struct fe_host
    {
        void *ctx;
        /*
         * Bytes read, 0 on timeout, negative when disconnected. timeout_ms is
         * at least 1; neither pipe callback may block much longer than it.
         */
        int32_t (*pipe_read)(void *ctx, uint8_t *buf, uint32_t cap, uint32_t timeout_ms);
        /* 0 once every byte is accepted, negative on failure. */
        int32_t (*pipe_write)(void *ctx, const uint8_t *buf, uint32_t len, uint32_t timeout_ms);
        void (*on_log)(void *ctx, int32_t level, const char *text);
        void (*on_progress)(void *ctx, const fe_progress *progress);
        /* Blocks until the operator answers; answer "decline" when they cancel. */
        int32_t (*on_prompt)(void *ctx, const fe_prompt *prompt);
        /* The ROM just read. Called once, only when the read succeeds. */
        void (*on_rom)(void *ctx, const uint8_t *rom, uint32_t len);
    } fe_host;

    typedef struct fe_session fe_session;

    uint32_t fe_api_version(void);

    /*
     * Copies *host. Returns NULL for a NULL host, a missing callback or an unknown
     * adapter kind. The app opens the adapter before fe_run and closes it after.
     */
    fe_session *fe_session_create(const fe_host *host, int32_t adapter_kind);

    /*
     * Runs one operation and returns an FE_OUTCOME_ value. *out, which may be NULL,
     * gets the error of a failed run and FE_ERROR_NONE otherwise. The request needs
     * to live only until this returns. A call during another run of the same
     * session fails without disturbing that run.
     */
    int32_t fe_run(fe_session *session, const fe_request *request, fe_error *out);

    /*
     * Stops the current run at its next permitted I/O. Before a run, cancels the
     * next one. Forgotten when a run returns.
     */
    void fe_cancel(fe_session *session);

    /*
     * No other call on the session, fe_cancel included, may overlap this or come
     * after it.
     */
    void fe_session_destroy(fe_session *session);

#ifdef __cplusplus
} /* extern "C" */
#endif
