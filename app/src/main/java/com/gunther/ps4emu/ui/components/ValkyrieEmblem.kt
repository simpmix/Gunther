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
import kotlinx.coroutines.launch
import kotlin.math.PI
import kotlin.math.abs
import kotlin.math.cos
import kotlin.math.sin

/**
 * Operational state of the Project Valkyrie monochrome hardware emblem.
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
 * Crisp hardware-console status readouts (replaces legacy mascot quips).
 */
object ValkyrieReadouts {
    private val idleLines = listOf(
        "VALKYRIE CORE // STANDBY",
        "JIT + VULKAN PIPELINE READY",
        "MOUNT /APP0 OR BOOT ELF64",
        "ORBIS ARENA // ONLINE"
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
 * Precision-machined monochrome optical/silicon-die emblem for Gunther Project Valkyrie.
 * Zero cute mascot art: concentric radial ticks, chamfered die frame, inverted V-prism core,
 * and state-reactive live telemetry bars. Tap to emit a calibration ping ring.
 */
@Composable
fun ValkyrieEmblem(
    state: ValkyrieState = ValkyrieState.IDLE,
    size: Dp = 84.dp,
    modifier: Modifier = Modifier,
    onClick: (() -> Unit)? = null
) {
    val transition = rememberInfiniteTransition(label = "valkyrie_core")
    val sweep by transition.animateFloat(
        initialValue = 0f,
        targetValue = 360f,
        animationSpec = infiniteRepeatable(
            animation = tween(
                durationMillis = when (state) {
                    ValkyrieState.RUNNING -> 2800
                    ValkyrieState.SCAN -> 3400
                    ValkyrieState.FAULT -> 1200
                    else -> 12000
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
            animation = tween(durationMillis = if (state == ValkyrieState.RUNNING) 750 else 1600, easing = LinearEasing),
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
                    ping.animateTo(0f, animationSpec = spring(dampingRatio = 0.65f, stiffness = Spring.StiffnessMediumLow))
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
        val r = minOf(w, h) * 0.46f
        val strokeThin = maxOf(1f, r * 0.032f)
        val strokeBold = maxOf(1.4f, r * 0.055f)

        val white = Color.White
        val dim = Color.White.copy(alpha = 0.24f)
        val mid = Color.White.copy(alpha = 0.55f)

        // Subtle tap calibration ring
        val pVal = ping.value
        if (pVal > 0.01f) {
            val expand = 1f + (1f - pVal) * 0.14f
            drawCircle(
                color = white.copy(alpha = pVal * 0.7f),
                radius = r * expand,
                center = Offset(cx, cy),
                style = Stroke(strokeThin * 1.4f)
            )
        }

        // Outer static hairline ring
        drawCircle(color = dim, radius = r, center = Offset(cx, cy), style = Stroke(strokeThin))

        // 12 precision radial calibration ticks
        val tickAngleOffset = when (state) {
            ValkyrieState.RUNNING, ValkyrieState.SCAN -> sweep * 0.25f
            ValkyrieState.PAUSED -> 0f
            else -> sweep * 0.08f
        }
        rotate(degrees = tickAngleOffset, pivot = Offset(cx, cy)) {
            for (i in 0 until 12) {
                val a = (i * 30.0) * PI / 180.0
                val major = (i % 3 == 0)
                val inner = r * if (major) 0.80f else 0.87f
                val outer = r * 0.98f
                drawLine(
                    color = if (major) white else mid,
                    start = Offset(cx + cos(a).toFloat() * inner, cy + sin(a).toFloat() * inner),
                    end = Offset(cx + cos(a).toFloat() * outer, cy + sin(a).toFloat() * outer),
                    strokeWidth = if (major) strokeBold else strokeThin,
                    cap = StrokeCap.Square
                )
            }
        }

        // Rotating optical arc segment (scanner / active rotor)
        if (state != ValkyrieState.PAUSED) {
            rotate(degrees = if (state == ValkyrieState.FAULT) -sweep else sweep, pivot = Offset(cx, cy)) {
                val arcR = r * 0.73f
                drawArc(
                    color = if (state == ValkyrieState.FAULT) white else white.copy(alpha = 0.88f),
                    startAngle = 0f,
                    sweepAngle = if (state == ValkyrieState.FAULT) 62f else 84f,
                    useCenter = false,
                    topLeft = Offset(cx - arcR, cy - arcR),
                    size = Size(arcR * 2f, arcR * 2f),
                    style = Stroke(width = strokeBold, cap = StrokeCap.Square)
                )
                drawArc(
                    color = dim,
                    startAngle = 180f,
                    sweepAngle = 70f,
                    useCenter = false,
                    topLeft = Offset(cx - arcR, cy - arcR),
                    size = Size(arcR * 2f, arcR * 2f),
                    style = Stroke(width = strokeThin, cap = StrokeCap.Square)
                )
            }
        }

        // Chamfered octagonal silicon-die inner frame
        val d = r * 0.56f
        val cut = d * 0.34f
        val diePath = Path().apply {
            moveTo(cx - d + cut, cy - d)
            lineTo(cx + d - cut, cy - d)
            lineTo(cx + d, cy - d + cut)
            lineTo(cx + d, cy + d - cut)
            lineTo(cx + d - cut, cy + d)
            lineTo(cx - d + cut, cy + d)
            lineTo(cx - d, cy + d - cut)
            lineTo(cx - d, cy - d + cut)
            close()
        }
        if (state == ValkyrieState.FAULT) {
            // Solid inverted die block signals fault cleanly in monochrome
            drawPath(diePath, white)
        } else {
            drawPath(diePath, Color(0xFF0A0A0D))
            drawPath(diePath, white, style = Stroke(strokeBold * 0.9f))
        }

        // Precision geometric V-Prism core glyph or fault cross
        if (state == ValkyrieState.FAULT) {
            val s = d * 0.44f
            drawLine(Color.Black, Offset(cx - s, cy - s), Offset(cx + s, cy + s), strokeBold * 1.45f, StrokeCap.Square)
            drawLine(Color.Black, Offset(cx + s, cy - s), Offset(cx - s, cy + s), strokeBold * 1.45f, StrokeCap.Square)
        } else {
            val vw = d * 0.56f
            val vh = d * 0.44f
            val vPath = Path().apply {
                moveTo(cx - vw, cy - vh * 0.72f)
                lineTo(cx, cy + vh * 0.96f)
                lineTo(cx + vw, cy - vh * 0.72f)
                lineTo(cx + vw * 0.56f, cy - vh * 0.72f)
                lineTo(cx, cy + vh * 0.28f)
                lineTo(cx - vw * 0.56f, cy - vh * 0.72f)
                close()
            }
            drawPath(vPath, white)

            // Reactive micro-telemetry bar inside V crown
            val barCount = 3
            val barW = maxOf(1.2f, d * 0.085f)
            val gap = barW * 1.35f
            val baseY = cy - vh * 0.36f
            for (i in 0 until barCount) {
                val frac = when (state) {
                    ValkyrieState.RUNNING -> {
                        val phase = (pulse + i * 0.37f) % 1f
                        0.32f + sin(phase * PI.toFloat()).coerceAtLeast(0f) * 0.68f
                    }
                    ValkyrieState.SCAN -> if (i == ((pulse * 3f).toInt() % 3)) 0.95f else 0.3f
                    ValkyrieState.PAUSED -> 0.22f
                    ValkyrieState.NOMINAL -> 0.85f
                    else -> 0.35f + 0.30f * if (i == 1) 1f else pulse
                }
                val bh = maxOf(1.2f, d * 0.30f * frac)
                val bx = cx + (i - 1) * gap - barW * 0.5f
                drawRect(
                    color = white,
                    topLeft = Offset(bx, baseY - bh * 0.5f),
                    size = Size(barW, bh)
                )
            }
        }
    }
}
