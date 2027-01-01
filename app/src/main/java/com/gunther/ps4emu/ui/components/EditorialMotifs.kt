package com.gunther.ps4emu.ui.components

import androidx.compose.animation.animateColorAsState
import androidx.compose.animation.core.Animatable
import androidx.compose.animation.core.FastOutSlowInEasing
import androidx.compose.animation.core.LinearEasing
import androidx.compose.animation.core.RepeatMode
import androidx.compose.animation.core.animateFloat
import androidx.compose.animation.core.infiniteRepeatable
import androidx.compose.animation.core.rememberInfiniteTransition
import androidx.compose.animation.core.tween
import androidx.compose.foundation.Canvas
import androidx.compose.foundation.background
import androidx.compose.foundation.border
import androidx.compose.foundation.clickable
import androidx.compose.foundation.interaction.MutableInteractionSource
import androidx.compose.foundation.interaction.collectIsPressedAsState
import androidx.compose.foundation.layout.*
import androidx.compose.material3.Text
import androidx.compose.runtime.Composable
import androidx.compose.runtime.LaunchedEffect
import androidx.compose.runtime.getValue
import androidx.compose.runtime.remember
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.draw.clip
import androidx.compose.ui.geometry.Offset
import androidx.compose.ui.graphics.Color
import androidx.compose.ui.graphics.Path
import androidx.compose.ui.graphics.StrokeCap
import androidx.compose.ui.graphics.drawscope.Stroke
import androidx.compose.ui.graphics.graphicsLayer
import androidx.compose.ui.text.font.FontWeight
import androidx.compose.ui.text.style.TextOverflow
import androidx.compose.ui.unit.Dp
import androidx.compose.ui.unit.dp
import androidx.compose.ui.unit.sp
import com.gunther.ps4emu.native.PreloadStatus
import com.gunther.ps4emu.ui.theme.MonoTabularStyle
import com.gunther.ps4emu.ui.theme.MotionTokens
import com.gunther.ps4emu.ui.theme.P
import com.gunther.ps4emu.ui.theme.PersonaActionButton
import com.gunther.ps4emu.ui.theme.PersonaStatBar
import com.gunther.ps4emu.ui.theme.SlantRectShape
import kotlin.math.PI
import kotlin.math.cos
import kotlin.math.sin

/**
 * Restrained editorial diamond-lattice / angled checker-ribbon trim inspired by avant-garde
 * manga fashion headers. Drawn cleanly with crisp alternating geometric diamonds.
 */
@Composable
fun EditorialCheckerRibbon(
    modifier: Modifier = Modifier,
    height: Dp = 5.dp,
    primaryColor: Color = Color.Unspecified,
    accentColor: Color = Color.Unspecified,
    baseColor: Color = Color.Unspecified,
    slantRatio: Float = 0.55f
) {
    val palette = P
    val cA = if (primaryColor == Color.Unspecified) palette.primary else primaryColor
    val cB = if (accentColor == Color.Unspecified) palette.yellow else accentColor
    val bg = if (baseColor == Color.Unspecified) palette.inkDark else baseColor

    Canvas(
        modifier = modifier
            .fillMaxWidth()
            .height(height)
    ) {
        val h = size.height
        val w = size.width
        drawRect(bg)
        val cellW = (h * 2.15f).coerceAtLeast(8f)
        val skew = h * slantRatio
        val path = Path()
        var idx = 0
        var x = -cellW
        while (x < w + cellW) {
            if (idx % 2 == 0) {
                path.reset()
                path.moveTo(x + skew, 0f)
                path.lineTo(x + cellW * 0.56f + skew, 0f)
                path.lineTo(x + cellW * 0.56f, h)
                path.lineTo(x, h)
                path.close()
                val col = when {
                    idx % 8 == 0 -> cB.copy(alpha = 0.92f)
                    idx % 4 == 0 -> cA.copy(alpha = 0.95f)
                    else -> cA.copy(alpha = 0.42f)
                }
                drawPath(path, col)
            } else if (idx % 6 == 3) {
                // Whisper-thin diamond pip in the negative space
                val cx = x + cellW * 0.72f + skew * 0.5f
                val cy = h * 0.5f
                val dr = h * 0.28f
                path.reset()
                path.moveTo(cx, cy - dr)
                path.lineTo(cx + dr * 1.1f, cy)
                path.lineTo(cx, cy + dr)
                path.lineTo(cx - dr * 1.1f, cy)
                path.close()
                drawPath(path, palette.ink.copy(alpha = 0.35f))
            }
            x += cellW * 0.72f
            idx++
        }
        // Razor top & bottom hairlines anchoring the ribbon cleanly
        drawLine(palette.border.copy(alpha = 0.85f), Offset(0f, 0f), Offset(w, 0f), 1f)
        drawLine(palette.border.copy(alpha = 0.85f), Offset(0f, h), Offset(w, h), 1f)
    }
}

private data class GlyphSpec(
    val xFrac: Float,
    val baseYFrac: Float,
    val driftPx: Float,
    val sizeSp: Float,
    val baseRot: Float,
    val phase: Float,
    val useAccent: Boolean,
    val glyph: String
)

private val AmbientGlyphs = listOf(
    GlyphSpec(0.84f, 0.14f, 26f, 20f, -14f, 0.00f, true, "ゴ"),
    GlyphSpec(0.91f, 0.28f, 34f, 14f, 12f, 0.22f, false, "ゴ"),
    GlyphSpec(0.06f, 0.42f, 22f, 16f, -9f, 0.47f, true, "ゴ"),
    GlyphSpec(0.88f, 0.62f, 30f, 18f, 16f, 0.65f, false, "ゴ"),
    GlyphSpec(0.08f, 0.78f, 20f, 13f, -18f, 0.82f, true, "◆"),
    GlyphSpec(0.79f, 0.84f, 24f, 15f, 10f, 0.34f, false, "ゴ")
)

/**
 * Tasteful ambient drifting impulse glyphs ("ゴ" at whisper 0.07–0.13 alpha) that briefly flare
 * crisply when [burstKey] increments (crest tap, theme switch, launch, turbo, or fault).
 * Honors [enabled] cleanly so users can keep screens 100% still for reading logs/code.
 */
@Composable
fun AmbientGlyphDrift(
    modifier: Modifier = Modifier,
    enabled: Boolean = true,
    burstKey: Int = 0,
    burstColor: Color = Color.Unspecified,
    glyphOverride: String? = null
) {
    val palette = P
    val accent = if (burstColor == Color.Unspecified) palette.primaryBright else burstColor
    val burst = remember { Animatable(0f) }

    LaunchedEffect(burstKey) {
        if (burstKey > 0) {
            burst.snapTo(1f)
            burst.animateTo(0f, animationSpec = tween(520, easing = FastOutSlowInEasing))
        }
    }

    if (!enabled && burst.value <= 0.01f) return

    val driftAnim = rememberInfiniteTransition(label = "glyph_drift")
    val phase by driftAnim.animateFloat(
        initialValue = 0f,
        targetValue = 1f,
        animationSpec = infiniteRepeatable(tween(9200, easing = LinearEasing), RepeatMode.Restart),
        label = "glyph_phase"
    )

    BoxWithConstraints(modifier = modifier.fillMaxSize()) {
        val w = constraints.maxWidth.toFloat().coerceAtLeast(1f)
        val h = constraints.maxHeight.toFloat().coerceAtLeast(1f)
        val bVal = burst.value

        AmbientGlyphs.forEachIndexed { idx, spec ->
            val p = (phase + spec.phase) % 1f
            val rise = if (enabled) (p - 0.5f) * spec.driftPx * 2f else 0f
            val sway = if (enabled) sin(p * 2f * PI.toFloat()) * 6f else 0f
            val envelope = if (enabled) sin(p * PI.toFloat()).coerceIn(0f, 1f) else 0f
            val baseAlpha = if (enabled) (0.065f + envelope * 0.065f) else 0f
            val alpha = (baseAlpha + bVal * (if (idx % 2 == 0) 0.42f else 0.28f)).coerceIn(0f, 0.72f)
            if (alpha <= 0.01f) return@forEachIndexed

            val popScale = 1f + bVal * 0.34f
            val col = when {
                bVal > 0.2f && idx % 2 == 0 -> accent
                spec.useAccent -> palette.primaryBright
                else -> palette.yellow
            }

            Text(
                text = glyphOverride ?: spec.glyph,
                color = col,
                fontSize = spec.sizeSp.sp,
                fontWeight = FontWeight.Black,
                modifier = Modifier.graphicsLayer {
                    translationX = w * spec.xFrac + sway - (spec.sizeSp * density * 0.5f)
                    translationY = h * spec.baseYFrac - rise - bVal * 26f * density
                    rotationZ = spec.baseRot + sin(p * 2f * PI.toFloat()) * 4f + bVal * (if (idx % 2 == 0) -6f else 6f)
                    scaleX = popScale
                    scaleY = popScale
                    this.alpha = alpha
                }
            )
        }
    }
}

/**
 * Live diagonal action speed-lines drawn around the viewport perimeter.
 * Flares briefly (~400ms) whenever [triggerKey] increments, or pulses softly when [continuous] is true
 * (e.g. during shader preload or hold-to-turbo `FF▸`).
 */
@Composable
fun DiagonalSpeedLinesOverlay(
    modifier: Modifier = Modifier,
    triggerKey: Int = 0,
    continuous: Boolean = false,
    lineColor: Color = Color.Unspecified,
    secondaryColor: Color = Color.Unspecified,
    enabled: Boolean = true
) {
    val palette = P
    val c1 = if (lineColor == Color.Unspecified) palette.primaryBright else lineColor
    val c2 = if (secondaryColor == Color.Unspecified) palette.yellow else secondaryColor
    val flare = remember { Animatable(0f) }

    LaunchedEffect(triggerKey) {
        if (triggerKey > 0) {
            flare.snapTo(1f)
            flare.animateTo(0f, animationSpec = tween(420, easing = FastOutSlowInEasing))
        }
    }

    val pulse = if (continuous && enabled) {
        val inf = rememberInfiniteTransition(label = "speed_lines")
        inf.animateFloat(
            initialValue = 0f,
            targetValue = 1f,
            animationSpec = infiniteRepeatable(tween(900, easing = LinearEasing), RepeatMode.Restart),
            label = "sl_phase"
        ).value
    } else 0f

    val intensity = maxOf(flare.value, if (continuous && enabled) 0.38f else 0f)
    if (intensity <= 0.01f) return

    Canvas(modifier = modifier.fillMaxSize()) {
        val w = size.width
        val h = size.height
        val cx = w * 0.5f
        val cy = h * 0.5f
        val outerR = maxOf(w, h) * 0.78f
        val lineCount = if (continuous) 18 else 22

        for (i in 0 until lineCount) {
            val jitter = ((i * 73) % 19) / 19f
            val baseAngle = (i.toDouble() / lineCount) * 2.0 * PI + jitter * 0.08
            val travel = if (continuous) ((pulse + jitter) % 1f) * 0.14f else (1f - flare.value) * 0.22f
            val innerFrac = (0.34f + (i % 3) * 0.08f + travel).coerceIn(0.28f, 0.85f)
            val cosA = cos(baseAngle).toFloat()
            val sinA = sin(baseAngle).toFloat()
            val start = Offset(cx + cosA * outerR * innerFrac, cy + sinA * outerR * innerFrac)
            val end = Offset(cx + cosA * outerR, cy + sinA * outerR)
            val strokeCol = when {
                i % 5 == 0 -> c2
                i % 3 == 0 -> palette.ink
                else -> c1
            }
            val alpha = intensity * (if (i % 2 == 0) 0.52f else 0.28f)
            val sw = (if (i % 4 == 0) 2.2f else 1.1f) * density
            drawLine(strokeCol.copy(alpha = alpha), start, end, sw, StrokeCap.Round)
        }
    }
}

/**
 * Sleek live mini system pulse strip on `01 DECK`:
 * renders an animated horizontal micro-waveform, real preload shader counter (`SHD X / PIPE Y`),
 * phase chip, and direct interactive taps to jump to `02 LAB` or trigger shader re-warm.
 */
@Composable
fun SystemPulseStrip(
    preload: PreloadStatus,
    shaderCacheCount: Int,
    pipelineCount: Int,
    ambientMotionEnabled: Boolean,
    onOpenLab: () -> Unit,
    onRewarm: () -> Unit,
    modifier: Modifier = Modifier
) {
    val palette = P
    val inf = rememberInfiniteTransition(label = "pulse_strip")
    val wavePhase by inf.animateFloat(
        initialValue = 0f,
        targetValue = 2f * PI.toFloat(),
        animationSpec = infiniteRepeatable(tween(2400, easing = LinearEasing), RepeatMode.Restart),
        label = "pulse_wave"
    )
    val phaseVal = if (ambientMotionEnabled || preload.running) wavePhase else 0.7f

    val isBusy = preload.running && !preload.done
    val statusAccent by animateColorAsState(
        targetValue = when {
            isBusy -> palette.yellow
            preload.done -> palette.cyan
            else -> palette.magenta
        },
        animationSpec = tween(MotionTokens.FAST_MS),
        label = "pulse_accent"
    )
    val totalShaders = maxOf(shaderCacheCount, preload.shadersCached + preload.shadersCompiled)
    val totalPipes = maxOf(pipelineCount, preload.pipelinesWarmed)
    val statusLabel = when {
        isBusy -> preload.phase.uppercase().take(6)
        preload.done -> "WARM"
        else -> "SYNC"
    }

    val interaction = remember { MutableInteractionSource() }
    val pressed by interaction.collectIsPressedAsState()
    val scale by androidx.compose.animation.core.animateFloatAsState(
        targetValue = if (pressed) 0.985f else 1f,
        animationSpec = MotionTokens.detentSpring(),
        label = "pulse_s"
    )

    Row(
        modifier = modifier
            .fillMaxWidth()
            .graphicsLayer { scaleX = scale; scaleY = scale }
            .background(palette.surface.copy(alpha = 0.95f))
            .border(1.dp, if (isBusy) palette.yellow.copy(alpha = 0.7f) else palette.border)
            .clickable(interactionSource = interaction, indication = null, onClick = onOpenLab)
            .padding(horizontal = 10.dp, vertical = 7.dp),
        verticalAlignment = Alignment.CenterVertically,
        horizontalArrangement = Arrangement.spacedBy(8.dp)
    ) {
        // Phase status chip
        Box(
            modifier = Modifier
                .clip(SlantRectShape(2.5.dp))
                .background(statusAccent)
                .padding(horizontal = 6.dp, vertical = 2.dp)
        ) {
            Text(
                text = statusLabel,
                style = MonoTabularStyle,
                color = palette.onAccent(statusAccent),
                fontSize = 7.2.sp,
                fontWeight = FontWeight.Black,
                letterSpacing = 0.6.sp
            )
        }

        // Animated horizontal micro-waveform
        Canvas(
            modifier = Modifier
                .weight(1f)
                .height(18.dp)
        ) {
            val w = size.width
            val h = size.height
            val midY = h * 0.5f
            drawLine(palette.border.copy(alpha = 0.65f), Offset(0f, midY), Offset(w, midY), 1f)
            val amp = if (isBusy) h * 0.40f else h * 0.28f
            val path = Path()
            val samples = 36
            for (i in 0..samples) {
                val t = i / samples.toFloat()
                val x = t * w
                val env = sin(t * PI.toFloat())
                val osc = sin(t * 14f - phaseVal) * 0.65f + sin(t * 27f + phaseVal * 1.4f) * 0.35f
                val y = midY + osc * amp * env
                if (i == 0) path.moveTo(x, y) else path.lineTo(x, y)
            }
            drawPath(
                path = path,
                color = statusAccent,
                style = Stroke(width = 1.6f * density, cap = StrokeCap.Round)
            )
        }

        // Live shader/pipeline counter
        Column(horizontalAlignment = Alignment.End) {
            Text(
                text = "SHD $totalShaders / PIPE $totalPipes",
                style = MonoTabularStyle,
                color = palette.ink,
                fontSize = 8.sp,
                fontWeight = FontWeight.Bold,
                maxLines = 1
            )
            Text(
                text = if (isBusy) "${(preload.progress * 100f).toInt()}% · LAB ▸" else "LAB ▸",
                style = MonoTabularStyle,
                color = palette.textDim,
                fontSize = 7.sp,
                fontWeight = FontWeight.SemiBold,
                maxLines = 1
            )
        }

        // Compact 1-tap re-warm trigger
        Box(
            modifier = Modifier
                .clip(SlantRectShape(2.5.dp))
                .background(palette.inkDark)
                .border(1.dp, palette.cyan.copy(alpha = 0.55f), SlantRectShape(2.5.dp))
                .clickable(onClick = onRewarm)
                .padding(horizontal = 6.dp, vertical = 4.dp),
            contentAlignment = Alignment.Center
        ) {
            Text(
                text = "↻",
                style = MonoTabularStyle,
                color = palette.cyan,
                fontSize = 9.sp,
                fontWeight = FontWeight.Black
            )
        }
    }
}

/**
 * Live shader preload status card & re-warm button used inside `04 SYS`.
 */
@Composable
fun ShaderPreloadCard(
    preload: PreloadStatus,
    onRewarm: () -> Unit,
    modifier: Modifier = Modifier
) {
    val palette = P
    val isBusy = preload.running && !preload.done
    val phaseCol = when {
        preload.done -> palette.cyan
        isBusy -> palette.yellow
        else -> palette.magenta
    }
    Column(
        modifier = modifier
            .fillMaxWidth()
            .background(palette.inkDark)
            .border(1.dp, if (isBusy) palette.yellow.copy(alpha = 0.7f) else palette.border)
            .padding(10.dp),
        verticalArrangement = Arrangement.spacedBy(7.dp)
    ) {
        Row(
            modifier = Modifier.fillMaxWidth(),
            horizontalArrangement = Arrangement.SpaceBetween,
            verticalAlignment = Alignment.CenterVertically
        ) {
            Row(
                verticalAlignment = Alignment.CenterVertically,
                horizontalArrangement = Arrangement.spacedBy(6.dp)
            ) {
                Box(
                    modifier = Modifier
                        .clip(SlantRectShape(2.5.dp))
                        .background(phaseCol)
                        .padding(horizontal = 6.dp, vertical = 2.dp)
                ) {
                    Text(
                        text = preload.phase.uppercase(),
                        style = MonoTabularStyle,
                        color = palette.onAccent(phaseCol),
                        fontSize = 7.4.sp,
                        fontWeight = FontWeight.Black,
                        letterSpacing = 0.6.sp
                    )
                }
                Text(
                    text = "SHADER PRELOADER",
                    style = MonoTabularStyle,
                    color = palette.ink,
                    fontSize = 8.4.sp,
                    fontWeight = FontWeight.Bold,
                    letterSpacing = 0.8.sp
                )
            }
            Text(
                text = "${preload.elapsedMs} ms",
                style = MonoTabularStyle,
                color = palette.textDim,
                fontSize = 7.8.sp,
                fontWeight = FontWeight.SemiBold
            )
        }

        PersonaStatBar(
            fraction = if (preload.done) 1f else preload.progress,
            fillColor = phaseCol,
            height = 6.dp
        )

        if (preload.detail.isNotBlank()) {
            Text(
                text = preload.detail,
                style = MonoTabularStyle,
                color = palette.textMuted,
                fontSize = 8.sp,
                maxLines = 1,
                overflow = TextOverflow.Ellipsis
            )
        }

        Row(
            modifier = Modifier.fillMaxWidth(),
            horizontalArrangement = Arrangement.spacedBy(6.dp)
        ) {
            PreloadMiniStat("CACHED", preload.shadersCached.toString(), palette.cyan, Modifier.weight(1f))
            PreloadMiniStat("COMPILED", preload.shadersCompiled.toString(), palette.yellow, Modifier.weight(1f))
            PreloadMiniStat("PIPES", preload.pipelinesWarmed.toString(), palette.magenta, Modifier.weight(1f))
        }

        PersonaActionButton(
            label = if (isBusy) "PRELOADING SHADERS..." else "PRELOAD / RE-WARM SHADERS",
            backgroundColor = palette.surfaceElevated,
            contentColor = if (isBusy) palette.yellow else palette.cyan,
            borderColor = (if (isBusy) palette.yellow else palette.cyan).copy(alpha = 0.6f),
            modifier = Modifier.fillMaxWidth(),
            verticalPadding = 8.dp,
            onClick = { if (!isBusy) onRewarm() }
        )
    }
}

@Composable
private fun PreloadMiniStat(
    label: String,
    value: String,
    accent: Color,
    modifier: Modifier = Modifier
) {
    val palette = P
    Column(
        modifier = modifier
            .background(palette.surface)
            .border(1.dp, palette.border)
            .padding(horizontal = 7.dp, vertical = 5.dp)
    ) {
        Text(
            text = label,
            style = MonoTabularStyle,
            color = accent.copy(alpha = 0.85f),
            fontSize = 6.8.sp,
            fontWeight = FontWeight.Bold,
            letterSpacing = 0.7.sp
        )
        Text(
            text = value,
            style = MonoTabularStyle,
            color = palette.ink,
            fontSize = 10.sp,
            fontWeight = FontWeight.Black
        )
    }
}
