package com.gunther.ps4emu.ui.components

import androidx.compose.foundation.Canvas
import androidx.compose.foundation.background
import androidx.compose.foundation.border
import androidx.compose.foundation.gestures.awaitEachGesture
import androidx.compose.foundation.gestures.awaitFirstDown
import androidx.compose.foundation.gestures.waitForUpOrCancellation
import androidx.compose.foundation.layout.*
import androidx.compose.foundation.shape.CircleShape
import androidx.compose.foundation.shape.RoundedCornerShape
import androidx.compose.material3.Text
import androidx.compose.runtime.*
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.draw.alpha
import androidx.compose.ui.draw.clip
import androidx.compose.ui.geometry.Offset
import androidx.compose.ui.graphics.Color
import androidx.compose.ui.hapticfeedback.HapticFeedbackType
import androidx.compose.ui.input.pointer.pointerInput
import androidx.compose.ui.platform.LocalHapticFeedback
import androidx.compose.ui.text.font.FontWeight
import androidx.compose.ui.unit.Dp
import androidx.compose.ui.unit.dp
import androidx.compose.ui.unit.sp
import com.gunther.ps4emu.native.PadButton
import kotlin.math.hypot

@Composable
fun DualShockOverlay(
    opacity: Float,
    hapticsEnabled: Boolean,
    lightBarColor: Color,
    onButtonChange: (Int, Boolean) -> Unit,
    onLeftStickChange: (Int, Int) -> Unit,
    onRightStickChange: (Int, Int) -> Unit,
    modifier: Modifier = Modifier
) {
    Box(
        modifier = modifier
            .fillMaxSize()
            .alpha(opacity.coerceIn(0.18f, 1.0f))
            .padding(horizontal = 14.dp, vertical = 10.dp)
    ) {
        // Top shoulder buttons & central DualShock lightbar indicator
        Row(
            modifier = Modifier
                .fillMaxWidth()
                .align(Alignment.TopCenter)
                .padding(top = 42.dp),
            horizontalArrangement = Arrangement.SpaceBetween,
            verticalAlignment = Alignment.CenterVertically
        ) {
            Row(horizontalArrangement = Arrangement.spacedBy(8.dp)) {
                PadPillButton("L2", PadButton.L2, hapticsEnabled, onButtonChange, width = 58.dp)
                PadPillButton("L1", PadButton.L1, hapticsEnabled, onButtonChange, width = 54.dp)
            }
            // Live DS4 LightBar pill controlled directly by guest scePadSetLightBar()
            Box(
                modifier = Modifier
                    .width(72.dp)
                    .height(10.dp)
                    .clip(RoundedCornerShape(5.dp))
                    .background(lightBarColor)
                    .border(1.dp, Color.White.copy(alpha = 0.4f), RoundedCornerShape(5.dp))
            )
            Row(horizontalArrangement = Arrangement.spacedBy(8.dp)) {
                PadPillButton("R1", PadButton.R1, hapticsEnabled, onButtonChange, width = 54.dp)
                PadPillButton("R2", PadButton.R2, hapticsEnabled, onButtonChange, width = 58.dp)
            }
        }

        // Bottom controls cluster
        Row(
            modifier = Modifier
                .fillMaxWidth()
                .align(Alignment.BottomCenter)
                .padding(bottom = 10.dp),
            horizontalArrangement = Arrangement.SpaceBetween,
            verticalAlignment = Alignment.Bottom
        ) {
            // Left cluster: D-Pad + Left Analog Stick
            Row(
                horizontalArrangement = Arrangement.spacedBy(12.dp),
                verticalAlignment = Alignment.Bottom
            ) {
                DPadCluster(hapticsEnabled, onButtonChange)
                AnalogStickPad(
                    label = "L3",
                    size = 92.dp,
                    onStickChange = onLeftStickChange
                )
            }

            // Center tiny buttons (TouchPad / Options)
            Row(
                horizontalArrangement = Arrangement.spacedBy(10.dp),
                modifier = Modifier.padding(bottom = 8.dp)
            ) {
                PadPillButton("PAD", PadButton.TOUCHPAD, hapticsEnabled, onButtonChange, width = 48.dp, height = 26.dp)
                PadPillButton("OPT", PadButton.OPTIONS, hapticsEnabled, onButtonChange, width = 48.dp, height = 26.dp)
            }

            // Right cluster: Right Analog Stick + PlayStation Action Buttons
            Row(
                horizontalArrangement = Arrangement.spacedBy(12.dp),
                verticalAlignment = Alignment.Bottom
            ) {
                AnalogStickPad(
                    label = "R3",
                    size = 92.dp,
                    onStickChange = onRightStickChange
                )
                FaceButtonCluster(hapticsEnabled, onButtonChange)
            }
        }
    }
}

@Composable
private fun DPadCluster(
    hapticsEnabled: Boolean,
    onButtonChange: (Int, Boolean) -> Unit
) {
    Box(modifier = Modifier.size(122.dp), contentAlignment = Alignment.Center) {
        PadCircleButton("▲", Color(0xFFDCE6FF), PadButton.UP, hapticsEnabled, onButtonChange, 40.dp,
            Modifier.align(Alignment.TopCenter))
        PadCircleButton("▼", Color(0xFFDCE6FF), PadButton.DOWN, hapticsEnabled, onButtonChange, 40.dp,
            Modifier.align(Alignment.BottomCenter))
        PadCircleButton("◀", Color(0xFFDCE6FF), PadButton.LEFT, hapticsEnabled, onButtonChange, 40.dp,
            Modifier.align(Alignment.CenterStart))
        PadCircleButton("▶", Color(0xFFDCE6FF), PadButton.RIGHT, hapticsEnabled, onButtonChange, 40.dp,
            Modifier.align(Alignment.CenterEnd))
    }
}

@Composable
private fun FaceButtonCluster(
    hapticsEnabled: Boolean,
    onButtonChange: (Int, Boolean) -> Unit
) {
    Box(modifier = Modifier.size(126.dp), contentAlignment = Alignment.Center) {
        PadCircleButton("△", Color(0xFF4ADE80), PadButton.TRIANGLE, hapticsEnabled, onButtonChange, 42.dp,
            Modifier.align(Alignment.TopCenter))
        PadCircleButton("✕", Color(0xFF60A5FA), PadButton.CROSS, hapticsEnabled, onButtonChange, 42.dp,
            Modifier.align(Alignment.BottomCenter))
        PadCircleButton("□", Color(0xFFF472B6), PadButton.SQUARE, hapticsEnabled, onButtonChange, 42.dp,
            Modifier.align(Alignment.CenterStart))
        PadCircleButton("○", Color(0xFFFB7185), PadButton.CIRCLE, hapticsEnabled, onButtonChange, 42.dp,
            Modifier.align(Alignment.CenterEnd))
    }
}

@Composable
private fun PadCircleButton(
    symbol: String,
    accent: Color,
    mask: Int,
    hapticsEnabled: Boolean,
    onButtonChange: (Int, Boolean) -> Unit,
    size: Dp,
    modifier: Modifier = Modifier
) {
    val haptics = LocalHapticFeedback.current
    var pressed by remember { mutableStateOf(false) }

    Box(
        modifier = modifier
            .size(size)
            .clip(CircleShape)
            .background(if (pressed) accent.copy(alpha = 0.45f) else Color(0xAA0E1528))
            .border(1.5.dp, if (pressed) accent else accent.copy(alpha = 0.6f), CircleShape)
            .pointerInput(mask) {
                awaitEachGesture {
                    awaitFirstDown(requireUnconsumed = false)
                    pressed = true
                    if (hapticsEnabled) haptics.performHapticFeedback(HapticFeedbackType.TextHandleMove)
                    onButtonChange(mask, true)
                    waitForUpOrCancellation()
                    pressed = false
                    onButtonChange(mask, false)
                }
            },
        contentAlignment = Alignment.Center
    ) {
        Text(
            text = symbol,
            color = if (pressed) Color.White else accent,
            fontSize = 18.sp,
            fontWeight = FontWeight.Bold
        )
    }
}

@Composable
private fun PadPillButton(
    label: String,
    mask: Int,
    hapticsEnabled: Boolean,
    onButtonChange: (Int, Boolean) -> Unit,
    width: Dp = 56.dp,
    height: Dp = 32.dp
) {
    val haptics = LocalHapticFeedback.current
    var pressed by remember { mutableStateOf(false) }

    Box(
        modifier = Modifier
            .width(width)
            .height(height)
            .clip(RoundedCornerShape(10.dp))
            .background(if (pressed) Color(0xCC3B82FF) else Color(0xAA0E1528))
            .border(1.dp, Color.White.copy(alpha = if (pressed) 0.85f else 0.35f), RoundedCornerShape(10.dp))
            .pointerInput(mask) {
                awaitEachGesture {
                    awaitFirstDown(requireUnconsumed = false)
                    pressed = true
                    if (hapticsEnabled) haptics.performHapticFeedback(HapticFeedbackType.TextHandleMove)
                    onButtonChange(mask, true)
                    waitForUpOrCancellation()
                    pressed = false
                    onButtonChange(mask, false)
                }
            },
        contentAlignment = Alignment.Center
    ) {
        Text(
            text = label,
            color = Color.White,
            fontSize = 12.sp,
            fontWeight = FontWeight.SemiBold
        )
    }
}

@Composable
private fun AnalogStickPad(
    label: String,
    size: Dp,
    onStickChange: (Int, Int) -> Unit
) {
    var knob by remember { mutableStateOf(Offset.Zero) }
    var active by remember { mutableStateOf(false) }

    Box(
        modifier = Modifier
            .size(size)
            .clip(CircleShape)
            .background(Color(0x880E1528))
            .border(1.5.dp, if (active) Color(0xFF38BDF8) else Color.White.copy(alpha = 0.25f), CircleShape)
            .pointerInput(Unit) {
                awaitEachGesture {
                    val down = awaitFirstDown(requireUnconsumed = false)
                    active = true
                    val cx = this.size.width / 2f
                    val cy = this.size.height / 2f
                    val maxR = cx * 0.65f

                    fun update(pos: Offset) {
                        var dx = pos.x - cx
                        var dy = pos.y - cy
                        val dist = hypot(dx, dy)
                        if (dist > maxR && dist > 0f) {
                            dx = dx / dist * maxR
                            dy = dy / dist * maxR
                        }
                        knob = Offset(dx, dy)
                        val sx = ((dx / maxR) * 127f + 128f).toInt().coerceIn(0, 255)
                        val sy = ((dy / maxR) * 127f + 128f).toInt().coerceIn(0, 255)
                        onStickChange(sx, sy)
                    }

                    update(down.position)
                    val pointerId = down.id
                    while (true) {
                        val event = awaitPointerEvent()
                        val change = event.changes.firstOrNull { it.id == pointerId } ?: break
                        if (!change.pressed) break
                        update(change.position)
                    }
                    active = false
                    knob = Offset.Zero
                    onStickChange(128, 128)
                }
            },
        contentAlignment = Alignment.Center
    ) {
        Canvas(modifier = Modifier.fillMaxSize()) {
            val center = Offset(this.size.width / 2f, this.size.height / 2f)
            drawCircle(
                color = if (active) Color(0xFF3B82FF).copy(alpha = 0.8f) else Color(0xFF334155).copy(alpha = 0.85f),
                radius = this.size.minDimension * 0.24f,
                center = center + knob
            )
            drawCircle(
                color = Color.White.copy(alpha = 0.35f),
                radius = this.size.minDimension * 0.24f,
                center = center + knob,
                style = androidx.compose.ui.graphics.drawscope.Stroke(width = 2f)
            )
        }
        Text(label, color = Color.White.copy(alpha = 0.4f), fontSize = 10.sp)
    }
}
