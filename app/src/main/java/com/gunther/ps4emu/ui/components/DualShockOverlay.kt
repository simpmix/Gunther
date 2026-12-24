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
import androidx.compose.ui.graphics.drawscope.Stroke
import androidx.compose.ui.hapticfeedback.HapticFeedbackType
import androidx.compose.ui.input.pointer.pointerInput
import androidx.compose.ui.platform.LocalHapticFeedback
import androidx.compose.ui.text.font.FontFamily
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
        // Minimalist shoulder controls & DS4 lightbar capsule
        Row(
            modifier = Modifier
                .fillMaxWidth()
                .align(Alignment.TopCenter)
                .padding(top = 46.dp),
            horizontalArrangement = Arrangement.SpaceBetween,
            verticalAlignment = Alignment.CenterVertically
        ) {
            Row(horizontalArrangement = Arrangement.spacedBy(8.dp)) {
                PadPillButton("L2", PadButton.L2, hapticsEnabled, onButtonChange, width = 56.dp)
                PadPillButton("L1", PadButton.L1, hapticsEnabled, onButtonChange, width = 52.dp)
            }
            Box(
                modifier = Modifier
                    .width(74.dp)
                    .height(6.dp)
                    .clip(RoundedCornerShape(3.dp))
                    .background(lightBarColor)
                    .border(1.dp, Color.White.copy(alpha = 0.55f), RoundedCornerShape(3.dp))
            )
            Row(horizontalArrangement = Arrangement.spacedBy(8.dp)) {
                PadPillButton("R1", PadButton.R1, hapticsEnabled, onButtonChange, width = 52.dp)
                PadPillButton("R2", PadButton.R2, hapticsEnabled, onButtonChange, width = 56.dp)
            }
        }

        // Bottom monochrome control clusters
        Row(
            modifier = Modifier
                .fillMaxWidth()
                .align(Alignment.BottomCenter)
                .padding(bottom = 10.dp),
            horizontalArrangement = Arrangement.SpaceBetween,
            verticalAlignment = Alignment.Bottom
        ) {
            Row(
                horizontalArrangement = Arrangement.spacedBy(12.dp),
                verticalAlignment = Alignment.Bottom
            ) {
                DPadCluster(hapticsEnabled, onButtonChange)
                AnalogStickPad(label = "L3", size = 90.dp, onStickChange = onLeftStickChange)
            }

            Row(
                horizontalArrangement = Arrangement.spacedBy(10.dp),
                modifier = Modifier.padding(bottom = 8.dp)
            ) {
                PadPillButton("PAD", PadButton.TOUCHPAD, hapticsEnabled, onButtonChange, width = 48.dp, height = 26.dp)
                PadPillButton("OPT", PadButton.OPTIONS, hapticsEnabled, onButtonChange, width = 48.dp, height = 26.dp)
            }

            Row(
                horizontalArrangement = Arrangement.spacedBy(12.dp),
                verticalAlignment = Alignment.Bottom
            ) {
                AnalogStickPad(label = "R3", size = 90.dp, onStickChange = onRightStickChange)
                FaceButtonCluster(hapticsEnabled, onButtonChange)
            }
        }
    }
}

@Composable
private fun DPadCluster(hapticsEnabled: Boolean, onButtonChange: (Int, Boolean) -> Unit) {
    Box(modifier = Modifier.size(120.dp), contentAlignment = Alignment.Center) {
        PadCircleButton("▲", PadButton.UP, hapticsEnabled, onButtonChange, 40.dp, Modifier.align(Alignment.TopCenter))
        PadCircleButton("▼", PadButton.DOWN, hapticsEnabled, onButtonChange, 40.dp, Modifier.align(Alignment.BottomCenter))
        PadCircleButton("◀", PadButton.LEFT, hapticsEnabled, onButtonChange, 40.dp, Modifier.align(Alignment.CenterStart))
        PadCircleButton("▶", PadButton.RIGHT, hapticsEnabled, onButtonChange, 40.dp, Modifier.align(Alignment.CenterEnd))
    }
}

@Composable
private fun FaceButtonCluster(hapticsEnabled: Boolean, onButtonChange: (Int, Boolean) -> Unit) {
    Box(modifier = Modifier.size(124.dp), contentAlignment = Alignment.Center) {
        PadCircleButton("△", PadButton.TRIANGLE, hapticsEnabled, onButtonChange, 41.dp, Modifier.align(Alignment.TopCenter))
        PadCircleButton("✕", PadButton.CROSS, hapticsEnabled, onButtonChange, 41.dp, Modifier.align(Alignment.BottomCenter))
        PadCircleButton("□", PadButton.SQUARE, hapticsEnabled, onButtonChange, 41.dp, Modifier.align(Alignment.CenterStart))
        PadCircleButton("○", PadButton.CIRCLE, hapticsEnabled, onButtonChange, 41.dp, Modifier.align(Alignment.CenterEnd))
    }
}

@Composable
private fun PadCircleButton(
    symbol: String,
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
            .background(if (pressed) Color.White else Color(0x99000000))
            .border(1.dp, if (pressed) Color.White else Color.White.copy(alpha = 0.45f), CircleShape)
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
            color = if (pressed) Color.Black else Color.White,
            fontSize = 17.sp,
            fontWeight = FontWeight.Medium
        )
    }
}

@Composable
private fun PadPillButton(
    label: String,
    mask: Int,
    hapticsEnabled: Boolean,
    onButtonChange: (Int, Boolean) -> Unit,
    width: Dp = 54.dp,
    height: Dp = 30.dp
) {
    val haptics = LocalHapticFeedback.current
    var pressed by remember { mutableStateOf(false) }

    Box(
        modifier = Modifier
            .width(width)
            .height(height)
            .clip(RoundedCornerShape(8.dp))
            .background(if (pressed) Color.White else Color(0x99000000))
            .border(1.dp, Color.White.copy(alpha = if (pressed) 1f else 0.42f), RoundedCornerShape(8.dp))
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
            color = if (pressed) Color.Black else Color.White,
            fontSize = 11.sp,
            letterSpacing = 1.sp,
            fontFamily = FontFamily.Monospace,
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
            .background(Color(0x77000000))
            .border(1.dp, Color.White.copy(alpha = if (active) 0.9f else 0.3f), CircleShape)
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
                color = Color.White.copy(alpha = 0.08f),
                radius = this.size.minDimension * 0.34f,
                center = center
            )
            drawCircle(
                color = if (active) Color.White else Color(0xFF27272A),
                radius = this.size.minDimension * 0.22f,
                center = center + knob
            )
            drawCircle(
                color = if (active) Color.Black else Color.White.copy(alpha = 0.6f),
                radius = this.size.minDimension * 0.22f,
                center = center + knob,
                style = Stroke(width = 2f)
            )
        }
        Text(
            text = label,
            color = if (active) Color.Black else Color.White.copy(alpha = 0.4f),
            fontSize = 9.sp,
            fontFamily = FontFamily.Monospace
        )
    }
}
