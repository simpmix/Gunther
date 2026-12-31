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
import androidx.compose.foundation.shape.RoundedCornerShape
import androidx.compose.material3.Icon
import androidx.compose.material3.OutlinedTextField
import androidx.compose.material3.OutlinedTextFieldDefaults
import androidx.compose.material3.Text
import androidx.compose.runtime.*
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.draw.alpha
import androidx.compose.ui.draw.clip
import androidx.compose.ui.graphics.Color
import androidx.compose.ui.graphics.ImageBitmap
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

    // Subtle pulsing status LED alpha
    val ledAnim = rememberInfiniteTransition(label = "deck_led")
    val ledAlpha by ledAnim.animateFloat(
        initialValue = 1f,
        targetValue = 0.28f,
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

    val quickResumeTitle = remember(titles, autoSaves, titleMeta) {
        titles
            .filter { autoSaves.contains(it.title) }
            .maxByOrNull { titleMeta[it.title]?.lastPlayedMs ?: 0L }
    }

    val rows = remember(visibleTitles) { visibleTitles.chunked(2) }

    Box(
        modifier = Modifier
            .fillMaxSize()
            .background(VoidBlack)
    ) {
        BlueprintDotGrid(dotColor = Color(0xFF1A1A1E))

        LazyColumn(
            modifier = Modifier
                .fillMaxSize()
                .padding(horizontal = 14.dp),
            verticalArrangement = Arrangement.spacedBy(10.dp),
            contentPadding = PaddingValues(top = 14.dp, bottom = 28.dp)
        ) {
            // Project Valkyrie monochrome hardware masthead
            item {
                Column(
                    modifier = Modifier
                        .fillMaxWidth()
                        .background(VoidBlack.copy(alpha = 0.85f))
                        .border(1.dp, HairlineStrong, RoundedCornerShape(RadiusPanel))
                ) {
                    Row(
                        modifier = Modifier
                            .fillMaxWidth()
                            .padding(start = 14.dp, top = 12.dp, bottom = 10.dp, end = 10.dp),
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
                                        .clip(RoundedCornerShape(RadiusBadge))
                                        .background(PureWhite)
                                        .padding(horizontal = 5.dp, vertical = 1.dp)
                                ) {
                                    Text(
                                        text = "0x4F",
                                        style = MonoTabularStyle,
                                        color = VoidBlack,
                                        fontSize = 8.5.sp,
                                        fontWeight = FontWeight.Black
                                    )
                                }
                                Text(
                                    text = "VALKYRIE // 7.3",
                                    style = MonoTabularStyle,
                                    color = ZincDim,
                                    fontSize = 9.5.sp,
                                    letterSpacing = 1.8.sp
                                )
                                // Live pulsing hardware status LED
                                Box(
                                    modifier = Modifier
                                        .size(5.dp)
                                        .alpha(ledAlpha)
                                        .background(PureWhite)
                                )
                            }
                            Spacer(Modifier.height(4.dp))
                            Text(
                                text = "GUNTHER",
                                color = PureWhite,
                                fontSize = 30.sp,
                                letterSpacing = 4.sp,
                                fontWeight = FontWeight.Black,
                                lineHeight = 31.sp
                            )
                            Spacer(Modifier.height(3.dp))
                            Text(
                                text = "ORBIS OS ENGINE // ARM64 JIT + VULKAN",
                                style = MonoTabularStyle,
                                color = TextMuted,
                                fontSize = 8.2.sp,
                                letterSpacing = 0.9.sp
                            )
                            Spacer(Modifier.height(8.dp))
                            Box(
                                modifier = Modifier
                                    .fillMaxWidth()
                                    .background(SurfaceCard)
                                    .border(1.dp, Hairline, RoundedCornerShape(RadiusBadge))
                                    .clickable {
                                        haptics.performHapticFeedback(HapticFeedbackType.TextHandleMove)
                                        quipIndex++
                                    }
                                    .padding(horizontal = 8.dp, vertical = 5.dp)
                            ) {
                                Text(
                                    text = "> ${ValkyrieReadouts.pick(ValkyrieState.IDLE, quipIndex)}",
                                    style = MonoTabularStyle,
                                    color = OffWhite,
                                    fontSize = 9.sp,
                                    maxLines = 1,
                                    overflow = TextOverflow.Ellipsis
                                )
                            }
                        }

                        Spacer(Modifier.width(8.dp))

                        Box(
                            modifier = Modifier
                                .size(98.dp)
                                .background(CarbonBg)
                                .border(1.dp, Hairline, RoundedCornerShape(RadiusControl)),
                            contentAlignment = Alignment.Center
                        ) {
                            CornerRegistrationTicks(color = HairlineStrong, armDp = 6f, strokeDp = 1f)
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

                    // Live 4-cell Valkyrie subsystem status strip
                    Box(Modifier.fillMaxWidth().height(1.dp).background(Hairline))
                    Row(
                        modifier = Modifier
                            .fillMaxWidth()
                            .background(CarbonBg)
                    ) {
                        StatusCell(
                            label = "JIT",
                            value = if (caps.jitNative) "A64:${caps.jitBlocks}" else "IR:${caps.jitBlocks}",
                            modifier = Modifier.weight(1f)
                        )
                        Box(Modifier.width(1.dp).height(34.dp).background(Hairline))
                        StatusCell(
                            label = "VK PIPE",
                            value = "${caps.vkPipelines}G/${caps.vkComputePipelines}C",
                            modifier = Modifier.weight(1.15f)
                        )
                        Box(Modifier.width(1.dp).height(34.dp).background(Hairline))
                        StatusCell(
                            label = "SHD / TEX",
                            value = "${caps.vkShaderCache} / ${caps.vkTexCacheHits}H",
                            modifier = Modifier.weight(0.95f)
                        )
                        Box(Modifier.width(1.dp).height(34.dp).background(Hairline))
                        StatusCell(
                            label = "ARENA",
                            value = caps.directBudgetLabel,
                            modifier = Modifier.weight(1f)
                        )
                    }

                    Box(Modifier.fillMaxWidth().height(1.dp).background(Hairline))
                    Row(
                        modifier = Modifier
                            .fillMaxWidth()
                            .background(SurfaceCard)
                            .padding(horizontal = 12.dp, vertical = 5.dp),
                        horizontalArrangement = Arrangement.SpaceBetween,
                        verticalAlignment = Alignment.CenterVertically
                    ) {
                        Text(
                            text = "%02d READY  //  %s  //  HLE %d  PRX %d".format(titles.size, archBadge, caps.hleSymbols, caps.prxLoaded),
                            style = MonoTabularStyle,
                            color = TextMuted,
                            fontSize = 8.sp,
                            letterSpacing = 0.5.sp,
                            maxLines = 1,
                            overflow = TextOverflow.Ellipsis,
                            modifier = Modifier.weight(1f)
                        )
                        Text(
                            text = if (connectedGamepads > 0) "PAD: x$connectedGamepads" else "v7.3.0",
                            style = MonoTabularStyle,
                            color = PureWhite,
                            fontSize = 8.5.sp,
                            fontWeight = FontWeight.Bold,
                            letterSpacing = 0.8.sp
                        )
                    }
                }
            }

            if (quickResumeTitle != null) {
                item {
                    val qrThumb = thumbs[quickResumeTitle.title]
                    Row(
                        modifier = Modifier
                            .fillMaxWidth()
                            .background(PureWhite)
                            .border(1.dp, PureWhite, RoundedCornerShape(RadiusControl))
                            .clickable { onLaunchTitle(quickResumeTitle, true) }
                            .padding(8.dp),
                        verticalAlignment = Alignment.CenterVertically,
                        horizontalArrangement = Arrangement.spacedBy(10.dp)
                    ) {
                        Box(
                            modifier = Modifier
                                .size(width = 56.dp, height = 36.dp)
                                .background(VoidBlack)
                                .border(1.dp, VoidBlack),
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
                                text = "CONTINUE AUTO-SAVE",
                                style = MonoTabularStyle,
                                color = VoidBlack.copy(alpha = 0.65f),
                                fontSize = 8.sp,
                                letterSpacing = 1.2.sp,
                                fontWeight = FontWeight.Bold
                            )
                            Text(
                                text = quickResumeTitle.title,
                                color = VoidBlack,
                                fontSize = 13.sp,
                                fontWeight = FontWeight.Black,
                                maxLines = 1,
                                overflow = TextOverflow.Ellipsis
                            )
                        }
                        Box(
                            modifier = Modifier
                                .background(VoidBlack)
                                .padding(horizontal = 10.dp, vertical = 6.dp)
                        ) {
                            Text(
                                text = "RESUME ▸",
                                style = MonoTabularStyle,
                                color = PureWhite,
                                fontSize = 9.5.sp,
                                fontWeight = FontWeight.Bold,
                                letterSpacing = 0.8.sp
                            )
                        }
                    }
                }
            }

            item {
                Row(
                    modifier = Modifier.fillMaxWidth(),
                    horizontalArrangement = Arrangement.spacedBy(8.dp)
                ) {
                    Box(
                        modifier = Modifier
                            .weight(1.25f)
                            .background(PureWhite)
                            .border(1.dp, PureWhite, RoundedCornerShape(RadiusControl))
                            .clickable { onImportBinary() }
                            .padding(vertical = 10.dp, horizontal = 8.dp),
                        contentAlignment = Alignment.Center
                    ) {
                        Row(verticalAlignment = Alignment.CenterVertically, horizontalArrangement = Arrangement.spacedBy(5.dp)) {
                            Icon(GuntherIcons.FolderOpen, contentDescription = null, tint = VoidBlack, modifier = Modifier.size(13.dp))
                            Text(
                                text = "LOAD BIN / PKG",
                                style = MonoTabularStyle,
                                color = VoidBlack,
                                fontSize = 9.sp,
                                fontWeight = FontWeight.Black,
                                letterSpacing = 0.6.sp,
                                maxLines = 1
                            )
                        }
                    }
                    Box(
                        modifier = Modifier
                            .weight(1.05f)
                            .background(SurfaceElevated)
                            .border(1.dp, PureWhite, RoundedCornerShape(RadiusControl))
                            .clickable { onImportGameFolder() }
                            .padding(vertical = 10.dp, horizontal = 8.dp),
                        contentAlignment = Alignment.Center
                    ) {
                        Text(
                            text = "+ /APP0 DIR",
                            style = MonoTabularStyle,
                            color = PureWhite,
                            fontSize = 9.sp,
                            fontWeight = FontWeight.Black,
                            letterSpacing = 0.6.sp,
                            maxLines = 1
                        )
                    }
                    Box(
                        modifier = Modifier
                            .weight(0.7f)
                            .background(SurfaceCard)
                            .border(1.dp, HairlineStrong, RoundedCornerShape(RadiusControl))
                            .clickable { onInspectSamplePkg() }
                            .padding(vertical = 10.dp, horizontal = 6.dp),
                        contentAlignment = Alignment.Center
                    ) {
                        Text(
                            text = "fPKG",
                            style = MonoTabularStyle,
                            color = OffWhite,
                            fontSize = 9.sp,
                            fontWeight = FontWeight.Bold,
                            letterSpacing = 0.6.sp,
                            maxLines = 1
                        )
                    }
                }
            }

            // Compact search bar + Category filter + Sort cycle row
            item {
                Column(verticalArrangement = Arrangement.spacedBy(6.dp)) {
                    OutlinedTextField(
                        value = searchQuery,
                        onValueChange = { searchQuery = it },
                        placeholder = {
                            Text(
                                "SEARCH TITLE, ID, OR TAG...",
                                style = MonoTabularStyle,
                                fontSize = 9.5.sp,
                                color = ZincDim
                            )
                        },
                        trailingIcon = if (searchQuery.isNotEmpty()) {
                            {
                                Icon(
                                    GuntherIcons.Close,
                                    contentDescription = "Clear search",
                                    tint = PureWhite,
                                    modifier = Modifier.size(16.dp).clickable { searchQuery = "" }
                                )
                            }
                        } else null,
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
                        modifier = Modifier.fillMaxWidth()
                    )
                    Row(
                        modifier = Modifier.fillMaxWidth(),
                        horizontalArrangement = Arrangement.SpaceBetween,
                        verticalAlignment = Alignment.CenterVertically
                    ) {
                        Text(
                            text = "CARTRIDGES [%02d]".format(visibleTitles.size),
                            style = MonoTabularStyle,
                            color = ZincDim,
                            fontSize = 9.sp,
                            letterSpacing = 1.4.sp,
                            fontWeight = FontWeight.Bold
                        )
                        Box(
                            modifier = Modifier
                                .background(SurfaceCard)
                                .border(1.dp, HairlineStrong, RoundedCornerShape(RadiusBadge))
                                .clickable {
                                    val all = DeckSort.entries
                                    sortMode = all[(sortMode.ordinal + 1) % all.size]
                                }
                                .padding(horizontal = 7.dp, vertical = 2.dp)
                        ) {
                            Text(
                                text = "SORT: ${sortMode.label} ↻",
                                style = MonoTabularStyle,
                                color = OffWhite,
                                fontSize = 8.sp,
                                fontWeight = FontWeight.Bold
                            )
                        }
                    }
                    Row(
                        modifier = Modifier.fillMaxWidth().horizontalScroll(rememberScrollState()),
                        horizontalArrangement = Arrangement.spacedBy(3.dp)
                    ) {
                        filters.forEach { f ->
                            val active = selectedFilter == f
                            val cnt = if (f == "ALL") titles.size else titles.count { it.category == f }
                            Box(
                                modifier = Modifier
                                    .background(if (active) PureWhite else SurfaceCard)
                                    .border(1.dp, if (active) PureWhite else Hairline, RoundedCornerShape(RadiusBadge))
                                    .clickable { selectedFilter = f }
                                    .padding(horizontal = 6.dp, vertical = 3.dp)
                            ) {
                                Text(
                                    text = if (cnt > 0) "$f:$cnt" else f,
                                    style = MonoTabularStyle,
                                    color = if (active) VoidBlack else TextMuted,
                                    fontSize = 7.8.sp,
                                    fontWeight = FontWeight.Bold,
                                    maxLines = 1
                                )
                            }
                        }
                    }
                }
            }

            if (visibleTitles.isEmpty()) {
                item {
                    Column(
                        modifier = Modifier
                            .fillMaxWidth()
                            .background(SurfaceCard)
                            .border(1.dp, Hairline, RoundedCornerShape(RadiusPanel))
                            .padding(22.dp),
                        horizontalAlignment = Alignment.CenterHorizontally,
                        verticalArrangement = Arrangement.spacedBy(8.dp)
                    ) {
                        ValkyrieEmblem(state = ValkyrieState.SCAN, size = 72.dp)
                        Text(
                            text = "NO IMPORTED BINARIES YET",
                            style = MonoTabularStyle,
                            color = OffWhite,
                            fontSize = 10.sp,
                            fontWeight = FontWeight.Bold,
                            letterSpacing = 1.sp
                        )
                        Text(
                            text = "Load any unencrypted x86-64 Orbis .elf or .self file and it persists here.",
                            color = ZincDim,
                            fontSize = 11.sp
                        )
                    }
                }
            }

            items(rows) { pair ->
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
                Column(
                    modifier = Modifier
                        .fillMaxWidth()
                        .padding(top = 4.dp)
                        .background(CarbonBg)
                        .border(1.dp, Hairline, RoundedCornerShape(RadiusControl))
                        .padding(12.dp)
                ) {
                    Text(
                        text = "SCOPE // HOMEBREW ONLY",
                        style = MonoTabularStyle,
                        color = OffWhite,
                        fontSize = 9.sp,
                        letterSpacing = 1.5.sp,
                        fontWeight = FontWeight.Bold
                    )
                    Spacer(Modifier.height(4.dp))
                    Text(
                        text = "Executes unencrypted x86-64 Orbis ELF64/fSELF homebrew binaries and inspects PARAM.SFO / \\x7FCNT PKG containers. Encrypted commercial retail PS4 games are NOT supported.",
                        color = ZincDim,
                        fontSize = 10.5.sp,
                        lineHeight = 15.sp
                    )
                }
            }
        }
    }

    // Sharp Monochrome Per-Title Override Config Dialog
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
    val context = LocalContext.current
    var ov by remember(item.id) { mutableStateOf(TitleConfigStore.load(context, item.id)) }

    Dialog(onDismissRequest = onDismiss) {
        Column(
            modifier = Modifier
                .fillMaxWidth()
                .background(CarbonBg)
                .border(1.5.dp, PureWhite, RoundedCornerShape(RadiusPanel))
                .padding(14.dp),
            verticalArrangement = Arrangement.spacedBy(10.dp)
        ) {
            Row(
                modifier = Modifier.fillMaxWidth(),
                horizontalArrangement = Arrangement.SpaceBetween,
                verticalAlignment = Alignment.CenterVertically
            ) {
                Column {
                    Text("PER-TITLE OVERRIDE // ${item.id}", style = MonoTabularStyle, color = ZincDim, fontSize = 8.5.sp)
                    Text(item.title, color = PureWhite, fontSize = 15.sp, fontWeight = FontWeight.Black)
                }
                Box(
                    modifier = Modifier
                        .size(26.dp)
                        .border(1.dp, HairlineStrong)
                        .clickable { onDismiss() },
                    contentAlignment = Alignment.Center
                ) {
                    Icon(GuntherIcons.Close, contentDescription = "Close", tint = PureWhite, modifier = Modifier.size(14.dp))
                }
            }
            Box(Modifier.fillMaxWidth().height(1.dp).background(Hairline))

            Text("RESOLUTION", style = MonoTabularStyle, color = TextMuted, fontSize = 8.5.sp)
            Row(horizontalArrangement = Arrangement.spacedBy(4.dp), modifier = Modifier.fillMaxWidth()) {
                listOf(
                    Triple("AUTO", 0, 0),
                    Triple("320p", 320, 180),
                    Triple("540p", 960, 540),
                    Triple("720p", 1280, 720),
                    Triple("1080p", 1920, 1080)
                ).forEach { (lbl, w, h) ->
                    OvPill(lbl, ov.renderWidth == w, Modifier.weight(1f)) {
                        ov = ov.copy(renderWidth = w, renderHeight = h)
                    }
                }
            }

            Text("TARGET FPS", style = MonoTabularStyle, color = TextMuted, fontSize = 8.5.sp)
            Row(horizontalArrangement = Arrangement.spacedBy(4.dp), modifier = Modifier.fillMaxWidth()) {
                listOf("AUTO" to 0, "30" to 30, "60" to 60).forEach { (lbl, f) ->
                    OvPill(lbl, ov.targetFps == f, Modifier.weight(1f)) {
                        ov = ov.copy(targetFps = f)
                    }
                }
            }

            Text("SPEED", style = MonoTabularStyle, color = TextMuted, fontSize = 8.5.sp)
            Row(horizontalArrangement = Arrangement.spacedBy(4.dp), modifier = Modifier.fillMaxWidth()) {
                listOf("AUTO" to -1f, "1x" to 1f, "2x" to 2f, "MAX" to 0f).forEach { (lbl, spd) ->
                    OvPill(lbl, ov.speedMultiplier == spd, Modifier.weight(1f)) {
                        ov = ov.copy(speedMultiplier = spd)
                    }
                }
            }

            Text("SCALING & AUDIO", style = MonoTabularStyle, color = TextMuted, fontSize = 8.5.sp)
            Row(horizontalArrangement = Arrangement.spacedBy(4.dp), modifier = Modifier.fillMaxWidth()) {
                OvPill("FLT:AUTO", ov.filterLinear == -1, Modifier.weight(1f)) { ov = ov.copy(filterLinear = -1) }
                OvPill("LIN", ov.filterLinear == 1, Modifier.weight(0.75f)) { ov = ov.copy(filterLinear = 1) }
                OvPill("NEAR", ov.filterLinear == 0, Modifier.weight(0.75f)) { ov = ov.copy(filterLinear = 0) }
                OvPill(if (ov.audioEnabled == 0) "MUTE" else if (ov.audioEnabled == 1) "AUD:ON" else "AUD:AUTO", false, Modifier.weight(1f)) {
                    val nxt = when (ov.audioEnabled) { -1 -> 1; 1 -> 0; else -> -1 }
                    ov = ov.copy(audioEnabled = nxt)
                }
            }

            if (hasAutoSave) {
                Box(
                    modifier = Modifier
                        .fillMaxWidth()
                        .background(SurfaceCard)
                        .border(1.dp, HairlineStrong)
                        .clickable { onDeleteAutoSave() }
                        .padding(vertical = 7.dp),
                    contentAlignment = Alignment.Center
                ) {
                    Text("DELETE AUTO-SAVE STATE", style = MonoTabularStyle, color = OffWhite, fontSize = 9.sp, fontWeight = FontWeight.Bold)
                }
            }

            Row(horizontalArrangement = Arrangement.spacedBy(6.dp), modifier = Modifier.fillMaxWidth()) {
                Box(
                    modifier = Modifier
                        .weight(1f)
                        .border(1.dp, HairlineStrong)
                        .clickable {
                            TitleConfigStore.save(context, TitleOverride(item.id))
                            onSaved()
                        }
                        .padding(vertical = 8.dp),
                    contentAlignment = Alignment.Center
                ) {
                    Text("RESET GLOBAL", style = MonoTabularStyle, color = TextMuted, fontSize = 9.sp, fontWeight = FontWeight.Bold)
                }
                Box(
                    modifier = Modifier
                        .weight(1f)
                        .background(PureWhite)
                        .clickable {
                            TitleConfigStore.save(context, ov)
                            onSaved()
                        }
                        .padding(vertical = 8.dp),
                    contentAlignment = Alignment.Center
                ) {
                    Text("SAVE", style = MonoTabularStyle, color = VoidBlack, fontSize = 9.5.sp, fontWeight = FontWeight.Black)
                }
            }
        }
    }
}

@Composable
private fun StatusCell(
    label: String,
    value: String,
    modifier: Modifier = Modifier
) {
    Column(
        modifier = modifier.padding(horizontal = 7.dp, vertical = 5.dp),
        verticalArrangement = Arrangement.spacedBy(1.dp)
    ) {
        Text(
            text = label,
            style = MonoTabularStyle,
            color = ZincDim,
            fontSize = 7.sp,
            letterSpacing = 0.9.sp
        )
        Text(
            text = value,
            style = MonoTabularStyle,
            color = PureWhite,
            fontSize = 9.sp,
            fontWeight = FontWeight.Black,
            maxLines = 1,
            overflow = TextOverflow.Ellipsis
        )
    }
}

@Composable
private fun OvPill(label: String, selected: Boolean, modifier: Modifier = Modifier, onClick: () -> Unit) {
    Box(
        modifier = modifier
            .background(if (selected) PureWhite else VoidBlack)
            .border(1.dp, if (selected) PureWhite else HairlineStrong, RoundedCornerShape(RadiusBadge))
            .clickable { onClick() }
            .padding(vertical = 6.dp),
        contentAlignment = Alignment.Center
    ) {
        Text(label, style = MonoTabularStyle, color = if (selected) VoidBlack else OffWhite, fontSize = 8.5.sp, fontWeight = FontWeight.Bold)
    }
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
    Column(
        modifier = modifier
            .background(SurfaceCard)
            .border(1.dp, HairlineStrong, RoundedCornerShape(RadiusControl))
            .clickable { onLaunch() }
    ) {
        Box(
            modifier = Modifier
                .fillMaxWidth()
                .aspectRatio(16f / 10f)
                .background(VoidBlack)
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
            Box(
                modifier = Modifier
                    .align(Alignment.TopStart)
                    .padding(6.dp)
                    .background(PureWhite)
                    .padding(horizontal = 4.dp, vertical = 1.dp)
            ) {
                Text(
                    text = if (item.isGameDir) "PLAYABLE" else "%02d".format(indexNum),
                    style = MonoTabularStyle,
                    color = VoidBlack,
                    fontSize = 8.sp,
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
                        .size(21.dp)
                        .background(if (hasCustomCfg) PureWhite else VoidBlack.copy(alpha = 0.85f))
                        .border(1.dp, if (hasCustomCfg) PureWhite else HairlineStrong)
                        .clickable { onConfig() },
                    contentAlignment = Alignment.Center
                ) {
                    Icon(
                        GuntherIcons.Sliders,
                        contentDescription = "Per-title config",
                        tint = if (hasCustomCfg) VoidBlack else OffWhite,
                        modifier = Modifier.size(12.dp)
                    )
                }
                if (onDelete != null) {
                    Box(
                        modifier = Modifier
                            .size(21.dp)
                            .background(VoidBlack.copy(alpha = 0.85f))
                            .border(1.dp, HairlineStrong)
                            .clickable { onDelete() },
                        contentAlignment = Alignment.Center
                    ) {
                        Icon(GuntherIcons.Trash, contentDescription = "Remove", tint = OffWhite, modifier = Modifier.size(12.dp))
                    }
                }
            }
        }

        Box(Modifier.fillMaxWidth().height(1.dp).background(Hairline))

        Column(
            modifier = Modifier
                .fillMaxWidth()
                .padding(horizontal = 9.dp, vertical = 8.dp),
            verticalArrangement = Arrangement.spacedBy(3.dp)
        ) {
            Row(
                modifier = Modifier.fillMaxWidth(),
                horizontalArrangement = Arrangement.SpaceBetween,
                verticalAlignment = Alignment.CenterVertically
            ) {
                Text(
                    text = item.id,
                    style = MonoTabularStyle,
                    color = ZincDim,
                    fontSize = 8.sp,
                    letterSpacing = 0.8.sp
                )
                if ((meta?.playCount ?: 0) > 0) {
                    Text(
                        text = "x${meta?.playCount}",
                        style = MonoTabularStyle,
                        color = OffWhite,
                        fontSize = 8.sp,
                        fontWeight = FontWeight.Bold
                    )
                }
            }
            Text(
                text = item.title,
                color = PureWhite,
                fontSize = 12.sp,
                fontWeight = FontWeight.Black,
                maxLines = 1,
                overflow = TextOverflow.Ellipsis
            )
            Text(
                text = formatLastPlayed(meta?.lastPlayedMs ?: 0L) ?: item.tag,
                style = MonoTabularStyle,
                color = TextMuted,
                fontSize = 8.5.sp,
                fontFamily = FontFamily.Monospace,
                maxLines = 1
            )
        }

        Box(Modifier.fillMaxWidth().height(1.dp).background(Hairline))

        Row(modifier = Modifier.fillMaxWidth().height(28.dp)) {
            Box(
                modifier = Modifier
                    .weight(1f)
                    .fillMaxHeight()
                    .background(PureWhite)
                    .clickable { onLaunch() },
                contentAlignment = Alignment.Center
            ) {
                Text(
                    text = "BOOT ▸",
                    style = MonoTabularStyle,
                    color = VoidBlack,
                    fontSize = 9.sp,
                    fontWeight = FontWeight.Black,
                    letterSpacing = 1.sp
                )
            }
            if (hasAutoSave) {
                Box(Modifier.width(1.dp).fillMaxHeight().background(VoidBlack))
                Box(
                    modifier = Modifier
                        .width(42.dp)
                        .fillMaxHeight()
                        .background(SurfaceElevated)
                        .clickable { onResume() },
                    contentAlignment = Alignment.Center
                ) {
                    Text(
                        text = "RS",
                        style = MonoTabularStyle,
                        color = PureWhite,
                        fontSize = 8.5.sp,
                        fontWeight = FontWeight.Bold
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
