package com.gunther.ps4emu.ui.screens

import android.content.Intent
import android.net.Uri
import android.view.InputDevice
import androidx.compose.animation.animateColorAsState
import androidx.compose.animation.core.animateFloatAsState
import androidx.compose.animation.core.tween
import androidx.compose.foundation.background
import androidx.compose.foundation.border
import androidx.compose.foundation.clickable
import androidx.compose.foundation.interaction.MutableInteractionSource
import androidx.compose.foundation.interaction.collectIsPressedAsState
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
import androidx.compose.ui.graphics.Color
import androidx.compose.ui.graphics.RectangleShape
import androidx.compose.ui.graphics.graphicsLayer
import androidx.compose.ui.hapticfeedback.HapticFeedbackType
import androidx.compose.ui.platform.LocalContext
import androidx.compose.ui.platform.LocalHapticFeedback
import androidx.compose.ui.text.font.FontWeight
import androidx.compose.ui.text.style.TextOverflow
import androidx.compose.ui.unit.dp
import androidx.compose.ui.unit.sp
import com.gunther.ps4emu.native.EmulatorBridge
import com.gunther.ps4emu.native.EmulatorSettings
import com.gunther.ps4emu.native.PreloadStatus
import com.gunther.ps4emu.native.ValkyrieCaps
import com.gunther.ps4emu.platform.ThermalDecision
import com.gunther.ps4emu.platform.ThermalGovernor
import com.gunther.ps4emu.ui.audio.LocalStartupOrchestra
import com.gunther.ps4emu.ui.audio.LocalUiSfx
import com.gunther.ps4emu.ui.audio.SfxType
import com.gunther.ps4emu.ui.components.EditorialCheckerRibbon
import com.gunther.ps4emu.ui.components.ShaderPreloadCard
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
    preloadStatus: PreloadStatus = PreloadStatus(),
    thermalScale: Float,
    thermalDecision: ThermalDecision = ThermalDecision(resScale = thermalScale),
    connectedGamepadNames: List<String>,
    onRewarmShaders: () -> Unit = {},
    onUpdateSettings: (EmulatorSettings) -> Unit
) {
    val palette = P
    val vkInfo = remember { EmulatorBridge.nativeGetVulkanInfo() }
    val archInfo = remember { EmulatorBridge.nativeGetArchInfo() }
    val context = LocalContext.current
    val haptics = LocalHapticFeedback.current
    val sfx = LocalUiSfx.current
    val orchestra = LocalStartupOrchestra.current
    val orchestraPlaying = orchestra?.isPlaying?.collectAsState()?.value ?: false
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

    fun playToggle(next: Boolean) {
        sfx?.play(if (next) SfxType.TOGGLE_ON else SfxType.TOGGLE_OFF)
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
            // Calm editorial masthead
            Row(
                modifier = Modifier.fillMaxWidth(),
                horizontalArrangement = Arrangement.SpaceBetween,
                verticalAlignment = Alignment.CenterVertically
            ) {
                Column(verticalArrangement = Arrangement.spacedBy(4.dp)) {
                    Text(
                        text = "04  ·  HARDWARE DECK",
                        style = MonoTabularStyle,
                        color = palette.magenta,
                        fontSize = 8.2.sp,
                        fontWeight = FontWeight.Bold,
                        letterSpacing = 1.3.sp
                    )
                    PersonaTitlePlate(
                        text = "SYSTEM",
                        fontSize = 21.sp,
                        accentIndex = 3
                    )
                }
                if (notice != null) {
                    StarburstBadge(
                        text = notice ?: "",
                        backgroundColor = palette.yellow,
                        textColor = palette.inkDark,
                        rotationDeg = -3f
                    )
                }
            }

            PersonaSlashDivider(height = 2.dp, stripeColor = palette.magenta, baseColor = palette.border)

            // Sleek Valkyrie status banner
            Row(
                modifier = Modifier
                    .fillMaxWidth()
                    .background(palette.surfaceElevated)
                    .border(1.dp, palette.border),
                verticalAlignment = Alignment.CenterVertically
            ) {
                Box(Modifier.width(3.dp).height(50.dp).background(palette.primary))
                Row(
                    modifier = Modifier
                        .fillMaxWidth()
                        .padding(horizontal = 12.dp, vertical = 9.dp),
                    horizontalArrangement = Arrangement.SpaceBetween,
                    verticalAlignment = Alignment.CenterVertically
                ) {
                    Column(modifier = Modifier.weight(1f)) {
                        Text(
                            "VALKYRIE 7.3  ·  ACTIVE",
                            style = MonoTabularStyle,
                            color = palette.textDim,
                            fontSize = 7.4.sp,
                            fontWeight = FontWeight.Bold,
                            letterSpacing = 0.9.sp
                        )
                        Text(
                            text = archInfo.lineSequence().firstOrNull().orEmpty(),
                            style = MonoTabularStyle,
                            color = palette.ink,
                            fontSize = 9.6.sp,
                            fontWeight = FontWeight.Bold
                        )
                    }
                    Box(
                        modifier = Modifier
                            .clip(SlantRectShape(3.dp))
                            .background(palette.primary)
                            .padding(horizontal = 8.dp, vertical = 3.dp)
                    ) {
                        Text(
                            text = if (caps.jitNative) "JIT+VK" else "IR+VK",
                            style = MonoTabularStyle,
                            color = palette.onPrimary,
                            fontSize = 7.8.sp,
                            fontWeight = FontWeight.Black
                        )
                    }
                }
            }

            // 00 // LIVE THEME PALETTE SWITCHER (5 haute-couture presets)
            HardwareSection("00", "THEME PALETTE", palette.primary) {
                EditorialCheckerRibbon(
                    height = 4.dp,
                    primaryColor = palette.primary,
                    accentColor = palette.yellow
                )
                Text(
                    text = "LIVE PALETTE — SMOOTH CROSS-FADE, AUTO-SAVED",
                    style = MonoTabularStyle,
                    color = palette.textDim,
                    fontSize = 7.8.sp,
                    fontWeight = FontWeight.SemiBold,
                    letterSpacing = 0.7.sp
                )
                val themeRows = remember { PersonaThemePreset.entries.chunked(3) }
                Column(verticalArrangement = Arrangement.spacedBy(8.dp)) {
                    themeRows.forEach { rowPresets ->
                        Row(
                            modifier = Modifier.fillMaxWidth(),
                            horizontalArrangement = Arrangement.spacedBy(8.dp)
                        ) {
                            rowPresets.forEach { preset ->
                                val preview = personaPaletteFor(preset.id)
                                val selected = settings.personaTheme == preset.id
                                val interaction = remember { MutableInteractionSource() }
                                val pressed by interaction.collectIsPressedAsState()
                                val scale by animateFloatAsState(
                                    targetValue = if (pressed) 0.95f else 1f,
                                    animationSpec = MotionTokens.detentSpring(),
                                    label = "thm_scale_${preset.id}"
                                )
                                val bdr by animateColorAsState(
                                    targetValue = if (selected) preview.primary else preview.border,
                                    animationSpec = tween(MotionTokens.FAST_MS),
                                    label = "thm_bdr_${preset.id}"
                                )
                                Column(
                                    modifier = Modifier
                                        .weight(1f)
                                        .graphicsLayer { scaleX = scale; scaleY = scale }
                                        .background(preview.bg)
                                        .border(width = if (selected) 1.5.dp else 1.dp, color = bdr)
                                        .clickable(interactionSource = interaction, indication = null) {
                                            if (settings.hapticsEnabled) haptics.performHapticFeedback(HapticFeedbackType.TextHandleMove)
                                            sfx?.play(SfxType.THEME)
                                            onUpdateSettings(settings.copy(personaTheme = preset.id))
                                            notice = preset.displayName
                                        }
                                        .padding(9.dp),
                                    verticalArrangement = Arrangement.spacedBy(6.dp),
                                    horizontalAlignment = Alignment.CenterHorizontally
                                ) {
                                    Row(
                                        modifier = Modifier.fillMaxWidth().height(8.dp),
                                        horizontalArrangement = Arrangement.spacedBy(2.dp)
                                    ) {
                                        Box(Modifier.weight(1.4f).fillMaxHeight().clip(SlantRectShape(2.dp)).background(preview.primary))
                                        Box(Modifier.weight(1f).fillMaxHeight().clip(SlantRectShape(2.dp)).background(preview.cyan))
                                        Box(Modifier.weight(1f).fillMaxHeight().clip(SlantRectShape(2.dp)).background(preview.yellow))
                                    }
                                    Text(
                                        text = preset.displayName,
                                        style = MonoTabularStyle,
                                        color = if (selected) preview.ink else preview.textMuted,
                                        fontSize = 8.4.sp,
                                        fontWeight = FontWeight.Black,
                                        letterSpacing = 0.5.sp,
                                        maxLines = 1
                                    )
                                    Text(
                                        text = if (selected) "${preset.code}  ·  ON" else "${preset.code}  ·  ${preset.tagline.substringBefore(' ')}",
                                        style = MonoTabularStyle,
                                        color = if (selected) preview.primaryBright else preview.textDim,
                                        fontSize = 7.1.sp,
                                        fontWeight = FontWeight.Bold,
                                        maxLines = 1
                                    )
                                }
                            }
                        }
                    }
                }
                SettingToggleRow("Ambient Glyphs & Speed-Lines", settings.ambientMotionEnabled, palette.primary) {
                    playToggle(it)
                    onUpdateSettings(settings.copy(ambientMotionEnabled = it))
                    notice = if (it) "MOTION ON" else "CALM MODE"
                }
            }

            // One-tap performance presets
            Row(horizontalArrangement = Arrangement.spacedBy(6.dp), modifier = Modifier.fillMaxWidth()) {
                PersonaTabChip("BATTERY 30Hz", settings.targetFps == 30 && settings.renderWidth == 320, Modifier.weight(1f), activeColor = palette.cyan) {
                    sfx?.play(SfxType.TAP)
                    onUpdateSettings(settings.copy(renderWidth = 320, renderHeight = 180, targetFps = 30, speedMultiplier = 1f, decodeCacheEnabled = true))
                    notice = "BATTERY"
                }
                PersonaTabChip("BALANCED 60Hz", settings.targetFps == 60 && settings.renderWidth == 480 && settings.speedMultiplier == 1f, Modifier.weight(1f), activeColor = palette.primary) {
                    sfx?.play(SfxType.TAP)
                    onUpdateSettings(settings.copy(renderWidth = 480, renderHeight = 270, targetFps = 60, speedMultiplier = 1f, decodeCacheEnabled = true))
                    notice = "BALANCED"
                }
                PersonaTabChip("MAX TURBO", settings.speedMultiplier == 0f, Modifier.weight(1f), activeColor = palette.yellow) {
                    sfx?.play(SfxType.TAP)
                    onUpdateSettings(settings.copy(renderWidth = 320, renderHeight = 180, targetFps = 60, speedMultiplier = 0f, decodeCacheEnabled = true, filterLinear = false))
                    notice = "TURBO"
                }
            }

            HardwareSection("01", "DISPLAY & ORIENTATION", palette.cyan) {
                Text("INTERNAL RESOLUTION (UP TO 1080p HD)", style = MonoTabularStyle, color = palette.textMuted, fontSize = 7.8.sp, fontWeight = FontWeight.Bold, letterSpacing = 0.7.sp)
                Row(horizontalArrangement = Arrangement.spacedBy(4.dp), modifier = Modifier.fillMaxWidth()) {
                    listOf(
                        Triple("320p", 320, 180),
                        Triple("480p", 480, 270),
                        Triple("540p", 960, 540),
                        Triple("720p", 1280, 720),
                        Triple("1080p", 1920, 1080)
                    ).forEach { (lbl, w, h) ->
                        MonoSegment(lbl, settings.renderWidth == w, palette.cyan, Modifier.weight(1f)) {
                            sfx?.play(SfxType.TAP)
                            onUpdateSettings(settings.copy(renderWidth = w, renderHeight = h))
                        }
                    }
                }
                Text("SMART GAME ORIENTATION", style = MonoTabularStyle, color = palette.textMuted, fontSize = 7.8.sp, fontWeight = FontWeight.Bold, letterSpacing = 0.7.sp)
                Row(horizontalArrangement = Arrangement.spacedBy(4.dp), modifier = Modifier.fillMaxWidth()) {
                    listOf(0 to "AUTO HORIZ", 1 to "PORTRAIT", 2 to "SYSTEM").forEach { (mode, lbl) ->
                        MonoSegment(lbl, settings.orientationMode == mode, palette.yellow, Modifier.weight(1f)) {
                            sfx?.play(SfxType.TAP)
                            onUpdateSettings(settings.copy(orientationMode = mode))
                        }
                    }
                }
                Text("TARGET FRAME RATE", style = MonoTabularStyle, color = palette.textMuted, fontSize = 7.8.sp, fontWeight = FontWeight.Bold, letterSpacing = 0.7.sp)
                Row(horizontalArrangement = Arrangement.spacedBy(5.dp), modifier = Modifier.fillMaxWidth()) {
                    listOf(30, 60).forEach { fps ->
                        MonoSegment("$fps FPS", settings.targetFps == fps, palette.primary, Modifier.weight(1f)) {
                            sfx?.play(SfxType.TAP)
                            onUpdateSettings(settings.copy(targetFps = fps))
                        }
                    }
                }
                Text("PLAYBACK SPEED", style = MonoTabularStyle, color = palette.textMuted, fontSize = 7.8.sp, fontWeight = FontWeight.Bold, letterSpacing = 0.7.sp)
                Row(horizontalArrangement = Arrangement.spacedBy(5.dp), modifier = Modifier.fillMaxWidth()) {
                    listOf(0.5f to "0.5x", 1.0f to "1x", 2.0f to "2x", 0.0f to "MAX").forEach { (spd, lbl) ->
                        MonoSegment(lbl, settings.speedMultiplier == spd, palette.yellow, Modifier.weight(1f)) {
                            sfx?.play(SfxType.TAP)
                            onUpdateSettings(settings.copy(speedMultiplier = spd))
                        }
                    }
                }
                Text("VULKAN RESOLUTION SCALE", style = MonoTabularStyle, color = palette.textMuted, fontSize = 7.8.sp, fontWeight = FontWeight.Bold, letterSpacing = 0.7.sp)
                Row(horizontalArrangement = Arrangement.spacedBy(4.dp), modifier = Modifier.fillMaxWidth()) {
                    listOf(0.5f to "0.50x", 0.75f to "0.75x", 1.0f to "1.00x", 1.25f to "1.25x").forEach { (sc, lbl) ->
                        MonoSegment(lbl, kotlin.math.abs(settings.resolutionScale - sc) < 0.02f, palette.magenta, Modifier.weight(1f)) {
                            sfx?.play(SfxType.TAP)
                            onUpdateSettings(settings.copy(resolutionScale = sc))
                        }
                    }
                }
                Text("VULKAN SCALING FILTER", style = MonoTabularStyle, color = palette.textMuted, fontSize = 7.8.sp, fontWeight = FontWeight.Bold, letterSpacing = 0.7.sp)
                Row(horizontalArrangement = Arrangement.spacedBy(5.dp), modifier = Modifier.fillMaxWidth()) {
                    MonoSegment("LINEAR", settings.filterLinear, palette.cyan, Modifier.weight(1f)) {
                        sfx?.play(SfxType.TAP)
                        onUpdateSettings(settings.copy(filterLinear = true))
                    }
                    MonoSegment("NEAREST", !settings.filterLinear, palette.cyan, Modifier.weight(1f)) {
                        sfx?.play(SfxType.TAP)
                        onUpdateSettings(settings.copy(filterLinear = false))
                    }
                }
                SettingToggleRow("CRT Micro-Scanlines", settings.crtScanlines, palette.cyan) {
                    playToggle(it)
                    onUpdateSettings(settings.copy(crtScanlines = it))
                }
                SettingToggleRow("Compact Corner FPS Pill", settings.compactHud, palette.cyan) {
                    playToggle(it)
                    onUpdateSettings(settings.copy(compactHud = it))
                }
                Box(
                    modifier = Modifier
                        .fillMaxWidth()
                        .background(palette.inkDark)
                        .border(1.dp, palette.border)
                        .padding(horizontal = 10.dp, vertical = 7.dp)
                ) {
                    Column(verticalArrangement = Arrangement.spacedBy(3.dp)) {
                        Text(vkInfo, style = MonoTabularStyle, color = palette.cyan, fontSize = 8.4.sp, fontWeight = FontWeight.Bold)
                        Text(archInfo, style = MonoTabularStyle, color = palette.textDim, fontSize = 8.sp, lineHeight = 12.sp)
                    }
                }
            }

            HardwareSection("02", "AUDIO // AAUDIO 48 KHZ", palette.yellow) {
                SettingToggleRow("Enable AudioOut Sink", settings.audioEnabled, palette.yellow) {
                    playToggle(it)
                    onUpdateSettings(settings.copy(audioEnabled = it))
                }
                SettingToggleRow("UI Sound Effects (SFX)", settings.uiSfxEnabled, palette.yellow) { next ->
                    // Preview the chime when turning SFX on; soft descending tick just before muting.
                    if (next) sfx?.play(SfxType.TOGGLE_ON, forceWhenEnabledCheck = true)
                    else sfx?.play(SfxType.TOGGLE_OFF)
                    onUpdateSettings(settings.copy(uiSfxEnabled = next))
                    notice = if (next) "SFX ON" else "SFX OFF"
                }
                Row(
                    modifier = Modifier.fillMaxWidth(),
                    verticalAlignment = Alignment.CenterVertically,
                    horizontalArrangement = Arrangement.spacedBy(8.dp)
                ) {
                    Column(modifier = Modifier.weight(1f)) {
                        SettingToggleRow("Boot Orchestra Theme", settings.bootChimeEnabled, palette.yellow) { next ->
                            playToggle(next)
                            if (!next) orchestra?.fadeOutAndStop()
                            onUpdateSettings(settings.copy(bootChimeEnabled = next))
                            notice = if (next) "CHIME ON" else "CHIME OFF"
                        }
                    }
                    PersonaActionButton(
                        label = if (orchestraPlaying) "STOP ◼" else "PREVIEW",
                        backgroundColor = if (orchestraPlaying) palette.yellow else palette.surfaceElevated,
                        contentColor = if (orchestraPlaying) palette.onAccent(palette.yellow) else palette.yellow,
                        borderColor = palette.yellow.copy(alpha = 0.65f),
                        verticalPadding = 6.dp,
                        onClick = {
                            if (orchestraPlaying) {
                                orchestra?.fadeOutAndStop()
                                notice = "FADE OUT"
                            } else {
                                sfx?.play(SfxType.TAP)
                                orchestra?.play(context, enabled = true, forcePreview = true)
                                notice = "ORCHESTRA"
                            }
                        }
                    )
                }
                Row(modifier = Modifier.fillMaxWidth(), horizontalArrangement = Arrangement.SpaceBetween) {
                    Text("MASTER VOLUME", style = MonoTabularStyle, color = palette.textMuted, fontSize = 8.sp, fontWeight = FontWeight.Bold)
                    Text("${(settings.masterVolume * 100).toInt()}%", style = MonoTabularStyle, color = palette.yellow, fontSize = 9.sp, fontWeight = FontWeight.Bold)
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
                        .border(1.dp, if (connectedGamepadNames.isNotEmpty()) palette.yellow else palette.border)
                        .padding(horizontal = 9.dp, vertical = 6.dp),
                    horizontalArrangement = Arrangement.SpaceBetween,
                    verticalAlignment = Alignment.CenterVertically
                ) {
                    Text(
                        text = if (connectedGamepadNames.isEmpty()) "NO BT/USB GAMEPAD DETECTED"
                        else "CONNECTED: ${connectedGamepadNames.joinToString(", ")}",
                        style = MonoTabularStyle,
                        color = if (connectedGamepadNames.isEmpty()) palette.textDim else palette.inkDark,
                        fontSize = 8.3.sp,
                        fontWeight = FontWeight.Bold
                    )
                    Text(
                        text = "×${connectedGamepadNames.size}",
                        style = MonoTabularStyle,
                        color = if (connectedGamepadNames.isEmpty()) palette.magenta else palette.inkDark,
                        fontSize = 8.8.sp,
                        fontWeight = FontWeight.Black
                    )
                }
                SettingToggleRow("On-Screen Touch Overlay", settings.showTouchControls, palette.magenta) {
                    playToggle(it)
                    onUpdateSettings(settings.copy(showTouchControls = it))
                }
                SettingToggleRow("6-Axis Gyro / Motion (scePad)", settings.motionEnabled, palette.magenta) {
                    playToggle(it)
                    onUpdateSettings(settings.copy(motionEnabled = it))
                }
                SettingToggleRow("Haptic Feedback", settings.hapticsEnabled, palette.magenta) {
                    playToggle(it)
                    onUpdateSettings(settings.copy(hapticsEnabled = it))
                }
                Row(modifier = Modifier.fillMaxWidth(), horizontalArrangement = Arrangement.SpaceBetween) {
                    Text("OVERLAY OPACITY", style = MonoTabularStyle, color = palette.textMuted, fontSize = 8.sp, fontWeight = FontWeight.Bold)
                    Text("${(settings.touchOpacity * 100).toInt()}%", style = MonoTabularStyle, color = palette.magenta, fontSize = 9.sp, fontWeight = FontWeight.Bold)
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
                    backgroundColor = palette.surfaceElevated,
                    contentColor = palette.magenta,
                    borderColor = palette.magenta.copy(alpha = 0.55f),
                    modifier = Modifier.fillMaxWidth(),
                    verticalPadding = 8.dp,
                    onClick = {
                        sfx?.play(SfxType.TAP)
                        haptics.performHapticFeedback(HapticFeedbackType.LongPress)
                        notice = "PULSE"
                    }
                )
            }

            HardwareSection("04", "VALKYRIE ENGINE & STABILITY", palette.primary) {
                SettingToggleRow("Tier-1 AArch64 Hot-Loop JIT", settings.jitEnabled, palette.magenta) {
                    playToggle(it)
                    onUpdateSettings(settings.copy(jitEnabled = it))
                    notice = if (it) "JIT ON" else "IR ONLY"
                }
                SettingToggleRow("Pre-Decode Super-Cache (8K)", settings.decodeCacheEnabled, palette.cyan) {
                    playToggle(it)
                    onUpdateSettings(settings.copy(decodeCacheEnabled = it))
                }
                SettingToggleRow("Adaptive Thermal Governor (ADPF)", settings.thermalGovernorEnabled, palette.yellow) {
                    playToggle(it)
                    onUpdateSettings(settings.copy(thermalGovernorEnabled = it))
                }
                ThermalSweetSpotCard(
                    decision = thermalDecision,
                    effectiveScale = thermalScale,
                    sweetSpotMode = settings.thermalSweetSpotMode,
                    lowHeatPacing = settings.lowHeatPacing,
                    governorEnabled = settings.thermalGovernorEnabled,
                    onModeSelect = { mode ->
                        sfx?.play(SfxType.TAP)
                        onUpdateSettings(settings.copy(thermalSweetSpotMode = mode))
                        notice = ThermalGovernor.sweetSpotModeLabel(mode)
                    },
                    onLowHeatPacingChange = { next ->
                        playToggle(next)
                        onUpdateSettings(settings.copy(lowHeatPacing = next))
                        notice = if (next) "LOW-HEAT ON" else "BURST TAIL"
                    }
                )
                if (settings.thermalGovernorEnabled) {
                    Text("GOVERNOR PROFILE (NOW ${"%.2fx".format(thermalScale)})", style = MonoTabularStyle, color = palette.textMuted, fontSize = 8.sp, fontWeight = FontWeight.Bold)
                    Row(horizontalArrangement = Arrangement.spacedBy(5.dp), modifier = Modifier.fillMaxWidth()) {
                        MonoSegment("BALANCED", !settings.thermalAggressive, palette.cyan, Modifier.weight(1f)) {
                            sfx?.play(SfxType.TAP)
                            onUpdateSettings(settings.copy(thermalAggressive = false))
                        }
                        MonoSegment("AGGRESSIVE", settings.thermalAggressive, palette.danger, Modifier.weight(1f)) {
                            sfx?.play(SfxType.TAP)
                            onUpdateSettings(settings.copy(thermalAggressive = true))
                        }
                    }
                }
                SettingToggleRow("Time-Travel Rewind Buffer", settings.rewindEnabled, palette.cyan) {
                    playToggle(it)
                    onUpdateSettings(settings.copy(rewindEnabled = it))
                }
                if (settings.rewindEnabled) {
                    Text("CAPTURE INTERVAL", style = MonoTabularStyle, color = palette.textMuted, fontSize = 7.8.sp, fontWeight = FontWeight.Bold)
                    Row(horizontalArrangement = Arrangement.spacedBy(5.dp), modifier = Modifier.fillMaxWidth()) {
                        listOf(600 to "0.6s", 1200 to "1.2s", 2500 to "2.5s").forEach { (ms, lbl) ->
                            MonoSegment(lbl, settings.rewindIntervalMs == ms, palette.yellow, Modifier.weight(1f)) {
                                sfx?.play(SfxType.TAP)
                                onUpdateSettings(settings.copy(rewindIntervalMs = ms))
                            }
                        }
                    }
                }
                SettingToggleRow("Auto-Save State on Exit", settings.autoSaveOnExit, palette.primary) {
                    playToggle(it)
                    onUpdateSettings(settings.copy(autoSaveOnExit = it))
                }
                SettingToggleRow("Runaway Spin Watchdog", settings.watchdogEnabled, palette.primary) {
                    playToggle(it)
                    onUpdateSettings(settings.copy(watchdogEnabled = it))
                }
                Box(
                    modifier = Modifier
                        .fillMaxWidth()
                        .background(palette.inkDark)
                        .border(1.dp, palette.border)
                        .padding(horizontal = 10.dp, vertical = 7.dp)
                ) {
                    Column(verticalArrangement = Arrangement.spacedBy(2.dp)) {
                        Text(
                            text = "SHADERS: ${caps.vkShaderCache} MOD | PIPE: ${caps.vkPipelines}G/${caps.vkComputePipelines}C | OFFSCR: ${caps.vkOffscreenDraws}",
                            style = MonoTabularStyle,
                            color = palette.cyan,
                            fontSize = 8.sp,
                            fontWeight = FontWeight.Bold
                        )
                        Text(
                            text = "TEX CACHE: ${caps.vkTexDecoded} DEC / ${caps.vkTexCacheHits} HIT | BCn: ${caps.bcnNative} (${caps.vkVramKB} KiB)",
                            style = MonoTabularStyle,
                            color = palette.textDim,
                            fontSize = 7.8.sp
                        )
                        Text(
                            text = "PRE-WARMED: ${preloadStatus.texturesWarmed} TEX | ${preloadStatus.pipelinesWarmed} PIPE",
                            style = MonoTabularStyle,
                            color = palette.yellow,
                            fontSize = 7.6.sp,
                            fontWeight = FontWeight.SemiBold
                        )
                    }
                }
                HardwareTuningProfileCard(preload = preloadStatus)
                ShaderPreloadCard(
                    preload = preloadStatus,
                    onRewarm = {
                        sfx?.play(SfxType.TAP)
                        onRewarmShaders()
                        notice = "PRELOAD"
                    }
                )
                PersonaActionButton(
                    label = "CLEAR SHADER + PIPELINE CACHE",
                    backgroundColor = palette.surfaceElevated,
                    contentColor = palette.yellow,
                    borderColor = palette.yellow.copy(alpha = 0.55f),
                    modifier = Modifier.fillMaxWidth(),
                    verticalPadding = 8.dp,
                    onClick = {
                        sfx?.play(SfxType.BACK)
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
                    borderColor = palette.primaryBright.copy(alpha = 0.6f),
                    modifier = Modifier.fillMaxWidth(),
                    verticalPadding = 9.dp,
                    onClick = {
                        if (!benchRunning) {
                            sfx?.play(SfxType.TAP)
                            benchRunning = true
                            scope.launch {
                                benchOut = withContext(Dispatchers.IO) { EmulatorBridge.nativeRunQuickBenchmark() }
                                benchRunning = false
                                sfx?.play(SfxType.CONFIRM)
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
                            .border(1.dp, palette.border)
                            .padding(9.dp)
                    ) {
                        Text(benchOut, style = MonoTabularStyle, color = palette.cyan, fontSize = 8.8.sp, lineHeight = 13.5.sp)
                    }
                }
            }

            HardwareSection("05", "ORBIS USER PROFILE", palette.cyan) {
                OutlinedTextField(
                    value = settings.userName,
                    onValueChange = { onUpdateSettings(settings.copy(userName = it.take(16))) },
                    label = { Text("sceUserService Name", style = MonoTabularStyle, fontSize = 9.2.sp) },
                    singleLine = true,
                    textStyle = MonoTabularStyle.copy(color = palette.ink, fontSize = 11.5.sp, fontWeight = FontWeight.SemiBold),
                    colors = OutlinedTextFieldDefaults.colors(
                        focusedBorderColor = palette.cyan,
                        unfocusedBorderColor = palette.border,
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
                backgroundColor = palette.surface,
                contentColor = palette.danger,
                borderColor = palette.danger.copy(alpha = 0.55f),
                modifier = Modifier.fillMaxWidth(),
                verticalPadding = 10.dp,
                onClick = {
                    sfx?.play(SfxType.BACK)
                    onUpdateSettings(EmulatorSettings())
                    notice = "RESET"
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
                            .size(76.dp)
                            .background(palette.inkDark)
                            .border(1.dp, palette.border),
                        contentAlignment = Alignment.Center
                    ) {
                        CornerRegistrationTicks(color = palette.yellow.copy(alpha = 0.6f), armDp = 6f, strokeDp = 1.4f)
                        ValkyrieEmblem(state = ValkyrieState.NOMINAL, size = 66.dp)
                    }
                    Column(modifier = Modifier.weight(1f), verticalArrangement = Arrangement.spacedBy(3.dp)) {
                        Text("GUNTHER v7.3.0", color = palette.yellow, fontSize = 13.5.sp, fontWeight = FontWeight.Black, letterSpacing = 1.sp)
                        Text(
                            text = "PROJECT VALKYRIE — clean-room C++20 Orbis OS engine with Tier-1 AArch64 JIT, GCN 1.1 → SPIR-V 1.3 Vulkan pipeline, OrbisArena, BCn/ATRAC9, and ${if (caps.hleSymbols > 0) "${caps.hleSymbols} HLE symbols" else "30+ HLE modules"}.",
                            color = palette.textMuted,
                            fontSize = 9.8.sp,
                            lineHeight = 14.sp
                        )
                    }
                }
                PersonaActionButton(
                    label = "GITHUB.COM/SIMPMIX/GUNTHER ▸",
                    backgroundColor = palette.surfaceElevated,
                    contentColor = palette.yellow,
                    borderColor = palette.yellow.copy(alpha = 0.55f),
                    modifier = Modifier.fillMaxWidth(),
                    verticalPadding = 8.dp,
                    onClick = {
                        sfx?.play(SfxType.TAP)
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
private fun ThermalSweetSpotCard(
    decision: ThermalDecision,
    effectiveScale: Float,
    sweetSpotMode: Int,
    lowHeatPacing: Boolean,
    governorEnabled: Boolean,
    onModeSelect: (Int) -> Unit,
    onLowHeatPacingChange: (Boolean) -> Unit
) {
    val palette = P
    val stageAccent = when (decision.label.uppercase()) {
        "THERMAL SAVE" -> palette.danger
        "COOL GUARD" -> palette.yellow
        "SWEET SPOT" -> palette.primary
        else -> palette.cyan
    }
    val headroomFraction = (decision.headroomPct / 100f).coerceIn(0f, 1f)
    Column(
        modifier = Modifier
            .fillMaxWidth()
            .background(palette.inkDark)
            .border(1.dp, if (governorEnabled) stageAccent.copy(alpha = 0.55f) else palette.border)
            .padding(10.dp),
        verticalArrangement = Arrangement.spacedBy(8.dp)
    ) {
        Row(
            modifier = Modifier.fillMaxWidth(),
            horizontalArrangement = Arrangement.SpaceBetween,
            verticalAlignment = Alignment.CenterVertically
        ) {
            Text(
                text = "THERMAL SWEET SPOT",
                style = MonoTabularStyle,
                color = palette.ink,
                fontSize = 8.4.sp,
                fontWeight = FontWeight.Black,
                letterSpacing = 0.8.sp
            )
            Box(
                modifier = Modifier
                    .clip(SlantRectShape(2.5.dp))
                    .background(stageAccent)
                    .padding(horizontal = 7.dp, vertical = 2.dp)
            ) {
                Text(
                    text = decision.label,
                    style = MonoTabularStyle,
                    color = palette.onAccent(stageAccent),
                    fontSize = 7.4.sp,
                    fontWeight = FontWeight.Black,
                    letterSpacing = 0.6.sp
                )
            }
        }

        PersonaStatBar(
            fraction = headroomFraction,
            fillColor = stageAccent,
            height = 6.dp
        )

        Row(
            modifier = Modifier.fillMaxWidth(),
            horizontalArrangement = Arrangement.spacedBy(6.dp)
        ) {
            ThermalMetricCell("HEADROOM", "${decision.headroomPct}%", stageAccent, Modifier.weight(1f))
            ThermalMetricCell("CORE MODE", ThermalGovernor.coreModeLabel(decision.coreMode), palette.yellow, Modifier.weight(1.25f))
            ThermalMetricCell("SCALE", "%.2fx".format(effectiveScale), palette.cyan, Modifier.weight(0.95f))
        }

        Row(horizontalArrangement = Arrangement.spacedBy(5.dp), modifier = Modifier.fillMaxWidth()) {
            listOf(
                0 to "AUTO",
                1 to "MAX",
                2 to "COOL"
            ).forEach { (mode, lbl) ->
                val accent = when (mode) {
                    1 -> palette.danger
                    2 -> palette.cyan
                    else -> palette.primary
                }
                MonoSegment(lbl, sweetSpotMode == mode, accent, Modifier.weight(1f)) {
                    onModeSelect(mode)
                }
            }
        }

        SettingToggleRow("Low-Heat Frame Pacing", lowHeatPacing, palette.cyan, onLowHeatPacingChange)
    }
}

@Composable
private fun ThermalMetricCell(
    label: String,
    value: String,
    accent: Color,
    modifier: Modifier = Modifier
) {
    val palette = P
    Column(
        modifier = modifier
            .background(palette.surface.copy(alpha = 0.85f))
            .border(1.dp, palette.border)
            .padding(horizontal = 6.dp, vertical = 5.dp),
        horizontalAlignment = Alignment.CenterHorizontally,
        verticalArrangement = Arrangement.spacedBy(1.dp)
    ) {
        Text(
            text = label,
            style = MonoTabularStyle,
            color = palette.textDim,
            fontSize = 6.2.sp,
            fontWeight = FontWeight.Bold,
            letterSpacing = 0.5.sp,
            maxLines = 1
        )
        Text(
            text = value,
            style = MonoTabularStyle,
            color = accent,
            fontSize = 8.4.sp,
            fontWeight = FontWeight.Black,
            maxLines = 1
        )
    }
}

@Composable
private fun HardwareTuningProfileCard(
    preload: PreloadStatus
) {
    val palette = P
    val hasProfile = preload.socLabel.isNotBlank() || preload.gpuLabel.isNotBlank()
    val accent = when {
        preload.done && hasProfile -> palette.cyan
        preload.running -> palette.yellow
        else -> palette.magenta
    }
    val badgeText = when {
        preload.done && preload.sweetScale > 0f -> "CAP %.2fx".format(preload.sweetScale)
        preload.running -> preload.phase.uppercase()
        else -> "PENDING"
    }
    val cpuBwText = if (preload.cpuBwMBs > 1f) "%.0f".format(preload.cpuBwMBs) else "—"
    val crcText = if (preload.crcMBs > 1f) "%.0f".format(preload.crcMBs) else "—"
    val fpLabel = if (preload.fp16Mode) "FP16 2x" else "FP32"
    val bcnLabel = preload.bcnMode.ifBlank { "BCn" }
    val anisoLabel = if (preload.aniso > 0f) "%.0fx ANISO".format(preload.aniso) else "ANISO —"
    val jitLabel = if (preload.jitCap > 0) "JIT ${preload.jitCap}/SL" else "JIT —"

    Column(
        modifier = Modifier
            .fillMaxWidth()
            .background(palette.inkDark)
            .border(1.dp, if (hasProfile) accent.copy(alpha = 0.55f) else palette.border)
            .padding(10.dp),
        verticalArrangement = Arrangement.spacedBy(7.dp)
    ) {
        Row(
            modifier = Modifier.fillMaxWidth(),
            horizontalArrangement = Arrangement.SpaceBetween,
            verticalAlignment = Alignment.CenterVertically
        ) {
            Text(
                text = "HARDWARE TUNING PROFILE",
                style = MonoTabularStyle,
                color = palette.ink,
                fontSize = 8.4.sp,
                fontWeight = FontWeight.Black,
                letterSpacing = 0.8.sp
            )
            Box(
                modifier = Modifier
                    .clip(SlantRectShape(2.5.dp))
                    .background(accent)
                    .padding(horizontal = 7.dp, vertical = 2.dp)
            ) {
                Text(
                    text = badgeText,
                    style = MonoTabularStyle,
                    color = palette.onAccent(accent),
                    fontSize = 7.2.sp,
                    fontWeight = FontWeight.Black,
                    letterSpacing = 0.5.sp
                )
            }
        }

        Column(verticalArrangement = Arrangement.spacedBy(2.dp)) {
            Row(
                modifier = Modifier.fillMaxWidth(),
                horizontalArrangement = Arrangement.spacedBy(6.dp),
                verticalAlignment = Alignment.CenterVertically
            ) {
                Text(
                    text = "SoC",
                    style = MonoTabularStyle,
                    color = palette.textDim,
                    fontSize = 7.2.sp,
                    fontWeight = FontWeight.Bold,
                    modifier = Modifier.width(26.dp)
                )
                Text(
                    text = preload.socLabel.ifBlank { if (preload.done) "GENERIC ARM64" else "PROBING..." },
                    style = MonoTabularStyle,
                    color = palette.ink,
                    fontSize = 8.4.sp,
                    fontWeight = FontWeight.Bold,
                    maxLines = 1,
                    overflow = TextOverflow.Ellipsis,
                    modifier = Modifier.weight(1f)
                )
            }
            Row(
                modifier = Modifier.fillMaxWidth(),
                horizontalArrangement = Arrangement.spacedBy(6.dp),
                verticalAlignment = Alignment.CenterVertically
            ) {
                Text(
                    text = "GPU",
                    style = MonoTabularStyle,
                    color = palette.textDim,
                    fontSize = 7.2.sp,
                    fontWeight = FontWeight.Bold,
                    modifier = Modifier.width(26.dp)
                )
                Text(
                    text = preload.gpuLabel.ifBlank { if (preload.done) "VULKAN GPU" else "PROBING..." },
                    style = MonoTabularStyle,
                    color = palette.cyan,
                    fontSize = 8.4.sp,
                    fontWeight = FontWeight.Bold,
                    maxLines = 1,
                    overflow = TextOverflow.Ellipsis,
                    modifier = Modifier.weight(1f)
                )
            }
        }

        if (preload.tuneSummary.isNotBlank()) {
            Text(
                text = preload.tuneSummary,
                style = MonoTabularStyle,
                color = palette.yellow,
                fontSize = 7.6.sp,
                fontWeight = FontWeight.SemiBold,
                lineHeight = 11.5.sp,
                maxLines = 2,
                overflow = TextOverflow.Ellipsis
            )
        }

        Row(
            modifier = Modifier.fillMaxWidth(),
            horizontalArrangement = Arrangement.spacedBy(6.dp)
        ) {
            ThermalMetricCell("CPU MB/s", cpuBwText, palette.yellow, Modifier.weight(1f))
            ThermalMetricCell("CRC MB/s", crcText, palette.cyan, Modifier.weight(1f))
            ThermalMetricCell("TEX WARM", preload.texturesWarmed.toString(), palette.magenta, Modifier.weight(0.95f))
        }

        Row(
            modifier = Modifier.fillMaxWidth(),
            horizontalArrangement = Arrangement.spacedBy(5.dp)
        ) {
            TuningBadge(fpLabel, palette.cyan, Modifier.weight(0.9f))
            TuningBadge(bcnLabel, palette.magenta, Modifier.weight(1.1f))
            TuningBadge(anisoLabel, palette.yellow, Modifier.weight(1.1f))
            TuningBadge(jitLabel, palette.primary, Modifier.weight(0.95f))
        }
    }
}

@Composable
private fun TuningBadge(
    label: String,
    accent: Color,
    modifier: Modifier = Modifier
) {
    val palette = P
    val shape = SlantRectShape(2.5.dp)
    Box(
        modifier = modifier
            .clip(shape)
            .background(palette.surface)
            .border(1.dp, accent.copy(alpha = 0.55f), shape)
            .padding(horizontal = 4.dp, vertical = 3.dp),
        contentAlignment = Alignment.Center
    ) {
        Text(
            text = label,
            style = MonoTabularStyle,
            color = accent,
            fontSize = 6.8.sp,
            fontWeight = FontWeight.Black,
            letterSpacing = 0.35.sp,
            maxLines = 1,
            overflow = TextOverflow.Ellipsis
        )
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
            .background(palette.surface)
            .border(1.dp, palette.border)
    ) {
        PersonaRibbonHeader(
            index = index,
            title = title,
            accentColor = accent,
            modifier = Modifier.padding(start = 12.dp, end = 12.dp, top = 10.dp, bottom = 2.dp)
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
        fontSize = 8.2.sp,
        verticalPadding = 6.dp,
        horizontalPadding = 4.dp,
        slantDp = 3.dp,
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
    val thumbOn = palette.onAccent(accent)
    Row(
        modifier = Modifier.fillMaxWidth(),
        verticalAlignment = Alignment.CenterVertically,
        horizontalArrangement = Arrangement.SpaceBetween
    ) {
        Text(text = label, color = palette.ink, fontSize = 11.8.sp, fontWeight = FontWeight.Medium)
        Switch(
            checked = checked,
            onCheckedChange = onCheckedChange,
            colors = SwitchDefaults.colors(
                checkedThumbColor = thumbOn,
                checkedTrackColor = accent,
                checkedBorderColor = accent,
                uncheckedThumbColor = palette.textMuted,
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
