package com.gunther.ps4emu.ui.screens

import android.app.Activity
import android.graphics.Bitmap
import android.view.SurfaceHolder
import android.view.SurfaceView
import androidx.activity.compose.BackHandler
import androidx.compose.foundation.background
import androidx.compose.foundation.border
import androidx.compose.foundation.clickable
import androidx.compose.foundation.horizontalScroll
import androidx.compose.foundation.layout.*
import androidx.compose.foundation.rememberScrollState
import androidx.compose.foundation.shape.RoundedCornerShape
import androidx.compose.foundation.verticalScroll
import androidx.compose.material.icons.Icons
import androidx.compose.material.icons.automirrored.filled.ArrowBack
import androidx.compose.material.icons.filled.PlayArrow
import androidx.compose.material.icons.filled.Refresh
import androidx.compose.material3.*
import androidx.compose.runtime.*
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.draw.clip
import androidx.compose.ui.graphics.Color
import androidx.compose.ui.platform.LocalContext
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
import com.gunther.ps4emu.ui.components.SparklineChart
import com.gunther.ps4emu.ui.theme.*
import kotlinx.coroutines.Dispatchers
import kotlinx.coroutines.delay
import kotlinx.coroutines.launch
import kotlinx.coroutines.withContext
import java.io.FileOutputStream

@Composable
fun EmulatorScreen(
    settings: EmulatorSettings,
    activeTitle: String,
    errorBanner: String?,
    onBackToLibrary: () -> Unit,
    onToggleTouchControls: () -> Unit,
    onCycleSpeed: () -> Unit
) {
    var telemetry by remember { mutableStateOf(Telemetry()) }
    var profiler by remember { mutableStateOf(ProfilerData()) }
    var showDebugger by remember { mutableStateOf(false) }
    var hleTrace by remember { mutableStateOf("") }
    var logsText by remember { mutableStateOf("") }
    var paused by remember { mutableStateOf(false) }
    var statusPill by remember { mutableStateOf<String?>(null) }
    var exiting by remember { mutableStateOf(false) }
    val stickState = remember { intArrayOf(128, 128, 128, 128) }
    val scope = rememberCoroutineScope()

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

    // Intercept system back gesture/button so auto-save & thumbnail run cleanly
    BackHandler { exitBack() }

    // Immersive fullscreen mode while playing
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
                hleTrace = EmulatorBridge.nativeGetHleTraceText(10)
                logsText = EmulatorBridge.nativeGetLogsText(12)
            }
            delay(200)
        }
    }

    val lightBarColor = Color(
        red = telemetry.lbR.coerceIn(0, 255),
        green = telemetry.lbG.coerceIn(0, 255),
        blue = telemetry.lbB.coerceIn(0, 255)
    )
    val speedLabel = when {
        settings.speedMultiplier <= 0.01f -> "MAX"
        settings.speedMultiplier < 0.75f -> "0.5x"
        settings.speedMultiplier > 1.5f -> "2x"
        else -> "1x"
    }

    Box(
        modifier = Modifier
            .fillMaxSize()
            .background(VoidBlack)
    ) {
        // Vulkan 1.1+ / ANativeWindow surface (resize reuses existing Vulkan device)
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

        // Sleek monochrome DualShock 4 touch overlay
        if (settings.showTouchControls) {
            DualShockOverlay(
                opacity = settings.touchOpacity,
                hapticsEnabled = settings.hapticsEnabled,
                lightBarColor = lightBarColor,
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

        // Ultra-sleek OLED black top toolbar with hairline bottom border
        Column(
            modifier = Modifier
                .fillMaxWidth()
                .align(Alignment.TopCenter)
                .background(Color(0xD9000000))
        ) {
            Row(
                modifier = Modifier
                    .fillMaxWidth()
                    .padding(horizontal = 6.dp, vertical = 4.dp),
                verticalAlignment = Alignment.CenterVertically,
                horizontalArrangement = Arrangement.SpaceBetween
            ) {
                Row(
                    verticalAlignment = Alignment.CenterVertically,
                    modifier = Modifier.weight(1f, fill = false)
                ) {
                    IconButton(onClick = { exitBack() }, modifier = Modifier.size(34.dp)) {
                        Icon(Icons.AutoMirrored.Filled.ArrowBack, contentDescription = "Back", tint = PureWhite)
                    }
                    Column(modifier = Modifier.padding(end = 6.dp)) {
                        Text(
                            text = if (activeTitle.isNotEmpty()) activeTitle else telemetry.appName.ifEmpty { "Gunther" },
                            color = PureWhite,
                            fontSize = 12.sp,
                            fontWeight = FontWeight.Bold,
                            maxLines = 1,
                            overflow = TextOverflow.Ellipsis
                        )
                        Text(
                            text = "${telemetry.stateLabel} | ${"%.0f".format(telemetry.fps)} FPS | ${"%.1f".format(telemetry.mips)} MIPS | ${telemetry.stability}%",
                            color = TextMuted,
                            fontSize = 9.sp,
                            fontFamily = FontFamily.Monospace,
                            maxLines = 1
                        )
                    }
                }

                Row(
                    verticalAlignment = Alignment.CenterVertically,
                    modifier = Modifier.horizontalScroll(rememberScrollState())
                ) {
                    // Speed toggle pill
                    Box(
                        modifier = Modifier
                            .padding(end = 3.dp)
                            .clip(RoundedCornerShape(5.dp))
                            .background(if (settings.speedMultiplier != 1.0f) PureWhite else SurfaceElevated)
                            .border(1.dp, HairlineStrong, RoundedCornerShape(5.dp))
                            .clickable {
                                onCycleSpeed()
                                statusPill = "SPEED CHANGED"
                            }
                            .padding(horizontal = 6.dp, vertical = 3.dp)
                    ) {
                        Text(
                            text = speedLabel,
                            color = if (settings.speedMultiplier != 1.0f) VoidBlack else PureWhite,
                            fontSize = 9.5.sp,
                            fontFamily = FontFamily.Monospace,
                            fontWeight = FontWeight.Bold
                        )
                    }

                    IconButton(
                        onClick = {
                            if (paused) EmulatorBridge.nativeResume() else EmulatorBridge.nativePause()
                        },
                        modifier = Modifier.size(31.dp)
                    ) {
                        Icon(
                            if (paused) Icons.Default.PlayArrow else GuntherIcons.Pause,
                            contentDescription = "Pause/Resume",
                            tint = PureWhite,
                            modifier = Modifier.size(18.dp)
                        )
                    }
                    IconButton(
                        onClick = { EmulatorBridge.nativeStepOnce() },
                        modifier = Modifier.size(31.dp)
                    ) {
                        Icon(GuntherIcons.SkipNext, contentDescription = "Step", tint = TextMuted, modifier = Modifier.size(18.dp))
                    }
                    // Time-Travel Rewind button with count badge
                    Box(contentAlignment = Alignment.Center) {
                        IconButton(
                            onClick = {
                                val err = EmulatorBridge.nativeRewind(1)
                                val left = EmulatorBridge.nativeGetRewindCount()
                                statusPill = if (err.isEmpty()) "REWOUND ($left LEFT)" else err.uppercase()
                            },
                            modifier = Modifier.size(31.dp)
                        ) {
                            Icon(
                                GuntherIcons.Rewind,
                                contentDescription = "Rewind",
                                tint = if (telemetry.rewindCount > 0) PureWhite else ZincDim,
                                modifier = Modifier.size(18.dp)
                            )
                        }
                    }
                    IconButton(
                        onClick = {
                            scope.launch {
                                saveThumbnailQuietly()
                                val err = withContext(Dispatchers.IO) { EmulatorBridge.nativeSaveState(statePath) }
                                statusPill = if (err.isEmpty()) "STATE SAVED" else "SAVE ERR: $err"
                            }
                        },
                        modifier = Modifier.size(31.dp)
                    ) {
                        Icon(GuntherIcons.Save, contentDescription = "Save State", tint = OffWhite, modifier = Modifier.size(17.dp))
                    }
                    IconButton(
                        onClick = {
                            scope.launch {
                                val err = withContext(Dispatchers.IO) { EmulatorBridge.nativeLoadState(statePath) }
                                statusPill = if (err.isEmpty()) "STATE LOADED" else "LOAD ERR: $err"
                            }
                        },
                        modifier = Modifier.size(31.dp)
                    ) {
                        Icon(GuntherIcons.Restore, contentDescription = "Load State", tint = OffWhite, modifier = Modifier.size(17.dp))
                    }
                    IconButton(
                        onClick = {
                            scope.launch {
                                saveThumbnailQuietly()
                                statusPill = "SNAPSHOT SAVED"
                            }
                        },
                        modifier = Modifier.size(31.dp)
                    ) {
                        Icon(GuntherIcons.Camera, contentDescription = "Screenshot", tint = TextMuted, modifier = Modifier.size(16.dp))
                    }
                    IconButton(
                        onClick = { EmulatorBridge.nativeReset() },
                        modifier = Modifier.size(31.dp)
                    ) {
                        Icon(Icons.Default.Refresh, contentDescription = "Reset", tint = OffWhite, modifier = Modifier.size(17.dp))
                    }
                    IconButton(
                        onClick = onToggleTouchControls,
                        modifier = Modifier.size(31.dp)
                    ) {
                        Icon(
                            GuntherIcons.Gamepad,
                            contentDescription = "Controls",
                            tint = if (settings.showTouchControls) PureWhite else ZincDim,
                            modifier = Modifier.size(17.dp)
                        )
                    }
                    IconButton(
                        onClick = { showDebugger = !showDebugger },
                        modifier = Modifier.size(31.dp)
                    ) {
                        Icon(
                            GuntherIcons.BugReport,
                            contentDescription = "HUD",
                            tint = if (showDebugger) PureWhite else ZincDim,
                            modifier = Modifier.size(17.dp)
                        )
                    }
                }
            }
            Box(
                modifier = Modifier
                    .fillMaxWidth()
                    .height(1.dp)
                    .background(Hairline)
            )
        }

        // Monochrome transient status pill
        if (statusPill != null) {
            Box(
                modifier = Modifier
                    .align(Alignment.TopCenter)
                    .padding(top = 56.dp)
                    .clip(RoundedCornerShape(6.dp))
                    .background(PureWhite)
                    .padding(horizontal = 14.dp, vertical = 5.dp)
            ) {
                Text(
                    text = statusPill ?: "",
                    color = VoidBlack,
                    fontSize = 10.sp,
                    letterSpacing = 1.sp,
                    fontFamily = FontFamily.Monospace,
                    fontWeight = FontWeight.Bold
                )
            }
        }

        // Monochrome error/fault alert box
        val errMsg = errorBanner ?: telemetry.fault.ifEmpty { null }
        if (errMsg != null) {
            Column(
                modifier = Modifier
                    .align(Alignment.Center)
                    .padding(24.dp)
                    .clip(RoundedCornerShape(12.dp))
                    .background(Color(0xF009090B))
                    .border(1.5.dp, PureWhite, RoundedCornerShape(12.dp))
                    .padding(16.dp),
                verticalArrangement = Arrangement.spacedBy(8.dp)
            ) {
                Text(
                    text = "RUNTIME ALERT",
                    color = PureWhite,
                    fontSize = 10.sp,
                    letterSpacing = 2.sp,
                    fontFamily = FontFamily.Monospace,
                    fontWeight = FontWeight.Bold
                )
                Text(text = errMsg, color = OffWhite, fontSize = 12.sp, fontFamily = FontFamily.Monospace)
                if (telemetry.rewindCount > 0) {
                    Button(
                        onClick = {
                            val err = EmulatorBridge.nativeRewind(1)
                            statusPill = if (err.isEmpty()) "RECOVERED VIA REWIND" else err.uppercase()
                        },
                        colors = ButtonDefaults.buttonColors(containerColor = PureWhite, contentColor = VoidBlack),
                        shape = RoundedCornerShape(8.dp)
                    ) {
                        Text("RECOVER VIA REWIND", fontSize = 11.sp, fontWeight = FontWeight.Bold)
                    }
                }
            }
        }

        // Live monochrome HUD with sparkline profiler
        if (showDebugger) {
            Column(
                modifier = Modifier
                    .align(Alignment.TopEnd)
                    .padding(top = 54.dp, end = 8.dp)
                    .width(300.dp)
                    .heightIn(max = 390.dp)
                    .clip(RoundedCornerShape(12.dp))
                    .background(Color(0xEB050505))
                    .border(1.dp, HairlineStrong, RoundedCornerShape(12.dp))
                    .verticalScroll(rememberScrollState())
                    .padding(10.dp),
                verticalArrangement = Arrangement.spacedBy(6.dp)
            ) {
                Row(
                    modifier = Modifier.fillMaxWidth(),
                    horizontalArrangement = Arrangement.SpaceBetween
                ) {
                    Text("TELEMETRY", color = PureWhite, fontSize = 10.sp, letterSpacing = 1.6.sp, fontFamily = FontFamily.Monospace, fontWeight = FontWeight.Bold)
                    Text("SCORE ${telemetry.stability}/100", color = OffWhite, fontSize = 9.5.sp, fontFamily = FontFamily.Monospace)
                }

                // Live rolling monochrome sparklines!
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
                        "PM4  ${telemetry.pm4Packets} pkts | draws ${telemetry.drawCalls} | prims ${telemetry.primitives}\n" +
                        "LAST ${telemetry.lastPm4Op} | rwnd ${telemetry.rewindCount} (${telemetry.rewindKB} KiB)\n" +
                        "HLE  ${telemetry.hleCalls} | stubs ${telemetry.stubHits} | mem ${telemetry.memKB} KiB",
                    color = OffWhite,
                    fontSize = 9.5.sp,
                    fontFamily = FontFamily.Monospace,
                    lineHeight = 13.sp
                )
                Box(modifier = Modifier.fillMaxWidth().height(1.dp).background(Hairline))
                Text("x86-64 REGISTERS", color = PureWhite, fontSize = 9.5.sp, letterSpacing = 1.4.sp, fontFamily = FontFamily.Monospace, fontWeight = FontWeight.Bold)
                Text(
                    text = "RIP ${telemetry.rip}\nRSP ${telemetry.rsp}\n" +
                        "RAX ${telemetry.rax}\nRBX ${telemetry.rbx}\n" +
                        "RDI ${telemetry.rdi}\nRSI ${telemetry.rsi}\n" +
                        "> ${telemetry.disasm}",
                    color = TextMuted,
                    fontSize = 9.sp,
                    fontFamily = FontFamily.Monospace,
                    lineHeight = 12.sp
                )
                if (hleTrace.isNotEmpty()) {
                    Box(modifier = Modifier.fillMaxWidth().height(1.dp).background(Hairline))
                    Text("RECENT HLE / NID", color = PureWhite, fontSize = 9.5.sp, letterSpacing = 1.4.sp, fontFamily = FontFamily.Monospace, fontWeight = FontWeight.Bold)
                    Text(
                        text = hleTrace,
                        color = OffWhite,
                        fontSize = 8.5.sp,
                        fontFamily = FontFamily.Monospace,
                        lineHeight = 11.5.sp
                    )
                }
                if (logsText.isNotEmpty()) {
                    Box(modifier = Modifier.fillMaxWidth().height(1.dp).background(Hairline))
                    Text("LOGS", color = PureWhite, fontSize = 9.5.sp, letterSpacing = 1.4.sp, fontFamily = FontFamily.Monospace, fontWeight = FontWeight.Bold)
                    Text(
                        text = logsText,
                        color = ZincDim,
                        fontSize = 8.5.sp,
                        fontFamily = FontFamily.Monospace,
                        lineHeight = 11.sp
                    )
                }
            }
        }
    }
}
