package com.gunther.ps4emu.ui.screens

import androidx.compose.foundation.background
import androidx.compose.foundation.border
import androidx.compose.foundation.clickable
import androidx.compose.foundation.layout.*
import androidx.compose.foundation.lazy.LazyColumn
import androidx.compose.foundation.lazy.itemsIndexed
import androidx.compose.foundation.lazy.rememberLazyListState
import androidx.compose.foundation.shape.RoundedCornerShape
import androidx.compose.material3.OutlinedTextField
import androidx.compose.material3.OutlinedTextFieldDefaults
import androidx.compose.material3.Text
import androidx.compose.runtime.*
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.draw.clip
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
            .background(VoidBlack)
    ) {
        BlueprintDotGrid(dotColor = ColorDotSubtle)

        Column(
            modifier = Modifier
                .fillMaxSize()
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
                        text = "03 // LIVE CONSOLE",
                        style = MonoTabularStyle,
                        color = ZincDim,
                        fontSize = 10.sp,
                        letterSpacing = 1.8.sp
                    )
                    Text(
                        text = "RUNTIME LOGS",
                        color = PureWhite,
                        fontSize = 21.sp,
                        fontWeight = FontWeight.Black,
                        letterSpacing = 1.5.sp
                    )
                }
                Row(horizontalArrangement = Arrangement.spacedBy(6.dp), verticalAlignment = Alignment.CenterVertically) {
                    if (notice != null) {
                        Box(
                            modifier = Modifier
                                .clip(RoundedCornerShape(RadiusBadge))
                                .background(PureWhite)
                                .padding(horizontal = 7.dp, vertical = 3.dp)
                        ) {
                            Text(notice ?: "", style = MonoTabularStyle, color = VoidBlack, fontSize = 9.sp, fontWeight = FontWeight.Bold)
                        }
                    }
                    if (warnErrCount > 0) {
                        Box(
                            modifier = Modifier
                                .clip(RoundedCornerShape(RadiusBadge))
                                .background(PureWhite)
                                .clickable { filter = LogFilter.WARN_ERR }
                                .padding(horizontal = 6.dp, vertical = 3.dp)
                        ) {
                            Text(
                                text = "$warnErrCount!",
                                style = MonoTabularStyle,
                                color = VoidBlack,
                                fontSize = 9.sp,
                                fontWeight = FontWeight.Black
                            )
                        }
                    }
                    Box(
                        modifier = Modifier
                            .clip(RoundedCornerShape(RadiusBadge))
                            .border(1.dp, HairlineStrong, RoundedCornerShape(RadiusBadge))
                            .padding(horizontal = 7.dp, vertical = 3.dp)
                    ) {
                        Text(
                            text = "${lines.size} LN",
                            style = MonoTabularStyle,
                            color = OffWhite,
                            fontSize = 9.5.sp,
                            fontWeight = FontWeight.Bold
                        )
                    }
                }
            }

            // Sharp hairline divider
            Box(Modifier.fillMaxWidth().height(1.dp).background(Hairline))

            // Segmented filter tabs
            Row(
                modifier = Modifier
                    .fillMaxWidth()
                    .border(1.dp, HairlineStrong, RoundedCornerShape(RadiusControl)),
                horizontalArrangement = Arrangement.spacedBy(0.dp)
            ) {
                LogFilter.entries.forEachIndexed { idx, f ->
                    val sel = filter == f
                    Box(
                        modifier = Modifier
                            .weight(1f)
                            .background(if (sel) PureWhite else SurfaceCard)
                            .clickable { filter = f }
                            .padding(vertical = 8.dp),
                        contentAlignment = Alignment.Center
                    ) {
                        Text(
                            text = f.label,
                            style = MonoTabularStyle,
                            color = if (sel) VoidBlack else TextMuted,
                            fontSize = 8.5.sp,
                            fontWeight = FontWeight.Bold,
                            letterSpacing = 0.2.sp,
                            maxLines = 1
                        )
                    }
                    if (idx < LogFilter.entries.lastIndex) {
                        Box(Modifier.width(1.dp).height(30.dp).background(HairlineStrong))
                    }
                }
            }

            // Search + actions row
            Row(
                modifier = Modifier.fillMaxWidth(),
                horizontalArrangement = Arrangement.spacedBy(6.dp),
                verticalAlignment = Alignment.CenterVertically
            ) {
                OutlinedTextField(
                    value = search,
                    onValueChange = { search = it },
                    placeholder = { Text("FILTER SUBSTRING...", style = MonoTabularStyle, fontSize = 10.sp, color = ZincDim) },
                    singleLine = true,
                    textStyle = MonoTabularStyle.copy(color = PureWhite, fontSize = 11.sp),
                    colors = OutlinedTextFieldDefaults.colors(
                        focusedBorderColor = PureWhite,
                        unfocusedBorderColor = Hairline,
                        focusedContainerColor = CarbonBg,
                        unfocusedContainerColor = CarbonBg,
                        cursorColor = PureWhite
                    ),
                    shape = RoundedCornerShape(RadiusControl),
                    modifier = Modifier.weight(1f)
                )
            }

            // Action strip
            Row(
                modifier = Modifier.fillMaxWidth(),
                horizontalArrangement = Arrangement.spacedBy(6.dp),
                verticalAlignment = Alignment.CenterVertically
            ) {
                LogActionButton(
                    label = if (autoScroll) "FOLLOW: ON" else "FOLLOW: OFF",
                    active = autoScroll,
                    onClick = { autoScroll = !autoScroll }
                )
                LogActionButton(
                    label = "COPY ALL",
                    active = false,
                    onClick = {
                        val payload = lines.joinToString("\n")
                        if (payload.isNotEmpty()) {
                            clipboard.setText(AnnotatedString(payload))
                            notice = "COPIED"
                        }
                    }
                )
                LogActionButton(
                    label = "CLEAR",
                    active = false,
                    onClick = {
                        EmulatorBridge.nativeClearLogs()
                        rawLogs = ""
                        notice = "CLEARED"
                    }
                )
            }

            // Terminal viewport
            Box(
                modifier = Modifier
                    .weight(1f)
                    .fillMaxWidth()
                    .background(CarbonBg)
                    .border(1.dp, HairlineStrong, RoundedCornerShape(RadiusPanel))
            ) {
                if (lines.isEmpty()) {
                    Column(
                        modifier = Modifier.align(Alignment.Center).padding(24.dp),
                        horizontalAlignment = Alignment.CenterHorizontally,
                        verticalArrangement = Arrangement.spacedBy(10.dp)
                    ) {
                        ValkyrieEmblem(
                            state = if (filter == LogFilter.WARN_ERR) ValkyrieState.NOMINAL else ValkyrieState.PAUSED,
                            size = 76.dp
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
                            color = TextMuted,
                            fontSize = 10.sp,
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
                            val isErr = line.contains("[ERROR]", ignoreCase = true) || line.contains("FAULT", ignoreCase = true)
                            val isWarn = line.contains("[WARN]", ignoreCase = true)
                            Row(
                                modifier = Modifier
                                    .fillMaxWidth()
                                    .background(if (isErr) PureWhite else if (idx % 2 == 1) SurfaceCard.copy(alpha = 0.45f) else androidx.compose.ui.graphics.Color.Transparent)
                                    .border(
                                        width = if (isWarn && !isErr) 0.5.dp else 0.dp,
                                        color = if (isWarn && !isErr) HairlineStrong else androidx.compose.ui.graphics.Color.Transparent
                                    )
                                    .padding(horizontal = 5.dp, vertical = 2.dp),
                                verticalAlignment = Alignment.Top
                            ) {
                                Text(
                                    text = "%03d".format((idx + 1) % 1000),
                                    style = MonoTabularStyle,
                                    color = if (isErr) VoidBlack.copy(alpha = 0.55f) else ZincDim,
                                    fontSize = 8.5.sp,
                                    modifier = Modifier.width(24.dp)
                                )
                                Text(
                                    text = line,
                                    style = MonoTabularStyle,
                                    color = if (isErr) VoidBlack else if (isWarn) PureWhite else OffWhite,
                                    fontSize = 9.5.sp,
                                    fontWeight = if (isErr || isWarn) FontWeight.Bold else FontWeight.Normal,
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

private val ColorDotSubtle = androidx.compose.ui.graphics.Color(0xFF1A1A1E)

@Composable
private fun LogActionButton(
    label: String,
    active: Boolean,
    onClick: () -> Unit
) {
    Box(
        modifier = Modifier
            .clip(RoundedCornerShape(RadiusControl))
            .background(if (active) PureWhite else SurfaceCard)
            .border(1.dp, if (active) PureWhite else HairlineStrong, RoundedCornerShape(RadiusControl))
            .clickable { onClick() }
            .padding(horizontal = 10.dp, vertical = 5.dp)
    ) {
        Text(
            text = label,
            style = MonoTabularStyle,
            color = if (active) VoidBlack else OffWhite,
            fontSize = 9.5.sp,
            fontWeight = FontWeight.Bold,
            letterSpacing = 0.6.sp
        )
    }
}
