package com.gunther.ps4emu.ui.screens

import androidx.compose.foundation.background
import androidx.compose.foundation.border
import androidx.compose.foundation.clickable
import androidx.compose.foundation.horizontalScroll
import androidx.compose.foundation.layout.*
import androidx.compose.foundation.rememberScrollState
import androidx.compose.foundation.shape.RoundedCornerShape
import androidx.compose.foundation.verticalScroll
import androidx.compose.material3.Icon
import androidx.compose.material3.OutlinedTextField
import androidx.compose.material3.OutlinedTextFieldDefaults
import androidx.compose.material3.Text
import androidx.compose.runtime.*
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.draw.clip
import androidx.compose.ui.graphics.Color
import androidx.compose.ui.platform.LocalClipboardManager
import androidx.compose.ui.text.AnnotatedString
import androidx.compose.ui.text.font.FontFamily
import androidx.compose.ui.text.font.FontWeight
import androidx.compose.ui.text.style.TextOverflow
import androidx.compose.ui.unit.dp
import androidx.compose.ui.unit.sp
import com.gunther.ps4emu.native.EmulatorBridge
import com.gunther.ps4emu.native.Telemetry
import com.gunther.ps4emu.native.ValkyrieCaps
import com.gunther.ps4emu.ui.components.ValkyrieEmblem
import com.gunther.ps4emu.ui.components.ValkyrieReadouts
import com.gunther.ps4emu.ui.components.ValkyrieState
import com.gunther.ps4emu.ui.theme.*
import kotlinx.coroutines.Dispatchers
import kotlinx.coroutines.delay
import kotlinx.coroutines.launch
import kotlinx.coroutines.withContext

private enum class InspectorTab(val label: String) {
    BINARY("BIN"),
    NID("NID"),
    SHADER("GCN"),
    MEMORY("MEM"),
    DOCTOR("DOC")
}

private data class MemRegionRow(
    val start: String,
    val end: String,
    val sizeKiB: Long,
    val name: String
)

private val PRESET_ORBIS_SYMBOLS = listOf(
    "sceGnmSubmitAndFlipCommandBuffers",
    "sceVideoOutOpen",
    "scePadReadState",
    "sceKernelAllocateDirectMemory",
    "sceAudioOutOutput",
    "sceRtcGetCurrentClock"
)

@Composable
fun InspectorScreen(
    caps: ValkyrieCaps,
    inspectionReport: String,
    onPickFileToInspect: () -> Unit,
    onInspectSamplePkg: () -> Unit
) {
    var activeTab by remember { mutableStateOf(InspectorTab.BINARY) }
    var symbolInput by remember { mutableStateOf("sceGnmSubmitAndFlipCommandBuffers") }
    var gcnMode by remember { mutableStateOf("DISASM") }
    var gcnReport by remember { mutableStateOf("") }
    var glslReport by remember { mutableStateOf("") }
    var spirvReport by remember { mutableStateOf("") }
    var memMapReport by remember { mutableStateOf("") }
    var memMode by remember { mutableStateOf("MAP") }
    var hexAddrInput by remember { mutableStateOf("0x400000") }
    var hexDumpText by remember { mutableStateOf("") }
    var diagReport by remember { mutableStateOf(EmulatorBridge.nativeGetDiagnosticsText()) }
    var benchResult by remember { mutableStateOf("") }
    var benchRunning by remember { mutableStateOf(false) }
    val archInfo = remember { EmulatorBridge.nativeGetArchInfo() }
    var statusNotice by remember { mutableStateOf<String?>(null) }
    val clipboard = LocalClipboardManager.current
    val scope = rememberCoroutineScope()

    fun loadHexAt(raw: String) {
        val clean = raw.trim().removePrefix("0x").removePrefix("0X")
        val addr = clean.toLongOrNull(16)
        hexDumpText = if (addr == null) "INVALID HEX ADDRESS"
        else EmulatorBridge.nativeReadGuestMemoryHex(addr, 128)
    }

    // Live as-you-type SHA-1 Orbis NID calculation
    val nidResult = remember(symbolInput) {
        val trimmed = symbolInput.trim()
        if (trimmed.isEmpty()) "" else EmulatorBridge.nativeComputeNid(trimmed)
    }

    LaunchedEffect(statusNotice) {
        if (statusNotice != null) {
            delay(1500)
            statusNotice = null
        }
    }

    // Parse key-value metadata lines from BIN inspection report
    val parsedSpecs = remember(inspectionReport) {
        inspectionReport.lines()
            .filter { it.contains(':') && !it.trim().startsWith("[") && !it.trim().startsWith("-") }
            .take(8)
            .mapNotNull { line ->
                val idx = line.indexOf(':')
                if (idx <= 0) null
                else line.substring(0, idx).trim() to line.substring(idx + 1).trim()
            }
            .filter { it.first.length <= 18 && it.second.isNotEmpty() }
    }

    // Parse structured Memory Map rows for visual proportional bars
    val parsedMemRegions = remember(memMapReport) {
        val rx = Regex("""(0x[0-9a-fA-F]+)\s+\.\.\s+(0x[0-9a-fA-F]+)\s+\((\d+)\s+KiB\)\s+(.+)""")
        memMapReport.lines().mapNotNull { line ->
            val m = rx.find(line) ?: return@mapNotNull null
            MemRegionRow(
                start = m.groupValues[1],
                end = m.groupValues[2],
                sizeKiB = m.groupValues[3].toLongOrNull() ?: 0L,
                name = m.groupValues[4].trim()
            )
        }
    }

    // Parse Stability Score & Grade from Flight Recorder diagnostics report
    val stabilityScore = remember(diagReport) {
        val rx = Regex("""(?:Stability|Score)[^\d]*(\d{1,3})""", RegexOption.IGNORE_CASE)
        rx.find(diagReport)?.groupValues?.get(1)?.toIntOrNull()?.coerceIn(0, 100) ?: 100
    }
    val gradeLetter = when {
        stabilityScore >= 95 -> "A+"
        stabilityScore >= 85 -> "A"
        stabilityScore >= 70 -> "B"
        stabilityScore >= 50 -> "C"
        stabilityScore >= 30 -> "D"
        else -> "F"
    }
    val docState = when {
        stabilityScore >= 85 -> ValkyrieState.NOMINAL
        stabilityScore >= 70 -> ValkyrieState.IDLE
        stabilityScore >= 40 -> ValkyrieState.PAUSED
        else -> ValkyrieState.FAULT
    }

    Box(modifier = Modifier.fillMaxSize().background(VoidBlack)) {
        BlueprintDotGrid(dotColor = Color(0xFF1A1A1E))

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
                        text = "02 // REVERSE LAB",
                        style = MonoTabularStyle,
                        color = ZincDim,
                        fontSize = 10.sp,
                        letterSpacing = 1.8.sp
                    )
                    Text(
                        text = "INSPECTOR",
                        color = PureWhite,
                        fontSize = 21.sp,
                        fontWeight = FontWeight.Black,
                        letterSpacing = 1.5.sp
                    )
                }
                if (statusNotice != null) {
                    Box(
                        modifier = Modifier
                            .background(PureWhite)
                            .padding(horizontal = 8.dp, vertical = 3.dp)
                    ) {
                        Text(statusNotice ?: "", style = MonoTabularStyle, color = VoidBlack, fontSize = 9.sp, fontWeight = FontWeight.Black)
                    }
                }
            }

            Box(Modifier.fillMaxWidth().height(1.dp).background(Hairline))

            // Sharp segmented hairline tab bar
            Row(
                modifier = Modifier
                    .fillMaxWidth()
                    .border(1.dp, HairlineStrong, RoundedCornerShape(RadiusControl))
            ) {
                InspectorTab.entries.forEachIndexed { idx, tab ->
                    val sel = activeTab == tab
                    Box(
                        modifier = Modifier
                            .weight(1f)
                            .background(if (sel) PureWhite else SurfaceCard)
                            .clickable {
                                activeTab = tab
                                if (tab == InspectorTab.MEMORY) memMapReport = EmulatorBridge.nativeGetMemoryMapText()
                                if (tab == InspectorTab.DOCTOR) diagReport = EmulatorBridge.nativeGetDiagnosticsText()
                                if (tab == InspectorTab.SHADER && gcnReport.isEmpty()) {
                                    gcnReport = EmulatorBridge.nativeAnalyzeSampleGcn()
                                    glslReport = EmulatorBridge.nativeTranslateSampleGcnToGlsl()
                                }
                            }
                            .padding(vertical = 8.dp),
                        contentAlignment = Alignment.Center
                    ) {
                        Text(
                            text = tab.label,
                            style = MonoTabularStyle,
                            color = if (sel) VoidBlack else TextMuted,
                            fontSize = 9.5.sp,
                            fontWeight = FontWeight.Bold,
                            letterSpacing = 0.8.sp
                        )
                    }
                    if (idx < InspectorTab.entries.lastIndex) {
                        Box(Modifier.width(1.dp).height(30.dp).background(HairlineStrong))
                    }
                }
            }

            Column(
                modifier = Modifier
                    .weight(1f)
                    .verticalScroll(rememberScrollState()),
                verticalArrangement = Arrangement.spacedBy(10.dp)
            ) {
                when (activeTab) {
                    InspectorTab.BINARY -> {
                        Row(horizontalArrangement = Arrangement.spacedBy(8.dp)) {
                            LabActionBtn("OPEN ELF / SELF / PKG", inverted = true, modifier = Modifier.weight(1.3f)) {
                                onPickFileToInspect()
                            }
                            LabActionBtn("SAMPLE fPKG", inverted = false, modifier = Modifier.weight(0.9f)) {
                                onInspectSamplePkg()
                            }
                        }

                        if (parsedSpecs.isNotEmpty()) {
                            Column(
                                modifier = Modifier
                                    .fillMaxWidth()
                                    .background(SurfaceCard)
                                    .border(1.dp, HairlineStrong, RoundedCornerShape(RadiusControl))
                            ) {
                                Text(
                                    text = "PARSED HEADER MATRIX",
                                    style = MonoTabularStyle,
                                    color = ZincDim,
                                    fontSize = 8.5.sp,
                                    letterSpacing = 1.2.sp,
                                    modifier = Modifier.padding(horizontal = 10.dp, vertical = 6.dp)
                                )
                                Box(Modifier.fillMaxWidth().height(1.dp).background(Hairline))
                                parsedSpecs.chunked(2).forEach { pair ->
                                    Row(modifier = Modifier.fillMaxWidth()) {
                                        pair.forEachIndexed { ci, (k, v) ->
                                            Column(
                                                modifier = Modifier
                                                    .weight(1f)
                                                    .padding(horizontal = 10.dp, vertical = 6.dp)
                                            ) {
                                                Text(k.uppercase(), style = MonoTabularStyle, color = ZincDim, fontSize = 8.sp)
                                                Text(v, style = MonoTabularStyle, color = PureWhite, fontSize = 10.sp, fontWeight = FontWeight.Bold, maxLines = 1, overflow = TextOverflow.Ellipsis)
                                            }
                                            if (ci == 0 && pair.size == 2) {
                                                Box(Modifier.width(1.dp).height(38.dp).background(Hairline))
                                            }
                                        }
                                        if (pair.size == 1) Spacer(Modifier.weight(1f))
                                    }
                                    Box(Modifier.fillMaxWidth().height(1.dp).background(Hairline))
                                }
                            }
                        }

                        if (inspectionReport.isEmpty()) {
                            EmptyLabCard(ValkyrieState.SCAN, "SELECT AN ELF64, fSELF, PARAM.SFO OR \\x7FCNT PKG.")
                        } else {
                            NumberedCodeBox(
                                title = "RAW PARSER OUTPUT",
                                content = inspectionReport,
                                onCopy = {
                                    clipboard.setText(AnnotatedString(inspectionReport))
                                    statusNotice = "COPIED"
                                }
                            )
                        }
                    }

                    InspectorTab.NID -> {
                        LabPanel("SHA-1 + ORBIS SUFFIX NID CALCULATOR (LIVE)") {
                            OutlinedTextField(
                                value = symbolInput,
                                onValueChange = { symbolInput = it },
                                label = { Text("Orbis Symbol Name", style = MonoTabularStyle, fontSize = 10.sp) },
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

                            // Live huge NID output bar
                            Row(
                                modifier = Modifier
                                    .fillMaxWidth()
                                    .background(PureWhite)
                                    .clickable {
                                        if (nidResult.isNotEmpty()) {
                                            clipboard.setText(AnnotatedString(nidResult))
                                            statusNotice = "NID COPIED"
                                        }
                                    }
                                    .padding(horizontal = 12.dp, vertical = 12.dp),
                                horizontalArrangement = Arrangement.SpaceBetween,
                                verticalAlignment = Alignment.CenterVertically
                            ) {
                                Column {
                                    Text("RESULTING 11-CHAR NID", style = MonoTabularStyle, color = VoidBlack.copy(alpha = 0.6f), fontSize = 8.sp, fontWeight = FontWeight.Bold)
                                    Text(
                                        text = nidResult.ifEmpty { "-----------" },
                                        style = MonoTabularStyle,
                                        color = VoidBlack,
                                        fontSize = 22.sp,
                                        fontWeight = FontWeight.Black,
                                        letterSpacing = 2.sp
                                    )
                                }
                                Icon(GuntherIcons.Copy, contentDescription = "Copy NID", tint = VoidBlack, modifier = Modifier.size(18.dp))
                            }

                            Text("QUICK PRESETS", style = MonoTabularStyle, color = ZincDim, fontSize = 8.5.sp, letterSpacing = 1.2.sp)
                            PRESET_ORBIS_SYMBOLS.forEach { sym ->
                                val active = symbolInput == sym
                                Row(
                                    modifier = Modifier
                                        .fillMaxWidth()
                                        .background(if (active) SurfaceElevated else VoidBlack)
                                        .border(1.dp, if (active) PureWhite else Hairline, RoundedCornerShape(RadiusBadge))
                                        .clickable { symbolInput = sym }
                                        .padding(horizontal = 10.dp, vertical = 6.dp),
                                    horizontalArrangement = Arrangement.SpaceBetween,
                                    verticalAlignment = Alignment.CenterVertically
                                ) {
                                    Text(sym, style = MonoTabularStyle, color = if (active) PureWhite else OffWhite, fontSize = 9.5.sp, maxLines = 1, overflow = TextOverflow.Ellipsis)
                                    Text(if (active) "●" else "›", style = MonoTabularStyle, color = if (active) PureWhite else ZincDim, fontSize = 10.sp)
                                }
                            }
                        }
                    }

                    InspectorTab.SHADER -> {
                        LabPanel("AMD GCN 1.1 -> GLSL 450 / SPIR-V 1.3") {
                            Row(
                                modifier = Modifier
                                    .fillMaxWidth()
                                    .border(1.dp, HairlineStrong, RoundedCornerShape(RadiusBadge))
                            ) {
                                listOf("DISASM", "GLSL 450", "SPIR-V 1.3").forEachIndexed { i, mode ->
                                    val sel = gcnMode == mode
                                    Box(
                                        modifier = Modifier
                                            .weight(1f)
                                            .background(if (sel) PureWhite else VoidBlack)
                                            .clickable {
                                                gcnMode = mode
                                                if (mode == "DISASM" && gcnReport.isEmpty()) gcnReport = EmulatorBridge.nativeAnalyzeSampleGcn()
                                                if (mode == "GLSL 450" && glslReport.isEmpty()) glslReport = EmulatorBridge.nativeTranslateSampleGcnToGlsl()
                                                if (mode == "SPIR-V 1.3" && spirvReport.isEmpty()) spirvReport = EmulatorBridge.nativeCompileSampleGcnToSpirv()
                                            }
                                            .padding(vertical = 7.dp),
                                        contentAlignment = Alignment.Center
                                    ) {
                                        Text(mode, style = MonoTabularStyle, color = if (sel) VoidBlack else OffWhite, fontSize = 9.sp, fontWeight = FontWeight.Bold)
                                    }
                                    if (i < 2) Box(Modifier.width(1.dp).height(28.dp).background(HairlineStrong))
                                }
                            }
                            val textToShow = when (gcnMode) {
                                "DISASM" -> gcnReport.ifEmpty { EmulatorBridge.nativeAnalyzeSampleGcn().also { gcnReport = it } }
                                "GLSL 450" -> glslReport.ifEmpty { EmulatorBridge.nativeTranslateSampleGcnToGlsl().also { glslReport = it } }
                                else -> spirvReport.ifEmpty { EmulatorBridge.nativeCompileSampleGcnToSpirv().also { spirvReport = it } }
                            }
                            NumberedCodeBox(
                                title = when (gcnMode) {
                                    "DISASM" -> "SEA ISLANDS / LIVERPOOL ISA"
                                    "GLSL 450" -> "LIFTED GLSL 450 FRAGMENT"
                                    else -> "BINARY SPIR-V 1.3 (VULKAN 1.1)"
                                },
                                content = textToShow,
                                onCopy = {
                                    clipboard.setText(AnnotatedString(textToShow))
                                    statusNotice = "COPIED"
                                }
                            )
                        }
                    }

                    InspectorTab.MEMORY -> {
                        LabPanel("64-BIT VIRTUAL ADDRESS SPACE & LIVE HEX") {
                            Row(
                                modifier = Modifier
                                    .fillMaxWidth()
                                    .border(1.dp, HairlineStrong, RoundedCornerShape(RadiusBadge))
                            ) {
                                listOf("MAP", "HEX").forEachIndexed { i, mode ->
                                    val sel = memMode == mode
                                    Box(
                                        modifier = Modifier
                                            .weight(1f)
                                            .background(if (sel) PureWhite else VoidBlack)
                                            .clickable {
                                                memMode = mode
                                                if (mode == "MAP") memMapReport = EmulatorBridge.nativeGetMemoryMapText()
                                                else loadHexAt(hexAddrInput)
                                            }
                                            .padding(vertical = 7.dp),
                                        contentAlignment = Alignment.Center
                                    ) {
                                        Text(mode, style = MonoTabularStyle, color = if (sel) VoidBlack else OffWhite, fontSize = 9.5.sp, fontWeight = FontWeight.Bold)
                                    }
                                    if (i == 0) Box(Modifier.width(1.dp).height(28.dp).background(HairlineStrong))
                                }
                            }
                            if (memMode == "MAP") {
                                LabActionBtn("REFRESH REGIONS", inverted = false) {
                                    memMapReport = EmulatorBridge.nativeGetMemoryMapText()
                                }
                                if (parsedMemRegions.isEmpty()) {
                                    EmptyLabCard(ValkyrieState.PAUSED, memMapReport.ifEmpty { "BOOT A TITLE TO INSPECT MAPPED PAGES." })
                                } else {
                                    val maxSize = parsedMemRegions.maxOf { it.sizeKiB }.coerceAtLeast(1L)
                                    parsedMemRegions.forEach { reg ->
                                        val frac = (reg.sizeKiB.toFloat() / maxSize.toFloat()).coerceIn(0.03f, 1f)
                                        Column(
                                            modifier = Modifier
                                                .fillMaxWidth()
                                                .background(VoidBlack)
                                                .border(1.dp, Hairline, RoundedCornerShape(RadiusBadge))
                                                .clickable {
                                                    hexAddrInput = reg.start
                                                    memMode = "HEX"
                                                    loadHexAt(reg.start)
                                                }
                                                .padding(8.dp),
                                            verticalArrangement = Arrangement.spacedBy(4.dp)
                                        ) {
                                            Row(
                                                modifier = Modifier.fillMaxWidth(),
                                                horizontalArrangement = Arrangement.SpaceBetween
                                            ) {
                                                Text(reg.name, style = MonoTabularStyle, color = PureWhite, fontSize = 10.sp, fontWeight = FontWeight.Bold)
                                                Text("${reg.sizeKiB} KiB", style = MonoTabularStyle, color = OffWhite, fontSize = 9.5.sp)
                                            }
                                            Text("${reg.start}  ..  ${reg.end}  [TAP HEX]", style = MonoTabularStyle, color = ZincDim, fontSize = 8.5.sp)
                                            Box(modifier = Modifier.fillMaxWidth().height(5.dp).background(SurfaceElevated)) {
                                                Box(
                                                    modifier = Modifier
                                                        .fillMaxWidth(frac)
                                                        .fillMaxHeight()
                                                        .background(PureWhite)
                                                )
                                            }
                                        }
                                    }
                                }
                            } else {
                                Row(horizontalArrangement = Arrangement.spacedBy(6.dp), verticalAlignment = Alignment.CenterVertically) {
                                    OutlinedTextField(
                                        value = hexAddrInput,
                                        onValueChange = { hexAddrInput = it },
                                        label = { Text("Guest Hex Address", style = MonoTabularStyle, fontSize = 9.5.sp) },
                                        singleLine = true,
                                        textStyle = MonoTabularStyle.copy(color = PureWhite, fontSize = 11.sp),
                                        colors = OutlinedTextFieldDefaults.colors(
                                            focusedBorderColor = PureWhite,
                                            unfocusedBorderColor = HairlineStrong,
                                            cursorColor = PureWhite
                                        ),
                                        shape = RoundedCornerShape(RadiusBadge),
                                        modifier = Modifier.weight(1f)
                                    )
                                    LabActionBtn("PEEK", inverted = true) { loadHexAt(hexAddrInput) }
                                }
                                Row(horizontalArrangement = Arrangement.spacedBy(4.dp), modifier = Modifier.fillMaxWidth()) {
                                    listOf("0x400000" to "CODE", "RIP" to "RIP", "RSP" to "RSP", "0x2000000000" to "HEAP").forEach { (addrOrKey, lbl) ->
                                        LabActionBtn(lbl, inverted = false, modifier = Modifier.weight(1f)) {
                                            val t = Telemetry.fromJson(EmulatorBridge.nativeGetTelemetryJson())
                                            val target = when (addrOrKey) {
                                                "RIP" -> t.rip
                                                "RSP" -> t.rsp
                                                else -> addrOrKey
                                            }
                                            hexAddrInput = target
                                            loadHexAt(target)
                                        }
                                    }
                                }
                                NumberedCodeBox(
                                    title = "GUEST MEMORY // 128 BYTES",
                                    content = hexDumpText.ifEmpty { "Tap PEEK or a quick-jump chip above." },
                                    onCopy = if (hexDumpText.isNotEmpty()) {
                                        { clipboard.setText(AnnotatedString(hexDumpText)); statusNotice = "COPIED" }
                                    } else null
                                )
                            }
                        }
                    }

                    InspectorTab.DOCTOR -> {
                        // Brutalist monochrome Stability Grade Stamp + reactive Valkyrie emblem
                        Row(
                            modifier = Modifier
                                .fillMaxWidth()
                                .background(SurfaceCard)
                                .border(1.dp, HairlineStrong, RoundedCornerShape(RadiusControl))
                                .padding(12.dp),
                            verticalAlignment = Alignment.CenterVertically,
                            horizontalArrangement = Arrangement.spacedBy(12.dp)
                        ) {
                            Box(
                                modifier = Modifier
                                    .size(72.dp)
                                    .background(PureWhite),
                                contentAlignment = Alignment.Center
                            ) {
                                Column(horizontalAlignment = Alignment.CenterHorizontally) {
                                    Text(gradeLetter, color = VoidBlack, fontSize = 28.sp, fontWeight = FontWeight.Black, lineHeight = 28.sp)
                                    Text("$stabilityScore/100", style = MonoTabularStyle, color = VoidBlack.copy(alpha = 0.7f), fontSize = 8.5.sp, fontWeight = FontWeight.Bold)
                                }
                            }
                            Column(modifier = Modifier.weight(1f), verticalArrangement = Arrangement.spacedBy(3.dp)) {
                                Text("STABILITY DOCTOR", style = MonoTabularStyle, color = ZincDim, fontSize = 8.5.sp, letterSpacing = 1.4.sp)
                                Text(
                                    text = ValkyrieReadouts.pick(docState, stabilityScore),
                                    style = MonoTabularStyle,
                                    color = PureWhite,
                                    fontSize = 10.sp,
                                    lineHeight = 14.sp
                                )
                            }
                            ValkyrieEmblem(state = docState, size = 60.dp)
                        }

                        // Live Project Valkyrie Subsystem Capabilities Matrix
                        LabPanel("VALKYRIE RUNTIME SUBSYSTEMS") {
                            val rows = listOf(
                                Triple("HLE SYMBOLS", "${caps.hleSymbols}", "PRX LOADED: ${caps.prxLoaded}"),
                                Triple("ORBIS ARENA", if (caps.arenaActive) "ACTIVE" else "SPARSE", caps.directBudgetLabel),
                                Triple("TIER-1 JIT", if (caps.jitNative) "AARCH64" else "DYNIR", "${caps.jitBlocks} BLK / ${caps.jitHits} HIT"),
                                Triple("VK PIPELINES", "${caps.vkPipelines}G / ${caps.vkComputePipelines}C", "BCn: ${caps.bcnNative}"),
                                Triple("SHADER CACHE", "${caps.vkShaderCache} MOD", "FAIL: ${caps.vkFailedShaders}"),
                                Triple("OFFSCREEN VK", "${caps.vkOffscreenDraws} DRW", "TEX HIT: ${caps.vkTexCacheHits} (${caps.vkVramKB}K)")
                            )
                            rows.forEachIndexed { idx, (k, v, extra) ->
                                Row(
                                    modifier = Modifier.fillMaxWidth(),
                                    horizontalArrangement = Arrangement.SpaceBetween,
                                    verticalAlignment = Alignment.CenterVertically
                                ) {
                                    Text(k, style = MonoTabularStyle, color = ZincDim, fontSize = 8.5.sp)
                                    Row(horizontalArrangement = Arrangement.spacedBy(8.dp)) {
                                        Text(extra, style = MonoTabularStyle, color = TextMuted, fontSize = 8.5.sp)
                                        Text(v, style = MonoTabularStyle, color = PureWhite, fontSize = 9.5.sp, fontWeight = FontWeight.Black)
                                    }
                                }
                                if (idx < rows.lastIndex) Box(Modifier.fillMaxWidth().height(1.dp).background(Hairline))
                            }
                        }

                        Row(modifier = Modifier.fillMaxWidth(), horizontalArrangement = Arrangement.spacedBy(6.dp)) {
                            LabActionBtn("REFRESH", inverted = true, modifier = Modifier.weight(1f)) {
                                diagReport = EmulatorBridge.nativeGetDiagnosticsText()
                                statusNotice = "UPDATED"
                            }
                            LabActionBtn(if (benchRunning) "RUNNING..." else "BENCH", inverted = false, modifier = Modifier.weight(1f)) {
                                if (!benchRunning) {
                                    benchRunning = true
                                    scope.launch {
                                        val res = withContext(Dispatchers.IO) { EmulatorBridge.nativeRunQuickBenchmark() }
                                        benchResult = res
                                        benchRunning = false
                                        statusNotice = "BENCH DONE"
                                    }
                                }
                            }
                            LabActionBtn("COPY", inverted = false, modifier = Modifier.weight(0.8f)) {
                                clipboard.setText(AnnotatedString(diagReport))
                                statusNotice = "COPIED"
                            }
                            LabActionBtn("CLR", inverted = false, modifier = Modifier.weight(0.65f)) {
                                EmulatorBridge.nativeClearLogs()
                                statusNotice = "CLEARED"
                            }
                        }

                        if (benchResult.isNotEmpty()) {
                            NumberedCodeBox(
                                title = "ON-DEVICE MICRO-BENCHMARK (CACHE OFF vs ON)",
                                content = benchResult,
                                onCopy = {
                                    clipboard.setText(AnnotatedString(benchResult))
                                    statusNotice = "COPIED"
                                }
                            )
                        }

                        NumberedCodeBox(
                            title = "HOST COMPAT LAYER (ARM64 / SIMD)",
                            content = archInfo,
                            onCopy = {
                                clipboard.setText(AnnotatedString(archInfo))
                                statusNotice = "COPIED"
                            }
                        )

                        NumberedCodeBox(
                            title = "ORBIS FLIGHT RECORDER REPORT",
                            content = diagReport,
                            onCopy = {
                                clipboard.setText(AnnotatedString(diagReport))
                                statusNotice = "COPIED"
                            }
                        )
                    }
                }
                Spacer(Modifier.height(24.dp))
            }
        }
    }
}

@Composable
private fun LabPanel(title: String, content: @Composable ColumnScope.() -> Unit) {
    Column(
        modifier = Modifier
            .fillMaxWidth()
            .background(SurfaceCard)
            .border(1.dp, HairlineStrong, RoundedCornerShape(RadiusControl))
            .padding(12.dp),
        verticalArrangement = Arrangement.spacedBy(8.dp)
    ) {
        Text(title, style = MonoTabularStyle, color = OffWhite, fontSize = 9.sp, letterSpacing = 1.4.sp, fontWeight = FontWeight.Bold)
        content()
    }
}

@Composable
private fun LabActionBtn(
    label: String,
    inverted: Boolean,
    modifier: Modifier = Modifier,
    onClick: () -> Unit
) {
    Box(
        modifier = modifier
            .background(if (inverted) PureWhite else SurfaceCard)
            .border(1.dp, if (inverted) PureWhite else HairlineStrong, RoundedCornerShape(RadiusControl))
            .clickable { onClick() }
            .padding(vertical = 8.dp, horizontal = 8.dp),
        contentAlignment = Alignment.Center
    ) {
        Text(
            text = label,
            style = MonoTabularStyle,
            color = if (inverted) VoidBlack else OffWhite,
            fontSize = 9.sp,
            fontWeight = FontWeight.Bold,
            letterSpacing = 0.6.sp,
            maxLines = 1
        )
    }
}

@Composable
private fun EmptyLabCard(state: ValkyrieState, message: String) {
    Column(
        modifier = Modifier
            .fillMaxWidth()
            .background(CarbonBg)
            .border(1.dp, Hairline, RoundedCornerShape(RadiusControl))
            .padding(20.dp),
        horizontalAlignment = Alignment.CenterHorizontally,
        verticalArrangement = Arrangement.spacedBy(10.dp)
    ) {
        ValkyrieEmblem(state = state, size = 68.dp)
        Text(message, style = MonoTabularStyle, color = TextMuted, fontSize = 9.5.sp, letterSpacing = 0.8.sp)
    }
}

@Composable
private fun NumberedCodeBox(
    title: String,
    content: String,
    onCopy: (() -> Unit)? = null
) {
    val lines = remember(content) { content.lines() }
    Column(
        modifier = Modifier
            .fillMaxWidth()
            .background(VoidBlack)
            .border(1.dp, HairlineStrong, RoundedCornerShape(RadiusControl))
    ) {
        Row(
            modifier = Modifier
                .fillMaxWidth()
                .background(SurfaceCard)
                .padding(horizontal = 10.dp, vertical = 5.dp),
            horizontalArrangement = Arrangement.SpaceBetween,
            verticalAlignment = Alignment.CenterVertically
        ) {
            Text(title, style = MonoTabularStyle, color = ZincDim, fontSize = 8.5.sp, letterSpacing = 1.sp, fontWeight = FontWeight.Bold)
            if (onCopy != null) {
                Box(
                    modifier = Modifier
                        .border(1.dp, HairlineStrong, RoundedCornerShape(RadiusBadge))
                        .clickable { onCopy() }
                        .padding(horizontal = 6.dp, vertical = 2.dp)
                ) {
                    Text("COPY", style = MonoTabularStyle, color = PureWhite, fontSize = 8.sp, fontWeight = FontWeight.Bold)
                }
            }
        }
        Box(Modifier.fillMaxWidth().height(1.dp).background(Hairline))
        Column(
            modifier = Modifier
                .fillMaxWidth()
                .horizontalScroll(rememberScrollState())
                .padding(8.dp),
            verticalArrangement = Arrangement.spacedBy(1.dp)
        ) {
            lines.forEachIndexed { idx, line ->
                Row {
                    Text(
                        text = "%03d ".format((idx + 1) % 1000),
                        style = MonoTabularStyle,
                        color = ZincDim,
                        fontSize = 9.sp,
                        fontFamily = FontFamily.Monospace
                    )
                    Text(
                        text = line,
                        style = MonoTabularStyle,
                        color = OffWhite,
                        fontSize = 9.5.sp,
                        fontFamily = FontFamily.Monospace,
                        lineHeight = 13.5.sp
                    )
                }
            }
        }
    }
}
