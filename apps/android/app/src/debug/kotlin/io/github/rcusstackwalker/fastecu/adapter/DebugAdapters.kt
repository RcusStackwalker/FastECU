package io.github.rcusstackwalker.fastecu.adapter

import java.io.IOException
import kotlinx.coroutines.flow.MutableStateFlow

/** An adapter behind `apps/wire_server`, reached through `adb reverse`. */
private class TcpAdapter : AdapterSource {
    override val label = "Debug: over TCP"
    override val state = MutableStateFlow(AdapterState.READY)
    override val address = MutableStateFlow("127.0.0.1:29100")

    override fun requestAccess() = Unit

    override fun open(): BytePipe {
        val (host, port) =
            address.value.split(':').takeIf { it.size == 2 && it[1].toIntOrNull() in 1..65535 }
                ?: throw IOException("the address must be host:port")
        return TcpPipe(host, port.toInt())
    }
}

fun debugAdapters(): List<AdapterSource> = listOf(TcpAdapter())
