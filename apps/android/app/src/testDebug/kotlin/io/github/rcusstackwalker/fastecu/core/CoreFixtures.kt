package io.github.rcusstackwalker.fastecu.core

import io.github.rcusstackwalker.fastecu.adapter.BytePipe

internal class RecordingHost(
    val progressed: (Progress) -> Unit = {},
    val logged: (String) -> Unit = {},
    val answer: (Int) -> Boolean = { it == CorePrompt.BEGIN },
) : RunHost {
    val log = mutableListOf<String>()
    val progress = mutableListOf<Progress>()
    val prompts = mutableListOf<Int>()
    val arguments = mutableMapOf<Int, Map<String, String>>()

    override fun onLog(level: Int, text: String) {
        log += text
        logged(text)
    }

    override fun onProgress(progress: Progress) {
        this.progress += progress
        progressed(progress)
    }

    override fun onPrompt(kind: Int, arguments: Map<String, String>): Boolean {
        prompts += kind
        this.arguments[kind] = arguments
        return answer(kind)
    }
}

/** Counts what reaches the adapter, and can fail on demand. */
internal class WatchedPipe(
    val pipe: BytePipe,
    val onRead: (Int) -> Unit = {},
    val onWrite: (Int) -> Unit = {},
) : BytePipe by pipe {
    var reads = 0
    var writes = 0

    override fun read(buffer: ByteArray, timeoutMs: Int): Int {
        onRead(++reads)
        return pipe.read(buffer, timeoutMs)
    }

    override fun write(data: ByteArray, timeoutMs: Int): Boolean {
        onWrite(++writes)
        return pipe.write(data, timeoutMs)
    }
}
