package io.github.rcusstackwalker.fastecu.adapter

import org.junit.Assert.assertEquals
import org.junit.Assert.assertNull
import org.junit.Test

class OpenPortUsbTest {
    private val control = InterfaceInfo(id = 0, usbClass = 2, bulkIn = false, bulkOut = false)
    private val data = InterfaceInfo(id = 1, usbClass = 10, bulkIn = true, bulkOut = true)

    @Test
    fun findsTheInterfacesOfAnOpenPort() =
        assertEquals(OpenPortInterfaces(0, 1), openPortInterfaces(0x0403, 0xCC4D, listOf(control, data)))

    @Test
    fun anotherDeviceIsNotAnOpenPort() {
        assertNull(openPortInterfaces(0x0403, 0x6001, listOf(control, data)))
        assertNull(openPortInterfaces(0x1234, 0xCC4D, listOf(control, data)))
    }

    @Test
    fun aMissingEndpointOrInterfaceIsRefused() {
        assertNull(openPortInterfaces(0x0403, 0xCC4D, listOf(control, data.copy(bulkOut = false))))
        assertNull(openPortInterfaces(0x0403, 0xCC4D, listOf(control, data.copy(bulkIn = false))))
        assertNull(openPortInterfaces(0x0403, 0xCC4D, listOf(data)))
    }
}
