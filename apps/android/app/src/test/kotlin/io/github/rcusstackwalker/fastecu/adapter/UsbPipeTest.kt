package io.github.rcusstackwalker.fastecu.adapter

import java.util.concurrent.LinkedBlockingQueue
import kotlin.concurrent.thread
import org.junit.After
import org.junit.Assert.assertArrayEquals
import org.junit.Assert.assertEquals
import org.junit.Assert.assertFalse
import org.junit.Assert.assertTrue
import org.junit.Rule
import org.junit.Test
import org.junit.rules.Timeout

/** An adapter that delivers what the test queues and accepts at most [accepts] bytes at once. */
private class FakeLink : UsbLink {
    private val incoming = LinkedBlockingQueue<ByteArray>()
    val sent = mutableListOf<Byte>()
    var accepts = Int.MAX_VALUE
    @Volatile var receiving = false
    @Volatile var closedWhileReceiving = false
    @Volatile var closed = false

    fun deliver(vararg bytes: Byte) = incoming.put(bytes)

    override fun receive(): ByteArray? {
        receiving = true
        return try {
            incoming.take().takeIf { it !== END }
        } finally {
            receiving = false
        }
    }

    override fun send(data: ByteArray, offset: Int, length: Int, timeoutMs: Int): Int {
        if (accepts < 0) {
            return -1
        }
        if (accepts == 0) {
            Thread.sleep(minOf(timeoutMs, 10).toLong())
        }
        val count = minOf(length, accepts)
        sent += data.asList().subList(offset, offset + count)
        return count
    }

    override fun stop() = incoming.put(END)

    override fun close() {
        closedWhileReceiving = receiving
        closed = true
    }

    private companion object {
        val END = ByteArray(0)
    }
}

class UsbPipeTest {
    @get:Rule
    val limit: Timeout = Timeout.seconds(10)

    private val link = FakeLink()
    private val pipe = UsbPipe(link)

    @After
    fun close() = pipe.close()

    private fun read(size: Int, timeoutMs: Int = 2000): List<Byte>? {
        val buffer = ByteArray(size)
        val count = pipe.read(buffer, timeoutMs)
        return if (count < 0) null else buffer.asList().subList(0, count)
    }

    private fun elapsedMs(action: () -> Unit): Long {
        val start = System.nanoTime()
        action()
        return (System.nanoTime() - start) / 1_000_000
    }

    @Test
    fun readWaitsNoLongerThanItsTimeout() {
        val waited = elapsedMs { assertEquals(emptyList<Byte>(), read(10, 50)) }
        assertTrue("$waited ms", waited in 40..1000)
    }

    @Test
    fun aLargePacketIsReadInPartsWithoutLoss() {
        val packet = ByteArray(512) { it.toByte() }
        link.deliver(*packet)
        link.deliver(7)

        val received = mutableListOf<Byte>()
        while (received.size < 513) {
            received += read(100)!!
        }
        assertArrayEquals(packet + 7, received.toByteArray())
    }

    @Test
    fun unpluggingEndsAWaitingRead() {
        link.deliver(1, 2)
        thread {
            Thread.sleep(50)
            link.stop()
        }
        assertEquals(listOf<Byte>(1, 2), read(10))
        val waited = elapsedMs { assertEquals(null, read(10)) }
        assertTrue("$waited ms", waited < 1000)
        assertEquals(null, read(10))
    }

    @Test
    fun whatArrivedBeforeAnUnplugIsStillRead() {
        link.deliver(1)
        link.deliver(2)
        link.stop()
        assertEquals(listOf<Byte>(1), read(10))
        assertEquals(listOf<Byte>(2), read(10))
        assertEquals(null, read(10))
    }

    @Test
    fun writeContinuesAfterAPartialSend() {
        link.accepts = 100
        val data = ByteArray(250) { it.toByte() }
        assertTrue(pipe.write(data, 1000))
        assertArrayEquals(data, link.sent.toByteArray())
    }

    @Test
    fun writeGivesUpAtItsDeadline() {
        link.accepts = 0
        val waited = elapsedMs { assertFalse(pipe.write(byteArrayOf(1), 50)) }
        assertTrue("$waited ms", waited in 40..1000)
    }

    @Test
    fun aRefusedWriteFails() {
        link.accepts = -1
        assertFalse(pipe.write(byteArrayOf(1), 1000))
    }

    @Test
    fun closeEndsTheReaderBeforeClosingTheLink() {
        while (!link.receiving) Thread.sleep(1)
        pipe.close()
        assertTrue(link.closed)
        assertFalse(link.closedWhileReceiving)
        assertEquals(null, read(10))
        pipe.close()
    }
}
