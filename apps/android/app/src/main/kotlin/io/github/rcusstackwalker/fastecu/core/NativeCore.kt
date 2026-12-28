package io.github.rcusstackwalker.fastecu.core

/** The flashing core behind `src/core_api/fastecu_core.h`. */
object NativeCore {
    /** The `FE_API_VERSION` this app was written for. */
    const val API_VERSION = 1

    init {
        System.loadLibrary("fastecu_jni")
    }

    @JvmStatic
    external fun apiVersion(): Int
}
