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
            .background(VoidBlack)
            .verticalScroll(rememberScrollState())
            .padding(horizontal = 16.dp, vertical = 18.dp),
        verticalArrangement = Arrangement.spacedBy(12.dp)
    ) {
        Column {
            Text(
                text = "PREFERENCES (PERSISTED)",
                color = TextMuted,
                fontSize = 10.sp,
                letterSpacing = 2.sp,
                fontFamily = FontFamily.Monospace
            )
            Text(
                text = "Settings",
                color = PureWhite,
                fontSize = 22.sp,
                fontWeight = FontWeight.Black
            )
        }

        SettingsCard("DISPLAY & GRAPHICS") {
            Text("Internal PM4 Resolution", color = OffWhite, fontSize = 12.sp, fontWeight = FontWeight.Medium)
            Row(horizontalArrangement = Arrangement.spacedBy(6.dp)) {
                listOf(Triple("320x180", 320, 180), Triple("480x270", 480, 270), Triple("640x360", 640, 360)).forEach { (lbl, w, h) ->
                    MonoChoicePill(lbl, settings.renderWidth == w) {
                        onUpdateSettings(settings.copy(renderWidth = w, renderHeight = h))
                    }
                }
            }
            Text("Target Frame Rate", color = OffWhite, fontSize = 12.sp, fontWeight = FontWeight.Medium)
            Row(horizontalArrangement = Arrangement.spacedBy(6.dp)) {
                listOf(30, 60).forEach { fps ->
                    MonoChoicePill("$fps FPS", settings.targetFps == fps) {
                        onUpdateSettings(settings.copy(targetFps = fps))
                    }
                }
            }
            Text("Playback Speed", color = OffWhite, fontSize = 12.sp, fontWeight = FontWeight.Medium)
            Row(horizontalArrangement = Arrangement.spacedBy(6.dp)) {
                listOf(0.5f to "0.5x", 1.0f to "1.0x", 2.0f to "2.0x", 0.0f to "MAX").forEach { (spd, lbl) ->
                    MonoChoicePill(lbl, settings.speedMultiplier == spd) {
                        onUpdateSettings(settings.copy(speedMultiplier = spd))
                    }
                }
            }
            Text("Vulkan Scaling Filter", color = OffWhite, fontSize = 12.sp, fontWeight = FontWeight.Medium)
            Row(horizontalArrangement = Arrangement.spacedBy(6.dp)) {
                MonoChoicePill("LINEAR", settings.filterLinear) {
                    onUpdateSettings(settings.copy(filterLinear = true))
                }
                MonoChoicePill("NEAREST", !settings.filterLinear) {
                    onUpdateSettings(settings.copy(filterLinear = false))
                }
            }
            Text(
                text = vkInfo,
                color = ZincDim,
                fontSize = 10.sp,
                fontFamily = FontFamily.Monospace
            )
        }

        SettingsCard("STABILITY & INNOVATIONS") {
            SettingToggleRow("Time-Travel Rewind Buffer", settings.rewindEnabled) {
                onUpdateSettings(settings.copy(rewindEnabled = it))
            }
            if (settings.rewindEnabled) {
                Text("Rewind Capture Interval", color = TextMuted, fontSize = 11.5.sp)
                Row(horizontalArrangement = Arrangement.spacedBy(6.dp)) {
                    listOf(600 to "0.6s", 1200 to "1.2s", 2500 to "2.5s").forEach { (ms, lbl) ->
                        MonoChoicePill(lbl, settings.rewindIntervalMs == ms) {
                            onUpdateSettings(settings.copy(rewindIntervalMs = ms))
                        }
                    }
                }
            }
            SettingToggleRow("Auto-Save State on Exit", settings.autoSaveOnExit) {
                onUpdateSettings(settings.copy(autoSaveOnExit = it))
            }
            SettingToggleRow("Runaway Spin Watchdog", settings.watchdogEnabled) {
                onUpdateSettings(settings.copy(watchdogEnabled = it))
            }
        }

        SettingsCard("AUDIO (AAUDIO 48 KHZ)") {
            SettingToggleRow("Enable AudioOut", settings.audioEnabled) {
                onUpdateSettings(settings.copy(audioEnabled = it))
            }
            Text("Master Volume: ${(settings.masterVolume * 100).toInt()}%", color = TextMuted, fontSize = 11.5.sp, fontFamily = FontFamily.Monospace)
            Slider(
                value = settings.masterVolume,
                onValueChange = { onUpdateSettings(settings.copy(masterVolume = it)) },
                valueRange = 0f..1f,
                colors = SliderDefaults.colors(
                    thumbColor = PureWhite,
                    activeTrackColor = PureWhite,
                    inactiveTrackColor = HairlineStrong
                )
            )
        }

        SettingsCard("DUALSHOCK 4 CONTROLS") {
            SettingToggleRow("On-Screen Touch Overlay", settings.showTouchControls) {
                onUpdateSettings(settings.copy(showTouchControls = it))
            }
            SettingToggleRow("Haptic Feedback", settings.hapticsEnabled) {
                onUpdateSettings(settings.copy(hapticsEnabled = it))
            }
            Text("Overlay Opacity: ${(settings.touchOpacity * 100).toInt()}%", color = TextMuted, fontSize = 11.5.sp, fontFamily = FontFamily.Monospace)
            Slider(
                value = settings.touchOpacity,
                onValueChange = { onUpdateSettings(settings.copy(touchOpacity = it)) },
                valueRange = 0.25f..1f,
                colors = SliderDefaults.colors(
                    thumbColor = PureWhite,
                    activeTrackColor = PureWhite,
                    inactiveTrackColor = HairlineStrong
                )
            )
            Text(
                text = "Bluetooth / USB gamepads are mapped automatically via Android InputDevice events.",
                color = ZincDim,
                fontSize = 11.sp
            )
        }

        SettingsCard("ORBIS USER PROFILE") {
            OutlinedTextField(
                value = settings.userName,
                onValueChange = { onUpdateSettings(settings.copy(userName = it.take(16))) },
                label = { Text("sceUserService User Name") },
                singleLine = true,
                modifier = Modifier.fillMaxWidth()
            )
        }

        OutlinedButton(
            onClick = { onUpdateSettings(EmulatorSettings()) },
            modifier = Modifier.fillMaxWidth(),
            shape = RoundedCornerShape(10.dp),
            border = androidx.compose.foundation.BorderStroke(1.dp, HairlineStrong),
            colors = ButtonDefaults.outlinedButtonColors(contentColor = OffWhite)
        ) {
            Text("RESET TO DEFAULTS", fontSize = 11.sp, letterSpacing = 1.sp, fontFamily = FontFamily.Monospace, fontWeight = FontWeight.Bold)
        }

        Spacer(Modifier.height(72.dp))
    }
}

@Composable
private fun SettingsCard(title: String, content: @Composable ColumnScope.() -> Unit) {
    Column(
        modifier = Modifier
            .fillMaxWidth()
            .clip(RoundedCornerShape(14.dp))
            .background(SurfaceCard)
            .border(1.dp, Hairline, RoundedCornerShape(14.dp))
            .padding(14.dp),
        verticalArrangement = Arrangement.spacedBy(8.dp)
    ) {
        Text(
            text = title,
            color = OffWhite,
            fontSize = 10.sp,
            letterSpacing = 1.6.sp,
            fontFamily = FontFamily.Monospace,
            fontWeight = FontWeight.Bold
        )
        content()
    }
}

@Composable
private fun MonoChoicePill(label: String, selected: Boolean, onClick: () -> Unit) {
    Box(
        modifier = Modifier
            .clip(RoundedCornerShape(7.dp))
            .background(if (selected) PureWhite else VoidBlack)
            .border(1.dp, if (selected) PureWhite else HairlineStrong, RoundedCornerShape(7.dp))
            .clickable { onClick() }
            .padding(horizontal = 11.dp, vertical = 6.dp)
    ) {
        Text(
            text = label,
            color = if (selected) VoidBlack else OffWhite,
            fontSize = 10.5.sp,
            fontFamily = FontFamily.Monospace,
            fontWeight = FontWeight.Bold
        )
    }
}

@Composable
private fun SettingToggleRow(label: String, checked: Boolean, onCheckedChange: (Boolean) -> Unit) {
    Row(
        modifier = Modifier.fillMaxWidth(),
        verticalAlignment = Alignment.CenterVertically,
        horizontalArrangement = Arrangement.SpaceBetween
    ) {
        Text(text = label, color = TextPrimary, fontSize = 12.5.sp)
        Switch(
            checked = checked,
            onCheckedChange = onCheckedChange,
            colors = SwitchDefaults.colors(
                checkedThumbColor = VoidBlack,
                checkedTrackColor = PureWhite,
                uncheckedThumbColor = OffWhite,
                uncheckedTrackColor = SurfaceElevated,
                uncheckedBorderColor = HairlineStrong
            )
        )
    }
}
