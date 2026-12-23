package com.gunther.ps4emu.ui.screens

import androidx.compose.foundation.background
import androidx.compose.foundation.layout.*
import androidx.compose.foundation.rememberScrollState
import androidx.compose.foundation.shape.RoundedCornerShape
import androidx.compose.foundation.verticalScroll
import androidx.compose.material3.*
import androidx.compose.runtime.*
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.draw.clip
import androidx.compose.ui.text.font.FontFamily
import androidx.compose.ui.text.font.FontWeight
import androidx.compose.ui.unit.dp
import androidx.compose.ui.unit.sp
import com.gunther.ps4emu.native.EmulatorBridge
import com.gunther.ps4emu.native.EmulatorSettings
import com.gunther.ps4emu.ui.theme.*

@Composable
fun SettingsScreen(
    settings: EmulatorSettings,
    onUpdateSettings: (EmulatorSettings) -> Unit
) {
    val vkInfo = remember { EmulatorBridge.nativeGetVulkanInfo() }

    Column(
        modifier = Modifier
            .fillMaxSize()
            .background(ObsidianBg)
            .verticalScroll(rememberScrollState())
            .padding(horizontal = 16.dp, vertical = 18.dp),
        verticalArrangement = Arrangement.spacedBy(14.dp)
    ) {
        Text(
            text = "Emulator Settings",
            color = TextPrimary,
            fontSize = 20.sp,
            fontWeight = FontWeight.ExtraBold
        )

        SettingsCard("Display & Graphics (Liverpool + Vulkan)") {
            Text("Internal PM4 Render Resolution", color = TextPrimary, fontSize = 13.sp, fontWeight = FontWeight.SemiBold)
            Row(horizontalArrangement = Arrangement.spacedBy(8.dp)) {
                listOf(Triple("320x180", 320, 180), Triple("480x270", 480, 270), Triple("640x360", 640, 360)).forEach { (lbl, w, h) ->
                    FilterChip(
                        selected = settings.renderWidth == w,
                        onClick = { onUpdateSettings(settings.copy(renderWidth = w, renderHeight = h)) },
                        label = { Text(lbl) }
                    )
                }
            }
            Spacer(Modifier.height(6.dp))
            Text("Target Frame Rate: ${settings.targetFps} FPS", color = TextPrimary, fontSize = 13.sp)
            Row(horizontalArrangement = Arrangement.spacedBy(8.dp)) {
                listOf(30, 60).forEach { fps ->
                    FilterChip(
                        selected = settings.targetFps == fps,
                        onClick = { onUpdateSettings(settings.copy(targetFps = fps)) },
                        label = { Text("$fps FPS") }
                    )
                }
            }
            Spacer(Modifier.height(4.dp))
            Text("Vulkan Scaling Filter", color = TextPrimary, fontSize = 13.sp, fontWeight = FontWeight.SemiBold)
            Row(horizontalArrangement = Arrangement.spacedBy(8.dp)) {
                FilterChip(
                    selected = settings.filterLinear,
                    onClick = { onUpdateSettings(settings.copy(filterLinear = true)) },
                    label = { Text("Linear (Smooth)") }
                )
                FilterChip(
                    selected = !settings.filterLinear,
                    onClick = { onUpdateSettings(settings.copy(filterLinear = false)) },
                    label = { Text("Nearest (Crisp)") }
                )
            }
            Spacer(Modifier.height(4.dp))
            Text(
                text = "Renderer: $vkInfo",
                color = PsCyan,
                fontSize = 11.sp,
                fontFamily = FontFamily.Monospace
            )
        }

        SettingsCard("Audio (AAudio 48 kHz Stereo)") {
            SettingToggleRow("Enable AudioOut", settings.audioEnabled) {
                onUpdateSettings(settings.copy(audioEnabled = it))
            }
            Text("Master Volume: ${(settings.masterVolume * 100).toInt()}%", color = TextMuted, fontSize = 12.sp)
            Slider(
                value = settings.masterVolume,
                onValueChange = { onUpdateSettings(settings.copy(masterVolume = it)) },
                valueRange = 0f..1f
            )
        }

        SettingsCard("DualShock 4 Controls") {
            SettingToggleRow("Show On-Screen Touch Overlay", settings.showTouchControls) {
                onUpdateSettings(settings.copy(showTouchControls = it))
            }
            SettingToggleRow("Haptic Touch Feedback", settings.hapticsEnabled) {
                onUpdateSettings(settings.copy(hapticsEnabled = it))
            }
            Text("Overlay Opacity: ${(settings.touchOpacity * 100).toInt()}%", color = TextMuted, fontSize = 12.sp)
            Slider(
                value = settings.touchOpacity,
                onValueChange = { onUpdateSettings(settings.copy(touchOpacity = it)) },
                valueRange = 0.25f..1f
            )
            Text(
                text = "Bluetooth / USB gamepads (DualShock 4, DualSense, Xbox) are mapped automatically via Android InputDevice events.",
                color = TextMuted,
                fontSize = 11.sp
            )
        }

        SettingsCard("Orbis System Profile") {
            OutlinedTextField(
                value = settings.userName,
                onValueChange = { onUpdateSettings(settings.copy(userName = it.take(16))) },
                label = { Text("sceUserService User Name") },
                singleLine = true,
                modifier = Modifier.fillMaxWidth()
            )
        }

        Spacer(Modifier.height(72.dp))
    }
}

@Composable
private fun SettingsCard(title: String, content: @Composable ColumnScope.() -> Unit) {
    Column(
        modifier = Modifier
            .fillMaxWidth()
            .clip(RoundedCornerShape(16.dp))
            .background(SurfaceCard)
            .padding(14.dp),
        verticalArrangement = Arrangement.spacedBy(8.dp)
    ) {
        Text(text = title, color = PsBlue, fontWeight = FontWeight.Bold, fontSize = 13.sp)
        content()
    }
}

@Composable
private fun SettingToggleRow(label: String, checked: Boolean, onCheckedChange: (Boolean) -> Unit) {
    Row(
        modifier = Modifier.fillMaxWidth(),
        verticalAlignment = Alignment.CenterVertically,
        horizontalArrangement = Arrangement.SpaceBetween
    ) {
        Text(text = label, color = TextPrimary, fontSize = 13.sp)
        Switch(checked = checked, onCheckedChange = onCheckedChange)
    }
}
