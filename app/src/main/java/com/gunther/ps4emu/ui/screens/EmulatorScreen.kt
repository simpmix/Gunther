package com.gunther.ps4emu.ui.screens

import android.app.Activity
import android.graphics.Bitmap
import android.view.SurfaceHolder
import android.view.SurfaceView
import androidx.activity.compose.BackHandler
import androidx.compose.animation.AnimatedVisibility
import androidx.compose.animation.expandVertically
import androidx.compose.animation.fadeIn
import androidx.compose.animation.fadeOut
import androidx.compose.animation.shrinkVertically
import androidx.compose.foundation.background
import androidx.compose.foundation.border
import androidx.compose.foundation.clickable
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
import androidx.compose.ui.graphics.Color
import androidx.compose.ui.hapticfeedback.HapticFeedbackType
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
import com.gunther.ps4emu.native.SettingsStore
import com.gunther.ps4emu.native.Telemetry
import com.gunther.ps4emu.ui.components.DualShockOverlay
import com.gunther.ps4emu.ui.components.GuntherMascot
import com.gunther.ps4emu.ui.components.GuntherMood
import com.gunther.ps4emu.ui.components.GuntherQuips
import com.gunther.ps4emu.ui.components.SparklineChart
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
    activeTitle: String,
    connectedGamepads: Int,
    errorBanner: String?,
    onBackToLibrary: () -> Unit,
    onUpdateSettings: (EmulatorSettings) -> Unit
) {
    var telemetry by remember { mutableStateOf(Telemetry()) }
    var profiler by remember { mutableStateOf(ProfilerData()) }
    var showDebugger by remember { mutableStateOf(false) }
    var showDrawer by remember { mutableStateOf(false) }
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
    val statePath = remember(activeTitle) { SettingsStore.quickSavePath(context, activeTitle) }
    val autoSavePath = remember(activeTitle) { SettingsStore.autoSavePath(context, activeTitle) }
    val thumbPath = remember(activeTitle) { SettingsStore.thumbPath(context, activeTitle) }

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

    DisposableEffect(Unit) {
        val window = (context as? Activity)?.window
        val controller = window?.let { WindowCompat.getInsetsController(it, it.decorView) }
        controller?.systemBarsBehavior = WindowInsetsControllerCompat.BEHAVIOR_SHOW_TRANSIENT_BARS_BY_SWIPE
        controller?.hide(WindowInsetsCompat.Type.systemBars())
        onDispose {
            controller?.show(WindowInsetsCompat.Type.systemBars())
        }
    }

    LaunchedEffect(statusPill) {
        if (statusPill != null) {
            delay(1700)
            statusPill = null
        }
    }

    LaunchedEffect(showDebugger) {
        while (true) {
            telemetry = Telemetry.fromJson(EmulatorBridge.nativeGetTelemetryJson())
            paused = (telemetry.state == 2)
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

        // Subtle CRT/viewfinder registration ticks in outer corners
        Box(
            modifier = Modifier
                .fillMaxSize()
                .padding(start = 6.dp, end = 6.dp, top = 50.dp, bottom = 6.dp)
        ) {
            CornerRegistrationTicks(color = PureWhite.copy(alpha = 0.22f), armDp = 12f, strokeDp = 1.2f)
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

        // Sleek uncluttered hardware top bar (4 crisp controls instead of 11 crowded icons)
        Column(
            modifier = Modifier
                .fillMaxWidth()
                .align(Alignment.TopCenter)
                .background(Color(0xE6000000))
        ) {
            Row(
                modifier = Modifier
                    .fillMaxWidth()
                    .height(44.dp)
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
                    Column(modifier = Modifier.padding(end = 8.dp)) {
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
                            text = "${telemetry.stateLabel}  ${"%.0f".format(telemetry.fps)} FPS  ${"%.1f".format(telemetry.mips)} MIPS  [$gradeLetter]",
                            style = MonoTabularStyle,
                            color = TextMuted,
                            fontSize = 8.5.sp,
                            maxLines = 1
                        )
                    }
                }

                Row(verticalAlignment = Alignment.CenterVertically, horizontalArrangement = Arrangement.spacedBy(2.dp)) {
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
                        Box(contentAlignment = Alignment.Center) {
                            Icon(
                                GuntherIcons.Rewind,
                                contentDescription = "Rewind",
                                tint = if (telemetry.rewindCount > 0) PureWhite else ZincDim,
                                modifier = Modifier.size(18.dp)
                            )
                        }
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
                        onClick = { showDrawer = !showDrawer },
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

            // Animated slide-down Quick Control Drawer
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
                    // Row 1: Core execution & state actions
                    Row(modifier = Modifier.fillMaxWidth(), horizontalArrangement = Arrangement.spacedBy(6.dp)) {
                        DrawerBtn("STEP +1", Modifier.weight(1f)) {
                            EmulatorBridge.nativeStepOnce()
                            statusPill = "STEPPED +1"
                        }
                        DrawerBtn("SAVE", Modifier.weight(1f)) {
                            scope.launch {
                                saveThumbnailQuietly()
                                val err = withContext(Dispatchers.IO) { EmulatorBridge.nativeSaveState(statePath) }
                                statusPill = if (err.isEmpty()) "STATE SAVED" else "SAVE ERR: $err"
                                showDrawer = false
                            }
                        }
                        DrawerBtn("LOAD", Modifier.weight(1f)) {
                            scope.launch {
                                val err = withContext(Dispatchers.IO) { EmulatorBridge.nativeLoadState(statePath) }
                                statusPill = if (err.isEmpty()) "STATE LOADED" else "LOAD ERR: $err"
                                showDrawer = false
                            }
                        }
                        DrawerBtn("SHOT", Modifier.weight(1f)) {
                            scope.launch {
                                saveThumbnailQuietly()
                                statusPill = "THUMBNAIL SAVED"
                                showDrawer = false
                            }
                        }
                    }

                    // Row 2: Speed segmented bar
                    Row(
                        modifier = Modifier.fillMaxWidth(),
                        verticalAlignment = Alignment.CenterVertically,
                        horizontalArrangement = Arrangement.spacedBy(6.dp)
                    ) {
                        Text("SPEED", style = MonoTabularStyle, color = ZincDim, fontSize = 8.5.sp, fontWeight = FontWeight.Bold, modifier = Modifier.width(42.dp))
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
                                Text(lbl, style = MonoTabularStyle, color = if (sel) VoidBlack else OffWhite, fontSize = 9.5.sp, fontWeight = FontWeight.Bold)
                            }
                        }
                    }

                    // Row 3: Scaling filter + Touch overlay toggles
                    Row(modifier = Modifier.fillMaxWidth(), horizontalArrangement = Arrangement.spacedBy(6.dp)) {
                        DrawerBtn(
                            label = if (settings.filterLinear) "SCALE: LINEAR" else "SCALE: NEAREST",
                            modifier = Modifier.weight(1f)
                        ) {
                            onUpdateSettings(settings.copy(filterLinear = !settings.filterLinear))
                            statusPill = if (!settings.filterLinear) "LINEAR FILTER" else "NEAREST FILTER"
                        }
                        DrawerBtn(
                            label = if (settings.showTouchControls) "TOUCH: ON" else "TOUCH: OFF",
                            active = settings.showTouchControls,
                            modifier = Modifier.weight(1f)
                        ) {
                            onUpdateSettings(settings.copy(showTouchControls = !settings.showTouchControls))
                        }
                    }

                    // Row 4: Reset + Quit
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

        // Fault Recovery Sheet featuring Günther in FAULT mode!
        val errMsg = errorBanner ?: telemetry.fault.ifEmpty { null }
        if (errMsg != null) {
            Column(
                modifier = Modifier
                    .align(Alignment.Center)
                    .padding(22.dp)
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
                        GuntherMascot(mood = GuntherMood.FAULT, size = 60.dp)
                    }
                    Column(modifier = Modifier.weight(1f)) {
                        Text(
                            text = "RUNTIME FAULT // RIP ${telemetry.rip}",
                            style = MonoTabularStyle,
                            color = PureWhite,
                            fontSize = 9.5.sp,
                            letterSpacing = 1.2.sp,
                            fontWeight = FontWeight.Black
                        )
                        Spacer(Modifier.height(2.dp))
                        Text(
                            text = "\"${GuntherQuips.pick(GuntherMood.FAULT, telemetry.rip.hashCode())}\"",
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
                Row(modifier = Modifier.fillMaxWidth(), horizontalArrangement = Arrangement.spacedBy(6.dp)) {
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
                            Text("REWIND 1", style = MonoTabularStyle, color = VoidBlack, fontSize = 9.5.sp, fontWeight = FontWeight.Black)
                        }
                    } else if (File(statePath).exists()) {
                        Box(
                            modifier = Modifier
                                .weight(1f)
                                .background(PureWhite)
                                .clickable {
                                    scope.launch {
                                        val err = withContext(Dispatchers.IO) { EmulatorBridge.nativeLoadState(statePath) }
                                        statusPill = if (err.isEmpty()) "STATE LOADED" else err.uppercase()
                                    }
                                }
                                .padding(vertical = 8.dp),
                            contentAlignment = Alignment.Center
                        ) {
                            Text("LOAD STATE", style = MonoTabularStyle, color = VoidBlack, fontSize = 9.5.sp, fontWeight = FontWeight.Black)
                        }
                    }
                    DrawerBtn("RESET", Modifier.weight(1f)) {
                        EmulatorBridge.nativeReset()
                        statusPill = "COLD RESET"
                    }
                    DrawerBtn("COPY RPT", Modifier.weight(1f)) {
                        val rpt = "Title: $activeTitle\nRIP: ${telemetry.rip}\nFault: $errMsg\n\n${EmulatorBridge.nativeGetDiagnosticsText()}"
                        clipboard.setText(AnnotatedString(rpt))
                        statusPill = "REPORT COPIED"
                    }
                }
            }
        }

        // Crisp live HUD with sparkline profiler & 2-col register matrix
        if (showDebugger) {
            Column(
                modifier = Modifier
                    .align(Alignment.TopEnd)
                    .padding(top = 50.dp, end = 6.dp)
                    .width(292.dp)
                    .heightIn(max = 390.dp)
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
                    Text("TELEMETRY // LIVE", style = MonoTabularStyle, color = PureWhite, fontSize = 9.5.sp, letterSpacing = 1.2.sp, fontWeight = FontWeight.Black)
                    Text("STAB ${telemetry.stability}% [$gradeLetter]", style = MonoTabularStyle, color = OffWhite, fontSize = 9.sp, fontWeight = FontWeight.Bold)
                }

                SparklineChart(
                    label = "FRAME MS",
                    values = profiler.frameMs,
                    readout = "avg ${"%.1f".format(profiler.avgMs)} | jit ${"%.1f".format(profiler.jitterMs)}"
                )
                SparklineChart(
                    label = "CPU MIPS",
                    values = profiler.mips,
                    readout = "${"%.1f".format(telemetry.mips)} MIPS"
                )

                Text(
                    text = "GPU  ${telemetry.vkDevice} (${telemetry.vkApi}${if (telemetry.vkFallback) " SW" else ""})\n" +
                        "PM4  ${telemetry.pm4Packets} | DRW ${telemetry.drawCalls} | PRM ${telemetry.primitives}\n" +
                        "HLE  ${telemetry.hleCalls} | STUB ${telemetry.stubHits} | RWND ${telemetry.rewindCount}",
                    style = MonoTabularStyle,
                    color = OffWhite,
                    fontSize = 8.8.sp,
                    lineHeight = 12.5.sp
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
            .padding(vertical = 7.dp, horizontal = 6.dp),
        contentAlignment = Alignment.Center
    ) {
        Text(
            text = label,
            style = MonoTabularStyle,
            color = if (active) VoidBlack else OffWhite,
            fontSize = 9.sp,
            fontWeight = FontWeight.Bold,
            maxLines = 1
        )
    }
}
