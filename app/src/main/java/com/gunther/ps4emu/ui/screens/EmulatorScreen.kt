package com.gunther.ps4emu.ui.screens

import android.app.Activity
import android.content.Intent
import android.content.pm.ActivityInfo
import android.graphics.Bitmap
import android.view.SurfaceHolder
import android.view.SurfaceView
import androidx.activity.compose.BackHandler
import androidx.compose.animation.AnimatedVisibility
import androidx.compose.animation.expandVertically
import androidx.compose.animation.fadeIn
import androidx.compose.animation.fadeOut
import androidx.compose.animation.shrinkVertically
import androidx.compose.foundation.Canvas
import androidx.compose.foundation.background
import androidx.compose.foundation.border
import androidx.compose.foundation.clickable
import androidx.compose.foundation.gestures.awaitEachGesture
import androidx.compose.foundation.gestures.awaitFirstDown
import androidx.compose.foundation.gestures.waitForUpOrCancellation
import androidx.compose.foundation.layout.*
import androidx.compose.foundation.rememberScrollState
import androidx.compose.foundation.shape.RoundedCornerShape
import androidx.compose.foundation.verticalScroll
import androidx.compose.material.icons.Icons
import androidx.compose.material.icons.automirrored.filled.ArrowBack
import androidx.compose.material.icons.filled.PlayArrow
import androidx.compose.material.icons.filled.Refresh
import androidx.compose.material3.Icon
import androidx.compose.material3.IconButton
import androidx.compose.material3.Text
import androidx.compose.runtime.*
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.draw.clip
import androidx.compose.ui.geometry.Offset
import androidx.compose.ui.graphics.Color
import androidx.compose.ui.hapticfeedback.HapticFeedbackType
import androidx.compose.ui.input.pointer.pointerInput
import androidx.compose.ui.platform.LocalClipboardManager
import androidx.compose.ui.platform.LocalContext
import androidx.compose.ui.platform.LocalHapticFeedback
import androidx.compose.ui.text.AnnotatedString
import androidx.compose.ui.text.font.FontFamily
import androidx.compose.ui.text.font.FontWeight
import androidx.compose.ui.text.style.TextOverflow
import androidx.compose.ui.unit.dp
import androidx.compose.ui.unit.sp
import androidx.compose.ui.viewinterop.AndroidView
import androidx.core.view.WindowCompat
import androidx.core.view.WindowInsetsCompat
import androidx.core.view.WindowInsetsControllerCompat
import com.gunther.ps4emu.native.EmulatorBridge
import com.gunther.ps4emu.native.EmulatorSettings
import com.gunther.ps4emu.native.ProfilerData
import com.gunther.ps4emu.native.SaveSlotInfo
import com.gunther.ps4emu.native.SettingsStore
import com.gunther.ps4emu.native.Telemetry
import com.gunther.ps4emu.native.ValkyrieCaps
import com.gunther.ps4emu.platform.ControllerManager
import com.gunther.ps4emu.ui.components.DualShockOverlay
import com.gunther.ps4emu.ui.components.SparklineChart
import com.gunther.ps4emu.ui.components.ValkyrieEmblem
import com.gunther.ps4emu.ui.components.ValkyrieReadouts
import com.gunther.ps4emu.ui.components.ValkyrieState
import com.gunther.ps4emu.ui.theme.*
import kotlinx.coroutines.Dispatchers
import kotlinx.coroutines.delay
import kotlinx.coroutines.launch
import kotlinx.coroutines.withContext
import java.io.File
import java.io.FileOutputStream

@Composable
fun EmulatorScreen(
    settings: EmulatorSettings,
    caps: ValkyrieCaps,
    effectiveResScale: Float,
    activeTitle: String,
    connectedGamepads: Int,
    errorBanner: String?,
    controllerManager: ControllerManager?,
    onBackToLibrary: () -> Unit,
    onUpdateSettings: (EmulatorSettings) -> Unit
) {
    var telemetry by remember { mutableStateOf(Telemetry()) }
    var profiler by remember { mutableStateOf(ProfilerData()) }
    var showDebugger by remember { mutableStateOf(false) }
    var showDrawer by remember { mutableStateOf(false) }
    var selectedSlot by remember { mutableIntStateOf(0) }
    var slots by remember(activeTitle) { mutableStateOf<List<SaveSlotInfo>>(emptyList()) }
    var showBootFlash by remember(activeTitle) { mutableStateOf(true) }
    var fastForwarding by remember { mutableStateOf(false) }
    var manualLandscape by remember { mutableStateOf<Boolean?>(null) }
    var hleTrace by remember { mutableStateOf("") }
    var logsText by remember { mutableStateOf("") }
    var paused by remember { mutableStateOf(false) }
    var statusPill by remember { mutableStateOf<String?>(null) }
    var exiting by remember { mutableStateOf(false) }
    val stickState = remember { intArrayOf(128, 128, 128, 128) }
    val scope = rememberCoroutineScope()
    val clipboard = LocalClipboardManager.current
    val haptics = LocalHapticFeedback.current

    val context = LocalContext.current
    val statePath = remember(activeTitle, selectedSlot) { SettingsStore.slotPath(context, activeTitle, selectedSlot) }
    val autoSavePath = remember(activeTitle) { SettingsStore.autoSavePath(context, activeTitle) }
    val thumbPath = remember(activeTitle) { SettingsStore.thumbPath(context, activeTitle) }

    fun refreshSlots() {
        slots = SettingsStore.listSaveSlots(context, activeTitle)
    }

    LaunchedEffect(activeTitle) {
        refreshSlots()
        delay(320)
        showBootFlash = false
    }

    suspend fun saveThumbnailQuietly() = withContext(Dispatchers.IO) {
        try {
            val packed = EmulatorBridge.nativeCaptureScreenshotArgb() ?: return@withContext
            if (packed.size < 3) return@withContext
            val w = packed[0]
            val h = packed[1]
            val expected = w.toLong() * h.toLong() + 2L
            if (w <= 0 || h <= 0 || expected > packed.size.toLong()) return@withContext
            val bmp = Bitmap.createBitmap(packed, 2, w, w, h, Bitmap.Config.ARGB_8888)
            FileOutputStream(thumbPath).use { out ->
                bmp.compress(Bitmap.CompressFormat.PNG, 90, out)
            }
            bmp.recycle()
        } catch (_: Exception) {
        }
    }

    fun exitBack() {
        if (exiting) return
        exiting = true
        scope.launch {
            if (fastForwarding) {
                EmulatorBridge.nativeSetSpeed(settings.speedMultiplier)
                fastForwarding = false
            }
            saveThumbnailQuietly()
            if (settings.autoSaveOnExit && activeTitle.isNotEmpty()) {
                withContext(Dispatchers.IO) { EmulatorBridge.nativeSaveState(autoSavePath) }
            }
            onBackToLibrary()
        }
    }

    BackHandler {
        if (showDrawer) showDrawer = false else exitBack()
    }

    // Smart vertical-to-horizontal orientation: menus stay portrait/natural,
    // launching a game automatically switches to sensor landscape (unless overridden).
    val targetOrientation = remember(settings.orientationMode, manualLandscape) {
        when {
            manualLandscape == true -> ActivityInfo.SCREEN_ORIENTATION_SENSOR_LANDSCAPE
            manualLandscape == false -> ActivityInfo.SCREEN_ORIENTATION_PORTRAIT
            settings.orientationMode == 0 -> ActivityInfo.SCREEN_ORIENTATION_SENSOR_LANDSCAPE
            settings.orientationMode == 1 -> ActivityInfo.SCREEN_ORIENTATION_PORTRAIT
            else -> ActivityInfo.SCREEN_ORIENTATION_UNSPECIFIED
        }
    }

    DisposableEffect(targetOrientation) {
        val activity = context as? Activity
        activity?.requestedOrientation = targetOrientation
        onDispose { }
    }

    DisposableEffect(Unit) {
        val activity = context as? Activity
        val window = activity?.window
        val controller = window?.let { WindowCompat.getInsetsController(it, it.decorView) }
        controller?.systemBarsBehavior = WindowInsetsControllerCompat.BEHAVIOR_SHOW_TRANSIENT_BARS_BY_SWIPE
        controller?.hide(WindowInsetsCompat.Type.systemBars())
        onDispose {
            EmulatorBridge.nativeSetSpeed(settings.speedMultiplier)
            controller?.show(WindowInsetsCompat.Type.systemBars())
            // Restore natural portrait/user orientation on returning to Deck
            activity?.requestedOrientation = ActivityInfo.SCREEN_ORIENTATION_UNSPECIFIED
        }
    }

    LaunchedEffect(statusPill) {
        if (statusPill != null) {
            delay(1700)
            statusPill = null
        }
    }

    LaunchedEffect(showDebugger, settings.hapticsEnabled) {
        var lastVibAt = 0L
        while (true) {
            val next = Telemetry.fromJson(EmulatorBridge.nativeGetTelemetryJson())
            telemetry = next
            paused = (next.state == 2)
            if (settings.hapticsEnabled && controllerManager != null && (next.vibL >= 8 || next.vibS >= 8)) {
                val now = android.os.SystemClock.elapsedRealtime()
                if (now - lastVibAt >= 120L) {
                    controllerManager.applyRumble(next.vibL, next.vibS, durationMs = 110L)
                    lastVibAt = now
                }
            }
            if (showDebugger) {
                profiler = ProfilerData.fromJson(EmulatorBridge.nativeGetProfilerJson())
                hleTrace = EmulatorBridge.nativeGetHleTraceText(8)
                logsText = EmulatorBridge.nativeGetLogsText(10)
            }
            delay(200)
        }
    }

    val lightBarColor = Color(
        red = telemetry.lbR.coerceIn(0, 255),
        green = telemetry.lbG.coerceIn(0, 255),
        blue = telemetry.lbB.coerceIn(0, 255)
    )

    val gradeLetter = when {
        telemetry.stability >= 95 -> "A+"
        telemetry.stability >= 85 -> "A"
        telemetry.stability >= 70 -> "B"
        telemetry.stability >= 50 -> "C"
        telemetry.stability >= 30 -> "D"
        else -> "F"
    }

    Box(
        modifier = Modifier
            .fillMaxSize()
            .background(VoidBlack)
    ) {
        // Vulkan 1.1+ / ANativeWindow display surface
        AndroidView(
            modifier = Modifier.fillMaxSize(),
            factory = { ctx ->
                SurfaceView(ctx).apply {
                    holder.addCallback(object : SurfaceHolder.Callback {
                        override fun surfaceCreated(holder: SurfaceHolder) {
                            EmulatorBridge.nativeAttachSurface(holder.surface)
                        }

                        override fun surfaceChanged(holder: SurfaceHolder, format: Int, width: Int, height: Int) {
                            EmulatorBridge.nativeSurfaceChanged(holder.surface)
                        }

                        override fun surfaceDestroyed(holder: SurfaceHolder) {
                            EmulatorBridge.nativeDetachSurface()
                        }
                    })
                }
            }
        )

        // Optional subtle CRT micro-scanline overlay
        if (settings.crtScanlines) {
            Canvas(modifier = Modifier.fillMaxSize()) {
                val step = 3.dp.toPx()
                var y = 0f
                val scanColor = Color.Black.copy(alpha = 0.20f)
                while (y < size.height) {
                    drawLine(scanColor, Offset(0f, y), Offset(size.width, y), 1.dp.toPx())
                    y += step
                }
            }
        }

        // Subtle CRT/viewfinder registration ticks in outer corners
        Box(
            modifier = Modifier
                .fillMaxSize()
                .padding(start = 6.dp, end = 6.dp, top = 50.dp, bottom = 6.dp)
        ) {
            CornerRegistrationTicks(color = PureWhite.copy(alpha = 0.22f), armDp = 12f, strokeDp = 1.2f)
        }

        // Compact corner telemetry pill (when enabled & full HUD closed)
        if (settings.compactHud && !showDebugger) {
            Column(
                modifier = Modifier
                    .align(Alignment.TopStart)
                    .padding(start = 10.dp, top = 52.dp)
                    .background(Color(0xCC000000))
                    .border(1.dp, HairlineStrong, RoundedCornerShape(RadiusBadge))
                    .padding(horizontal = 7.dp, vertical = 4.dp),
                verticalArrangement = Arrangement.spacedBy(2.dp)
            ) {
                val jitTag = when {
                    !settings.jitEnabled -> "IR"
                    telemetry.jitNative || caps.jitNative -> "A64"
                    else -> "JIT"
                }
                val scaleTag = "%.2fx".format(effectiveResScale)
                Text(
                    text = "${"%.0f".format(telemetry.fps)} FPS  $jitTag $scaleTag  1%L ${"%.0f".format(telemetry.onePctLowFps)}",
                    style = MonoTabularStyle,
                    color = PureWhite,
                    fontSize = 8.sp,
                    fontWeight = FontWeight.Bold
                )
                // Micro audio peak VU bar
                val peak = telemetry.audioPeak.coerceIn(0f, 1f)
                Box(modifier = Modifier.width(120.dp).height(2.5.dp).background(SurfaceElevated)) {
                    Box(modifier = Modifier.fillMaxWidth(peak).fillMaxHeight().background(PureWhite))
                }
            }
        }

        // Geometric monochrome DualShock 4 touch overlay
        if (settings.showTouchControls) {
            DualShockOverlay(
                opacity = settings.touchOpacity,
                hapticsEnabled = settings.hapticsEnabled,
                lightBarColor = lightBarColor,
                connectedGamepads = connectedGamepads,
                onButtonChange = { mask, down -> EmulatorBridge.nativeSetButton(mask, down) },
                onLeftStickChange = { x, y ->
                    stickState[0] = x
                    stickState[1] = y
                    EmulatorBridge.nativeSetSticks(stickState[0], stickState[1], stickState[2], stickState[3])
                },
                onRightStickChange = { x, y ->
                    stickState[2] = x
                    stickState[3] = y
                    EmulatorBridge.nativeSetSticks(stickState[0], stickState[1], stickState[2], stickState[3])
                }
            )
        }

        // Sleek uncluttered hardware top bar with Hold-to-FF turbo button
        Column(
            modifier = Modifier
                .fillMaxWidth()
                .align(Alignment.TopCenter)
                .background(Color(0xE6000000))
        ) {
            Row(
                modifier = Modifier
                    .fillMaxWidth()
                    .height(if (targetOrientation == ActivityInfo.SCREEN_ORIENTATION_SENSOR_LANDSCAPE) 38.dp else 44.dp)
                    .padding(horizontal = 4.dp),
                verticalAlignment = Alignment.CenterVertically,
                horizontalArrangement = Arrangement.SpaceBetween
            ) {
                Row(
                    verticalAlignment = Alignment.CenterVertically,
                    modifier = Modifier.weight(1f, fill = true)
                ) {
                    IconButton(onClick = { exitBack() }, modifier = Modifier.size(36.dp)) {
                        Icon(Icons.AutoMirrored.Filled.ArrowBack, contentDescription = "Back", tint = PureWhite, modifier = Modifier.size(20.dp))
                    }
                    Column(modifier = Modifier.padding(end = 6.dp)) {
                        Text(
                            text = if (activeTitle.isNotEmpty()) activeTitle else telemetry.appName.ifEmpty { "GUNTHER" },
                            color = PureWhite,
                            fontSize = 12.sp,
                            fontWeight = FontWeight.Black,
                            letterSpacing = 0.4.sp,
                            maxLines = 1,
                            overflow = TextOverflow.Ellipsis
                        )
                        Text(
                            text = "${if (fastForwarding) "TURBO" else telemetry.stateLabel}  ${"%.0f".format(telemetry.fps)} FPS  ${"%.1f".format(telemetry.mips)} MIPS  [$gradeLetter]",
                            style = MonoTabularStyle,
                            color = TextMuted,
                            fontSize = 8.5.sp,
                            maxLines = 1
                        )
                    }
                }

                Row(verticalAlignment = Alignment.CenterVertically, horizontalArrangement = Arrangement.spacedBy(2.dp)) {
                    // Hold-to-Fast-Forward Turbo pill!
                    Box(
                        modifier = Modifier
                            .clip(RoundedCornerShape(RadiusBadge))
                            .background(if (fastForwarding) PureWhite else SurfaceElevated)
                            .border(1.dp, if (fastForwarding) PureWhite else HairlineStrong, RoundedCornerShape(RadiusBadge))
                            .pointerInput(settings.speedMultiplier) {
                                awaitEachGesture {
                                    awaitFirstDown(requireUnconsumed = false)
                                    fastForwarding = true
                                    if (settings.hapticsEnabled) haptics.performHapticFeedback(HapticFeedbackType.TextHandleMove)
                                    EmulatorBridge.nativeSetSpeed(0f) // MAX Turbo
                                    waitForUpOrCancellation()
                                    fastForwarding = false
                                    EmulatorBridge.nativeSetSpeed(settings.speedMultiplier)
                                }
                            }
                            .padding(horizontal = 6.dp, vertical = 5.dp),
                        contentAlignment = Alignment.Center
                    ) {
                        Text(
                            text = "FF▸",
                            style = MonoTabularStyle,
                            color = if (fastForwarding) VoidBlack else OffWhite,
                            fontSize = 9.sp,
                            fontWeight = FontWeight.Black
                        )
                    }
                    TopIconButton(
                        onClick = {
                            if (settings.hapticsEnabled) haptics.performHapticFeedback(HapticFeedbackType.TextHandleMove)
                            if (paused) EmulatorBridge.nativeResume() else EmulatorBridge.nativePause()
                        },
                        active = paused
                    ) {
                        Icon(
                            if (paused) Icons.Default.PlayArrow else GuntherIcons.Pause,
                            contentDescription = "Pause/Resume",
                            tint = if (paused) VoidBlack else PureWhite,
                            modifier = Modifier.size(18.dp)
                        )
                    }
                    TopIconButton(
                        onClick = {
                            val err = EmulatorBridge.nativeRewind(1)
                            val left = EmulatorBridge.nativeGetRewindCount()
                            statusPill = if (err.isEmpty()) "REWOUND ($left LEFT)" else err.uppercase()
                        },
                        active = false
                    ) {
                        Icon(
                            GuntherIcons.Rewind,
                            contentDescription = "Rewind",
                            tint = if (telemetry.rewindCount > 0) PureWhite else ZincDim,
                            modifier = Modifier.size(18.dp)
                        )
                    }
                    TopIconButton(
                        onClick = { showDebugger = !showDebugger },
                        active = showDebugger
                    ) {
                        Icon(
                            GuntherIcons.BugReport,
                            contentDescription = "HUD",
                            tint = if (showDebugger) VoidBlack else TextMuted,
                            modifier = Modifier.size(17.dp)
                        )
                    }
                    TopIconButton(
                        onClick = {
                            refreshSlots()
                            showDrawer = !showDrawer
                        },
                        active = showDrawer
                    ) {
                        Icon(
                            if (showDrawer) GuntherIcons.Close else GuntherIcons.MoreVert,
                            contentDescription = "Controls Drawer",
                            tint = if (showDrawer) VoidBlack else PureWhite,
                            modifier = Modifier.size(18.dp)
                        )
                    }
                }
            }
            Box(modifier = Modifier.fillMaxWidth().height(1.dp).background(HairlineStrong))

            // Animated slide-down Quick Control Drawer with Multi-Slot Save State Manager
            AnimatedVisibility(
                visible = showDrawer,
                enter = expandVertically() + fadeIn(),
                exit = shrinkVertically() + fadeOut()
            ) {
                Column(
                    modifier = Modifier
                        .fillMaxWidth()
                        .background(Color(0xF5050507))
                        .padding(horizontal = 12.dp, vertical = 10.dp),
                    verticalArrangement = Arrangement.spacedBy(8.dp)
                ) {
                    // Multi-Slot Save State Selector (S0..S3)
                    Row(
                        modifier = Modifier.fillMaxWidth(),
                        verticalAlignment = Alignment.CenterVertically,
                        horizontalArrangement = Arrangement.spacedBy(5.dp)
                    ) {
                        Text("SLOT", style = MonoTabularStyle, color = ZincDim, fontSize = 8.5.sp, fontWeight = FontWeight.Bold, modifier = Modifier.width(36.dp))
                        (0..3).forEach { sIdx ->
                            val info = slots.firstOrNull { it.slot == sIdx }
                            val occupied = info?.exists == true
                            val sel = selectedSlot == sIdx
                            Box(
                                modifier = Modifier
                                    .weight(1f)
                                    .background(if (sel) PureWhite else SurfaceCard)
                                    .border(1.dp, if (sel) PureWhite else if (occupied) OffWhite else Hairline, RoundedCornerShape(RadiusBadge))
                                    .clickable { selectedSlot = sIdx }
                                    .padding(vertical = 5.dp),
                                contentAlignment = Alignment.Center
                            ) {
                                Text(
                                    text = if (occupied) "S$sIdx ● ${info?.sizeKB ?: 0}K" else "S$sIdx ○",
                                    style = MonoTabularStyle,
                                    color = if (sel) VoidBlack else if (occupied) PureWhite else ZincDim,
                                    fontSize = 8.5.sp,
                                    fontWeight = FontWeight.Bold,
                                    maxLines = 1
                                )
                            }
                        }
                    }

                    // Row 1: Core state & slot actions
                    Row(modifier = Modifier.fillMaxWidth(), horizontalArrangement = Arrangement.spacedBy(6.dp)) {
                        DrawerBtn("SAVE S$selectedSlot", Modifier.weight(1f), active = true) {
                            scope.launch {
                                saveThumbnailQuietly()
                                val err = withContext(Dispatchers.IO) { EmulatorBridge.nativeSaveState(statePath) }
                                refreshSlots()
                                statusPill = if (err.isEmpty()) "SAVED SLOT S$selectedSlot" else "SAVE ERR: $err"
                            }
                        }
                        DrawerBtn("LOAD S$selectedSlot", Modifier.weight(1f)) {
                            scope.launch {
                                val err = withContext(Dispatchers.IO) { EmulatorBridge.nativeLoadState(statePath) }
                                statusPill = if (err.isEmpty()) "LOADED SLOT S$selectedSlot" else "LOAD ERR: $err"
                                showDrawer = false
                            }
                        }
                        DrawerBtn("DEL S$selectedSlot", Modifier.weight(0.75f)) {
                            try { File(statePath).delete() } catch (_: Exception) {}
                            refreshSlots()
                            statusPill = "CLEARED S$selectedSlot"
                        }
                        DrawerBtn("STEP", Modifier.weight(0.65f)) {
                            EmulatorBridge.nativeStepOnce()
                            statusPill = "STEP +1"
                        }
                    }

                    // Row 2: Speed segmented bar
                    Row(
                        modifier = Modifier.fillMaxWidth(),
                        verticalAlignment = Alignment.CenterVertically,
                        horizontalArrangement = Arrangement.spacedBy(5.dp)
                    ) {
                        Text("SPEED", style = MonoTabularStyle, color = ZincDim, fontSize = 8.5.sp, fontWeight = FontWeight.Bold, modifier = Modifier.width(36.dp))
                        listOf(0.5f to "0.5x", 1.0f to "1x", 2.0f to "2x", 0.0f to "MAX").forEach { (spd, lbl) ->
                            val sel = settings.speedMultiplier == spd
                            Box(
                                modifier = Modifier
                                    .weight(1f)
                                    .background(if (sel) PureWhite else SurfaceCard)
                                    .border(1.dp, if (sel) PureWhite else HairlineStrong, RoundedCornerShape(RadiusBadge))
                                    .clickable {
                                        onUpdateSettings(settings.copy(speedMultiplier = spd))
                                        statusPill = "SPEED $lbl"
                                    }
                                    .padding(vertical = 6.dp),
                                contentAlignment = Alignment.Center
                            ) {
                                Text(lbl, style = MonoTabularStyle, color = if (sel) VoidBlack else OffWhite, fontSize = 9.sp, fontWeight = FontWeight.Bold)
                            }
                        }
                    }

                    // Row 3: Quick display toggles
                    Row(modifier = Modifier.fillMaxWidth(), horizontalArrangement = Arrangement.spacedBy(5.dp)) {
                        DrawerBtn(
                            label = if (settings.filterLinear) "LINEAR" else "NEAREST",
                            modifier = Modifier.weight(1f)
                        ) {
                            onUpdateSettings(settings.copy(filterLinear = !settings.filterLinear))
                            statusPill = if (!settings.filterLinear) "LINEAR FILTER" else "NEAREST FILTER"
                        }
                        DrawerBtn(
                            label = if (settings.crtScanlines) "CRT: ON" else "CRT: OFF",
                            active = settings.crtScanlines,
                            modifier = Modifier.weight(1f)
                        ) {
                            onUpdateSettings(settings.copy(crtScanlines = !settings.crtScanlines))
                        }
                        DrawerBtn(
                            label = if (settings.compactHud) "PILL: ON" else "PILL: OFF",
                            active = settings.compactHud,
                            modifier = Modifier.weight(1f)
                        ) {
                            onUpdateSettings(settings.copy(compactHud = !settings.compactHud))
                        }
                        DrawerBtn(
                            label = if (settings.showTouchControls) "PAD: ON" else "PAD: OFF",
                            active = settings.showTouchControls,
                            modifier = Modifier.weight(1f)
                        ) {
                            onUpdateSettings(settings.copy(showTouchControls = !settings.showTouchControls))
                        }
                        DrawerBtn(
                            label = if (targetOrientation == ActivityInfo.SCREEN_ORIENTATION_SENSOR_LANDSCAPE) "ROT: L" else "ROT: P",
                            modifier = Modifier.weight(0.85f)
                        ) {
                            val isLand = (targetOrientation == ActivityInfo.SCREEN_ORIENTATION_SENSOR_LANDSCAPE)
                            manualLandscape = !isLand
                            statusPill = if (!isLand) "LANDSCAPE LOCK" else "PORTRAIT LOCK"
                        }
                    }

                    // Row 4: Valkyrie Engine Controls (JIT, Vulkan Scale, Motion, ADPF Thermal)
                    Row(modifier = Modifier.fillMaxWidth(), horizontalArrangement = Arrangement.spacedBy(5.dp)) {
                        DrawerBtn(
                            label = if (settings.jitEnabled) "JIT: ON" else "JIT: OFF",
                            active = settings.jitEnabled,
                            modifier = Modifier.weight(1f)
                        ) {
                            val next = !settings.jitEnabled
                            onUpdateSettings(settings.copy(jitEnabled = next))
                            statusPill = if (next) "TIER-1 JIT ON" else "INTERPRETER ONLY"
                        }
                        DrawerBtn(
                            label = "SCL ${"%.2f".format(effectiveResScale)}x",
                            active = kotlin.math.abs(effectiveResScale - 1.0f) > 0.02f,
                            modifier = Modifier.weight(1f)
                        ) {
                            val stops = listOf(0.50f, 0.75f, 1.00f, 1.25f)
                            val curIdx = stops.indexOfFirst { kotlin.math.abs(it - settings.resolutionScale) < 0.02f }
                            val nextScale = stops[(curIdx + 1) % stops.size]
                            onUpdateSettings(settings.copy(resolutionScale = nextScale))
                            statusPill = "RES SCALE ${"%.2f".format(nextScale)}x"
                        }
                        DrawerBtn(
                            label = if (settings.motionEnabled) "GYRO: ON" else "GYRO: OFF",
                            active = settings.motionEnabled,
                            modifier = Modifier.weight(1f)
                        ) {
                            val next = !settings.motionEnabled
                            onUpdateSettings(settings.copy(motionEnabled = next))
                            statusPill = if (next) "6-AXIS GYRO ON" else "6-AXIS GYRO OFF"
                        }
                        DrawerBtn(
                            label = if (settings.thermalGovernorEnabled) "ADPF: ON" else "ADPF: OFF",
                            active = settings.thermalGovernorEnabled,
                            modifier = Modifier.weight(1f)
                        ) {
                            val next = !settings.thermalGovernorEnabled
                            onUpdateSettings(settings.copy(thermalGovernorEnabled = next))
                            statusPill = if (next) "THERMAL GOV ON" else "THERMAL GOV OFF"
                        }
                    }

                    // Row 5: Reset + Quit
                    Row(modifier = Modifier.fillMaxWidth(), horizontalArrangement = Arrangement.spacedBy(6.dp)) {
                        Box(
                            modifier = Modifier
                                .weight(1f)
                                .background(SurfaceCard)
                                .border(1.dp, HairlineStrong, RoundedCornerShape(RadiusBadge))
                                .clickable {
                                    EmulatorBridge.nativeReset()
                                    statusPill = "COLD RESET"
                                    showDrawer = false
                                }
                                .padding(vertical = 7.dp),
                            contentAlignment = Alignment.Center
                        ) {
                            Row(verticalAlignment = Alignment.CenterVertically, horizontalArrangement = Arrangement.spacedBy(5.dp)) {
                                Icon(Icons.Default.Refresh, contentDescription = null, tint = OffWhite, modifier = Modifier.size(13.dp))
                                Text("COLD RESET", style = MonoTabularStyle, color = OffWhite, fontSize = 9.5.sp, fontWeight = FontWeight.Bold)
                            }
                        }
                        Box(
                            modifier = Modifier
                                .weight(1f)
                                .background(PureWhite)
                                .border(1.dp, PureWhite, RoundedCornerShape(RadiusBadge))
                                .clickable { exitBack() }
                                .padding(vertical = 7.dp),
                            contentAlignment = Alignment.Center
                        ) {
                            Text("QUIT TO DECK", style = MonoTabularStyle, color = VoidBlack, fontSize = 9.5.sp, fontWeight = FontWeight.Black)
                        }
                    }
                }
                Box(modifier = Modifier.fillMaxWidth().height(1.dp).background(HairlineStrong))
            }
        }

        // Monochrome transient status pill
        if (statusPill != null) {
            Box(
                modifier = Modifier
                    .align(Alignment.TopCenter)
                    .padding(top = 56.dp)
                    .background(PureWhite)
                    .border(1.dp, VoidBlack)
                    .padding(horizontal = 12.dp, vertical = 4.dp)
            ) {
                Text(
                    text = statusPill ?: "",
                    style = MonoTabularStyle,
                    color = VoidBlack,
                    fontSize = 9.5.sp,
                    letterSpacing = 1.sp,
                    fontWeight = FontWeight.Black
                )
            }
        }

        // Fault Recovery Sheet featuring Valkyrie FAULT emblem + Share Report
        val errMsg = errorBanner ?: telemetry.fault.ifEmpty { null }
        if (errMsg != null) {
            Column(
                modifier = Modifier
                    .align(Alignment.Center)
                    .padding(20.dp)
                    .widthIn(max = 360.dp)
                    .background(Color(0xF5070709))
                    .border(1.5.dp, PureWhite, RoundedCornerShape(RadiusPanel))
                    .padding(14.dp),
                verticalArrangement = Arrangement.spacedBy(10.dp)
            ) {
                Row(
                    verticalAlignment = Alignment.CenterVertically,
                    horizontalArrangement = Arrangement.spacedBy(10.dp)
                ) {
                    Box(
                        modifier = Modifier
                            .size(64.dp)
                            .background(VoidBlack)
                            .border(1.dp, HairlineStrong),
                        contentAlignment = Alignment.Center
                    ) {
                        ValkyrieEmblem(state = ValkyrieState.FAULT, size = 56.dp)
                    }
                    Column(modifier = Modifier.weight(1f)) {
                        Text(
                            text = "RUNTIME FAULT // RIP ${telemetry.rip}",
                            style = MonoTabularStyle,
                            color = PureWhite,
                            fontSize = 9.5.sp,
                            letterSpacing = 1.sp,
                            fontWeight = FontWeight.Black
                        )
                        Spacer(Modifier.height(2.dp))
                        Text(
                            text = ValkyrieReadouts.pick(ValkyrieState.FAULT, telemetry.rip.hashCode()),
                            style = MonoTabularStyle,
                            color = TextMuted,
                            fontSize = 9.5.sp
                        )
                    }
                }
                Box(
                    modifier = Modifier
                        .fillMaxWidth()
                        .background(VoidBlack)
                        .border(1.dp, Hairline)
                        .padding(8.dp)
                ) {
                    Text(errMsg, style = MonoTabularStyle, color = OffWhite, fontSize = 10.sp, lineHeight = 14.sp)
                }
                Row(modifier = Modifier.fillMaxWidth(), horizontalArrangement = Arrangement.spacedBy(5.dp)) {
                    if (telemetry.rewindCount > 0) {
                        Box(
                            modifier = Modifier
                                .weight(1f)
                                .background(PureWhite)
                                .clickable {
                                    val err = EmulatorBridge.nativeRewind(1)
                                    statusPill = if (err.isEmpty()) "REWOUND" else err.uppercase()
                                }
                                .padding(vertical = 8.dp),
                            contentAlignment = Alignment.Center
                        ) {
                            Text("REWIND", style = MonoTabularStyle, color = VoidBlack, fontSize = 9.sp, fontWeight = FontWeight.Black)
                        }
                    } else if (File(statePath).exists()) {
                        Box(
                            modifier = Modifier
                                .weight(1f)
                                .background(PureWhite)
                                .clickable {
                                    scope.launch {
                                        val err = withContext(Dispatchers.IO) { EmulatorBridge.nativeLoadState(statePath) }
                                        statusPill = if (err.isEmpty()) "LOADED S$selectedSlot" else err.uppercase()
                                    }
                                }
                                .padding(vertical = 8.dp),
                            contentAlignment = Alignment.Center
                        ) {
                            Text("LOAD S$selectedSlot", style = MonoTabularStyle, color = VoidBlack, fontSize = 9.sp, fontWeight = FontWeight.Black)
                        }
                    }
                    DrawerBtn("RESET", Modifier.weight(0.85f)) {
                        EmulatorBridge.nativeReset()
                        statusPill = "COLD RESET"
                    }
                    DrawerBtn("COPY", Modifier.weight(0.75f)) {
                        val rpt = "Title: $activeTitle\nRIP: ${telemetry.rip}\nFault: $errMsg\n\n${EmulatorBridge.nativeGetDiagnosticsText()}"
                        clipboard.setText(AnnotatedString(rpt))
                        statusPill = "COPIED"
                    }
                    DrawerBtn("SHARE", Modifier.weight(0.85f)) {
                        val rpt = "Gunther Crash Report\nTitle: $activeTitle\nRIP: ${telemetry.rip}\nFault: $errMsg\n\n${EmulatorBridge.nativeGetDiagnosticsText()}"
                        try {
                            val send = Intent(Intent.ACTION_SEND).apply {
                                type = "text/plain"
                                putExtra(Intent.EXTRA_TEXT, rpt)
                            }
                            context.startActivity(Intent.createChooser(send, "Share Gunther Report"))
                        } catch (_: Exception) {
                        }
                    }
                }
            }
        }

        // Enhanced Live Telemetry HUD with Frame Budget Bar, 1% Low FPS, Cache Hit %, Audio VU
        if (showDebugger) {
            Column(
                modifier = Modifier
                    .align(Alignment.TopEnd)
                    .padding(top = 50.dp, end = 6.dp)
                    .width(296.dp)
                    .heightIn(max = 410.dp)
                    .background(Color(0xF0050507))
                    .border(1.dp, HairlineStrong, RoundedCornerShape(RadiusControl))
                    .verticalScroll(rememberScrollState())
                    .padding(10.dp),
                verticalArrangement = Arrangement.spacedBy(6.dp)
            ) {
                Row(
                    modifier = Modifier.fillMaxWidth(),
                    horizontalArrangement = Arrangement.SpaceBetween,
                    verticalAlignment = Alignment.CenterVertically
                ) {
                    Row(verticalAlignment = Alignment.CenterVertically, horizontalArrangement = Arrangement.spacedBy(6.dp)) {
                        ValkyrieEmblem(
                            state = when {
                                telemetry.fault.isNotEmpty() -> ValkyrieState.FAULT
                                paused -> ValkyrieState.PAUSED
                                else -> ValkyrieState.RUNNING
                            },
                            size = 22.dp
                        )
                        Text("VALKYRIE // LIVE", style = MonoTabularStyle, color = PureWhite, fontSize = 9.5.sp, letterSpacing = 1.2.sp, fontWeight = FontWeight.Black)
                    }
                    Text("STAB ${telemetry.stability}% [$gradeLetter]", style = MonoTabularStyle, color = OffWhite, fontSize = 9.sp, fontWeight = FontWeight.Bold)
                }

                // Dynamic frame budget bar vs target refresh period
                val targetMs = 1000f / settings.targetFps.coerceAtLeast(15)
                val budgetFrac = (profiler.avgMs / targetMs).coerceIn(0.02f, 1f)
                Column(verticalArrangement = Arrangement.spacedBy(2.dp)) {
                    Row(modifier = Modifier.fillMaxWidth(), horizontalArrangement = Arrangement.SpaceBetween) {
                        Text("FRAME BUDGET (${"%.1f".format(targetMs)}ms)", style = MonoTabularStyle, color = ZincDim, fontSize = 8.sp)
                        Text("p95 ${"%.1f".format(profiler.p95Ms)} | 1%L ${"%.0f".format(telemetry.onePctLowFps)} FPS", style = MonoTabularStyle, color = PureWhite, fontSize = 8.sp)
                    }
                    Box(modifier = Modifier.fillMaxWidth().height(5.dp).background(SurfaceElevated)) {
                        Box(modifier = Modifier.fillMaxWidth(budgetFrac).fillMaxHeight().background(PureWhite))
                    }
                }

                SparklineChart(
                    label = "FRAME MS",
                    values = profiler.frameMs,
                    readout = "avg ${"%.1f".format(profiler.avgMs)} | jit ${"%.1f".format(profiler.jitterMs)}",
                    targetValue = targetMs
                )
                SparklineChart(
                    label = "CPU MIPS",
                    values = profiler.mips,
                    readout = "${"%.1f".format(telemetry.mips)} MIPS"
                )

                // Audio peak VU bar with -12 dB (0.25) / -6 dB (0.50) linear reference ticks
                val peak = telemetry.audioPeak.coerceIn(0f, 1f)
                Row(verticalAlignment = Alignment.CenterVertically, horizontalArrangement = Arrangement.spacedBy(6.dp)) {
                    Text("AUDIO VU", style = MonoTabularStyle, color = ZincDim, fontSize = 8.sp)
                    Box(modifier = Modifier.weight(1f).height(5.dp).background(SurfaceElevated)) {
                        Box(modifier = Modifier.fillMaxWidth(peak).fillMaxHeight().background(PureWhite))
                        Box(modifier = Modifier.fillMaxWidth(0.25f).fillMaxHeight().align(Alignment.CenterStart)) {
                            Box(modifier = Modifier.width(1.dp).fillMaxHeight().align(Alignment.CenterEnd).background(VoidBlack.copy(alpha = 0.7f)))
                        }
                        Box(modifier = Modifier.fillMaxWidth(0.50f).fillMaxHeight().align(Alignment.CenterStart)) {
                            Box(modifier = Modifier.width(1.dp).fillMaxHeight().align(Alignment.CenterEnd).background(VoidBlack.copy(alpha = 0.7f)))
                        }
                    }
                    Text("${(peak * 100).toInt()}%", style = MonoTabularStyle, color = OffWhite, fontSize = 8.sp)
                }

                val jitMode = when {
                    !settings.jitEnabled -> "OFF"
                    telemetry.jitNative || caps.jitNative -> "AARCH64"
                    else -> "DYNIR"
                }
                val hleSymCount = if (caps.hleSymbols > 0) " (${caps.hleSymbols} SYM)" else ""
                val vibTag = if (telemetry.vibL >= 8 || telemetry.vibS >= 8) " | VIB ${telemetry.vibL}/${telemetry.vibS}" else ""
                Text(
                    text = "JIT   $jitMode | ${telemetry.jitBlocks} BLK | ${telemetry.jitHits} HIT | CACHE ${if (telemetry.decodeCacheOn) "${"%.1f".format(telemetry.cacheHitPct)}%" else "OFF"}\n" +
                        "GPU   ${telemetry.vkDevice} (${telemetry.vkApi}${if (telemetry.vkFallback) " SW" else ""})\n" +
                        "VK    ${telemetry.vkPipelines}G/${telemetry.vkComputePipelines}C | SH ${telemetry.vkShaderCache} | OFF ${telemetry.vkOffscreenDraws} | TEX ${telemetry.vkTexCacheHits}H\n" +
                        "BCn   ${telemetry.bcnNative} (${telemetry.vkVramKB}K) | SCL ${"%.2f".format(effectiveResScale)}x | FUSED ${telemetry.fusedOps}\n" +
                        "PM4   ${telemetry.pm4Packets} | DRW ${telemetry.drawCalls} | PRM ${telemetry.primitives}$vibTag\n" +
                        "HLE   ${telemetry.hleCalls}$hleSymCount | PRX ${caps.prxLoaded} | THR ${telemetry.threads} | RWND ${telemetry.rewindCount}",
                    style = MonoTabularStyle,
                    color = OffWhite,
                    fontSize = 8.4.sp,
                    lineHeight = 12.sp
                )
                Box(Modifier.fillMaxWidth().height(1.dp).background(Hairline))
                Text("REGISTERS", style = MonoTabularStyle, color = PureWhite, fontSize = 8.5.sp, letterSpacing = 1.2.sp, fontWeight = FontWeight.Bold)
                Row(modifier = Modifier.fillMaxWidth(), horizontalArrangement = Arrangement.spacedBy(6.dp)) {
                    Text(
                        text = "RIP ${telemetry.rip}\nRAX ${telemetry.rax}\nRCX ${telemetry.rcx}\nRDI ${telemetry.rdi}",
                        style = MonoTabularStyle,
                        color = TextMuted,
                        fontSize = 8.2.sp,
                        lineHeight = 11.5.sp,
                        modifier = Modifier.weight(1f)
                    )
                    Text(
                        text = "RSP ${telemetry.rsp}\nRBX ${telemetry.rbx}\nRDX ${telemetry.rdx}\nRSI ${telemetry.rsi}",
                        style = MonoTabularStyle,
                        color = TextMuted,
                        fontSize = 8.2.sp,
                        lineHeight = 11.5.sp,
                        modifier = Modifier.weight(1f)
                    )
                }
                if (telemetry.disasm.isNotEmpty()) {
                    Text(
                        text = "> ${telemetry.disasm}",
                        style = MonoTabularStyle,
                        color = PureWhite,
                        fontSize = 8.5.sp,
                        maxLines = 1,
                        overflow = TextOverflow.Ellipsis
                    )
                }
                if (hleTrace.isNotEmpty()) {
                    Box(Modifier.fillMaxWidth().height(1.dp).background(Hairline))
                    Text("RECENT HLE", style = MonoTabularStyle, color = PureWhite, fontSize = 8.5.sp, letterSpacing = 1.2.sp, fontWeight = FontWeight.Bold)
                    Text(hleTrace, style = MonoTabularStyle, color = OffWhite, fontSize = 8.sp, lineHeight = 11.sp, fontFamily = FontFamily.Monospace)
                }
                if (logsText.isNotEmpty()) {
                    Box(Modifier.fillMaxWidth().height(1.dp).background(Hairline))
                    Text("LOGS", style = MonoTabularStyle, color = PureWhite, fontSize = 8.5.sp, letterSpacing = 1.2.sp, fontWeight = FontWeight.Bold)
                    Text(logsText, style = MonoTabularStyle, color = ZincDim, fontSize = 8.sp, lineHeight = 10.5.sp, fontFamily = FontFamily.Monospace)
                }
            }
        }

        // Crisp 320ms CRT-Lock Boot Splash Transition
        AnimatedVisibility(
            visible = showBootFlash,
            enter = fadeIn(),
            exit = fadeOut()
        ) {
            Box(
                modifier = Modifier
                    .fillMaxSize()
                    .background(VoidBlack),
                contentAlignment = Alignment.Center
            ) {
                BlueprintDotGrid(dotColor = Color(0xFF1A1A1E))
                Column(
                    horizontalAlignment = Alignment.CenterHorizontally,
                    verticalArrangement = Arrangement.spacedBy(10.dp)
                ) {
                    ValkyrieEmblem(state = ValkyrieState.SCAN, size = 96.dp)
                    Text(
                        text = "VALKYRIE 7.3 // BOOTING",
                        style = MonoTabularStyle,
                        color = ZincDim,
                        fontSize = 10.sp,
                        letterSpacing = 2.sp
                    )
                    Text(
                        text = activeTitle.uppercase().ifEmpty { "ORBIS BINARY" },
                        color = PureWhite,
                        fontSize = 18.sp,
                        fontWeight = FontWeight.Black,
                        letterSpacing = 2.sp
                    )
                }
            }
        }
    }
}

@Composable
private fun TopIconButton(
    onClick: () -> Unit,
    active: Boolean,
    content: @Composable () -> Unit
) {
    Box(
        modifier = Modifier
            .size(34.dp)
            .clip(RoundedCornerShape(RadiusBadge))
            .background(if (active) PureWhite else Color.Transparent)
            .clickable { onClick() },
        contentAlignment = Alignment.Center
    ) {
        content()
    }
}

@Composable
private fun DrawerBtn(
    label: String,
    modifier: Modifier = Modifier,
    active: Boolean = false,
    onClick: () -> Unit
) {
    Box(
        modifier = modifier
            .background(if (active) PureWhite else SurfaceCard)
            .border(1.dp, if (active) PureWhite else HairlineStrong, RoundedCornerShape(RadiusBadge))
            .clickable { onClick() }
            .padding(vertical = 7.dp, horizontal = 5.dp),
        contentAlignment = Alignment.Center
    ) {
        Text(
            text = label,
            style = MonoTabularStyle,
            color = if (active) VoidBlack else OffWhite,
            fontSize = 8.5.sp,
            fontWeight = FontWeight.Bold,
            maxLines = 1
        )
    }
}
