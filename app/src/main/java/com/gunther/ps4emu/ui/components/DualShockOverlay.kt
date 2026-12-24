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
import androidx.compose.ui.geometry.Size
import androidx.compose.ui.graphics.Color
import androidx.compose.ui.graphics.Path
import androidx.compose.ui.graphics.StrokeCap
import androidx.compose.ui.graphics.StrokeJoin
import androidx.compose.ui.graphics.drawscope.Stroke
import androidx.compose.ui.hapticfeedback.HapticFeedbackType
import androidx.compose.ui.input.pointer.pointerInput
import androidx.compose.ui.platform.LocalHapticFeedback
import androidx.compose.ui.text.font.FontWeight
import androidx.compose.ui.unit.Dp
import androidx.compose.ui.unit.dp
import androidx.compose.ui.unit.sp
import com.gunther.ps4emu.native.PadButton
import com.gunther.ps4emu.ui.theme.MonoTabularStyle
import com.gunther.ps4emu.ui.theme.RadiusBadge
import kotlin.math.hypot

@Composable
fun DualShockOverlay(
    opacity: Float,
    hapticsEnabled: Boolean,
    lightBarColor: Color,
    connectedGamepads: Int = 0,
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
        // Minimalist shoulder controls, live scePadSetLightBar strip & hardware gamepad indicator
        Row(
            modifier = Modifier
                .fillMaxWidth()
                .align(Alignment.TopCenter)
                .padding(top = 48.dp),
            horizontalArrangement = Arrangement.SpaceBetween,
            verticalAlignment = Alignment.CenterVertically
        ) {
            Row(horizontalArrangement = Arrangement.spacedBy(8.dp)) {
                PadPillButton("L2", PadButton.L2, hapticsEnabled, onButtonChange, width = 56.dp)
                PadPillButton("L1", PadButton.L1, hapticsEnabled, onButtonChange, width = 52.dp)
            }
            Column(horizontalAlignment = Alignment.CenterHorizontally, verticalArrangement = Arrangement.spacedBy(3.dp)) {
                Box(
                    modifier = Modifier
                        .width(78.dp)
                        .height(5.dp)
                        .clip(RoundedCornerShape(RadiusBadge))
                        .background(lightBarColor)
                        .border(1.dp, Color.White.copy(alpha = 0.65f), RoundedCornerShape(RadiusBadge))
                )
                if (connectedGamepads > 0) {
                    Text(
                        text = "HW PAD x$connectedGamepads",
                        style = MonoTabularStyle,
                        color = Color.White,
                        fontSize = 7.5.sp,
                        letterSpacing = 0.8.sp,
                        fontWeight = FontWeight.Bold
                    )
                }
            }
            Row(horizontalArrangement = Arrangement.spacedBy(8.dp)) {
                PadPillButton("R1", PadButton.R1, hapticsEnabled, onButtonChange, width = 52.dp)
                PadPillButton("R2", PadButton.R2, hapticsEnabled, onButtonChange, width = 56.dp)
            }
        }

        // Bottom monochrome geometric control clusters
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
                horizontalArrangement = Arrangement.spacedBy(8.dp),
                modifier = Modifier.padding(bottom = 8.dp)
            ) {
                PadPillButton("PAD", PadButton.TOUCHPAD, hapticsEnabled, onButtonChange, width = 46.dp, height = 24.dp)
                PadPillButton("OPT", PadButton.OPTIONS, hapticsEnabled, onButtonChange, width = 46.dp, height = 24.dp)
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

private enum class PadGlyph { UP, DOWN, LEFT, RIGHT, TRIANGLE, CIRCLE, CROSS, SQUARE }

@Composable
private fun DPadCluster(hapticsEnabled: Boolean, onButtonChange: (Int, Boolean) -> Unit) {
    Box(modifier = Modifier.size(120.dp), contentAlignment = Alignment.Center) {
        PadGlyphCircleButton(PadGlyph.UP, PadButton.UP, hapticsEnabled, onButtonChange, 40.dp, Modifier.align(Alignment.TopCenter))
        PadGlyphCircleButton(PadGlyph.DOWN, PadButton.DOWN, hapticsEnabled, onButtonChange, 40.dp, Modifier.align(Alignment.BottomCenter))
        PadGlyphCircleButton(PadGlyph.LEFT, PadButton.LEFT, hapticsEnabled, onButtonChange, 40.dp, Modifier.align(Alignment.CenterStart))
        PadGlyphCircleButton(PadGlyph.RIGHT, PadButton.RIGHT, hapticsEnabled, onButtonChange, 40.dp, Modifier.align(Alignment.CenterEnd))
    }
}

@Composable
private fun FaceButtonCluster(hapticsEnabled: Boolean, onButtonChange: (Int, Boolean) -> Unit) {
    Box(modifier = Modifier.size(124.dp), contentAlignment = Alignment.Center) {
        PadGlyphCircleButton(PadGlyph.TRIANGLE, PadButton.TRIANGLE, hapticsEnabled, onButtonChange, 42.dp, Modifier.align(Alignment.TopCenter))
        PadGlyphCircleButton(PadGlyph.CROSS, PadButton.CROSS, hapticsEnabled, onButtonChange, 42.dp, Modifier.align(Alignment.BottomCenter))
        PadGlyphCircleButton(PadGlyph.SQUARE, PadButton.SQUARE, hapticsEnabled, onButtonChange, 42.dp, Modifier.align(Alignment.CenterStart))
        PadGlyphCircleButton(PadGlyph.CIRCLE, PadButton.CIRCLE, hapticsEnabled, onButtonChange, 42.dp, Modifier.align(Alignment.CenterEnd))
    }
}

@Composable
private fun PadGlyphCircleButton(
    glyph: PadGlyph,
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
            .background(if (pressed) Color.White else Color(0x88000000))
            .border(1.1.dp, if (pressed) Color.White else Color.White.copy(alpha = 0.50f), CircleShape)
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
        val fg = if (pressed) Color.Black else Color.White
        Canvas(modifier = Modifier.size(size * 0.44f)) {
            val w = this.size.width
            val h = this.size.height
            val cx = w * 0.5f
            val cy = h * 0.5f
            val sw = 1.9.dp.toPx()
            val stroke = Stroke(width = sw, cap = StrokeCap.Square, join = StrokeJoin.Miter)
            when (glyph) {
                PadGlyph.TRIANGLE -> {
                    val p = Path().apply {
                        moveTo(cx, h * 0.1f)
                        lineTo(w * 0.92f, h * 0.88f)
                        lineTo(w * 0.08f, h * 0.88f)
                        close()
                    }
                    drawPath(p, color = fg, style = stroke)
                }
                PadGlyph.CIRCLE -> {
                    drawCircle(color = fg, radius = minOf(w, h) * 0.4f, center = Offset(cx, cy), style = stroke)
                }
                PadGlyph.CROSS -> {
                    val pad = w * 0.14f
                    drawLine(fg, Offset(pad, pad), Offset(w - pad, h - pad), sw, StrokeCap.Square)
                    drawLine(fg, Offset(w - pad, pad), Offset(pad, h - pad), sw, StrokeCap.Square)
                }
                PadGlyph.SQUARE -> {
                    val pad = w * 0.14f
                    drawRect(fg, topLeft = Offset(pad, pad), size = Size(w - pad * 2, h - pad * 2), style = stroke)
                }
                PadGlyph.UP -> {
                    val p = Path().apply {
                        moveTo(cx, h * 0.18f); lineTo(w * 0.85f, h * 0.78f); lineTo(w * 0.15f, h * 0.78f); close()
                    }
                    drawPath(p, color = fg)
                }
                PadGlyph.DOWN -> {
                    val p = Path().apply {
                        moveTo(cx, h * 0.82f); lineTo(w * 0.85f, h * 0.22f); lineTo(w * 0.15f, h * 0.22f); close()
                    }
                    drawPath(p, color = fg)
                }
                PadGlyph.LEFT -> {
                    val p = Path().apply {
                        moveTo(w * 0.18f, cy); lineTo(w * 0.78f, h * 0.15f); lineTo(w * 0.78f, h * 0.85f); close()
                    }
                    drawPath(p, color = fg)
                }
                PadGlyph.RIGHT -> {
                    val p = Path().apply {
                        moveTo(w * 0.82f, cy); lineTo(w * 0.22f, h * 0.15f); lineTo(w * 0.22f, h * 0.85f); close()
                    }
                    drawPath(p, color = fg)
                }
            }
        }
    }
}

@Composable
private fun PadPillButton(
    label: String,
    mask: Int,
    hapticsEnabled: Boolean,
    onButtonChange: (Int, Boolean) -> Unit,
    width: Dp = 54.dp,
    height: Dp = 28.dp
) {
    val haptics = LocalHapticFeedback.current
    var pressed by remember { mutableStateOf(false) }

    Box(
        modifier = Modifier
            .width(width)
            .height(height)
            .clip(RoundedCornerShape(RadiusBadge))
            .background(if (pressed) Color.White else Color(0x88000000))
            .border(1.dp, Color.White.copy(alpha = if (pressed) 1f else 0.48f), RoundedCornerShape(RadiusBadge))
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
            style = MonoTabularStyle,
            color = if (pressed) Color.Black else Color.White,
            fontSize = 10.sp,
            letterSpacing = 1.sp,
            fontWeight = FontWeight.Bold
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
            .background(Color(0x66000000))
            .border(1.dp, Color.White.copy(alpha = if (active) 0.95f else 0.34f), CircleShape)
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
            val w = this.size.width
            val h = this.size.height
            val center = Offset(w / 2f, h / 2f)
            val tickColor = Color.White.copy(alpha = 0.25f)
            // Directional crosshair registration ticks on analog ring
            drawLine(tickColor, Offset(center.x, 4f), Offset(center.x, 12f), 1.2f)
            drawLine(tickColor, Offset(center.x, h - 12f), Offset(center.x, h - 4f), 1.2f)
            drawLine(tickColor, Offset(4f, center.y), Offset(12f, center.y), 1.2f)
            drawLine(tickColor, Offset(w - 12f, center.y), Offset(w - 4f, center.y), 1.2f)
            // Deadzone ring
            drawCircle(
                color = Color.White.copy(alpha = 0.14f),
                radius = this.size.minDimension * 0.34f,
                center = center,
                style = Stroke(width = 1f)
            )
            // Thumb cap
            drawCircle(
                color = if (active) Color.White else Color(0xFF18181B),
                radius = this.size.minDimension * 0.22f,
                center = center + knob
            )
            drawCircle(
                color = if (active) Color.Black else Color.White.copy(alpha = 0.65f),
                radius = this.size.minDimension * 0.22f,
                center = center + knob,
                style = Stroke(width = 1.8f)
            )
        }
        Text(
            text = label,
            style = MonoTabularStyle,
            color = if (active) Color.Black else Color.White.copy(alpha = 0.45f),
            fontSize = 8.5.sp,
            fontWeight = FontWeight.Bold
        )
    }
}
