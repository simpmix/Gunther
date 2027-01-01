package com.gunther.ps4emu.ui.screens

import android.graphics.BitmapFactory
import androidx.compose.animation.animateColorAsState
import androidx.compose.animation.core.LinearEasing
import androidx.compose.animation.core.RepeatMode
import androidx.compose.animation.core.animateFloat
import androidx.compose.animation.core.animateFloatAsState
import androidx.compose.animation.core.infiniteRepeatable
import androidx.compose.animation.core.rememberInfiniteTransition
import androidx.compose.animation.core.tween
import androidx.compose.foundation.Image
import androidx.compose.foundation.background
import androidx.compose.foundation.border
import androidx.compose.foundation.clickable
import androidx.compose.foundation.horizontalScroll
import androidx.compose.foundation.interaction.MutableInteractionSource
import androidx.compose.foundation.interaction.collectIsPressedAsState
import androidx.compose.foundation.layout.*
import androidx.compose.foundation.lazy.LazyColumn
import androidx.compose.foundation.lazy.itemsIndexed
import androidx.compose.foundation.rememberScrollState
import androidx.compose.material3.Icon
import androidx.compose.material3.OutlinedTextField
import androidx.compose.material3.OutlinedTextFieldDefaults
import androidx.compose.material3.Text
import androidx.compose.runtime.*
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.draw.alpha
import androidx.compose.ui.draw.clip
import androidx.compose.ui.draw.rotate
import androidx.compose.ui.graphics.Color
import androidx.compose.ui.graphics.ImageBitmap
import androidx.compose.ui.graphics.RectangleShape
import androidx.compose.ui.graphics.asImageBitmap
import androidx.compose.ui.graphics.graphicsLayer
import androidx.compose.ui.hapticfeedback.HapticFeedbackType
import androidx.compose.ui.layout.ContentScale
import androidx.compose.ui.platform.LocalContext
import androidx.compose.ui.platform.LocalHapticFeedback
import androidx.compose.ui.text.font.FontFamily
import androidx.compose.ui.text.font.FontWeight
import androidx.compose.ui.text.style.TextOverflow
import androidx.compose.ui.unit.dp
import androidx.compose.ui.unit.sp
import androidx.compose.ui.window.Dialog
import com.gunther.ps4emu.native.EmulatorBridge
import com.gunther.ps4emu.native.HomebrewTitle
import com.gunther.ps4emu.native.PreloadStatus
import com.gunther.ps4emu.native.SettingsStore
import com.gunther.ps4emu.native.TitleConfigStore
import com.gunther.ps4emu.native.TitleMeta
import com.gunther.ps4emu.native.TitleOverride
import com.gunther.ps4emu.native.ValkyrieCaps
import com.gunther.ps4emu.ui.audio.LocalUiSfx
import com.gunther.ps4emu.ui.audio.SfxType
import com.gunther.ps4emu.ui.components.AmbientGlyphDrift
import com.gunther.ps4emu.ui.components.CartridgeArt
import com.gunther.ps4emu.ui.components.DiagonalSpeedLinesOverlay
import com.gunther.ps4emu.ui.components.EditorialCheckerRibbon
import com.gunther.ps4emu.ui.components.SystemPulseStrip
import com.gunther.ps4emu.ui.components.ValkyrieEmblem
import com.gunther.ps4emu.ui.components.ValkyrieReadouts
import com.gunther.ps4emu.ui.components.ValkyrieState
import com.gunther.ps4emu.ui.theme.*
import kotlinx.coroutines.Dispatchers
import kotlinx.coroutines.delay
import kotlinx.coroutines.launch
import kotlinx.coroutines.withContext
import java.io.File

private enum class DeckSort(val label: String) {
    ORDER("IDX"),
    RECENT("RECENT"),
    PLAYS("PLAYS"),
    NAME("A-Z")
}

@Composable
fun LibraryScreen(
    titles: List<HomebrewTitle>,
    titleMeta: Map<String, TitleMeta>,
    caps: ValkyrieCaps,
    preloadStatus: PreloadStatus = PreloadStatus(),
    connectedGamepads: Int,
    resumeVersion: Int,
    ambientMotionEnabled: Boolean = true,
    themeBurstKey: Int = 0,
    onLaunchTitle: (HomebrewTitle, Boolean) -> Unit,
    onDeleteUserTitle: (HomebrewTitle) -> Unit,
    onImportBinary: () -> Unit,
    onImportGameFolder: () -> Unit,
    onInspectSamplePkg: () -> Unit,
    onOpenLab: () -> Unit = {},
    onRewarmShaders: () -> Unit = {},
    onCycleTheme: () -> Unit = {}
) {
    val palette = P
    val context = LocalContext.current
    val haptics = LocalHapticFeedback.current
    val sfx = LocalUiSfx.current
    val uiScope = rememberCoroutineScope()
    var selectedFilter by remember { mutableStateOf("ALL") }
    var searchQuery by remember { mutableStateOf("") }
    var sortMode by remember { mutableStateOf(DeckSort.ORDER) }
    var quipIndex by remember { mutableIntStateOf(0) }
    var flareKey by remember { mutableIntStateOf(0) }
    var configTarget by remember { mutableStateOf<HomebrewTitle?>(null) }
    var configVersion by remember { mutableIntStateOf(0) }
    val filters = listOf("ALL", "GAME", "PM4", "VIDEO", "DIAG", "USER")

    LaunchedEffect(themeBurstKey) {
        if (themeBurstKey > 0) flareKey++
    }

    fun launchWithBurst(item: HomebrewTitle, resume: Boolean) {
        flareKey++
        if (ambientMotionEnabled) {
            uiScope.launch {
                delay(110)
                onLaunchTitle(item, resume)
            }
        } else {
            onLaunchTitle(item, resume)
        }
    }
    val archBadge = remember {
        try {
            val line = EmulatorBridge.nativeGetArchInfo().lineSequence().firstOrNull().orEmpty()
            line.substringBefore('|').trim().ifEmpty { "AUTO" }
        } catch (_: Exception) {
            "AUTO"
        }
    }

    val ledAnim = rememberInfiniteTransition(label = "deck_led")
    val ledAlpha by ledAnim.animateFloat(
        initialValue = 1f,
        targetValue = 0.25f,
        animationSpec = infiniteRepeatable(tween(1100, easing = LinearEasing), RepeatMode.Reverse),
        label = "led_a"
    )

    val visibleTitles = remember(titles, selectedFilter, searchQuery, sortMode, titleMeta) {
        val cat = if (selectedFilter == "ALL") titles
        else titles.filter { it.category == selectedFilter }
        val q = searchQuery.trim()
        val filtered = if (q.isEmpty()) cat else cat.filter {
            it.title.contains(q, ignoreCase = true) ||
                it.id.contains(q, ignoreCase = true) ||
                it.tag.contains(q, ignoreCase = true)
        }
        when (sortMode) {
            DeckSort.ORDER -> filtered
            DeckSort.RECENT -> filtered.sortedByDescending { titleMeta[it.title]?.lastPlayedMs ?: 0L }
            DeckSort.PLAYS -> filtered.sortedByDescending { titleMeta[it.title]?.playCount ?: 0 }
            DeckSort.NAME -> filtered.sortedBy { it.title.lowercase() }
        }
    }

    var autoSaves by remember { mutableStateOf<Set<String>>(emptySet()) }
    var thumbs by remember { mutableStateOf<Map<String, ImageBitmap>>(emptyMap()) }
    LaunchedEffect(titles, resumeVersion, configVersion) {
        val (autos, decodedMap) = withContext(Dispatchers.IO) {
            val a = mutableSetOf<String>()
            val t = mutableMapOf<String, ImageBitmap>()
            titles.forEach { item ->
                if (File(SettingsStore.autoSavePath(context, item.title)).exists()) {
                    a.add(item.title)
                }
                val tf = File(SettingsStore.thumbPath(context, item.title))
                if (tf.exists()) {
                    try {
                        BitmapFactory.decodeFile(tf.absolutePath)?.asImageBitmap()?.let { bmp ->
                            t[item.title] = bmp
                        }
                    } catch (_: Exception) {
                    }
                }
            }
            a to t
        }
        autoSaves = autos
        thumbs = decodedMap
    }

    val spotlightTitle = remember(titles, autoSaves, titleMeta) {
        titles
            .filter { (titleMeta[it.title]?.lastPlayedMs ?: 0L) > 0L }
            .maxByOrNull { titleMeta[it.title]?.lastPlayedMs ?: 0L }
            ?: titles.firstOrNull { it.id == "BREW00005" }
            ?: titles.firstOrNull()
    }
    val spotlightHasAutoSave = spotlightTitle != null && autoSaves.contains(spotlightTitle.title)
    val spotlightIsRecent = spotlightTitle != null && (titleMeta[spotlightTitle.title]?.lastPlayedMs ?: 0L) > 0L

    val borderPulse by ledAnim.animateFloat(
        initialValue = 0.42f,
        targetValue = 0.96f,
        animationSpec = infiniteRepeatable(tween(1900, easing = LinearEasing), RepeatMode.Reverse),
        label = "hero_pulse"
    )

    val rows = remember(visibleTitles) { visibleTitles.chunked(2) }

    Box(
        modifier = Modifier
            .fillMaxSize()
            .background(palette.bg)
    ) {
        PersonaBackdrop()

        AmbientGlyphDrift(
            enabled = ambientMotionEnabled,
            burstKey = flareKey,
            burstColor = palette.primaryBright
        )

        DiagonalSpeedLinesOverlay(
            triggerKey = flareKey,
            enabled = ambientMotionEnabled,
            lineColor = palette.primaryBright,
            secondaryColor = palette.yellow
        )

        LazyColumn(
            modifier = Modifier
                .fillMaxSize()
                .padding(horizontal = 14.dp),
            verticalArrangement = Arrangement.spacedBy(12.dp),
            contentPadding = PaddingValues(top = 14.dp, bottom = 28.dp)
        ) {
            // Refined Hero Masthead with editorial checker trim, 5-theme cycle pill & interactive crest
            item {
                PersonaPanel(
                    containerColor = palette.surface.copy(alpha = 0.96f),
                    borderColor = palette.borderStrong,
                    shadowColor = palette.primary.copy(alpha = 0.55f),
                    shadowOffsetX = 2.5.dp,
                    shadowOffsetY = 2.5.dp,
                    borderWidth = 1.dp,
                    contentPadding = PaddingValues(0.dp)
                ) {
                    EditorialCheckerRibbon(
                        height = 4.dp,
                        primaryColor = palette.primary,
                        accentColor = palette.yellow
                    )
                    Row(
                        modifier = Modifier
                            .fillMaxWidth()
                            .padding(start = 14.dp, top = 11.dp, bottom = 11.dp, end = 12.dp),
                        verticalAlignment = Alignment.CenterVertically,
                        horizontalArrangement = Arrangement.SpaceBetween
                    ) {
                        Column(modifier = Modifier.weight(1f)) {
                            Row(
                                verticalAlignment = Alignment.CenterVertically,
                                horizontalArrangement = Arrangement.spacedBy(7.dp)
                            ) {
                                Text(
                                    text = "VALKYRIE // 7.3",
                                    style = MonoTabularStyle,
                                    color = palette.textMuted,
                                    fontSize = 8.6.sp,
                                    fontWeight = FontWeight.Bold,
                                    letterSpacing = 1.3.sp
                                )
                                Box(
                                    modifier = Modifier
                                        .size(5.dp)
                                        .rotate(45f)
                                        .alpha(ledAlpha)
                                        .background(palette.cyan)
                                )
                                Spacer(Modifier.weight(1f))
                                // 1-tap Theme Cycle Pill (cycles PHM / VLV / MDN / MRH / STR)
                                ThemeCyclePill(
                                    preset = palette.preset,
                                    onClick = {
                                        flareKey++
                                        onCycleTheme()
                                    }
                                )
                            }
                            Spacer(Modifier.height(8.dp))
                            PersonaTitlePlate(
                                text = "GUNTHER",
                                fontSize = 23.sp,
                                accentIndex = 2
                            )
                            Spacer(Modifier.height(5.dp))
                            Text(
                                text = "${palette.preset.tagline}  ·  A64 JIT + VULKAN",
                                style = MonoTabularStyle,
                                color = palette.textDim,
                                fontSize = 7.9.sp,
                                fontWeight = FontWeight.SemiBold,
                                letterSpacing = 0.9.sp
                            )
                            Spacer(Modifier.height(8.dp))
                            // Calm interactive terminal readout strip
                            Box(
                                modifier = Modifier
                                    .fillMaxWidth()
                                    .background(palette.inkDark.copy(alpha = 0.8f))
                                    .border(1.dp, palette.border)
                                    .clickable {
                                        haptics.performHapticFeedback(HapticFeedbackType.TextHandleMove)
                                        sfx?.play(SfxType.TAP)
                                        quipIndex++
                                        flareKey++
                                    }
                                    .padding(horizontal = 9.dp, vertical = 5.dp)
                            ) {
                                Text(
                                    text = "▸ ${ValkyrieReadouts.pick(ValkyrieState.IDLE, quipIndex)}",
                                    style = MonoTabularStyle,
                                    color = palette.ink.copy(alpha = 0.88f),
                                    fontSize = 8.3.sp,
                                    fontWeight = FontWeight.Medium,
                                    maxLines = 1,
                                    overflow = TextOverflow.Ellipsis
                                )
                            }
                        }

                        Spacer(Modifier.width(12.dp))

                        Box(
                            modifier = Modifier
                                .size(92.dp)
                                .background(palette.inkDark)
                                .border(1.dp, palette.border),
                            contentAlignment = Alignment.Center
                        ) {
                            CornerRegistrationTicks(color = palette.primary.copy(alpha = 0.65f), armDp = 6f, strokeDp = 1.4f)
                            ValkyrieEmblem(
                                state = ValkyrieState.IDLE,
                                size = 82.dp,
                                onClick = {
                                    quipIndex++
                                    flareKey++
                                }
                            )
                        }
                    }

                    PersonaSlashDivider(height = 2.dp, stripeColor = palette.primary, baseColor = palette.border)

                    // Calm 4-cell telemetry status strip
                    Row(
                        modifier = Modifier
                            .fillMaxWidth()
                            .background(palette.surfaceElevated.copy(alpha = 0.45f))
                    ) {
                        StatusCell(
                            label = "JIT",
                            value = if (caps.jitNative) "A64:${caps.jitBlocks}" else "IR:${caps.jitBlocks}",
                            accent = palette.magenta,
                            modifier = Modifier.weight(1f)
                        )
                        Box(Modifier.width(1.dp).height(36.dp).background(palette.border))
                        StatusCell(
                            label = "VK PIPE",
                            value = "${caps.vkPipelines}G/${caps.vkComputePipelines}C",
                            accent = palette.cyan,
                            modifier = Modifier.weight(1.1f)
                        )
                        Box(Modifier.width(1.dp).height(36.dp).background(palette.border))
                        StatusCell(
                            label = "SHD/TEX",
                            value = "${caps.vkShaderCache}/${caps.vkTexCacheHits}H",
                            accent = palette.yellow,
                            modifier = Modifier.weight(0.95f)
                        )
                        Box(Modifier.width(1.dp).height(36.dp).background(palette.border))
                        StatusCell(
                            label = "ARENA",
                            value = caps.directBudgetLabel,
                            accent = palette.ink,
                            modifier = Modifier.weight(1f)
                        )
                    }

                    Box(Modifier.fillMaxWidth().height(1.dp).background(palette.border))
                    Row(
                        modifier = Modifier
                            .fillMaxWidth()
                            .background(palette.inkDark)
                            .padding(horizontal = 12.dp, vertical = 5.dp),
                        horizontalArrangement = Arrangement.SpaceBetween,
                        verticalAlignment = Alignment.CenterVertically
                    ) {
                        Text(
                            text = "%02d READY  ·  %s  ·  HLE %d  PRX %d".format(titles.size, archBadge, caps.hleSymbols, caps.prxLoaded),
                            style = MonoTabularStyle,
                            color = palette.textDim,
                            fontSize = 7.8.sp,
                            fontWeight = FontWeight.SemiBold,
                            maxLines = 1,
                            overflow = TextOverflow.Ellipsis,
                            modifier = Modifier.weight(1f)
                        )
                        Box(
                            modifier = Modifier
                                .clip(SlantRectShape(2.5.dp))
                                .background(if (connectedGamepads > 0) palette.yellow else palette.primary)
                                .padding(horizontal = 6.dp, vertical = 1.5.dp)
                        ) {
                            Text(
                                text = if (connectedGamepads > 0) "PAD ×$connectedGamepads" else "LIVE v7.3",
                                style = MonoTabularStyle,
                                color = palette.onAccent(if (connectedGamepads > 0) palette.yellow else palette.primary),
                                fontSize = 7.6.sp,
                                fontWeight = FontWeight.Black
                            )
                        }
                    }
                }
            }

            // Live Mini System Pulse Strip (waveform + preload shader counter + tap to LAB / re-warm)
            item {
                SystemPulseStrip(
                    preload = preloadStatus,
                    shaderCacheCount = caps.vkShaderCache,
                    pipelineCount = caps.vkPipelines + caps.vkComputePipelines,
                    ambientMotionEnabled = ambientMotionEnabled,
                    onOpenLab = onOpenLab,
                    onRewarm = {
                        flareKey++
                        sfx?.play(SfxType.TAP)
                        onRewarmShaders()
                    }
                )
            }

            // Interactive Hero Spotlight / Last-Played Card
            if (spotlightTitle != null) {
                item {
                    HeroSpotlightCard(
                        item = spotlightTitle,
                        meta = titleMeta[spotlightTitle.title],
                        thumbBitmap = thumbs[spotlightTitle.title],
                        hasAutoSave = spotlightHasAutoSave,
                        isRecent = spotlightIsRecent,
                        caps = caps,
                        borderPulse = if (ambientMotionEnabled) borderPulse else 0.72f,
                        onPlay = { launchWithBurst(spotlightTitle, false) },
                        onResume = { launchWithBurst(spotlightTitle, true) }
                    )
                }
            }

            // Primary action strip (subtle slant CTAs)
            item {
                Row(
                    modifier = Modifier.fillMaxWidth(),
                    horizontalArrangement = Arrangement.spacedBy(8.dp)
                ) {
                    PersonaActionButton(
                        label = "LOAD PKG / ELF",
                        backgroundColor = palette.primary,
                        contentColor = palette.onPrimary,
                        borderColor = palette.primaryBright.copy(alpha = 0.6f),
                        shadowColor = palette.shadowColor,
                        modifier = Modifier.weight(1.3f),
                        leading = {
                            Icon(GuntherIcons.FolderOpen, contentDescription = null, tint = palette.onPrimary, modifier = Modifier.size(13.dp))
                        },
                        onClick = onImportBinary
                    )
                    PersonaActionButton(
                        label = "+ /APP0 DIR",
                        backgroundColor = palette.surfaceElevated,
                        contentColor = palette.cyan,
                        borderColor = palette.cyan.copy(alpha = 0.55f),
                        shadowColor = palette.shadowColor,
                        modifier = Modifier.weight(1.05f),
                        onClick = onImportGameFolder
                    )
                    PersonaActionButton(
                        label = "fPKG",
                        backgroundColor = palette.surfaceElevated,
                        contentColor = palette.yellow,
                        borderColor = palette.yellow.copy(alpha = 0.55f),
                        shadowColor = palette.shadowColor,
                        modifier = Modifier.weight(0.65f),
                        onClick = onInspectSamplePkg
                    )
                }
            }

            // Calm search bar + filter chips + sort toggle
            item {
                Column(verticalArrangement = Arrangement.spacedBy(8.dp)) {
                    OutlinedTextField(
                        value = searchQuery,
                        onValueChange = { searchQuery = it },
                        placeholder = {
                            Text(
                                "Search title, ID, or tag...",
                                style = MonoTabularStyle,
                                fontSize = 9.5.sp,
                                color = palette.textDim
                            )
                        },
                        trailingIcon = if (searchQuery.isNotEmpty()) {
                            {
                                Icon(
                                    GuntherIcons.Close,
                                    contentDescription = "Clear search",
                                    tint = palette.yellow,
                                    modifier = Modifier.size(16.dp).clickable {
                                        sfx?.play(SfxType.TAP)
                                        searchQuery = ""
                                    }
                                )
                            }
                        } else null,
                        singleLine = true,
                        textStyle = MonoTabularStyle.copy(color = palette.ink, fontSize = 11.sp, fontWeight = FontWeight.Medium),
                        colors = OutlinedTextFieldDefaults.colors(
                            focusedBorderColor = palette.primary,
                            unfocusedBorderColor = palette.border,
                            focusedContainerColor = palette.surface,
                            unfocusedContainerColor = palette.surface.copy(alpha = 0.85f),
                            cursorColor = palette.yellow
                        ),
                        shape = RectangleShape,
                        modifier = Modifier.fillMaxWidth()
                    )
                    Row(
                        modifier = Modifier.fillMaxWidth(),
                        horizontalArrangement = Arrangement.SpaceBetween,
                        verticalAlignment = Alignment.CenterVertically
                    ) {
                        Text(
                            text = "CARTRIDGES  [%02d]".format(visibleTitles.size),
                            style = MonoTabularStyle,
                            color = palette.textMuted,
                            fontSize = 8.4.sp,
                            letterSpacing = 1.2.sp,
                            fontWeight = FontWeight.Bold
                        )
                        PersonaTabChip(
                            label = "SORT: ${sortMode.label} ↻",
                            selected = sortMode != DeckSort.ORDER,
                            activeColor = palette.cyan,
                            inactiveColor = palette.surface,
                            fontSize = 7.8.sp,
                            verticalPadding = 3.5.dp,
                            horizontalPadding = 8.dp,
                            onClick = {
                                sfx?.play(SfxType.TAP)
                                val all = DeckSort.entries
                                sortMode = all[(sortMode.ordinal + 1) % all.size]
                            }
                        )
                    }
                    Row(
                        modifier = Modifier
                            .fillMaxWidth()
                            .horizontalScroll(rememberScrollState())
                            .padding(vertical = 1.dp),
                        horizontalArrangement = Arrangement.spacedBy(5.dp)
                    ) {
                        filters.forEachIndexed { idx, f ->
                            val active = selectedFilter == f
                            val cnt = if (f == "ALL") titles.size else titles.count { it.category == f }
                            val accent = when (idx % 4) {
                                0 -> palette.primary
                                1 -> palette.cyan
                                2 -> palette.yellow
                                else -> palette.magenta
                            }
                            PersonaTabChip(
                                label = if (cnt > 0) "$f $cnt" else f,
                                selected = active,
                                activeColor = accent,
                                fontSize = 8.sp,
                                verticalPadding = 4.5.dp,
                                horizontalPadding = 9.dp,
                                onClick = {
                                    if (selectedFilter != f) {
                                        sfx?.play(SfxType.TAP)
                                        selectedFilter = f
                                    }
                                }
                            )
                        }
                    }
                }
            }

            if (visibleTitles.isEmpty()) {
                item {
                    PersonaPanel(
                        containerColor = palette.surface,
                        borderColor = palette.border,
                        modifier = Modifier.fillMaxWidth()
                    ) {
                        Column(
                            modifier = Modifier.fillMaxWidth().padding(vertical = 16.dp),
                            horizontalAlignment = Alignment.CenterHorizontally,
                            verticalArrangement = Arrangement.spacedBy(8.dp)
                        ) {
                            ValkyrieEmblem(state = ValkyrieState.SCAN, size = 72.dp)
                            Text(
                                text = "NO MATCHING CARTRIDGES",
                                style = MonoTabularStyle,
                                color = palette.yellow,
                                fontSize = 10.5.sp,
                                fontWeight = FontWeight.Black,
                                letterSpacing = 1.sp
                            )
                            Text(
                                text = "Load any unencrypted x86-64 Orbis .elf, .self, .pkg, or /app0 directory.",
                                color = palette.textMuted,
                                fontSize = 10.5.sp
                            )
                        }
                    }
                }
            }

            itemsIndexed(
                items = rows,
                key = { _, pair -> pair.joinToString("_") { it.id } }
            ) { rowIdx, pair ->
                StaggeredRowEntrance(rowIndex = rowIdx) {
                    Row(
                        modifier = Modifier.fillMaxWidth(),
                        horizontalArrangement = Arrangement.spacedBy(10.dp)
                    ) {
                        pair.forEach { item ->
                            val indexNum = (titles.indexOf(item) + 1).coerceAtLeast(1)
                            val hasCustomCfg = remember(item.id, configVersion) {
                                TitleConfigStore.load(context, item.id).hasAnyOverride
                            }
                            CartridgeSleeve(
                                indexNum = indexNum,
                                item = item,
                                meta = titleMeta[item.title],
                                hasAutoSave = autoSaves.contains(item.title),
                                hasCustomCfg = hasCustomCfg,
                                thumbBitmap = thumbs[item.title],
                                onLaunch = { launchWithBurst(item, false) },
                                onResume = { launchWithBurst(item, true) },
                                onConfig = {
                                    sfx?.play(SfxType.TAP)
                                    configTarget = item
                                },
                                onDelete = if (item.isUserImported) ({ onDeleteUserTitle(item) }) else null,
                                modifier = Modifier.weight(1f)
                            )
                        }
                        if (pair.size == 1) {
                            Spacer(Modifier.weight(1f))
                        }
                    }
                }
            }

            item {
                PersonaPanel(
                    containerColor = palette.surface.copy(alpha = 0.78f),
                    borderColor = palette.border,
                    modifier = Modifier.padding(top = 4.dp)
                ) {
                    Row(
                        verticalAlignment = Alignment.CenterVertically,
                        horizontalArrangement = Arrangement.spacedBy(6.dp)
                    ) {
                        Box(Modifier.size(width = 3.dp, height = 10.dp).background(palette.yellow))
                        Text(
                            text = "SCOPE  ·  HOMEBREW ONLY",
                            style = MonoTabularStyle,
                            color = palette.yellow,
                            fontSize = 8.2.sp,
                            letterSpacing = 1.2.sp,
                            fontWeight = FontWeight.Bold
                        )
                    }
                    Spacer(Modifier.height(5.dp))
                    Text(
                        text = "Executes unencrypted x86-64 Orbis ELF64/fSELF homebrew binaries and inspects PARAM.SFO / \\x7FCNT PKG containers. Encrypted commercial retail PS4 games are NOT supported.",
                        color = palette.textDim,
                        fontSize = 10.sp,
                        lineHeight = 14.5.sp
                    )
                }
            }
        }
    }

    val cfgItem = configTarget
    if (cfgItem != null) {
        TitleOverrideDialog(
            item = cfgItem,
            hasAutoSave = autoSaves.contains(cfgItem.title),
            onDismiss = {
                sfx?.play(SfxType.BACK)
                configTarget = null
            },
            onSaved = {
                sfx?.play(SfxType.CONFIRM)
                configVersion++
                configTarget = null
            },
            onDeleteAutoSave = {
                sfx?.play(SfxType.BACK)
                try { File(SettingsStore.autoSavePath(context, cfgItem.title)).delete() } catch (_: Exception) {}
                configVersion++
            }
        )
    }
}

@Composable
private fun HeroSpotlightCard(
    item: HomebrewTitle,
    meta: TitleMeta?,
    thumbBitmap: ImageBitmap?,
    hasAutoSave: Boolean,
    isRecent: Boolean,
    caps: ValkyrieCaps,
    borderPulse: Float,
    onPlay: () -> Unit,
    onResume: () -> Unit
) {
    val palette = P
    val interaction = remember { MutableInteractionSource() }
    val pressed by interaction.collectIsPressedAsState()
    val scale by animateFloatAsState(
        targetValue = if (pressed) 0.985f else 1f,
        animationSpec = MotionTokens.detentSpring(),
        label = "spot_scale"
    )
    val accent = if (hasAutoSave) palette.yellow else palette.primary

    Column(
        modifier = Modifier
            .fillMaxWidth()
            .graphicsLayer { scaleX = scale; scaleY = scale }
            .background(palette.surfaceElevated.copy(alpha = 0.95f))
            .border(1.dp, accent.copy(alpha = borderPulse))
            .clickable(interactionSource = interaction, indication = null) {
                if (hasAutoSave) onResume() else onPlay()
            }
    ) {
        EditorialCheckerRibbon(
            height = 4.dp,
            primaryColor = accent,
            accentColor = palette.cyan
        )
        Row(
            modifier = Modifier
                .fillMaxWidth()
                .padding(11.dp),
            verticalAlignment = Alignment.CenterVertically,
            horizontalArrangement = Arrangement.spacedBy(12.dp)
        ) {
            // Wide CartridgeArt / live saved thumbnail showcase
            Box(
                modifier = Modifier
                    .width(116.dp)
                    .aspectRatio(16f / 10f)
                    .background(palette.inkDark)
                    .border(1.dp, palette.borderStrong)
            ) {
                if (thumbBitmap != null) {
                    Image(
                        bitmap = thumbBitmap,
                        contentDescription = null,
                        modifier = Modifier.fillMaxSize(),
                        contentScale = ContentScale.Crop
                    )
                } else {
                    CartridgeArt(item.id)
                }
                CornerRegistrationTicks(color = accent.copy(alpha = 0.72f), armDp = 6f, strokeDp = 1.3f)
                Box(
                    modifier = Modifier
                        .align(Alignment.TopStart)
                        .padding(4.dp)
                        .clip(SlantRectShape(2.dp))
                        .background(accent)
                        .padding(horizontal = 5.dp, vertical = 1.5.dp)
                ) {
                    Text(
                        text = if (hasAutoSave) "CONTINUE" else if (isRecent) "LAST PLAYED" else "SPOTLIGHT",
                        style = MonoTabularStyle,
                        color = palette.onAccent(accent),
                        fontSize = 6.6.sp,
                        fontWeight = FontWeight.Black,
                        letterSpacing = 0.5.sp
                    )
                }
            }

            Column(
                modifier = Modifier.weight(1f),
                verticalArrangement = Arrangement.spacedBy(4.dp)
            ) {
                Row(
                    verticalAlignment = Alignment.CenterVertically,
                    horizontalArrangement = Arrangement.spacedBy(5.dp)
                ) {
                    Text(
                        text = item.id,
                        style = MonoTabularStyle,
                        color = accent,
                        fontSize = 7.4.sp,
                        fontWeight = FontWeight.Bold,
                        letterSpacing = 0.7.sp
                    )
                    Text(
                        text = "·  ${if (caps.jitNative) "A64 JIT" else "IR"}  ·  ${caps.vkShaderCache} SHD",
                        style = MonoTabularStyle,
                        color = palette.cyan,
                        fontSize = 7.sp,
                        fontWeight = FontWeight.SemiBold,
                        maxLines = 1,
                        overflow = TextOverflow.Ellipsis
                    )
                }
                Text(
                    text = item.title,
                    color = palette.ink,
                    fontSize = 15.sp,
                    fontWeight = FontWeight.Black,
                    maxLines = 1,
                    overflow = TextOverflow.Ellipsis
                )
                Text(
                    text = formatLastPlayed(meta?.lastPlayedMs ?: 0L) ?: item.subtitle,
                    style = MonoTabularStyle,
                    color = palette.textMuted,
                    fontSize = 7.8.sp,
                    lineHeight = 11.sp,
                    maxLines = 1,
                    overflow = TextOverflow.Ellipsis
                )
                Spacer(Modifier.height(2.dp))
                Row(horizontalArrangement = Arrangement.spacedBy(6.dp)) {
                    PersonaActionButton(
                        label = if (hasAutoSave) "RESUME ▸" else "PLAY ▸",
                        backgroundColor = accent,
                        contentColor = palette.onAccent(accent),
                        borderColor = accent,
                        slantDp = 3.dp,
                        fontSize = 8.2.sp,
                        verticalPadding = 5.dp,
                        horizontalPadding = 10.dp,
                        onClick = { if (hasAutoSave) onResume() else onPlay() }
                    )
                    if (hasAutoSave) {
                        PersonaActionButton(
                            label = "BOOT",
                            backgroundColor = palette.inkDark,
                            contentColor = palette.ink,
                            borderColor = palette.borderStrong,
                            slantDp = 3.dp,
                            fontSize = 8.sp,
                            verticalPadding = 5.dp,
                            horizontalPadding = 8.dp,
                            onClick = onPlay
                        )
                    }
                }
            }
        }
    }
}

@Composable
private fun ThemeCyclePill(
    preset: PersonaThemePreset,
    onClick: () -> Unit
) {
    val palette = P
    val interaction = remember { MutableInteractionSource() }
    val pressed by interaction.collectIsPressedAsState()
    val scale by animateFloatAsState(
        targetValue = if (pressed) 0.93f else 1f,
        animationSpec = MotionTokens.detentSpring(),
        label = "theme_pill_s"
    )
    val shape = remember { SlantRectShape(3.dp) }
    Row(
        modifier = Modifier
            .graphicsLayer { scaleX = scale; scaleY = scale }
            .clip(shape)
            .background(palette.inkDark)
            .border(1.dp, palette.primary.copy(alpha = 0.6f), shape)
            .clickable(interactionSource = interaction, indication = null, onClick = onClick)
            .padding(horizontal = 7.dp, vertical = 3.dp),
        verticalAlignment = Alignment.CenterVertically,
        horizontalArrangement = Arrangement.spacedBy(4.dp)
    ) {
        Box(Modifier.size(5.dp).background(palette.primary))
        Box(Modifier.size(5.dp).background(palette.cyan))
        Box(Modifier.size(5.dp).background(palette.yellow))
        Text(
            text = preset.code,
            style = MonoTabularStyle,
            color = palette.ink,
            fontSize = 7.8.sp,
            fontWeight = FontWeight.Black,
            letterSpacing = 0.5.sp
        )
    }
}

@Composable
private fun StaggeredRowEntrance(
    rowIndex: Int,
    content: @Composable () -> Unit
) {
    var visible by remember { mutableStateOf(false) }
    LaunchedEffect(Unit) {
        delay((rowIndex.coerceAtMost(4) * 35L))
        visible = true
    }
    val alpha by animateFloatAsState(
        targetValue = if (visible) 1f else 0f,
        animationSpec = tween(MotionTokens.ENTER_MS, easing = MotionTokens.EaseOutCrisp),
        label = "row_alpha"
    )
    val lift by animateFloatAsState(
        targetValue = if (visible) 0f else 12f,
        animationSpec = tween(MotionTokens.ENTER_MS, easing = MotionTokens.EaseOutCrisp),
        label = "row_lift"
    )
    Box(
        modifier = Modifier.graphicsLayer {
            this.alpha = alpha
            translationY = lift * density
        }
    ) {
        content()
    }
}

@Composable
private fun TitleOverrideDialog(
    item: HomebrewTitle,
    hasAutoSave: Boolean,
    onDismiss: () -> Unit,
    onSaved: () -> Unit,
    onDeleteAutoSave: () -> Unit
) {
    val palette = P
    val context = LocalContext.current
    val sfx = LocalUiSfx.current
    var ov by remember(item.id) { mutableStateOf(TitleConfigStore.load(context, item.id)) }
    var shown by remember { mutableStateOf(false) }
    LaunchedEffect(Unit) { shown = true }
    val scale by animateFloatAsState(
        targetValue = if (shown) 1f else 0.94f,
        animationSpec = MotionTokens.snappySpring(),
        label = "dlg_scale"
    )
    val alpha by animateFloatAsState(
        targetValue = if (shown) 1f else 0f,
        animationSpec = tween(MotionTokens.FAST_MS),
        label = "dlg_alpha"
    )

    Dialog(onDismissRequest = onDismiss) {
        PersonaPanel(
            containerColor = palette.surface,
            borderColor = palette.borderStrong,
            shadowColor = palette.primary.copy(alpha = 0.4f),
            shadowOffsetX = 3.dp,
            shadowOffsetY = 3.dp,
            borderWidth = 1.dp,
            contentPadding = PaddingValues(14.dp),
            modifier = Modifier.graphicsLayer {
                scaleX = scale
                scaleY = scale
                this.alpha = alpha
            }
        ) {
            Column(verticalArrangement = Arrangement.spacedBy(10.dp)) {
                Row(
                    modifier = Modifier.fillMaxWidth(),
                    horizontalArrangement = Arrangement.SpaceBetween,
                    verticalAlignment = Alignment.CenterVertically
                ) {
                    Column(modifier = Modifier.weight(1f)) {
                        Text(
                            "OVERRIDE  ·  ${item.id}",
                            style = MonoTabularStyle,
                            color = palette.cyan,
                            fontSize = 8.sp,
                            fontWeight = FontWeight.Bold,
                            letterSpacing = 1.sp
                        )
                        Spacer(Modifier.height(2.dp))
                        Text(item.title, color = palette.ink, fontSize = 15.sp, fontWeight = FontWeight.Black, maxLines = 1, overflow = TextOverflow.Ellipsis)
                    }
                    Box(
                        modifier = Modifier
                            .size(28.dp)
                            .background(palette.surfaceElevated)
                            .border(1.dp, palette.border)
                            .clickable { onDismiss() },
                        contentAlignment = Alignment.Center
                    ) {
                        Icon(GuntherIcons.Close, contentDescription = "Close", tint = palette.ink, modifier = Modifier.size(14.dp))
                    }
                }
                PersonaSlashDivider(height = 2.dp, stripeColor = palette.cyan, baseColor = palette.border)

                Text("RESOLUTION", style = MonoTabularStyle, color = palette.textMuted, fontSize = 8.sp, fontWeight = FontWeight.Bold, letterSpacing = 0.8.sp)
                Row(horizontalArrangement = Arrangement.spacedBy(4.dp), modifier = Modifier.fillMaxWidth()) {
                    listOf(
                        Triple("AUTO", 0, 0),
                        Triple("320p", 320, 180),
                        Triple("540p", 960, 540),
                        Triple("720p", 1280, 720),
                        Triple("1080p", 1920, 1080)
                    ).forEach { (lbl, w, h) ->
                        OvPill(lbl, ov.renderWidth == w, palette.cyan, Modifier.weight(1f)) {
                            sfx?.play(SfxType.TAP)
                            ov = ov.copy(renderWidth = w, renderHeight = h)
                        }
                    }
                }

                Text("TARGET FPS", style = MonoTabularStyle, color = palette.textMuted, fontSize = 8.sp, fontWeight = FontWeight.Bold, letterSpacing = 0.8.sp)
                Row(horizontalArrangement = Arrangement.spacedBy(4.dp), modifier = Modifier.fillMaxWidth()) {
                    listOf("AUTO" to 0, "30" to 30, "60" to 60).forEach { (lbl, f) ->
                        OvPill(lbl, ov.targetFps == f, palette.primary, Modifier.weight(1f)) {
                            sfx?.play(SfxType.TAP)
                            ov = ov.copy(targetFps = f)
                        }
                    }
                }

                Text("SPEED", style = MonoTabularStyle, color = palette.textMuted, fontSize = 8.sp, fontWeight = FontWeight.Bold, letterSpacing = 0.8.sp)
                Row(horizontalArrangement = Arrangement.spacedBy(4.dp), modifier = Modifier.fillMaxWidth()) {
                    listOf("AUTO" to -1f, "1x" to 1f, "2x" to 2f, "MAX" to 0f).forEach { (lbl, spd) ->
                        OvPill(lbl, ov.speedMultiplier == spd, palette.yellow, Modifier.weight(1f)) {
                            sfx?.play(SfxType.TAP)
                            ov = ov.copy(speedMultiplier = spd)
                        }
                    }
                }

                Text("SCALING & AUDIO", style = MonoTabularStyle, color = palette.textMuted, fontSize = 8.sp, fontWeight = FontWeight.Bold, letterSpacing = 0.8.sp)
                Row(horizontalArrangement = Arrangement.spacedBy(4.dp), modifier = Modifier.fillMaxWidth()) {
                    OvPill("FLT:AUTO", ov.filterLinear == -1, palette.magenta, Modifier.weight(1f)) {
                        sfx?.play(SfxType.TAP); ov = ov.copy(filterLinear = -1)
                    }
                    OvPill("LIN", ov.filterLinear == 1, palette.cyan, Modifier.weight(0.75f)) {
                        sfx?.play(SfxType.TAP); ov = ov.copy(filterLinear = 1)
                    }
                    OvPill("NEAR", ov.filterLinear == 0, palette.yellow, Modifier.weight(0.75f)) {
                        sfx?.play(SfxType.TAP); ov = ov.copy(filterLinear = 0)
                    }
                    OvPill(if (ov.audioEnabled == 0) "MUTE" else if (ov.audioEnabled == 1) "AUD:ON" else "AUD:AUTO", ov.audioEnabled != -1, palette.primary, Modifier.weight(1f)) {
                        sfx?.play(SfxType.TAP)
                        val nxt = when (ov.audioEnabled) { -1 -> 1; 1 -> 0; else -> -1 }
                        ov = ov.copy(audioEnabled = nxt)
                    }
                }

                if (hasAutoSave) {
                    PersonaActionButton(
                        label = "DELETE AUTO-SAVE STATE",
                        backgroundColor = palette.inkDark,
                        contentColor = palette.danger,
                        borderColor = palette.danger.copy(alpha = 0.65f),
                        modifier = Modifier.fillMaxWidth(),
                        verticalPadding = 7.dp,
                        onClick = onDeleteAutoSave
                    )
                }

                Row(horizontalArrangement = Arrangement.spacedBy(8.dp), modifier = Modifier.fillMaxWidth()) {
                    PersonaActionButton(
                        label = "RESET",
                        backgroundColor = palette.surfaceElevated,
                        contentColor = palette.ink,
                        borderColor = palette.borderStrong,
                        modifier = Modifier.weight(1f),
                        verticalPadding = 8.dp,
                        onClick = {
                            TitleConfigStore.save(context, TitleOverride(item.id))
                            onSaved()
                        }
                    )
                    PersonaActionButton(
                        label = "SAVE ▸",
                        backgroundColor = palette.primary,
                        contentColor = palette.onPrimary,
                        borderColor = palette.primaryBright.copy(alpha = 0.6f),
                        modifier = Modifier.weight(1.2f),
                        verticalPadding = 8.dp,
                        onClick = {
                            TitleConfigStore.save(context, ov)
                            onSaved()
                        }
                    )
                }
            }
        }
    }
}

@Composable
private fun StatusCell(
    label: String,
    value: String,
    accent: Color,
    modifier: Modifier = Modifier
) {
    val palette = P
    Column(
        modifier = modifier.padding(horizontal = 7.dp, vertical = 5.dp),
        verticalArrangement = Arrangement.spacedBy(1.5.dp)
    ) {
        Text(
            text = label,
            style = MonoTabularStyle,
            color = accent.copy(alpha = 0.88f),
            fontSize = 6.8.sp,
            fontWeight = FontWeight.Bold,
            letterSpacing = 0.8.sp
        )
        Text(
            text = value,
            style = MonoTabularStyle,
            color = palette.ink,
            fontSize = 8.6.sp,
            fontWeight = FontWeight.Bold,
            maxLines = 1,
            overflow = TextOverflow.Ellipsis
        )
    }
}

@Composable
private fun OvPill(
    label: String,
    selected: Boolean,
    accentColor: Color,
    modifier: Modifier = Modifier,
    onClick: () -> Unit
) {
    PersonaTabChip(
        label = label,
        selected = selected,
        activeColor = accentColor,
        fontSize = 8.sp,
        verticalPadding = 5.dp,
        horizontalPadding = 3.dp,
        slantDp = 3.dp,
        modifier = modifier,
        onClick = onClick
    )
}

@Composable
private fun CartridgeSleeve(
    indexNum: Int,
    item: HomebrewTitle,
    meta: TitleMeta?,
    hasAutoSave: Boolean,
    hasCustomCfg: Boolean,
    thumbBitmap: ImageBitmap?,
    onLaunch: () -> Unit,
    onResume: () -> Unit,
    onConfig: () -> Unit,
    onDelete: (() -> Unit)?,
    modifier: Modifier = Modifier
) {
    val palette = P
    val accentBar = when (item.id) {
        "BREW00005" -> palette.primary
        "BREW00001" -> palette.cyan
        "BREW00002" -> palette.magenta
        "BREW00003" -> palette.yellow
        "BREW00004" -> Color(0xFF256BFF)
        else -> palette.primary
    }
    val onAccentBar = palette.onAccent(accentBar)

    val interaction = remember { MutableInteractionSource() }
    val pressed by interaction.collectIsPressedAsState()
    val scale by animateFloatAsState(
        targetValue = if (pressed) 0.965f else 1f,
        animationSpec = MotionTokens.detentSpring(),
        label = "sleeve_scale"
    )
    val borderCol by animateColorAsState(
        targetValue = if (pressed || hasCustomCfg) accentBar.copy(alpha = 0.85f) else palette.border,
        animationSpec = tween(MotionTokens.FAST_MS),
        label = "sleeve_bdr"
    )

    Column(
        modifier = modifier
            .graphicsLayer {
                scaleX = scale
                scaleY = scale
            }
            .background(palette.surface)
            .border(1.dp, borderCol)
            .clickable(interactionSource = interaction, indication = null, onClick = onLaunch)
    ) {
        Box(
            modifier = Modifier
                .fillMaxWidth()
                .aspectRatio(16f / 10f)
                .background(palette.inkDark)
        ) {
            if (thumbBitmap != null) {
                Image(
                    bitmap = thumbBitmap,
                    contentDescription = null,
                    modifier = Modifier.fillMaxSize(),
                    contentScale = ContentScale.Crop
                )
            } else {
                CartridgeArt(item.id)
            }
            // Crisp clean index / PLAYABLE badge
            Box(
                modifier = Modifier
                    .align(Alignment.TopStart)
                    .padding(6.dp)
                    .clip(SlantRectShape(2.5.dp))
                    .background(if (item.isGameDir) palette.yellow else accentBar)
                    .padding(horizontal = 5.5.dp, vertical = 1.5.dp)
            ) {
                Text(
                    text = if (item.isGameDir) "PLAYABLE" else "%02d".format(indexNum),
                    style = MonoTabularStyle,
                    color = if (item.isGameDir) palette.inkDark else onAccentBar,
                    fontSize = 7.4.sp,
                    fontWeight = FontWeight.Black,
                    letterSpacing = 0.4.sp
                )
            }
            Row(
                modifier = Modifier
                    .align(Alignment.TopEnd)
                    .padding(6.dp),
                horizontalArrangement = Arrangement.spacedBy(4.dp)
            ) {
                Box(
                    modifier = Modifier
                        .size(22.dp)
                        .background(if (hasCustomCfg) palette.yellow else palette.inkDark.copy(alpha = 0.82f))
                        .border(1.dp, if (hasCustomCfg) palette.yellow else palette.ink.copy(alpha = 0.25f))
                        .clickable { onConfig() },
                    contentAlignment = Alignment.Center
                ) {
                    Icon(
                        GuntherIcons.Sliders,
                        contentDescription = "Per-title config",
                        tint = if (hasCustomCfg) palette.inkDark else palette.ink.copy(alpha = 0.85f),
                        modifier = Modifier.size(11.dp)
                    )
                }
                if (onDelete != null) {
                    Box(
                        modifier = Modifier
                            .size(22.dp)
                            .background(palette.danger.copy(alpha = 0.92f))
                            .clickable { onDelete() },
                        contentAlignment = Alignment.Center
                    ) {
                        Icon(GuntherIcons.Trash, contentDescription = "Remove", tint = Color.White, modifier = Modifier.size(11.dp))
                    }
                }
            }
        }

        Box(Modifier.fillMaxWidth().height(2.dp).background(accentBar))

        Column(
            modifier = Modifier
                .fillMaxWidth()
                .padding(horizontal = 9.dp, vertical = 8.dp),
            verticalArrangement = Arrangement.spacedBy(2.dp)
        ) {
            Row(
                modifier = Modifier.fillMaxWidth(),
                horizontalArrangement = Arrangement.SpaceBetween,
                verticalAlignment = Alignment.CenterVertically
            ) {
                Text(
                    text = item.id,
                    style = MonoTabularStyle,
                    color = accentBar.copy(alpha = 0.9f),
                    fontSize = 7.4.sp,
                    fontWeight = FontWeight.Bold,
                    letterSpacing = 0.6.sp
                )
                if ((meta?.playCount ?: 0) > 0) {
                    Text(
                        text = "×${meta?.playCount}",
                        style = MonoTabularStyle,
                        color = palette.yellow,
                        fontSize = 7.4.sp,
                        fontWeight = FontWeight.Bold
                    )
                }
            }
            Text(
                text = item.title,
                color = palette.ink,
                fontSize = 12.2.sp,
                fontWeight = FontWeight.Black,
                maxLines = 1,
                overflow = TextOverflow.Ellipsis
            )
            Text(
                text = formatLastPlayed(meta?.lastPlayedMs ?: 0L) ?: item.tag,
                style = MonoTabularStyle,
                color = palette.textDim,
                fontSize = 7.8.sp,
                fontFamily = FontFamily.Monospace,
                maxLines = 1
            )
        }

        Box(Modifier.fillMaxWidth().height(1.dp).background(palette.border))

        Row(modifier = Modifier.fillMaxWidth().height(30.dp)) {
            Box(
                modifier = Modifier
                    .weight(1f)
                    .fillMaxHeight()
                    .background(palette.surfaceElevated)
                    .clickable { onLaunch() },
                contentAlignment = Alignment.Center
            ) {
                Text(
                    text = "BOOT ▸",
                    style = MonoTabularStyle,
                    color = palette.ink,
                    fontSize = 8.6.sp,
                    fontWeight = FontWeight.Black,
                    letterSpacing = 1.sp
                )
            }
            if (hasAutoSave) {
                Box(Modifier.width(1.dp).fillMaxHeight().background(palette.border))
                Box(
                    modifier = Modifier
                        .width(42.dp)
                        .fillMaxHeight()
                        .background(palette.yellow)
                        .clickable { onResume() },
                    contentAlignment = Alignment.Center
                ) {
                    Text(
                        text = "RS",
                        style = MonoTabularStyle,
                        color = palette.inkDark,
                        fontSize = 8.4.sp,
                        fontWeight = FontWeight.Black
                    )
                }
            }
        }
    }
}

private fun formatLastPlayed(ms: Long): String? {
    if (ms <= 0L) return null
    val diffSec = ((System.currentTimeMillis() - ms) / 1000L).coerceAtLeast(0L)
    return when {
        diffSec < 60L -> "PLAYED JUST NOW"
        diffSec < 3600L -> "PLAYED ${diffSec / 60L}M AGO"
        diffSec < 86400L -> "PLAYED ${diffSec / 3600L}H AGO"
        else -> "PLAYED ${diffSec / 86400L}D AGO"
    }
}
