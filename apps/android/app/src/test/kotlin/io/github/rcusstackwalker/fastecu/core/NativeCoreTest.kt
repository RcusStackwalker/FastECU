package io.github.rcusstackwalker.fastecu.core

import org.junit.Assert.assertEquals
import org.junit.Test

class NativeCoreTest {
    @Test
    fun loadsTheCoreItWasBuiltFor() = assertEquals(NativeCore.API_VERSION, NativeCore.apiVersion())
}
