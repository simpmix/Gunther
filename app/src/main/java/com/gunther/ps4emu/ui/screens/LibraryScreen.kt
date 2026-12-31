package com.gunther.ps4emu.ui.screens

import android.graphics.BitmapFactory
import androidx.compose.animation.core.LinearEasing
import androidx.compose.animation.core.RepeatMode
import androidx.compose.animation.core.animateFloat
import androidx.compose.animation.core.infiniteRepeatable
import androidx.compose.animation.core.rememberInfiniteTransition
import androidx.compose.animation.core.tween
import androidx.compose.foundation.Image
import androidx.compose.foundation.background
import androidx.compose.foundation.border
import androidx.compose.foundation.clickable
import androidx.compose.foundation.horizontalScroll
import androidx.compose.foundation.layout.*
import androidx.compose.foundation.lazy.LazyColumn
import androidx.compose.foundation.lazy.items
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
import androidx.compose.ui.draw.drawBehind
import androidx.compose.ui.draw.rotate
import androidx.compose.ui.geometry.Offset
import androidx.compose.ui.graphics.Color
import androidx.compose.ui.graphics.ImageBitmap
import androidx.compose.ui.graphics.Path
import androidx.compose.ui.graphics.RectangleShape
import androidx.compose.ui.graphics.asImageBitmap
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
import com.gunther.ps4emu.native.SettingsStore
import com.gunther.ps4emu.native.TitleConfigStore
import com.gunther.ps4emu.native.TitleMeta
import com.gunther.ps4emu.native.TitleOverride
import com.gunther.ps4emu.native.ValkyrieCaps
import com.gunther.ps4emu.ui.components.CartridgeArt
import com.gunther.ps4emu.ui.components.ValkyrieEmblem
import com.gunther.ps4emu.ui.components.ValkyrieReadouts
import com.gunther.ps4emu.ui.components.ValkyrieState
import com.gunther.ps4emu.ui.theme.*
import kotlinx.coroutines.Dispatchers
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
    connectedGamepads: Int,
    resumeVersion: Int,
    onLaunchTitle: (HomebrewTitle, Boolean) -> Unit,
    onDeleteUserTitle: (HomebrewTitle) -> Unit,
    onImportBinary: () -> Unit,
    onImportGameFolder: () -> Unit,
    onInspectSamplePkg: () -> Unit
) {
    val palette = P
    val context = LocalContext.current
    val haptics = LocalHapticFeedback.current
    var selectedFilter by remember { mutableStateOf("ALL") }
    var searchQuery by remember { mutableStateOf("") }
    var sortMode by remember { mutableStateOf(DeckSort.ORDER) }
    var quipIndex by remember { mutableIntStateOf(0) }
    var configTarget by remember { mutableStateOf<HomebrewTitle?>(null) }
    var configVersion by remember { mutableIntStateOf(0) }
    val filters = listOf("ALL", "GAME", "PM4", "VIDEO", "DIAG", "USER")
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
        targetValue = 0.28f,
        animationSpec = infiniteRepeatable(tween(900, easing = LinearEasing), RepeatMode.Reverse),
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

    val quickResumeTitle = remember(titles, autoSaves, titleMeta) {
        titles
            .filter { autoSaves.contains(it.title) }
            .maxByOrNull { titleMeta[it.title]?.lastPlayedMs ?: 0L }
    }

    val rows = remember(visibleTitles) { visibleTitles.chunked(2) }

    Box(
        modifier = Modifier
            .fillMaxSize()
            .background(palette.bg)
    ) {
        PersonaBackdrop()

        LazyColumn(
            modifier = Modifier
                .fillMaxSize()
                .padding(horizontal = 14.dp),
            verticalArrangement = Arrangement.spacedBy(12.dp),
            contentPadding = PaddingValues(top = 14.dp, bottom = 28.dp)
        ) {
            // Explosive Persona Project Valkyrie Masthead
            item {
                PersonaPanel(
                    containerColor = palette.inkDark.copy(alpha = 0.94f),
                    borderColor = palette.ink,
                    shadowColor = palette.primary,
                    shadowOffsetX = 5.dp,
                    shadowOffsetY = 5.dp,
                    borderWidth = 2.dp,
                    contentPadding = PaddingValues(0.dp)
                ) {
                    Row(
                        modifier = Modifier
                            .fillMaxWidth()
                            .padding(start = 12.dp, top = 12.dp, bottom = 10.dp, end = 10.dp),
                        verticalAlignment = Alignment.CenterVertically,
                        horizontalArrangement = Arrangement.SpaceBetween
                    ) {
                        Column(modifier = Modifier.weight(1f)) {
                            Row(
                                verticalAlignment = Alignment.CenterVertically,
                                horizontalArrangement = Arrangement.spacedBy(6.dp)
                            ) {
                                Box(
                                    modifier = Modifier
                                        .clip(SlantRectShape(4.dp))
                                        .background(palette.primary)
                                        .border(1.dp, palette.ink, SlantRectShape(4.dp))
                                        .padding(horizontal = 7.dp, vertical = 2.dp)
                                ) {
                                    Text(
                                        text = palette.preset.code,
                                        style = MonoTabularStyle,
                                        color = palette.onPrimary,
                                        fontSize = 8.5.sp,
                                        fontWeight = FontWeight.Black
                                    )
                                }
                                Text(
                                    text = "VALKYRIE // 7.3",
                                    style = MonoTabularStyle,
                                    color = palette.yellow,
                                    fontSize = 9.5.sp,
                                    fontWeight = FontWeight.Black,
                                    letterSpacing = 1.4.sp
                                )
                                Box(
                                    modifier = Modifier
                                        .size(7.dp)
                                        .rotate(45f)
                                        .alpha(ledAlpha)
                                        .background(palette.cyan)
                                )
                            }
                            Spacer(Modifier.height(7.dp))
                            PersonaTitlePlate(
                                text = "GUNTHER",
                                fontSize = 23.sp,
                                accentIndex = 2,
                                invertedStart = true
                            )
                            Spacer(Modifier.height(7.dp))
                            Text(
                                text = "ORBIS ENGINE // A64 JIT + VULKAN",
                                style = MonoTabularStyle,
                                color = palette.textMuted,
                                fontSize = 8.2.sp,
                                fontWeight = FontWeight.Bold,
                                letterSpacing = 0.8.sp
                            )
                            Spacer(Modifier.height(7.dp))
                            // Slanted interactive terminal readout strip
                            Box(
                                modifier = Modifier
                                    .fillMaxWidth()
                                    .clip(SlantRectShape(6.dp))
                                    .background(palette.surfaceElevated)
                                    .border(1.4.dp, palette.cyan, SlantRectShape(6.dp))
                                    .clickable {
                                        haptics.performHapticFeedback(HapticFeedbackType.TextHandleMove)
                                        quipIndex++
                                    }
                                    .padding(horizontal = 10.dp, vertical = 5.dp)
                            ) {
                                Text(
                                    text = "▸ ${ValkyrieReadouts.pick(ValkyrieState.IDLE, quipIndex)}",
                                    style = MonoTabularStyle,
                                    color = palette.ink,
                                    fontSize = 8.8.sp,
                                    fontWeight = FontWeight.Bold,
                                    maxLines = 1,
                                    overflow = TextOverflow.Ellipsis
                                )
                            }
                        }

                        Spacer(Modifier.width(8.dp))

                        Box(
                            modifier = Modifier
                                .size(96.dp)
                                .drawBehind {
                                    drawRect(palette.yellow, Offset(3.dp.toPx(), 3.dp.toPx()), size)
                                }
                                .background(palette.surface)
                                .border(1.8.dp, palette.ink),
                            contentAlignment = Alignment.Center
                        ) {
                            CornerRegistrationTicks(color = palette.primary, armDp = 7f, strokeDp = 2f)
                            ValkyrieEmblem(
                                state = ValkyrieState.IDLE,
                                size = 86.dp,
                                onClick = {
                                    haptics.performHapticFeedback(HapticFeedbackType.TextHandleMove)
                                    quipIndex++
                                }
                            )
                        }
                    }

                    PersonaSlashDivider(height = 4.dp, stripeColor = palette.primary, baseColor = palette.inkDark)

                    // Vivid 4-cell Persona HP/SP-colored telemetry status strip
                    Row(
                        modifier = Modifier
                            .fillMaxWidth()
                            .background(palette.surface)
                    ) {
                        StatusCell(
                            label = "JIT",
                            value = if (caps.jitNative) "A64:${caps.jitBlocks}" else "IR:${caps.jitBlocks}",
                            accent = palette.magenta,
                            modifier = Modifier.weight(1f)
                        )
                        Box(Modifier.width(1.5.dp).height(38.dp).background(palette.inkDark))
                        StatusCell(
                            label = "VK PIPE",
                            value = "${caps.vkPipelines}G/${caps.vkComputePipelines}C",
                            accent = palette.cyan,
                            modifier = Modifier.weight(1.15f)
                        )
                        Box(Modifier.width(1.5.dp).height(38.dp).background(palette.inkDark))
                        StatusCell(
                            label = "SHD/TEX",
                            value = "${caps.vkShaderCache}/${caps.vkTexCacheHits}H",
                            accent = palette.yellow,
                            modifier = Modifier.weight(0.95f)
                        )
                        Box(Modifier.width(1.5.dp).height(38.dp).background(palette.inkDark))
                        StatusCell(
                            label = "ARENA",
                            value = caps.directBudgetLabel,
                            accent = palette.ink,
                            modifier = Modifier.weight(1f)
                        )
                    }

                    Box(Modifier.fillMaxWidth().height(1.5.dp).background(palette.border))
                    Row(
                        modifier = Modifier
                            .fillMaxWidth()
                            .background(palette.inkDark)
                            .padding(horizontal = 10.dp, vertical = 5.dp),
                        horizontalArrangement = Arrangement.SpaceBetween,
                        verticalAlignment = Alignment.CenterVertically
                    ) {
                        Text(
                            text = "%02d READY  //  %s  //  HLE %d  PRX %d".format(titles.size, archBadge, caps.hleSymbols, caps.prxLoaded),
                            style = MonoTabularStyle,
                            color = palette.textMuted,
                            fontSize = 8.sp,
                            fontWeight = FontWeight.Bold,
                            maxLines = 1,
                            overflow = TextOverflow.Ellipsis,
                            modifier = Modifier.weight(1f)
                        )
                        Box(
                            modifier = Modifier
                                .clip(SlantRectShape(4.dp))
                                .background(if (connectedGamepads > 0) palette.yellow else palette.primary)
                                .padding(horizontal = 7.dp, vertical = 1.dp)
                        ) {
                            Text(
                                text = if (connectedGamepads > 0) "PAD x$connectedGamepads" else "LIVE v7.3",
                                style = MonoTabularStyle,
                                color = if (connectedGamepads > 0) palette.inkDark else palette.onPrimary,
                                fontSize = 8.sp,
                                fontWeight = FontWeight.Black
                            )
                        }
                    }
                }
            }

            // Continue Auto-Save Banner styled as high-voltage slanted resume slab
            if (quickResumeTitle != null) {
                item {
                    val qrThumb = thumbs[quickResumeTitle.title]
                    Row(
                        modifier = Modifier
                            .fillMaxWidth()
                            .drawBehind {
                                drawRect(palette.inkDark, Offset(4.dp.toPx(), 4.dp.toPx()), size)
                            }
                            .background(palette.yellow)
                            .border(2.dp, palette.inkDark)
                            .clickable { onLaunchTitle(quickResumeTitle, true) }
                            .padding(8.dp),
                        verticalAlignment = Alignment.CenterVertically,
                        horizontalArrangement = Arrangement.spacedBy(10.dp)
                    ) {
                        Box(
                            modifier = Modifier
                                .size(width = 60.dp, height = 38.dp)
                                .background(palette.inkDark)
                                .border(1.6.dp, palette.inkDark),
                            contentAlignment = Alignment.Center
                        ) {
                            if (qrThumb != null) {
                                Image(
                                    bitmap = qrThumb,
                                    contentDescription = null,
                                    modifier = Modifier.fillMaxSize(),
                                    contentScale = ContentScale.Crop
                                )
                            } else {
                                CartridgeArt(quickResumeTitle.id)
                            }
                        }
                        Column(modifier = Modifier.weight(1f)) {
                            Text(
                                text = "CONTINUE // AUTO-SAVE READY",
                                style = MonoTabularStyle,
                                color = palette.inkDark.copy(alpha = 0.72f),
                                fontSize = 8.sp,
                                fontWeight = FontWeight.Black,
                                letterSpacing = 0.9.sp
                            )
                            Text(
                                text = quickResumeTitle.title,
                                color = palette.inkDark,
                                fontSize = 13.5.sp,
                                fontWeight = FontWeight.Black,
                                maxLines = 1,
                                overflow = TextOverflow.Ellipsis
                            )
                        }
                        Box(
                            modifier = Modifier
                                .clip(SlantRectShape(6.dp))
                                .background(palette.inkDark)
                                .border(1.4.dp, palette.ink, SlantRectShape(6.dp))
                                .padding(horizontal = 11.dp, vertical = 6.dp)
                        ) {
                            Text(
                                text = "RESUME ▸",
                                style = MonoTabularStyle,
                                color = palette.yellow,
                                fontSize = 9.sp,
                                fontWeight = FontWeight.Black,
                                letterSpacing = 0.8.sp
                            )
                        }
                    }
                }
            }

            // Signature skewed Persona primary action row
            item {
                Row(
                    modifier = Modifier.fillMaxWidth(),
                    horizontalArrangement = Arrangement.spacedBy(8.dp)
                ) {
                    PersonaActionButton(
                        label = "LOAD PKG / ELF",
                        backgroundColor = palette.primary,
                        contentColor = palette.onPrimary,
                        borderColor = palette.ink,
                        shadowColor = palette.inkDark,
                        modifier = Modifier.weight(1.3f),
                        leading = {
                            Icon(GuntherIcons.FolderOpen, contentDescription = null, tint = palette.onPrimary, modifier = Modifier.size(14.dp))
                        },
                        onClick = onImportBinary
                    )
                    PersonaActionButton(
                        label = "+ /APP0 DIR",
                        backgroundColor = palette.inkDark,
                        contentColor = palette.cyan,
                        borderColor = palette.cyan,
                        shadowColor = palette.primary,
                        modifier = Modifier.weight(1.05f),
                        onClick = onImportGameFolder
                    )
                    PersonaActionButton(
                        label = "fPKG",
                        backgroundColor = palette.yellow,
                        contentColor = palette.inkDark,
                        borderColor = palette.inkDark,
                        shadowColor = palette.ink,
                        modifier = Modifier.weight(0.65f),
                        onClick = onInspectSamplePkg
                    )
                }
            }

            // Search bar + angled filter chips + sort toggle
            item {
                Column(verticalArrangement = Arrangement.spacedBy(7.dp)) {
                    OutlinedTextField(
                        value = searchQuery,
                        onValueChange = { searchQuery = it },
                        placeholder = {
                            Text(
                                "SEARCH TITLE, ID, OR TAG...",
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
                                    modifier = Modifier.size(16.dp).clickable { searchQuery = "" }
                                )
                            }
                        } else null,
                        singleLine = true,
                        textStyle = MonoTabularStyle.copy(color = palette.ink, fontSize = 11.sp, fontWeight = FontWeight.Bold),
                        colors = OutlinedTextFieldDefaults.colors(
                            focusedBorderColor = palette.primary,
                            unfocusedBorderColor = palette.ink,
                            focusedContainerColor = palette.inkDark,
                            unfocusedContainerColor = palette.inkDark.copy(alpha = 0.92f),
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
                        Box(
                            modifier = Modifier
                                .clip(SlantRectShape(5.dp))
                                .background(palette.ink)
                                .padding(horizontal = 8.dp, vertical = 2.dp)
                        ) {
                            Text(
                                text = "CARTRIDGES [%02d]".format(visibleTitles.size),
                                style = MonoTabularStyle,
                                color = palette.inkDark,
                                fontSize = 8.8.sp,
                                letterSpacing = 1.sp,
                                fontWeight = FontWeight.Black
                            )
                        }
                        PersonaTabChip(
                            label = "SORT: ${sortMode.label} ↻",
                            selected = sortMode != DeckSort.ORDER,
                            activeColor = palette.cyan,
                            inactiveColor = palette.surface,
                            fontSize = 8.sp,
                            verticalPadding = 3.dp,
                            horizontalPadding = 9.dp,
                            onClick = {
                                val all = DeckSort.entries
                                sortMode = all[(sortMode.ordinal + 1) % all.size]
                            }
                        )
                    }
                    Row(
                        modifier = Modifier
                            .fillMaxWidth()
                            .horizontalScroll(rememberScrollState())
                            .padding(vertical = 2.dp),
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
                                label = if (cnt > 0) "$f:$cnt" else f,
                                selected = active,
                                activeColor = accent,
                                fontSize = 8.sp,
                                verticalPadding = 4.dp,
                                horizontalPadding = 9.dp,
                                onClick = { selectedFilter = f }
                            )
                        }
                    }
                }
            }

            if (visibleTitles.isEmpty()) {
                item {
                    PersonaPanel(
                        containerColor = palette.surface,
                        borderColor = palette.ink,
                        shadowColor = palette.primary,
                        modifier = Modifier.fillMaxWidth()
                    ) {
                        Column(
                            modifier = Modifier.fillMaxWidth().padding(vertical = 12.dp),
                            horizontalAlignment = Alignment.CenterHorizontally,
                            verticalArrangement = Arrangement.spacedBy(8.dp)
                        ) {
                            ValkyrieEmblem(state = ValkyrieState.SCAN, size = 76.dp)
                            Text(
                                text = "NO MATCHING CARTRIDGES",
                                style = MonoTabularStyle,
                                color = palette.yellow,
                                fontSize = 11.sp,
                                fontWeight = FontWeight.Black,
                                letterSpacing = 1.sp
                            )
                            Text(
                                text = "Load any unencrypted x86-64 Orbis .elf, .self, .pkg, or /app0 directory.",
                                color = palette.textMuted,
                                fontSize = 11.sp
                            )
                        }
                    }
                }
            }

            items(rows) { pair ->
                Row(
                    modifier = Modifier.fillMaxWidth(),
                    horizontalArrangement = Arrangement.spacedBy(12.dp)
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
                            onLaunch = { onLaunchTitle(item, false) },
                            onResume = { onLaunchTitle(item, true) },
                            onConfig = { configTarget = item },
                            onDelete = if (item.isUserImported) ({ onDeleteUserTitle(item) }) else null,
                            modifier = Modifier.weight(1f)
                        )
                    }
                    if (pair.size == 1) {
                        Spacer(Modifier.weight(1f))
                    }
                }
            }

            item {
                PersonaPanel(
                    containerColor = palette.inkDark.copy(alpha = 0.94f),
                    borderColor = palette.yellow,
                    shadowColor = palette.primary,
                    shadowOffsetX = 3.dp,
                    shadowOffsetY = 3.dp,
                    borderWidth = 1.4.dp,
                    modifier = Modifier.padding(top = 4.dp)
                ) {
                    Text(
                        text = "SCOPE // HOMEBREW ONLY",
                        style = MonoTabularStyle,
                        color = palette.yellow,
                        fontSize = 9.sp,
                        letterSpacing = 1.4.sp,
                        fontWeight = FontWeight.Black
                    )
                    Spacer(Modifier.height(4.dp))
                    Text(
                        text = "Executes unencrypted x86-64 Orbis ELF64/fSELF homebrew binaries and inspects PARAM.SFO / \\x7FCNT PKG containers. Encrypted commercial retail PS4 games are NOT supported.",
                        color = palette.textMuted,
                        fontSize = 10.5.sp,
                        lineHeight = 15.sp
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
            onDismiss = { configTarget = null },
            onSaved = {
                configVersion++
                configTarget = null
            },
            onDeleteAutoSave = {
                try { File(SettingsStore.autoSavePath(context, cfgItem.title)).delete() } catch (_: Exception) {}
                configVersion++
            }
        )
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
    var ov by remember(item.id) { mutableStateOf(TitleConfigStore.load(context, item.id)) }

    Dialog(onDismissRequest = onDismiss) {
        PersonaPanel(
            containerColor = palette.surface,
            borderColor = palette.ink,
            shadowColor = palette.primary,
            shadowOffsetX = 5.dp,
            shadowOffsetY = 5.dp,
            borderWidth = 2.dp,
            contentPadding = PaddingValues(14.dp)
        ) {
            Column(verticalArrangement = Arrangement.spacedBy(9.dp)) {
                Row(
                    modifier = Modifier.fillMaxWidth(),
                    horizontalArrangement = Arrangement.SpaceBetween,
                    verticalAlignment = Alignment.CenterVertically
                ) {
                    Column(modifier = Modifier.weight(1f)) {
                        Box(
                            modifier = Modifier
                                .clip(SlantRectShape(4.dp))
                                .background(palette.cyan)
                                .padding(horizontal = 6.dp, vertical = 1.dp)
                        ) {
                            Text("OVERRIDE // ${item.id}", style = MonoTabularStyle, color = palette.inkDark, fontSize = 8.sp, fontWeight = FontWeight.Black)
                        }
                        Spacer(Modifier.height(3.dp))
                        Text(item.title, color = palette.ink, fontSize = 15.sp, fontWeight = FontWeight.Black, maxLines = 1, overflow = TextOverflow.Ellipsis)
                    }
                    Box(
                        modifier = Modifier
                            .size(28.dp)
                            .background(palette.primary)
                            .border(1.4.dp, palette.ink)
                            .clickable { onDismiss() },
                        contentAlignment = Alignment.Center
                    ) {
                        Icon(GuntherIcons.Close, contentDescription = "Close", tint = palette.onPrimary, modifier = Modifier.size(15.dp))
                    }
                }
                PersonaSlashDivider(height = 3.dp, stripeColor = palette.yellow, baseColor = palette.inkDark)

                Text("RESOLUTION", style = MonoTabularStyle, color = palette.yellow, fontSize = 8.5.sp, fontWeight = FontWeight.Black)
                Row(horizontalArrangement = Arrangement.spacedBy(4.dp), modifier = Modifier.fillMaxWidth()) {
                    listOf(
                        Triple("AUTO", 0, 0),
                        Triple("320p", 320, 180),
                        Triple("540p", 960, 540),
                        Triple("720p", 1280, 720),
                        Triple("1080p", 1920, 1080)
                    ).forEach { (lbl, w, h) ->
                        OvPill(lbl, ov.renderWidth == w, palette.cyan, Modifier.weight(1f)) {
                            ov = ov.copy(renderWidth = w, renderHeight = h)
                        }
                    }
                }

                Text("TARGET FPS", style = MonoTabularStyle, color = palette.cyan, fontSize = 8.5.sp, fontWeight = FontWeight.Black)
                Row(horizontalArrangement = Arrangement.spacedBy(4.dp), modifier = Modifier.fillMaxWidth()) {
                    listOf("AUTO" to 0, "30" to 30, "60" to 60).forEach { (lbl, f) ->
                        OvPill(lbl, ov.targetFps == f, palette.primary, Modifier.weight(1f)) {
                            ov = ov.copy(targetFps = f)
                        }
                    }
                }

                Text("SPEED", style = MonoTabularStyle, color = palette.magenta, fontSize = 8.5.sp, fontWeight = FontWeight.Black)
                Row(horizontalArrangement = Arrangement.spacedBy(4.dp), modifier = Modifier.fillMaxWidth()) {
                    listOf("AUTO" to -1f, "1x" to 1f, "2x" to 2f, "MAX" to 0f).forEach { (lbl, spd) ->
                        OvPill(lbl, ov.speedMultiplier == spd, palette.yellow, Modifier.weight(1f)) {
                            ov = ov.copy(speedMultiplier = spd)
                        }
                    }
                }

                Text("SCALING & AUDIO", style = MonoTabularStyle, color = palette.ink, fontSize = 8.5.sp, fontWeight = FontWeight.Black)
                Row(horizontalArrangement = Arrangement.spacedBy(4.dp), modifier = Modifier.fillMaxWidth()) {
                    OvPill("FLT:AUTO", ov.filterLinear == -1, palette.magenta, Modifier.weight(1f)) { ov = ov.copy(filterLinear = -1) }
                    OvPill("LIN", ov.filterLinear == 1, palette.cyan, Modifier.weight(0.75f)) { ov = ov.copy(filterLinear = 1) }
                    OvPill("NEAR", ov.filterLinear == 0, palette.yellow, Modifier.weight(0.75f)) { ov = ov.copy(filterLinear = 0) }
                    OvPill(if (ov.audioEnabled == 0) "MUTE" else if (ov.audioEnabled == 1) "AUD:ON" else "AUD:AUTO", ov.audioEnabled != -1, palette.primary, Modifier.weight(1f)) {
                        val nxt = when (ov.audioEnabled) { -1 -> 1; 1 -> 0; else -> -1 }
                        ov = ov.copy(audioEnabled = nxt)
                    }
                }

                if (hasAutoSave) {
                    PersonaActionButton(
                        label = "DELETE AUTO-SAVE STATE",
                        backgroundColor = palette.inkDark,
                        contentColor = palette.danger,
                        borderColor = palette.danger,
                        shadowColor = palette.inkDark,
                        modifier = Modifier.fillMaxWidth(),
                        verticalPadding = 7.dp,
                        onClick = onDeleteAutoSave
                    )
                }

                Row(horizontalArrangement = Arrangement.spacedBy(8.dp), modifier = Modifier.fillMaxWidth()) {
                    PersonaActionButton(
                        label = "RESET",
                        backgroundColor = palette.inkDark,
                        contentColor = palette.ink,
                        borderColor = palette.ink,
                        shadowColor = palette.inkDark,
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
                        borderColor = palette.ink,
                        shadowColor = palette.inkDark,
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
        modifier = modifier.padding(horizontal = 6.dp, vertical = 5.dp),
        verticalArrangement = Arrangement.spacedBy(2.dp)
    ) {
        Text(
            text = label,
            style = MonoTabularStyle,
            color = accent,
            fontSize = 7.sp,
            fontWeight = FontWeight.Black,
            letterSpacing = 0.8.sp
        )
        Text(
            text = value,
            style = MonoTabularStyle,
            color = palette.ink,
            fontSize = 8.8.sp,
            fontWeight = FontWeight.Black,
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
        slantDp = 4.dp,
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
        "BREW00004" -> Color(0xFF0A5CFF)
        else -> palette.primary
    }
    val onAccentBar = if (accentBar == palette.yellow || accentBar == palette.cyan) palette.inkDark else Color.White

    Column(
        modifier = modifier
            .drawBehind {
                drawRect(
                    color = accentBar,
                    topLeft = Offset(3.5.dp.toPx(), 3.5.dp.toPx()),
                    size = size
                )
            }
            .background(palette.surface)
            .border(1.8.dp, palette.ink)
            .clickable { onLaunch() }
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
            // Top-left starburst / slanted badge
            Box(
                modifier = Modifier
                    .align(Alignment.TopStart)
                    .padding(5.dp)
                    .rotate(-3f)
                    .background(if (item.isGameDir) palette.yellow else accentBar)
                    .border(1.2.dp, palette.inkDark)
                    .padding(horizontal = 5.dp, vertical = 1.5.dp)
            ) {
                Text(
                    text = if (item.isGameDir) "PLAYABLE" else "%02d".format(indexNum),
                    style = MonoTabularStyle,
                    color = if (item.isGameDir) palette.inkDark else onAccentBar,
                    fontSize = 7.8.sp,
                    fontWeight = FontWeight.Black
                )
            }
            Row(
                modifier = Modifier
                    .align(Alignment.TopEnd)
                    .padding(5.dp),
                horizontalArrangement = Arrangement.spacedBy(3.dp)
            ) {
                Box(
                    modifier = Modifier
                        .size(22.dp)
                        .background(if (hasCustomCfg) palette.yellow else palette.inkDark.copy(alpha = 0.9f))
                        .border(1.2.dp, if (hasCustomCfg) palette.inkDark else palette.ink)
                        .clickable { onConfig() },
                    contentAlignment = Alignment.Center
                ) {
                    Icon(
                        GuntherIcons.Sliders,
                        contentDescription = "Per-title config",
                        tint = if (hasCustomCfg) palette.inkDark else palette.ink,
                        modifier = Modifier.size(12.dp)
                    )
                }
                if (onDelete != null) {
                    Box(
                        modifier = Modifier
                            .size(22.dp)
                            .background(palette.danger)
                            .border(1.2.dp, palette.ink)
                            .clickable { onDelete() },
                        contentAlignment = Alignment.Center
                    ) {
                        Icon(GuntherIcons.Trash, contentDescription = "Remove", tint = Color.White, modifier = Modifier.size(12.dp))
                    }
                }
            }
        }

        Box(Modifier.fillMaxWidth().height(2.dp).background(accentBar))

        Column(
            modifier = Modifier
                .fillMaxWidth()
                .padding(horizontal = 8.dp, vertical = 7.dp),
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
                    color = if (accentBar == palette.primary && palette.preset == PersonaThemePreset.PHANTOM) palette.primaryBright else accentBar,
                    fontSize = 7.8.sp,
                    fontWeight = FontWeight.Black,
                    letterSpacing = 0.6.sp
                )
                if ((meta?.playCount ?: 0) > 0) {
                    Text(
                        text = "x${meta?.playCount}",
                        style = MonoTabularStyle,
                        color = palette.yellow,
                        fontSize = 7.8.sp,
                        fontWeight = FontWeight.Black
                    )
                }
            }
            Text(
                text = item.title,
                color = palette.ink,
                fontSize = 12.sp,
                fontWeight = FontWeight.Black,
                maxLines = 1,
                overflow = TextOverflow.Ellipsis
            )
            Text(
                text = formatLastPlayed(meta?.lastPlayedMs ?: 0L) ?: item.tag,
                style = MonoTabularStyle,
                color = palette.textMuted,
                fontSize = 8.sp,
                fontFamily = FontFamily.Monospace,
                maxLines = 1
            )
        }

        Box(Modifier.fillMaxWidth().height(1.5.dp).background(palette.inkDark))

        Row(modifier = Modifier.fillMaxWidth().height(30.dp)) {
            Box(
                modifier = Modifier
                    .weight(1f)
                    .fillMaxHeight()
                    .background(palette.ink)
                    .clickable { onLaunch() },
                contentAlignment = Alignment.Center
            ) {
                Text(
                    text = "BOOT ▸",
                    style = MonoTabularStyle,
                    color = palette.inkDark,
                    fontSize = 9.sp,
                    fontWeight = FontWeight.Black,
                    letterSpacing = 1.sp
                )
            }
            if (hasAutoSave) {
                Box(Modifier.width(1.5.dp).fillMaxHeight().background(palette.inkDark))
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
                        fontSize = 8.5.sp,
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
