package com.gunther.ps4emu.ui.screens

import androidx.compose.animation.AnimatedContent
import androidx.compose.animation.core.tween
import androidx.compose.animation.fadeIn
import androidx.compose.animation.fadeOut
import androidx.compose.animation.slideInHorizontally
import androidx.compose.animation.slideOutHorizontally
import androidx.compose.animation.togetherWith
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
import androidx.compose.ui.draw.rotate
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
import com.gunther.ps4emu.ui.audio.LocalUiSfx
import com.gunther.ps4emu.ui.audio.SfxType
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
    val sfx = LocalUiSfx.current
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
            // Calm editorial masthead
            Row(
                modifier = Modifier.fillMaxWidth(),
                horizontalArrangement = Arrangement.SpaceBetween,
                verticalAlignment = Alignment.CenterVertically
            ) {
                Column(verticalArrangement = Arrangement.spacedBy(4.dp)) {
                    Text(
                        text = "02  ·  REVERSE LAB",
                        style = MonoTabularStyle,
                        color = palette.cyan,
                        fontSize = 8.2.sp,
                        fontWeight = FontWeight.Bold,
                        letterSpacing = 1.3.sp
                    )
                    PersonaTitlePlate(
                        text = "INSPECT",
                        fontSize = 20.sp,
                        accentIndex = 2
                    )
                }
                if (statusNotice != null) {
                    StarburstBadge(
                        text = statusNotice ?: "",
                        backgroundColor = palette.yellow,
                        textColor = palette.inkDark,
                        rotationDeg = -3f
                    )
                }
            }

            PersonaSlashDivider(height = 2.dp, stripeColor = palette.cyan, baseColor = palette.border)

            // Refined sub-tab bar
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
                        fontSize = 8.8.sp,
                        verticalPadding = 7.dp,
                        horizontalPadding = 4.dp,
                        slantDp = 3.dp,
                        modifier = Modifier.weight(1f),
                        onClick = {
                            if (activeTab != tab) sfx?.play(SfxType.TAB)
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

            AnimatedContent(
                targetState = activeTab,
                transitionSpec = {
                    val forward = targetState.ordinal >= initialState.ordinal
                    (slideInHorizontally(tween(MotionTokens.TAB_MS, easing = MotionTokens.EaseOutCrisp)) {
                        if (forward) (it * 0.12f).toInt() else -(it * 0.12f).toInt()
                    } + fadeIn(tween(MotionTokens.TAB_MS))) togetherWith
                        (slideOutHorizontally(tween(MotionTokens.FAST_MS)) {
                            if (forward) -(it * 0.08f).toInt() else (it * 0.08f).toInt()
                        } + fadeOut(tween(MotionTokens.FAST_MS)))
                },
                modifier = Modifier.weight(1f),
                label = "lab_subtab"
            ) { curTab ->
                Column(
                    modifier = Modifier
                        .fillMaxSize()
                        .verticalScroll(rememberScrollState()),
                    verticalArrangement = Arrangement.spacedBy(12.dp)
                ) {
                    when (curTab) {
                        InspectorTab.BINARY -> {
                            Row(horizontalArrangement = Arrangement.spacedBy(8.dp)) {
                                PersonaActionButton(
                                    label = "OPEN ELF / SELF / PKG",
                                    backgroundColor = palette.primary,
                                    contentColor = palette.onPrimary,
                                    borderColor = palette.primaryBright.copy(alpha = 0.6f),
                                    modifier = Modifier.weight(1.3f),
                                    onClick = onPickFileToInspect
                                )
                                PersonaActionButton(
                                    label = "SAMPLE fPKG",
                                    backgroundColor = palette.surfaceElevated,
                                    contentColor = palette.yellow,
                                    borderColor = palette.yellow.copy(alpha = 0.6f),
                                    modifier = Modifier.weight(0.9f),
                                    onClick = onInspectSamplePkg
                                )
                            }

                            if (parsedSpecs.isNotEmpty()) {
                                PersonaPanel(
                                    containerColor = palette.surface,
                                    borderColor = palette.border,
                                    contentPadding = PaddingValues(0.dp)
                                ) {
                                    PersonaRibbonHeader("HDR", "PARSED HEADER MATRIX", palette.primary, Modifier.padding(10.dp))
                                    Box(Modifier.fillMaxWidth().height(1.dp).background(palette.border))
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
                                                        .padding(horizontal = 10.dp, vertical = 7.dp)
                                                ) {
                                                    Text(k.uppercase(), style = MonoTabularStyle, color = kc.copy(alpha = 0.9f), fontSize = 7.4.sp, fontWeight = FontWeight.Bold)
                                                    Text(v, style = MonoTabularStyle, color = palette.ink, fontSize = 9.8.sp, fontWeight = FontWeight.SemiBold, maxLines = 1, overflow = TextOverflow.Ellipsis)
                                                }
                                                if (ci == 0 && pair.size == 2) {
                                                    Box(Modifier.width(1.dp).height(38.dp).background(palette.border))
                                                }
                                            }
                                            if (pair.size == 1) Spacer(Modifier.weight(1f))
                                        }
                                        if (ri < parsedSpecs.chunked(2).lastIndex) {
                                            Box(Modifier.fillMaxWidth().height(1.dp).background(palette.border))
                                        }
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
                                        sfx?.play(SfxType.TAP)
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
                                    label = { Text("Orbis Symbol Name", style = MonoTabularStyle, fontSize = 9.5.sp) },
                                    singleLine = true,
                                    textStyle = MonoTabularStyle.copy(color = palette.ink, fontSize = 11.5.sp, fontWeight = FontWeight.SemiBold),
                                    colors = OutlinedTextFieldDefaults.colors(
                                        focusedBorderColor = palette.yellow,
                                        unfocusedBorderColor = palette.border,
                                        focusedLabelColor = palette.yellow,
                                        unfocusedLabelColor = palette.textMuted,
                                        cursorColor = palette.cyan
                                    ),
                                    shape = RectangleShape,
                                    modifier = Modifier.fillMaxWidth()
                                )

                                // Clean focal NID readout slab
                                Row(
                                    modifier = Modifier
                                        .fillMaxWidth()
                                        .background(palette.yellow)
                                        .clickable {
                                            if (nidResult.isNotEmpty()) {
                                                sfx?.play(SfxType.CONFIRM)
                                                clipboard.setText(AnnotatedString(nidResult))
                                                statusNotice = "NID!"
                                            }
                                        }
                                        .padding(horizontal = 13.dp, vertical = 12.dp),
                                    horizontalArrangement = Arrangement.SpaceBetween,
                                    verticalAlignment = Alignment.CenterVertically
                                ) {
                                    Column {
                                        Text("RESULTING 11-CHAR NID", style = MonoTabularStyle, color = palette.inkDark.copy(alpha = 0.72f), fontSize = 7.6.sp, fontWeight = FontWeight.Bold)
                                        Text(
                                            text = nidResult.ifEmpty { "-----------" },
                                            style = MonoTabularStyle,
                                            color = palette.inkDark,
                                            fontSize = 22.sp,
                                            fontWeight = FontWeight.Black,
                                            letterSpacing = 2.sp
                                        )
                                    }
                                    Icon(GuntherIcons.Copy, contentDescription = "Copy NID", tint = palette.inkDark, modifier = Modifier.size(18.dp))
                                }

                                Text("QUICK PRESETS", style = MonoTabularStyle, color = palette.textDim, fontSize = 7.8.sp, fontWeight = FontWeight.Bold, letterSpacing = 1.sp)
                                PRESET_ORBIS_SYMBOLS.forEach { sym ->
                                    val active = symbolInput == sym
                                    Row(
                                        modifier = Modifier
                                            .fillMaxWidth()
                                            .background(if (active) palette.cyan.copy(alpha = 0.16f) else palette.inkDark)
                                            .border(1.dp, if (active) palette.cyan else palette.border)
                                            .clickable {
                                                sfx?.play(SfxType.TAP)
                                                symbolInput = sym
                                            }
                                            .padding(horizontal = 10.dp, vertical = 8.dp),
                                        horizontalArrangement = Arrangement.SpaceBetween,
                                        verticalAlignment = Alignment.CenterVertically
                                    ) {
                                        Text(
                                            text = sym,
                                            style = MonoTabularStyle,
                                            color = if (active) palette.cyan else palette.ink,
                                            fontSize = 9.4.sp,
                                            fontWeight = if (active) FontWeight.Bold else FontWeight.Medium,
                                            maxLines = 1,
                                            overflow = TextOverflow.Ellipsis
                                        )
                                        Text(
                                            text = if (active) "●" else "▸",
                                            style = MonoTabularStyle,
                                            color = if (active) palette.cyan else palette.textDim,
                                            fontSize = 9.5.sp,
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
                                            fontSize = 8.6.sp,
                                            verticalPadding = 6.dp,
                                            modifier = Modifier.weight(1f),
                                            onClick = {
                                                sfx?.play(SfxType.TAP)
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
                                        sfx?.play(SfxType.TAP)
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
                                            fontSize = 9.2.sp,
                                            verticalPadding = 7.dp,
                                            modifier = Modifier.weight(1f),
                                            onClick = {
                                                sfx?.play(SfxType.TAP)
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
                                        backgroundColor = palette.surfaceElevated,
                                        contentColor = palette.cyan,
                                        borderColor = palette.cyan.copy(alpha = 0.55f),
                                        modifier = Modifier.fillMaxWidth(),
                                        verticalPadding = 7.dp,
                                        onClick = {
                                            sfx?.play(SfxType.TAP)
                                            memMapReport = EmulatorBridge.nativeGetMemoryMapText()
                                        }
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
                                                    .border(1.dp, palette.border)
                                                    .clickable {
                                                        sfx?.play(SfxType.TAP)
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
                                                    Text(reg.name, style = MonoTabularStyle, color = palette.ink, fontSize = 9.8.sp, fontWeight = FontWeight.Bold)
                                                    Text("${reg.sizeKiB} KiB", style = MonoTabularStyle, color = col, fontSize = 9.2.sp, fontWeight = FontWeight.Bold)
                                                }
                                                Text("${reg.start}  ..  ${reg.end}  ·  TAP HEX", style = MonoTabularStyle, color = palette.textDim, fontSize = 8.sp)
                                                PersonaStatBar(fraction = frac, fillColor = col, height = 5.dp)
                                            }
                                        }
                                    }
                                } else {
                                    Row(horizontalArrangement = Arrangement.spacedBy(6.dp), verticalAlignment = Alignment.CenterVertically) {
                                        OutlinedTextField(
                                            value = hexAddrInput,
                                            onValueChange = { hexAddrInput = it },
                                            label = { Text("Guest Hex Address", style = MonoTabularStyle, fontSize = 9.2.sp) },
                                            singleLine = true,
                                            textStyle = MonoTabularStyle.copy(color = palette.ink, fontSize = 11.sp, fontWeight = FontWeight.SemiBold),
                                            colors = OutlinedTextFieldDefaults.colors(
                                                focusedBorderColor = palette.yellow,
                                                unfocusedBorderColor = palette.border,
                                                cursorColor = palette.cyan
                                            ),
                                            shape = RectangleShape,
                                            modifier = Modifier.weight(1f)
                                        )
                                        PersonaActionButton(
                                            label = "PEEK",
                                            backgroundColor = palette.yellow,
                                            contentColor = palette.inkDark,
                                            borderColor = palette.yellow,
                                            verticalPadding = 12.dp,
                                            onClick = {
                                                sfx?.play(SfxType.TAP)
                                                loadHexAt(hexAddrInput)
                                            }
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
                                                fontSize = 8.2.sp,
                                                modifier = Modifier.weight(1f),
                                                onClick = {
                                                    sfx?.play(SfxType.TAP)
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
                                            {
                                                sfx?.play(SfxType.TAP)
                                                clipboard.setText(AnnotatedString(hexDumpText))
                                                statusNotice = "COPIED"
                                            }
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

                            PersonaPanel(
                                containerColor = palette.surface,
                                borderColor = palette.border,
                                contentPadding = PaddingValues(12.dp)
                            ) {
                                Row(
                                    modifier = Modifier.fillMaxWidth(),
                                    verticalAlignment = Alignment.CenterVertically,
                                    horizontalArrangement = Arrangement.spacedBy(12.dp)
                                ) {
                                    Box(
                                        modifier = Modifier
                                            .size(66.dp)
                                            .rotate(-3f)
                                            .clip(StarburstShape(points = 12, innerRatio = 0.82f))
                                            .background(gradeBg),
                                        contentAlignment = Alignment.Center
                                    ) {
                                        Column(horizontalAlignment = Alignment.CenterHorizontally) {
                                            Text(gradeLetter, color = gradeFg, fontSize = 22.sp, fontWeight = FontWeight.Black, lineHeight = 22.sp)
                                            Text("$stabilityScore%", style = MonoTabularStyle, color = gradeFg, fontSize = 7.6.sp, fontWeight = FontWeight.Black)
                                        }
                                    }
                                    Column(modifier = Modifier.weight(1f), verticalArrangement = Arrangement.spacedBy(3.dp)) {
                                        Text("STABILITY DOCTOR", style = MonoTabularStyle, color = gradeBg, fontSize = 8.sp, fontWeight = FontWeight.Bold, letterSpacing = 1.2.sp)
                                        Text(
                                            text = ValkyrieReadouts.pick(docState, stabilityScore),
                                            style = MonoTabularStyle,
                                            color = palette.ink,
                                            fontSize = 9.4.sp,
                                            fontWeight = FontWeight.Medium,
                                            lineHeight = 13.5.sp
                                        )
                                    }
                                    ValkyrieEmblem(state = docState, size = 56.dp)
                                }
                            }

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
                                        modifier = Modifier.fillMaxWidth().padding(vertical = 3.dp),
                                        horizontalArrangement = Arrangement.SpaceBetween,
                                        verticalAlignment = Alignment.CenterVertically
                                    ) {
                                        Text(k, style = MonoTabularStyle, color = palette.textMuted, fontSize = 8.2.sp, fontWeight = FontWeight.Medium)
                                        Row(horizontalArrangement = Arrangement.spacedBy(8.dp)) {
                                            Text(extra, style = MonoTabularStyle, color = palette.textDim, fontSize = 8.sp)
                                            Text(v, style = MonoTabularStyle, color = accent, fontSize = 9.2.sp, fontWeight = FontWeight.Bold)
                                        }
                                    }
                                    if (idx < rows.lastIndex) Box(Modifier.fillMaxWidth().height(1.dp).background(palette.border.copy(alpha = 0.7f)))
                                }
                            }

                            Row(modifier = Modifier.fillMaxWidth(), horizontalArrangement = Arrangement.spacedBy(6.dp)) {
                                PersonaActionButton("REFRESH", backgroundColor = palette.primary, contentColor = palette.onPrimary, verticalPadding = 8.dp, modifier = Modifier.weight(1f)) {
                                    sfx?.play(SfxType.TAP)
                                    diagReport = EmulatorBridge.nativeGetDiagnosticsText()
                                    statusNotice = "SYNCED"
                                }
                                PersonaActionButton(
                                    label = if (benchRunning) "RUN..." else "BENCH",
                                    backgroundColor = palette.surfaceElevated,
                                    contentColor = palette.yellow,
                                    borderColor = palette.yellow.copy(alpha = 0.6f),
                                    verticalPadding = 8.dp,
                                    modifier = Modifier.weight(0.95f)
                                ) {
                                    if (!benchRunning) {
                                        sfx?.play(SfxType.TAP)
                                        benchRunning = true
                                        scope.launch {
                                            val res = withContext(Dispatchers.IO) { EmulatorBridge.nativeRunQuickBenchmark() }
                                            benchResult = res
                                            benchRunning = false
                                            sfx?.play(SfxType.CONFIRM)
                                            statusNotice = "DONE"
                                        }
                                    }
                                }
                                PersonaActionButton("COPY", backgroundColor = palette.surfaceElevated, contentColor = palette.cyan, borderColor = palette.cyan.copy(alpha = 0.55f), verticalPadding = 8.dp, modifier = Modifier.weight(0.8f)) {
                                    sfx?.play(SfxType.TAP)
                                    clipboard.setText(AnnotatedString(diagReport))
                                    statusNotice = "COPIED"
                                }
                                PersonaActionButton("CLR", backgroundColor = palette.surfaceElevated, contentColor = palette.danger, borderColor = palette.danger.copy(alpha = 0.55f), verticalPadding = 8.dp, modifier = Modifier.weight(0.65f)) {
                                    sfx?.play(SfxType.BACK)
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
                                        sfx?.play(SfxType.TAP)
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
                                    sfx?.play(SfxType.TAP)
                                    clipboard.setText(AnnotatedString(archInfo))
                                    statusNotice = "COPIED"
                                }
                            )

                            NumberedCodeBox(
                                title = "ORBIS FLIGHT RECORDER REPORT",
                                content = diagReport,
                                accent = palette.magenta,
                                onCopy = {
                                    sfx?.play(SfxType.TAP)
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
            .background(palette.surface)
            .border(1.dp, palette.border)
    ) {
        PersonaRibbonHeader(code, title, accent, Modifier.padding(start = 12.dp, end = 12.dp, top = 10.dp, bottom = 2.dp))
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
        containerColor = palette.surface,
        borderColor = palette.border,
        modifier = Modifier.fillMaxWidth()
    ) {
        Column(
            modifier = Modifier.fillMaxWidth().padding(vertical = 14.dp),
            horizontalAlignment = Alignment.CenterHorizontally,
            verticalArrangement = Arrangement.spacedBy(10.dp)
        ) {
            ValkyrieEmblem(state = state, size = 66.dp)
            Text(message, style = MonoTabularStyle, color = accent.copy(alpha = 0.9f), fontSize = 9.sp, fontWeight = FontWeight.Bold, letterSpacing = 0.8.sp)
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
    Column(
        modifier = Modifier
            .fillMaxWidth()
            .background(palette.inkDark)
            .border(1.dp, palette.border)
    ) {
        Row(
            modifier = Modifier
                .fillMaxWidth()
                .background(palette.surfaceElevated)
                .padding(horizontal = 10.dp, vertical = 6.dp),
            horizontalArrangement = Arrangement.SpaceBetween,
            verticalAlignment = Alignment.CenterVertically
        ) {
            Row(verticalAlignment = Alignment.CenterVertically, horizontalArrangement = Arrangement.spacedBy(6.dp)) {
                Box(Modifier.size(width = 3.dp, height = 10.dp).background(accent))
                Text(title, style = MonoTabularStyle, color = palette.ink, fontSize = 8.sp, letterSpacing = 0.9.sp, fontWeight = FontWeight.Bold)
            }
            if (onCopy != null) {
                Box(
                    modifier = Modifier
                        .clip(SlantRectShape(2.5.dp))
                        .background(palette.inkDark)
                        .border(1.dp, accent.copy(alpha = 0.6f), SlantRectShape(2.5.dp))
                        .clickable { onCopy() }
                        .padding(horizontal = 7.dp, vertical = 2.dp)
                ) {
                    Text("COPY", style = MonoTabularStyle, color = accent, fontSize = 7.6.sp, fontWeight = FontWeight.Bold)
                }
            }
        }
        Box(Modifier.fillMaxWidth().height(1.dp).background(palette.border))
        Column(
            modifier = Modifier
                .fillMaxWidth()
                .horizontalScroll(rememberScrollState())
                .padding(9.dp),
            verticalArrangement = Arrangement.spacedBy(1.5.dp)
        ) {
            lines.forEachIndexed { idx, line ->
                Row {
                    Text(
                        text = "%03d ".format((idx + 1) % 1000),
                        style = MonoTabularStyle,
                        color = accent.copy(alpha = 0.72f),
                        fontSize = 8.8.sp,
                        fontFamily = FontFamily.Monospace
                    )
                    Text(
                        text = line,
                        style = MonoTabularStyle,
                        color = palette.ink.copy(alpha = 0.90f),
                        fontSize = 9.3.sp,
                        fontFamily = FontFamily.Monospace,
                        lineHeight = 13.5.sp
                    )
                }
            }
        }
    }
}
