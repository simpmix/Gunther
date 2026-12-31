package com.gunther.ps4emu.ui.components

import androidx.compose.animation.animateColorAsState
import androidx.compose.animation.core.animateFloatAsState
import androidx.compose.animation.core.tween
import androidx.compose.foundation.Canvas
import androidx.compose.foundation.background
import androidx.compose.foundation.border
import androidx.compose.foundation.gestures.awaitEachGesture
import androidx.compose.foundation.gestures.awaitFirstDown
import androidx.compose.foundation.gestures.waitForUpOrCancellation
import androidx.compose.foundation.layout.*
import androidx.compose.material3.Text
import androidx.compose.runtime.*
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.draw.alpha
import androidx.compose.ui.draw.clip
import androidx.compose.ui.geometry.Offset
import androidx.compose.ui.geometry.Size
import androidx.compose.ui.graphics.Color
import androidx.compose.ui.graphics.Outline
import androidx.compose.ui.graphics.Path
import androidx.compose.ui.graphics.Shape
import androidx.compose.ui.graphics.StrokeCap
import androidx.compose.ui.graphics.StrokeJoin
import androidx.compose.ui.graphics.drawscope.Stroke
import androidx.compose.ui.graphics.graphicsLayer
import androidx.compose.ui.hapticfeedback.HapticFeedbackType
import androidx.compose.ui.input.pointer.pointerInput
import androidx.compose.ui.platform.LocalHapticFeedback
import androidx.compose.ui.text.font.FontWeight
import androidx.compose.ui.unit.Density
import androidx.compose.ui.unit.Dp
import androidx.compose.ui.unit.LayoutDirection
import androidx.compose.ui.unit.dp
import androidx.compose.ui.unit.sp
import com.gunther.ps4emu.native.PadButton
import com.gunther.ps4emu.ui.theme.MonoTabularStyle
import com.gunther.ps4emu.ui.theme.MotionTokens
import com.gunther.ps4emu.ui.theme.P
import com.gunther.ps4emu.ui.theme.SlantRectShape
import kotlin.math.hypot

/**
 * Chamfered octagonal button silhouette tuned for low-profile high-contrast touch play.
 */
private class OctagonShape(private val cutFraction: Float = 0.25f) : Shape {
    override fun createOutline(size: Size, layoutDirection: LayoutDirection, density: Density): Outline {
        val cx = size.width * cutFraction
        val cy = size.height * cutFraction
        val path = Path().apply {
            moveTo(cx, 0f)
            lineTo(size.width - cx, 0f)
            lineTo(size.width, cy)
            lineTo(size.width, size.height - cy)
            lineTo(size.width - cx, size.height)
            lineTo(cx, size.height)
            lineTo(0f, size.height - cy)
            lineTo(0f, cy)
            close()
        }
        return Outline.Generic(path)
    }
}

private val PadOctagon = OctagonShape(0.25f)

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
    val palette = P
    Box(
        modifier = modifier
            .fillMaxSize()
            .alpha(opacity.coerceIn(0.2f, 1.0f))
            .padding(horizontal = 14.dp, vertical = 10.dp)
    ) {
        // Low-profile shoulder triggers, subtle scePadSetLightBar strip & hardware gamepad indicator
        Row(
            modifier = Modifier
                .fillMaxWidth()
                .align(Alignment.TopCenter)
                .padding(top = 46.dp),
            horizontalArrangement = Arrangement.SpaceBetween,
            verticalAlignment = Alignment.CenterVertically
        ) {
            Row(horizontalArrangement = Arrangement.spacedBy(7.dp)) {
                PadSlantButton("L2", PadButton.L2, palette.primary, hapticsEnabled, onButtonChange, width = 56.dp)
                PadSlantButton("L1", PadButton.L1, palette.cyan, hapticsEnabled, onButtonChange, width = 50.dp)
            }
            Column(horizontalAlignment = Alignment.CenterHorizontally, verticalArrangement = Arrangement.spacedBy(3.dp)) {
                Box(
                    modifier = Modifier
                        .width(78.dp)
                        .height(5.dp)
                        .clip(SlantRectShape(2.5.dp))
                        .background(lightBarColor)
                        .border(1.dp, palette.ink.copy(alpha = 0.5f), SlantRectShape(2.5.dp))
                )
                if (connectedGamepads > 0) {
                    Box(
                        modifier = Modifier
                            .clip(SlantRectShape(2.5.dp))
                            .background(palette.yellow.copy(alpha = 0.92f))
                            .padding(horizontal = 6.dp, vertical = 1.dp)
                    ) {
                        Text(
                            text = "HW PAD ×$connectedGamepads",
                            style = MonoTabularStyle,
                            color = palette.inkDark,
                            fontSize = 7.2.sp,
                            letterSpacing = 0.6.sp,
                            fontWeight = FontWeight.Black
                        )
                    }
                }
            }
            Row(horizontalArrangement = Arrangement.spacedBy(7.dp)) {
                PadSlantButton("R1", PadButton.R1, palette.cyan, hapticsEnabled, onButtonChange, width = 50.dp)
                PadSlantButton("R2", PadButton.R2, palette.primary, hapticsEnabled, onButtonChange, width = 56.dp)
            }
        }

        // Bottom sleek matte DualShock clusters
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
                AnalogStickPad(label = "L3", accentColor = palette.cyan, size = 88.dp, onStickChange = onLeftStickChange)
            }

            Row(
                horizontalArrangement = Arrangement.spacedBy(8.dp),
                modifier = Modifier.padding(bottom = 8.dp)
            ) {
                PadSlantButton("PAD", PadButton.TOUCHPAD, palette.yellow, hapticsEnabled, onButtonChange, width = 46.dp, height = 24.dp)
                PadSlantButton("OPT", PadButton.OPTIONS, palette.magenta, hapticsEnabled, onButtonChange, width = 46.dp, height = 24.dp)
            }

            Row(
                horizontalArrangement = Arrangement.spacedBy(12.dp),
                verticalAlignment = Alignment.Bottom
            ) {
                AnalogStickPad(label = "R3", accentColor = palette.magenta, size = 88.dp, onStickChange = onRightStickChange)
                FaceButtonCluster(hapticsEnabled, onButtonChange)
            }
        }
    }
}

private enum class PadGlyph { UP, DOWN, LEFT, RIGHT, TRIANGLE, CIRCLE, CROSS, SQUARE }

@Composable
private fun DPadCluster(hapticsEnabled: Boolean, onButtonChange: (Int, Boolean) -> Unit) {
    val palette = P
    Box(modifier = Modifier.size(122.dp), contentAlignment = Alignment.Center) {
        PadGlyphOctagonButton(PadGlyph.UP, PadButton.UP, palette.ink, hapticsEnabled, onButtonChange, 40.dp, Modifier.align(Alignment.TopCenter))
        PadGlyphOctagonButton(PadGlyph.DOWN, PadButton.DOWN, palette.ink, hapticsEnabled, onButtonChange, 40.dp, Modifier.align(Alignment.BottomCenter))
        PadGlyphOctagonButton(PadGlyph.LEFT, PadButton.LEFT, palette.ink, hapticsEnabled, onButtonChange, 40.dp, Modifier.align(Alignment.CenterStart))
        PadGlyphOctagonButton(PadGlyph.RIGHT, PadButton.RIGHT, palette.ink, hapticsEnabled, onButtonChange, 40.dp, Modifier.align(Alignment.CenterEnd))
    }
}

@Composable
private fun FaceButtonCluster(hapticsEnabled: Boolean, onButtonChange: (Int, Boolean) -> Unit) {
    val palette = P
    Box(modifier = Modifier.size(126.dp), contentAlignment = Alignment.Center) {
        PadGlyphOctagonButton(PadGlyph.TRIANGLE, PadButton.TRIANGLE, palette.yellow, hapticsEnabled, onButtonChange, 42.dp, Modifier.align(Alignment.TopCenter))
        PadGlyphOctagonButton(PadGlyph.CROSS, PadButton.CROSS, palette.cyan, hapticsEnabled, onButtonChange, 42.dp, Modifier.align(Alignment.BottomCenter))
        PadGlyphOctagonButton(PadGlyph.SQUARE, PadButton.SQUARE, palette.magenta, hapticsEnabled, onButtonChange, 42.dp, Modifier.align(Alignment.CenterStart))
        PadGlyphOctagonButton(PadGlyph.CIRCLE, PadButton.CIRCLE, palette.primaryBright, hapticsEnabled, onButtonChange, 42.dp, Modifier.align(Alignment.CenterEnd))
    }
}

@Composable
private fun PadGlyphOctagonButton(
    glyph: PadGlyph,
    mask: Int,
    accentColor: Color,
    hapticsEnabled: Boolean,
    onButtonChange: (Int, Boolean) -> Unit,
    size: Dp,
    modifier: Modifier = Modifier
) {
    val palette = P
    val haptics = LocalHapticFeedback.current
    var pressed by remember { mutableStateOf(false) }

    val scale by animateFloatAsState(
        targetValue = if (pressed) 0.90f else 1f,
        animationSpec = MotionTokens.detentSpring(),
        label = "pad_scale"
    )
    val pulseScale by animateFloatAsState(
        targetValue = if (pressed) 1.24f else 0.92f,
        animationSpec = tween(durationMillis = if (pressed) 110 else 180, easing = MotionTokens.EaseOutCrisp),
        label = "pad_ring_scale"
    )
    val pulseAlpha by animateFloatAsState(
        targetValue = if (pressed) 0.42f else 0f,
        animationSpec = tween(durationMillis = if (pressed) 90 else 180),
        label = "pad_ring_alpha"
    )
    val bg by animateColorAsState(
        targetValue = if (pressed) accentColor else Color(0x9E08080D),
        animationSpec = tween(durationMillis = 80),
        label = "pad_bg"
    )
    val fgIdle = if (accentColor == palette.ink) palette.ink.copy(alpha = 0.88f) else accentColor
    val fgPressed = if (accentColor == palette.yellow || accentColor == palette.cyan || accentColor == palette.ink) {
        palette.inkDark
    } else palette.onPrimary

    Box(
        modifier = modifier.size(size),
        contentAlignment = Alignment.Center
    ) {
        // Subtle expanding halo pulse on press
        if (pulseAlpha > 0.01f) {
            Box(
                modifier = Modifier
                    .fillMaxSize()
                    .graphicsLayer {
                        scaleX = pulseScale
                        scaleY = pulseScale
                        alpha = pulseAlpha
                    }
                    .border(1.5.dp, accentColor, PadOctagon)
            )
        }
        Box(
            modifier = Modifier
                .fillMaxSize()
                .graphicsLayer {
                    scaleX = scale
                    scaleY = scale
                }
                .clip(PadOctagon)
                .background(bg)
                .border(
                    width = if (pressed) 1.6.dp else 1.dp,
                    color = if (pressed) palette.ink.copy(alpha = 0.9f) else accentColor.copy(alpha = 0.56f),
                    shape = PadOctagon
                )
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
            val fg = if (pressed) fgPressed else fgIdle
            Canvas(modifier = Modifier.size(size * 0.42f)) {
                val w = this.size.width
                val h = this.size.height
                val cx = w * 0.5f
                val cy = h * 0.5f
                val sw = 1.9.dp.toPx()
                val stroke = Stroke(width = sw, cap = StrokeCap.Round, join = StrokeJoin.Round)
                when (glyph) {
                    PadGlyph.TRIANGLE -> {
                        val p = Path().apply {
                            moveTo(cx, h * 0.10f)
                            lineTo(w * 0.90f, h * 0.88f)
                            lineTo(w * 0.10f, h * 0.88f)
                            close()
                        }
                        drawPath(p, color = fg, style = stroke)
                    }
                    PadGlyph.CIRCLE -> {
                        drawCircle(color = fg, radius = minOf(w, h) * 0.39f, center = Offset(cx, cy), style = stroke)
                    }
                    PadGlyph.CROSS -> {
                        val pad = w * 0.16f
                        drawLine(fg, Offset(pad, pad), Offset(w - pad, h - pad), sw, StrokeCap.Round)
                        drawLine(fg, Offset(w - pad, pad), Offset(pad, h - pad), sw, StrokeCap.Round)
                    }
                    PadGlyph.SQUARE -> {
                        val pad = w * 0.16f
                        drawRect(fg, topLeft = Offset(pad, pad), size = Size(w - pad * 2, h - pad * 2), style = stroke)
                    }
                    PadGlyph.UP -> {
                        val p = Path().apply {
                            moveTo(cx, h * 0.18f); lineTo(w * 0.84f, h * 0.78f); lineTo(w * 0.16f, h * 0.78f); close()
                        }
                        drawPath(p, color = fg)
                    }
                    PadGlyph.DOWN -> {
                        val p = Path().apply {
                            moveTo(cx, h * 0.82f); lineTo(w * 0.84f, h * 0.22f); lineTo(w * 0.16f, h * 0.22f); close()
                        }
                        drawPath(p, color = fg)
                    }
                    PadGlyph.LEFT -> {
                        val p = Path().apply {
                            moveTo(w * 0.18f, cy); lineTo(w * 0.78f, h * 0.16f); lineTo(w * 0.78f, h * 0.84f); close()
                        }
                        drawPath(p, color = fg)
                    }
                    PadGlyph.RIGHT -> {
                        val p = Path().apply {
                            moveTo(w * 0.82f, cy); lineTo(w * 0.22f, h * 0.16f); lineTo(w * 0.22f, h * 0.84f); close()
                        }
                        drawPath(p, color = fg)
                    }
                }
            }
        }
    }
}

@Composable
private fun PadSlantButton(
    label: String,
    mask: Int,
    accentColor: Color,
    hapticsEnabled: Boolean,
    onButtonChange: (Int, Boolean) -> Unit,
    width: Dp = 54.dp,
    height: Dp = 26.dp
) {
    val palette = P
    val haptics = LocalHapticFeedback.current
    var pressed by remember { mutableStateOf(false) }
    val shape = remember { SlantRectShape(3.5.dp) }
    val scale by animateFloatAsState(
        targetValue = if (pressed) 0.93f else 1f,
        animationSpec = MotionTokens.detentSpring(),
        label = "pad_sl_scale"
    )
    val bg by animateColorAsState(
        targetValue = if (pressed) accentColor else Color(0xA608080D),
        animationSpec = tween(durationMillis = 80),
        label = "pad_sl_bg"
    )
    val pressedFg = if (accentColor == palette.yellow || accentColor == palette.cyan || accentColor == palette.ink) {
        palette.inkDark
    } else palette.onPrimary

    Box(
        modifier = Modifier
            .width(width)
            .height(height)
            .graphicsLayer {
                scaleX = scale
                scaleY = scale
            }
            .clip(shape)
            .background(bg)
            .border(1.dp, if (pressed) palette.ink else accentColor.copy(alpha = 0.62f), shape)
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
            color = if (pressed) pressedFg else palette.ink.copy(alpha = 0.92f),
            fontSize = 9.5.sp,
            letterSpacing = 0.9.sp,
            fontWeight = FontWeight.Black
        )
    }
}

@Composable
private fun AnalogStickPad(
    label: String,
    accentColor: Color,
    size: Dp,
    onStickChange: (Int, Int) -> Unit
) {
    val palette = P
    var knob by remember { mutableStateOf(Offset.Zero) }
    var active by remember { mutableStateOf(false) }

    val borderCol by animateColorAsState(
        targetValue = if (active) accentColor else palette.ink.copy(alpha = 0.34f),
        animationSpec = tween(100),
        label = "stick_bdr"
    )
    val capRadiusScale by animateFloatAsState(
        targetValue = if (active) 1.08f else 1f,
        animationSpec = MotionTokens.detentSpring(),
        label = "stick_cap"
    )

    Box(
        modifier = Modifier
            .size(size)
            .clip(PadOctagon)
            .background(Color(0x8808080D))
            .border(
                width = if (active) 1.6.dp else 1.dp,
                color = borderCol,
                shape = PadOctagon
            )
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
            val tickColor = if (active) accentColor.copy(alpha = 0.85f) else palette.ink.copy(alpha = 0.28f)
            // Subtle directional crosshair ticks
            drawLine(tickColor, Offset(center.x, 5f), Offset(center.x, 12f), 1.4f)
            drawLine(tickColor, Offset(center.x, h - 12f), Offset(center.x, h - 5f), 1.4f)
            drawLine(tickColor, Offset(5f, center.y), Offset(12f, center.y), 1.4f)
            drawLine(tickColor, Offset(w - 12f, center.y), Offset(w - 5f, center.y), 1.4f)
            // Restrained circular travel ring
            drawCircle(
                color = tickColor.copy(alpha = if (active) 0.45f else 0.24f),
                radius = this.size.minDimension * 0.31f,
                center = center,
                style = Stroke(width = 1f)
            )

            // Thumb cap with subtle halo when active
            val capR = this.size.minDimension * 0.21f * capRadiusScale
            val capPos = center + knob
            if (active) {
                drawCircle(color = accentColor.copy(alpha = 0.24f), radius = capR * 1.32f, center = capPos)
            }
            drawCircle(
                color = if (active) accentColor else palette.surfaceElevated.copy(alpha = 0.92f),
                radius = capR,
                center = capPos
            )
            drawCircle(
                color = if (active) palette.ink else accentColor.copy(alpha = 0.65f),
                radius = capR,
                center = capPos,
                style = Stroke(width = 1.6f)
            )
        }
        Text(
            text = label,
            style = MonoTabularStyle,
            color = if (active) palette.inkDark else palette.ink.copy(alpha = 0.65f),
            fontSize = 8.sp,
            fontWeight = FontWeight.Black
        )
    }
}
