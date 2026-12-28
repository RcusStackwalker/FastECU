package io.github.rcusstackwalker.fastecu.adapter

/** What identifies a USB interface. The direction flags are about bulk endpoints. */
data class InterfaceInfo(val id: Int, val usbClass: Int, val bulkIn: Boolean, val bulkOut: Boolean)

data class OpenPortInterfaces(val control: Int, val data: Int)

private const val VENDOR = 0x0403
private const val PRODUCT = 0xCC4D
private const val CLASS_CDC_CONTROL = 2
private const val CLASS_CDC_DATA = 10

/** The interface ids of an OpenPort 2.0, which is a CDC-ACM serial device. Null for anything else. */
fun openPortInterfaces(vendor: Int, product: Int, interfaces: List<InterfaceInfo>): OpenPortInterfaces? {
    if (vendor != VENDOR || product != PRODUCT) {
        return null
    }
    val control = interfaces.find { it.usbClass == CLASS_CDC_CONTROL } ?: return null
    val data = interfaces.find { it.usbClass == CLASS_CDC_DATA && it.bulkIn && it.bulkOut } ?: return null
    return OpenPortInterfaces(control.id, data.id)
}
