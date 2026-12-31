package com.gunther.ps4emu.ui.screens

import android.content.Intent
import android.net.Uri
import android.view.InputDevice
import androidx.compose.foundation.background
import androidx.compose.foundation.border
import androidx.compose.foundation.clickable
import androidx.compose.foundation.layout.*
import androidx.compose.foundation.rememberScrollState
import androidx.compose.foundation.verticalScroll
import androidx.compose.material3.OutlinedTextField
import androidx.compose.material3.OutlinedTextFieldDefaults
import androidx.compose.material3.Slider
import androidx.compose.material3.SliderDefaults
import androidx.compose.material3.Switch
import androidx.compose.material3.SwitchDefaults
import androidx.compose.material3.Text
import androidx.compose.runtime.*
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.draw.clip
import androidx.compose.ui.draw.drawBehind
import androidx.compose.ui.geometry.Offset
import androidx.compose.ui.graphics.Color
import androidx.compose.ui.graphics.RectangleShape
import androidx.compose.ui.hapticfeedback.HapticFeedbackType
import androidx.compose.ui.platform.LocalContext
import androidx.compose.ui.platform.LocalHapticFeedback
import androidx.compose.ui.text.font.FontWeight
import androidx.compose.ui.unit.dp
import androidx.compose.ui.unit.sp
import com.gunther.ps4emu.native.EmulatorBridge
import com.gunther.ps4emu.native.EmulatorSettings
import com.gunther.ps4emu.native.ValkyrieCaps
import com.gunther.ps4emu.ui.components.ValkyrieEmblem
import com.gunther.ps4emu.ui.components.ValkyrieState
import com.gunther.ps4emu.ui.theme.*
import kotlinx.coroutines.Dispatchers
import kotlinx.coroutines.delay
import kotlinx.coroutines.launch
import kotlinx.coroutines.withContext

@Composable
fun SettingsScreen(
    settings: EmulatorSettings,
    caps: ValkyrieCaps,
    thermalScale: Float,
    connectedGamepadNames: List<String>,
    onUpdateSettings: (EmulatorSettings) -> Unit
) {
    val palette = P
    val vkInfo = remember { EmulatorBridge.nativeGetVulkanInfo() }
    val archInfo = remember { EmulatorBridge.nativeGetArchInfo() }
    val context = LocalContext.current
    val haptics = LocalHapticFeedback.current
    val scope = rememberCoroutineScope()
    var notice by remember { mutableStateOf<String?>(null) }
    var benchOut by remember { mutableStateOf("") }
    var benchRunning by remember { mutableStateOf(false) }

    LaunchedEffect(notice) {
        if (notice != null) {
            delay(1400)
            notice = null
        }
    }

    Box(modifier = Modifier.fillMaxSize().background(palette.bg)) {
        PersonaBackdrop()

        Column(
            modifier = Modifier
                .fillMaxSize()
                .verticalScroll(rememberScrollState())
                .padding(horizontal = 14.dp, vertical = 14.dp),
            verticalArrangement = Arrangement.spacedBy(12.dp)
        ) {
            // Masthead with ransom cutout title plate
            Row(
                modifier = Modifier.fillMaxWidth(),
                horizontalArrangement = Arrangement.SpaceBetween,
                verticalAlignment = Alignment.CenterVertically
            ) {
                Column(verticalArrangement = Arrangement.spacedBy(5.dp)) {
                    Box(
                        modifier = Modifier
                            .clip(SlantRectShape(5.dp))
                            .background(palette.magenta)
                            .padding(horizontal = 8.dp, vertical = 2.dp)
                    ) {
                        Text(
                            text = "04 // HARDWARE DECK",
                            style = MonoTabularStyle,
                            color = Color.White,
                            fontSize = 8.5.sp,
                            fontWeight = FontWeight.Black,
                            letterSpacing = 1.2.sp
                        )
                    }
                    PersonaTitlePlate(
                        text = "SYSTEM",
                        fontSize = 21.sp,
                        accentIndex = 3,
                        invertedStart = true
                    )
                }
                if (notice != null) {
                    StarburstBadge(
                        text = notice ?: "",
                        backgroundColor = palette.yellow,
                        textColor = palette.inkDark,
                        rotationDeg = -7f
                    )
                }
            }

            PersonaSlashDivider(height = 4.dp, stripeColor = palette.magenta, baseColor = palette.inkDark)

            // Live Valkyrie status banner
            Row(
                modifier = Modifier
                    .fillMaxWidth()
                    .drawBehind {
                        drawRect(palette.inkDark, Offset(4.dp.toPx(), 4.dp.toPx()), size)
                    }
                    .background(palette.primary)
                    .border(2.dp, palette.ink)
                    .padding(horizontal = 11.dp, vertical = 8.dp),
                horizontalArrangement = Arrangement.SpaceBetween,
                verticalAlignment = Alignment.CenterVertically
            ) {
                Column(modifier = Modifier.weight(1f)) {
                    Text("VALKYRIE 7.3 // ACTIVE", style = MonoTabularStyle, color = palette.onPrimary.copy(alpha = 0.78f), fontSize = 7.5.sp, fontWeight = FontWeight.Black)
                    Text(
                        text = archInfo.lineSequence().firstOrNull().orEmpty(),
                        style = MonoTabularStyle,
                        color = palette.onPrimary,
                        fontSize = 10.sp,
                        fontWeight = FontWeight.Black
                    )
                }
                StarburstBadge(
                    text = if (caps.jitNative) "JIT+VK" else "IR+VK",
                    backgroundColor = palette.yellow,
                    textColor = palette.inkDark,
                    rotationDeg = 6f
                )
            }

            // 00 // LIVE PERSONA THEME SWITCHER
            HardwareSection("00", "PERSONA THEME", palette.primary) {
                Text(
                    text = "LIVE PALETTE — SAVED AUTOMATICALLY",
                    style = MonoTabularStyle,
                    color = palette.textMuted,
                    fontSize = 8.5.sp,
                    fontWeight = FontWeight.Bold
                )
                Row(
                    modifier = Modifier.fillMaxWidth(),
                    horizontalArrangement = Arrangement.spacedBy(8.dp)
                ) {
                    PersonaThemePreset.entries.forEach { preset ->
                        val preview = personaPaletteFor(preset.id)
                        val selected = settings.personaTheme == preset.id
                        Column(
                            modifier = Modifier
                                .weight(1f)
                                .drawBehind {
                                    drawRect(
                                        color = if (selected) preview.yellow else palette.inkDark,
                                        topLeft = Offset(3.dp.toPx(), 3.dp.toPx()),
                                        size = size
                                    )
                                }
                                .background(preview.bg)
                                .border(
                                    width = if (selected) 2.2.dp else 1.4.dp,
                                    color = if (selected) preview.ink else preview.border,
                                )
                                .clickable {
                                    if (settings.hapticsEnabled) haptics.performHapticFeedback(HapticFeedbackType.TextHandleMove)
                                    onUpdateSettings(settings.copy(personaTheme = preset.id))
                                    notice = preset.displayName
                                }
                                .padding(8.dp),
                            verticalArrangement = Arrangement.spacedBy(5.dp),
                            horizontalAlignment = Alignment.CenterHorizontally
                        ) {
                            // Mini skewed palette swatch bars
                            Row(
                                modifier = Modifier.fillMaxWidth().height(10.dp),
                                horizontalArrangement = Arrangement.spacedBy(2.dp)
                            ) {
                                Box(Modifier.weight(1.4f).fillMaxHeight().clip(SlantRectShape(3.dp)).background(preview.primary))
                                Box(Modifier.weight(1f).fillMaxHeight().clip(SlantRectShape(3.dp)).background(preview.cyan))
                                Box(Modifier.weight(1f).fillMaxHeight().clip(SlantRectShape(3.dp)).background(preview.yellow))
                            }
                            Text(
                                text = preset.displayName,
                                style = MonoTabularStyle,
                                color = if (selected) preview.yellow else preview.ink,
                                fontSize = 9.sp,
                                fontWeight = FontWeight.Black,
                                letterSpacing = 0.6.sp
                            )
                            Box(
                                modifier = Modifier
                                    .clip(SlantRectShape(4.dp))
                                    .background(if (selected) preview.primary else preview.surfaceElevated)
                                    .padding(horizontal = 6.dp, vertical = 1.dp)
                            ) {
                                Text(
                                    text = if (selected) "${preset.code} ★" else preset.code,
                                    style = MonoTabularStyle,
                                    color = if (selected) preview.onPrimary else preview.textMuted,
                                    fontSize = 7.5.sp,
                                    fontWeight = FontWeight.Black
                                )
                            }
                        }
                    }
                }
            }

            // One-tap performance presets
            Row(horizontalArrangement = Arrangement.spacedBy(6.dp), modifier = Modifier.fillMaxWidth()) {
                PersonaTabChip("BATTERY 30Hz", settings.targetFps == 30 && settings.renderWidth == 320, Modifier.weight(1f), activeColor = palette.cyan) {
                    onUpdateSettings(settings.copy(renderWidth = 320, renderHeight = 180, targetFps = 30, speedMultiplier = 1f, decodeCacheEnabled = true))
                    notice = "BATTERY"
                }
                PersonaTabChip("BALANCED 60Hz", settings.targetFps == 60 && settings.renderWidth == 480 && settings.speedMultiplier == 1f, Modifier.weight(1f), activeColor = palette.primary) {
                    onUpdateSettings(settings.copy(renderWidth = 480, renderHeight = 270, targetFps = 60, speedMultiplier = 1f, decodeCacheEnabled = true))
                    notice = "BALANCED"
                }
                PersonaTabChip("MAX TURBO", settings.speedMultiplier == 0f, Modifier.weight(1f), activeColor = palette.yellow) {
                    onUpdateSettings(settings.copy(renderWidth = 320, renderHeight = 180, targetFps = 60, speedMultiplier = 0f, decodeCacheEnabled = true, filterLinear = false))
                    notice = "TURBO"
                }
            }

            HardwareSection("01", "DISPLAY & ORIENTATION", palette.cyan) {
                Text("INTERNAL RESOLUTION (UP TO 1080p HD)", style = MonoTabularStyle, color = palette.cyan, fontSize = 8.5.sp, fontWeight = FontWeight.Black)
                Row(horizontalArrangement = Arrangement.spacedBy(4.dp), modifier = Modifier.fillMaxWidth()) {
                    listOf(
                        Triple("320p", 320, 180),
                        Triple("480p", 480, 270),
                        Triple("540p", 960, 540),
                        Triple("720p", 1280, 720),
                        Triple("1080p", 1920, 1080)
                    ).forEach { (lbl, w, h) ->
                        MonoSegment(lbl, settings.renderWidth == w, palette.cyan, Modifier.weight(1f)) {
                            onUpdateSettings(settings.copy(renderWidth = w, renderHeight = h))
                        }
                    }
                }
                Text("SMART GAME ORIENTATION", style = MonoTabularStyle, color = palette.textMuted, fontSize = 8.5.sp, fontWeight = FontWeight.Bold)
                Row(horizontalArrangement = Arrangement.spacedBy(4.dp), modifier = Modifier.fillMaxWidth()) {
                    listOf(0 to "AUTO HORIZ", 1 to "PORTRAIT", 2 to "SYSTEM").forEach { (mode, lbl) ->
                        MonoSegment(lbl, settings.orientationMode == mode, palette.yellow, Modifier.weight(1f)) {
                            onUpdateSettings(settings.copy(orientationMode = mode))
                        }
                    }
                }
                Text("TARGET FRAME RATE", style = MonoTabularStyle, color = palette.textMuted, fontSize = 8.5.sp, fontWeight = FontWeight.Bold)
                Row(horizontalArrangement = Arrangement.spacedBy(5.dp), modifier = Modifier.fillMaxWidth()) {
                    listOf(30, 60).forEach { fps ->
                        MonoSegment("$fps FPS", settings.targetFps == fps, palette.primary, Modifier.weight(1f)) {
                            onUpdateSettings(settings.copy(targetFps = fps))
                        }
                    }
                }
                Text("PLAYBACK SPEED", style = MonoTabularStyle, color = palette.textMuted, fontSize = 8.5.sp, fontWeight = FontWeight.Bold)
                Row(horizontalArrangement = Arrangement.spacedBy(5.dp), modifier = Modifier.fillMaxWidth()) {
                    listOf(0.5f to "0.5x", 1.0f to "1x", 2.0f to "2x", 0.0f to "MAX").forEach { (spd, lbl) ->
                        MonoSegment(lbl, settings.speedMultiplier == spd, palette.yellow, Modifier.weight(1f)) {
                            onUpdateSettings(settings.copy(speedMultiplier = spd))
                        }
                    }
                }
                Text("VULKAN RESOLUTION SCALE", style = MonoTabularStyle, color = palette.textMuted, fontSize = 8.5.sp, fontWeight = FontWeight.Bold)
                Row(horizontalArrangement = Arrangement.spacedBy(4.dp), modifier = Modifier.fillMaxWidth()) {
                    listOf(0.5f to "0.50x", 0.75f to "0.75x", 1.0f to "1.00x", 1.25f to "1.25x").forEach { (sc, lbl) ->
                        MonoSegment(lbl, kotlin.math.abs(settings.resolutionScale - sc) < 0.02f, palette.magenta, Modifier.weight(1f)) {
                            onUpdateSettings(settings.copy(resolutionScale = sc))
                        }
                    }
                }
                Text("VULKAN SCALING FILTER", style = MonoTabularStyle, color = palette.textMuted, fontSize = 8.5.sp, fontWeight = FontWeight.Bold)
                Row(horizontalArrangement = Arrangement.spacedBy(5.dp), modifier = Modifier.fillMaxWidth()) {
                    MonoSegment("LINEAR", settings.filterLinear, palette.cyan, Modifier.weight(1f)) {
                        onUpdateSettings(settings.copy(filterLinear = true))
                    }
                    MonoSegment("NEAREST", !settings.filterLinear, palette.cyan, Modifier.weight(1f)) {
                        onUpdateSettings(settings.copy(filterLinear = false))
                    }
                }
                SettingToggleRow("CRT Micro-Scanlines", settings.crtScanlines, palette.cyan) {
                    onUpdateSettings(settings.copy(crtScanlines = it))
                }
                SettingToggleRow("Compact Corner FPS Pill", settings.compactHud, palette.cyan) {
                    onUpdateSettings(settings.copy(compactHud = it))
                }
                Box(
                    modifier = Modifier
                        .fillMaxWidth()
                        .background(palette.inkDark)
                        .border(1.4.dp, palette.cyan)
                        .padding(horizontal = 9.dp, vertical = 7.dp)
                ) {
                    Column(verticalArrangement = Arrangement.spacedBy(3.dp)) {
                        Text(vkInfo, style = MonoTabularStyle, color = palette.cyan, fontSize = 8.8.sp, fontWeight = FontWeight.Bold)
                        Text(archInfo, style = MonoTabularStyle, color = palette.textMuted, fontSize = 8.3.sp, lineHeight = 12.sp)
                    }
                }
            }

            HardwareSection("02", "AUDIO // AAUDIO 48 KHZ", palette.yellow) {
                SettingToggleRow("Enable AudioOut Sink", settings.audioEnabled, palette.yellow) {
                    onUpdateSettings(settings.copy(audioEnabled = it))
                }
                Row(modifier = Modifier.fillMaxWidth(), horizontalArrangement = Arrangement.SpaceBetween) {
                    Text("MASTER VOLUME", style = MonoTabularStyle, color = palette.textMuted, fontSize = 8.5.sp, fontWeight = FontWeight.Bold)
                    Text("${(settings.masterVolume * 100).toInt()}%", style = MonoTabularStyle, color = palette.yellow, fontSize = 9.5.sp, fontWeight = FontWeight.Black)
                }
                Slider(
                    value = settings.masterVolume,
                    onValueChange = { onUpdateSettings(settings.copy(masterVolume = it)) },
                    valueRange = 0f..1f,
                    colors = SliderDefaults.colors(
                        thumbColor = palette.yellow,
                        activeTrackColor = palette.yellow,
                        inactiveTrackColor = palette.border
                    )
                )
            }

            HardwareSection("03", "INPUT // DUALSHOCK 4", palette.magenta) {
                Row(
                    modifier = Modifier
                        .fillMaxWidth()
                        .background(if (connectedGamepadNames.isNotEmpty()) palette.yellow else palette.inkDark)
                        .border(1.4.dp, if (connectedGamepadNames.isNotEmpty()) palette.inkDark else palette.magenta)
                        .padding(horizontal = 9.dp, vertical = 6.dp),
                    horizontalArrangement = Arrangement.SpaceBetween,
                    verticalAlignment = Alignment.CenterVertically
                ) {
                    Text(
                        text = if (connectedGamepadNames.isEmpty()) "NO BT/USB GAMEPAD DETECTED"
                        else "CONNECTED: ${connectedGamepadNames.joinToString(", ")}",
                        style = MonoTabularStyle,
                        color = if (connectedGamepadNames.isEmpty()) palette.textMuted else palette.inkDark,
                        fontSize = 8.8.sp,
                        fontWeight = FontWeight.Black
                    )
                    Text(
                        text = "x${connectedGamepadNames.size}",
                        style = MonoTabularStyle,
                        color = if (connectedGamepadNames.isEmpty()) palette.magenta else palette.inkDark,
                        fontSize = 9.sp,
                        fontWeight = FontWeight.Black
                    )
                }
                SettingToggleRow("On-Screen Touch Overlay", settings.showTouchControls, palette.magenta) {
                    onUpdateSettings(settings.copy(showTouchControls = it))
                }
                SettingToggleRow("6-Axis Gyro / Motion (scePad)", settings.motionEnabled, palette.magenta) {
                    onUpdateSettings(settings.copy(motionEnabled = it))
                }
                SettingToggleRow("Haptic Feedback", settings.hapticsEnabled, palette.magenta) {
                    onUpdateSettings(settings.copy(hapticsEnabled = it))
                }
                Row(modifier = Modifier.fillMaxWidth(), horizontalArrangement = Arrangement.SpaceBetween) {
                    Text("OVERLAY OPACITY", style = MonoTabularStyle, color = palette.textMuted, fontSize = 8.5.sp, fontWeight = FontWeight.Bold)
                    Text("${(settings.touchOpacity * 100).toInt()}%", style = MonoTabularStyle, color = palette.magenta, fontSize = 9.5.sp, fontWeight = FontWeight.Black)
                }
                Slider(
                    value = settings.touchOpacity,
                    onValueChange = { onUpdateSettings(settings.copy(touchOpacity = it)) },
                    valueRange = 0.25f..1f,
                    colors = SliderDefaults.colors(
                        thumbColor = palette.magenta,
                        activeTrackColor = palette.magenta,
                        inactiveTrackColor = palette.border
                    )
                )
                PersonaActionButton(
                    label = "TEST HAPTICS",
                    backgroundColor = palette.inkDark,
                    contentColor = palette.magenta,
                    borderColor = palette.magenta,
                    modifier = Modifier.fillMaxWidth(),
                    verticalPadding = 8.dp,
                    onClick = {
                        haptics.performHapticFeedback(HapticFeedbackType.LongPress)
                        notice = "PULSE!"
                    }
                )
            }

            HardwareSection("04", "VALKYRIE ENGINE & STABILITY", palette.primary) {
                SettingToggleRow("Tier-1 AArch64 Hot-Loop JIT", settings.jitEnabled, palette.magenta) {
                    onUpdateSettings(settings.copy(jitEnabled = it))
                    notice = if (it) "JIT ON" else "IR ONLY"
                }
                SettingToggleRow("Pre-Decode Super-Cache (8K)", settings.decodeCacheEnabled, palette.cyan) {
                    onUpdateSettings(settings.copy(decodeCacheEnabled = it))
                }
                SettingToggleRow("Adaptive Thermal Governor (ADPF)", settings.thermalGovernorEnabled, palette.yellow) {
                    onUpdateSettings(settings.copy(thermalGovernorEnabled = it))
                }
                if (settings.thermalGovernorEnabled) {
                    Text("GOVERNOR PROFILE (NOW ${"%.2fx".format(thermalScale)})", style = MonoTabularStyle, color = palette.yellow, fontSize = 8.5.sp, fontWeight = FontWeight.Black)
                    Row(horizontalArrangement = Arrangement.spacedBy(5.dp), modifier = Modifier.fillMaxWidth()) {
                        MonoSegment("BALANCED", !settings.thermalAggressive, palette.cyan, Modifier.weight(1f)) {
                            onUpdateSettings(settings.copy(thermalAggressive = false))
                        }
                        MonoSegment("AGGRESSIVE", settings.thermalAggressive, palette.danger, Modifier.weight(1f)) {
                            onUpdateSettings(settings.copy(thermalAggressive = true))
                        }
                    }
                }
                SettingToggleRow("Time-Travel Rewind Buffer", settings.rewindEnabled, palette.cyan) {
                    onUpdateSettings(settings.copy(rewindEnabled = it))
                }
                if (settings.rewindEnabled) {
                    Text("CAPTURE INTERVAL", style = MonoTabularStyle, color = palette.textMuted, fontSize = 8.5.sp, fontWeight = FontWeight.Bold)
                    Row(horizontalArrangement = Arrangement.spacedBy(5.dp), modifier = Modifier.fillMaxWidth()) {
                        listOf(600 to "0.6s", 1200 to "1.2s", 2500 to "2.5s").forEach { (ms, lbl) ->
                            MonoSegment(lbl, settings.rewindIntervalMs == ms, palette.yellow, Modifier.weight(1f)) {
                                onUpdateSettings(settings.copy(rewindIntervalMs = ms))
                            }
                        }
                    }
                }
                SettingToggleRow("Auto-Save State on Exit", settings.autoSaveOnExit, palette.primary) {
                    onUpdateSettings(settings.copy(autoSaveOnExit = it))
                }
                SettingToggleRow("Runaway Spin Watchdog", settings.watchdogEnabled, palette.primary) {
                    onUpdateSettings(settings.copy(watchdogEnabled = it))
                }
                Box(
                    modifier = Modifier
                        .fillMaxWidth()
                        .background(palette.inkDark)
                        .border(1.4.dp, palette.primary)
                        .padding(horizontal = 9.dp, vertical = 7.dp)
                ) {
                    Column(verticalArrangement = Arrangement.spacedBy(2.dp)) {
                        Text(
                            text = "SHADERS: ${caps.vkShaderCache} MOD | PIPE: ${caps.vkPipelines}G/${caps.vkComputePipelines}C | OFFSCR: ${caps.vkOffscreenDraws}",
                            style = MonoTabularStyle,
                            color = palette.cyan,
                            fontSize = 8.3.sp,
                            fontWeight = FontWeight.Black
                        )
                        Text(
                            text = "TEX CACHE: ${caps.vkTexDecoded} DEC / ${caps.vkTexCacheHits} HIT | BCn: ${caps.bcnNative} (${caps.vkVramKB} KiB)",
                            style = MonoTabularStyle,
                            color = palette.textMuted,
                            fontSize = 8.sp
                        )
                    }
                }
                PersonaActionButton(
                    label = "CLEAR SHADER + PIPELINE CACHE",
                    backgroundColor = palette.inkDark,
                    contentColor = palette.yellow,
                    borderColor = palette.yellow,
                    modifier = Modifier.fillMaxWidth(),
                    verticalPadding = 8.dp,
                    onClick = {
                        scope.launch {
                            withContext(Dispatchers.IO) { EmulatorBridge.nativeClearShaderCache() }
                            notice = "CLEARED"
                        }
                    }
                )
                PersonaActionButton(
                    label = if (benchRunning) "RUNNING BENCHMARK..." else "RUN ON-DEVICE BENCHMARK",
                    backgroundColor = palette.primary,
                    contentColor = palette.onPrimary,
                    borderColor = palette.ink,
                    modifier = Modifier.fillMaxWidth(),
                    verticalPadding = 9.dp,
                    onClick = {
                        if (!benchRunning) {
                            benchRunning = true
                            scope.launch {
                                benchOut = withContext(Dispatchers.IO) { EmulatorBridge.nativeRunQuickBenchmark() }
                                benchRunning = false
                                notice = "BENCH OK"
                            }
                        }
                    }
                )
                if (benchOut.isNotEmpty()) {
                    Box(
                        modifier = Modifier
                            .fillMaxWidth()
                            .background(palette.inkDark)
                            .border(1.4.dp, palette.cyan)
                            .padding(8.dp)
                    ) {
                        Text(benchOut, style = MonoTabularStyle, color = palette.cyan, fontSize = 9.sp, lineHeight = 13.5.sp)
                    }
                }
            }

            HardwareSection("05", "ORBIS USER PROFILE", palette.cyan) {
                OutlinedTextField(
                    value = settings.userName,
                    onValueChange = { onUpdateSettings(settings.copy(userName = it.take(16))) },
                    label = { Text("sceUserService Name", style = MonoTabularStyle, fontSize = 9.5.sp) },
                    singleLine = true,
                    textStyle = MonoTabularStyle.copy(color = palette.ink, fontSize = 12.sp, fontWeight = FontWeight.Bold),
                    colors = OutlinedTextFieldDefaults.colors(
                        focusedBorderColor = palette.cyan,
                        unfocusedBorderColor = palette.ink,
                        focusedLabelColor = palette.cyan,
                        unfocusedLabelColor = palette.textMuted,
                        cursorColor = palette.yellow
                    ),
                    shape = RectangleShape,
                    modifier = Modifier.fillMaxWidth()
                )
            }

            PersonaActionButton(
                label = "RESET ALL SETTINGS TO DEFAULTS",
                backgroundColor = palette.inkDark,
                contentColor = palette.danger,
                borderColor = palette.danger,
                shadowColor = palette.inkDark,
                modifier = Modifier.fillMaxWidth(),
                verticalPadding = 10.dp,
                onClick = {
                    onUpdateSettings(EmulatorSettings())
                    notice = "RESET!"
                }
            )

            HardwareSection("06", "ABOUT GUNTHER", palette.yellow) {
                Row(
                    modifier = Modifier.fillMaxWidth(),
                    verticalAlignment = Alignment.CenterVertically,
                    horizontalArrangement = Arrangement.spacedBy(12.dp)
                ) {
                    Box(
                        modifier = Modifier
                            .size(80.dp)
                            .background(palette.inkDark)
                            .border(1.6.dp, palette.yellow),
                        contentAlignment = Alignment.Center
                    ) {
                        CornerRegistrationTicks(color = palette.primary, armDp = 6f, strokeDp = 1.6f)
                        ValkyrieEmblem(state = ValkyrieState.NOMINAL, size = 70.dp)
                    }
                    Column(modifier = Modifier.weight(1f), verticalArrangement = Arrangement.spacedBy(3.dp)) {
                        Text("GUNTHER v7.3.0", color = palette.yellow, fontSize = 14.sp, fontWeight = FontWeight.Black, letterSpacing = 1.sp)
                        Text(
                            text = "PROJECT VALKYRIE — clean-room C++20 Orbis OS engine with Tier-1 AArch64 JIT, GCN 1.1 → SPIR-V 1.3 Vulkan pipeline, OrbisArena, BCn/ATRAC9, and ${if (caps.hleSymbols > 0) "${caps.hleSymbols} HLE symbols" else "30+ HLE modules"}.",
                            color = palette.textMuted,
                            fontSize = 10.sp,
                            lineHeight = 14.sp
                        )
                    }
                }
                PersonaActionButton(
                    label = "GITHUB.COM/SIMPMIX/GUNTHER ▸",
                    backgroundColor = palette.yellow,
                    contentColor = palette.inkDark,
                    borderColor = palette.inkDark,
                    modifier = Modifier.fillMaxWidth(),
                    verticalPadding = 8.dp,
                    onClick = {
                        try {
                            val intent = Intent(Intent.ACTION_VIEW, Uri.parse("https://github.com/simpmix/Gunther"))
                            context.startActivity(intent)
                        } catch (_: Exception) {
                        }
                    }
                )
            }

            Spacer(Modifier.height(24.dp))
        }
    }
}

@Composable
private fun HardwareSection(
    index: String,
    title: String,
    accent: Color,
    content: @Composable ColumnScope.() -> Unit
) {
    val palette = P
    Column(
        modifier = Modifier
            .fillMaxWidth()
            .drawBehind {
                drawRect(accent.copy(alpha = 0.85f), Offset(3.5.dp.toPx(), 3.5.dp.toPx()), size)
            }
            .background(palette.surface)
            .border(1.8.dp, palette.ink)
    ) {
        PersonaRibbonHeader(
            index = index,
            title = title,
            accentColor = accent,
            modifier = Modifier.padding(start = 6.dp, end = 6.dp, top = 6.dp)
        )
        Column(
            modifier = Modifier.padding(12.dp),
            verticalArrangement = Arrangement.spacedBy(8.dp),
            content = content
        )
    }
}

@Composable
private fun MonoSegment(
    label: String,
    selected: Boolean,
    accent: Color,
    modifier: Modifier = Modifier,
    onClick: () -> Unit
) {
    PersonaTabChip(
        label = label,
        selected = selected,
        activeColor = accent,
        fontSize = 8.5.sp,
        verticalPadding = 6.dp,
        horizontalPadding = 4.dp,
        slantDp = 4.dp,
        modifier = modifier,
        onClick = onClick
    )
}

@Composable
private fun SettingToggleRow(
    label: String,
    checked: Boolean,
    accent: Color,
    onCheckedChange: (Boolean) -> Unit
) {
    val palette = P
    val thumbOn = if (accent == palette.yellow || accent == palette.cyan || accent == palette.ink) palette.inkDark else palette.onPrimary
    Row(
        modifier = Modifier.fillMaxWidth(),
        verticalAlignment = Alignment.CenterVertically,
        horizontalArrangement = Arrangement.SpaceBetween
    ) {
        Text(text = label, color = palette.ink, fontSize = 12.sp, fontWeight = FontWeight.SemiBold)
        Switch(
            checked = checked,
            onCheckedChange = onCheckedChange,
            colors = SwitchDefaults.colors(
                checkedThumbColor = thumbOn,
                checkedTrackColor = accent,
                checkedBorderColor = palette.ink,
                uncheckedThumbColor = palette.ink,
                uncheckedTrackColor = palette.inkDark,
                uncheckedBorderColor = palette.borderStrong
            )
        )
    }
}

internal fun detectConnectedGamepads(): List<String> {
    val result = mutableListOf<String>()
    val ids = InputDevice.getDeviceIds()
    for (id in ids) {
        val dev = InputDevice.getDevice(id) ?: continue
        val sources = dev.sources
        val isGamepad = (sources and InputDevice.SOURCE_GAMEPAD) == InputDevice.SOURCE_GAMEPAD ||
            (sources and InputDevice.SOURCE_JOYSTICK) == InputDevice.SOURCE_JOYSTICK
        if (isGamepad && !dev.isVirtual) {
            result.add(dev.name.ifBlank { "Gamepad #$id" })
        }
    }
    return result
}
