package com.gunther.ps4emu.ui.screens

import androidx.compose.foundation.background
import androidx.compose.foundation.border
import androidx.compose.foundation.layout.*
import androidx.compose.foundation.rememberScrollState
import androidx.compose.foundation.shape.RoundedCornerShape
import androidx.compose.foundation.verticalScroll
import androidx.compose.material.icons.Icons
import androidx.compose.material.icons.filled.Calculate
import androidx.compose.material.icons.filled.FolderOpen
import androidx.compose.material.icons.filled.Memory
import androidx.compose.material3.*
import androidx.compose.runtime.*
import androidx.compose.ui.Modifier
import androidx.compose.ui.draw.clip
import androidx.compose.ui.text.font.FontFamily
import androidx.compose.ui.text.font.FontWeight
import androidx.compose.ui.unit.dp
import androidx.compose.ui.unit.sp
import com.gunther.ps4emu.native.EmulatorBridge
import com.gunther.ps4emu.ui.theme.*

@Composable
fun InspectorScreen(
    inspectionReport: String,
    onPickFileToInspect: () -> Unit,
    onInspectSamplePkg: () -> Unit
) {
    var symbolInput by remember { mutableStateOf("sceGnmSubmitAndFlipCommandBuffers") }
    var nidResult by remember { mutableStateOf(EmulatorBridge.nativeComputeNid("sceGnmSubmitAndFlipCommandBuffers")) }
    var gcnReport by remember { mutableStateOf("") }
    var glslReport by remember { mutableStateOf("") }
    var memMapReport by remember { mutableStateOf("") }

    Column(
        modifier = Modifier
            .fillMaxSize()
            .background(ObsidianBg)
            .verticalScroll(rememberScrollState())
            .padding(horizontal = 16.dp, vertical = 18.dp),
        verticalArrangement = Arrangement.spacedBy(14.dp)
    ) {
        Text(
            text = "Orbis Binary & Shader Inspector",
            color = TextPrimary,
            fontSize = 20.sp,
            fontWeight = FontWeight.ExtraBold
        )
        Text(
            text = "Inspect ELF64, Orbis SELF, PARAM.SFO, and PS4 PKG headers, compute real SHA-1 Orbis NIDs, or test the AMD GCN 1.1 disassembler.",
            color = TextMuted,
            fontSize = 12.sp
        )

        Row(horizontalArrangement = Arrangement.spacedBy(10.dp)) {
            Button(
                onClick = onPickFileToInspect,
                colors = ButtonDefaults.buttonColors(containerColor = PsBlue),
                shape = RoundedCornerShape(12.dp)
            ) {
                Icon(Icons.Default.FolderOpen, contentDescription = null, modifier = Modifier.size(18.dp))
                Spacer(Modifier.width(6.dp))
                Text("Inspect File")
            }
            OutlinedButton(
                onClick = onInspectSamplePkg,
                shape = RoundedCornerShape(12.dp)
            ) {
                Text("Load Sample fPKG")
            }
        }

        if (inspectionReport.isNotEmpty()) {
            Box(
                modifier = Modifier
                    .fillMaxWidth()
                    .clip(RoundedCornerShape(14.dp))
                    .background(SurfaceCard)
                    .border(1.dp, PsBlue.copy(alpha = 0.3f), RoundedCornerShape(14.dp))
                    .padding(12.dp)
            ) {
                Text(
                    text = inspectionReport,
                    color = TextPrimary,
                    fontSize = 11.5.sp,
                    fontFamily = FontFamily.Monospace,
                    lineHeight = 16.sp
                )
            }
        }

        // Authentic Orbis NID SHA-1 calculator
        Column(
            modifier = Modifier
                .fillMaxWidth()
                .clip(RoundedCornerShape(14.dp))
                .background(SurfaceCard)
                .padding(14.dp),
            verticalArrangement = Arrangement.spacedBy(8.dp)
        ) {
            Text("Orbis NID Calculator (SHA-1 + Suffix)", color = PsCyan, fontWeight = FontWeight.Bold, fontSize = 13.sp)
            OutlinedTextField(
                value = symbolInput,
                onValueChange = { symbolInput = it },
                label = { Text("Symbol Name") },
                singleLine = true,
                modifier = Modifier.fillMaxWidth()
            )
            Row(
                horizontalArrangement = Arrangement.spacedBy(10.dp),
                modifier = Modifier.fillMaxWidth()
            ) {
                Button(
                    onClick = { nidResult = EmulatorBridge.nativeComputeNid(symbolInput.trim()) },
                    colors = ButtonDefaults.buttonColors(containerColor = PsViolet),
                    shape = RoundedCornerShape(10.dp)
                ) {
                    Icon(Icons.Default.Calculate, contentDescription = null, modifier = Modifier.size(16.dp))
                    Spacer(Modifier.width(6.dp))
                    Text("Compute NID")
                }
                if (nidResult.isNotEmpty()) {
                    Box(
                        modifier = Modifier
                            .clip(RoundedCornerShape(10.dp))
                            .background(SurfaceElevated)
                            .padding(horizontal = 12.dp, vertical = 10.dp)
                    ) {
                        Text(nidResult, color = EmeraldOk, fontFamily = FontFamily.Monospace, fontWeight = FontWeight.Bold)
                    }
                }
            }
        }

        // GCN 1.1 Sea Islands bytecode analyzer & GLSL 450 lifter
        Column(
            modifier = Modifier
                .fillMaxWidth()
                .clip(RoundedCornerShape(14.dp))
                .background(SurfaceCard)
                .padding(14.dp),
            verticalArrangement = Arrangement.spacedBy(8.dp)
        ) {
            Text("AMD GCN 1.1 Analyzer & GLSL 450 Lifter", color = EmeraldOk, fontWeight = FontWeight.Bold, fontSize = 13.sp)
            Row(horizontalArrangement = Arrangement.spacedBy(8.dp)) {
                Button(
                    onClick = { gcnReport = EmulatorBridge.nativeAnalyzeSampleGcn() },
                    colors = ButtonDefaults.buttonColors(containerColor = SurfaceElevated),
                    shape = RoundedCornerShape(10.dp)
                ) {
                    Icon(Icons.Default.Memory, contentDescription = null, modifier = Modifier.size(16.dp))
                    Spacer(Modifier.width(6.dp))
                    Text("Disassemble", color = TextPrimary)
                }
                Button(
                    onClick = { glslReport = EmulatorBridge.nativeTranslateSampleGcnToGlsl() },
                    colors = ButtonDefaults.buttonColors(containerColor = PsBlue),
                    shape = RoundedCornerShape(10.dp)
                ) {
                    Text("Lift to GLSL 450", color = TextPrimary)
                }
            }
            if (gcnReport.isNotEmpty()) {
                Text(
                    text = gcnReport,
                    color = TextPrimary,
                    fontSize = 11.sp,
                    fontFamily = FontFamily.Monospace,
                    lineHeight = 15.sp
                )
            }
            if (glslReport.isNotEmpty()) {
                Box(
                    modifier = Modifier
                        .fillMaxWidth()
                        .clip(RoundedCornerShape(10.dp))
                        .background(ObsidianBg)
                        .border(1.dp, PsCyan.copy(alpha = 0.25f), RoundedCornerShape(10.dp))
                        .padding(10.dp)
                ) {
                    Text(
                        text = glslReport,
                        color = PsCyan,
                        fontSize = 10.5.sp,
                        fontFamily = FontFamily.Monospace,
                        lineHeight = 14.5.sp
                    )
                }
            }
        }

        // Guest virtual memory map viewer
        Column(
            modifier = Modifier
                .fillMaxWidth()
                .clip(RoundedCornerShape(14.dp))
                .background(SurfaceCard)
                .padding(14.dp),
            verticalArrangement = Arrangement.spacedBy(8.dp)
        ) {
            Text("Guest Virtual Memory Map", color = AmberWarn, fontWeight = FontWeight.Bold, fontSize = 13.sp)
            OutlinedButton(
                onClick = { memMapReport = EmulatorBridge.nativeGetMemoryMapText() },
                shape = RoundedCornerShape(10.dp)
            ) {
                Text("Inspect Mapped Regions")
            }
            if (memMapReport.isNotEmpty()) {
                Text(
                    text = memMapReport,
                    color = TextPrimary,
                    fontSize = 10.5.sp,
                    fontFamily = FontFamily.Monospace,
                    lineHeight = 14.5.sp
                )
            }
        }
        Spacer(Modifier.height(72.dp))
    }
}
