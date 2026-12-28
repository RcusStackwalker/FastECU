package io.github.rcusstackwalker.fastecu.adapter

import java.io.IOException
import java.net.InetAddress
import java.net.ServerSocket
import org.junit.After
import org.junit.Assert.assertArrayEquals
import org.junit.Assert.assertEquals
import org.junit.Assert.assertFalse
import org.junit.Assert.assertThrows
import org.junit.Assert.assertTrue
import org.junit.Test

class TcpPipeTest {
    private val server = ServerSocket(0, 1, InetAddress.getLoopbackAddress())
    private val pipe = TcpPipe("127.0.0.1", server.localPort)
    private val peer = server.accept()
    private val buffer = ByteArray(16)

    @After
    fun close() {
        pipe.close()
        peer.close()
        server.close()
    }

    @Test
    fun carriesBytesBothWays() {
        assertTrue(pipe.write(byteArrayOf(1, 2, 3), 100))
        assertArrayEquals(byteArrayOf(1, 2, 3), peer.getInputStream().readNBytes(3))

        peer.getOutputStream().write(byteArrayOf(4, 5))
        assertEquals(2, pipe.read(buffer, 1000))
        assertArrayEquals(byteArrayOf(4, 5), buffer.copyOf(2))
    }

    @Test
    fun aReadWithNoDataTimesOut() = assertEquals(0, pipe.read(buffer, 5))

    @Test
    fun aClosedPeerReadsAsDisconnected() {
        peer.close()
        assertEquals(-1, pipe.read(buffer, 1000))
    }

    @Test
    fun aClosedPipeIsDisconnected() {
        pipe.close()
        assertEquals(-1, pipe.read(buffer, 5))
        assertFalse(pipe.write(byteArrayOf(1), 5))
    }

    @Test
    fun nobodyListeningIsAnError() {
        server.close()
        assertThrows(IOException::class.java) { TcpPipe("127.0.0.1", server.localPort) }
    }
}
