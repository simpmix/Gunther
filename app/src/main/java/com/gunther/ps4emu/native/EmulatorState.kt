package com.gunther.ps4emu.native

import org.json.JSONObject

data class Telemetry(
    val state: Int = 0,
    val appName: String = "",
    val titleId: String = "",
    val fps: Float = 0f,
    val mips: Float = 0f,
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
    val lbR: Int = 0,
    val lbG: Int = 110,
    val lbB: Int = 255,
    val fault: String = "",
    val disasm: String = "",
    val vkDevice: String = "Pending Surface",
    val vkApi: String = "Vulkan 1.1+",
    val vkFallback: Boolean = false
) {
    val stateLabel: String
        get() = when (state) {
            1 -> "RUNNING"
            2 -> "PAUSED"
            3 -> "EXITED"
            4 -> "FAULT"
            else -> "STOPPED"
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
                    lbR = o.optInt("lbR", 0),
                    lbG = o.optInt("lbG", 110),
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

data class HomebrewTitle(
    val id: String,
    val title: String,
    val subtitle: String,
    val assetFile: String?,
    val sfoFile: String?,
    val tag: String,
    val accentHex: Long,
    val bytes: ByteArray? = null,
    val fileUri: String? = null
)

data class EmulatorSettings(
    val renderWidth: Int = 480,
    val renderHeight: Int = 270,
    val targetFps: Int = 60,
    val audioEnabled: Boolean = true,
    val masterVolume: Float = 0.85f,
    val touchOpacity: Float = 0.72f,
    val hapticsEnabled: Boolean = true,
    val showTouchControls: Boolean = true,
    val filterLinear: Boolean = true,
    val userName: String = "GuntherPlayer"
)
