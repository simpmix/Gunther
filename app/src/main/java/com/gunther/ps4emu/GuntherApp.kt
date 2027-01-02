package com.gunther.ps4emu

import android.content.Context
import android.net.Uri
import android.os.Build
import android.provider.DocumentsContract
import android.provider.OpenableColumns
import androidx.activity.compose.rememberLauncherForActivityResult
import androidx.activity.result.contract.ActivityResultContracts
import androidx.compose.animation.AnimatedContent
import androidx.compose.animation.AnimatedVisibility
import androidx.compose.animation.animateColorAsState
import androidx.compose.animation.core.animateDpAsState
import androidx.compose.animation.core.animateFloatAsState
import androidx.compose.animation.core.tween
import androidx.compose.animation.fadeIn
import androidx.compose.animation.fadeOut
import androidx.compose.animation.scaleOut
import androidx.compose.animation.slideInHorizontally
import androidx.compose.animation.slideOutHorizontally
import androidx.compose.animation.togetherWith
import androidx.compose.foundation.background
import androidx.compose.foundation.border
import androidx.compose.foundation.clickable
import androidx.compose.foundation.interaction.MutableInteractionSource
import androidx.compose.foundation.interaction.collectIsPressedAsState
import androidx.compose.foundation.layout.*
import androidx.compose.material.icons.Icons
import androidx.compose.material.icons.filled.Settings
import androidx.compose.material3.Icon
import androidx.compose.material3.Scaffold
import androidx.compose.material3.Text
import androidx.compose.runtime.*
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.draw.clip
import androidx.compose.ui.graphics.Color
import androidx.compose.ui.graphics.graphicsLayer
import androidx.compose.ui.graphics.vector.ImageVector
import androidx.compose.ui.hapticfeedback.HapticFeedbackType
import androidx.compose.ui.platform.LocalContext
import androidx.compose.ui.platform.LocalHapticFeedback
import androidx.compose.ui.text.font.FontWeight
import androidx.compose.ui.unit.dp
import androidx.compose.ui.unit.sp
import com.gunther.ps4emu.native.EmulatorBridge
import com.gunther.ps4emu.native.EmulatorSettings
import com.gunther.ps4emu.native.HomebrewTitle
import com.gunther.ps4emu.native.LibraryStore
import com.gunther.ps4emu.native.PreloadStatus
import com.gunther.ps4emu.native.SettingsStore
import com.gunther.ps4emu.native.TitleConfigStore
import com.gunther.ps4emu.native.ValkyrieCaps
import com.gunther.ps4emu.platform.ControllerManager
import com.gunther.ps4emu.platform.ThermalDecision
import com.gunther.ps4emu.platform.ThermalGovernor
import com.gunther.ps4emu.ui.audio.LocalStartupOrchestra
import com.gunther.ps4emu.ui.audio.LocalUiSfx
import com.gunther.ps4emu.ui.audio.SfxType
import com.gunther.ps4emu.ui.audio.rememberStartupOrchestra
import com.gunther.ps4emu.ui.audio.rememberUiSfx
import com.gunther.ps4emu.ui.screens.EmulatorScreen
import com.gunther.ps4emu.ui.screens.InspectorScreen
import com.gunther.ps4emu.ui.screens.LibraryScreen
import com.gunther.ps4emu.ui.screens.LogsScreen
import com.gunther.ps4emu.ui.screens.SettingsScreen
import com.gunther.ps4emu.ui.screens.StartupLoadingScreen
import com.gunther.ps4emu.ui.screens.detectConnectedGamepads
import com.gunther.ps4emu.ui.theme.*
import kotlinx.coroutines.Dispatchers
import kotlinx.coroutines.delay
import kotlinx.coroutines.launch
import kotlinx.coroutines.withContext
import java.io.File

private enum class AppTab(val code: String, val label: String, val order: Int) {
    LIBRARY("01", "DECK", 0),
    INSPECTOR("02", "LAB", 1),
    LOGS("03", "LOGS", 2),
    SETTINGS("04", "SYS", 3),
    PLAYING("00", "PLAY", 4)
}

@Composable
fun GuntherApp(
    thermalGovernor: ThermalGovernor? = null,
    controllerManager: ControllerManager? = null,
    onMotionToggle: (Boolean) -> Unit = {}
) {
    val context = LocalContext.current
    val haptics = LocalHapticFeedback.current
    var showStartup by remember { mutableStateOf(true) }
    var configReady by remember { mutableStateOf(false) }
    var preloadStatus by remember { mutableStateOf(PreloadStatus()) }
    var preloadPollKey by remember { mutableIntStateOf(0) }
    var themeBurstKey by remember { mutableIntStateOf(0) }
    var tab by remember { mutableStateOf(AppTab.LIBRARY) }
    var settings by remember { mutableStateOf(SettingsStore.load(context)) }
    val sfx = rememberUiSfx(enabled = settings.uiSfxEnabled)
    val orchestra = rememberStartupOrchestra()
    var caps by remember { mutableStateOf(ValkyrieCaps()) }
    var thermalScale by remember { mutableFloatStateOf(settings.resolutionScale) }
    var thermalDecision by remember {
        mutableStateOf(
            ThermalDecision(
                resScale = settings.resolutionScale,
                coreMode = when (settings.thermalSweetSpotMode) {
                    1 -> 1
                    2 -> 2
                    else -> 0
                },
                lowHeatPacing = if (settings.thermalSweetSpotMode == 2) true else settings.lowHeatPacing,
                label = "PRIME PEAK",
                headroomPct = 0
            )
        )
    }
    var userTitles by remember { mutableStateOf(LibraryStore.loadUserTitles(context)) }
    var titleMeta by remember { mutableStateOf(LibraryStore.loadMeta(context)) }
    var activeTitle by remember { mutableStateOf("") }
    var errorBanner by remember { mutableStateOf<String?>(null) }
    var inspectionReport by remember { mutableStateOf("") }
    var resumeVersion by remember { mutableIntStateOf(0) }
    var connectedGamepads by remember { mutableStateOf(detectConnectedGamepads()) }

    fun refreshCaps() {
        try {
            caps = ValkyrieCaps.fromJson(EmulatorBridge.nativeGetCapsJson())
        } catch (_: Exception) {
        }
    }

    // Periodically refresh connected Bluetooth/USB gamepad list & native Valkyrie caps
    LaunchedEffect(tab) {
        refreshCaps()
        while (true) {
            connectedGamepads = detectConnectedGamepads()
            if (tab != AppTab.PLAYING) refreshCaps()
            delay(2500)
        }
    }

    // Keep preload status live after startup exits (in case user tapped SKIP or re-warmed)
    LaunchedEffect(showStartup, preloadPollKey) {
        if (showStartup) return@LaunchedEffect
        var prevDone = preloadStatus.done
        while (true) {
            val raw = withContext(Dispatchers.IO) {
                runCatching { EmulatorBridge.nativeGetPreloadStatusJson() }.getOrDefault("")
            }
            if (raw.isNotBlank()) {
                val parsed = PreloadStatus.fromJson(raw)
                preloadStatus = parsed
                if (parsed.done && !prevDone) {
                    sfx.play(SfxType.CONFIRM)
                    refreshCaps()
                }
                prevDone = parsed.done
                delay(if (parsed.running && !parsed.done) 200L else 3000L)
            } else {
                delay(1500L)
            }
        }
    }

    fun resolveCoreAndPacing(cfg: EmulatorSettings, autoDecision: ThermalDecision): Pair<Int, Boolean> {
        return when (cfg.thermalSweetSpotMode) {
            1 -> 1 to cfg.lowHeatPacing // MAX PRIME
            2 -> 2 to true              // COOL BIG-ONLY
            else -> if (cfg.thermalGovernorEnabled && thermalGovernor != null) {
                autoDecision.coreMode to autoDecision.lowHeatPacing
            } else {
                0 to cfg.lowHeatPacing
            }
        }
    }

    // Adaptive predictive "Thermal Sweet Spot" governor (live while playing & on 04 SYS readout card)
    LaunchedEffect(
        tab,
        settings.thermalGovernorEnabled,
        settings.thermalAggressive,
        settings.thermalSweetSpotMode,
        settings.lowHeatPacing,
        settings.resolutionScale
    ) {
        val gov = thermalGovernor
        val sampleLive = (tab == AppTab.PLAYING || tab == AppTab.SETTINGS) && gov != null
        if (!sampleLive) {
            val (mode, pacing) = resolveCoreAndPacing(settings, thermalDecision)
            thermalScale = settings.resolutionScale
            EmulatorBridge.nativeSetResolutionScale(settings.resolutionScale)
            EmulatorBridge.nativeSetCoreAffinityMode(mode)
            EmulatorBridge.nativeSetLowHeatPacing(pacing)
            return@LaunchedEffect
        }
        var lastAppliedScale = -1f
        var lastAppliedCore = -1
        var lastAppliedPacing: Boolean? = null
        while (true) {
            val rawDecision = gov.sampleDecision(
                aggressive = settings.thermalAggressive,
                userLowHeatPacing = settings.lowHeatPacing
            )
            val (effectiveCore, effectivePacing) = resolveCoreAndPacing(settings, rawDecision)
            val targetScale = if (tab == AppTab.PLAYING && settings.thermalGovernorEnabled) {
                val tunedCap = if (preloadStatus.done && preloadStatus.sweetScale > 0.4f) preloadStatus.sweetScale else 1.0f
                minOf(settings.resolutionScale, rawDecision.resScale, tunedCap)
            } else {
                settings.resolutionScale
            }
            thermalDecision = rawDecision.copy(
                resScale = targetScale,
                coreMode = effectiveCore,
                lowHeatPacing = effectivePacing
            )
            if (kotlin.math.abs(targetScale - lastAppliedScale) > 0.01f) {
                thermalScale = targetScale
                lastAppliedScale = targetScale
                EmulatorBridge.nativeSetResolutionScale(targetScale)
            }
            if (effectiveCore != lastAppliedCore) {
                lastAppliedCore = effectiveCore
                EmulatorBridge.nativeSetCoreAffinityMode(effectiveCore)
            }
            if (effectivePacing != lastAppliedPacing) {
                lastAppliedPacing = effectivePacing
                EmulatorBridge.nativeSetLowHeatPacing(effectivePacing)
            }
            delay(3000)
        }
    }

    val scope = rememberCoroutineScope()

    fun rewarmShaders() {
        scope.launch {
            preloadStatus = preloadStatus.copy(running = true, done = false, phase = "CACHE", detail = "Re-warming starter shader bank...")
            withContext(Dispatchers.IO) {
                runCatching { EmulatorBridge.nativeStartPreload() }
            }
            preloadPollKey++
        }
    }

    fun prewarmForTitle(dirOrId: String) {
        scope.launch(Dispatchers.IO) {
            runCatching { EmulatorBridge.nativePrewarmGameShaders(dirOrId) }
        }
    }
    val bundledTitles = remember {
        listOf(
            HomebrewTitle(
                id = "BREW00005",
                title = "ZERO-VECTOR",
                subtitle = "Playable 60 FPS /app0 arcade shooter — textured sprites, glow particles, DS4 rumble & audio.",
                assetFile = null,
                sfoFile = null,
                tag = "ARCADE / 60FPS",
                category = "GAME",
                assetGameDir = "homebrew/games/BREW00005",
                isGameDir = true
            ),
            HomebrewTitle(
                id = "BREW00001",
                title = "Orbis 3D Cube",
                subtitle = "x86-64 + SSE2 3D rotation via PM4 DRAW_INDEX_AUTO.",
                assetFile = "homebrew/orbis_cube.elf",
                sfoFile = "homebrew/orbis_cube.sfo",
                tag = "GNM / PM4",
                category = "PM4"
            ),
            HomebrewTitle(
                id = "BREW00002",
                title = "Plasma & Synth",
                subtitle = "VideoOut plasma framebuffer + DualShock 4 AAudio chord synth.",
                assetFile = "homebrew/orbis_plasma.elf",
                sfoFile = "homebrew/orbis_plasma.sfo",
                tag = "VIDEO / AUDIO",
                category = "VIDEO"
            ),
            HomebrewTitle(
                id = "BREW00003",
                title = "CPU Self-Test",
                subtitle = "8 live Orbis checks: ALU, IDIV, CPUID, TLS, SSE2, Libc.",
                assetFile = "homebrew/orbis_selftest.elf",
                sfoFile = "homebrew/orbis_selftest.sfo",
                tag = "DIAGNOSTIC",
                category = "DIAG"
            ),
            HomebrewTitle(
                id = "BREW00004",
                title = "Crystal 3D (IB)",
                subtitle = "Indexed octahedron via PM4 IT_INDIRECT_BUFFER & EOP fence.",
                assetFile = "homebrew/orbis_starfield.elf",
                sfoFile = "homebrew/orbis_starfield.sfo",
                tag = "PM4 / IB / EOP",
                category = "PM4"
            )
        )
    }

    val allTitles = remember(bundledTitles, userTitles) { bundledTitles + userTitles }

    fun applyNativeConfig(cfg: EmulatorSettings) {
        val (effectiveCore, effectivePacing) = resolveCoreAndPacing(cfg, thermalDecision)
        EmulatorBridge.nativeSetFilterLinear(cfg.filterLinear)
        EmulatorBridge.nativeSetSpeed(cfg.speedMultiplier)
        EmulatorBridge.nativeSetRewindConfig(cfg.rewindEnabled, cfg.rewindIntervalMs)
        EmulatorBridge.nativeSetWatchdogEnabled(cfg.watchdogEnabled)
        EmulatorBridge.nativeSetDecodeCacheEnabled(cfg.decodeCacheEnabled)
        EmulatorBridge.nativeSetJitEnabled(cfg.jitEnabled)
        EmulatorBridge.nativeSetResolutionScale(cfg.resolutionScale)
        EmulatorBridge.nativeSetCoreAffinityMode(effectiveCore)
        EmulatorBridge.nativeSetLowHeatPacing(effectivePacing)
        onMotionToggle(cfg.motionEnabled)
        EmulatorBridge.nativeConfigure(
            width = cfg.renderWidth,
            height = cfg.renderHeight,
            targetFps = cfg.targetFps,
            audioEnabled = cfg.audioEnabled,
            volume = cfg.masterVolume,
            dataDir = context.filesDir.absolutePath,
            userName = cfg.userName
        )
    }

    fun applySettings(newSettings: EmulatorSettings) {
        settings = newSettings
        SettingsStore.save(context, newSettings)
        applyNativeConfig(newSettings)
    }

    LaunchedEffect(Unit) {
        val socModel = if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.S) {
            runCatching { Build.SOC_MODEL }.getOrDefault("")
        } else ""
        runCatching {
            EmulatorBridge.nativeSetDeviceInfo(
                socModel = socModel,
                hardware = Build.HARDWARE ?: "",
                board = Build.BOARD ?: "",
                apiLevel = Build.VERSION.SDK_INT
            )
        }
        applySettings(settings)
        configReady = true
    }

    fun launchBytes(bytes: ByteArray, name: String, titleId: String, resumeAutoSave: Boolean = false) {
        errorBanner = null
        orchestra.fadeOutAndStop()
        prewarmForTitle(titleId)
        val effective = TitleConfigStore.load(context, titleId).applyTo(settings)
        applyNativeConfig(effective)
        titleMeta = LibraryStore.recordLaunch(context, name)
        val err = EmulatorBridge.nativeLoadElfBytes(bytes, name, titleId)
        activeTitle = name
        if (err.isNotEmpty()) {
            errorBanner = err
            sfx.play(SfxType.ERROR)
        } else {
            if (resumeAutoSave) {
                val path = SettingsStore.autoSavePath(context, name)
                if (File(path).exists()) {
                    val loadErr = EmulatorBridge.nativeLoadState(path)
                    if (loadErr.isNotEmpty()) errorBanner = "Auto-resume failed: $loadErr"
                }
            }
            sfx.play(SfxType.CONFIRM)
            EmulatorBridge.nativeStart()
        }
        tab = AppTab.PLAYING
    }

    fun launchGameDir(dirPath: String, name: String, titleId: String, resumeAutoSave: Boolean = false) {
        errorBanner = null
        orchestra.fadeOutAndStop()
        prewarmForTitle(dirPath)
        val effective = TitleConfigStore.load(context, titleId).applyTo(settings)
        applyNativeConfig(effective)
        titleMeta = LibraryStore.recordLaunch(context, name)
        val err = EmulatorBridge.nativeLoadGameDir(dirPath)
        activeTitle = name
        if (err.isNotEmpty()) {
            errorBanner = err
            sfx.play(SfxType.ERROR)
        } else {
            if (resumeAutoSave) {
                val path = SettingsStore.autoSavePath(context, name)
                if (File(path).exists()) {
                    val loadErr = EmulatorBridge.nativeLoadState(path)
                    if (loadErr.isNotEmpty()) errorBanner = "Auto-resume failed: $loadErr"
                }
            }
            sfx.play(SfxType.CONFIRM)
            EmulatorBridge.nativeStart()
        }
        tab = AppTab.PLAYING
    }

    fun launchElfFile(filePath: String, name: String, titleId: String, resumeAutoSave: Boolean = false) {
        errorBanner = null
        orchestra.fadeOutAndStop()
        prewarmForTitle(titleId)
        val effective = TitleConfigStore.load(context, titleId).applyTo(settings)
        applyNativeConfig(effective)
        titleMeta = LibraryStore.recordLaunch(context, name)
        val err = EmulatorBridge.nativeLoadElfFile(filePath)
        activeTitle = name
        if (err.isNotEmpty()) {
            errorBanner = err
            sfx.play(SfxType.ERROR)
        } else {
            if (resumeAutoSave) {
                val path = SettingsStore.autoSavePath(context, name)
                if (File(path).exists()) {
                    val loadErr = EmulatorBridge.nativeLoadState(path)
                    if (loadErr.isNotEmpty()) errorBanner = "Auto-resume failed: $loadErr"
                }
            }
            sfx.play(SfxType.CONFIRM)
            EmulatorBridge.nativeStart()
        }
        tab = AppTab.PLAYING
    }

    fun readAsset(path: String): ByteArray? = try {
        context.assets.open(path).use { it.readBytes() }
    } catch (_: Exception) {
        null
    }

    fun inspectSamplePkg() {
        sfx.play(SfxType.TAB)
        val bytes = readAsset("homebrew/sample_homebrew.pkg")
        inspectionReport = if (bytes != null) {
            val base = EmulatorBridge.nativeInspectBinaryBytes(bytes, "sample_homebrew.pkg")
            val hashes = EmulatorBridge.nativeComputeChecksums(bytes)
            "$base\n--- Preservation Checksums ---\n$hashes"
        } else {
            "Bundled sample_homebrew.pkg not found."
        }
        tab = AppTab.INSPECTOR
    }

    val openGameFolder = rememberLauncherForActivityResult(ActivityResultContracts.OpenDocumentTree()) { treeUri: Uri? ->
        if (treeUri != null) {
            scope.launch {
                val result = withContext(Dispatchers.IO) {
                    val docId = DocumentsContract.getTreeDocumentId(treeUri)
                    val folderName = docId.substringAfterLast('/').substringAfterLast(':').ifEmpty { "MountedGame" }
                    val destDir = File(context.filesDir, "games/${SettingsStore.safeSlug(folderName)}")
                    if (destDir.exists()) destDir.deleteRecursively()
                    destDir.mkdirs()
                    copyDocumentTree(context, treeUri, docId, destDir)
                    destDir to folderName
                }
                val (destDir, folderName) = result
                val hasBoot = listOf("eboot.bin", "eboot.elf", "eboot.self", "EBOOT.BIN").any { File(destDir, it).exists() }
                if (!hasBoot) {
                    errorBanner = "No eboot.bin / eboot.elf / eboot.self found in selected folder."
                    inspectionReport = "Folder mount failed: $folderName\nExpected eboot.bin + optional sce_sys/param.sfo + assets/."
                    sfx.play(SfxType.ERROR)
                    tab = AppTab.INSPECTOR
                } else {
                    val imported = LibraryStore.importGameDirTitle(context, folderName, "GAME${(userTitles.size + 1).toString().padStart(5, '0')}", destDir.absolutePath)
                    userTitles = LibraryStore.loadUserTitles(context)
                    launchGameDir(destDir.absolutePath, imported.title, imported.id)
                }
            }
        }
    }

    val openForRun = rememberLauncherForActivityResult(ActivityResultContracts.OpenDocument()) { uri: Uri? ->
        if (uri != null) {
            val name = queryDisplayName(context, uri)
            scope.launch {
                if (name.endsWith(".pkg", ignoreCase = true)) {
                    // Stream large .pkg files directly to disk (avoids JVM heap OOM on multi-100 MiB fake-PKGs)
                    val extRes = withContext(Dispatchers.IO) {
                        val tmpDir = File(context.filesDir, "tmp_pkg").apply { mkdirs() }
                        val pkgFile = File(tmpDir, SettingsStore.safeSlug(name))
                        val copied = copyUriToFile(context, uri, pkgFile)
                        if (!copied) {
                            return@withContext Triple("ERR:Failed to stream selected PKG to app storage.", File(context.filesDir, "games"), "pkg")
                        }
                        val slug = SettingsStore.safeSlug(name.substringBeforeLast('.'))
                        val outDir = File(context.filesDir, "games/$slug")
                        if (outDir.exists()) outDir.deleteRecursively()
                        val resStr = EmulatorBridge.nativeExtractFakePkg(pkgFile.absolutePath, outDir.absolutePath)
                        val headBytes = try {
                            pkgFile.inputStream().use { inp ->
                                val cap = minOf(pkgFile.length(), 256L * 1024L).toInt()
                                val b = ByteArray(cap)
                                val got = inp.read(b)
                                if (got > 0) b.copyOf(got) else ByteArray(0)
                            }
                        } catch (_: Exception) {
                            ByteArray(0)
                        }
                        // Reclaim storage immediately once extracted
                        if (!resStr.startsWith("ERR:")) {
                            try { pkgFile.delete() } catch (_: Exception) {}
                        }
                        // Cache header report when extraction fails or lacks eboot
                        val hasBoot = hasBootExecutable(outDir)
                        if (resStr.startsWith("ERR:") || !hasBoot) {
                            val base = if (headBytes.isNotEmpty()) EmulatorBridge.nativeInspectBinaryBytes(headBytes, name) else "PKG inspection unavailable."
                            val hashes = if (headBytes.isNotEmpty()) EmulatorBridge.nativeComputeChecksums(headBytes) else ""
                            val note = if (resStr.startsWith("ERR:")) {
                                "\n\nExtract note: ${resStr.removePrefix("ERR:")}"
                            } else {
                                "\n\nExtracted $resStr plain entries to ${outDir.name}/ (no eboot.bin / eboot.elf / eboot.self present)."
                            }
                            try { pkgFile.delete() } catch (_: Exception) {}
                            return@withContext Triple("INSPECT:$base$note\n\n--- Header Checksums (first ${headBytes.size / 1024} KiB) ---\n$hashes", outDir, slug)
                        }
                        try { pkgFile.delete() } catch (_: Exception) {}
                        Triple(resStr, outDir, slug)
                    }
                    val (resStr, outDir, slug) = extRes
                    if (!resStr.startsWith("ERR:") && !resStr.startsWith("INSPECT:")) {
                        val sfoInfo = withContext(Dispatchers.IO) { readTitleFromExtractedSfo(outDir, slug) }
                        val titleName = sfoInfo.first
                        val titleId = sfoInfo.second.ifEmpty { "FPKG${(userTitles.size + 1).toString().padStart(5, '0')}" }
                        val imported = LibraryStore.importGameDirTitle(context, titleName, titleId, outDir.absolutePath)
                        userTitles = LibraryStore.loadUserTitles(context)
                        launchGameDir(outDir.absolutePath, imported.title, imported.id)
                    } else if (resStr.startsWith("INSPECT:")) {
                        inspectionReport = resStr.removePrefix("INSPECT:")
                        sfx.play(SfxType.TAB)
                        tab = AppTab.INSPECTOR
                    } else {
                        errorBanner = resStr.removePrefix("ERR:")
                        inspectionReport = errorBanner ?: ""
                        sfx.play(SfxType.ERROR)
                        tab = AppTab.INSPECTOR
                    }
                } else if (name.endsWith(".sfo", ignoreCase = true)) {
                    val bytes = withContext(Dispatchers.IO) {
                        context.contentResolver.openInputStream(uri)?.use { it.readBytes() }
                    } ?: return@launch
                    val base = EmulatorBridge.nativeInspectBinaryBytes(bytes, name)
                    val hashes = EmulatorBridge.nativeComputeChecksums(bytes)
                    inspectionReport = "$base\n--- Preservation Checksums ---\n$hashes"
                    sfx.play(SfxType.TAB)
                    tab = AppTab.INSPECTOR
                } else {
                    val bytes = withContext(Dispatchers.IO) {
                        context.contentResolver.openInputStream(uri)?.use { it.readBytes() }
                    } ?: return@launch
                    val imported = LibraryStore.importUserTitle(context, name, bytes)
                    userTitles = LibraryStore.loadUserTitles(context)
                    if (imported.storedPath != null) launchElfFile(imported.storedPath, imported.title, imported.id)
                    else launchBytes(bytes, imported.title, imported.id)
                }
            }
        }
    }

    val openForInspect = rememberLauncherForActivityResult(ActivityResultContracts.OpenDocument()) { uri: Uri? ->
        if (uri != null) {
            val name = queryDisplayName(context, uri)
            val bytes = context.contentResolver.openInputStream(uri)?.use { it.readBytes() }
            if (bytes != null) {
                val base = EmulatorBridge.nativeInspectBinaryBytes(bytes, name)
                val hashes = EmulatorBridge.nativeComputeChecksums(bytes)
                inspectionReport = "$base\n--- Preservation Checksums ---\n$hashes"
                sfx.play(SfxType.CONFIRM)
            }
        }
    }

    CompositionLocalProvider(
        LocalUiSfx provides sfx,
        LocalStartupOrchestra provides orchestra
    ) {
        GuntherTheme(personaTheme = settings.personaTheme) {
            val palette = P
            Box(modifier = Modifier.fillMaxSize().background(palette.bg)) {
                if (tab == AppTab.PLAYING) {
                    EmulatorScreen(
                        settings = settings,
                        caps = caps,
                        effectiveResScale = thermalScale,
                        activeTitle = activeTitle,
                        connectedGamepads = connectedGamepads.size,
                        errorBanner = errorBanner,
                        controllerManager = controllerManager,
                        onBackToLibrary = {
                            sfx.play(SfxType.BACK)
                            EmulatorBridge.nativeStop()
                            errorBanner = null
                            resumeVersion++
                            refreshCaps()
                            tab = AppTab.LIBRARY
                        },
                        onUpdateSettings = { applySettings(it) }
                    )
                } else {
                    Scaffold(
                        containerColor = palette.bg,
                        bottomBar = {
                            GuntherBottomBar(
                                selected = tab,
                                onSelect = { next ->
                                    if (next != tab) {
                                        if (settings.hapticsEnabled) haptics.performHapticFeedback(HapticFeedbackType.TextHandleMove)
                                        sfx.play(SfxType.TAB)
                                        tab = next
                                    }
                                }
                            )
                        }
                    ) { padding ->
                        Box(
                            modifier = Modifier
                                .fillMaxSize()
                                .background(palette.bg)
                                .padding(padding)
                        ) {
                            AnimatedContent(
                                targetState = tab,
                                transitionSpec = {
                                    val forward = targetState.order >= initialState.order
                                    val slideIn = slideInHorizontally(
                                        animationSpec = tween(MotionTokens.TAB_MS, easing = MotionTokens.EaseOutCrisp),
                                        initialOffsetX = { full -> if (forward) (full * 0.16f).toInt() else -(full * 0.16f).toInt() }
                                    ) + fadeIn(tween(MotionTokens.TAB_MS, easing = MotionTokens.EaseStandard))
                                    val slideOut = slideOutHorizontally(
                                        animationSpec = tween(MotionTokens.FAST_MS, easing = MotionTokens.EaseStandard),
                                        targetOffsetX = { full -> if (forward) -(full * 0.10f).toInt() else (full * 0.10f).toInt() }
                                    ) + fadeOut(tween(MotionTokens.FAST_MS))
                                    slideIn togetherWith slideOut
                                },
                                label = "tab_slide"
                            ) { currentTab ->
                                when (currentTab) {
                                    AppTab.LIBRARY -> LibraryScreen(
                                        titles = allTitles,
                                        titleMeta = titleMeta,
                                        caps = caps,
                                        preloadStatus = preloadStatus,
                                        connectedGamepads = connectedGamepads.size,
                                        resumeVersion = resumeVersion,
                                        ambientMotionEnabled = settings.ambientMotionEnabled,
                                        themeBurstKey = themeBurstKey,
                                        onLaunchTitle = { item, resume ->
                                            when {
                                                item.assetGameDir != null -> {
                                                    scope.launch {
                                                        val dir = withContext(Dispatchers.IO) {
                                                            val outDir = File(context.filesDir, "games/${item.id}")
                                                            copyAssetDir(context, item.assetGameDir, outDir)
                                                            outDir
                                                        }
                                                        launchGameDir(dir.absolutePath, item.title, item.id, resumeAutoSave = resume)
                                                    }
                                                }
                                                item.isGameDir && item.storedPath != null -> {
                                                    launchGameDir(item.storedPath, item.title, item.id, resumeAutoSave = resume)
                                                }
                                                item.storedPath != null -> {
                                                    launchElfFile(item.storedPath, item.title, item.id, resumeAutoSave = resume)
                                                }
                                                item.assetFile != null -> {
                                                    val bytes = readAsset(item.assetFile)
                                                    if (bytes != null) launchBytes(bytes, item.title, item.id, resumeAutoSave = resume)
                                                }
                                            }
                                        },
                                        onDeleteUserTitle = { item ->
                                            sfx.play(SfxType.BACK)
                                            userTitles = LibraryStore.deleteUserTitle(context, item)
                                            resumeVersion++
                                        },
                                        onImportBinary = {
                                            sfx.play(SfxType.TAP)
                                            openForRun.launch(arrayOf("*/*"))
                                        },
                                        onImportGameFolder = {
                                            sfx.play(SfxType.TAP)
                                            openGameFolder.launch(null)
                                        },
                                        onInspectSamplePkg = { inspectSamplePkg() },
                                        onOpenLab = {
                                            if (settings.hapticsEnabled) haptics.performHapticFeedback(HapticFeedbackType.TextHandleMove)
                                            sfx.play(SfxType.TAB)
                                            tab = AppTab.INSPECTOR
                                        },
                                        onRewarmShaders = { rewarmShaders() },
                                        onCycleTheme = {
                                            val nextId = (settings.personaTheme + 1) % PersonaThemePreset.entries.size
                                            if (settings.hapticsEnabled) haptics.performHapticFeedback(HapticFeedbackType.TextHandleMove)
                                            sfx.play(SfxType.THEME)
                                            themeBurstKey++
                                            applySettings(settings.copy(personaTheme = nextId))
                                        }
                                    )
                                    AppTab.INSPECTOR -> InspectorScreen(
                                        caps = caps,
                                        inspectionReport = inspectionReport,
                                        onPickFileToInspect = {
                                            sfx.play(SfxType.TAP)
                                            openForInspect.launch(arrayOf("*/*"))
                                        },
                                        onInspectSamplePkg = { inspectSamplePkg() }
                                    )
                                    AppTab.LOGS -> LogsScreen()
                                    AppTab.SETTINGS -> SettingsScreen(
                                        settings = settings,
                                        caps = caps,
                                        preloadStatus = preloadStatus,
                                        thermalScale = thermalScale,
                                        thermalDecision = thermalDecision,
                                        connectedGamepadNames = connectedGamepads,
                                        onRewarmShaders = { rewarmShaders() },
                                        onUpdateSettings = { applySettings(it) }
                                    )
                                    AppTab.PLAYING -> Unit
                                }
                            }
                        }
                    }
                }

                // Dynamic Shader Preloading Startup Screen with sleek diagonal shear + fade exit
                AnimatedVisibility(
                    visible = showStartup,
                    exit = slideOutHorizontally(
                        animationSpec = tween(290, easing = MotionTokens.EaseOutCrisp),
                        targetOffsetX = { full -> -(full * 0.14f).toInt() }
                    ) + scaleOut(
                        animationSpec = tween(290, easing = MotionTokens.EaseOutCrisp),
                        targetScale = 1.04f
                    ) + fadeOut(tween(240, easing = MotionTokens.EaseStandard))
                ) {
                    StartupLoadingScreen(
                        configReady = configReady,
                        ambientMotionEnabled = settings.ambientMotionEnabled,
                        bootChimeEnabled = settings.bootChimeEnabled,
                        orchestra = orchestra,
                        onStatusUpdate = { preloadStatus = it },
                        onFinished = {
                            refreshCaps()
                            showStartup = false
                        }
                    )
                }
            }
        }
    }
}

/**
 * Sleek bottom deck bar with a smoothly gliding spring selection indicator pill
 * and tactile press-scale detents.
 */
@Composable
private fun GuntherBottomBar(
    selected: AppTab,
    onSelect: (AppTab) -> Unit
) {
    val palette = P
    val entries = remember {
        listOf(
            Triple(AppTab.LIBRARY, GuntherIcons.Games, "DECK"),
            Triple(AppTab.INSPECTOR, GuntherIcons.Memory, "LAB"),
            Triple(AppTab.LOGS, GuntherIcons.Terminal, "LOGS"),
            Triple(AppTab.SETTINGS, Icons.Default.Settings, "SYS")
        )
    }
    val selectedIdx = entries.indexOfFirst { it.first == selected }.coerceIn(0, entries.lastIndex)
    val activeAccent by animateColorAsState(
        targetValue = when (selected) {
            AppTab.LIBRARY -> palette.primary
            AppTab.INSPECTOR -> palette.cyan
            AppTab.LOGS -> palette.yellow
            AppTab.SETTINGS -> palette.magenta
            AppTab.PLAYING -> palette.primary
        },
        animationSpec = tween(MotionTokens.TAB_MS, easing = MotionTokens.EaseStandard),
        label = "nav_accent"
    )
    val pillShape = remember { SlantRectShape(4.dp) }

    Column(
        modifier = Modifier
            .fillMaxWidth()
            .background(palette.inkDark)
    ) {
        Box(
            modifier = Modifier
                .fillMaxWidth()
                .height(1.dp)
                .background(palette.border)
        )
        BoxWithConstraints(
            modifier = Modifier
                .fillMaxWidth()
                .navigationBarsPadding()
                .padding(horizontal = 10.dp, vertical = 7.dp)
                .height(48.dp)
        ) {
            val gap = 6.dp
            val slotW = (maxWidth - gap * (entries.size - 1)) / entries.size
            val indicatorOffset by animateDpAsState(
                targetValue = (slotW + gap) * selectedIdx,
                animationSpec = MotionTokens.snappySpring(),
                label = "nav_pill_x"
            )

            // Gliding active indicator pill behind the selected tab
            Box(
                modifier = Modifier
                    .offset(x = indicatorOffset)
                    .width(slotW)
                    .fillMaxHeight()
                    .clip(pillShape)
                    .background(activeAccent)
            )

            Row(
                modifier = Modifier.fillMaxSize(),
                horizontalArrangement = Arrangement.spacedBy(gap),
                verticalAlignment = Alignment.CenterVertically
            ) {
                entries.forEach { (tab, icon, label) ->
                    val active = selected == tab
                    val slotAccent = when (tab) {
                        AppTab.LIBRARY -> palette.primary
                        AppTab.INSPECTOR -> palette.cyan
                        AppTab.LOGS -> palette.yellow
                        AppTab.SETTINGS -> palette.magenta
                        AppTab.PLAYING -> palette.primary
                    }
                    BottomDeckSlot(
                        code = tab.code,
                        label = label,
                        icon = icon,
                        accent = slotAccent,
                        active = active,
                        onClick = { onSelect(tab) },
                        modifier = Modifier.weight(1f)
                    )
                }
            }
        }
    }
}

@Composable
private fun BottomDeckSlot(
    code: String,
    label: String,
    icon: ImageVector,
    accent: Color,
    active: Boolean,
    onClick: () -> Unit,
    modifier: Modifier = Modifier
) {
    val palette = P
    val interaction = remember { MutableInteractionSource() }
    val pressed by interaction.collectIsPressedAsState()
    val scale by animateFloatAsState(
        targetValue = if (pressed) 0.94f else 1f,
        animationSpec = MotionTokens.detentSpring(),
        label = "nav_slot_scale"
    )
    val activeFg = palette.onAccent(accent)
    val fg by animateColorAsState(
        targetValue = if (active) activeFg else palette.textMuted,
        animationSpec = tween(MotionTokens.FAST_MS, easing = MotionTokens.EaseStandard),
        label = "nav_slot_fg"
    )
    val iconTint by animateColorAsState(
        targetValue = if (active) activeFg else accent.copy(alpha = 0.72f),
        animationSpec = tween(MotionTokens.FAST_MS, easing = MotionTokens.EaseStandard),
        label = "nav_slot_icon"
    )

    Column(
        modifier = modifier
            .fillMaxHeight()
            .graphicsLayer {
                scaleX = scale
                scaleY = scale
            }
            .clickable(interactionSource = interaction, indication = null, onClick = onClick),
        horizontalAlignment = Alignment.CenterHorizontally,
        verticalArrangement = Arrangement.Center
    ) {
        Row(
            verticalAlignment = Alignment.CenterVertically,
            horizontalArrangement = Arrangement.spacedBy(4.dp)
        ) {
            Icon(
                imageVector = icon,
                contentDescription = label,
                tint = iconTint,
                modifier = Modifier.size(15.dp)
            )
            Text(
                text = code,
                style = MonoTabularStyle,
                color = if (active) activeFg.copy(alpha = 0.72f) else palette.textDim,
                fontSize = 8.sp,
                fontWeight = FontWeight.Bold
            )
        }
        Spacer(Modifier.height(1.dp))
        Text(
            text = label,
            style = MonoTabularStyle,
            color = fg,
            fontSize = 9.sp,
            letterSpacing = 1.2.sp,
            fontWeight = if (active) FontWeight.Black else FontWeight.SemiBold
        )
    }
}

private fun queryDisplayName(context: Context, uri: Uri): String {
    return try {
        context.contentResolver.query(uri, arrayOf(OpenableColumns.DISPLAY_NAME), null, null, null)?.use { c ->
            if (c.moveToFirst()) c.getString(0) else null
        } ?: "homebrew.elf"
    } catch (_: Exception) {
        "homebrew.elf"
    }
}

private fun copyAssetDir(context: Context, assetPath: String, outDir: File) {
    val entries = context.assets.list(assetPath) ?: return
    if (entries.isEmpty()) {
        outDir.parentFile?.mkdirs()
        if (!outDir.exists()) {
            context.assets.open(assetPath).use { inp ->
                outDir.outputStream().use { out -> inp.copyTo(out) }
            }
        }
        return
    }
    outDir.mkdirs()
    for (entry in entries) {
        copyAssetDir(context, "$assetPath/$entry", File(outDir, entry))
    }
}

private fun copyDocumentTree(context: Context, treeUri: Uri, parentDocId: String, destDir: File) {
    val childrenUri = DocumentsContract.buildChildDocumentsUriUsingTree(treeUri, parentDocId)
    val projection = arrayOf(
        DocumentsContract.Document.COLUMN_DOCUMENT_ID,
        DocumentsContract.Document.COLUMN_DISPLAY_NAME,
        DocumentsContract.Document.COLUMN_MIME_TYPE
    )
    context.contentResolver.query(childrenUri, projection, null, null, null)?.use { cursor ->
        while (cursor.moveToNext()) {
            val childId = cursor.getString(0) ?: continue
            val name = cursor.getString(1) ?: continue
            val mime = cursor.getString(2) ?: ""
            // Sanitize relative names to avoid path traversal
            if (name.contains('/') || name.contains('\\') || name == "." || name == "..") continue
            val target = File(destDir, name)
            if (mime == DocumentsContract.Document.MIME_TYPE_DIR) {
                target.mkdirs()
                copyDocumentTree(context, treeUri, childId, target)
            } else {
                val docUri = DocumentsContract.buildDocumentUriUsingTree(treeUri, childId)
                try {
                    context.contentResolver.openInputStream(docUri)?.use { inp ->
                        target.outputStream().use { out -> inp.copyTo(out) }
                    }
                } catch (_: Exception) {
                }
            }
        }
    }
}

private fun copyUriToFile(context: Context, uri: Uri, dest: File): Boolean {
    return try {
        dest.parentFile?.mkdirs()
        context.contentResolver.openInputStream(uri)?.use { inp ->
            dest.outputStream().buffered(64 * 1024).use { out ->
                val buf = ByteArray(64 * 1024)
                while (true) {
                    val n = inp.read(buf)
                    if (n <= 0) break
                    out.write(buf, 0, n)
                }
            }
        } ?: return false
        dest.exists() && dest.length() > 0L
    } catch (_: Exception) {
        false
    }
}

private fun hasBootExecutable(dir: File): Boolean {
    val candidates = listOf("eboot.bin", "eboot.elf", "eboot.self", "EBOOT.BIN")
    if (candidates.any { File(dir, it).isFile }) return true
    val subApp = File(dir, "app")
    return subApp.isDirectory && candidates.any { File(subApp, it).isFile }
}

private fun readTitleFromExtractedSfo(dir: File, fallbackSlug: String): Pair<String, String> {
    val sfoFile = listOf(
        File(dir, "sce_sys/param.sfo"),
        File(dir, "param.sfo"),
        File(dir, "app/sce_sys/param.sfo")
    ).firstOrNull { it.isFile } ?: return fallbackSlug to ""
    return try {
        val report = EmulatorBridge.nativeInspectBinaryBytes(sfoFile.readBytes(), "param.sfo")
        var title = ""
        var titleId = ""
        for (line in report.lineSequence()) {
            val trimmed = line.trim()
            if (trimmed.startsWith("TITLE_ID:") || trimmed.startsWith("TITLE_ID =")) {
                titleId = trimmed.substringAfter(':').substringAfter('=').trim()
            } else if ((trimmed.startsWith("TITLE:") || trimmed.startsWith("TITLE =")) && !trimmed.startsWith("TITLE_ID")) {
                title = trimmed.substringAfter(':').substringAfter('=').trim()
            }
        }
        title.ifEmpty { fallbackSlug } to titleId
    } catch (_: Exception) {
        fallbackSlug to ""
    }
}
