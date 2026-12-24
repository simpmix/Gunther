package com.gunther.ps4emu.ui.screens

import androidx.compose.foundation.background
import androidx.compose.foundation.border
import androidx.compose.foundation.clickable
import androidx.compose.foundation.layout.*
import androidx.compose.foundation.rememberScrollState
import androidx.compose.foundation.shape.RoundedCornerShape
import androidx.compose.foundation.verticalScroll
import androidx.compose.material3.*
import androidx.compose.runtime.*
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.draw.clip
import androidx.compose.ui.graphics.Color
import androidx.compose.ui.platform.LocalClipboardManager
import androidx.compose.ui.text.AnnotatedString
import androidx.compose.ui.text.font.FontFamily
import androidx.compose.ui.text.font.FontWeight
import androidx.compose.ui.unit.dp
import androidx.compose.ui.unit.sp
import com.gunther.ps4emu.native.EmulatorBridge
import com.gunther.ps4emu.ui.theme.*
import kotlinx.coroutines.delay

private enum class InspectorTab(val label: String) {
    BINARY("BIN"),
    NID("NID"),
    SHADER("GCN"),
    MEMORY("MEM"),
    DOCTOR("DOCTOR")
}

@Composable
fun InspectorScreen(
    inspectionReport: String,
    onPickFileToInspect: () -> Unit,
    onInspectSamplePkg: () -> Unit
) {
    var activeTab by remember { mutableStateOf(InspectorTab.BINARY) }
    var symbolInput by remember { mutableStateOf("sceGnmSubmitAndFlipCommandBuffers") }
    var nidResult by remember { mutableStateOf(EmulatorBridge.nativeComputeNid("sceGnmSubmitAndFlipCommandBuffers")) }
    var gcnReport by remember { mutableStateOf("") }
    var glslReport by remember { mutableStateOf("") }
    var memMapReport by remember { mutableStateOf("") }
    var diagReport by remember { mutableStateOf(EmulatorBridge.nativeGetDiagnosticsText()) }
    var statusNotice by remember { mutableStateOf<String?>(null) }
    val clipboard = LocalClipboardManager.current

    LaunchedEffect(statusNotice) {
        if (statusNotice != null) {
            delay(1500)
            statusNotice = null
        }
    }

    Column(
        modifier = Modifier
            .fillMaxSize()
            .background(VoidBlack)
            .padding(horizontal = 16.dp, vertical = 18.dp)
    ) {
        Row(
            modifier = Modifier.fillMaxWidth(),
            horizontalArrangement = Arrangement.SpaceBetween,
            verticalAlignment = Alignment.CenterVertically
        ) {
            Column {
                Text(
                    text = "TOOLS & DIAGNOSTICS",
                    color = TextMuted,
                    fontSize = 10.sp,
                    letterSpacing = 2.sp,
                    fontFamily = FontFamily.Monospace
                )
                Text(
                    text = "Orbis Inspector",
                    color = PureWhite,
                    fontSize = 22.sp,
                    fontWeight = FontWeight.Black
                )
            }
            if (statusNotice != null) {
                Box(
                    modifier = Modifier
                        .clip(RoundedCornerShape(6.dp))
                        .background(PureWhite)
                        .padding(horizontal = 8.dp, vertical = 3.dp)
                ) {
                    Text(statusNotice ?: "", color = VoidBlack, fontSize = 10.sp, fontFamily = FontFamily.Monospace, fontWeight = FontWeight.Bold)
                }
            }
        }

        Spacer(Modifier.height(14.dp))

        // Crisp monochrome segmented tab bar
        Row(
            modifier = Modifier
                .fillMaxWidth()
                .clip(RoundedCornerShape(10.dp))
                .background(SurfaceCard)
                .border(1.dp, Hairline, RoundedCornerShape(10.dp))
                .padding(3.dp),
            horizontalArrangement = Arrangement.spacedBy(3.dp)
        ) {
            InspectorTab.entries.forEach { tab ->
                val sel = activeTab == tab
                Box(
                    modifier = Modifier
                        .weight(1f)
                        .clip(RoundedCornerShape(7.dp))
                        .background(if (sel) PureWhite else Color.Transparent)
                        .clickable {
                            activeTab = tab
                            if (tab == InspectorTab.MEMORY) memMapReport = EmulatorBridge.nativeGetMemoryMapText()
                            if (tab == InspectorTab.DOCTOR) diagReport = EmulatorBridge.nativeGetDiagnosticsText()
                        }
                        .padding(vertical = 8.dp),
                    contentAlignment = Alignment.Center
                ) {
                    Text(
                        text = tab.label,
                        color = if (sel) VoidBlack else TextMuted,
                        fontSize = 10.sp,
                        fontFamily = FontFamily.Monospace,
                        fontWeight = FontWeight.Bold
                    )
                }
            }
        }

        Spacer(Modifier.height(14.dp))

        Column(
            modifier = Modifier
                .weight(1f)
                .verticalScroll(rememberScrollState()),
            verticalArrangement = Arrangement.spacedBy(12.dp)
        ) {
            when (activeTab) {
                InspectorTab.BINARY -> {
                    Text(
                        text = "Inspect ELF64, unencrypted Orbis SELF, PARAM.SFO, and PS4 \\x7FCNT PKG containers.",
                        color = TextMuted,
                        fontSize = 12.sp
                    )
                    Row(horizontalArrangement = Arrangement.spacedBy(10.dp)) {
                        Button(
                            onClick = onPickFileToInspect,
                            colors = ButtonDefaults.buttonColors(containerColor = PureWhite, contentColor = VoidBlack),
                            shape = RoundedCornerShape(10.dp)
                        ) {
                            Icon(GuntherIcons.FolderOpen, contentDescription = null, modifier = Modifier.size(16.dp))
                            Spacer(Modifier.width(6.dp))
                            Text("OPEN FILE", fontSize = 11.sp, fontWeight = FontWeight.Bold)
                        }
                        OutlinedButton(
                            onClick = onInspectSamplePkg,
                            shape = RoundedCornerShape(10.dp),
                            border = androidx.compose.foundation.BorderStroke(1.dp, HairlineStrong),
                            colors = ButtonDefaults.outlinedButtonColors(contentColor = OffWhite)
                        ) {
                            Text("SAMPLE fPKG", fontSize = 11.sp, fontWeight = FontWeight.SemiBold)
                        }
                    }
                    CodeBox(
                        content = inspectionReport.ifEmpty { "No binary selected. Open an ELF64, SELF, PARAM.SFO, or PKG file above." },
                        onCopy = if (inspectionReport.isNotEmpty()) {
                            { clipboard.setText(AnnotatedString(inspectionReport)); statusNotice = "COPIED" }
                        } else null
                    )
                }

                InspectorTab.NID -> {
                    MonoPanel("SHA-1 + ORBIS SUFFIX NID CALCULATOR") {
                        OutlinedTextField(
                            value = symbolInput,
                            onValueChange = { symbolInput = it },
                            label = { Text("Symbol Name") },
                            singleLine = true,
                            modifier = Modifier.fillMaxWidth()
                        )
                        Row(
                            horizontalArrangement = Arrangement.spacedBy(10.dp),
                            verticalAlignment = Alignment.CenterVertically
                        ) {
                            Button(
                                onClick = { nidResult = EmulatorBridge.nativeComputeNid(symbolInput.trim()) },
                                colors = ButtonDefaults.buttonColors(containerColor = PureWhite, contentColor = VoidBlack),
                                shape = RoundedCornerShape(8.dp)
                            ) {
                                Icon(GuntherIcons.Calculate, contentDescription = null, modifier = Modifier.size(15.dp))
                                Spacer(Modifier.width(6.dp))
                                Text("COMPUTE", fontSize = 11.sp, fontWeight = FontWeight.Bold)
                            }
                            if (nidResult.isNotEmpty()) {
                                Box(
                                    modifier = Modifier
                                        .clip(RoundedCornerShape(8.dp))
                                        .background(VoidBlack)
                                        .border(1.dp, HairlineStrong, RoundedCornerShape(8.dp))
                                        .clickable {
                                            clipboard.setText(AnnotatedString(nidResult))
                                            statusNotice = "COPIED"
                                        }
                                        .padding(horizontal = 14.dp, vertical = 10.dp)
                                ) {
                                    Text(nidResult, color = PureWhite, fontFamily = FontFamily.Monospace, fontWeight = FontWeight.Bold)
                                }
                            }
                        }
                    }
                }

                InspectorTab.SHADER -> {
                    MonoPanel("AMD GCN 1.1 DISASSEMBLER & GLSL 450 LIFTER") {
                        Row(horizontalArrangement = Arrangement.spacedBy(8.dp)) {
                            OutlinedButton(
                                onClick = { gcnReport = EmulatorBridge.nativeAnalyzeSampleGcn() },
                                shape = RoundedCornerShape(8.dp),
                                border = androidx.compose.foundation.BorderStroke(1.dp, HairlineStrong),
                                colors = ButtonDefaults.outlinedButtonColors(contentColor = PureWhite)
                            ) {
                                Text("DISASSEMBLE", fontSize = 11.sp, fontWeight = FontWeight.Bold)
                            }
                            Button(
                                onClick = { glslReport = EmulatorBridge.nativeTranslateSampleGcnToGlsl() },
                                colors = ButtonDefaults.buttonColors(containerColor = PureWhite, contentColor = VoidBlack),
                                shape = RoundedCornerShape(8.dp)
                            ) {
                                Text("LIFT TO GLSL 450", fontSize = 11.sp, fontWeight = FontWeight.Bold)
                            }
                        }
                        if (gcnReport.isNotEmpty()) CodeBox(gcnReport)
                        if (glslReport.isNotEmpty()) {
                            CodeBox(glslReport) {
                                clipboard.setText(AnnotatedString(glslReport))
                                statusNotice = "COPIED"
                            }
                        }
                    }
                }

                InspectorTab.MEMORY -> {
                    MonoPanel("GUEST 64-BIT VIRTUAL MEMORY MAP") {
                        OutlinedButton(
                            onClick = { memMapReport = EmulatorBridge.nativeGetMemoryMapText() },
                            shape = RoundedCornerShape(8.dp),
                            border = androidx.compose.foundation.BorderStroke(1.dp, HairlineStrong),
                            colors = ButtonDefaults.outlinedButtonColors(contentColor = PureWhite)
                        ) {
                            Text("REFRESH REGIONS", fontSize = 11.sp, fontWeight = FontWeight.Bold)
                        }
                        CodeBox(memMapReport.ifEmpty { "No guest binary loaded yet." })
                    }
                }

                InspectorTab.DOCTOR -> {
                    MonoPanel("ORBIS FLIGHT RECORDER & STABILITY DOCTOR") {
                        Row(horizontalArrangement = Arrangement.spacedBy(8.dp)) {
                            Button(
                                onClick = { diagReport = EmulatorBridge.nativeGetDiagnosticsText() },
                                colors = ButtonDefaults.buttonColors(containerColor = PureWhite, contentColor = VoidBlack),
                                shape = RoundedCornerShape(8.dp)
                            ) {
                                Icon(GuntherIcons.Shield, contentDescription = null, modifier = Modifier.size(15.dp))
                                Spacer(Modifier.width(6.dp))
                                Text("REFRESH", fontSize = 11.sp, fontWeight = FontWeight.Bold)
                            }
                            OutlinedButton(
                                onClick = {
                                    clipboard.setText(AnnotatedString(diagReport))
                                    statusNotice = "COPIED"
                                },
                                shape = RoundedCornerShape(8.dp),
                                border = androidx.compose.foundation.BorderStroke(1.dp, HairlineStrong),
                                colors = ButtonDefaults.outlinedButtonColors(contentColor = OffWhite)
                            ) {
                                Icon(GuntherIcons.Copy, contentDescription = null, modifier = Modifier.size(14.dp))
                                Spacer(Modifier.width(5.dp))
                                Text("COPY", fontSize = 11.sp, fontWeight = FontWeight.Bold)
                            }
                            OutlinedButton(
                                onClick = {
                                    EmulatorBridge.nativeClearLogs()
                                    statusNotice = "LOGS CLEARED"
                                },
                                shape = RoundedCornerShape(8.dp),
                                border = androidx.compose.foundation.BorderStroke(1.dp, Hairline),
                                colors = ButtonDefaults.outlinedButtonColors(contentColor = TextMuted)
                            ) {
                                Text("CLEAR LOGS", fontSize = 10.sp)
                            }
                        }
                        CodeBox(diagReport)
                    }
                }
            }
            Spacer(Modifier.height(72.dp))
        }
    }
}

@Composable
private fun MonoPanel(title: String, content: @Composable ColumnScope.() -> Unit) {
    Column(
        modifier = Modifier
            .fillMaxWidth()
            .clip(RoundedCornerShape(14.dp))
            .background(SurfaceCard)
            .border(1.dp, Hairline, RoundedCornerShape(14.dp))
            .padding(14.dp),
        verticalArrangement = Arrangement.spacedBy(10.dp)
    ) {
        Text(
            text = title,
            color = OffWhite,
            fontSize = 10.sp,
            letterSpacing = 1.5.sp,
            fontFamily = FontFamily.Monospace,
            fontWeight = FontWeight.Bold
        )
        content()
    }
}

@Composable
private fun CodeBox(content: String, onCopy: (() -> Unit)? = null) {
    Column(
        modifier = Modifier
            .fillMaxWidth()
            .clip(RoundedCornerShape(10.dp))
            .background(VoidBlack)
            .border(1.dp, Hairline, RoundedCornerShape(10.dp))
            .padding(12.dp)
    ) {
        if (onCopy != null) {
            Row(modifier = Modifier.fillMaxWidth(), horizontalArrangement = Arrangement.End) {
                Box(
                    modifier = Modifier
                        .clip(RoundedCornerShape(5.dp))
                        .background(SurfaceElevated)
                        .clickable { onCopy() }
                        .padding(horizontal = 8.dp, vertical = 3.dp)
                ) {
                    Text("COPY", color = OffWhite, fontSize = 9.sp, fontFamily = FontFamily.Monospace, fontWeight = FontWeight.Bold)
                }
            }
            Spacer(Modifier.height(4.dp))
        }
        Text(
            text = content,
            color = OffWhite,
            fontSize = 10.5.sp,
            fontFamily = FontFamily.Monospace,
            lineHeight = 15.sp
        )
    }
}
