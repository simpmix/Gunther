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
import androidx.compose.ui.draw.drawBehind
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
    val palette = P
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

    val stateAccent = when {
        fastForwarding -> palette.yellow
        telemetry.state == 4 -> palette.danger
        paused -> palette.magenta
        else -> palette.cyan
    }

    Box(
        modifier = Modifier
            .fillMaxSize()
            .background(palette.inkDark)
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

        // Optional CRT micro-scanline overlay
        if (settings.crtScanlines) {
            Canvas(modifier = Modifier.fillMaxSize()) {
                val step = 3.dp.toPx()
                var y = 0f
                val scanColor = Color.Black.copy(alpha = 0.22f)
                while (y < size.height) {
                    drawLine(scanColor, Offset(0f, y), Offset(size.width, y), 1.dp.toPx())
                    y += step
                }
            }
        }

        // Sharp Persona corner viewfinder ticks
        Box(
            modifier = Modifier
                .fillMaxSize()
                .padding(start = 6.dp, end = 6.dp, top = 48.dp, bottom = 6.dp)
        ) {
            CornerRegistrationTicks(color = palette.primary.copy(alpha = 0.45f), armDp = 12f, strokeDp = 1.8f)
        }

        // Compact corner telemetry pill
        if (settings.compactHud && !showDebugger) {
            Column(
                modifier = Modifier
                    .align(Alignment.TopStart)
                    .padding(start = 10.dp, top = 50.dp)
                    .drawBehind {
                        drawRect(palette.primary, Offset(2.5.dp.toPx(), 2.5.dp.toPx()), size)
                    }
                    .background(Color(0xE0060608))
                    .border(1.4.dp, palette.ink)
                    .padding(horizontal = 8.dp, vertical = 4.dp),
                verticalArrangement = Arrangement.spacedBy(3.dp)
            ) {
                val jitTag = when {
                    !settings.jitEnabled -> "IR"
                    telemetry.jitNative || caps.jitNative -> "A64"
                    else -> "JIT"
                }
                val scaleTag = "%.2fx".format(effectiveResScale)
                Row(horizontalArrangement = Arrangement.spacedBy(6.dp), verticalAlignment = Alignment.CenterVertically) {
                    Text("${"%.0f".format(telemetry.fps)} FPS", style = MonoTabularStyle, color = palette.cyan, fontSize = 8.5.sp, fontWeight = FontWeight.Black)
                    Text("$jitTag $scaleTag", style = MonoTabularStyle, color = palette.magenta, fontSize = 8.sp, fontWeight = FontWeight.Black)
                    Text("1%L ${"%.0f".format(telemetry.onePctLowFps)}", style = MonoTabularStyle, color = palette.yellow, fontSize = 8.sp, fontWeight = FontWeight.Black)
                }
                val peak = telemetry.audioPeak.coerceIn(0f, 1f)
                val vuCol = if (peak > 0.78f) palette.danger else if (peak > 0.48f) palette.yellow else palette.cyan
                PersonaStatBar(fraction = peak, fillColor = vuCol, height = 4.dp, modifier = Modifier.width(128.dp))
            }
        }

        // Stylized angular Persona DualShock 4 overlay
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

        // Crisp high-contrast Persona top bar + diagonal slash rule
        Column(
            modifier = Modifier
                .fillMaxWidth()
                .align(Alignment.TopCenter)
                .background(Color(0xEB060608))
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
                        Icon(Icons.AutoMirrored.Filled.ArrowBack, contentDescription = "Back", tint = palette.ink, modifier = Modifier.size(20.dp))
                    }
                    Column(modifier = Modifier.padding(end = 6.dp)) {
                        Text(
                            text = if (activeTitle.isNotEmpty()) activeTitle else telemetry.appName.ifEmpty { "GUNTHER" },
                            color = palette.ink,
                            fontSize = 12.sp,
                            fontWeight = FontWeight.Black,
                            letterSpacing = 0.5.sp,
                            maxLines = 1,
                            overflow = TextOverflow.Ellipsis
                        )
                        Row(horizontalArrangement = Arrangement.spacedBy(6.dp), verticalAlignment = Alignment.CenterVertically) {
                            Text(
                                text = if (fastForwarding) "TURBO" else telemetry.stateLabel,
                                style = MonoTabularStyle,
                                color = stateAccent,
                                fontSize = 8.2.sp,
                                fontWeight = FontWeight.Black
                            )
                            Text(
                                text = "${"%.0f".format(telemetry.fps)} FPS",
                                style = MonoTabularStyle,
                                color = palette.cyan,
                                fontSize = 8.2.sp,
                                fontWeight = FontWeight.Black
                            )
                            Text(
                                text = "${"%.1f".format(telemetry.mips)} MIPS",
                                style = MonoTabularStyle,
                                color = palette.magenta,
                                fontSize = 8.2.sp,
                                fontWeight = FontWeight.Bold
                            )
                            Text(
                                text = "[$gradeLetter]",
                                style = MonoTabularStyle,
                                color = palette.yellow,
                                fontSize = 8.2.sp,
                                fontWeight = FontWeight.Black
                            )
                        }
                    }
                }

                Row(verticalAlignment = Alignment.CenterVertically, horizontalArrangement = Arrangement.spacedBy(4.dp)) {
                    // Hold-to-Fast-Forward Acid Yellow Turbo Slant Pill
                    Box(
                        modifier = Modifier
                            .clip(SlantRectShape(5.dp))
                            .background(if (fastForwarding) palette.yellow else palette.surfaceElevated)
                            .border(1.4.dp, if (fastForwarding) palette.ink else palette.yellow, SlantRectShape(5.dp))
                            .pointerInput(settings.speedMultiplier) {
                                awaitEachGesture {
                                    awaitFirstDown(requireUnconsumed = false)
                                    fastForwarding = true
                                    if (settings.hapticsEnabled) haptics.performHapticFeedback(HapticFeedbackType.TextHandleMove)
                                    EmulatorBridge.nativeSetSpeed(0f)
                                    waitForUpOrCancellation()
                                    fastForwarding = false
                                    EmulatorBridge.nativeSetSpeed(settings.speedMultiplier)
                                }
                            }
                            .padding(horizontal = 8.dp, vertical = 5.dp),
                        contentAlignment = Alignment.Center
                    ) {
                        Text(
                            text = "FF▸",
                            style = MonoTabularStyle,
                            color = if (fastForwarding) palette.inkDark else palette.yellow,
                            fontSize = 9.sp,
                            fontWeight = FontWeight.Black
                        )
                    }
                    TopIconButton(
                        onClick = {
                            if (settings.hapticsEnabled) haptics.performHapticFeedback(HapticFeedbackType.TextHandleMove)
                            if (paused) EmulatorBridge.nativeResume() else EmulatorBridge.nativePause()
                        },
                        active = paused,
                        activeColor = palette.magenta
                    ) {
                        Icon(
                            if (paused) Icons.Default.PlayArrow else GuntherIcons.Pause,
                            contentDescription = "Pause/Resume",
                            tint = if (paused) Color.White else palette.ink,
                            modifier = Modifier.size(18.dp)
                        )
                    }
                    TopIconButton(
                        onClick = {
                            val err = EmulatorBridge.nativeRewind(1)
                            val left = EmulatorBridge.nativeGetRewindCount()
                            statusPill = if (err.isEmpty()) "REWOUND ($left LEFT)" else err.uppercase()
                        },
                        active = false,
                        activeColor = palette.cyan
                    ) {
                        Icon(
                            GuntherIcons.Rewind,
                            contentDescription = "Rewind",
                            tint = if (telemetry.rewindCount > 0) palette.cyan else palette.textDim,
                            modifier = Modifier.size(18.dp)
                        )
                    }
                    TopIconButton(
                        onClick = { showDebugger = !showDebugger },
                        active = showDebugger,
                        activeColor = palette.cyan
                    ) {
                        Icon(
                            GuntherIcons.BugReport,
                            contentDescription = "HUD",
                            tint = if (showDebugger) palette.inkDark else palette.textMuted,
                            modifier = Modifier.size(17.dp)
                        )
                    }
                    TopIconButton(
                        onClick = {
                            refreshSlots()
                            showDrawer = !showDrawer
                        },
                        active = showDrawer,
                        activeColor = palette.primary
                    ) {
                        Icon(
                            if (showDrawer) GuntherIcons.Close else GuntherIcons.MoreVert,
                            contentDescription = "Controls Drawer",
                            tint = if (showDrawer) palette.onPrimary else palette.ink,
                            modifier = Modifier.size(18.dp)
                        )
                    }
                }
            }
            PersonaSlashDivider(height = 3.dp, stripeColor = palette.primary, baseColor = palette.inkDark)

            // Animated slide-down Quick Control Drawer
            AnimatedVisibility(
                visible = showDrawer,
                enter = expandVertically() + fadeIn(),
                exit = shrinkVertically() + fadeOut()
            ) {
                Column(
                    modifier = Modifier
                        .fillMaxWidth()
                        .background(Color(0xF507070B))
                        .padding(horizontal = 12.dp, vertical = 10.dp),
                    verticalArrangement = Arrangement.spacedBy(8.dp)
                ) {
                    // Multi-Slot Save State Selector (S0..S3)
                    Row(
                        modifier = Modifier.fillMaxWidth(),
                        verticalAlignment = Alignment.CenterVertically,
                        horizontalArrangement = Arrangement.spacedBy(5.dp)
                    ) {
                        Text("SLOT", style = MonoTabularStyle, color = palette.yellow, fontSize = 8.5.sp, fontWeight = FontWeight.Black, modifier = Modifier.width(38.dp))
                        (0..3).forEach { sIdx ->
                            val info = slots.firstOrNull { it.slot == sIdx }
                            val occupied = info?.exists == true
                            val sel = selectedSlot == sIdx
                            PersonaTabChip(
                                label = if (occupied) "S$sIdx ● ${info?.sizeKB ?: 0}K" else "S$sIdx ○",
                                selected = sel,
                                activeColor = palette.yellow,
                                inactiveColor = if (occupied) palette.surfaceElevated else palette.inkDark,
                                fontSize = 8.2.sp,
                                verticalPadding = 5.dp,
                                horizontalPadding = 3.dp,
                                slantDp = 4.dp,
                                modifier = Modifier.weight(1f),
                                onClick = { selectedSlot = sIdx }
                            )
                        }
                    }

                    // Row 1: Core state & slot actions
                    Row(modifier = Modifier.fillMaxWidth(), horizontalArrangement = Arrangement.spacedBy(5.dp)) {
                        DrawerBtn("SAVE S$selectedSlot", Modifier.weight(1f), active = true, accent = palette.primary) {
                            scope.launch {
                                saveThumbnailQuietly()
                                val err = withContext(Dispatchers.IO) { EmulatorBridge.nativeSaveState(statePath) }
                                refreshSlots()
                                statusPill = if (err.isEmpty()) "SAVED S$selectedSlot" else "SAVE ERR: $err"
                            }
                        }
                        DrawerBtn("LOAD S$selectedSlot", Modifier.weight(1f), accent = palette.cyan) {
                            scope.launch {
                                val err = withContext(Dispatchers.IO) { EmulatorBridge.nativeLoadState(statePath) }
                                statusPill = if (err.isEmpty()) "LOADED S$selectedSlot" else "LOAD ERR: $err"
                                showDrawer = false
                            }
                        }
                        DrawerBtn("DEL S$selectedSlot", Modifier.weight(0.75f), accent = palette.danger) {
                            try { File(statePath).delete() } catch (_: Exception) {}
                            refreshSlots()
                            statusPill = "CLEARED S$selectedSlot"
                        }
                        DrawerBtn("STEP", Modifier.weight(0.65f), accent = palette.magenta) {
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
                        Text("SPEED", style = MonoTabularStyle, color = palette.cyan, fontSize = 8.5.sp, fontWeight = FontWeight.Black, modifier = Modifier.width(38.dp))
                        listOf(0.5f to "0.5x", 1.0f to "1x", 2.0f to "2x", 0.0f to "MAX").forEach { (spd, lbl) ->
                            val sel = settings.speedMultiplier == spd
                            PersonaTabChip(
                                label = lbl,
                                selected = sel,
                                activeColor = if (spd == 0f) palette.yellow else palette.cyan,
                                fontSize = 8.8.sp,
                                verticalPadding = 5.dp,
                                slantDp = 4.dp,
                                modifier = Modifier.weight(1f),
                                onClick = {
                                    onUpdateSettings(settings.copy(speedMultiplier = spd))
                                    statusPill = "SPEED $lbl"
                                }
                            )
                        }
                    }

                    // Row 3: Quick display toggles
                    Row(modifier = Modifier.fillMaxWidth(), horizontalArrangement = Arrangement.spacedBy(5.dp)) {
                        DrawerBtn(if (settings.filterLinear) "LINEAR" else "NEAREST", Modifier.weight(1f), active = settings.filterLinear, accent = palette.cyan) {
                            onUpdateSettings(settings.copy(filterLinear = !settings.filterLinear))
                            statusPill = if (!settings.filterLinear) "LINEAR FILTER" else "NEAREST FILTER"
                        }
                        DrawerBtn(if (settings.crtScanlines) "CRT: ON" else "CRT: OFF", Modifier.weight(1f), active = settings.crtScanlines, accent = palette.yellow) {
                            onUpdateSettings(settings.copy(crtScanlines = !settings.crtScanlines))
                        }
                        DrawerBtn(if (settings.compactHud) "PILL: ON" else "PILL: OFF", Modifier.weight(1f), active = settings.compactHud, accent = palette.cyan) {
                            onUpdateSettings(settings.copy(compactHud = !settings.compactHud))
                        }
                        DrawerBtn(if (settings.showTouchControls) "PAD: ON" else "PAD: OFF", Modifier.weight(1f), active = settings.showTouchControls, accent = palette.magenta) {
                            onUpdateSettings(settings.copy(showTouchControls = !settings.showTouchControls))
                        }
                        DrawerBtn(if (targetOrientation == ActivityInfo.SCREEN_ORIENTATION_SENSOR_LANDSCAPE) "ROT: L" else "ROT: P", Modifier.weight(0.85f), accent = palette.yellow) {
                            val isLand = (targetOrientation == ActivityInfo.SCREEN_ORIENTATION_SENSOR_LANDSCAPE)
                            manualLandscape = !isLand
                            statusPill = if (!isLand) "LANDSCAPE LOCK" else "PORTRAIT LOCK"
                        }
                    }

                    // Row 4: Valkyrie Engine Controls
                    Row(modifier = Modifier.fillMaxWidth(), horizontalArrangement = Arrangement.spacedBy(5.dp)) {
                        DrawerBtn(if (settings.jitEnabled) "JIT: ON" else "JIT: OFF", Modifier.weight(1f), active = settings.jitEnabled, accent = palette.magenta) {
                            val next = !settings.jitEnabled
                            onUpdateSettings(settings.copy(jitEnabled = next))
                            statusPill = if (next) "TIER-1 JIT ON" else "INTERPRETER ONLY"
                        }
                        DrawerBtn("SCL ${"%.2f".format(effectiveResScale)}x", Modifier.weight(1f), active = kotlin.math.abs(effectiveResScale - 1.0f) > 0.02f, accent = palette.cyan) {
                            val stops = listOf(0.50f, 0.75f, 1.00f, 1.25f)
                            val curIdx = stops.indexOfFirst { kotlin.math.abs(it - settings.resolutionScale) < 0.02f }
                            val nextScale = stops[(curIdx + 1) % stops.size]
                            onUpdateSettings(settings.copy(resolutionScale = nextScale))
                            statusPill = "RES SCALE ${"%.2f".format(nextScale)}x"
                        }
                        DrawerBtn(if (settings.motionEnabled) "GYRO: ON" else "GYRO: OFF", Modifier.weight(1f), active = settings.motionEnabled, accent = palette.yellow) {
                            val next = !settings.motionEnabled
                            onUpdateSettings(settings.copy(motionEnabled = next))
                            statusPill = if (next) "6-AXIS GYRO ON" else "6-AXIS GYRO OFF"
                        }
                        DrawerBtn(if (settings.thermalGovernorEnabled) "ADPF: ON" else "ADPF: OFF", Modifier.weight(1f), active = settings.thermalGovernorEnabled, accent = palette.primary) {
                            val next = !settings.thermalGovernorEnabled
                            onUpdateSettings(settings.copy(thermalGovernorEnabled = next))
                            statusPill = if (next) "THERMAL GOV ON" else "THERMAL GOV OFF"
                        }
                    }

                    // Row 5: Cold Reset + Quit
                    Row(modifier = Modifier.fillMaxWidth(), horizontalArrangement = Arrangement.spacedBy(8.dp)) {
                        PersonaActionButton(
                            label = "COLD RESET",
                            backgroundColor = palette.inkDark,
                            contentColor = palette.yellow,
                            borderColor = palette.yellow,
                            verticalPadding = 7.dp,
                            modifier = Modifier.weight(1f),
                            leading = {
                                Icon(Icons.Default.Refresh, contentDescription = null, tint = palette.yellow, modifier = Modifier.size(13.dp))
                            },
                            onClick = {
                                EmulatorBridge.nativeReset()
                                statusPill = "COLD RESET"
                                showDrawer = false
                            }
                        )
                        PersonaActionButton(
                            label = "QUIT TO DECK",
                            backgroundColor = palette.primary,
                            contentColor = palette.onPrimary,
                            borderColor = palette.ink,
                            verticalPadding = 7.dp,
                            modifier = Modifier.weight(1f),
                            onClick = { exitBack() }
                        )
                    }
                }
                PersonaSlashDivider(height = 3.dp, stripeColor = palette.yellow, baseColor = palette.inkDark)
            }
        }

        // Bold Persona transient status pill
        if (statusPill != null) {
            Box(
                modifier = Modifier
                    .align(Alignment.TopCenter)
                    .padding(top = 56.dp)
                    .drawBehind {
                        drawRect(palette.primary, Offset(2.5.dp.toPx(), 2.5.dp.toPx()), size)
                    }
                    .background(palette.yellow)
                    .border(1.6.dp, palette.inkDark)
                    .padding(horizontal = 14.dp, vertical = 5.dp)
            ) {
                Text(
                    text = statusPill ?: "",
                    style = MonoTabularStyle,
                    color = palette.inkDark,
                    fontSize = 9.5.sp,
                    letterSpacing = 1.sp,
                    fontWeight = FontWeight.Black
                )
            }
        }

        // Persona Fault Recovery Sheet
        val errMsg = errorBanner ?: telemetry.fault.ifEmpty { null }
        if (errMsg != null) {
            PersonaPanel(
                containerColor = Color(0xF5080608),
                borderColor = palette.danger,
                shadowColor = palette.yellow,
                shadowOffsetX = 5.dp,
                shadowOffsetY = 5.dp,
                borderWidth = 2.dp,
                modifier = Modifier
                    .align(Alignment.Center)
                    .padding(20.dp)
                    .widthIn(max = 380.dp)
            ) {
                Column(verticalArrangement = Arrangement.spacedBy(10.dp)) {
                    Row(
                        verticalAlignment = Alignment.CenterVertically,
                        horizontalArrangement = Arrangement.spacedBy(10.dp)
                    ) {
                        Box(
                            modifier = Modifier
                                .size(66.dp)
                                .background(palette.inkDark)
                                .border(1.8.dp, palette.danger),
                            contentAlignment = Alignment.Center
                        ) {
                            ValkyrieEmblem(state = ValkyrieState.FAULT, size = 58.dp)
                        }
                        Column(modifier = Modifier.weight(1f)) {
                            Box(
                                modifier = Modifier
                                    .clip(SlantRectShape(4.dp))
                                    .background(palette.danger)
                                    .padding(horizontal = 7.dp, vertical = 2.dp)
                            ) {
                                Text(
                                    text = "RUNTIME FAULT // ${telemetry.rip}",
                                    style = MonoTabularStyle,
                                    color = Color.White,
                                    fontSize = 8.8.sp,
                                    fontWeight = FontWeight.Black
                                )
                            }
                            Spacer(Modifier.height(4.dp))
                            Text(
                                text = ValkyrieReadouts.pick(ValkyrieState.FAULT, telemetry.rip.hashCode()),
                                style = MonoTabularStyle,
                                color = palette.yellow,
                                fontSize = 9.5.sp,
                                fontWeight = FontWeight.Bold
                            )
                        }
                    }
                    Box(
                        modifier = Modifier
                            .fillMaxWidth()
                            .background(palette.inkDark)
                            .border(1.2.dp, palette.borderStrong)
                            .padding(8.dp)
                    ) {
                        Text(errMsg, style = MonoTabularStyle, color = palette.ink, fontSize = 10.sp, lineHeight = 14.sp)
                    }
                    Row(modifier = Modifier.fillMaxWidth(), horizontalArrangement = Arrangement.spacedBy(5.dp)) {
                        if (telemetry.rewindCount > 0) {
                            DrawerBtn("REWIND", Modifier.weight(1f), active = true, accent = palette.yellow) {
                                val err = EmulatorBridge.nativeRewind(1)
                                statusPill = if (err.isEmpty()) "REWOUND" else err.uppercase()
                            }
                        } else if (File(statePath).exists()) {
                            DrawerBtn("LOAD S$selectedSlot", Modifier.weight(1f), active = true, accent = palette.yellow) {
                                scope.launch {
                                    val err = withContext(Dispatchers.IO) { EmulatorBridge.nativeLoadState(statePath) }
                                    statusPill = if (err.isEmpty()) "LOADED S$selectedSlot" else err.uppercase()
                                }
                            }
                        }
                        DrawerBtn("RESET", Modifier.weight(0.85f), accent = palette.primary) {
                            EmulatorBridge.nativeReset()
                            statusPill = "COLD RESET"
                        }
                        DrawerBtn("COPY", Modifier.weight(0.75f), accent = palette.cyan) {
                            val rpt = "Title: $activeTitle\nRIP: ${telemetry.rip}\nFault: $errMsg\n\n${EmulatorBridge.nativeGetDiagnosticsText()}"
                            clipboard.setText(AnnotatedString(rpt))
                            statusPill = "COPIED"
                        }
                        DrawerBtn("SHARE", Modifier.weight(0.85f), accent = palette.magenta) {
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
        }

        // Enhanced Vivid Telemetry HUD with color-coded sparklines & HP/SP meters
        if (showDebugger) {
            Column(
                modifier = Modifier
                    .align(Alignment.TopEnd)
                    .padding(top = 48.dp, end = 6.dp)
                    .width(304.dp)
                    .heightIn(max = 415.dp)
                    .drawBehind {
                        drawRect(palette.primary, Offset(3.dp.toPx(), 3.dp.toPx()), size)
                    }
                    .background(Color(0xF006060A))
                    .border(1.8.dp, palette.ink)
                    .verticalScroll(rememberScrollState())
                    .padding(10.dp),
                verticalArrangement = Arrangement.spacedBy(7.dp)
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
                            size = 24.dp
                        )
                        Text("VALKYRIE // LIVE", style = MonoTabularStyle, color = palette.ink, fontSize = 9.5.sp, letterSpacing = 1.sp, fontWeight = FontWeight.Black)
                    }
                    Box(
                        modifier = Modifier
                            .clip(SlantRectShape(4.dp))
                            .background(palette.yellow)
                            .padding(horizontal = 6.dp, vertical = 1.dp)
                    ) {
                        Text("STAB ${telemetry.stability}% [$gradeLetter]", style = MonoTabularStyle, color = palette.inkDark, fontSize = 8.2.sp, fontWeight = FontWeight.Black)
                    }
                }

                // Dynamic frame budget bar (Cyan -> Yellow -> Danger)
                val targetMs = 1000f / settings.targetFps.coerceAtLeast(15)
                val budgetFrac = (profiler.avgMs / targetMs).coerceIn(0.02f, 1f)
                val budgetColor = when {
                    budgetFrac > 0.92f -> palette.danger
                    budgetFrac > 0.72f -> palette.yellow
                    else -> palette.cyan
                }
                Column(verticalArrangement = Arrangement.spacedBy(2.dp)) {
                    Row(modifier = Modifier.fillMaxWidth(), horizontalArrangement = Arrangement.SpaceBetween) {
                        Text("BUDGET (${"%.1f".format(targetMs)}ms)", style = MonoTabularStyle, color = budgetColor, fontSize = 8.sp, fontWeight = FontWeight.Black)
                        Text("p95 ${"%.1f".format(profiler.p95Ms)} | 1%L ${"%.0f".format(telemetry.onePctLowFps)} FPS", style = MonoTabularStyle, color = palette.ink, fontSize = 8.sp)
                    }
                    PersonaStatBar(fraction = budgetFrac, fillColor = budgetColor, height = 7.dp)
                }

                SparklineChart(
                    label = "FRAME MS",
                    values = profiler.frameMs,
                    readout = "avg ${"%.1f".format(profiler.avgMs)} | jit ${"%.1f".format(profiler.jitterMs)}",
                    targetValue = targetMs,
                    accentColor = palette.cyan
                )
                SparklineChart(
                    label = "CPU MIPS",
                    values = profiler.mips,
                    readout = "${"%.1f".format(telemetry.mips)} MIPS",
                    accentColor = palette.magenta
                )

                // Audio peak VU bar
                val peak = telemetry.audioPeak.coerceIn(0f, 1f)
                val vuColor = if (peak > 0.78f) palette.danger else if (peak > 0.48f) palette.yellow else palette.cyan
                Row(verticalAlignment = Alignment.CenterVertically, horizontalArrangement = Arrangement.spacedBy(6.dp)) {
                    Text("VU", style = MonoTabularStyle, color = palette.yellow, fontSize = 8.sp, fontWeight = FontWeight.Black)
                    Box(modifier = Modifier.weight(1f)) {
                        PersonaStatBar(fraction = peak, fillColor = vuColor, height = 6.dp)
                    }
                    Text("${(peak * 100).toInt()}%", style = MonoTabularStyle, color = palette.ink, fontSize = 8.sp, fontWeight = FontWeight.Bold)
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
                    color = palette.ink.copy(alpha = 0.92f),
                    fontSize = 8.2.sp,
                    lineHeight = 12.sp
                )
                PersonaSlashDivider(height = 2.dp, stripeColor = palette.cyan, baseColor = palette.inkDark)
                Text("REGISTERS", style = MonoTabularStyle, color = palette.yellow, fontSize = 8.5.sp, letterSpacing = 1.2.sp, fontWeight = FontWeight.Black)
                Row(modifier = Modifier.fillMaxWidth(), horizontalArrangement = Arrangement.spacedBy(6.dp)) {
                    Text(
                        text = "RIP ${telemetry.rip}\nRAX ${telemetry.rax}\nRCX ${telemetry.rcx}\nRDI ${telemetry.rdi}",
                        style = MonoTabularStyle,
                        color = palette.cyan,
                        fontSize = 8.2.sp,
                        lineHeight = 11.5.sp,
                        modifier = Modifier.weight(1f)
                    )
                    Text(
                        text = "RSP ${telemetry.rsp}\nRBX ${telemetry.rbx}\nRDX ${telemetry.rdx}\nRSI ${telemetry.rsi}",
                        style = MonoTabularStyle,
                        color = palette.magenta,
                        fontSize = 8.2.sp,
                        lineHeight = 11.5.sp,
                        modifier = Modifier.weight(1f)
                    )
                }
                if (telemetry.disasm.isNotEmpty()) {
                    Text(
                        text = "▸ ${telemetry.disasm}",
                        style = MonoTabularStyle,
                        color = palette.yellow,
                        fontSize = 8.5.sp,
                        fontWeight = FontWeight.Bold,
                        maxLines = 1,
                        overflow = TextOverflow.Ellipsis
                    )
                }
                if (hleTrace.isNotEmpty()) {
                    Box(Modifier.fillMaxWidth().height(1.dp).background(palette.border))
                    Text("RECENT HLE", style = MonoTabularStyle, color = palette.cyan, fontSize = 8.5.sp, letterSpacing = 1.2.sp, fontWeight = FontWeight.Black)
                    Text(hleTrace, style = MonoTabularStyle, color = palette.ink.copy(alpha = 0.9f), fontSize = 8.sp, lineHeight = 11.sp, fontFamily = FontFamily.Monospace)
                }
                if (logsText.isNotEmpty()) {
                    Box(Modifier.fillMaxWidth().height(1.dp).background(palette.border))
                    Text("LOGS", style = MonoTabularStyle, color = palette.magenta, fontSize = 8.5.sp, letterSpacing = 1.2.sp, fontWeight = FontWeight.Black)
                    Text(logsText, style = MonoTabularStyle, color = palette.textMuted, fontSize = 8.sp, lineHeight = 10.5.sp, fontFamily = FontFamily.Monospace)
                }
            }
        }

        // Dramatic 320ms Persona Boot Splash
        AnimatedVisibility(
            visible = showBootFlash,
            enter = fadeIn(),
            exit = fadeOut()
        ) {
            Box(
                modifier = Modifier
                    .fillMaxSize()
                    .background(palette.bg),
                contentAlignment = Alignment.Center
            ) {
                PersonaBackdrop()
                Column(
                    horizontalAlignment = Alignment.CenterHorizontally,
                    verticalArrangement = Arrangement.spacedBy(12.dp)
                ) {
                    ValkyrieEmblem(state = ValkyrieState.SCAN, size = 102.dp)
                    Box(
                        modifier = Modifier
                            .clip(SlantRectShape(6.dp))
                            .background(palette.primary)
                            .border(1.4.dp, palette.ink, SlantRectShape(6.dp))
                            .padding(horizontal = 12.dp, vertical = 3.dp)
                    ) {
                        Text(
                            text = "VALKYRIE 7.3 // BOOTING",
                            style = MonoTabularStyle,
                            color = palette.onPrimary,
                            fontSize = 10.sp,
                            fontWeight = FontWeight.Black,
                            letterSpacing = 1.6.sp
                        )
                    }
                    PersonaTitlePlate(
                        text = activeTitle.uppercase().ifEmpty { "ORBIS" }.take(12),
                        fontSize = 19.sp,
                        accentIndex = 2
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
    activeColor: Color,
    content: @Composable () -> Unit
) {
    val palette = P
    val shape = remember { SlantRectShape(4.dp) }
    Box(
        modifier = Modifier
            .size(34.dp)
            .clip(shape)
            .background(if (active) activeColor else Color.Transparent)
            .border(if (active) 1.4.dp else 0.dp, if (active) palette.ink else Color.Transparent, shape)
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
    accent: Color = Color.Unspecified,
    onClick: () -> Unit
) {
    val palette = P
    val actCol = if (accent == Color.Unspecified) palette.primary else accent
    val actFg = if (actCol == palette.yellow || actCol == palette.cyan || actCol == palette.ink) palette.inkDark else Color.White
    val shape = remember { SlantRectShape(4.dp) }
    Box(
        modifier = modifier
            .clip(shape)
            .background(if (active) actCol else palette.surface)
            .border(1.3.dp, if (active) palette.ink else actCol.copy(alpha = 0.72f), shape)
            .clickable { onClick() }
            .padding(vertical = 7.dp, horizontal = 4.dp),
        contentAlignment = Alignment.Center
    ) {
        Text(
            text = label,
            style = MonoTabularStyle,
            color = if (active) actFg else palette.ink,
            fontSize = 8.2.sp,
            fontWeight = FontWeight.Black,
            maxLines = 1
        )
    }
}
