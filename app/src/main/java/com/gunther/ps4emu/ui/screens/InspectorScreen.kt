package com.gunther.ps4emu.ui.screens

import androidx.compose.foundation.background
import androidx.compose.foundation.border
import androidx.compose.foundation.clickable
import androidx.compose.foundation.horizontalScroll
import androidx.compose.foundation.layout.*
import androidx.compose.foundation.rememberScrollState
import androidx.compose.foundation.verticalScroll
import androidx.compose.material3.Icon
import androidx.compose.material3.OutlinedTextField
import androidx.compose.material3.OutlinedTextFieldDefaults
import androidx.compose.material3.Text
import androidx.compose.runtime.*
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.draw.clip
import androidx.compose.ui.draw.drawBehind
import androidx.compose.ui.draw.rotate
import androidx.compose.ui.geometry.Offset
import androidx.compose.ui.graphics.Color
import androidx.compose.ui.graphics.RectangleShape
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
    val palette = P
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

    Box(modifier = Modifier.fillMaxSize().background(palette.bg)) {
        PersonaBackdrop()

        Column(
            modifier = Modifier
                .fillMaxSize()
                .padding(horizontal = 14.dp, vertical = 14.dp),
            verticalArrangement = Arrangement.spacedBy(10.dp)
        ) {
            // Masthead with ransom cutout plate
            Row(
                modifier = Modifier.fillMaxWidth(),
                horizontalArrangement = Arrangement.SpaceBetween,
                verticalAlignment = Alignment.CenterVertically
            ) {
                Column(verticalArrangement = Arrangement.spacedBy(5.dp)) {
                    Box(
                        modifier = Modifier
                            .clip(SlantRectShape(5.dp))
                            .background(palette.cyan)
                            .padding(horizontal = 8.dp, vertical = 2.dp)
                    ) {
                        Text(
                            text = "02 // REVERSE LAB",
                            style = MonoTabularStyle,
                            color = palette.inkDark,
                            fontSize = 8.5.sp,
                            fontWeight = FontWeight.Black,
                            letterSpacing = 1.2.sp
                        )
                    }
                    PersonaTitlePlate(
                        text = "INSPECT",
                        fontSize = 20.sp,
                        accentIndex = 2,
                        invertedStart = true
                    )
                }
                if (statusNotice != null) {
                    StarburstBadge(
                        text = statusNotice ?: "",
                        backgroundColor = palette.yellow,
                        textColor = palette.inkDark,
                        rotationDeg = -6f
                    )
                }
            }

            PersonaSlashDivider(height = 4.dp, stripeColor = palette.cyan, baseColor = palette.inkDark)

            // Color-coded skewed Persona tab bar
            Row(
                modifier = Modifier.fillMaxWidth(),
                horizontalArrangement = Arrangement.spacedBy(4.dp)
            ) {
                InspectorTab.entries.forEach { tab ->
                    val accent = when (tab) {
                        InspectorTab.BINARY -> palette.primary
                        InspectorTab.NID -> palette.yellow
                        InspectorTab.SHADER -> palette.magenta
                        InspectorTab.MEMORY -> palette.cyan
                        InspectorTab.DOCTOR -> palette.ink
                    }
                    PersonaTabChip(
                        label = tab.label,
                        selected = activeTab == tab,
                        activeColor = accent,
                        fontSize = 9.sp,
                        verticalPadding = 7.dp,
                        horizontalPadding = 4.dp,
                        slantDp = 5.dp,
                        modifier = Modifier.weight(1f),
                        onClick = {
                            activeTab = tab
                            if (tab == InspectorTab.MEMORY) memMapReport = EmulatorBridge.nativeGetMemoryMapText()
                            if (tab == InspectorTab.DOCTOR) diagReport = EmulatorBridge.nativeGetDiagnosticsText()
                            if (tab == InspectorTab.SHADER && gcnReport.isEmpty()) {
                                gcnReport = EmulatorBridge.nativeAnalyzeSampleGcn()
                                glslReport = EmulatorBridge.nativeTranslateSampleGcnToGlsl()
                            }
                        }
                    )
                }
            }

            Column(
                modifier = Modifier
                    .weight(1f)
                    .verticalScroll(rememberScrollState()),
                verticalArrangement = Arrangement.spacedBy(12.dp)
            ) {
                when (activeTab) {
                    InspectorTab.BINARY -> {
                        Row(horizontalArrangement = Arrangement.spacedBy(8.dp)) {
                            PersonaActionButton(
                                label = "OPEN ELF / SELF / PKG",
                                backgroundColor = palette.primary,
                                contentColor = palette.onPrimary,
                                borderColor = palette.ink,
                                modifier = Modifier.weight(1.3f),
                                onClick = onPickFileToInspect
                            )
                            PersonaActionButton(
                                label = "SAMPLE fPKG",
                                backgroundColor = palette.yellow,
                                contentColor = palette.inkDark,
                                borderColor = palette.inkDark,
                                modifier = Modifier.weight(0.9f),
                                onClick = onInspectSamplePkg
                            )
                        }

                        if (parsedSpecs.isNotEmpty()) {
                            PersonaPanel(
                                containerColor = palette.surface,
                                borderColor = palette.ink,
                                shadowColor = palette.primary,
                                contentPadding = PaddingValues(0.dp)
                            ) {
                                PersonaRibbonHeader("HDR", "PARSED HEADER MATRIX", palette.primary, Modifier.padding(6.dp))
                                parsedSpecs.chunked(2).forEachIndexed { ri, pair ->
                                    Row(modifier = Modifier.fillMaxWidth()) {
                                        pair.forEachIndexed { ci, (k, v) ->
                                            val kc = when ((ri * 2 + ci) % 3) {
                                                0 -> palette.cyan
                                                1 -> palette.yellow
                                                else -> palette.magenta
                                            }
                                            Column(
                                                modifier = Modifier
                                                    .weight(1f)
                                                    .padding(horizontal = 10.dp, vertical = 6.dp)
                                            ) {
                                                Text(k.uppercase(), style = MonoTabularStyle, color = kc, fontSize = 7.8.sp, fontWeight = FontWeight.Black)
                                                Text(v, style = MonoTabularStyle, color = palette.ink, fontSize = 10.sp, fontWeight = FontWeight.Bold, maxLines = 1, overflow = TextOverflow.Ellipsis)
                                            }
                                            if (ci == 0 && pair.size == 2) {
                                                Box(Modifier.width(1.dp).height(38.dp).background(palette.border))
                                            }
                                        }
                                        if (pair.size == 1) Spacer(Modifier.weight(1f))
                                    }
                                    Box(Modifier.fillMaxWidth().height(1.dp).background(palette.border))
                                }
                            }
                        }

                        if (inspectionReport.isEmpty()) {
                            EmptyLabCard(ValkyrieState.SCAN, "SELECT AN ELF64, fSELF, PARAM.SFO OR \\x7FCNT PKG.", palette.primary)
                        } else {
                            NumberedCodeBox(
                                title = "RAW PARSER OUTPUT",
                                content = inspectionReport,
                                accent = palette.primary,
                                onCopy = {
                                    clipboard.setText(AnnotatedString(inspectionReport))
                                    statusNotice = "COPIED"
                                }
                            )
                        }
                    }

                    InspectorTab.NID -> {
                        LabPanel("NID", "SHA-1 + ORBIS SUFFIX CALCULATOR", palette.yellow) {
                            OutlinedTextField(
                                value = symbolInput,
                                onValueChange = { symbolInput = it },
                                label = { Text("Orbis Symbol Name", style = MonoTabularStyle, fontSize = 10.sp) },
                                singleLine = true,
                                textStyle = MonoTabularStyle.copy(color = palette.ink, fontSize = 12.sp, fontWeight = FontWeight.Bold),
                                colors = OutlinedTextFieldDefaults.colors(
                                    focusedBorderColor = palette.yellow,
                                    unfocusedBorderColor = palette.ink,
                                    focusedLabelColor = palette.yellow,
                                    unfocusedLabelColor = palette.textMuted,
                                    cursorColor = palette.cyan
                                ),
                                shape = RectangleShape,
                                modifier = Modifier.fillMaxWidth()
                            )

                            // Explosive huge yellow NID result plate
                            Row(
                                modifier = Modifier
                                    .fillMaxWidth()
                                    .drawBehind {
                                        drawRect(palette.primary, Offset(3.5.dp.toPx(), 3.5.dp.toPx()), size)
                                    }
                                    .background(palette.yellow)
                                    .border(2.dp, palette.inkDark)
                                    .clickable {
                                        if (nidResult.isNotEmpty()) {
                                            clipboard.setText(AnnotatedString(nidResult))
                                            statusNotice = "NID!"
                                        }
                                    }
                                    .padding(horizontal = 12.dp, vertical = 12.dp),
                                horizontalArrangement = Arrangement.SpaceBetween,
                                verticalAlignment = Alignment.CenterVertically
                            ) {
                                Column {
                                    Text("RESULTING 11-CHAR NID", style = MonoTabularStyle, color = palette.inkDark.copy(alpha = 0.72f), fontSize = 8.sp, fontWeight = FontWeight.Black)
                                    Text(
                                        text = nidResult.ifEmpty { "-----------" },
                                        style = MonoTabularStyle,
                                        color = palette.inkDark,
                                        fontSize = 23.sp,
                                        fontWeight = FontWeight.Black,
                                        letterSpacing = 2.sp
                                    )
                                }
                                Icon(GuntherIcons.Copy, contentDescription = "Copy NID", tint = palette.inkDark, modifier = Modifier.size(20.dp))
                            }

                            Text("QUICK PRESETS", style = MonoTabularStyle, color = palette.yellow, fontSize = 8.5.sp, fontWeight = FontWeight.Black, letterSpacing = 1.sp)
                            PRESET_ORBIS_SYMBOLS.forEach { sym ->
                                val active = symbolInput == sym
                                Row(
                                    modifier = Modifier
                                        .fillMaxWidth()
                                        .background(if (active) palette.cyan else palette.inkDark)
                                        .border(1.4.dp, if (active) palette.ink else palette.border)
                                        .clickable { symbolInput = sym }
                                        .padding(horizontal = 10.dp, vertical = 7.dp),
                                    horizontalArrangement = Arrangement.SpaceBetween,
                                    verticalAlignment = Alignment.CenterVertically
                                ) {
                                    Text(
                                        text = sym,
                                        style = MonoTabularStyle,
                                        color = if (active) palette.inkDark else palette.ink,
                                        fontSize = 9.5.sp,
                                        fontWeight = if (active) FontWeight.Black else FontWeight.Medium,
                                        maxLines = 1,
                                        overflow = TextOverflow.Ellipsis
                                    )
                                    Text(
                                        text = if (active) "★" else "▸",
                                        style = MonoTabularStyle,
                                        color = if (active) palette.inkDark else palette.yellow,
                                        fontSize = 10.sp,
                                        fontWeight = FontWeight.Black
                                    )
                                }
                            }
                        }
                    }

                    InspectorTab.SHADER -> {
                        LabPanel("GCN", "AMD GCN 1.1 → GLSL 450 / SPIR-V 1.3", palette.magenta) {
                            Row(
                                modifier = Modifier.fillMaxWidth(),
                                horizontalArrangement = Arrangement.spacedBy(5.dp)
                            ) {
                                listOf("DISASM" to palette.magenta, "GLSL 450" to palette.cyan, "SPIR-V 1.3" to palette.yellow).forEach { (mode, accent) ->
                                    PersonaTabChip(
                                        label = mode,
                                        selected = gcnMode == mode,
                                        activeColor = accent,
                                        fontSize = 8.8.sp,
                                        verticalPadding = 6.dp,
                                        modifier = Modifier.weight(1f),
                                        onClick = {
                                            gcnMode = mode
                                            if (mode == "DISASM" && gcnReport.isEmpty()) gcnReport = EmulatorBridge.nativeAnalyzeSampleGcn()
                                            if (mode == "GLSL 450" && glslReport.isEmpty()) glslReport = EmulatorBridge.nativeTranslateSampleGcnToGlsl()
                                            if (mode == "SPIR-V 1.3" && spirvReport.isEmpty()) spirvReport = EmulatorBridge.nativeCompileSampleGcnToSpirv()
                                        }
                                    )
                                }
                            }
                            val textToShow = when (gcnMode) {
                                "DISASM" -> gcnReport.ifEmpty { EmulatorBridge.nativeAnalyzeSampleGcn().also { gcnReport = it } }
                                "GLSL 450" -> glslReport.ifEmpty { EmulatorBridge.nativeTranslateSampleGcnToGlsl().also { glslReport = it } }
                                else -> spirvReport.ifEmpty { EmulatorBridge.nativeCompileSampleGcnToSpirv().also { spirvReport = it } }
                            }
                            val boxAccent = when (gcnMode) {
                                "DISASM" -> palette.magenta
                                "GLSL 450" -> palette.cyan
                                else -> palette.yellow
                            }
                            NumberedCodeBox(
                                title = when (gcnMode) {
                                    "DISASM" -> "SEA ISLANDS / LIVERPOOL ISA"
                                    "GLSL 450" -> "LIFTED GLSL 450 FRAGMENT"
                                    else -> "BINARY SPIR-V 1.3 (VULKAN 1.1)"
                                },
                                content = textToShow,
                                accent = boxAccent,
                                onCopy = {
                                    clipboard.setText(AnnotatedString(textToShow))
                                    statusNotice = "COPIED"
                                }
                            )
                        }
                    }

                    InspectorTab.MEMORY -> {
                        LabPanel("MEM", "64-BIT VIRTUAL ADDRESS SPACE & HEX", palette.cyan) {
                            Row(
                                modifier = Modifier.fillMaxWidth(),
                                horizontalArrangement = Arrangement.spacedBy(6.dp)
                            ) {
                                listOf("MAP" to palette.cyan, "HEX" to palette.yellow).forEach { (mode, accent) ->
                                    PersonaTabChip(
                                        label = mode,
                                        selected = memMode == mode,
                                        activeColor = accent,
                                        fontSize = 9.5.sp,
                                        verticalPadding = 7.dp,
                                        modifier = Modifier.weight(1f),
                                        onClick = {
                                            memMode = mode
                                            if (mode == "MAP") memMapReport = EmulatorBridge.nativeGetMemoryMapText()
                                            else loadHexAt(hexAddrInput)
                                        }
                                    )
                                }
                            }
                            if (memMode == "MAP") {
                                PersonaActionButton(
                                    label = "REFRESH REGIONS",
                                    backgroundColor = palette.inkDark,
                                    contentColor = palette.cyan,
                                    borderColor = palette.cyan,
                                    modifier = Modifier.fillMaxWidth(),
                                    verticalPadding = 7.dp,
                                    onClick = { memMapReport = EmulatorBridge.nativeGetMemoryMapText() }
                                )
                                if (parsedMemRegions.isEmpty()) {
                                    EmptyLabCard(ValkyrieState.PAUSED, memMapReport.ifEmpty { "BOOT A TITLE TO INSPECT MAPPED PAGES." }, palette.cyan)
                                } else {
                                    val maxSize = parsedMemRegions.maxOf { it.sizeKiB }.coerceAtLeast(1L)
                                    val barPalette = listOf(palette.cyan, palette.magenta, palette.yellow, palette.primaryBright)
                                    parsedMemRegions.forEachIndexed { idx, reg ->
                                        val frac = (reg.sizeKiB.toFloat() / maxSize.toFloat()).coerceIn(0.05f, 1f)
                                        val col = barPalette[idx % barPalette.size]
                                        Column(
                                            modifier = Modifier
                                                .fillMaxWidth()
                                                .background(palette.inkDark)
                                                .border(1.4.dp, col)
                                                .clickable {
                                                    hexAddrInput = reg.start
                                                    memMode = "HEX"
                                                    loadHexAt(reg.start)
                                                }
                                                .padding(9.dp),
                                            verticalArrangement = Arrangement.spacedBy(5.dp)
                                        ) {
                                            Row(
                                                modifier = Modifier.fillMaxWidth(),
                                                horizontalArrangement = Arrangement.SpaceBetween
                                            ) {
                                                Text(reg.name, style = MonoTabularStyle, color = palette.ink, fontSize = 10.sp, fontWeight = FontWeight.Black)
                                                Text("${reg.sizeKiB} KiB", style = MonoTabularStyle, color = col, fontSize = 9.5.sp, fontWeight = FontWeight.Black)
                                            }
                                            Text("${reg.start}  ..  ${reg.end}  [TAP HEX]", style = MonoTabularStyle, color = palette.textMuted, fontSize = 8.2.sp)
                                            PersonaStatBar(fraction = frac, fillColor = col, height = 7.dp)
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
                                        textStyle = MonoTabularStyle.copy(color = palette.ink, fontSize = 11.sp, fontWeight = FontWeight.Bold),
                                        colors = OutlinedTextFieldDefaults.colors(
                                            focusedBorderColor = palette.yellow,
                                            unfocusedBorderColor = palette.ink,
                                            cursorColor = palette.cyan
                                        ),
                                        shape = RectangleShape,
                                        modifier = Modifier.weight(1f)
                                    )
                                    PersonaActionButton(
                                        label = "PEEK",
                                        backgroundColor = palette.yellow,
                                        contentColor = palette.inkDark,
                                        borderColor = palette.inkDark,
                                        verticalPadding = 12.dp,
                                        onClick = { loadHexAt(hexAddrInput) }
                                    )
                                }
                                Row(horizontalArrangement = Arrangement.spacedBy(5.dp), modifier = Modifier.fillMaxWidth()) {
                                    listOf(
                                        Triple("0x400000", "CODE", palette.cyan),
                                        Triple("RIP", "RIP", palette.primary),
                                        Triple("RSP", "RSP", palette.magenta),
                                        Triple("0x2000000000", "HEAP", palette.yellow)
                                    ).forEach { (addrOrKey, lbl, col) ->
                                        PersonaTabChip(
                                            label = lbl,
                                            selected = false,
                                            activeColor = col,
                                            inactiveColor = palette.inkDark,
                                            fontSize = 8.5.sp,
                                            modifier = Modifier.weight(1f),
                                            onClick = {
                                                val t = Telemetry.fromJson(EmulatorBridge.nativeGetTelemetryJson())
                                                val target = when (addrOrKey) {
                                                    "RIP" -> t.rip
                                                    "RSP" -> t.rsp
                                                    else -> addrOrKey
                                                }
                                                hexAddrInput = target
                                                loadHexAt(target)
                                            }
                                        )
                                    }
                                }
                                NumberedCodeBox(
                                    title = "GUEST MEMORY // 128 BYTES",
                                    content = hexDumpText.ifEmpty { "Tap PEEK or a quick-jump chip above." },
                                    accent = palette.cyan,
                                    onCopy = if (hexDumpText.isNotEmpty()) {
                                        { clipboard.setText(AnnotatedString(hexDumpText)); statusNotice = "COPIED" }
                                    } else null
                                )
                            }
                        }
                    }

                    InspectorTab.DOCTOR -> {
                        val gradeBg = when {
                            stabilityScore >= 85 -> palette.cyan
                            stabilityScore >= 70 -> palette.yellow
                            else -> palette.danger
                        }
                        val gradeFg = if (gradeBg == palette.danger) Color.White else palette.inkDark

                        // Comic Stability Grade Starburst Stamp + Valkyrie Emblem
                        PersonaPanel(
                            containerColor = palette.surface,
                            borderColor = palette.ink,
                            shadowColor = gradeBg,
                            contentPadding = PaddingValues(12.dp)
                        ) {
                            Row(
                                modifier = Modifier.fillMaxWidth(),
                                verticalAlignment = Alignment.CenterVertically,
                                horizontalArrangement = Arrangement.spacedBy(12.dp)
                            ) {
                                Box(
                                    modifier = Modifier
                                        .size(72.dp)
                                        .rotate(-5f)
                                        .clip(StarburstShape(points = 12, innerRatio = 0.78f))
                                        .background(gradeBg)
                                        .border(2.dp, palette.inkDark, StarburstShape(points = 12, innerRatio = 0.78f)),
                                    contentAlignment = Alignment.Center
                                ) {
                                    Column(horizontalAlignment = Alignment.CenterHorizontally) {
                                        Text(gradeLetter, color = gradeFg, fontSize = 24.sp, fontWeight = FontWeight.Black, lineHeight = 24.sp)
                                        Text("$stabilityScore%", style = MonoTabularStyle, color = gradeFg, fontSize = 8.sp, fontWeight = FontWeight.Black)
                                    }
                                }
                                Column(modifier = Modifier.weight(1f), verticalArrangement = Arrangement.spacedBy(3.dp)) {
                                    Text("STABILITY DOCTOR", style = MonoTabularStyle, color = gradeBg, fontSize = 8.5.sp, fontWeight = FontWeight.Black, letterSpacing = 1.2.sp)
                                    Text(
                                        text = ValkyrieReadouts.pick(docState, stabilityScore),
                                        style = MonoTabularStyle,
                                        color = palette.ink,
                                        fontSize = 9.8.sp,
                                        fontWeight = FontWeight.Bold,
                                        lineHeight = 14.sp
                                    )
                                }
                                ValkyrieEmblem(state = docState, size = 60.dp)
                            }
                        }

                        // Live Project Valkyrie Subsystem Matrix
                        LabPanel("SYS", "VALKYRIE 7.3 SUBSYSTEMS MATRIX", palette.primary) {
                            val rows = listOf(
                                Triple("HLE SYMBOLS", "${caps.hleSymbols}", "PRX: ${caps.prxLoaded}") to palette.cyan,
                                Triple("ORBIS ARENA", if (caps.arenaActive) "ACTIVE" else "SPARSE", caps.directBudgetLabel) to palette.yellow,
                                Triple("TIER-1 JIT", if (caps.jitNative) "AARCH64" else "DYNIR", "${caps.jitBlocks}B/${caps.jitHits}H") to palette.magenta,
                                Triple("VK PIPELINES", "${caps.vkPipelines}G/${caps.vkComputePipelines}C", "BCn: ${caps.bcnNative}") to palette.cyan,
                                Triple("SHADER CACHE", "${caps.vkShaderCache} MOD", "FAIL: ${caps.vkFailedShaders}") to palette.yellow,
                                Triple("OFFSCREEN VK", "${caps.vkOffscreenDraws} DRW", "${caps.vkTexCacheHits}H/${caps.vkVramKB}K") to palette.primaryBright
                            )
                            rows.forEachIndexed { idx, (triple, accent) ->
                                val (k, v, extra) = triple
                                Row(
                                    modifier = Modifier.fillMaxWidth().padding(vertical = 2.dp),
                                    horizontalArrangement = Arrangement.SpaceBetween,
                                    verticalAlignment = Alignment.CenterVertically
                                ) {
                                    Text(k, style = MonoTabularStyle, color = palette.textMuted, fontSize = 8.5.sp, fontWeight = FontWeight.Bold)
                                    Row(horizontalArrangement = Arrangement.spacedBy(8.dp)) {
                                        Text(extra, style = MonoTabularStyle, color = palette.textDim, fontSize = 8.2.sp)
                                        Text(v, style = MonoTabularStyle, color = accent, fontSize = 9.5.sp, fontWeight = FontWeight.Black)
                                    }
                                }
                                if (idx < rows.lastIndex) Box(Modifier.fillMaxWidth().height(1.dp).background(palette.border))
                            }
                        }

                        Row(modifier = Modifier.fillMaxWidth(), horizontalArrangement = Arrangement.spacedBy(6.dp)) {
                            PersonaActionButton("REFRESH", backgroundColor = palette.primary, contentColor = palette.onPrimary, verticalPadding = 8.dp, modifier = Modifier.weight(1f)) {
                                diagReport = EmulatorBridge.nativeGetDiagnosticsText()
                                statusNotice = "SYNCED"
                            }
                            PersonaActionButton(
                                label = if (benchRunning) "RUN..." else "BENCH",
                                backgroundColor = palette.yellow,
                                contentColor = palette.inkDark,
                                borderColor = palette.inkDark,
                                verticalPadding = 8.dp,
                                modifier = Modifier.weight(0.95f)
                            ) {
                                if (!benchRunning) {
                                    benchRunning = true
                                    scope.launch {
                                        val res = withContext(Dispatchers.IO) { EmulatorBridge.nativeRunQuickBenchmark() }
                                        benchResult = res
                                        benchRunning = false
                                        statusNotice = "DONE!"
                                    }
                                }
                            }
                            PersonaActionButton("COPY", backgroundColor = palette.inkDark, contentColor = palette.cyan, borderColor = palette.cyan, verticalPadding = 8.dp, modifier = Modifier.weight(0.8f)) {
                                clipboard.setText(AnnotatedString(diagReport))
                                statusNotice = "COPIED"
                            }
                            PersonaActionButton("CLR", backgroundColor = palette.danger, contentColor = Color.White, verticalPadding = 8.dp, modifier = Modifier.weight(0.65f)) {
                                EmulatorBridge.nativeClearLogs()
                                statusNotice = "CLEAR"
                            }
                        }

                        if (benchResult.isNotEmpty()) {
                            NumberedCodeBox(
                                title = "ON-DEVICE MICRO-BENCHMARK (CACHE OFF vs ON)",
                                content = benchResult,
                                accent = palette.yellow,
                                onCopy = {
                                    clipboard.setText(AnnotatedString(benchResult))
                                    statusNotice = "COPIED"
                                }
                            )
                        }

                        NumberedCodeBox(
                            title = "HOST COMPAT LAYER (ARM64 / SIMD)",
                            content = archInfo,
                            accent = palette.cyan,
                            onCopy = {
                                clipboard.setText(AnnotatedString(archInfo))
                                statusNotice = "COPIED"
                            }
                        )

                        NumberedCodeBox(
                            title = "ORBIS FLIGHT RECORDER REPORT",
                            content = diagReport,
                            accent = palette.magenta,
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
private fun LabPanel(
    code: String,
    title: String,
    accent: Color,
    content: @Composable ColumnScope.() -> Unit
) {
    val palette = P
    Column(
        modifier = Modifier
            .fillMaxWidth()
            .drawBehind {
                drawRect(accent.copy(alpha = 0.85f), Offset(3.5.dp.toPx(), 3.5.dp.toPx()), size)
            }
            .background(palette.surface)
            .border(1.8.dp, palette.ink)
    ) {
        PersonaRibbonHeader(code, title, accent, Modifier.padding(start = 6.dp, end = 6.dp, top = 6.dp))
        Column(
            modifier = Modifier.padding(12.dp),
            verticalArrangement = Arrangement.spacedBy(8.dp),
            content = content
        )
    }
}

@Composable
private fun EmptyLabCard(state: ValkyrieState, message: String, accent: Color) {
    val palette = P
    PersonaPanel(
        containerColor = palette.inkDark.copy(alpha = 0.94f),
        borderColor = accent,
        shadowColor = palette.primary,
        modifier = Modifier.fillMaxWidth()
    ) {
        Column(
            modifier = Modifier.fillMaxWidth().padding(vertical = 12.dp),
            horizontalAlignment = Alignment.CenterHorizontally,
            verticalArrangement = Arrangement.spacedBy(10.dp)
        ) {
            ValkyrieEmblem(state = state, size = 70.dp)
            Text(message, style = MonoTabularStyle, color = accent, fontSize = 9.5.sp, fontWeight = FontWeight.Black, letterSpacing = 0.8.sp)
        }
    }
}

@Composable
private fun NumberedCodeBox(
    title: String,
    content: String,
    accent: Color,
    onCopy: (() -> Unit)? = null
) {
    val palette = P
    val lines = remember(content) { content.lines() }
    val onAccent = if (accent == palette.yellow || accent == palette.cyan || accent == palette.ink) palette.inkDark else Color.White
    Column(
        modifier = Modifier
            .fillMaxWidth()
            .drawBehind {
                drawRect(accent.copy(alpha = 0.8f), Offset(3.dp.toPx(), 3.dp.toPx()), size)
            }
            .background(palette.inkDark)
            .border(1.8.dp, palette.ink)
    ) {
        Row(
            modifier = Modifier
                .fillMaxWidth()
                .background(accent)
                .padding(horizontal = 10.dp, vertical = 5.dp),
            horizontalArrangement = Arrangement.SpaceBetween,
            verticalAlignment = Alignment.CenterVertically
        ) {
            Text(title, style = MonoTabularStyle, color = onAccent, fontSize = 8.5.sp, letterSpacing = 0.9.sp, fontWeight = FontWeight.Black)
            if (onCopy != null) {
                Box(
                    modifier = Modifier
                        .clip(SlantRectShape(4.dp))
                        .background(palette.inkDark)
                        .border(1.dp, palette.ink, SlantRectShape(4.dp))
                        .clickable { onCopy() }
                        .padding(horizontal = 7.dp, vertical = 2.dp)
                ) {
                    Text("COPY", style = MonoTabularStyle, color = palette.ink, fontSize = 8.sp, fontWeight = FontWeight.Black)
                }
            }
        }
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
                        color = accent,
                        fontSize = 9.sp,
                        fontFamily = FontFamily.Monospace
                    )
                    Text(
                        text = line,
                        style = MonoTabularStyle,
                        color = palette.ink.copy(alpha = 0.92f),
                        fontSize = 9.5.sp,
                        fontFamily = FontFamily.Monospace,
                        lineHeight = 13.5.sp
                    )
                }
            }
        }
    }
}
