package io.github.rcusstackwalker.fastecu.core

/** The functions of `apps/android/jni/fastecu_jni.cpp`. Use [NativeFlashCore] instead. */
internal object NativeCore {
    /** The `FE_API_VERSION` this app was written for. */
    const val API_VERSION = 1

    init {
        System.loadLibrary("fastecu_jni")
    }

    @JvmStatic
    external fun apiVersion(): Int

    /** 0 on failure. The result goes to every other function until [destroy]. */
    @JvmStatic
    external fun create(callbacks: NativeCallbacks): Long

    /** Runs a read and returns an `FE_OUTCOME_` value, or throws what a callback threw. */
    @JvmStatic
    external fun read(session: Long, protocolId: String): Int

    /** Like [read], but writes [rom], a whole file. */
    @JvmStatic
    external fun write(session: Long, protocolId: String, rom: ByteArray): Int

    @JvmStatic
    external fun cancel(session: Long)

    @JvmStatic
    external fun destroy(session: Long)
}

/** What the core calls, on the thread inside [NativeCore.read] or [NativeCore.write]. The shim finds these by name. */
internal interface NativeCallbacks {
    fun pipeRead(buffer: ByteArray, timeoutMs: Int): Int

    fun pipeWrite(data: ByteArray, timeoutMs: Int): Boolean

    fun onLog(level: Int, text: String)

    fun onProgress(phase: String, index: Int, count: Int, done: Int, total: Int)

    /** [arguments] holds keys and values in turn. */
    fun onPrompt(kind: Int, arguments: Array<String>): Boolean

    fun onRom(rom: ByteArray)

    /** The error of a failed run, before that function returns. */
    fun onError(kind: Int, detail: String)
}
