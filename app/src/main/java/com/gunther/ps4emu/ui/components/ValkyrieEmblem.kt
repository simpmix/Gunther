package com.gunther.ps4emu.ui.components

import androidx.compose.animation.core.Animatable
import androidx.compose.animation.core.LinearEasing
import androidx.compose.animation.core.RepeatMode
import androidx.compose.animation.core.Spring
import androidx.compose.animation.core.animateFloat
import androidx.compose.animation.core.infiniteRepeatable
import androidx.compose.animation.core.rememberInfiniteTransition
import androidx.compose.animation.core.spring
import androidx.compose.animation.core.tween
import androidx.compose.foundation.Canvas
import androidx.compose.foundation.clickable
import androidx.compose.foundation.interaction.MutableInteractionSource
import androidx.compose.foundation.layout.size
import androidx.compose.runtime.Composable
import androidx.compose.runtime.getValue
import androidx.compose.runtime.remember
import androidx.compose.runtime.rememberCoroutineScope
import androidx.compose.ui.Modifier
import androidx.compose.ui.geometry.Offset
import androidx.compose.ui.geometry.Size
import androidx.compose.ui.graphics.Color
import androidx.compose.ui.graphics.Path
import androidx.compose.ui.graphics.StrokeCap
import androidx.compose.ui.graphics.drawscope.Stroke
import androidx.compose.ui.graphics.drawscope.rotate
import androidx.compose.ui.unit.Dp
import androidx.compose.ui.unit.dp
import com.gunther.ps4emu.ui.theme.P
import kotlinx.coroutines.launch
import kotlin.math.PI
import kotlin.math.abs
import kotlin.math.cos
import kotlin.math.sin

/**
 * Operational state of the Project Valkyrie geometric emblem.
 */
enum class ValkyrieState {
    IDLE,
    RUNNING,
    PAUSED,
    FAULT,
    SCAN,
    NOMINAL
}

/**
 * Crisp hardware-console status readouts.
 */
object ValkyrieReadouts {
    private val idleLines = listOf(
        "VALKYRIE CORE // LOCKED & READY",
        "A64 JIT + VULKAN PIPE ARMED",
        "MOUNT /APP0 OR FIRE ELF64",
        "ORBIS ARENA // ALL SYSTEMS HOT"
    )
    private val faultLines = listOf(
        "EXECUTION HALTED // INSPECT RIP",
        "SNAPSHOT REWIND AVAILABLE",
        "FAULT TRAPPED SAFELY"
    )
    private val nominalLines = listOf(
        "NOMINAL // ZERO FAULTS DETECTED",
        "FRAME PACING WITHIN BUDGET",
        "CLEAN RUNTIME TELEMETRY"
    )

    fun pick(state: ValkyrieState, seed: Int): String = when (state) {
        ValkyrieState.FAULT -> faultLines[abs(seed) % faultLines.size]
        ValkyrieState.NOMINAL -> nominalLines[abs(seed) % nominalLines.size]
        ValkyrieState.SCAN -> "AWAITING BINARY OR /APP0 INPUT"
        ValkyrieState.PAUSED -> "PIPELINE SUSPENDED // STEP READY"
        ValkyrieState.RUNNING -> "EXECUTION ACTIVE"
        ValkyrieState.IDLE -> idleLines[abs(seed) % idleLines.size]
    }
}

/**
 * Sleek geometric optical/silicon-die Valkyrie emblem reimagined with high-contrast
 * Persona comic/cutout flair: hard offset drop shadow, jagged starburst tick corona,
 * theme-reactive dual-tone chamfered die, bold V-prism core, and cyan/magenta/yellow telemetry bars.
 */
@Composable
fun ValkyrieEmblem(
    state: ValkyrieState = ValkyrieState.IDLE,
    size: Dp = 84.dp,
    modifier: Modifier = Modifier,
    onClick: (() -> Unit)? = null
) {
    val palette = P
    val transition = rememberInfiniteTransition(label = "valkyrie_core")
    val sweep by transition.animateFloat(
        initialValue = 0f,
        targetValue = 360f,
        animationSpec = infiniteRepeatable(
            animation = tween(
                durationMillis = when (state) {
                    ValkyrieState.RUNNING -> 2400
                    ValkyrieState.SCAN -> 3000
                    ValkyrieState.FAULT -> 1000
                    else -> 11000
                },
                easing = LinearEasing
            )
        ),
        label = "vk_sweep"
    )
    val pulse by transition.animateFloat(
        initialValue = 0f,
        targetValue = 1f,
        animationSpec = infiniteRepeatable(
            animation = tween(durationMillis = if (state == ValkyrieState.RUNNING) 680 else 1500, easing = LinearEasing),
            repeatMode = RepeatMode.Reverse
        ),
        label = "vk_pulse"
    )

    val ping = remember { Animatable(0f) }
    val scope = rememberCoroutineScope()
    val interaction = remember { MutableInteractionSource() }

    val clickModifier = if (onClick != null) {
        modifier
            .size(size)
            .clickable(interactionSource = interaction, indication = null) {
                scope.launch {
                    ping.snapTo(1f)
                    ping.animateTo(0f, animationSpec = spring(dampingRatio = 0.58f, stiffness = Spring.StiffnessMedium))
                }
                onClick()
            }
    } else {
        modifier.size(size)
    }

    Canvas(modifier = clickModifier) {
        val w = this.size.width
        val h = this.size.height
        val cx = w * 0.5f
        val cy = h * 0.5f
        val r = minOf(w, h) * 0.45f
        val strokeThin = maxOf(1.1f, r * 0.036f)
        val strokeBold = maxOf(1.8f, r * 0.068f)

        val primary = if (state == ValkyrieState.FAULT) palette.danger else palette.primary
        val ink = palette.ink
        val dark = palette.inkDark
        val barColors = listOf(palette.cyan, palette.yellow, palette.magenta)

        // Tap calibration starburst flash
        val pVal = ping.value
        if (pVal > 0.01f) {
            val expand = 1f + (1f - pVal) * 0.16f
            val flashPath = buildStarPath(cx, cy, r * expand, r * expand * 0.78f, 12)
            drawPath(flashPath, palette.yellow.copy(alpha = pVal * 0.85f), style = Stroke(strokeBold))
        }

        // Solid offset comic shadow starburst behind emblem
        val starAngle = when (state) {
            ValkyrieState.RUNNING, ValkyrieState.SCAN -> sweep * 0.18f
            ValkyrieState.FAULT -> -sweep * 0.25f
            ValkyrieState.PAUSED -> 0f
            else -> sweep * 0.05f
        }
        val off = maxOf(2f, r * 0.085f)
        rotate(degrees = starAngle, pivot = Offset(cx, cy)) {
            drawPath(buildStarPath(cx + off, cy + off, r * 0.98f, r * 0.77f, 12), primary)
            val crown = buildStarPath(cx, cy, r * 0.98f, r * 0.77f, 12)
            drawPath(crown, dark)
            drawPath(crown, ink, style = Stroke(strokeThin * 1.45f))
        }

        // Rotating high-contrast slash arcs around the die
        if (state != ValkyrieState.PAUSED) {
            rotate(degrees = if (state == ValkyrieState.FAULT) -sweep else sweep, pivot = Offset(cx, cy)) {
                val arcR = r * 0.72f
                drawArc(
                    color = primary,
                    startAngle = -10f,
                    sweepAngle = if (state == ValkyrieState.FAULT) 72f else 96f,
                    useCenter = false,
                    topLeft = Offset(cx - arcR, cy - arcR),
                    size = Size(arcR * 2f, arcR * 2f),
                    style = Stroke(width = strokeBold, cap = StrokeCap.Square)
                )
                drawArc(
                    color = palette.cyan,
                    startAngle = 175f,
                    sweepAngle = 56f,
                    useCenter = false,
                    topLeft = Offset(cx - arcR, cy - arcR),
                    size = Size(arcR * 2f, arcR * 2f),
                    style = Stroke(width = strokeThin * 1.5f, cap = StrokeCap.Square)
                )
            }
        }

        // Chamfered octagonal silicon-die inner frame with hard offset accent shadow
        val d = r * 0.56f
        val cut = d * 0.34f
        fun diePathAt(ox: Float, oy: Float) = Path().apply {
            val mx = cx + ox
            val my = cy + oy
            moveTo(mx - d + cut, my - d)
            lineTo(mx + d - cut, my - d)
            lineTo(mx + d, my - d + cut)
            lineTo(mx + d, my + d - cut)
            lineTo(mx + d - cut, my + d)
            lineTo(mx - d + cut, my + d)
            lineTo(mx - d, my + d - cut)
            lineTo(mx - d, my - d + cut)
            close()
        }

        drawPath(diePathAt(off * 0.65f, off * 0.65f), primary)
        val diePath = diePathAt(0f, 0f)
        if (state == ValkyrieState.FAULT) {
            drawPath(diePath, palette.danger)
            drawPath(diePath, ink, style = Stroke(strokeBold * 0.9f))
        } else {
            drawPath(diePath, dark)
            drawPath(diePath, ink, style = Stroke(strokeBold * 0.85f))
            // Corner diagonal color glints (Cyan TL, Yellow BR)
            val gl = d * 0.36f
            val tlGlint = Path().apply {
                moveTo(cx - d + cut * 0.25f, cy - d + cut * 0.95f)
                lineTo(cx - d + cut * 0.95f, cy - d + cut * 0.25f)
                lineTo(cx - d + cut * 0.95f + gl * 0.45f, cy - d + cut * 0.25f)
                lineTo(cx - d + cut * 0.25f, cy - d + cut * 0.95f + gl * 0.45f)
                close()
            }
            val brGlint = Path().apply {
                moveTo(cx + d - cut * 0.25f, cy + d - cut * 0.95f)
                lineTo(cx + d - cut * 0.95f, cy + d - cut * 0.25f)
                lineTo(cx + d - cut * 0.95f - gl * 0.45f, cy + d - cut * 0.25f)
                lineTo(cx + d - cut * 0.25f, cy + d - cut * 0.95f - gl * 0.45f)
                close()
            }
            drawPath(tlGlint, palette.cyan)
            drawPath(brGlint, palette.yellow)
        }

        // Precision comic-inked V-Prism core glyph or fault X
        if (state == ValkyrieState.FAULT) {
            val s = d * 0.42f
            drawLine(dark, Offset(cx - s + off * 0.4f, cy - s + off * 0.4f), Offset(cx + s + off * 0.4f, cy + s + off * 0.4f), strokeBold * 1.6f, StrokeCap.Square)
            drawLine(dark, Offset(cx + s + off * 0.4f, cy - s + off * 0.4f), Offset(cx - s + off * 0.4f, cy + s + off * 0.4f), strokeBold * 1.6f, StrokeCap.Square)
            drawLine(ink, Offset(cx - s, cy - s), Offset(cx + s, cy + s), strokeBold * 1.45f, StrokeCap.Square)
            drawLine(ink, Offset(cx + s, cy - s), Offset(cx - s, cy + s), strokeBold * 1.45f, StrokeCap.Square)
        } else {
            val vw = d * 0.58f
            val vh = d * 0.46f
            fun vPathAt(ox: Float, oy: Float) = Path().apply {
                val mx = cx + ox
                val my = cy + oy
                moveTo(mx - vw, my - vh * 0.72f)
                lineTo(mx, my + vh * 0.96f)
                lineTo(mx + vw, my - vh * 0.72f)
                lineTo(mx + vw * 0.54f, my - vh * 0.72f)
                lineTo(mx, my + vh * 0.26f)
                lineTo(mx - vw * 0.54f, my - vh * 0.72f)
                close()
            }
            drawPath(vPathAt(off * 0.48f, off * 0.48f), primary)
            drawPath(vPathAt(0f, 0f), ink)

            // Reactive 3-bar vivid telemetry crown inside V (Cyan / Yellow / Magenta)
            val barW = maxOf(1.6f, d * 0.11f)
            val gap = barW * 1.28f
            val baseY = cy - vh * 0.34f
            for (i in 0 until 3) {
                val frac = when (state) {
                    ValkyrieState.RUNNING -> {
                        val phase = (pulse + i * 0.33f) % 1f
                        0.38f + sin(phase * PI.toFloat()).coerceAtLeast(0f) * 0.62f
                    }
                    ValkyrieState.SCAN -> if (i == ((pulse * 3f).toInt() % 3)) 1f else 0.36f
                    ValkyrieState.PAUSED -> 0.28f
                    ValkyrieState.NOMINAL -> 0.92f
                    else -> 0.44f + 0.44f * if (i == 1) 1f else pulse
                }
                val bh = maxOf(1.6f, d * 0.34f * frac)
                val bx = cx + (i - 1) * gap - barW * 0.5f
                drawRect(
                    color = barColors[i],
                    topLeft = Offset(bx, baseY - bh * 0.5f),
                    size = Size(barW, bh)
                )
            }
        }
    }
}

private fun buildStarPath(
    cx: Float,
    cy: Float,
    rOuter: Float,
    rInner: Float,
    points: Int
): Path {
    val total = points * 2
    return Path().apply {
        for (i in 0 until total) {
            val a = -PI / 2.0 + i * 2.0 * PI / total
            val rr = if (i % 2 == 0) rOuter else rInner
            val x = cx + cos(a).toFloat() * rr
            val y = cy + sin(a).toFloat() * rr
            if (i == 0) moveTo(x, y) else lineTo(x, y)
        }
        close()
    }
}
