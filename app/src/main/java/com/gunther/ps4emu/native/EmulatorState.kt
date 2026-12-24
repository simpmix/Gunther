package com.gunther.ps4emu.native

import android.content.Context
import org.json.JSONArray
import org.json.JSONObject

data class Telemetry(
    val state: Int = 0,
    val appName: String = "",
    val titleId: String = "",
    val fps: Float = 0f,
    val mips: Float = 0f,
    val speed: Float = 1f,
    val avgFrameMs: Float = 0f,
    val jitterMs: Float = 0f,
    val stability: Int = 100,
    val rewindCount: Int = 0,
    val rewindKB: Long = 0L,
    val stubHits: Long = 0L,
    val guardedFaults: Long = 0L,
    val watchdogHits: Long = 0L,
    val watchdogEnabled: Boolean = true,
    val instrs: Long = 0L,
    val frames: Long = 0L,
    val hleCalls: Long = 0L,
    val pm4Packets: Long = 0L,
    val drawCalls: Long = 0L,
    val primitives: Long = 0L,
    val clearOps: Long = 0L,
    val lastPm4Op: String = "IDLE",
    val rip: String = "0x0",
    val rsp: String = "0x0",
    val rax: String = "0x0",
    val rbx: String = "0x0",
    val rcx: String = "0x0",
    val rdx: String = "0x0",
    val rsi: String = "0x0",
    val rdi: String = "0x0",
    val memKB: Long = 0L,
    val audioPeak: Float = 0f,
    val lbR: Int = 255,
    val lbG: Int = 255,
    val lbB: Int = 255,
    val fault: String = "",
    val disasm: String = "",
    val vkDevice: String = "Pending Surface",
    val vkApi: String = "Vulkan 1.1+",
    val vkFallback: Boolean = false
) {
    val stateLabel: String
        get() = when (state) {
            1 -> "RUN"
            2 -> "PAUSE"
            3 -> "EXIT"
            4 -> "FAULT"
            else -> "IDLE"
        }

    companion object {
        fun fromJson(raw: String): Telemetry {
            return try {
                val o = JSONObject(raw)
                Telemetry(
                    state = o.optInt("state", 0),
                    appName = o.optString("appName", ""),
                    titleId = o.optString("titleId", ""),
                    fps = o.optDouble("fps", 0.0).toFloat(),
                    mips = o.optDouble("mips", 0.0).toFloat(),
                    speed = o.optDouble("speed", 1.0).toFloat(),
                    avgFrameMs = o.optDouble("avgFrameMs", 0.0).toFloat(),
                    jitterMs = o.optDouble("jitterMs", 0.0).toFloat(),
                    stability = o.optInt("stability", 100),
                    rewindCount = o.optInt("rewindCount", 0),
                    rewindKB = o.optLong("rewindKB", 0L),
                    stubHits = o.optLong("stubHits", 0L),
                    guardedFaults = o.optLong("guardedFaults", 0L),
                    watchdogHits = o.optLong("watchdogHits", 0L),
                    watchdogEnabled = o.optBoolean("watchdogEnabled", true),
                    instrs = o.optLong("instrs", 0L),
                    frames = o.optLong("frames", 0L),
                    hleCalls = o.optLong("hleCalls", 0L),
                    pm4Packets = o.optLong("pm4Packets", 0L),
                    drawCalls = o.optLong("drawCalls", 0L),
                    primitives = o.optLong("primitives", 0L),
                    clearOps = o.optLong("clearOps", 0L),
                    lastPm4Op = o.optString("lastPm4Op", "IDLE"),
                    rip = o.optString("rip", "0x0"),
                    rsp = o.optString("rsp", "0x0"),
                    rax = o.optString("rax", "0x0"),
                    rbx = o.optString("rbx", "0x0"),
                    rcx = o.optString("rcx", "0x0"),
                    rdx = o.optString("rdx", "0x0"),
                    rsi = o.optString("rsi", "0x0"),
                    rdi = o.optString("rdi", "0x0"),
                    memKB = o.optLong("memKB", 0L),
                    audioPeak = o.optDouble("audioPeak", 0.0).toFloat(),
                    lbR = o.optInt("lbR", 255),
                    lbG = o.optInt("lbG", 255),
                    lbB = o.optInt("lbB", 255),
                    fault = o.optString("fault", ""),
                    disasm = o.optString("disasm", ""),
                    vkDevice = o.optString("vkDevice", "Pending Surface"),
                    vkApi = o.optString("vkApi", "Vulkan 1.1+"),
                    vkFallback = o.optBoolean("vkFallback", false)
                )
            } catch (_: Exception) {
                Telemetry()
            }
        }
    }
}

data class ProfilerData(
    val avgMs: Float = 0f,
    val p95Ms: Float = 0f,
    val maxMs: Float = 0f,
    val jitterMs: Float = 0f,
    val stability: Int = 100,
    val frameMs: List<Float> = emptyList(),
    val mips: List<Float> = emptyList()
) {
    companion object {
        fun fromJson(raw: String): ProfilerData {
            return try {
                val o = JSONObject(raw)
                fun arrToList(arr: JSONArray?): List<Float> {
                    if (arr == null) return emptyList()
                    return List(arr.length()) { idx -> arr.optDouble(idx, 0.0).toFloat() }
                }
                ProfilerData(
                    avgMs = o.optDouble("avgMs", 0.0).toFloat(),
                    p95Ms = o.optDouble("p95Ms", 0.0).toFloat(),
                    maxMs = o.optDouble("maxMs", 0.0).toFloat(),
                    jitterMs = o.optDouble("jitterMs", 0.0).toFloat(),
                    stability = o.optInt("stability", 100),
                    frameMs = arrToList(o.optJSONArray("frameMs")),
                    mips = arrToList(o.optJSONArray("mips"))
                )
            } catch (_: Exception) {
                ProfilerData()
            }
        }
    }
}

data class HomebrewTitle(
    val id: String,
    val title: String,
    val subtitle: String,
    val assetFile: String?,
    val sfoFile: String?,
    val tag: String,
    val category: String = "ALL",
    val bytes: ByteArray? = null,
    val fileUri: String? = null
)

data class EmulatorSettings(
    val renderWidth: Int = 480,
    val renderHeight: Int = 270,
    val targetFps: Int = 60,
    val speedMultiplier: Float = 1.0f, // 0f = MAX/Turbo
    val audioEnabled: Boolean = true,
    val masterVolume: Float = 0.85f,
    val touchOpacity: Float = 0.72f,
    val hapticsEnabled: Boolean = true,
    val showTouchControls: Boolean = true,
    val filterLinear: Boolean = true,
    val rewindEnabled: Boolean = true,
    val rewindIntervalMs: Int = 1200,
    val autoSaveOnExit: Boolean = true,
    val watchdogEnabled: Boolean = true,
    val userName: String = "GuntherPlayer"
)

object SettingsStore {
    private const val PREF_NAME = "gunther_prefs_v3"

    fun load(context: Context): EmulatorSettings {
        val p = context.getSharedPreferences(PREF_NAME, Context.MODE_PRIVATE)
        return EmulatorSettings(
            renderWidth = p.getInt("renderWidth", 480),
            renderHeight = p.getInt("renderHeight", 270),
            targetFps = p.getInt("targetFps", 60),
            speedMultiplier = p.getFloat("speedMultiplier", 1.0f),
            audioEnabled = p.getBoolean("audioEnabled", true),
            masterVolume = p.getFloat("masterVolume", 0.85f),
            touchOpacity = p.getFloat("touchOpacity", 0.72f),
            hapticsEnabled = p.getBoolean("hapticsEnabled", true),
            showTouchControls = p.getBoolean("showTouchControls", true),
            filterLinear = p.getBoolean("filterLinear", true),
            rewindEnabled = p.getBoolean("rewindEnabled", true),
            rewindIntervalMs = p.getInt("rewindIntervalMs", 1200),
            autoSaveOnExit = p.getBoolean("autoSaveOnExit", true),
            watchdogEnabled = p.getBoolean("watchdogEnabled", true),
            userName = p.getString("userName", "GuntherPlayer") ?: "GuntherPlayer"
        )
    }

    fun save(context: Context, s: EmulatorSettings) {
        context.getSharedPreferences(PREF_NAME, Context.MODE_PRIVATE).edit()
            .putInt("renderWidth", s.renderWidth)
            .putInt("renderHeight", s.renderHeight)
            .putInt("targetFps", s.targetFps)
            .putFloat("speedMultiplier", s.speedMultiplier)
            .putBoolean("audioEnabled", s.audioEnabled)
            .putFloat("masterVolume", s.masterVolume)
            .putFloat("touchOpacity", s.touchOpacity)
            .putBoolean("hapticsEnabled", s.hapticsEnabled)
            .putBoolean("showTouchControls", s.showTouchControls)
            .putBoolean("filterLinear", s.filterLinear)
            .putBoolean("rewindEnabled", s.rewindEnabled)
            .putInt("rewindIntervalMs", s.rewindIntervalMs)
            .putBoolean("autoSaveOnExit", s.autoSaveOnExit)
            .putBoolean("watchdogEnabled", s.watchdogEnabled)
            .putString("userName", s.userName)
            .apply()
    }

    fun safeSlug(name: String): String = name.replace(Regex("[^A-Za-z0-9_-]"), "_").ifEmpty { "slot0" }
    fun autoSavePath(context: Context, name: String): String = "${context.filesDir.absolutePath}/${safeSlug(name)}.auto.gstate"
    fun quickSavePath(context: Context, name: String): String = "${context.filesDir.absolutePath}/${safeSlug(name)}.gstate"
    fun thumbPath(context: Context, name: String): String = "${context.filesDir.absolutePath}/${safeSlug(name)}.thumb.png"
}
