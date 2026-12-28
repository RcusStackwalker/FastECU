package io.github.rcusstackwalker.fastecu

import java.io.Closeable
import java.io.File

/** A running `colt_simulator`, built by `scripts/android-native-libs.sh host`. */
class Simulator(vararg options: String) : Closeable {
    private val process =
        ProcessBuilder(File(System.getProperty("simulator")!!).path, *options)
            .redirectErrorStream(true)
            .start()

    val port: Int = process.inputStream.bufferedReader().readLine().substringAfterLast(':').toInt()

    override fun close() {
        process.destroy()
        process.waitFor()
    }
}
