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
    val decodeCacheOn: Boolean = true,
    val cacheHitPct: Float = 0f,
    val fusedOps: Long = 0L,
    val threads: Int = 1,
    val p95Ms: Float = 0f,
    val maxMs: Float = 0f,
    val onePctLowFps: Float = 0f,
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
    val vibL: Int = 0,
    val vibS: Int = 0,
    val fault: String = "",
    val disasm: String = "",
    val vkDevice: String = "Pending Surface",
    val vkApi: String = "Vulkan 1.1+",
    val vkFallback: Boolean = false,
    val vkPipelines: Int = 0,
    val vkComputePipelines: Int = 0,
    val vkOffscreenDraws: Long = 0L,
    val vkOffscreenActive: Boolean = false,
    val vkShaderCache: Int = 0,
    val vkTexCacheHits: Long = 0L,
    val vkTexDecoded: Long = 0L,
    val vkBcnDecoded: Long = 0L,
    val vkVramKB: Long = 0L,
    val vkDrawsSubmitted: Long = 0L,
    val vkDispatchesSubmitted: Long = 0L,
    val bcnNative: String = "SPIRV+CPU",
    val jitBlocks: Int = 0,
    val jitHits: Long = 0L,
    val jitNative: Boolean = false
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
                    decodeCacheOn = o.optBoolean("decodeCacheOn", true),
                    cacheHitPct = o.optDouble("cacheHitPct", 0.0).toFloat(),
                    fusedOps = o.optLong("fusedOps", 0L),
                    threads = o.optInt("threads", 1),
                    p95Ms = o.optDouble("p95Ms", 0.0).toFloat(),
                    maxMs = o.optDouble("maxMs", 0.0).toFloat(),
                    onePctLowFps = o.optDouble("onePctLowFps", 0.0).toFloat(),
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
                    vibL = o.optInt("vibL", 0),
                    vibS = o.optInt("vibS", 0),
                    fault = o.optString("fault", ""),
                    disasm = o.optString("disasm", ""),
                    vkDevice = o.optString("vkDevice", "Pending Surface"),
                    vkApi = o.optString("vkApi", "Vulkan 1.1+"),
                    vkFallback = o.optBoolean("vkFallback", false),
                    vkPipelines = o.optInt("vkPipelines", 0),
                    vkComputePipelines = o.optInt("vkComputePipelines", 0),
                    vkOffscreenDraws = o.optLong("vkOffscreenDraws", 0L),
                    vkOffscreenActive = o.optBoolean("vkOffscreenActive", false),
                    vkShaderCache = o.optInt("vkShaderCache", 0),
                    vkTexCacheHits = o.optLong("vkTexCacheHits", 0L),
                    vkTexDecoded = o.optLong("vkTexDecoded", 0L),
                    vkBcnDecoded = o.optLong("vkBcnDecoded", 0L),
                    vkVramKB = o.optLong("vkVramKB", 0L),
                    vkDrawsSubmitted = o.optLong("vkDrawsSubmitted", 0L),
                    vkDispatchesSubmitted = o.optLong("vkDispatchesSubmitted", 0L),
                    bcnNative = o.optString("bcnNative", "SPIRV+CPU"),
                    jitBlocks = o.optInt("jitBlocks", 0),
                    jitHits = o.optLong("jitHits", 0L),
                    jitNative = o.optBoolean("jitNative", false)
                )
            } catch (_: Exception) {
                Telemetry()
            }
        }
    }
}

data class ValkyrieCaps(
    val hleSymbols: Int = 0,
    val prxLoaded: Int = 0,
    val arenaActive: Boolean = false,
    val directBudgetBytes: Long = 0L,
    val bcnNative: String = "SPIRV+CPU",
    val vkPipelines: Int = 0,
    val vkComputePipelines: Int = 0,
    val vkOffscreenDraws: Long = 0L,
    val vkShaderCache: Int = 0,
    val vkTexCacheHits: Long = 0L,
    val vkTexDecoded: Long = 0L,
    val vkBcnDecoded: Long = 0L,
    val vkVramKB: Long = 0L,
    val vkFailedShaders: Long = 0L,
    val jitBlocks: Int = 0,
    val jitHits: Long = 0L,
    val jitNative: Boolean = false
) {
    val directBudgetLabel: String
        get() = when {
            directBudgetBytes >= 1024L * 1024L * 1024L -> "%.2f GiB".format(directBudgetBytes / (1024.0 * 1024.0 * 1024.0))
            directBudgetBytes > 0L -> "${directBudgetBytes / (1024L * 1024L)} MiB"
            else -> "SPARSE"
        }

    companion object {
        fun fromJson(raw: String): ValkyrieCaps {
            return try {
                val o = JSONObject(raw)
                ValkyrieCaps(
                    hleSymbols = o.optInt("hleSymbols", 0),
                    prxLoaded = o.optInt("prxLoaded", 0),
                    arenaActive = o.optBoolean("arenaActive", false),
                    directBudgetBytes = o.optLong("directBudgetBytes", 0L),
                    bcnNative = o.optString("bcnNative", "SPIRV+CPU"),
                    vkPipelines = o.optInt("vkPipelines", 0),
                    vkComputePipelines = o.optInt("vkComputePipelines", 0),
                    vkOffscreenDraws = o.optLong("vkOffscreenDraws", 0L),
                    vkShaderCache = o.optInt("vkShaderCache", 0),
                    vkTexCacheHits = o.optLong("vkTexCacheHits", 0L),
                    vkTexDecoded = o.optLong("vkTexDecoded", 0L),
                    vkBcnDecoded = o.optLong("vkBcnDecoded", 0L),
                    vkVramKB = o.optLong("vkVramKB", 0L),
                    vkFailedShaders = o.optLong("vkFailedShaders", 0L),
                    jitBlocks = o.optInt("jitBlocks", 0),
                    jitHits = o.optLong("jitHits", 0L),
                    jitNative = o.optBoolean("jitNative", false)
                )
            } catch (_: Exception) {
                ValkyrieCaps()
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
    val storedPath: String? = null,
    val isUserImported: Boolean = false,
    val assetGameDir: String? = null,
    val isGameDir: Boolean = false
)

data class TitleMeta(
    val lastPlayedMs: Long = 0L,
    val playCount: Int = 0
)

/**
 * Persistent store for user-imported ELF/SELF binaries plus play counts / last-played timestamps.
 * Files are copied into context.filesDir/library/ so titles remain launchable across app restarts.
 */
object LibraryStore {
    private const val PREF_NAME = "gunther_library_v4"
    private const val KEY_USER_TITLES = "user_titles"
    private const val KEY_META = "title_meta"

    fun loadUserTitles(context: Context): List<HomebrewTitle> {
        val raw = context.getSharedPreferences(PREF_NAME, Context.MODE_PRIVATE)
            .getString(KEY_USER_TITLES, null) ?: return emptyList()
        return try {
            val arr = JSONArray(raw)
            buildList {
                for (i in 0 until arr.length()) {
                    val o = arr.getJSONObject(i)
                    val path = o.optString("storedPath", "")
                    val isDir = o.optBoolean("isGameDir", false)
                    val f = java.io.File(path)
                    if (path.isNotEmpty() && f.exists()) {
                        add(
                            HomebrewTitle(
                                id = o.optString("id", "USER00001"),
                                title = o.optString("title", "Imported Title"),
                                subtitle = o.optString("subtitle", if (isDir) "Mounted /app0 game folder." else "User-imported unencrypted Orbis binary."),
                                assetFile = null,
                                sfoFile = null,
                                tag = o.optString("tag", if (isDir) "/APP0 GAME" else "USER ELF"),
                                category = if (isDir) "GAME" else "USER",
                                storedPath = path,
                                isUserImported = true,
                                isGameDir = isDir
                            )
                        )
                    }
                }
            }
        } catch (_: Exception) {
            emptyList()
        }
    }

    fun importUserTitle(context: Context, fileName: String, bytes: ByteArray): HomebrewTitle {
        val dir = java.io.File(context.filesDir, "library").apply { mkdirs() }
        val existing = loadUserTitles(context).toMutableList()
        val slug = SettingsStore.safeSlug(fileName)
        val outFile = java.io.File(dir, slug)
        outFile.writeBytes(bytes)

        val sizeKiB = (bytes.size / 1024).coerceAtLeast(1)
        val ext = fileName.substringAfterLast('.', "ELF").uppercase().take(6)
        val existingIdx = existing.indexOfFirst { it.storedPath == outFile.absolutePath }
        val titleNum = if (existingIdx >= 0) existingIdx + 1 else existing.size + 1
        val item = HomebrewTitle(
            id = "USER%05d".format(titleNum),
            title = fileName.removeSuffix(".elf").removeSuffix(".ELF").removeSuffix(".self").removeSuffix(".SELF").ifEmpty { fileName },
            subtitle = "$fileName ($sizeKiB KiB) — stored locally in app library.",
            assetFile = null,
            sfoFile = null,
            tag = "USER $ext",
            category = "USER",
            storedPath = outFile.absolutePath,
            isUserImported = true
        )
        if (existingIdx >= 0) existing[existingIdx] = item else existing.add(0, item)
        saveUserTitles(context, existing)
        return item
    }

    fun importGameDirTitle(context: Context, displayName: String, titleId: String, dirPath: String): HomebrewTitle {
        val existing = loadUserTitles(context).toMutableList()
        val idx = existing.indexOfFirst { it.storedPath == dirPath }
        val item = HomebrewTitle(
            id = titleId.ifEmpty { "GAME%05d".format(existing.size + 1) },
            title = displayName.ifEmpty { java.io.File(dirPath).name },
            subtitle = "Extracted /app0 game folder mounted locally.",
            assetFile = null,
            sfoFile = null,
            tag = "/APP0 GAME",
            category = "GAME",
            storedPath = dirPath,
            isUserImported = true,
            isGameDir = true
        )
        if (idx >= 0) existing[idx] = item else existing.add(0, item)
        saveUserTitles(context, existing)
        return item
    }

    fun deleteUserTitle(context: Context, item: HomebrewTitle): List<HomebrewTitle> {
        item.storedPath?.let { path ->
            try {
                val f = java.io.File(path)
                if (f.isDirectory && path.startsWith(context.filesDir.absolutePath)) f.deleteRecursively()
                else if (f.isFile) f.delete()
            } catch (_: Exception) {}
        }
        try { java.io.File(SettingsStore.autoSavePath(context, item.title)).delete() } catch (_: Exception) {}
        try { java.io.File(SettingsStore.quickSavePath(context, item.title)).delete() } catch (_: Exception) {}
        try { java.io.File(SettingsStore.thumbPath(context, item.title)).delete() } catch (_: Exception) {}
        val updated = loadUserTitles(context).filterNot { it.storedPath == item.storedPath }
        saveUserTitles(context, updated)
        return updated
    }

    private fun saveUserTitles(context: Context, items: List<HomebrewTitle>) {
        val arr = JSONArray()
        items.forEach { it ->
            arr.put(JSONObject().apply {
                put("id", it.id)
                put("title", it.title)
                put("subtitle", it.subtitle)
                put("tag", it.tag)
                put("storedPath", it.storedPath ?: "")
                put("isGameDir", it.isGameDir)
            })
        }
        context.getSharedPreferences(PREF_NAME, Context.MODE_PRIVATE).edit()
            .putString(KEY_USER_TITLES, arr.toString())
            .apply()
    }

    fun loadMeta(context: Context): Map<String, TitleMeta> {
        val raw = context.getSharedPreferences(PREF_NAME, Context.MODE_PRIVATE)
            .getString(KEY_META, null) ?: return emptyMap()
        return try {
            val obj = JSONObject(raw)
            val map = mutableMapOf<String, TitleMeta>()
            obj.keys().forEach { k ->
                val e = obj.optJSONObject(k)
                if (e != null) {
                    map[k] = TitleMeta(
                        lastPlayedMs = e.optLong("lastPlayedMs", 0L),
                        playCount = e.optInt("playCount", 0)
                    )
                }
            }
            map
        } catch (_: Exception) {
            emptyMap()
        }
    }

    fun recordLaunch(context: Context, titleKey: String): Map<String, TitleMeta> {
        val current = loadMeta(context).toMutableMap()
        val prev = current[titleKey] ?: TitleMeta()
        current[titleKey] = TitleMeta(
            lastPlayedMs = System.currentTimeMillis(),
            playCount = prev.playCount + 1
        )
        val obj = JSONObject()
        current.forEach { (k, v) ->
            obj.put(k, JSONObject().apply {
                put("lastPlayedMs", v.lastPlayedMs)
                put("playCount", v.playCount)
            })
        }
        context.getSharedPreferences(PREF_NAME, Context.MODE_PRIVATE).edit()
            .putString(KEY_META, obj.toString())
            .apply()
        return current
    }
}

data class PreloadStatus(
    val running: Boolean = false,
    val done: Boolean = false,
    val phase: String = "CPU",
    val detail: String = "Probing hardware & shader bank...",
    val progress: Float = 0f,
    val shadersCached: Int = 0,
    val shadersCompiled: Int = 0,
    val pipelinesWarmed: Int = 0,
    val texturesWarmed: Int = 0,
    val elapsedMs: Long = 0L,
    val socLabel: String = "",
    val gpuLabel: String = "",
    val tuneSummary: String = "",
    val cpuBwMBs: Float = 0f,
    val crcMBs: Float = 0f,
    val aniso: Float = 0f,
    val fp16Mode: Boolean = true,
    val bcnMode: String = "",
    val sweetScale: Float = 1.0f,
    val jitCap: Int = 0
) {
    val phaseIndex: Int
        get() = when (phase.uppercase()) {
            "CPU" -> 0
            "BENCH" -> 1
            "GPU" -> 2
            "TUNE" -> 3
            "CACHE", "SPIRV", "VULKAN" -> 4
            "READY" -> 5
            else -> if (done) 5 else 0
        }

    companion object {
        fun fromJson(raw: String): PreloadStatus {
            if (raw.isBlank()) return PreloadStatus()
            return try {
                val o = JSONObject(raw)
                PreloadStatus(
                    running = o.optBoolean("running", false),
                    done = o.optBoolean("done", false),
                    phase = o.optString("phase", "CPU").ifBlank { "CPU" },
                    detail = o.optString("detail", ""),
                    progress = o.optDouble("progress", 0.0).toFloat().coerceIn(0f, 1f),
                    shadersCached = o.optInt("shadersCached", 0),
                    shadersCompiled = o.optInt("shadersCompiled", 0),
                    pipelinesWarmed = o.optInt("pipelinesWarmed", 0),
                    texturesWarmed = o.optInt("texturesWarmed", 0),
                    elapsedMs = o.optLong("elapsedMs", 0L),
                    socLabel = o.optString("socLabel", ""),
                    gpuLabel = o.optString("gpuLabel", ""),
                    tuneSummary = o.optString("tuneSummary", ""),
                    cpuBwMBs = o.optDouble("cpuBwMBs", 0.0).toFloat(),
                    crcMBs = o.optDouble("crcMBs", 0.0).toFloat(),
                    aniso = o.optDouble("aniso", 0.0).toFloat(),
                    fp16Mode = o.optBoolean("fp16Mode", true),
                    bcnMode = o.optString("bcnMode", ""),
                    sweetScale = o.optDouble("sweetScale", 1.0).toFloat(),
                    jitCap = o.optInt("jitCap", 0)
                )
            } catch (_: Exception) {
                PreloadStatus()
            }
        }
    }
}

data class EmulatorSettings(
    val renderWidth: Int = 480,
    val renderHeight: Int = 270,
    val targetFps: Int = 60,
    val speedMultiplier: Float = 1.0f, // 0f = MAX/Turbo
    val audioEnabled: Boolean = true,
    val masterVolume: Float = 0.85f,
    val touchOpacity: Float = 0.72f,
    val hapticsEnabled: Boolean = true,
    val uiSfxEnabled: Boolean = true,
    val bootChimeEnabled: Boolean = true,
    val ambientMotionEnabled: Boolean = true,
    val showTouchControls: Boolean = true,
    val filterLinear: Boolean = true,
    val rewindEnabled: Boolean = true,
    val rewindIntervalMs: Int = 1200,
    val autoSaveOnExit: Boolean = true,
    val watchdogEnabled: Boolean = true,
    val decodeCacheEnabled: Boolean = true,
    val jitEnabled: Boolean = true,
    val resolutionScale: Float = 1.0f,
    val motionEnabled: Boolean = true,
    val thermalGovernorEnabled: Boolean = true,
    val thermalAggressive: Boolean = false,
    val thermalSweetSpotMode: Int = 0, // 0=AUTO SWEET SPOT, 1=MAX PRIME, 2=COOL BIG-ONLY
    val lowHeatPacing: Boolean = true,
    val compactHud: Boolean = false,
    val crtScanlines: Boolean = false,
    val orientationMode: Int = 0, // 0=AUTO_LANDSCAPE, 1=LOCK_PORTRAIT, 2=SYSTEM_FREE
    val personaTheme: Int = 0, // 0=PHANTOM, 1=VELVET, 2=MIDNIGHT, 3=MORIOH, 4=STARLIGHT
    val userName: String = "GuntherPlayer"
)

data class TitleOverride(
    val titleId: String,
    val renderWidth: Int = 0, // 0 = inherit global
    val renderHeight: Int = 0,
    val targetFps: Int = 0,
    val speedMultiplier: Float = -1f, // -1f = inherit global
    val filterLinear: Int = -1, // -1 = inherit, 0 = nearest, 1 = linear
    val audioEnabled: Int = -1  // -1 = inherit, 0 = off, 1 = on
) {
    val hasAnyOverride: Boolean
        get() = renderWidth > 0 || targetFps > 0 || speedMultiplier >= 0f || filterLinear >= 0 || audioEnabled >= 0

    fun applyTo(base: EmulatorSettings): EmulatorSettings = base.copy(
        renderWidth = if (renderWidth > 0) renderWidth else base.renderWidth,
        renderHeight = if (renderHeight > 0) renderHeight else base.renderHeight,
        targetFps = if (targetFps > 0) targetFps else base.targetFps,
        speedMultiplier = if (speedMultiplier >= 0f) speedMultiplier else base.speedMultiplier,
        filterLinear = if (filterLinear >= 0) (filterLinear == 1) else base.filterLinear,
        audioEnabled = if (audioEnabled >= 0) (audioEnabled == 1) else base.audioEnabled
    )
}

object TitleConfigStore {
    private const val PREF_NAME = "gunther_title_cfg_v5"

    fun load(context: Context, titleId: String): TitleOverride {
        val raw = context.getSharedPreferences(PREF_NAME, Context.MODE_PRIVATE).getString(titleId, null)
            ?: return TitleOverride(titleId)
        return try {
            val o = JSONObject(raw)
            TitleOverride(
                titleId = titleId,
                renderWidth = o.optInt("w", 0),
                renderHeight = o.optInt("h", 0),
                targetFps = o.optInt("fps", 0),
                speedMultiplier = o.optDouble("spd", -1.0).toFloat(),
                filterLinear = o.optInt("lin", -1),
                audioEnabled = o.optInt("aud", -1)
            )
        } catch (_: Exception) {
            TitleOverride(titleId)
        }
    }

    fun save(context: Context, ov: TitleOverride) {
        val prefs = context.getSharedPreferences(PREF_NAME, Context.MODE_PRIVATE).edit()
        if (!ov.hasAnyOverride) {
            prefs.remove(ov.titleId).apply()
            return
        }
        val o = JSONObject().apply {
            put("w", ov.renderWidth)
            put("h", ov.renderHeight)
            put("fps", ov.targetFps)
            put("spd", ov.speedMultiplier.toDouble())
            put("lin", ov.filterLinear)
            put("aud", ov.audioEnabled)
        }
        prefs.putString(ov.titleId, o.toString()).apply()
    }
}

data class SaveSlotInfo(
    val slot: Int,
    val exists: Boolean,
    val sizeKB: Long,
    val modifiedMs: Long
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
            uiSfxEnabled = p.getBoolean("uiSfxEnabled", true),
            bootChimeEnabled = p.getBoolean("bootChimeEnabled", true),
            ambientMotionEnabled = p.getBoolean("ambientMotionEnabled", true),
            showTouchControls = p.getBoolean("showTouchControls", true),
            filterLinear = p.getBoolean("filterLinear", true),
            rewindEnabled = p.getBoolean("rewindEnabled", true),
            rewindIntervalMs = p.getInt("rewindIntervalMs", 1200),
            autoSaveOnExit = p.getBoolean("autoSaveOnExit", true),
            watchdogEnabled = p.getBoolean("watchdogEnabled", true),
            decodeCacheEnabled = p.getBoolean("decodeCacheEnabled", true),
            jitEnabled = p.getBoolean("jitEnabled", true),
            resolutionScale = p.getFloat("resolutionScale", 1.0f),
            motionEnabled = p.getBoolean("motionEnabled", true),
            thermalGovernorEnabled = p.getBoolean("thermalGovernorEnabled", true),
            thermalAggressive = p.getBoolean("thermalAggressive", false),
            thermalSweetSpotMode = p.getInt("thermalSweetSpotMode", 0).coerceIn(0, 2),
            lowHeatPacing = p.getBoolean("lowHeatPacing", true),
            compactHud = p.getBoolean("compactHud", false),
            crtScanlines = p.getBoolean("crtScanlines", false),
            orientationMode = p.getInt("orientationMode", 0),
            personaTheme = p.getInt("personaTheme", 0).coerceIn(0, 4),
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
            .putBoolean("uiSfxEnabled", s.uiSfxEnabled)
            .putBoolean("bootChimeEnabled", s.bootChimeEnabled)
            .putBoolean("ambientMotionEnabled", s.ambientMotionEnabled)
            .putBoolean("showTouchControls", s.showTouchControls)
            .putBoolean("filterLinear", s.filterLinear)
            .putBoolean("rewindEnabled", s.rewindEnabled)
            .putInt("rewindIntervalMs", s.rewindIntervalMs)
            .putBoolean("autoSaveOnExit", s.autoSaveOnExit)
            .putBoolean("watchdogEnabled", s.watchdogEnabled)
            .putBoolean("decodeCacheEnabled", s.decodeCacheEnabled)
            .putBoolean("jitEnabled", s.jitEnabled)
            .putFloat("resolutionScale", s.resolutionScale)
            .putBoolean("motionEnabled", s.motionEnabled)
            .putBoolean("thermalGovernorEnabled", s.thermalGovernorEnabled)
            .putBoolean("thermalAggressive", s.thermalAggressive)
            .putInt("thermalSweetSpotMode", s.thermalSweetSpotMode.coerceIn(0, 2))
            .putBoolean("lowHeatPacing", s.lowHeatPacing)
            .putBoolean("compactHud", s.compactHud)
            .putBoolean("crtScanlines", s.crtScanlines)
            .putInt("orientationMode", s.orientationMode)
            .putInt("personaTheme", s.personaTheme.coerceIn(0, 4))
            .putString("userName", s.userName)
            .apply()
    }

    fun safeSlug(name: String): String = name.replace(Regex("[^A-Za-z0-9_-]"), "_").ifEmpty { "slot0" }
    fun autoSavePath(context: Context, name: String): String = "${context.filesDir.absolutePath}/${safeSlug(name)}.auto.gstate"
    fun quickSavePath(context: Context, name: String): String = "${context.filesDir.absolutePath}/${safeSlug(name)}.gstate"
    fun slotPath(context: Context, name: String, slot: Int): String =
        if (slot == 0) quickSavePath(context, name)
        else "${context.filesDir.absolutePath}/${safeSlug(name)}.s$slot.gstate"
    fun listSaveSlots(context: Context, name: String): List<SaveSlotInfo> = (0..3).map { s ->
        val f = java.io.File(slotPath(context, name, s))
        SaveSlotInfo(
            slot = s,
            exists = f.exists(),
            sizeKB = if (f.exists()) (f.length() / 1024L).coerceAtLeast(1L) else 0L,
            modifiedMs = if (f.exists()) f.lastModified() else 0L
        )
    }
    fun thumbPath(context: Context, name: String): String = "${context.filesDir.absolutePath}/${safeSlug(name)}.thumb.png"
}
