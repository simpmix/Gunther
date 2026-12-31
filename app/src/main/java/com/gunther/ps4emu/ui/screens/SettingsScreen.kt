package com.gunther.ps4emu.ui.screens

import android.content.Intent
import android.net.Uri
import android.view.InputDevice
import androidx.compose.foundation.background
import androidx.compose.foundation.border
import androidx.compose.foundation.clickable
import androidx.compose.foundation.layout.*
import androidx.compose.foundation.rememberScrollState
import androidx.compose.foundation.shape.RoundedCornerShape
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
import androidx.compose.ui.graphics.Color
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

    Box(modifier = Modifier.fillMaxSize().background(VoidBlack)) {
        BlueprintDotGrid(dotColor = Color(0xFF1A1A1E))

        Column(
            modifier = Modifier
                .fillMaxSize()
                .verticalScroll(rememberScrollState())
                .padding(horizontal = 14.dp, vertical = 14.dp),
            verticalArrangement = Arrangement.spacedBy(10.dp)
        ) {
            // Masthead
            Row(
                modifier = Modifier.fillMaxWidth(),
                horizontalArrangement = Arrangement.SpaceBetween,
                verticalAlignment = Alignment.Bottom
            ) {
                Column {
                    Text(
                        text = "04 // HARDWARE DECK",
                        style = MonoTabularStyle,
                        color = ZincDim,
                        fontSize = 10.sp,
                        letterSpacing = 1.8.sp
                    )
                    Text(
                        text = "SYSTEM",
                        color = PureWhite,
                        fontSize = 21.sp,
                        fontWeight = FontWeight.Black,
                        letterSpacing = 1.5.sp
                    )
                }
                if (notice != null) {
                    Box(modifier = Modifier.background(PureWhite).padding(horizontal = 8.dp, vertical = 3.dp)) {
                        Text(notice ?: "", style = MonoTabularStyle, color = VoidBlack, fontSize = 9.sp, fontWeight = FontWeight.Black)
                    }
                }
            }

            Box(Modifier.fillMaxWidth().height(1.dp).background(Hairline))

            // Hardware compat tier banner (live Valkyrie backend status)
            Row(
                modifier = Modifier
                    .fillMaxWidth()
                    .background(PureWhite)
                    .padding(horizontal = 10.dp, vertical = 7.dp),
                horizontalArrangement = Arrangement.SpaceBetween,
                verticalAlignment = Alignment.CenterVertically
            ) {
                Column(modifier = Modifier.weight(1f)) {
                    Text("VALKYRIE 7.3 // ACTIVE", style = MonoTabularStyle, color = VoidBlack.copy(alpha = 0.6f), fontSize = 7.5.sp, fontWeight = FontWeight.Bold)
                    Text(
                        text = archInfo.lineSequence().firstOrNull().orEmpty(),
                        style = MonoTabularStyle,
                        color = VoidBlack,
                        fontSize = 10.sp,
                        fontWeight = FontWeight.Black
                    )
                }
                Text(
                    text = if (caps.jitNative) "JIT+VK" else "IR+VK",
                    style = MonoTabularStyle,
                    color = VoidBlack,
                    fontSize = 8.5.sp,
                    fontWeight = FontWeight.Black
                )
            }

            // One-tap performance presets
            Row(horizontalArrangement = Arrangement.spacedBy(5.dp), modifier = Modifier.fillMaxWidth()) {
                MonoSegment("BATTERY 30Hz", settings.targetFps == 30 && settings.renderWidth == 320, Modifier.weight(1f)) {
                    onUpdateSettings(settings.copy(renderWidth = 320, renderHeight = 180, targetFps = 30, speedMultiplier = 1f, decodeCacheEnabled = true))
                    notice = "BATTERY PRESET"
                }
                MonoSegment("BALANCED 60Hz", settings.targetFps == 60 && settings.renderWidth == 480 && settings.speedMultiplier == 1f, Modifier.weight(1f)) {
                    onUpdateSettings(settings.copy(renderWidth = 480, renderHeight = 270, targetFps = 60, speedMultiplier = 1f, decodeCacheEnabled = true))
                    notice = "BALANCED PRESET"
                }
                MonoSegment("MAX TURBO", settings.speedMultiplier == 0f, Modifier.weight(1f)) {
                    onUpdateSettings(settings.copy(renderWidth = 320, renderHeight = 180, targetFps = 60, speedMultiplier = 0f, decodeCacheEnabled = true, filterLinear = false))
                    notice = "MAX TURBO PRESET"
                }
            }

            HardwareSection("01", "DISPLAY & ORIENTATION") {
                Text("INTERNAL RESOLUTION (UP TO 1080p HD)", style = MonoTabularStyle, color = TextMuted, fontSize = 9.sp)
                Row(horizontalArrangement = Arrangement.spacedBy(4.dp), modifier = Modifier.fillMaxWidth()) {
                    listOf(
                        Triple("320p", 320, 180),
                        Triple("480p", 480, 270),
                        Triple("540p", 960, 540),
                        Triple("720p", 1280, 720),
                        Triple("1080p", 1920, 1080)
                    ).forEach { (lbl, w, h) ->
                        MonoSegment(lbl, settings.renderWidth == w, Modifier.weight(1f)) {
                            onUpdateSettings(settings.copy(renderWidth = w, renderHeight = h))
                        }
                    }
                }
                Text("SMART GAME ORIENTATION", style = MonoTabularStyle, color = TextMuted, fontSize = 9.sp)
                Row(horizontalArrangement = Arrangement.spacedBy(4.dp), modifier = Modifier.fillMaxWidth()) {
                    listOf(0 to "AUTO HORIZ", 1 to "PORTRAIT", 2 to "SYSTEM").forEach { (mode, lbl) ->
                        MonoSegment(lbl, settings.orientationMode == mode, Modifier.weight(1f)) {
                            onUpdateSettings(settings.copy(orientationMode = mode))
                        }
                    }
                }
                Text("TARGET FRAME RATE", style = MonoTabularStyle, color = TextMuted, fontSize = 9.sp)
                Row(horizontalArrangement = Arrangement.spacedBy(5.dp), modifier = Modifier.fillMaxWidth()) {
                    listOf(30, 60).forEach { fps ->
                        MonoSegment("$fps FPS", settings.targetFps == fps, Modifier.weight(1f)) {
                            onUpdateSettings(settings.copy(targetFps = fps))
                        }
                    }
                }
                Text("PLAYBACK SPEED", style = MonoTabularStyle, color = TextMuted, fontSize = 9.sp)
                Row(horizontalArrangement = Arrangement.spacedBy(5.dp), modifier = Modifier.fillMaxWidth()) {
                    listOf(0.5f to "0.5x", 1.0f to "1x", 2.0f to "2x", 0.0f to "MAX").forEach { (spd, lbl) ->
                        MonoSegment(lbl, settings.speedMultiplier == spd, Modifier.weight(1f)) {
                            onUpdateSettings(settings.copy(speedMultiplier = spd))
                        }
                    }
                }
                Text("VULKAN RESOLUTION SCALE", style = MonoTabularStyle, color = TextMuted, fontSize = 9.sp)
                Row(horizontalArrangement = Arrangement.spacedBy(4.dp), modifier = Modifier.fillMaxWidth()) {
                    listOf(0.5f to "0.50x", 0.75f to "0.75x", 1.0f to "1.00x", 1.25f to "1.25x").forEach { (sc, lbl) ->
                        MonoSegment(lbl, kotlin.math.abs(settings.resolutionScale - sc) < 0.02f, Modifier.weight(1f)) {
                            onUpdateSettings(settings.copy(resolutionScale = sc))
                        }
                    }
                }
                Text("VULKAN SCALING FILTER", style = MonoTabularStyle, color = TextMuted, fontSize = 9.sp)
                Row(horizontalArrangement = Arrangement.spacedBy(5.dp), modifier = Modifier.fillMaxWidth()) {
                    MonoSegment("LINEAR", settings.filterLinear, Modifier.weight(1f)) {
                        onUpdateSettings(settings.copy(filterLinear = true))
                    }
                    MonoSegment("NEAREST", !settings.filterLinear, Modifier.weight(1f)) {
                        onUpdateSettings(settings.copy(filterLinear = false))
                    }
                }
                SettingToggleRow("CRT Micro-Scanlines", settings.crtScanlines) {
                    onUpdateSettings(settings.copy(crtScanlines = it))
                }
                SettingToggleRow("Compact Corner FPS Pill", settings.compactHud) {
                    onUpdateSettings(settings.copy(compactHud = it))
                }
                Box(
                    modifier = Modifier
                        .fillMaxWidth()
                        .background(VoidBlack)
                        .border(1.dp, Hairline)
                        .padding(horizontal = 8.dp, vertical = 6.dp)
                ) {
                    Column(verticalArrangement = Arrangement.spacedBy(3.dp)) {
                        Text(vkInfo, style = MonoTabularStyle, color = ZincDim, fontSize = 9.sp)
                        Text(archInfo, style = MonoTabularStyle, color = OffWhite, fontSize = 8.5.sp, lineHeight = 12.sp)
                    }
                }
            }

            HardwareSection("02", "AUDIO // AAUDIO 48 KHZ") {
                SettingToggleRow("Enable AudioOut Sink", settings.audioEnabled) {
                    onUpdateSettings(settings.copy(audioEnabled = it))
                }
                Row(modifier = Modifier.fillMaxWidth(), horizontalArrangement = Arrangement.SpaceBetween) {
                    Text("MASTER VOLUME", style = MonoTabularStyle, color = TextMuted, fontSize = 9.sp)
                    Text("${(settings.masterVolume * 100).toInt()}%", style = MonoTabularStyle, color = PureWhite, fontSize = 9.5.sp, fontWeight = FontWeight.Bold)
                }
                Slider(
                    value = settings.masterVolume,
                    onValueChange = { onUpdateSettings(settings.copy(masterVolume = it)) },
                    valueRange = 0f..1f,
                    colors = SliderDefaults.colors(
                        thumbColor = PureWhite,
                        activeTrackColor = PureWhite,
                        inactiveTrackColor = HairlineStrong
                    )
                )
            }

            HardwareSection("03", "INPUT // DUALSHOCK 4") {
                // Live hardware controller detection badge
                Row(
                    modifier = Modifier
                        .fillMaxWidth()
                        .background(if (connectedGamepadNames.isNotEmpty()) PureWhite else VoidBlack)
                        .border(1.dp, if (connectedGamepadNames.isNotEmpty()) PureWhite else HairlineStrong)
                        .padding(horizontal = 9.dp, vertical = 6.dp),
                    horizontalArrangement = Arrangement.SpaceBetween,
                    verticalAlignment = Alignment.CenterVertically
                ) {
                    Text(
                        text = if (connectedGamepadNames.isEmpty()) "NO BT/USB GAMEPAD DETECTED"
                        else "CONNECTED: ${connectedGamepadNames.joinToString(", ")}",
                        style = MonoTabularStyle,
                        color = if (connectedGamepadNames.isEmpty()) ZincDim else VoidBlack,
                        fontSize = 9.sp,
                        fontWeight = FontWeight.Bold
                    )
                    Text(
                        text = "x${connectedGamepadNames.size}",
                        style = MonoTabularStyle,
                        color = if (connectedGamepadNames.isEmpty()) ZincDim else VoidBlack,
                        fontSize = 9.sp,
                        fontWeight = FontWeight.Black
                    )
                }
                SettingToggleRow("On-Screen Touch Overlay", settings.showTouchControls) {
                    onUpdateSettings(settings.copy(showTouchControls = it))
                }
                SettingToggleRow("6-Axis Gyro / Motion (scePad)", settings.motionEnabled) {
                    onUpdateSettings(settings.copy(motionEnabled = it))
                }
                SettingToggleRow("Haptic Feedback", settings.hapticsEnabled) {
                    onUpdateSettings(settings.copy(hapticsEnabled = it))
                }
                Row(modifier = Modifier.fillMaxWidth(), horizontalArrangement = Arrangement.SpaceBetween) {
                    Text("OVERLAY OPACITY", style = MonoTabularStyle, color = TextMuted, fontSize = 9.sp)
                    Text("${(settings.touchOpacity * 100).toInt()}%", style = MonoTabularStyle, color = PureWhite, fontSize = 9.5.sp, fontWeight = FontWeight.Bold)
                }
                Slider(
                    value = settings.touchOpacity,
                    onValueChange = { onUpdateSettings(settings.copy(touchOpacity = it)) },
                    valueRange = 0.25f..1f,
                    colors = SliderDefaults.colors(
                        thumbColor = PureWhite,
                        activeTrackColor = PureWhite,
                        inactiveTrackColor = HairlineStrong
                    )
                )
                Box(
                    modifier = Modifier
                        .fillMaxWidth()
                        .background(SurfaceElevated)
                        .border(1.dp, HairlineStrong, RoundedCornerShape(RadiusBadge))
                        .clickable {
                            haptics.performHapticFeedback(HapticFeedbackType.LongPress)
                            notice = "HAPTIC PULSE SENT"
                        }
                        .padding(vertical = 8.dp),
                    contentAlignment = Alignment.Center
                ) {
                    Text("TEST HAPTICS", style = MonoTabularStyle, color = PureWhite, fontSize = 9.5.sp, fontWeight = FontWeight.Bold, letterSpacing = 0.8.sp)
                }
            }

            HardwareSection("04", "VALKYRIE ENGINE & STABILITY") {
                SettingToggleRow("Tier-1 AArch64 Hot-Loop JIT", settings.jitEnabled) {
                    onUpdateSettings(settings.copy(jitEnabled = it))
                    notice = if (it) "JIT ENABLED" else "INTERPRETER ONLY"
                }
                SettingToggleRow("Pre-Decode Super-Cache (8K)", settings.decodeCacheEnabled) {
                    onUpdateSettings(settings.copy(decodeCacheEnabled = it))
                }
                SettingToggleRow("Adaptive Thermal Governor (ADPF)", settings.thermalGovernorEnabled) {
                    onUpdateSettings(settings.copy(thermalGovernorEnabled = it))
                }
                if (settings.thermalGovernorEnabled) {
                    Row(modifier = Modifier.fillMaxWidth(), horizontalArrangement = Arrangement.SpaceBetween, verticalAlignment = Alignment.CenterVertically) {
                        Text("GOVERNOR PROFILE (NOW ${"%.2fx".format(thermalScale)})", style = MonoTabularStyle, color = TextMuted, fontSize = 8.5.sp)
                    }
                    Row(horizontalArrangement = Arrangement.spacedBy(5.dp), modifier = Modifier.fillMaxWidth()) {
                        MonoSegment("BALANCED", !settings.thermalAggressive, Modifier.weight(1f)) {
                            onUpdateSettings(settings.copy(thermalAggressive = false))
                        }
                        MonoSegment("AGGRESSIVE", settings.thermalAggressive, Modifier.weight(1f)) {
                            onUpdateSettings(settings.copy(thermalAggressive = true))
                        }
                    }
                }
                SettingToggleRow("Time-Travel Rewind Buffer", settings.rewindEnabled) {
                    onUpdateSettings(settings.copy(rewindEnabled = it))
                }
                if (settings.rewindEnabled) {
                    Text("CAPTURE INTERVAL", style = MonoTabularStyle, color = TextMuted, fontSize = 9.sp)
                    Row(horizontalArrangement = Arrangement.spacedBy(5.dp), modifier = Modifier.fillMaxWidth()) {
                        listOf(600 to "0.6s", 1200 to "1.2s", 2500 to "2.5s").forEach { (ms, lbl) ->
                            MonoSegment(lbl, settings.rewindIntervalMs == ms, Modifier.weight(1f)) {
                                onUpdateSettings(settings.copy(rewindIntervalMs = ms))
                            }
                        }
                    }
                }
                SettingToggleRow("Auto-Save State on Exit", settings.autoSaveOnExit) {
                    onUpdateSettings(settings.copy(autoSaveOnExit = it))
                }
                SettingToggleRow("Runaway Spin Watchdog", settings.watchdogEnabled) {
                    onUpdateSettings(settings.copy(watchdogEnabled = it))
                }
                Box(
                    modifier = Modifier
                        .fillMaxWidth()
                        .background(VoidBlack)
                        .border(1.dp, HairlineStrong, RoundedCornerShape(RadiusBadge))
                        .padding(horizontal = 9.dp, vertical = 7.dp)
                ) {
                    Column(verticalArrangement = Arrangement.spacedBy(2.dp)) {
                        Text(
                            text = "SHADERS: ${caps.vkShaderCache} MOD | PIPE: ${caps.vkPipelines}G/${caps.vkComputePipelines}C | OFFSCR: ${caps.vkOffscreenDraws}",
                            style = MonoTabularStyle,
                            color = PureWhite,
                            fontSize = 8.5.sp,
                            fontWeight = FontWeight.Bold
                        )
                        Text(
                            text = "TEX CACHE: ${caps.vkTexDecoded} DEC / ${caps.vkTexCacheHits} HIT | BCn: ${caps.bcnNative} (${caps.vkVramKB} KiB)",
                            style = MonoTabularStyle,
                            color = TextMuted,
                            fontSize = 8.2.sp
                        )
                    }
                }
                Box(
                    modifier = Modifier
                        .fillMaxWidth()
                        .background(SurfaceElevated)
                        .border(1.dp, HairlineStrong, RoundedCornerShape(RadiusBadge))
                        .clickable {
                            scope.launch {
                                withContext(Dispatchers.IO) { EmulatorBridge.nativeClearShaderCache() }
                                notice = "SHADER CACHE CLEARED"
                            }
                        }
                        .padding(vertical = 8.dp),
                    contentAlignment = Alignment.Center
                ) {
                    Text(
                        text = "CLEAR SHADER + PIPELINE CACHE",
                        style = MonoTabularStyle,
                        color = PureWhite,
                        fontSize = 9.sp,
                        fontWeight = FontWeight.Bold,
                        letterSpacing = 0.8.sp
                    )
                }
                Box(
                    modifier = Modifier
                        .fillMaxWidth()
                        .background(PureWhite)
                        .clickable {
                            if (!benchRunning) {
                                benchRunning = true
                                scope.launch {
                                    benchOut = withContext(Dispatchers.IO) { EmulatorBridge.nativeRunQuickBenchmark() }
                                    benchRunning = false
                                    notice = "BENCHMARK COMPLETE"
                                }
                            }
                        }
                        .padding(vertical = 8.dp),
                    contentAlignment = Alignment.Center
                ) {
                    Text(
                        text = if (benchRunning) "RUNNING BENCHMARK..." else "RUN ON-DEVICE BENCHMARK",
                        style = MonoTabularStyle,
                        color = VoidBlack,
                        fontSize = 9.5.sp,
                        fontWeight = FontWeight.Black,
                        letterSpacing = 0.8.sp
                    )
                }
                if (benchOut.isNotEmpty()) {
                    Box(
                        modifier = Modifier
                            .fillMaxWidth()
                            .background(VoidBlack)
                            .border(1.dp, HairlineStrong)
                            .padding(8.dp)
                    ) {
                        Text(benchOut, style = MonoTabularStyle, color = PureWhite, fontSize = 9.sp, lineHeight = 13.5.sp)
                    }
                }
            }

            HardwareSection("05", "ORBIS USER PROFILE") {
                OutlinedTextField(
                    value = settings.userName,
                    onValueChange = { onUpdateSettings(settings.copy(userName = it.take(16))) },
                    label = { Text("sceUserService Name", style = MonoTabularStyle, fontSize = 10.sp) },
                    singleLine = true,
                    textStyle = MonoTabularStyle.copy(color = PureWhite, fontSize = 12.sp),
                    colors = OutlinedTextFieldDefaults.colors(
                        focusedBorderColor = PureWhite,
                        unfocusedBorderColor = HairlineStrong,
                        focusedLabelColor = PureWhite,
                        unfocusedLabelColor = TextMuted,
                        cursorColor = PureWhite
                    ),
                    shape = RoundedCornerShape(RadiusBadge),
                    modifier = Modifier.fillMaxWidth()
                )
            }

            // Reset Defaults button
            Box(
                modifier = Modifier
                    .fillMaxWidth()
                    .background(VoidBlack)
                    .border(1.dp, HairlineStrong, RoundedCornerShape(RadiusControl))
                    .clickable {
                        onUpdateSettings(EmulatorSettings())
                        notice = "DEFAULTS RESTORED"
                    }
                    .padding(vertical = 10.dp),
                contentAlignment = Alignment.Center
            ) {
                Text(
                    text = "RESET ALL SETTINGS TO DEFAULTS",
                    style = MonoTabularStyle,
                    color = OffWhite,
                    fontSize = 9.5.sp,
                    letterSpacing = 1.sp,
                    fontWeight = FontWeight.Bold
                )
            }

            // 06 ABOUT GUNTHER card featuring Project Valkyrie emblem
            HardwareSection("06", "ABOUT GUNTHER") {
                Row(
                    modifier = Modifier.fillMaxWidth(),
                    verticalAlignment = Alignment.CenterVertically,
                    horizontalArrangement = Arrangement.spacedBy(12.dp)
                ) {
                    Box(
                        modifier = Modifier
                            .size(80.dp)
                            .background(VoidBlack)
                            .border(1.dp, HairlineStrong),
                        contentAlignment = Alignment.Center
                    ) {
                        CornerRegistrationTicks(color = HairlineStrong, armDp = 5f, strokeDp = 1f)
                        ValkyrieEmblem(state = ValkyrieState.NOMINAL, size = 70.dp)
                    }
                    Column(modifier = Modifier.weight(1f), verticalArrangement = Arrangement.spacedBy(3.dp)) {
                        Text("GUNTHER v7.3.0", color = PureWhite, fontSize = 14.sp, fontWeight = FontWeight.Black, letterSpacing = 1.sp)
                        Text(
                            text = "PROJECT VALKYRIE — clean-room C++20 Orbis OS engine with Tier-1 AArch64 JIT, GCN 1.1 → SPIR-V 1.3 Vulkan pipeline, OrbisArena, BCn/ATRAC9, and ${if (caps.hleSymbols > 0) "${caps.hleSymbols} HLE symbols" else "30+ HLE modules"}.",
                            color = TextMuted,
                            fontSize = 10.sp,
                            lineHeight = 14.sp
                        )
                    }
                }
                Box(
                    modifier = Modifier
                        .fillMaxWidth()
                        .background(PureWhite)
                        .clickable {
                            try {
                                val intent = Intent(Intent.ACTION_VIEW, Uri.parse("https://github.com/simpmix/Gunther"))
                                context.startActivity(intent)
                            } catch (_: Exception) {
                            }
                        }
                        .padding(vertical = 8.dp),
                    contentAlignment = Alignment.Center
                ) {
                    Text(
                        text = "GITHUB.COM/SIMPMIX/GUNTHER ▸",
                        style = MonoTabularStyle,
                        color = VoidBlack,
                        fontSize = 9.5.sp,
                        fontWeight = FontWeight.Black,
                        letterSpacing = 0.8.sp
                    )
                }
            }

            Spacer(Modifier.height(24.dp))
        }
    }
}

@Composable
private fun HardwareSection(
    index: String,
    title: String,
    content: @Composable ColumnScope.() -> Unit
) {
    Column(
        modifier = Modifier
            .fillMaxWidth()
            .background(SurfaceCard)
            .border(1.dp, HairlineStrong, RoundedCornerShape(RadiusControl))
    ) {
        Row(
            modifier = Modifier
                .fillMaxWidth()
                .background(VoidBlack)
                .padding(horizontal = 10.dp, vertical = 6.dp),
            horizontalArrangement = Arrangement.spacedBy(8.dp),
            verticalAlignment = Alignment.CenterVertically
        ) {
            Box(
                modifier = Modifier
                    .background(PureWhite)
                    .padding(horizontal = 4.dp, vertical = 1.dp)
            ) {
                Text(index, style = MonoTabularStyle, color = VoidBlack, fontSize = 8.sp, fontWeight = FontWeight.Black)
            }
            Text(title, style = MonoTabularStyle, color = OffWhite, fontSize = 9.5.sp, letterSpacing = 1.4.sp, fontWeight = FontWeight.Bold)
        }
        Box(Modifier.fillMaxWidth().height(1.dp).background(Hairline))
        Column(
            modifier = Modifier.padding(12.dp),
            verticalArrangement = Arrangement.spacedBy(8.dp)
        ) {
            content()
        }
    }
}

@Composable
private fun MonoSegment(
    label: String,
    selected: Boolean,
    modifier: Modifier = Modifier,
    onClick: () -> Unit
) {
    Box(
        modifier = modifier
            .background(if (selected) PureWhite else VoidBlack)
            .border(1.dp, if (selected) PureWhite else HairlineStrong, RoundedCornerShape(RadiusBadge))
            .clickable { onClick() }
            .padding(vertical = 7.dp),
        contentAlignment = Alignment.Center
    ) {
        Text(
            text = label,
            style = MonoTabularStyle,
            color = if (selected) VoidBlack else OffWhite,
            fontSize = 9.5.sp,
            fontWeight = FontWeight.Bold
        )
    }
}

@Composable
private fun SettingToggleRow(label: String, checked: Boolean, onCheckedChange: (Boolean) -> Unit) {
    Row(
        modifier = Modifier.fillMaxWidth(),
        verticalAlignment = Alignment.CenterVertically,
        horizontalArrangement = Arrangement.SpaceBetween
    ) {
        Text(text = label, color = TextPrimary, fontSize = 12.sp)
        Switch(
            checked = checked,
            onCheckedChange = onCheckedChange,
            colors = SwitchDefaults.colors(
                checkedThumbColor = VoidBlack,
                checkedTrackColor = PureWhite,
                uncheckedThumbColor = OffWhite,
                uncheckedTrackColor = SurfaceElevated,
                uncheckedBorderColor = HairlineStrong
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
