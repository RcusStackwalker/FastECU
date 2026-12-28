package io.github.rcusstackwalker.fastecu.adapter

import kotlinx.coroutines.flow.MutableStateFlow
import kotlinx.coroutines.flow.StateFlow

enum class AdapterState {
    ABSENT,

    /** Connected, but the operator has not let this app use it yet. */
    NEEDS_ACCESS,
    READY,
}

/** Something the app can read through. */
interface AdapterSource {
    val label: String

    val state: StateFlow<AdapterState>

    /** Where to find the adapter, when the operator types that. Debug builds only. */
    val address: MutableStateFlow<String>?
        get() = null

    /** Asks the operator, in [AdapterState.NEEDS_ACCESS]. */
    fun requestAccess()

    /** Called on the worker thread. Throws when the adapter cannot be opened. */
    fun open(): BytePipe
}
