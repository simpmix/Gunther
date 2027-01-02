package com.gunther.ps4emu.platform

import android.content.Context
import android.content.Intent
import android.content.IntentFilter
import android.os.BatteryManager
import android.os.Build
import android.os.PerformanceHintManager
import android.os.PowerManager
import android.os.SystemClock

/**
 * Result of predictive "Thermal Sweet Spot" evaluation.
 *
 * [coreMode] matches native `EmulatorBridge.nativeSetCoreAffinityMode(mode)`:
 * - `0` = AUTO / PRIME+BIG
 * - `1` = MAX_PRIME
 * - `2` = BIG_ONLY_COOL
 * - `3` = EFFICIENCY
 */
data class ThermalDecision(
    val resScale: Float = 1.00f,
    val coreMode: Int = 0,
    val lowHeatPacing: Boolean = true,
    val label: String = "PRIME PEAK",
    val headroomPct: Int = 0
)

/**
 * Adaptive predictive thermal & frame-pacing governor.
 *
 * Sensor priority:
 * 1. API 30+: `PowerManager.getThermalHeadroom(forecastSeconds = 5)`
 * 2. API 29+ fallback: `PowerManager.currentThermalStatus`
 * 3. API 28 fallback: battery temperature slope via `ACTION_BATTERY_CHANGED`
 *
 * Tracks thermal velocity (`dHeadroom/dt`) and applies a 4-stage hysteresis state machine
 * to shift off hot Prime cores *before* Android clamps clocks aggressively, without flicker.
 */
class ThermalGovernor(context: Context) {
    private val appContext = context.applicationContext
    private val powerManager = appContext.getSystemService(Context.POWER_SERVICE) as? PowerManager
    private val hintManager = if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.S) {
        appContext.getSystemService(Context.PERFORMANCE_HINT_SERVICE) as? PerformanceHintManager
    } else {
        null
    }
    private var hintSession: PerformanceHintManager.Session? = null

    private var stage: Int = STAGE_PRIME_PEAK
    private var lastStageChangeMs: Long = 0L
    private var lastSampleMs: Long = 0L
    private var lastHeadroom: Float = Float.NaN
    private var smoothedVelocity: Float = 0f
    private var currentScale: Float = 1.0f

    fun startSession(targetFps: Int, renderThreadIds: IntArray) {
        val hm = hintManager ?: return
        if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.S && renderThreadIds.isNotEmpty()) {
            val targetNs = 1_000_000_000L / targetFps.coerceIn(15, 120)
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
     * Evaluates thermal headroom + thermal velocity (`dHeadroom/dt`) with 4-stage hysteresis:
     * - `PRIME PEAK`   (< 0.70, not spiking fast): 1.00x, coreMode=0 (Prime+Big), user lowHeatPacing
     * - `SWEET SPOT`   (0.70..0.86 or rising fast): 0.88x, coreMode=2 (Big-Only), lowHeatPacing=true
     * - `COOL GUARD`   (0.86..0.95):                0.75x, coreMode=2 (Big-Only), lowHeatPacing=true
     * - `THERMAL SAVE` (>= 0.95):                   0.65x, coreMode=2 (Big-Only), lowHeatPacing=true
     */
    fun sampleDecision(
        aggressive: Boolean = false,
        userLowHeatPacing: Boolean = true
    ): ThermalDecision {
        val nowMs = SystemClock.elapsedRealtime()
        val rawHeadroom = readThermalHeadroom()
        val headroom = if (rawHeadroom.isFinite()) rawHeadroom.coerceIn(0f, 1.25f) else 0.45f

        if (lastHeadroom.isFinite() && lastSampleMs > 0L) {
            val dtSec = ((nowMs - lastSampleMs) / 1000f)
            if (dtSec >= 0.5f) {
                val instantVel = ((headroom - lastHeadroom) / dtSec).coerceIn(-0.20f, 0.20f)
                smoothedVelocity = 0.60f * instantVel + 0.40f * smoothedVelocity
                lastHeadroom = headroom
                lastSampleMs = nowMs
            }
        } else {
            lastHeadroom = headroom
            lastSampleMs = nowMs
            smoothedVelocity = 0f
        }

        val risingFastThreshold = if (aggressive) 0.010f else 0.015f
        val risingFast = smoothedVelocity >= risingFastThreshold
        val predictiveLead = if (smoothedVelocity > 0.005f) {
            (smoothedVelocity * if (aggressive) 6.0f else 4.0f).coerceAtMost(0.10f)
        } else 0f
        val aggBias = if (aggressive) 0.04f else 0f
        val effective = headroom + predictiveLead + aggBias

        val nextStage = computeNextStage(
            currentStage = stage,
            effective = effective,
            risingFast = risingFast,
            elapsedSinceChangeMs = nowMs - lastStageChangeMs
        )
        if (nextStage != stage) {
            stage = nextStage
            lastStageChangeMs = nowMs
        }

        val headroomPct = (headroom.coerceIn(0f, 1.0f) * 100f).toInt().coerceIn(0, 100)
        val decision = when (stage) {
            STAGE_PRIME_PEAK -> ThermalDecision(
                resScale = 1.00f,
                coreMode = 0,
                lowHeatPacing = userLowHeatPacing,
                label = "PRIME PEAK",
                headroomPct = headroomPct
            )
            STAGE_SWEET_SPOT -> ThermalDecision(
                resScale = 0.88f,
                coreMode = 2,
                lowHeatPacing = true,
                label = "SWEET SPOT",
                headroomPct = headroomPct
            )
            STAGE_COOL_GUARD -> ThermalDecision(
                resScale = 0.75f,
                coreMode = 2,
                lowHeatPacing = true,
                label = "COOL GUARD",
                headroomPct = headroomPct
            )
            else -> ThermalDecision(
                resScale = 0.65f,
                coreMode = 2,
                lowHeatPacing = true,
                label = "THERMAL SAVE",
                headroomPct = headroomPct
            )
        }
        currentScale = decision.resScale
        return decision
    }

    /**
     * Backwards-compatible helper returning recommended internal resolution multiplier.
     */
    fun sampleRecommendedScale(aggressive: Boolean = false): Float {
        return sampleDecision(aggressive = aggressive).resScale
    }

    private fun computeNextStage(
        currentStage: Int,
        effective: Float,
        risingFast: Boolean,
        elapsedSinceChangeMs: Long
    ): Int {
        // Immediate escalation when temperature climbs toward throttling threshold.
        val upTarget = when {
            effective >= THRESH_SAVE -> STAGE_THERMAL_SAVE
            effective >= THRESH_GUARD -> STAGE_COOL_GUARD
            effective >= THRESH_SWEET || (risingFast && effective >= THRESH_PREDICT_SWEET) -> STAGE_SWEET_SPOT
            else -> STAGE_PRIME_PEAK
        }
        if (upTarget > currentStage) return upTarget

        // Graceful hysteretic step-down one stage at a time with deadband + cool-down dwell.
        if (elapsedSinceChangeMs < COOL_DOWN_DWELL_MS || smoothedVelocity > 0.008f) {
            return currentStage
        }
        return when (currentStage) {
            STAGE_THERMAL_SAVE -> if (effective < THRESH_SAVE - HYSTERESIS_BAND) STAGE_COOL_GUARD else currentStage
            STAGE_COOL_GUARD -> if (effective < THRESH_GUARD - HYSTERESIS_BAND) STAGE_SWEET_SPOT else currentStage
            STAGE_SWEET_SPOT -> if (effective < THRESH_SWEET - HYSTERESIS_BAND) STAGE_PRIME_PEAK else currentStage
            else -> STAGE_PRIME_PEAK
        }
    }

    private fun readThermalHeadroom(): Float {
        val pm = powerManager
        // Primary (API 30+): predictive 5-second thermal headroom forecast
        if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.R && pm != null) {
            val h = runCatching { pm.getThermalHeadroom(5) }.getOrDefault(Float.NaN)
            if (h.isFinite() && h >= 0f) return h
        }
        // Fallback (API 29+): discrete PowerManager thermal severity status
        if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.Q && pm != null) {
            val status = runCatching { pm.currentThermalStatus }.getOrDefault(-1)
            if (status >= 0) {
                return when (status) {
                    PowerManager.THERMAL_STATUS_NONE -> 0.45f
                    PowerManager.THERMAL_STATUS_LIGHT -> 0.72f
                    PowerManager.THERMAL_STATUS_MODERATE -> 0.83f
                    PowerManager.THERMAL_STATUS_SEVERE -> 0.91f
                    PowerManager.THERMAL_STATUS_CRITICAL -> 0.96f
                    PowerManager.THERMAL_STATUS_EMERGENCY,
                    PowerManager.THERMAL_STATUS_SHUTDOWN -> 1.00f
                    else -> 0.55f
                }
            }
        }
        // Fallback (API 28): battery temperature mapped to normalized thermal headroom [0, 1]
        val battIntent = runCatching {
            appContext.registerReceiver(null, IntentFilter(Intent.ACTION_BATTERY_CHANGED))
        }.getOrNull()
        val tenthsC = battIntent?.getIntExtra(BatteryManager.EXTRA_TEMPERATURE, -1) ?: -1
        if (tenthsC > 0) {
            val tempC = tenthsC / 10f
            return when {
                tempC <= 30f -> 0.40f
                tempC <= 38f -> 0.40f + (tempC - 30f) / 8f * 0.30f // 0.40 -> 0.70
                tempC <= 42f -> 0.70f + (tempC - 38f) / 4f * 0.16f // 0.70 -> 0.86
                tempC <= 45f -> 0.86f + (tempC - 42f) / 3f * 0.09f // 0.86 -> 0.95
                else -> (0.95f + (tempC - 45f) * 0.02f).coerceAtMost(1.05f)
            }
        }
        return Float.NaN
    }

    fun close() {
        if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.S) {
            hintSession?.close()
            hintSession = null
        }
    }

    companion object {
        private const val STAGE_PRIME_PEAK = 0
        private const val STAGE_SWEET_SPOT = 1
        private const val STAGE_COOL_GUARD = 2
        private const val STAGE_THERMAL_SAVE = 3

        private const val THRESH_PREDICT_SWEET = 0.62f
        private const val THRESH_SWEET = 0.70f
        private const val THRESH_GUARD = 0.86f
        private const val THRESH_SAVE = 0.95f
        private const val HYSTERESIS_BAND = 0.04f
        private const val COOL_DOWN_DWELL_MS = 4500L

        fun coreModeLabel(mode: Int): String = when (mode) {
            1 -> "MAX PRIME"
            2 -> "BIG-ONLY"
            3 -> "EFFICIENCY"
            else -> "PRIME+BIG"
        }

        fun sweetSpotModeLabel(mode: Int): String = when (mode) {
            1 -> "MAX"
            2 -> "COOL"
            else -> "AUTO"
        }
    }
}
