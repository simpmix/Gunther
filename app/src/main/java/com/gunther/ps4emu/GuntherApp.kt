package com.gunther.ps4emu

import android.content.Context
import android.net.Uri
import android.provider.OpenableColumns
import androidx.activity.compose.rememberLauncherForActivityResult
import androidx.activity.result.contract.ActivityResultContracts
import androidx.compose.foundation.background
import androidx.compose.foundation.layout.*
import androidx.compose.material.icons.Icons
import androidx.compose.material.icons.filled.Settings
import androidx.compose.material3.*
import androidx.compose.runtime.*
import androidx.compose.ui.Modifier
import androidx.compose.ui.platform.LocalContext
import androidx.compose.ui.unit.dp
import com.gunther.ps4emu.native.EmulatorBridge
import com.gunther.ps4emu.native.EmulatorSettings
import com.gunther.ps4emu.native.HomebrewTitle
import com.gunther.ps4emu.native.SettingsStore
import com.gunther.ps4emu.ui.screens.EmulatorScreen
import com.gunther.ps4emu.ui.screens.InspectorScreen
import com.gunther.ps4emu.ui.screens.LibraryScreen
import com.gunther.ps4emu.ui.screens.SettingsScreen
import com.gunther.ps4emu.ui.theme.*
import java.io.File

private enum class AppTab { LIBRARY, INSPECTOR, SETTINGS, PLAYING }

@Composable
fun GuntherApp() {
    val context = LocalContext.current
    var tab by remember { mutableStateOf(AppTab.LIBRARY) }
    var settings by remember { mutableStateOf(SettingsStore.load(context)) }
    var activeTitle by remember { mutableStateOf("") }
    var errorBanner by remember { mutableStateOf<String?>(null) }
    var inspectionReport by remember { mutableStateOf("") }
    var resumeVersion by remember { mutableIntStateOf(0) }

    val bundledTitles = remember {
        listOf(
            HomebrewTitle(
                id = "BREW00001",
                title = "Orbis 3D Cube (PM4)",
                subtitle = "x86-64 + SSE2 3D rotation submitting AMD GCN 1.1 PM4 Type-3 packets via libSceGnmDriver.",
                assetFile = "homebrew/orbis_cube.elf",
                sfoFile = "homebrew/orbis_cube.sfo",
                tag = "GNM/PM4",
                category = "PM4"
            ),
            HomebrewTitle(
                id = "BREW00002",
                title = "Orbis Plasma & Synth",
                subtitle = "Real-time VideoOut pixel buffer plasma with interactive DualShock 4 chord synthesis on AAudio.",
                assetFile = "homebrew/orbis_plasma.elf",
                sfoFile = "homebrew/orbis_plasma.sfo",
                tag = "VIDEO/AUDIO",
                category = "VIDEO"
            ),
            HomebrewTitle(
                id = "BREW00003",
                title = "CPU & NID Self-Test",
                subtitle = "Executes 8 live checks (ALU, IDIV, CPUID Jaguar, TLS fs:[0], SSE2 FP/INT, DirectMem, Libc).",
                assetFile = "homebrew/orbis_selftest.elf",
                sfoFile = "homebrew/orbis_selftest.sfo",
                tag = "DIAGNOSTIC",
                category = "DIAG"
            ),
            HomebrewTitle(
                id = "BREW00004",
                title = "Orbis Crystal 3D (IB)",
                subtitle = "Indexed 3D octahedron driven by PM4 IT_INDIRECT_BUFFER chaining, IT_DRAW_INDEX_2, and EOP fences.",
                assetFile = "homebrew/orbis_starfield.elf",
                sfoFile = "homebrew/orbis_starfield.sfo",
                tag = "PM4/IB/EOP",
                category = "PM4"
            )
        )
    }

    fun applySettings(newSettings: EmulatorSettings) {
        settings = newSettings
        SettingsStore.save(context, newSettings)
        EmulatorBridge.nativeSetFilterLinear(newSettings.filterLinear)
        EmulatorBridge.nativeSetSpeed(newSettings.speedMultiplier)
        EmulatorBridge.nativeSetRewindConfig(newSettings.rewindEnabled, newSettings.rewindIntervalMs)
        EmulatorBridge.nativeSetWatchdogEnabled(newSettings.watchdogEnabled)
        EmulatorBridge.nativeConfigure(
            width = newSettings.renderWidth,
            height = newSettings.renderHeight,
            targetFps = newSettings.targetFps,
            audioEnabled = newSettings.audioEnabled,
            volume = newSettings.masterVolume,
            dataDir = context.filesDir.absolutePath,
            userName = newSettings.userName
        )
    }

    fun cycleSpeed() {
        val next = when {
            settings.speedMultiplier == 1.0f -> 2.0f
            settings.speedMultiplier == 2.0f -> 0.0f // MAX
            settings.speedMultiplier <= 0.01f -> 0.5f
            else -> 1.0f
        }
        val updated = settings.copy(speedMultiplier = next)
        settings = updated
        SettingsStore.save(context, updated)
        EmulatorBridge.nativeSetSpeed(next)
    }

    LaunchedEffect(Unit) {
        applySettings(settings)
    }

    fun launchBytes(bytes: ByteArray, name: String, titleId: String, resumeAutoSave: Boolean = false) {
        errorBanner = null
        applySettings(settings)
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
            EmulatorBridge.nativeInspectBinaryBytes(bytes, "sample_homebrew.pkg")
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
                    inspectionReport = EmulatorBridge.nativeInspectBinaryBytes(bytes, name)
                    tab = AppTab.INSPECTOR
                } else {
                    launchBytes(bytes, name, "USER00001")
                }
            }
        }
    }

    val openForInspect = rememberLauncherForActivityResult(ActivityResultContracts.OpenDocument()) { uri: Uri? ->
        if (uri != null) {
            val name = queryDisplayName(context, uri)
            val bytes = context.contentResolver.openInputStream(uri)?.use { it.readBytes() }
            if (bytes != null) {
                inspectionReport = EmulatorBridge.nativeInspectBinaryBytes(bytes, name)
            }
        }
    }

    if (tab == AppTab.PLAYING) {
        EmulatorScreen(
            settings = settings,
            activeTitle = activeTitle,
            errorBanner = errorBanner,
            onBackToLibrary = {
                EmulatorBridge.nativeStop()
                errorBanner = null
                resumeVersion++
                tab = AppTab.LIBRARY
            },
            onToggleTouchControls = {
                val updated = settings.copy(showTouchControls = !settings.showTouchControls)
                settings = updated
                SettingsStore.save(context, updated)
            },
            onCycleSpeed = { cycleSpeed() }
        )
        return
    }

    Scaffold(
        containerColor = VoidBlack,
        bottomBar = {
            Column {
                Box(
                    modifier = Modifier
                        .fillMaxWidth()
                        .height(1.dp)
                        .background(Hairline)
                )
                NavigationBar(containerColor = VoidBlack) {
                    val itemColors = NavigationBarItemDefaults.colors(
                        selectedIconColor = VoidBlack,
                        selectedTextColor = PureWhite,
                        indicatorColor = PureWhite,
                        unselectedIconColor = ZincDim,
                        unselectedTextColor = ZincDim
                    )
                    NavigationBarItem(
                        selected = tab == AppTab.LIBRARY,
                        onClick = { tab = AppTab.LIBRARY },
                        icon = { Icon(GuntherIcons.Games, contentDescription = "Library") },
                        label = { Text("Library") },
                        colors = itemColors
                    )
                    NavigationBarItem(
                        selected = tab == AppTab.INSPECTOR,
                        onClick = { tab = AppTab.INSPECTOR },
                        icon = { Icon(GuntherIcons.Memory, contentDescription = "Inspector") },
                        label = { Text("Inspector") },
                        colors = itemColors
                    )
                    NavigationBarItem(
                        selected = tab == AppTab.SETTINGS,
                        onClick = { tab = AppTab.SETTINGS },
                        icon = { Icon(Icons.Default.Settings, contentDescription = "Settings") },
                        label = { Text("Settings") },
                        colors = itemColors
                    )
                }
            }
        }
    ) { padding ->
        Box(
            modifier = Modifier
                .fillMaxSize()
                .background(VoidBlack)
                .padding(padding)
        ) {
            when (tab) {
                AppTab.LIBRARY -> LibraryScreen(
                    titles = bundledTitles,
                    resumeVersion = resumeVersion,
                    onLaunchTitle = { item, resume ->
                        val bytes = item.assetFile?.let { readAsset(it) }
                        if (bytes != null) launchBytes(bytes, item.title, item.id, resumeAutoSave = resume)
                    },
                    onImportBinary = { openForRun.launch(arrayOf("*/*")) },
                    onInspectSamplePkg = { inspectSamplePkg() }
                )
                AppTab.INSPECTOR -> InspectorScreen(
                    inspectionReport = inspectionReport,
                    onPickFileToInspect = { openForInspect.launch(arrayOf("*/*")) },
                    onInspectSamplePkg = { inspectSamplePkg() }
                )
                AppTab.SETTINGS -> SettingsScreen(
                    settings = settings,
                    onUpdateSettings = { applySettings(it) }
                )
                AppTab.PLAYING -> Unit
            }
        }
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
