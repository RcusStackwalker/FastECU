package io.github.rcusstackwalker.fastecu.adapter

import kotlinx.coroutines.flow.MutableStateFlow
import kotlinx.coroutines.flow.StateFlow

/** Something the app can read through. */
interface AdapterSource {
    val label: String

    /** Present, and this app may use it. */
    val ready: StateFlow<Boolean>

    /** Where to find the adapter, when the operator types that. Debug builds only. */
    val address: MutableStateFlow<String>?
        get() = null

    /** Asks the operator for permission, if that is what is missing. */
    fun requestAccess()

    /** Called on the worker thread. Throws when the adapter cannot be opened. */
    fun open(): BytePipe
}
