package com.gunther.ps4emu.ui.screens

import android.app.Activity
import android.view.SurfaceHolder
import android.view.SurfaceView
import androidx.core.view.WindowCompat
import androidx.core.view.WindowInsetsCompat
import androidx.core.view.WindowInsetsControllerCompat
import androidx.compose.ui.platform.LocalContext
import androidx.compose.foundation.background
import androidx.compose.foundation.border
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
import androidx.compose.ui.text.font.FontFamily
import androidx.compose.ui.text.font.FontWeight
import androidx.compose.ui.unit.dp
import androidx.compose.ui.unit.sp
import androidx.compose.ui.viewinterop.AndroidView
import com.gunther.ps4emu.native.EmulatorBridge
import com.gunther.ps4emu.native.EmulatorSettings
import com.gunther.ps4emu.native.Telemetry
import com.gunther.ps4emu.ui.components.DualShockOverlay
import com.gunther.ps4emu.ui.theme.*
import kotlinx.coroutines.delay

@Composable
fun EmulatorScreen(
    settings: EmulatorSettings,
    activeTitle: String,
    errorBanner: String?,
    onBackToLibrary: () -> Unit,
    onToggleTouchControls: () -> Unit
) {
    var telemetry by remember { mutableStateOf(Telemetry()) }
    var showDebugger by remember { mutableStateOf(false) }
    var hleTrace by remember { mutableStateOf("") }
    var logsText by remember { mutableStateOf("") }
    var paused by remember { mutableStateOf(false) }

    val context = LocalContext.current
    val statePath = remember(activeTitle) {
        val safe = activeTitle.replace(Regex("[^A-Za-z0-9_-]"), "_").ifEmpty { "slot0" }
        "${context.filesDir.absolutePath}/${safe}.gstate"
    }
    var statusPill by remember { mutableStateOf<String?>(null) }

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
            delay(1800)
            statusPill = null
        }
    }

    LaunchedEffect(Unit) {
        while (true) {
            telemetry = Telemetry.fromJson(EmulatorBridge.nativeGetTelemetryJson())
            paused = (telemetry.state == 2)
            if (showDebugger) {
                hleTrace = EmulatorBridge.nativeGetHleTraceText(10)
                logsText = EmulatorBridge.nativeGetLogsText(14)
            }
            delay(200)
        }
    }

    val lightBarColor = Color(
        red = telemetry.lbR.coerceIn(0, 255),
        green = telemetry.lbG.coerceIn(0, 255),
        blue = telemetry.lbB.coerceIn(0, 255)
    )

    Box(
        modifier = Modifier
            .fillMaxSize()
            .background(Color.Black)
    ) {
        // Real Vulkan/ANativeWindow surface rendered natively by libgunther.so
        AndroidView(
            modifier = Modifier.fillMaxSize(),
            factory = { ctx ->
                SurfaceView(ctx).apply {
                    holder.addCallback(object : SurfaceHolder.Callback {
                        override fun surfaceCreated(holder: SurfaceHolder) {
                            EmulatorBridge.nativeAttachSurface(holder.surface)
                        }

                        override fun surfaceChanged(holder: SurfaceHolder, format: Int, width: Int, height: Int) {
                            EmulatorBridge.nativeAttachSurface(holder.surface)
                        }

                        override fun surfaceDestroyed(holder: SurfaceHolder) {
                            EmulatorBridge.nativeDetachSurface()
                        }
                    })
                }
            }
        )

        // Translucent DualShock 4 touch controls overlay
        if (settings.showTouchControls) {
            DualShockOverlay(
                opacity = settings.touchOpacity,
                hapticsEnabled = settings.hapticsEnabled,
                lightBarColor = lightBarColor,
                onButtonChange = { mask, down -> EmulatorBridge.nativeSetButton(mask, down) },
                onLeftStickChange = { x, y -> EmulatorBridge.nativeSetSticks(x, y, 128, 128) },
                onRightStickChange = { x, y -> EmulatorBridge.nativeSetSticks(128, 128, x, y) }
            )
        }

        // Top compact control bar
        Row(
            modifier = Modifier
                .fillMaxWidth()
                .align(Alignment.TopCenter)
                .background(Color(0xBB090C16))
                .padding(horizontal = 8.dp, vertical = 4.dp),
            verticalAlignment = Alignment.CenterVertically,
            horizontalArrangement = Arrangement.SpaceBetween
        ) {
            Row(verticalAlignment = Alignment.CenterVertically) {
                IconButton(onClick = onBackToLibrary, modifier = Modifier.size(36.dp)) {
                    Icon(Icons.AutoMirrored.Filled.ArrowBack, contentDescription = "Back", tint = Color.White)
                }
                Column {
                    Text(
                        text = if (activeTitle.isNotEmpty()) activeTitle else telemetry.appName.ifEmpty { "Gunther" },
                        color = TextPrimary,
                        fontSize = 13.sp,
                        fontWeight = FontWeight.Bold
                    )
                    Text(
                        text = "${telemetry.stateLabel} • ${"%.1f".format(telemetry.fps)} FPS • ${"%.2f".format(telemetry.mips)} MIPS • PM4:${telemetry.pm4Packets}",
                        color = if (telemetry.fault.isNotEmpty()) RoseErr else PsCyan,
                        fontSize = 10.sp,
                        fontFamily = FontFamily.Monospace
                    )
                }
            }

            Row(verticalAlignment = Alignment.CenterVertically) {
                IconButton(
                    onClick = {
                        if (paused) EmulatorBridge.nativeResume() else EmulatorBridge.nativePause()
                    },
                    modifier = Modifier.size(34.dp)
                ) {
                    Icon(
                        if (paused) Icons.Default.PlayArrow else GuntherIcons.Pause,
                        contentDescription = "Pause/Resume",
                        tint = Color.White
                    )
                }
                IconButton(
                    onClick = { EmulatorBridge.nativeStepOnce() },
                    modifier = Modifier.size(34.dp)
                ) {
                    Icon(GuntherIcons.SkipNext, contentDescription = "Step", tint = TextMuted)
                }
                IconButton(
                    onClick = {
                        val err = EmulatorBridge.nativeSaveState(statePath)
                        statusPill = if (err.isEmpty()) "State saved" else "Save err: $err"
                    },
                    modifier = Modifier.size(34.dp)
                ) {
                    Icon(GuntherIcons.Save, contentDescription = "Save State", tint = EmeraldOk)
                }
                IconButton(
                    onClick = {
                        val err = EmulatorBridge.nativeLoadState(statePath)
                        statusPill = if (err.isEmpty()) "State loaded" else "Load err: $err"
                    },
                    modifier = Modifier.size(34.dp)
                ) {
                    Icon(GuntherIcons.Restore, contentDescription = "Load State", tint = AmberWarn)
                }
                IconButton(
                    onClick = { EmulatorBridge.nativeReset() },
                    modifier = Modifier.size(34.dp)
                ) {
                    Icon(Icons.Default.Refresh, contentDescription = "Reset", tint = Color.White)
                }
                IconButton(
                    onClick = onToggleTouchControls,
                    modifier = Modifier.size(34.dp)
                ) {
                    Icon(
                        GuntherIcons.Gamepad,
                        contentDescription = "Controls",
                        tint = if (settings.showTouchControls) PsBlue else TextMuted
                    )
                }
                IconButton(
                    onClick = { showDebugger = !showDebugger },
                    modifier = Modifier.size(34.dp)
                ) {
                    Icon(
                        GuntherIcons.BugReport,
                        contentDescription = "HUD",
                        tint = if (showDebugger) EmeraldOk else TextMuted
                    )
                }
            }
        }

        // Transient save/load confirmation pill
        if (statusPill != null) {
            Box(
                modifier = Modifier
                    .align(Alignment.TopCenter)
                    .padding(top = 56.dp)
                    .clip(RoundedCornerShape(20.dp))
                    .background(Color(0xDD112438))
                    .border(1.dp, PsCyan.copy(alpha = 0.6f), RoundedCornerShape(20.dp))
                    .padding(horizontal = 14.dp, vertical = 6.dp)
            ) {
                Text(text = statusPill ?: "", color = TextPrimary, fontSize = 12.sp, fontWeight = FontWeight.SemiBold)
            }
        }

        // Error banner if load or CPU fault happened
        val errMsg = errorBanner ?: telemetry.fault.ifEmpty { null }
        if (errMsg != null) {
            Box(
                modifier = Modifier
                    .align(Alignment.Center)
                    .padding(24.dp)
                    .clip(RoundedCornerShape(14.dp))
                    .background(Color(0xEE2A1215))
                    .border(1.dp, RoseErr, RoundedCornerShape(14.dp))
                    .padding(16.dp)
            ) {
                Text(text = errMsg, color = Color.White, fontSize = 13.sp, fontFamily = FontFamily.Monospace)
            }
        }

        // Toggleable live CPU/GPU/NID debugger HUD overlay
        if (showDebugger) {
            Column(
                modifier = Modifier
                    .align(Alignment.TopEnd)
                    .padding(top = 52.dp, end = 8.dp)
                    .width(290.dp)
                    .heightIn(max = 360.dp)
                    .clip(RoundedCornerShape(12.dp))
                    .background(Color(0xE60B1020))
                    .border(1.dp, PsBlue.copy(alpha = 0.4f), RoundedCornerShape(12.dp))
                    .verticalScroll(rememberScrollState())
                    .padding(10.dp)
            ) {
                Text("LIVE TELEMETRY", color = PsCyan, fontSize = 10.sp, fontWeight = FontWeight.Bold)
                Text(
                    text = "GPU: ${telemetry.vkDevice} (${telemetry.vkApi}${if (telemetry.vkFallback) " SW" else ""})\n" +
                        "Frames: ${telemetry.frames} | Draws: ${telemetry.drawCalls} | Prims: ${telemetry.primitives}\n" +
                        "Last PM4: ${telemetry.lastPm4Op} | Clears: ${telemetry.clearOps}\n" +
                        "HLE Calls: ${telemetry.hleCalls} | Mem: ${telemetry.memKB} KiB | Audio: ${"%.2f".format(telemetry.audioPeak)}",
                    color = TextPrimary,
                    fontSize = 10.sp,
                    fontFamily = FontFamily.Monospace,
                    lineHeight = 13.sp
                )
                Spacer(Modifier.height(6.dp))
                Text("x86-64 REGISTERS", color = EmeraldOk, fontSize = 10.sp, fontWeight = FontWeight.Bold)
                Text(
                    text = "RIP ${telemetry.rip}\nRSP ${telemetry.rsp}\n" +
                        "RAX ${telemetry.rax}\nRBX ${telemetry.rbx}\n" +
                        "RDI ${telemetry.rdi}\nRSI ${telemetry.rsi}\n" +
                        "> ${telemetry.disasm}",
                    color = Color(0xFFCBD5E1),
                    fontSize = 9.5.sp,
                    fontFamily = FontFamily.Monospace,
                    lineHeight = 12.5.sp
                )
                if (hleTrace.isNotEmpty()) {
                    Spacer(Modifier.height(6.dp))
                    Text("RECENT HLE / NID CALLS", color = AmberWarn, fontSize = 10.sp, fontWeight = FontWeight.Bold)
                    Text(
                        text = hleTrace,
                        color = Color(0xFFE2E8F0),
                        fontSize = 9.sp,
                        fontFamily = FontFamily.Monospace,
                        lineHeight = 11.5.sp
                    )
                }
                if (logsText.isNotEmpty()) {
                    Spacer(Modifier.height(6.dp))
                    Text("ENGINE LOGS", color = PsViolet, fontSize = 10.sp, fontWeight = FontWeight.Bold)
                    Text(
                        text = logsText,
                        color = TextMuted,
                        fontSize = 9.sp,
                        fontFamily = FontFamily.Monospace,
                        lineHeight = 11.5.sp
                    )
                }
            }
        }
    }
}
