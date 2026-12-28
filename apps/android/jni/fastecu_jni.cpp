#include <jni.h>

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <new>
#include <vector>

#include "src/core_api/fastecu_core.h"

// Converts types between Kotlin and fastecu_core.h, and nothing else.
//
// No C++ exception may leave this file: the JVM cannot handle them. A Java
// exception stays pending while C++ code runs on, and most JNI calls are then
// forbidden. Each callback therefore takes the exception away at once and stops
// the run; Run() throws it again when the core has returned.

namespace
{

// Every callback runs on the thread inside Run(), so its JNIEnv is valid.
struct Session
{
    JNIEnv *env = nullptr;
    jobject callbacks = nullptr; // global reference
    jmethodID pipe_read = nullptr;
    jmethodID pipe_write = nullptr;
    jmethodID on_log = nullptr;
    jmethodID on_progress = nullptr;
    jmethodID on_prompt = nullptr;
    jmethodID on_rom = nullptr;
    jmethodID on_error = nullptr;
    fe_session *core = nullptr;
    jthrowable thrown = nullptr; // the first exception; local to Run()
};

// A run makes thousands of callbacks inside one native call, and the JVM frees
// local references only when that call returns.
template <typename T> class LocalRef
{
  public:
    LocalRef(JNIEnv *env, T ref) : env_(env), ref_(ref)
    {
    }
    ~LocalRef()
    {
        env_->DeleteLocalRef(ref_);
    }
    LocalRef(const LocalRef&) = delete;
    LocalRef& operator=(const LocalRef&) = delete;

    T Get() const
    {
        return ref_;
    }

  private:
    JNIEnv *env_;
    T ref_;
};

// Takes a pending exception away and stops the run.
bool TookException(Session& session)
{
    const jthrowable thrown = session.env->ExceptionOccurred();
    if (thrown == nullptr)
    {
        return false;
    }
    session.env->ExceptionClear();
    if (session.thrown == nullptr)
    {
        session.thrown = thrown;
    }
    else
    {
        session.env->DeleteLocalRef(thrown);
    }
    fe_cancel(session.core);
    return true;
}

Session& FromContext(void *context)
{
    return *static_cast<Session *>(context);
}

Session *FromHandle(jlong handle)
{
    return reinterpret_cast<Session *>(static_cast<std::intptr_t>(handle));
}

jint ToJint(std::uint32_t value)
{
    return static_cast<jint>(std::min(value, std::uint32_t{INT32_MAX}));
}

std::int32_t PipeRead(void *context, std::uint8_t *buffer, std::uint32_t capacity, std::uint32_t timeout_ms)
{
    Session& session = FromContext(context);
    JNIEnv *env = session.env;
    const jsize size = ToJint(capacity);
    const LocalRef array(env, env->NewByteArray(size));
    if (TookException(session))
    {
        return -1;
    }
    const jint count = env->CallIntMethod(session.callbacks, session.pipe_read, array.Get(), ToJint(timeout_ms));
    if (TookException(session))
    {
        return -1;
    }
    if (count > 0 && count <= size) // the core refuses a larger count itself
    {
        env->GetByteArrayRegion(array.Get(), 0, count, reinterpret_cast<jbyte *>(buffer));
    }
    return count;
}

std::int32_t PipeWrite(void *context, const std::uint8_t *data, std::uint32_t size, std::uint32_t timeout_ms)
{
    Session& session = FromContext(context);
    JNIEnv *env = session.env;
    const LocalRef array(env, env->NewByteArray(ToJint(size)));
    if (TookException(session))
    {
        return -1;
    }
    env->SetByteArrayRegion(array.Get(), 0, ToJint(size), reinterpret_cast<const jbyte *>(data));
    const jboolean accepted =
        env->CallBooleanMethod(session.callbacks, session.pipe_write, array.Get(), ToJint(timeout_ms));
    return !TookException(session) && accepted == JNI_TRUE ? 0 : -1;
}

void OnLog(void *context, std::int32_t level, const char *text)
{
    Session& session = FromContext(context);
    const LocalRef message(session.env, session.env->NewStringUTF(text));
    if (!TookException(session))
    {
        session.env->CallVoidMethod(session.callbacks, session.on_log, level, message.Get());
        TookException(session);
    }
}

void OnProgress(void *context, const fe_progress *progress)
{
    Session& session = FromContext(context);
    const LocalRef phase(session.env, session.env->NewStringUTF(progress->phase));
    if (!TookException(session))
    {
        session.env->CallVoidMethod(session.callbacks, session.on_progress, phase.Get(), progress->phase_index,
                                    progress->phase_count, progress->done, progress->total);
        TookException(session);
    }
}

std::int32_t OnPrompt(void *context, const fe_prompt *prompt)
{
    Session& session = FromContext(context);
    JNIEnv *env = session.env;
    const LocalRef string_class(env, env->FindClass("java/lang/String"));
    if (TookException(session))
    {
        return FE_RESPONSE_DECLINE;
    }
    const LocalRef arguments(env, env->NewObjectArray(ToJint(prompt->argument_count * 2), string_class.Get(), nullptr));
    if (TookException(session))
    {
        return FE_RESPONSE_DECLINE;
    }
    for (std::uint32_t i = 0; i < prompt->argument_count * 2; ++i)
    {
        const fe_argument& argument = prompt->arguments[i / 2];
        const LocalRef text(env, env->NewStringUTF(i % 2 == 0 ? argument.key : argument.value));
        if (TookException(session))
        {
            return FE_RESPONSE_DECLINE;
        }
        env->SetObjectArrayElement(arguments.Get(), ToJint(i), text.Get());
    }
    const jboolean accepted =
        env->CallBooleanMethod(session.callbacks, session.on_prompt, prompt->kind, arguments.Get());
    return !TookException(session) && accepted == JNI_TRUE ? FE_RESPONSE_ACCEPT : FE_RESPONSE_DECLINE;
}

void OnRom(void *context, const std::uint8_t *rom, std::uint32_t size)
{
    Session& session = FromContext(context);
    JNIEnv *env = session.env;
    const LocalRef array(env, env->NewByteArray(ToJint(size)));
    if (!TookException(session))
    {
        env->SetByteArrayRegion(array.Get(), 0, ToJint(size), reinterpret_cast<const jbyte *>(rom));
        env->CallVoidMethod(session.callbacks, session.on_rom, array.Get());
        TookException(session);
    }
}

// False with a Java exception pending when a method is missing.
bool FindMethods(JNIEnv *env, Session& session)
{
    const LocalRef type(env, env->GetObjectClass(session.callbacks));
    const auto find = [&](jmethodID& method, const char *name, const char *signature)
    {
        method = env->GetMethodID(type.Get(), name, signature);
        return method != nullptr;
    };
    return find(session.pipe_read, "pipeRead", "([BI)I") && find(session.pipe_write, "pipeWrite", "([BI)Z") &&
           find(session.on_log, "onLog", "(ILjava/lang/String;)V") &&
           find(session.on_progress, "onProgress", "(Ljava/lang/String;IIII)V") &&
           find(session.on_prompt, "onPrompt", "(I[Ljava/lang/String;)Z") && find(session.on_rom, "onRom", "([B)V") &&
           find(session.on_error, "onError", "(ILjava/lang/String;)V");
}

// Returns an FE_OUTCOME_ value, unless a Java exception is pending afterwards.
// A NULL `rom` reads.
jint Run(JNIEnv *env, Session& session, jstring protocol_id, const std::uint8_t *rom, jsize rom_size)
{
    const char *protocol = env->GetStringUTFChars(protocol_id, nullptr);
    if (protocol == nullptr)
    {
        return FE_OUTCOME_FAILED; // with an exception pending
    }
    session.env = env;
    session.thrown = nullptr;
    const fe_request request{.operation = rom == nullptr ? FE_OPERATION_READ : FE_OPERATION_WRITE,
                             .protocol_id = protocol,
                             .rom = rom,
                             .rom_len = static_cast<std::uint32_t>(rom_size)};
    fe_error error{};
    const std::int32_t outcome = fe_run(session.core, &request, &error);
    env->ReleaseStringUTFChars(protocol_id, protocol);
    if (session.thrown == nullptr && outcome == FE_OUTCOME_FAILED)
    {
        const LocalRef detail(env, env->NewStringUTF(error.detail));
        if (detail.Get() != nullptr)
        {
            env->CallVoidMethod(session.callbacks, session.on_error, error.kind, detail.Get());
        }
    }
    if (session.thrown != nullptr)
    {
        env->Throw(session.thrown);
    }
    return outcome;
}

void Destroy(JNIEnv *env, Session *session)
{
    fe_session_destroy(session->core);
    env->DeleteGlobalRef(session->callbacks);
    delete session;
}

} // namespace

extern "C" JNIEXPORT jint JNICALL Java_io_github_rcusstackwalker_fastecu_core_NativeCore_apiVersion(JNIEnv *, jclass)
{
    return static_cast<jint>(fe_api_version());
}

extern "C" JNIEXPORT jlong JNICALL Java_io_github_rcusstackwalker_fastecu_core_NativeCore_create(JNIEnv *env, jclass,
                                                                                                 jobject callbacks)
{
    auto *session = new (std::nothrow) Session;
    if (session == nullptr)
    {
        return 0;
    }
    session->callbacks = env->NewGlobalRef(callbacks);
    if (session->callbacks != nullptr && FindMethods(env, *session))
    {
        const fe_host host{.ctx = session,
                           .pipe_read = PipeRead,
                           .pipe_write = PipeWrite,
                           .on_log = OnLog,
                           .on_progress = OnProgress,
                           .on_prompt = OnPrompt,
                           .on_rom = OnRom};
        session->core = fe_session_create(&host, FE_ADAPTER_OPENPORT2);
    }
    if (session->core == nullptr)
    {
        Destroy(env, session);
        return 0;
    }
    return static_cast<jlong>(reinterpret_cast<std::intptr_t>(session));
}

extern "C" JNIEXPORT jint JNICALL Java_io_github_rcusstackwalker_fastecu_core_NativeCore_read(JNIEnv *env, jclass,
                                                                                              jlong handle,
                                                                                              jstring protocol_id)
{
    return Run(env, *FromHandle(handle), protocol_id, nullptr, 0);
}

extern "C" JNIEXPORT jint JNICALL Java_io_github_rcusstackwalker_fastecu_core_NativeCore_write(JNIEnv *env, jclass,
                                                                                               jlong handle,
                                                                                               jstring protocol_id,
                                                                                               jbyteArray rom)
{
    // A copy, so that the JVM can move the array during the run. One byte more,
    // because an empty ROM must not look like a read.
    const jsize size = env->GetArrayLength(rom);
    std::vector<std::uint8_t> copy;
    try
    {
        copy.resize(static_cast<std::size_t>(size) + 1);
    }
    catch (const std::bad_alloc&)
    {
        const LocalRef type(env, env->FindClass("java/lang/OutOfMemoryError"));
        if (type.Get() != nullptr)
        {
            env->ThrowNew(type.Get(), "no memory for the ROM");
        }
        return FE_OUTCOME_FAILED;
    }
    env->GetByteArrayRegion(rom, 0, size, reinterpret_cast<jbyte *>(copy.data()));
    return Run(env, *FromHandle(handle), protocol_id, copy.data(), size);
}

extern "C" JNIEXPORT void JNICALL Java_io_github_rcusstackwalker_fastecu_core_NativeCore_cancel(JNIEnv *, jclass,
                                                                                                jlong handle)
{
    fe_cancel(FromHandle(handle)->core);
}

extern "C" JNIEXPORT void JNICALL Java_io_github_rcusstackwalker_fastecu_core_NativeCore_destroy(JNIEnv *env, jclass,
                                                                                                 jlong handle)
{
    Destroy(env, FromHandle(handle));
}
