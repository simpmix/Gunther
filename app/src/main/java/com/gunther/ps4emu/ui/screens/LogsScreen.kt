package com.gunther.ps4emu.ui.screens

import androidx.compose.foundation.background
import androidx.compose.foundation.border
import androidx.compose.foundation.clickable
import androidx.compose.foundation.layout.*
import androidx.compose.foundation.lazy.LazyColumn
import androidx.compose.foundation.lazy.itemsIndexed
import androidx.compose.foundation.lazy.rememberLazyListState
import androidx.compose.material3.OutlinedTextField
import androidx.compose.material3.OutlinedTextFieldDefaults
import androidx.compose.material3.Text
import androidx.compose.runtime.*
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.draw.clip
import androidx.compose.ui.draw.drawBehind
import androidx.compose.ui.geometry.Offset
import androidx.compose.ui.graphics.Color
import androidx.compose.ui.graphics.RectangleShape
import androidx.compose.ui.platform.LocalClipboardManager
import androidx.compose.ui.text.AnnotatedString
import androidx.compose.ui.text.font.FontFamily
import androidx.compose.ui.text.font.FontWeight
import androidx.compose.ui.unit.dp
import androidx.compose.ui.unit.sp
import com.gunther.ps4emu.native.EmulatorBridge
import com.gunther.ps4emu.ui.components.ValkyrieEmblem
import com.gunther.ps4emu.ui.components.ValkyrieState
import com.gunther.ps4emu.ui.theme.*
import kotlinx.coroutines.delay

private fun isWarnOrErrLine(line: String): Boolean =
    line.contains("[WARN]", ignoreCase = true) ||
        line.contains("[ERROR]", ignoreCase = true) ||
        line.contains("[ERR]", ignoreCase = true) ||
        line.contains("FAULT", ignoreCase = true)

private enum class LogFilter(val label: String) {
    ALL("ALL"),
    GPU("GPU/VK"),
    JIT("JIT"),
    HLE("HLE"),
    WARN_ERR("ERR/W"),
    STDOUT("OUT")
}

@Composable
fun LogsScreen() {
    val palette = P
    var filter by remember { mutableStateOf(LogFilter.ALL) }
    var search by remember { mutableStateOf("") }
    var autoScroll by remember { mutableStateOf(true) }
    var rawLogs by remember { mutableStateOf("") }
    var rawHle by remember { mutableStateOf("") }
    var rawStdout by remember { mutableStateOf("") }
    var notice by remember { mutableStateOf<String?>(null) }

    val clipboard = LocalClipboardManager.current
    val listState = rememberLazyListState()

    LaunchedEffect(notice) {
        if (notice != null) {
            delay(1400)
            notice = null
        }
    }

    LaunchedEffect(Unit) {
        while (true) {
            rawLogs = EmulatorBridge.nativeGetLogsText(240)
            rawHle = EmulatorBridge.nativeGetHleTraceText(120)
            rawStdout = EmulatorBridge.nativeGetStdoutText()
            delay(400)
        }
    }

    val lines = remember(filter, search, rawLogs, rawHle, rawStdout) {
        val base = when (filter) {
            LogFilter.ALL -> rawLogs.lines()
            LogFilter.GPU -> rawLogs.lines().filter {
                it.contains("[gpu]", ignoreCase = true) ||
                    it.contains("vulkan", ignoreCase = true) ||
                    it.contains("spir", ignoreCase = true) ||
                    it.contains("gcn", ignoreCase = true) ||
                    it.contains("shader", ignoreCase = true) ||
                    it.contains("tex", ignoreCase = true) ||
                    it.contains("pm4", ignoreCase = true) ||
                    it.contains("video", ignoreCase = true)
            }
            LogFilter.JIT -> rawLogs.lines().filter {
                it.contains("[jit]", ignoreCase = true) ||
                    it.contains("dynir", ignoreCase = true) ||
                    it.contains("aarch64", ignoreCase = true)
            }
            LogFilter.HLE -> rawHle.lines()
            LogFilter.WARN_ERR -> rawLogs.lines().filter(::isWarnOrErrLine)
            LogFilter.STDOUT -> rawStdout.lines()
        }.filter { it.isNotBlank() }

        val q = search.trim()
        if (q.isEmpty()) base else base.filter { it.contains(q, ignoreCase = true) }
    }

    val warnErrCount = remember(rawLogs) {
        rawLogs.lines().count(::isWarnOrErrLine)
    }

    LaunchedEffect(lines.size, autoScroll) {
        if (autoScroll && lines.isNotEmpty()) {
            listState.animateScrollToItem(lines.size - 1)
        }
    }

    Box(
        modifier = Modifier
            .fillMaxSize()
            .background(palette.bg)
    ) {
        PersonaBackdrop()

        Column(
            modifier = Modifier
                .fillMaxSize()
                .padding(horizontal = 14.dp, vertical = 14.dp),
            verticalArrangement = Arrangement.spacedBy(10.dp)
        ) {
            // Masthead with cutout title plate + starburst alert badge
            Row(
                modifier = Modifier.fillMaxWidth(),
                horizontalArrangement = Arrangement.SpaceBetween,
                verticalAlignment = Alignment.CenterVertically
            ) {
                Column(verticalArrangement = Arrangement.spacedBy(5.dp)) {
                    Box(
                        modifier = Modifier
                            .clip(SlantRectShape(5.dp))
                            .background(palette.yellow)
                            .padding(horizontal = 8.dp, vertical = 2.dp)
                    ) {
                        Text(
                            text = "03 // LIVE CONSOLE",
                            style = MonoTabularStyle,
                            color = palette.inkDark,
                            fontSize = 8.5.sp,
                            fontWeight = FontWeight.Black,
                            letterSpacing = 1.2.sp
                        )
                    }
                    PersonaTitlePlate(
                        text = "LOGS",
                        fontSize = 21.sp,
                        accentIndex = 1,
                        invertedStart = true
                    )
                }
                Row(horizontalArrangement = Arrangement.spacedBy(6.dp), verticalAlignment = Alignment.CenterVertically) {
                    if (notice != null) {
                        StarburstBadge(
                            text = notice ?: "",
                            backgroundColor = palette.cyan,
                            textColor = palette.inkDark,
                            rotationDeg = -6f
                        )
                    }
                    if (warnErrCount > 0) {
                        StarburstBadge(
                            text = "$warnErrCount!",
                            backgroundColor = palette.danger,
                            textColor = Color.White,
                            rotationDeg = 8f,
                            modifier = Modifier.clickable { filter = LogFilter.WARN_ERR }
                        )
                    }
                    Box(
                        modifier = Modifier
                            .clip(SlantRectShape(5.dp))
                            .background(palette.inkDark)
                            .border(1.4.dp, palette.cyan, SlantRectShape(5.dp))
                            .padding(horizontal = 8.dp, vertical = 4.dp)
                    ) {
                        Text(
                            text = "${lines.size} LN",
                            style = MonoTabularStyle,
                            color = palette.cyan,
                            fontSize = 9.sp,
                            fontWeight = FontWeight.Black
                        )
                    }
                }
            }

            PersonaSlashDivider(height = 4.dp, stripeColor = palette.yellow, baseColor = palette.inkDark)

            // Skewed color-coded filter tabs
            Row(
                modifier = Modifier.fillMaxWidth(),
                horizontalArrangement = Arrangement.spacedBy(3.dp)
            ) {
                LogFilter.entries.forEach { f ->
                    val accent = when (f) {
                        LogFilter.ALL -> palette.ink
                        LogFilter.GPU -> palette.cyan
                        LogFilter.JIT -> palette.magenta
                        LogFilter.HLE -> palette.yellow
                        LogFilter.WARN_ERR -> palette.danger
                        LogFilter.STDOUT -> palette.primary
                    }
                    PersonaTabChip(
                        label = f.label,
                        selected = filter == f,
                        activeColor = accent,
                        fontSize = 7.8.sp,
                        verticalPadding = 7.dp,
                        horizontalPadding = 2.dp,
                        slantDp = 4.dp,
                        modifier = Modifier.weight(1f),
                        onClick = { filter = f }
                    )
                }
            }

            // Search bar
            OutlinedTextField(
                value = search,
                onValueChange = { search = it },
                placeholder = { Text("FILTER SUBSTRING...", style = MonoTabularStyle, fontSize = 10.sp, color = palette.textDim) },
                singleLine = true,
                textStyle = MonoTabularStyle.copy(color = palette.ink, fontSize = 11.sp, fontWeight = FontWeight.Bold),
                colors = OutlinedTextFieldDefaults.colors(
                    focusedBorderColor = palette.yellow,
                    unfocusedBorderColor = palette.ink,
                    focusedContainerColor = palette.inkDark,
                    unfocusedContainerColor = palette.inkDark.copy(alpha = 0.92f),
                    cursorColor = palette.cyan
                ),
                shape = RectangleShape,
                modifier = Modifier.fillMaxWidth()
            )

            // Action strip
            Row(
                modifier = Modifier.fillMaxWidth(),
                horizontalArrangement = Arrangement.spacedBy(8.dp),
                verticalAlignment = Alignment.CenterVertically
            ) {
                PersonaActionButton(
                    label = if (autoScroll) "FOLLOW: ON" else "FOLLOW: OFF",
                    backgroundColor = if (autoScroll) palette.cyan else palette.surface,
                    contentColor = if (autoScroll) palette.inkDark else palette.ink,
                    borderColor = if (autoScroll) palette.ink else palette.borderStrong,
                    verticalPadding = 6.dp,
                    fontSize = 8.5.sp,
                    onClick = { autoScroll = !autoScroll }
                )
                PersonaActionButton(
                    label = "COPY ALL",
                    backgroundColor = palette.inkDark,
                    contentColor = palette.yellow,
                    borderColor = palette.yellow,
                    verticalPadding = 6.dp,
                    fontSize = 8.5.sp,
                    onClick = {
                        val payload = lines.joinToString("\n")
                        if (payload.isNotEmpty()) {
                            clipboard.setText(AnnotatedString(payload))
                            notice = "COPIED"
                        }
                    }
                )
                PersonaActionButton(
                    label = "CLEAR",
                    backgroundColor = palette.danger,
                    contentColor = Color.White,
                    borderColor = palette.ink,
                    verticalPadding = 6.dp,
                    fontSize = 8.5.sp,
                    onClick = {
                        EmulatorBridge.nativeClearLogs()
                        rawLogs = ""
                        notice = "CLEARED"
                    }
                )
            }

            // High-contrast comic-bordered terminal viewport
            Box(
                modifier = Modifier
                    .weight(1f)
                    .fillMaxWidth()
                    .drawBehind {
                        drawRect(palette.primary, Offset(4.dp.toPx(), 4.dp.toPx()), size)
                    }
                    .background(palette.inkDark.copy(alpha = 0.96f))
                    .border(2.dp, palette.ink)
            ) {
                if (lines.isEmpty()) {
                    Column(
                        modifier = Modifier.align(Alignment.Center).padding(24.dp),
                        horizontalAlignment = Alignment.CenterHorizontally,
                        verticalArrangement = Arrangement.spacedBy(10.dp)
                    ) {
                        ValkyrieEmblem(
                            state = if (filter == LogFilter.WARN_ERR) ValkyrieState.NOMINAL else ValkyrieState.PAUSED,
                            size = 80.dp
                        )
                        Text(
                            text = when (filter) {
                                LogFilter.STDOUT -> "NO STDOUT STREAM YET"
                                LogFilter.WARN_ERR -> "CLEAN BUFFER // 0 FAULTS"
                                LogFilter.GPU -> "NO GPU / VULKAN EVENTS YET"
                                LogFilter.JIT -> "NO JIT COMPILER EVENTS YET"
                                LogFilter.HLE -> "NO HLE CALLS RECORDED"
                                LogFilter.ALL -> "LOG BUFFER EMPTY"
                            },
                            style = MonoTabularStyle,
                            color = palette.cyan,
                            fontSize = 10.sp,
                            fontWeight = FontWeight.Black,
                            letterSpacing = 1.sp
                        )
                    }
                } else {
                    LazyColumn(
                        state = listState,
                        modifier = Modifier
                            .fillMaxSize()
                            .padding(horizontal = 8.dp, vertical = 6.dp),
                        verticalArrangement = Arrangement.spacedBy(2.dp)
                    ) {
                        itemsIndexed(lines) { idx, line ->
                            val isErr = line.contains("[ERROR]", ignoreCase = true) || line.contains("[ERR]", ignoreCase = true) || line.contains("FAULT", ignoreCase = true)
                            val isWarn = line.contains("[WARN]", ignoreCase = true)
                            val isGpu = !isErr && !isWarn && (line.contains("[gpu]", ignoreCase = true) || line.contains("vulkan", ignoreCase = true) || line.contains("spir", ignoreCase = true))
                            val isJit = !isErr && !isWarn && (line.contains("[jit]", ignoreCase = true) || line.contains("dynir", ignoreCase = true))

                            val rowBg = when {
                                isErr -> palette.danger
                                isWarn -> palette.yellow.copy(alpha = 0.22f)
                                idx % 2 == 1 -> palette.surface.copy(alpha = 0.6f)
                                else -> Color.Transparent
                            }
                            val textColor = when {
                                isErr -> Color.White
                                isWarn -> palette.yellow
                                isGpu -> palette.cyan
                                isJit -> palette.magenta
                                else -> palette.ink.copy(alpha = 0.9f)
                            }
                            Row(
                                modifier = Modifier
                                    .fillMaxWidth()
                                    .background(rowBg)
                                    .padding(horizontal = 5.dp, vertical = 2.dp),
                                verticalAlignment = Alignment.Top
                            ) {
                                Text(
                                    text = "%03d".format((idx + 1) % 1000),
                                    style = MonoTabularStyle,
                                    color = if (isErr) Color.White.copy(alpha = 0.8f) else palette.textDim,
                                    fontSize = 8.5.sp,
                                    modifier = Modifier.width(24.dp)
                                )
                                Text(
                                    text = line,
                                    style = MonoTabularStyle,
                                    color = textColor,
                                    fontSize = 9.5.sp,
                                    fontWeight = if (isErr || isWarn) FontWeight.Black else FontWeight.Medium,
                                    lineHeight = 13.sp,
                                    fontFamily = FontFamily.Monospace
                                )
                            }
                        }
                    }
                }
            }
        }
    }
}
