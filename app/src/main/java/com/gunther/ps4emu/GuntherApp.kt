package com.gunther.ps4emu

import android.content.Context
import android.net.Uri
import android.provider.OpenableColumns
import androidx.activity.compose.rememberLauncherForActivityResult
import androidx.activity.result.contract.ActivityResultContracts
import androidx.compose.animation.Crossfade
import androidx.compose.animation.core.tween
import androidx.compose.foundation.background
import androidx.compose.foundation.clickable
import androidx.compose.foundation.layout.*
import androidx.compose.material.icons.Icons
import androidx.compose.material.icons.filled.Settings
import androidx.compose.material3.Icon
import androidx.compose.material3.Scaffold
import androidx.compose.material3.Text
import androidx.compose.runtime.*
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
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
import com.gunther.ps4emu.native.SettingsStore
import com.gunther.ps4emu.native.TitleConfigStore
import com.gunther.ps4emu.ui.screens.EmulatorScreen
import com.gunther.ps4emu.ui.screens.InspectorScreen
import com.gunther.ps4emu.ui.screens.LibraryScreen
import com.gunther.ps4emu.ui.screens.LogsScreen
import com.gunther.ps4emu.ui.screens.SettingsScreen
import com.gunther.ps4emu.ui.screens.detectConnectedGamepads
import com.gunther.ps4emu.ui.theme.*
import kotlinx.coroutines.delay
import java.io.File

private enum class AppTab(val code: String, val label: String) {
    LIBRARY("01", "DECK"),
    INSPECTOR("02", "LAB"),
    LOGS("03", "LOGS"),
    SETTINGS("04", "SYS"),
    PLAYING("00", "PLAY")
}

@Composable
fun GuntherApp() {
    val context = LocalContext.current
    val haptics = LocalHapticFeedback.current
    var tab by remember { mutableStateOf(AppTab.LIBRARY) }
    var settings by remember { mutableStateOf(SettingsStore.load(context)) }
    var userTitles by remember { mutableStateOf(LibraryStore.loadUserTitles(context)) }
    var titleMeta by remember { mutableStateOf(LibraryStore.loadMeta(context)) }
    var activeTitle by remember { mutableStateOf("") }
    var errorBanner by remember { mutableStateOf<String?>(null) }
    var inspectionReport by remember { mutableStateOf("") }
    var resumeVersion by remember { mutableIntStateOf(0) }
    var connectedGamepads by remember { mutableStateOf(detectConnectedGamepads()) }

    // Periodically refresh connected Bluetooth/USB gamepad list
    LaunchedEffect(Unit) {
        while (true) {
            connectedGamepads = detectConnectedGamepads()
            delay(2500)
        }
    }

    val bundledTitles = remember {
        listOf(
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
        EmulatorBridge.nativeSetFilterLinear(cfg.filterLinear)
        EmulatorBridge.nativeSetSpeed(cfg.speedMultiplier)
        EmulatorBridge.nativeSetRewindConfig(cfg.rewindEnabled, cfg.rewindIntervalMs)
        EmulatorBridge.nativeSetWatchdogEnabled(cfg.watchdogEnabled)
        EmulatorBridge.nativeSetDecodeCacheEnabled(cfg.decodeCacheEnabled)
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
        applySettings(settings)
    }

    fun launchBytes(bytes: ByteArray, name: String, titleId: String, resumeAutoSave: Boolean = false) {
        errorBanner = null
        val effective = TitleConfigStore.load(context, titleId).applyTo(settings)
        applyNativeConfig(effective)
        titleMeta = LibraryStore.recordLaunch(context, name)
        val err = EmulatorBridge.nativeLoadElfBytes(bytes, name, titleId)
        activeTitle = name
        if (err.isNotEmpty()) {
            errorBanner = err
        } else {
            if (resumeAutoSave) {
                val path = SettingsStore.autoSavePath(context, name)
                if (File(path).exists()) {
                    val loadErr = EmulatorBridge.nativeLoadState(path)
                    if (loadErr.isNotEmpty()) errorBanner = "Auto-resume failed: $loadErr"
                }
            }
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

    val openForRun = rememberLauncherForActivityResult(ActivityResultContracts.OpenDocument()) { uri: Uri? ->
        if (uri != null) {
            val name = queryDisplayName(context, uri)
            val bytes = context.contentResolver.openInputStream(uri)?.use { it.readBytes() }
            if (bytes != null) {
                if (name.endsWith(".pkg", ignoreCase = true) || name.endsWith(".sfo", ignoreCase = true)) {
                    val base = EmulatorBridge.nativeInspectBinaryBytes(bytes, name)
                    val hashes = EmulatorBridge.nativeComputeChecksums(bytes)
                    inspectionReport = "$base\n--- Preservation Checksums ---\n$hashes"
                    tab = AppTab.INSPECTOR
                } else {
                    val imported = LibraryStore.importUserTitle(context, name, bytes)
                    userTitles = LibraryStore.loadUserTitles(context)
                    launchBytes(bytes, imported.title, imported.id)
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
            }
        }
    }

    if (tab == AppTab.PLAYING) {
        EmulatorScreen(
            settings = settings,
            activeTitle = activeTitle,
            connectedGamepads = connectedGamepads.size,
            errorBanner = errorBanner,
            onBackToLibrary = {
                EmulatorBridge.nativeStop()
                errorBanner = null
                resumeVersion++
                tab = AppTab.LIBRARY
            },
            onUpdateSettings = { applySettings(it) }
        )
        return
    }

    Scaffold(
        containerColor = VoidBlack,
        bottomBar = {
            GuntherBottomBar(
                selected = tab,
                onSelect = { next ->
                    if (next != tab) {
                        if (settings.hapticsEnabled) haptics.performHapticFeedback(HapticFeedbackType.TextHandleMove)
                        tab = next
                    }
                }
            )
        }
    ) { padding ->
        Box(
            modifier = Modifier
                .fillMaxSize()
                .background(VoidBlack)
                .padding(padding)
        ) {
            Crossfade(
                targetState = tab,
                animationSpec = tween(durationMillis = 150),
                label = "tab_crossfade"
            ) { currentTab ->
                when (currentTab) {
                    AppTab.LIBRARY -> LibraryScreen(
                        titles = allTitles,
                        titleMeta = titleMeta,
                        connectedGamepads = connectedGamepads.size,
                        resumeVersion = resumeVersion,
                        onLaunchTitle = { item, resume ->
                            val bytes = when {
                                item.storedPath != null -> try { File(item.storedPath).readBytes() } catch (_: Exception) { null }
                                item.assetFile != null -> readAsset(item.assetFile)
                                else -> null
                            }
                            if (bytes != null) launchBytes(bytes, item.title, item.id, resumeAutoSave = resume)
                        },
                        onDeleteUserTitle = { item ->
                            userTitles = LibraryStore.deleteUserTitle(context, item)
                            resumeVersion++
                        },
                        onImportBinary = { openForRun.launch(arrayOf("*/*")) },
                        onInspectSamplePkg = { inspectSamplePkg() }
                    )
                    AppTab.INSPECTOR -> InspectorScreen(
                        inspectionReport = inspectionReport,
                        onPickFileToInspect = { openForInspect.launch(arrayOf("*/*")) },
                        onInspectSamplePkg = { inspectSamplePkg() }
                    )
                    AppTab.LOGS -> LogsScreen()
                    AppTab.SETTINGS -> SettingsScreen(
                        settings = settings,
                        connectedGamepadNames = connectedGamepads,
                        onUpdateSettings = { applySettings(it) }
                    )
                    AppTab.PLAYING -> Unit
                }
            }
        }
    }
}

/**
 * Custom brutalist hardware bottom bar: sharp top hairline, numbered monochrome slots,
 * pure white inverted active block. Replaces default rounded Material NavigationBar.
 */
@Composable
private fun GuntherBottomBar(
    selected: AppTab,
    onSelect: (AppTab) -> Unit
) {
    val entries = listOf(
        Triple(AppTab.LIBRARY, GuntherIcons.Games, "DECK"),
        Triple(AppTab.INSPECTOR, GuntherIcons.Memory, "LAB"),
        Triple(AppTab.LOGS, GuntherIcons.Terminal, "LOGS"),
        Triple(AppTab.SETTINGS, Icons.Default.Settings, "SYS")
    )
    Column(modifier = Modifier.fillMaxWidth().background(VoidBlack)) {
        Box(modifier = Modifier.fillMaxWidth().height(1.dp).background(HairlineStrong))
        Row(
            modifier = Modifier
                .fillMaxWidth()
                .navigationBarsPadding()
                .height(54.dp)
        ) {
            entries.forEachIndexed { idx, (tab, icon, label) ->
                val active = selected == tab
                BottomDeckSlot(
                    code = tab.code,
                    label = label,
                    icon = icon,
                    active = active,
                    onClick = { onSelect(tab) },
                    modifier = Modifier.weight(1f)
                )
                if (idx < entries.lastIndex) {
                    Box(modifier = Modifier.width(1.dp).fillMaxHeight().background(Hairline))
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
    active: Boolean,
    onClick: () -> Unit,
    modifier: Modifier = Modifier
) {
    Column(
        modifier = modifier
            .fillMaxHeight()
            .background(if (active) PureWhite else VoidBlack)
            .clickable { onClick() },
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
                tint = if (active) VoidBlack else ZincDim,
                modifier = Modifier.size(16.dp)
            )
            Text(
                text = code,
                style = MonoTabularStyle,
                color = if (active) VoidBlack.copy(alpha = 0.65f) else ZincDim,
                fontSize = 8.5.sp,
                fontWeight = FontWeight.Bold
            )
        }
        Spacer(Modifier.height(2.dp))
        Text(
            text = label,
            style = MonoTabularStyle,
            color = if (active) VoidBlack else TextMuted,
            fontSize = 9.5.sp,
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
