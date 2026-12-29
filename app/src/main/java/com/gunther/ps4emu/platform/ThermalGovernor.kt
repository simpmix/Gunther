package com.gunther.ps4emu.platform

import android.content.Context
import android.os.Build
import android.os.PerformanceHintManager
import android.os.PowerManager

/**
 * Adaptive thermal & frame-pacing governor powered by Android PowerManager.getThermalHeadroom()
 * and ADPF (PerformanceHintManager, API 31+). Adjusts internal resolution scale proactively
 * before mobile SoC thermal throttling drops frames.
 */
class ThermalGovernor(context: Context) {
    private val powerManager = context.getSystemService(Context.POWER_SERVICE) as? PowerManager
    private val hintManager = if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.S) {
        context.getSystemService(Context.PERFORMANCE_HINT_SERVICE) as? PerformanceHintManager
    } else {
        null
    }
    private var hintSession: PerformanceHintManager.Session? = null
    private var currentScale: Float = 1.0f

    fun startSession(targetFps: Int, renderThreadIds: IntArray) {
        val hm = hintManager ?: return
        if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.S && renderThreadIds.isNotEmpty()) {
            val targetNs = (1_000_000_000L / targetFps.coerceIn(15, 120))
            runCatching {
                hintSession?.close()
                hintSession = hm.createHintSession(renderThreadIds, targetNs)
            }
        }
    }

    fun reportActualWorkDurationNs(durationNs: Long) {
        if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.S) {
            hintSession?.reportActualWorkDuration(durationNs.coerceAtLeast(1_000_000L))
        }
    }

    /**
     * Returns recommended internal resolution multiplier in [0.5f, 1.0f]
     * based on predictive thermal headroom over the next 10 seconds.
     */
    fun sampleRecommendedScale(aggressive: Boolean = false): Float {
        val pm = powerManager
        if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.R && pm != null) {
            val headroom = runCatching { pm.getThermalHeadroom(10) }.getOrDefault(Float.NaN)
            if (headroom.isFinite()) {
                currentScale = when {
                    headroom >= 0.98f -> 0.50f
                    headroom >= 0.90f -> if (aggressive) 0.50f else 0.75f
                    headroom >= 0.80f -> 0.85f
                    else -> 1.0f
                }
            }
        }
        return currentScale
    }

    fun close() {
        if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.S) {
            hintSession?.close()
            hintSession = null
        }
    }
}
