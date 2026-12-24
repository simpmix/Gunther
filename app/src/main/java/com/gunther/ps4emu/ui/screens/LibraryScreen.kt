package com.gunther.ps4emu.ui.screens

import android.graphics.BitmapFactory
import androidx.compose.foundation.Image
import androidx.compose.foundation.background
import androidx.compose.foundation.border
import androidx.compose.foundation.clickable
import androidx.compose.foundation.layout.*
import androidx.compose.foundation.lazy.LazyColumn
import androidx.compose.foundation.lazy.items
import androidx.compose.foundation.shape.RoundedCornerShape
import androidx.compose.material3.Icon
import androidx.compose.material3.Text
import androidx.compose.runtime.*
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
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
import com.gunther.ps4emu.native.HomebrewTitle
import com.gunther.ps4emu.native.SettingsStore
import com.gunther.ps4emu.native.TitleMeta
import com.gunther.ps4emu.ui.components.CartridgeArt
import com.gunther.ps4emu.ui.components.GuntherMascot
import com.gunther.ps4emu.ui.components.GuntherMood
import com.gunther.ps4emu.ui.components.GuntherQuips
import com.gunther.ps4emu.ui.theme.*
import kotlinx.coroutines.Dispatchers
import kotlinx.coroutines.withContext
import java.io.File

@Composable
fun LibraryScreen(
    titles: List<HomebrewTitle>,
    titleMeta: Map<String, TitleMeta>,
    connectedGamepads: Int,
    resumeVersion: Int,
    onLaunchTitle: (HomebrewTitle, Boolean) -> Unit,
    onDeleteUserTitle: (HomebrewTitle) -> Unit,
    onImportBinary: () -> Unit,
    onInspectSamplePkg: () -> Unit
) {
    val context = LocalContext.current
    val haptics = LocalHapticFeedback.current
    var selectedFilter by remember { mutableStateOf("ALL") }
    var quipIndex by remember { mutableIntStateOf(0) }
    val filters = listOf("ALL", "PM4", "VIDEO", "DIAG", "USER")

    val visibleTitles = remember(titles, selectedFilter) {
        if (selectedFilter == "ALL") titles
        else titles.filter { it.category == selectedFilter }
    }

    // Check which titles have an .auto.gstate + saved thumbnail off the UI thread
    var autoSaves by remember { mutableStateOf<Set<String>>(emptySet()) }
    var thumbs by remember { mutableStateOf<Map<String, ImageBitmap>>(emptyMap()) }
    LaunchedEffect(titles, resumeVersion) {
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

    // Pick most recently played title that has an auto-save for the quick-resume strip
    val quickResumeTitle = remember(titles, autoSaves, titleMeta) {
        titles
            .filter { autoSaves.contains(it.title) }
            .maxByOrNull { titleMeta[it.title]?.lastPlayedMs ?: 0L }
    }

    // Pair visible titles into clean 2-column cartridge sleeve rows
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
            // Editorial masthead featuring Günther (interactive tap-to-hop + quips!)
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
                                    text = "ORBIS // 04",
                                    style = MonoTabularStyle,
                                    color = ZincDim,
                                    fontSize = 9.5.sp,
                                    letterSpacing = 1.8.sp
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
                                text = "CLEAN-ROOM PS4 HOMEBREW CONSOLE",
                                style = MonoTabularStyle,
                                color = TextMuted,
                                fontSize = 8.5.sp,
                                letterSpacing = 1.1.sp
                            )
                            Spacer(Modifier.height(8.dp))
                            // Deadpan quip speech strip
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
                                    text = "> \"${GuntherQuips.pick(GuntherMood.IDLE, quipIndex)}\"",
                                    style = MonoTabularStyle,
                                    color = OffWhite,
                                    fontSize = 9.5.sp,
                                    maxLines = 2,
                                    overflow = TextOverflow.Ellipsis,
                                    lineHeight = 13.sp
                                )
                            }
                        }

                        Spacer(Modifier.width(8.dp))

                        // Interactive framed anime mascot badge
                        Box(
                            modifier = Modifier
                                .size(98.dp)
                                .background(CarbonBg)
                                .border(1.dp, Hairline, RoundedCornerShape(RadiusControl)),
                            contentAlignment = Alignment.Center
                        ) {
                            CornerRegistrationTicks(color = HairlineStrong, armDp = 6f, strokeDp = 1f)
                            GuntherMascot(
                                mood = GuntherMood.IDLE,
                                size = 90.dp,
                                onClick = {
                                    haptics.performHapticFeedback(HapticFeedbackType.TextHandleMove)
                                    quipIndex++
                                }
                            )
                        }
                    }

                    // Bottom spec ticker strip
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
                            text = "%02d READY  //  12 HLE  //  PM4+GCN".format(titles.size),
                            style = MonoTabularStyle,
                            color = TextMuted,
                            fontSize = 8.5.sp,
                            letterSpacing = 0.8.sp
                        )
                        Text(
                            text = if (connectedGamepads > 0) "PAD: x$connectedGamepads" else "v4.0",
                            style = MonoTabularStyle,
                            color = PureWhite,
                            fontSize = 8.5.sp,
                            fontWeight = FontWeight.Bold,
                            letterSpacing = 0.8.sp
                        )
                    }
                }
            }

            // Quick-Resume cartridge banner (shown only when an auto-save exists)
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

            // Sharp hardware utility actions
            item {
                Row(
                    modifier = Modifier.fillMaxWidth(),
                    horizontalArrangement = Arrangement.spacedBy(8.dp)
                ) {
                    Box(
                        modifier = Modifier
                            .weight(1.45f)
                            .background(PureWhite)
                            .border(1.dp, PureWhite, RoundedCornerShape(RadiusControl))
                            .clickable { onImportBinary() }
                            .padding(vertical = 10.dp, horizontal = 10.dp),
                        contentAlignment = Alignment.Center
                    ) {
                        Row(verticalAlignment = Alignment.CenterVertically, horizontalArrangement = Arrangement.spacedBy(6.dp)) {
                            Icon(GuntherIcons.FolderOpen, contentDescription = null, tint = VoidBlack, modifier = Modifier.size(14.dp))
                            Text(
                                text = "LOAD ELF / SELF / PKG",
                                style = MonoTabularStyle,
                                color = VoidBlack,
                                fontSize = 9.5.sp,
                                fontWeight = FontWeight.Black,
                                letterSpacing = 0.6.sp
                            )
                        }
                    }
                    Box(
                        modifier = Modifier
                            .weight(0.95f)
                            .background(SurfaceCard)
                            .border(1.dp, HairlineStrong, RoundedCornerShape(RadiusControl))
                            .clickable { onInspectSamplePkg() }
                            .padding(vertical = 10.dp, horizontal = 8.dp),
                        contentAlignment = Alignment.Center
                    ) {
                        Text(
                            text = "INSPECT fPKG",
                            style = MonoTabularStyle,
                            color = OffWhite,
                            fontSize = 9.5.sp,
                            fontWeight = FontWeight.Bold,
                            letterSpacing = 0.6.sp
                        )
                    }
                }
            }

            // Category filter strip
            item {
                Row(
                    modifier = Modifier
                        .fillMaxWidth()
                        .padding(top = 2.dp),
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
                    Row(horizontalArrangement = Arrangement.spacedBy(4.dp)) {
                        filters.forEach { f ->
                            val active = selectedFilter == f
                            Box(
                                modifier = Modifier
                                    .background(if (active) PureWhite else SurfaceCard)
                                    .border(1.dp, if (active) PureWhite else Hairline, RoundedCornerShape(RadiusBadge))
                                    .clickable { selectedFilter = f }
                                    .padding(horizontal = 7.dp, vertical = 3.dp)
                            ) {
                                Text(
                                    text = f,
                                    style = MonoTabularStyle,
                                    color = if (active) VoidBlack else TextMuted,
                                    fontSize = 8.5.sp,
                                    fontWeight = FontWeight.Bold
                                )
                            }
                        }
                    }
                }
            }

            // Empty USER category state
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
                        GuntherMascot(mood = GuntherMood.INSPECT, size = 76.dp)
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

            // 2-column bespoke cartridge sleeve grid
            items(rows) { pair ->
                Row(
                    modifier = Modifier.fillMaxWidth(),
                    horizontalArrangement = Arrangement.spacedBy(10.dp)
                ) {
                    pair.forEach { item ->
                        val indexNum = (titles.indexOf(item) + 1).coerceAtLeast(1)
                        CartridgeSleeve(
                            indexNum = indexNum,
                            item = item,
                            meta = titleMeta[item.title],
                            hasAutoSave = autoSaves.contains(item.title),
                            thumbBitmap = thumbs[item.title],
                            onLaunch = { onLaunchTitle(item, false) },
                            onResume = { onLaunchTitle(item, true) },
                            onDelete = if (item.isUserImported) ({ onDeleteUserTitle(item) }) else null,
                            modifier = Modifier.weight(1f)
                        )
                    }
                    if (pair.size == 1) {
                        Spacer(Modifier.weight(1f))
                    }
                }
            }

            // Honest scope footnote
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
}

@Composable
private fun CartridgeSleeve(
    indexNum: Int,
    item: HomebrewTitle,
    meta: TitleMeta?,
    hasAutoSave: Boolean,
    thumbBitmap: ImageBitmap?,
    onLaunch: () -> Unit,
    onResume: () -> Unit,
    onDelete: (() -> Unit)?,
    modifier: Modifier = Modifier
) {
    Column(
        modifier = modifier
            .background(SurfaceCard)
            .border(1.dp, HairlineStrong, RoundedCornerShape(RadiusControl))
            .clickable { onLaunch() }
    ) {
        // Artwork window with index stamp + corner ticks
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
            // Corner index stamp
            Box(
                modifier = Modifier
                    .align(Alignment.TopStart)
                    .padding(6.dp)
                    .background(PureWhite)
                    .padding(horizontal = 4.dp, vertical = 1.dp)
            ) {
                Text(
                    text = "%02d".format(indexNum),
                    style = MonoTabularStyle,
                    color = VoidBlack,
                    fontSize = 8.sp,
                    fontWeight = FontWeight.Black
                )
            }
            if (onDelete != null) {
                Box(
                    modifier = Modifier
                        .align(Alignment.TopEnd)
                        .padding(6.dp)
                        .size(22.dp)
                        .background(VoidBlack.copy(alpha = 0.85f))
                        .border(1.dp, HairlineStrong)
                        .clickable { onDelete() },
                    contentAlignment = Alignment.Center
                ) {
                    Icon(GuntherIcons.Trash, contentDescription = "Remove", tint = OffWhite, modifier = Modifier.size(13.dp))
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
                text = item.tag,
                style = MonoTabularStyle,
                color = TextMuted,
                fontSize = 8.5.sp,
                fontFamily = FontFamily.Monospace,
                maxLines = 1
            )
        }

        Box(Modifier.fillMaxWidth().height(1.dp).background(Hairline))

        // Crisp action bar at base of sleeve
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
