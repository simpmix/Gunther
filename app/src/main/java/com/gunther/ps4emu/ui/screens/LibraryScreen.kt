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
import androidx.compose.material.icons.Icons
import androidx.compose.material.icons.filled.PlayArrow
import androidx.compose.material3.*
import androidx.compose.runtime.*
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.draw.clip
import androidx.compose.ui.graphics.Brush
import androidx.compose.ui.graphics.Color
import androidx.compose.ui.graphics.asImageBitmap
import androidx.compose.ui.layout.ContentScale
import androidx.compose.ui.platform.LocalContext
import androidx.compose.ui.text.font.FontFamily
import androidx.compose.ui.text.font.FontWeight
import androidx.compose.ui.unit.dp
import androidx.compose.ui.unit.sp
import com.gunther.ps4emu.native.HomebrewTitle
import com.gunther.ps4emu.native.SettingsStore
import com.gunther.ps4emu.ui.theme.*
import kotlinx.coroutines.Dispatchers
import kotlinx.coroutines.withContext
import java.io.File

@Composable
fun LibraryScreen(
    titles: List<HomebrewTitle>,
    resumeVersion: Int,
    onLaunchTitle: (HomebrewTitle, Boolean) -> Unit,
    onImportBinary: () -> Unit,
    onInspectSamplePkg: () -> Unit
) {
    val context = LocalContext.current
    var selectedFilter by remember { mutableStateOf("ALL") }
    val filters = listOf("ALL", "PM4", "VIDEO", "DIAG")
    val visibleTitles = remember(titles, selectedFilter) {
        if (selectedFilter == "ALL") titles
        else titles.filter { it.category == selectedFilter }
    }

    LazyColumn(
        modifier = Modifier
            .fillMaxSize()
            .background(VoidBlack)
            .padding(horizontal = 16.dp),
        verticalArrangement = Arrangement.spacedBy(12.dp),
        contentPadding = PaddingValues(top = 18.dp, bottom = 96.dp)
    ) {
        item {
            Column(
                modifier = Modifier
                    .fillMaxWidth()
                    .clip(RoundedCornerShape(18.dp))
                    .background(
                        Brush.verticalGradient(
                            colors = listOf(Color(0xFF141416), Color(0xFF070708))
                        )
                    )
                    .border(1.dp, HairlineStrong, RoundedCornerShape(18.dp))
                    .padding(20.dp)
            ) {
                Row(
                    verticalAlignment = Alignment.CenterVertically,
                    horizontalArrangement = Arrangement.SpaceBetween,
                    modifier = Modifier.fillMaxWidth()
                ) {
                    Column {
                        Text(
                            text = "ORBIS OS / PS4 RUNTIME",
                            color = TextMuted,
                            fontSize = 10.sp,
                            letterSpacing = 2.4.sp,
                            fontFamily = FontFamily.Monospace
                        )
                        Spacer(Modifier.height(2.dp))
                        Text(
                            text = "GUNTHER",
                            color = PureWhite,
                            fontSize = 28.sp,
                            letterSpacing = 4.sp,
                            fontWeight = FontWeight.Black
                        )
                    }
                    Box(
                        modifier = Modifier
                            .clip(RoundedCornerShape(6.dp))
                            .background(PureWhite)
                            .padding(horizontal = 9.dp, vertical = 4.dp)
                    ) {
                        Text(
                            text = "v3.0",
                            color = VoidBlack,
                            fontSize = 11.sp,
                            fontFamily = FontFamily.Monospace,
                            fontWeight = FontWeight.Bold
                        )
                    }
                }
                Spacer(Modifier.height(10.dp))
                Text(
                    text = "Clean-room x86-64/SSE4.1 interpreter, SHA-1 NID linker, 12 Orbis HLE modules, Liverpool PM4 GPU, GCN-to-GLSL lifter, Time-Travel Rewind, CRC32C .gstate v2, Flight Recorder & Vulkan presenter.",
                    color = TextMuted,
                    fontSize = 12.sp,
                    lineHeight = 17.sp
                )
                Spacer(Modifier.height(16.dp))
                Row(horizontalArrangement = Arrangement.spacedBy(10.dp)) {
                    Button(
                        onClick = onImportBinary,
                        colors = ButtonDefaults.buttonColors(
                            containerColor = PureWhite,
                            contentColor = VoidBlack
                        ),
                        shape = RoundedCornerShape(10.dp)
                    ) {
                        Icon(GuntherIcons.FolderOpen, contentDescription = null, modifier = Modifier.size(16.dp))
                        Spacer(Modifier.width(6.dp))
                        Text("LOAD ELF / SELF / PKG", fontSize = 11.sp, letterSpacing = 0.6.sp, fontWeight = FontWeight.Bold)
                    }
                    OutlinedButton(
                        onClick = onInspectSamplePkg,
                        shape = RoundedCornerShape(10.dp),
                        border = androidx.compose.foundation.BorderStroke(1.dp, HairlineStrong),
                        colors = ButtonDefaults.outlinedButtonColors(contentColor = OffWhite)
                    ) {
                        Text("SAMPLE fPKG", fontSize = 11.sp, letterSpacing = 0.6.sp, fontWeight = FontWeight.SemiBold)
                    }
                }
            }
        }

        // Sleek monochrome filter pills
        item {
            Row(
                modifier = Modifier
                    .fillMaxWidth()
                    .padding(top = 4.dp),
                horizontalArrangement = Arrangement.SpaceBetween,
                verticalAlignment = Alignment.CenterVertically
            ) {
                Text(
                    text = "LIBRARY (${visibleTitles.size})",
                    color = TextMuted,
                    fontSize = 11.sp,
                    letterSpacing = 1.8.sp,
                    fontFamily = FontFamily.Monospace,
                    fontWeight = FontWeight.SemiBold
                )
                Row(horizontalArrangement = Arrangement.spacedBy(6.dp)) {
                    filters.forEach { f ->
                        val active = selectedFilter == f
                        Box(
                            modifier = Modifier
                                .clip(RoundedCornerShape(6.dp))
                                .background(if (active) PureWhite else SurfaceCard)
                                .border(1.dp, if (active) PureWhite else Hairline, RoundedCornerShape(6.dp))
                                .clickable { selectedFilter = f }
                                .padding(horizontal = 9.dp, vertical = 4.dp)
                        ) {
                            Text(
                                text = f,
                                color = if (active) VoidBlack else TextMuted,
                                fontSize = 10.sp,
                                fontFamily = FontFamily.Monospace,
                                fontWeight = FontWeight.Bold
                            )
                        }
                    }
                }
            }
        }

        items(visibleTitles, key = { it.id + "_" + it.title }) { item ->
            var hasAutoSave by remember(item.title, resumeVersion) { mutableStateOf(false) }
            var thumbBitmap by remember(item.title, resumeVersion) {
                mutableStateOf<androidx.compose.ui.graphics.ImageBitmap?>(null)
            }
            LaunchedEffect(item.title, resumeVersion) {
                val (exists, bmp) = withContext(Dispatchers.IO) {
                    val autoExists = File(SettingsStore.autoSavePath(context, item.title)).exists()
                    val tf = File(SettingsStore.thumbPath(context, item.title))
                    val decoded = if (tf.exists()) {
                        try { BitmapFactory.decodeFile(tf.absolutePath)?.asImageBitmap() } catch (_: Exception) { null }
                    } else null
                    autoExists to decoded
                }
                hasAutoSave = exists
                thumbBitmap = bmp
            }
            TitleCard(
                item = item,
                hasAutoSave = hasAutoSave,
                thumbBitmap = thumbBitmap,
                onLaunch = { onLaunchTitle(item, false) },
                onResume = { onLaunchTitle(item, true) }
            )
        }

        item {
            Column(
                modifier = Modifier
                    .fillMaxWidth()
                    .clip(RoundedCornerShape(12.dp))
                    .background(CarbonBg)
                    .border(1.dp, Hairline, RoundedCornerShape(12.dp))
                    .padding(14.dp)
            ) {
                Text(
                    text = "HONEST SCOPE",
                    color = OffWhite,
                    fontSize = 10.sp,
                    letterSpacing = 1.6.sp,
                    fontFamily = FontFamily.Monospace,
                    fontWeight = FontWeight.Bold
                )
                Spacer(Modifier.height(4.dp))
                Text(
                    text = "Executes unencrypted x86-64 Orbis ELF64/fSELF homebrew binaries and inspects PARAM.SFO / \\x7FCNT PKG containers. Encrypted commercial retail PS4 games and full GCN ISA-to-SPIR-V pipelines are not supported.",
                    color = ZincDim,
                    fontSize = 11.5.sp,
                    lineHeight = 16.sp
                )
            }
        }
    }
}

@Composable
private fun TitleCard(
    item: HomebrewTitle,
    hasAutoSave: Boolean,
    thumbBitmap: androidx.compose.ui.graphics.ImageBitmap?,
    onLaunch: () -> Unit,
    onResume: () -> Unit
) {
    Column(
        modifier = Modifier
            .fillMaxWidth()
            .clip(RoundedCornerShape(14.dp))
            .background(SurfaceCard)
            .border(1.dp, Hairline, RoundedCornerShape(14.dp))
            .clickable { onLaunch() }
            .padding(14.dp)
    ) {
        Row(verticalAlignment = Alignment.CenterVertically) {
            Box(
                modifier = Modifier
                    .size(width = 72.dp, height = 50.dp)
                    .clip(RoundedCornerShape(8.dp))
                    .background(SurfaceElevated)
                    .border(1.dp, HairlineStrong, RoundedCornerShape(8.dp)),
                contentAlignment = Alignment.Center
            ) {
                if (thumbBitmap != null) {
                    Image(
                        bitmap = thumbBitmap,
                        contentDescription = null,
                        modifier = Modifier.fillMaxSize(),
                        contentScale = ContentScale.Crop
                    )
                } else {
                    Text(
                        text = item.id.takeLast(3),
                        color = OffWhite,
                        fontFamily = FontFamily.Monospace,
                        fontWeight = FontWeight.Bold,
                        fontSize = 14.sp,
                        letterSpacing = 1.sp
                    )
                }
            }
            Spacer(Modifier.width(12.dp))
            Column(modifier = Modifier.weight(1f)) {
                Text(
                    text = item.title,
                    color = PureWhite,
                    fontSize = 15.sp,
                    fontWeight = FontWeight.Bold
                )
                Spacer(Modifier.height(2.dp))
                Text(
                    text = item.subtitle,
                    color = TextMuted,
                    fontSize = 11.5.sp,
                    lineHeight = 15.sp
                )
            }
            Spacer(Modifier.width(8.dp))
            Box(
                modifier = Modifier
                    .size(38.dp)
                    .clip(RoundedCornerShape(10.dp))
                    .background(PureWhite)
                    .clickable { onLaunch() },
                contentAlignment = Alignment.Center
            ) {
                Icon(Icons.Default.PlayArrow, contentDescription = "Launch", tint = VoidBlack, modifier = Modifier.size(22.dp))
            }
        }
        Spacer(Modifier.height(10.dp))
        Row(
            modifier = Modifier.fillMaxWidth(),
            horizontalArrangement = Arrangement.SpaceBetween,
            verticalAlignment = Alignment.CenterVertically
        ) {
            Row(horizontalArrangement = Arrangement.spacedBy(6.dp)) {
                MonoTag(item.id, inverted = false)
                MonoTag(item.tag, inverted = false)
            }
            if (hasAutoSave) {
                Box(
                    modifier = Modifier
                        .clip(RoundedCornerShape(6.dp))
                        .background(PureWhite)
                        .clickable { onResume() }
                        .padding(horizontal = 9.dp, vertical = 3.dp)
                ) {
                    Text(
                        text = "RESUME AUTO-SAVE",
                        color = VoidBlack,
                        fontSize = 9.5.sp,
                        fontFamily = FontFamily.Monospace,
                        fontWeight = FontWeight.Bold
                    )
                }
            }
        }
    }
}

@Composable
private fun MonoTag(label: String, inverted: Boolean) {
    Box(
        modifier = Modifier
            .clip(RoundedCornerShape(5.dp))
            .background(if (inverted) PureWhite else SurfaceElevated)
            .border(1.dp, if (inverted) PureWhite else Hairline, RoundedCornerShape(5.dp))
            .padding(horizontal = 7.dp, vertical = 2.dp)
    ) {
        Text(
            text = label,
            color = if (inverted) VoidBlack else TextMuted,
            fontSize = 9.5.sp,
            fontFamily = FontFamily.Monospace,
            fontWeight = FontWeight.SemiBold
        )
    }
}
