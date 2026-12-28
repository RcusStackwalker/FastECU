package io.github.rcusstackwalker.fastecu.ui

import androidx.annotation.StringRes
import io.github.rcusstackwalker.fastecu.R
import io.github.rcusstackwalker.fastecu.adapter.AdapterState
import io.github.rcusstackwalker.fastecu.core.CoreError
import io.github.rcusstackwalker.fastecu.run.Job
import io.github.rcusstackwalker.fastecu.run.RunState
import java.time.LocalDateTime
import java.time.format.DateTimeFormatter
import java.util.Locale

/** What a failure before any erase means to the operator. The core's detail goes below it. */
@StringRes
fun failureText(failed: RunState.Failed): Int =
    when {
        failed.job is Job.Write -> R.string.failed_write
        failed.error == CoreError.DISCONNECTED -> R.string.failed_disconnected
        else -> R.string.failed_other
    }

@StringRes
fun adapterText(state: AdapterState): Int =
    when (state) {
        AdapterState.ABSENT -> R.string.adapter_absent
        AdapterState.NEEDS_ACCESS -> R.string.adapter_needs_access
        AdapterState.READY -> R.string.adapter_ready
    }

fun suggestedName(sizeKib: Int, now: LocalDateTime): String =
    "colt-${sizeKib}k-${now.format(DateTimeFormatter.ofPattern("yyyyMMdd-HHmm", Locale.ROOT))}.bin"

/** How much of a phase is done, from 0 to 1. */
fun fraction(done: Int, total: Int): Float = if (total <= 0) 0f else (done.toFloat() / total).coerceIn(0f, 1f)
