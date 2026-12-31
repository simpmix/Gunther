package com.gunther.ps4emu.ui.components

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
import androidx.compose.ui.draw.drawBehind
import androidx.compose.ui.geometry.Offset
import androidx.compose.ui.geometry.Size
import androidx.compose.ui.graphics.Color
import androidx.compose.ui.graphics.Outline
import androidx.compose.ui.graphics.Path
import androidx.compose.ui.graphics.Shape
import androidx.compose.ui.graphics.StrokeCap
import androidx.compose.ui.graphics.StrokeJoin
import androidx.compose.ui.graphics.drawscope.Stroke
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
import com.gunther.ps4emu.ui.theme.P
import com.gunther.ps4emu.ui.theme.SlantRectShape
import kotlin.math.hypot

/**
 * Chamfered octagonal button silhouette evoking Persona comic-sharp hardware controls.
 */
private class OctagonShape(private val cutFraction: Float = 0.28f) : Shape {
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

private val PadOctagon = OctagonShape(0.27f)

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
        // Slanted shoulder triggers, bold scePadSetLightBar strip & hardware gamepad tag
        Row(
            modifier = Modifier
                .fillMaxWidth()
                .align(Alignment.TopCenter)
                .padding(top = 46.dp),
            horizontalArrangement = Arrangement.SpaceBetween,
            verticalAlignment = Alignment.CenterVertically
        ) {
            Row(horizontalArrangement = Arrangement.spacedBy(8.dp)) {
                PadSlantButton("L2", PadButton.L2, palette.primary, hapticsEnabled, onButtonChange, width = 58.dp)
                PadSlantButton("L1", PadButton.L1, palette.cyan, hapticsEnabled, onButtonChange, width = 52.dp)
            }
            Column(horizontalAlignment = Alignment.CenterHorizontally, verticalArrangement = Arrangement.spacedBy(3.dp)) {
                Box(
                    modifier = Modifier
                        .width(84.dp)
                        .height(7.dp)
                        .drawBehind {
                            val s = 4.dp.toPx()
                            val p = Path().apply {
                                moveTo(s + 2f, 2f)
                                lineTo(size.width + 2f, 2f)
                                lineTo(size.width - s + 2f, size.height + 2f)
                                lineTo(2f, size.height + 2f)
                                close()
                            }
                            drawPath(p, palette.inkDark)
                        }
                        .clip(SlantRectShape(4.dp))
                        .background(lightBarColor)
                        .border(1.4.dp, palette.ink, SlantRectShape(4.dp))
                )
                if (connectedGamepads > 0) {
                    Box(
                        modifier = Modifier
                            .clip(SlantRectShape(4.dp))
                            .background(palette.yellow)
                            .border(1.dp, palette.inkDark, SlantRectShape(4.dp))
                            .padding(horizontal = 6.dp, vertical = 1.dp)
                    ) {
                        Text(
                            text = "HW PAD x$connectedGamepads",
                            style = MonoTabularStyle,
                            color = palette.inkDark,
                            fontSize = 7.5.sp,
                            letterSpacing = 0.6.sp,
                            fontWeight = FontWeight.Black
                        )
                    }
                }
            }
            Row(horizontalArrangement = Arrangement.spacedBy(8.dp)) {
                PadSlantButton("R1", PadButton.R1, palette.cyan, hapticsEnabled, onButtonChange, width = 52.dp)
                PadSlantButton("R2", PadButton.R2, palette.primary, hapticsEnabled, onButtonChange, width = 58.dp)
            }
        }

        // Bottom angular Persona DualShock control clusters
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
                AnalogStickPad(label = "L3", accentColor = palette.cyan, size = 90.dp, onStickChange = onLeftStickChange)
            }

            Row(
                horizontalArrangement = Arrangement.spacedBy(8.dp),
                modifier = Modifier.padding(bottom = 8.dp)
            ) {
                PadSlantButton("PAD", PadButton.TOUCHPAD, palette.yellow, hapticsEnabled, onButtonChange, width = 48.dp, height = 25.dp)
                PadSlantButton("OPT", PadButton.OPTIONS, palette.magenta, hapticsEnabled, onButtonChange, width = 48.dp, height = 25.dp)
            }

            Row(
                horizontalArrangement = Arrangement.spacedBy(12.dp),
                verticalAlignment = Alignment.Bottom
            ) {
                AnalogStickPad(label = "R3", accentColor = palette.magenta, size = 90.dp, onStickChange = onRightStickChange)
                FaceButtonCluster(hapticsEnabled, onButtonChange)
            }
        }
    }
}

private enum class PadGlyph { UP, DOWN, LEFT, RIGHT, TRIANGLE, CIRCLE, CROSS, SQUARE }

@Composable
private fun DPadCluster(hapticsEnabled: Boolean, onButtonChange: (Int, Boolean) -> Unit) {
    val palette = P
    Box(modifier = Modifier.size(124.dp), contentAlignment = Alignment.Center) {
        PadGlyphOctagonButton(PadGlyph.UP, PadButton.UP, palette.ink, hapticsEnabled, onButtonChange, 41.dp, Modifier.align(Alignment.TopCenter))
        PadGlyphOctagonButton(PadGlyph.DOWN, PadButton.DOWN, palette.ink, hapticsEnabled, onButtonChange, 41.dp, Modifier.align(Alignment.BottomCenter))
        PadGlyphOctagonButton(PadGlyph.LEFT, PadButton.LEFT, palette.ink, hapticsEnabled, onButtonChange, 41.dp, Modifier.align(Alignment.CenterStart))
        PadGlyphOctagonButton(PadGlyph.RIGHT, PadButton.RIGHT, palette.ink, hapticsEnabled, onButtonChange, 41.dp, Modifier.align(Alignment.CenterEnd))
    }
}

@Composable
private fun FaceButtonCluster(hapticsEnabled: Boolean, onButtonChange: (Int, Boolean) -> Unit) {
    val palette = P
    Box(modifier = Modifier.size(128.dp), contentAlignment = Alignment.Center) {
        PadGlyphOctagonButton(PadGlyph.TRIANGLE, PadButton.TRIANGLE, palette.yellow, hapticsEnabled, onButtonChange, 43.dp, Modifier.align(Alignment.TopCenter))
        PadGlyphOctagonButton(PadGlyph.CROSS, PadButton.CROSS, palette.cyan, hapticsEnabled, onButtonChange, 43.dp, Modifier.align(Alignment.BottomCenter))
        PadGlyphOctagonButton(PadGlyph.SQUARE, PadButton.SQUARE, palette.magenta, hapticsEnabled, onButtonChange, 43.dp, Modifier.align(Alignment.CenterStart))
        PadGlyphOctagonButton(PadGlyph.CIRCLE, PadButton.CIRCLE, palette.primaryBright, hapticsEnabled, onButtonChange, 43.dp, Modifier.align(Alignment.CenterEnd))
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

    val fgIdle = if (accentColor == palette.ink) palette.ink else accentColor
    val fgPressed = if (accentColor == palette.yellow || accentColor == palette.cyan || accentColor == palette.ink) {
        palette.inkDark
    } else palette.onPrimary

    Box(
        modifier = modifier
            .size(size)
            .drawBehind {
                val c = size.toPx() * 0.27f
                val ox = if (pressed) 1.dp.toPx() else 2.5.dp.toPx()
                val oy = if (pressed) 1.dp.toPx() else 2.5.dp.toPx()
                val p = Path().apply {
                    moveTo(c + ox, oy)
                    lineTo(this@drawBehind.size.width - c + ox, oy)
                    lineTo(this@drawBehind.size.width + ox, c + oy)
                    lineTo(this@drawBehind.size.width + ox, this@drawBehind.size.height - c + oy)
                    lineTo(this@drawBehind.size.width - c + ox, this@drawBehind.size.height + oy)
                    lineTo(c + ox, this@drawBehind.size.height + oy)
                    lineTo(ox, this@drawBehind.size.height - c + oy)
                    lineTo(ox, c + oy)
                    close()
                }
                drawPath(p, if (pressed) palette.ink else palette.inkDark.copy(alpha = 0.85f))
            }
            .clip(PadOctagon)
            .background(if (pressed) accentColor else Color(0xCC060608))
            .border(
                width = if (pressed) 2.2.dp else 1.6.dp,
                color = if (pressed) palette.ink else accentColor.copy(alpha = 0.88f),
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
        Canvas(modifier = Modifier.size(size * 0.44f)) {
            val w = this.size.width
            val h = this.size.height
            val cx = w * 0.5f
            val cy = h * 0.5f
            val sw = 2.2.dp.toPx()
            val stroke = Stroke(width = sw, cap = StrokeCap.Square, join = StrokeJoin.Miter)
            when (glyph) {
                PadGlyph.TRIANGLE -> {
                    val p = Path().apply {
                        moveTo(cx, h * 0.08f)
                        lineTo(w * 0.92f, h * 0.90f)
                        lineTo(w * 0.08f, h * 0.90f)
                        close()
                    }
                    drawPath(p, color = fg, style = stroke)
                }
                PadGlyph.CIRCLE -> {
                    drawCircle(color = fg, radius = minOf(w, h) * 0.40f, center = Offset(cx, cy), style = stroke)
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
                        moveTo(cx, h * 0.16f); lineTo(w * 0.86f, h * 0.80f); lineTo(w * 0.14f, h * 0.80f); close()
                    }
                    drawPath(p, color = fg)
                }
                PadGlyph.DOWN -> {
                    val p = Path().apply {
                        moveTo(cx, h * 0.84f); lineTo(w * 0.86f, h * 0.20f); lineTo(w * 0.14f, h * 0.20f); close()
                    }
                    drawPath(p, color = fg)
                }
                PadGlyph.LEFT -> {
                    val p = Path().apply {
                        moveTo(w * 0.16f, cy); lineTo(w * 0.80f, h * 0.14f); lineTo(w * 0.80f, h * 0.86f); close()
                    }
                    drawPath(p, color = fg)
                }
                PadGlyph.RIGHT -> {
                    val p = Path().apply {
                        moveTo(w * 0.84f, cy); lineTo(w * 0.20f, h * 0.14f); lineTo(w * 0.20f, h * 0.86f); close()
                    }
                    drawPath(p, color = fg)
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
    width: Dp = 56.dp,
    height: Dp = 28.dp
) {
    val palette = P
    val haptics = LocalHapticFeedback.current
    var pressed by remember { mutableStateOf(false) }
    val shape = remember { SlantRectShape(6.dp) }
    val pressedFg = if (accentColor == palette.yellow || accentColor == palette.cyan || accentColor == palette.ink) {
        palette.inkDark
    } else palette.onPrimary

    Box(
        modifier = Modifier
            .width(width)
            .height(height)
            .drawBehind {
                val s = 6.dp.toPx().coerceIn(0f, size.width * 0.25f)
                val ox = 2.5.dp.toPx()
                val oy = 2.5.dp.toPx()
                val p = Path().apply {
                    moveTo(s + ox, oy)
                    lineTo(size.width + ox, oy)
                    lineTo(size.width - s + ox, size.height + oy)
                    lineTo(ox, size.height + oy)
                    close()
                }
                drawPath(p, if (pressed) palette.ink else palette.inkDark.copy(alpha = 0.85f))
            }
            .clip(shape)
            .background(if (pressed) accentColor else Color(0xCC060608))
            .border(1.6.dp, if (pressed) palette.ink else accentColor.copy(alpha = 0.9f), shape)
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
            color = if (pressed) pressedFg else palette.ink,
            fontSize = 10.sp,
            letterSpacing = 1.sp,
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

    Box(
        modifier = Modifier
            .size(size)
            .clip(PadOctagon)
            .background(Color(0xA6060608))
            .border(
                width = if (active) 2.2.dp else 1.5.dp,
                color = if (active) accentColor else palette.ink.copy(alpha = 0.55f),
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
            val tickColor = if (active) accentColor else palette.ink.copy(alpha = 0.42f)
            // Sharp directional crosshair ticks
            drawLine(tickColor, Offset(center.x, 4f), Offset(center.x, 14f), 2f)
            drawLine(tickColor, Offset(center.x, h - 14f), Offset(center.x, h - 4f), 2f)
            drawLine(tickColor, Offset(4f, center.y), Offset(14f, center.y), 2f)
            drawLine(tickColor, Offset(w - 14f, center.y), Offset(w - 4f, center.y), 2f)
            // Diamond deadzone reticle
            val dr = this.size.minDimension * 0.30f
            val diamond = Path().apply {
                moveTo(center.x, center.y - dr)
                lineTo(center.x + dr, center.y)
                lineTo(center.x, center.y + dr)
                lineTo(center.x - dr, center.y)
                close()
            }
            drawPath(diamond, tickColor.copy(alpha = 0.4f), style = Stroke(width = 1.2f))

            // Thumb cap with solid offset shadow & accent rim
            val capR = this.size.minDimension * 0.22f
            val capPos = center + knob
            drawCircle(color = palette.inkDark, radius = capR, center = capPos + Offset(2.5f, 2.5f))
            drawCircle(
                color = if (active) accentColor else palette.surfaceElevated,
                radius = capR,
                center = capPos
            )
            drawCircle(
                color = if (active) palette.ink else accentColor.copy(alpha = 0.85f),
                radius = capR,
                center = capPos,
                style = Stroke(width = 2.4f)
            )
        }
        Text(
            text = label,
            style = MonoTabularStyle,
            color = if (active) palette.inkDark else palette.ink.copy(alpha = 0.7f),
            fontSize = 8.5.sp,
            fontWeight = FontWeight.Black
        )
    }
}
