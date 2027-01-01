package com.gunther.ps4emu.ui.theme

import androidx.compose.animation.animateColorAsState
import androidx.compose.animation.core.CubicBezierEasing
import androidx.compose.animation.core.Spring
import androidx.compose.animation.core.animateDpAsState
import androidx.compose.animation.core.animateFloatAsState
import androidx.compose.animation.core.spring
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
import androidx.compose.runtime.getValue
import androidx.compose.runtime.remember
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.draw.clip
import androidx.compose.ui.draw.drawBehind
import androidx.compose.ui.draw.rotate
import androidx.compose.ui.geometry.Offset
import androidx.compose.ui.geometry.Size
import androidx.compose.ui.graphics.Brush
import androidx.compose.ui.graphics.Color
import androidx.compose.ui.graphics.Outline
import androidx.compose.ui.graphics.Path
import androidx.compose.ui.graphics.Shape
import androidx.compose.ui.graphics.drawscope.Stroke
import androidx.compose.ui.graphics.graphicsLayer
import androidx.compose.ui.text.font.FontWeight
import androidx.compose.ui.text.style.TextOverflow
import androidx.compose.ui.unit.Density
import androidx.compose.ui.unit.Dp
import androidx.compose.ui.unit.LayoutDirection
import androidx.compose.ui.unit.TextUnit
import androidx.compose.ui.unit.dp
import androidx.compose.ui.unit.sp
import kotlin.math.PI
import kotlin.math.cos
import kotlin.math.sin

/**
 * Shared motion tokens tuned for snappy 60-120fps tactile feedback without sluggish bounce.
 */
object MotionTokens {
    val EaseOutCrisp = CubicBezierEasing(0.18f, 0.9f, 0.28f, 1.0f)
    val EaseStandard = CubicBezierEasing(0.2f, 0f, 0f, 1f)
    const val FAST_MS = 150
    const val TAB_MS = 210
    const val ENTER_MS = 240
    const val BAR_MS = 240

    fun <T> snappySpring() = spring<T>(
        dampingRatio = 0.78f,
        stiffness = Spring.StiffnessMedium
    )

    fun <T> detentSpring() = spring<T>(
        dampingRatio = 0.72f,
        stiffness = 620f
    )
}

/**
 * Refined subtle parallelogram shape (gentle -2 to -4 deg slant hinting at Persona motion
 * without aggressively skewing readability).
 */
class SlantRectShape(
    private val slantDp: Dp = 3.5.dp,
    private val reverse: Boolean = false
) : Shape {
    override fun createOutline(size: Size, layoutDirection: LayoutDirection, density: Density): Outline {
        val s = with(density) { slantDp.toPx() }.coerceIn(0f, size.width * 0.18f)
        val path = Path().apply {
            if (!reverse) {
                moveTo(s, 0f)
                lineTo(size.width, 0f)
                lineTo(size.width - s, size.height)
                lineTo(0f, size.height)
            } else {
                moveTo(0f, 0f)
                lineTo(size.width - s, 0f)
                lineTo(size.width, size.height)
                lineTo(s, size.height)
            }
            close()
        }
        return Outline.Generic(path)
    }
}

/**
 * Clean chamfered cutout plate for subtle highlight elements.
 */
class CutoutPlateShape(
    private val skewDp: Dp = 3.dp,
    private val notchDp: Dp = 3.dp
) : Shape {
    override fun createOutline(size: Size, layoutDirection: LayoutDirection, density: Density): Outline {
        val s = with(density) { skewDp.toPx() }.coerceIn(0f, size.width * 0.12f)
        val n = with(density) { notchDp.toPx() }.coerceIn(0f, minOf(size.width, size.height) * 0.16f)
        val path = Path().apply {
            moveTo(s, 0f)
            lineTo(size.width - n * 0.35f, n * 0.25f)
            lineTo(size.width, n * 0.9f)
            lineTo(size.width - s, size.height)
            lineTo(n * 0.35f, size.height - n * 0.2f)
            lineTo(0f, size.height - n)
            close()
        }
        return Outline.Generic(path)
    }
}

/**
 * Spiky starburst polygon reserved for high-signal live/alert pills.
 */
class StarburstShape(
    private val points: Int = 10,
    private val innerRatio: Float = 0.80f
) : Shape {
    override fun createOutline(size: Size, layoutDirection: LayoutDirection, density: Density): Outline {
        val cx = size.width * 0.5f
        val cy = size.height * 0.5f
        val rxOuter = size.width * 0.5f
        val ryOuter = size.height * 0.5f
        val total = points * 2
        val path = Path().apply {
            for (i in 0 until total) {
                val angle = -PI / 2.0 + (i * 2.0 * PI / total)
                val ratio = if (i % 2 == 0) 1f else innerRatio
                val x = cx + cos(angle).toFloat() * rxOuter * ratio
                val y = cy + sin(angle).toFloat() * ryOuter * ratio
                if (i == 0) moveTo(x, y) else lineTo(x, y)
            }
            close()
        }
        return Outline.Generic(path)
    }
}

/**
 * Quiet, editorial Persona background canvas:
 * Matte obsidian ink base with one restrained corner diagonal graphic accent and whisper-light
 * halftone texture so cards and typography breathe effortlessly.
 */
@Composable
fun PersonaBackdrop(modifier: Modifier = Modifier) {
    val palette = P
    Canvas(modifier = modifier.fillMaxSize()) {
        val w = size.width
        val h = size.height

        drawRect(palette.bg)

        // Subtle atmospheric corner vignette
        drawRect(
            brush = Brush.radialGradient(
                colors = listOf(palette.primary.copy(alpha = 0.055f), Color.Transparent),
                center = Offset(w * 0.92f, h * 0.06f),
                radius = maxOf(w, h) * 0.62f
            )
        )

        when (palette.preset) {
            PersonaThemePreset.PHANTOM -> {
                // Single refined diagonal corner wedge
                val wedge = Path().apply {
                    moveTo(w * 0.68f, 0f)
                    lineTo(w, 0f)
                    lineTo(w, h * 0.30f)
                    lineTo(w * 0.56f, 0f)
                    close()
                }
                drawPath(wedge, palette.slashSecondary.copy(alpha = 0.72f))

                // Hairline crimson diagonal blade streak
                val streak = Path().apply {
                    moveTo(w * 0.80f, 0f)
                    lineTo(w * 0.825f, 0f)
                    lineTo(w * 0.36f, h * 0.56f)
                    lineTo(w * 0.345f, h * 0.56f)
                    close()
                }
                drawPath(streak, palette.primary.copy(alpha = 0.09f))
            }

            PersonaThemePreset.VELVET -> {
                // Quiet sweeping orbital arc in upper-right corner
                val c = Offset(w * 0.96f, h * 0.14f)
                drawCircle(
                    color = palette.primary.copy(alpha = 0.075f),
                    radius = w * 0.58f,
                    center = c,
                    style = Stroke(width = 18f * density)
                )
                drawCircle(
                    color = palette.cyan.copy(alpha = 0.06f),
                    radius = w * 0.42f,
                    center = c,
                    style = Stroke(width = 1.5f * density)
                )
            }

            PersonaThemePreset.MIDNIGHT -> {
                // Whisper-light slanted TV-stage bands in top-right quadrant
                val sw = w * 0.11f
                val slant = h * 0.14f
                for (i in 0..1) {
                    val x0 = w * (0.64f + i * 0.19f)
                    val p = Path().apply {
                        moveTo(x0, 0f)
                        lineTo(x0 + sw, 0f)
                        lineTo(x0 + sw - slant, h * 0.44f)
                        lineTo(x0 - slant, h * 0.44f)
                        close()
                    }
                    drawPath(p, palette.primary.copy(alpha = if (i == 0) 0.042f else 0.025f))
                }
                drawLine(palette.cyan.copy(alpha = 0.08f), Offset(w * 0.48f, h * 0.24f), Offset(w, h * 0.08f), 1.2f * density)
            }

            PersonaThemePreset.MORIOH -> {
                // Editorial haute-couture tilted diamond lattice framing the upper-right sky
                val dcx = w * 0.88f
                val dcy = h * 0.14f
                for (ring in 1..3) {
                    val rad = w * (0.14f + ring * 0.13f)
                    val diamond = Path().apply {
                        moveTo(dcx, dcy - rad)
                        lineTo(dcx + rad, dcy)
                        lineTo(dcx, dcy + rad)
                        lineTo(dcx - rad, dcy)
                        close()
                    }
                    drawPath(
                        diamond,
                        color = (if (ring == 2) palette.yellow else palette.primary).copy(alpha = if (ring == 1) 0.09f else 0.055f),
                        style = Stroke(width = (if (ring == 1) 2.2f else 1.2f) * density)
                    )
                }
                // Crisp mint diagonal editorial hairline
                drawLine(palette.cyan.copy(alpha = 0.09f), Offset(w * 0.50f, 0f), Offset(w * 0.18f, h * 0.48f), 1.3f * density)
                drawLine(palette.magenta.copy(alpha = 0.07f), Offset(w * 0.54f, 0f), Offset(w * 0.22f, h * 0.48f), 0.9f * density)
            }

            PersonaThemePreset.STARLIGHT -> {
                // Tarot-compass radial star geometry with crisp emerald/magenta razor axes
                val scx = w * 0.90f
                val scy = h * 0.13f
                val rOuter = w * 0.42f
                drawCircle(
                    color = palette.primary.copy(alpha = 0.065f),
                    radius = rOuter,
                    center = Offset(scx, scy),
                    style = Stroke(width = 1.4f * density)
                )
                drawCircle(
                    color = palette.yellow.copy(alpha = 0.06f),
                    radius = rOuter * 0.68f,
                    center = Offset(scx, scy),
                    style = Stroke(width = 1.0f * density)
                )
                val star = Path().apply {
                    for (i in 0 until 8) {
                        val ang = -PI / 2.0 + i * (PI / 4.0)
                        val rad = if (i % 2 == 0) rOuter * 0.94f else rOuter * 0.30f
                        val px = scx + cos(ang).toFloat() * rad
                        val py = scy + sin(ang).toFloat() * rad
                        if (i == 0) moveTo(px, py) else lineTo(px, py)
                    }
                    close()
                }
                drawPath(star, palette.primary.copy(alpha = 0.05f))
                drawPath(star, palette.magenta.copy(alpha = 0.065f), style = Stroke(width = 1f * density))
            }
        }

        // Whisper-light corner halftone dots (zero interference behind main content)
        val step = 18f * density
        var row = 0
        var y = step * 0.5f
        while (y < h * 0.50f) {
            var x = if (row % 2 == 0) step * 0.4f else step * 0.9f
            while (x < w) {
                val diag = (x / w) + (1f - y / (h * 0.50f))
                if (diag > 1.42f) {
                    val t = ((diag - 1.42f) / 0.58f).coerceIn(0f, 1f)
                    drawCircle(
                        color = palette.halftoneColor.copy(alpha = 0.055f * t),
                        radius = (0.75f + 0.7f * t) * density,
                        center = Offset(x, y)
                    )
                }
                x += step
            }
            y += step
            row++
        }
    }
}

/**
 * Sleek minimal rule replacing heavy caution-stripe dividers:
 * short angled accent blade leading into a quiet 1dp hairline.
 */
@Composable
fun PersonaSlashDivider(
    modifier: Modifier = Modifier,
    height: Dp = 2.dp,
    stripeColor: Color = Color.Unspecified,
    baseColor: Color = Color.Unspecified
) {
    val palette = P
    val fg = if (stripeColor == Color.Unspecified) palette.primary else stripeColor
    val rule = if (baseColor == Color.Unspecified || baseColor == palette.inkDark) palette.border else baseColor
    val barH = height.coerceAtMost(3.dp)
    Canvas(
        modifier = modifier
            .fillMaxWidth()
            .height(barH)
    ) {
        val h = size.height
        val w = size.width
        drawRect(color = rule, topLeft = Offset(0f, h * 0.35f), size = Size(w, (h * 0.35f).coerceAtLeast(1f)))
        val bladeW = (w * 0.16f).coerceIn(36f * density, 76f * density)
        val skew = h * 1.4f
        val p = Path().apply {
            moveTo(skew, 0f)
            lineTo(bladeW, 0f)
            lineTo(bladeW - skew, h)
            lineTo(0f, h)
            close()
        }
        drawPath(p, fg)
        // Subtle twin micro-dash right after the blade
        val d0 = bladeW + 5f * density
        val dw = 10f * density
        val d = Path().apply {
            moveTo(d0 + skew, 0f)
            lineTo(d0 + dw, 0f)
            lineTo(d0 + dw - skew, h)
            lineTo(d0, h)
            close()
        }
        drawPath(d, fg.copy(alpha = 0.55f))
    }
}

/**
 * Confident, editorial title plate: crisp upright bold wordmark with a single razor accent bar
 * and subtle Persona slanted accent pip — zero chaotic ransom-letter tilt.
 */
@Composable
fun PersonaTitlePlate(
    text: String,
    modifier: Modifier = Modifier,
    fontSize: TextUnit = 22.sp,
    accentIndex: Int = 1,
    invertedStart: Boolean = true
) {
    val palette = P
    val safeAccent = accentIndex.coerceIn(0, (text.length - 1).coerceAtLeast(0))
    Row(
        modifier = modifier,
        verticalAlignment = Alignment.CenterVertically,
        horizontalArrangement = Arrangement.spacedBy(8.dp)
    ) {
        Box(
            modifier = Modifier
                .width(4.dp)
                .height((fontSize.value * 0.98f).dp)
                .clip(SlantRectShape(1.5.dp))
                .background(palette.primary)
        )
        Row(verticalAlignment = Alignment.Bottom) {
            text.forEachIndexed { idx, ch ->
                val isAccent = idx == safeAccent && text.length > 2
                Text(
                    text = ch.toString(),
                    color = if (isAccent) palette.primaryBright else palette.ink,
                    fontSize = fontSize,
                    fontWeight = FontWeight.Black,
                    letterSpacing = 1.6.sp,
                    lineHeight = fontSize * 1.02f
                )
            }
        }
    }
}

/**
 * Calm matte elevated card with a crisp 1dp hairline rule. Offset shadow is optional and off
 * (0dp) by default so only hero containers receive a restrained accent anchor.
 */
@Composable
fun PersonaPanel(
    modifier: Modifier = Modifier,
    containerColor: Color = Color.Unspecified,
    borderColor: Color = Color.Unspecified,
    shadowColor: Color = Color.Unspecified,
    shadowOffsetX: Dp = 0.dp,
    shadowOffsetY: Dp = 0.dp,
    borderWidth: Dp = 1.dp,
    contentPadding: PaddingValues = PaddingValues(12.dp),
    content: @Composable ColumnScope.() -> Unit
) {
    val palette = P
    val bg = if (containerColor == Color.Unspecified) palette.surface else containerColor
    val bdr = if (borderColor == Color.Unspecified) palette.border else borderColor
    val shd = if (shadowColor == Color.Unspecified) palette.shadowColor else shadowColor
    val useShadow = shadowOffsetX > 0.dp || shadowOffsetY > 0.dp
    Column(
        modifier = modifier
            .then(
                if (useShadow) {
                    Modifier.drawBehind {
                        drawRect(
                            color = shd.copy(alpha = 0.85f),
                            topLeft = Offset(shadowOffsetX.toPx(), shadowOffsetY.toPx()),
                            size = size
                        )
                    }
                } else Modifier
            )
            .background(bg)
            .border(borderWidth, bdr)
            .padding(contentPadding),
        content = content
    )
}

/**
 * Refined section header with compact slanted index pip and crisp uppercase mono label.
 */
@Composable
fun PersonaRibbonHeader(
    index: String,
    title: String,
    accentColor: Color = Color.Unspecified,
    modifier: Modifier = Modifier
) {
    val palette = P
    val accent = if (accentColor == Color.Unspecified) palette.primary else accentColor
    val onAccent = palette.onAccent(accent)
    val pipShape = remember { SlantRectShape(3.dp) }
    Row(
        modifier = modifier.fillMaxWidth(),
        verticalAlignment = Alignment.CenterVertically,
        horizontalArrangement = Arrangement.spacedBy(8.dp)
    ) {
        Box(
            modifier = Modifier
                .clip(pipShape)
                .background(accent)
                .padding(horizontal = 7.dp, vertical = 2.5.dp)
        ) {
            Text(
                text = index,
                style = MonoTabularStyle,
                color = onAccent,
                fontSize = 8.5.sp,
                fontWeight = FontWeight.Black,
                letterSpacing = 0.8.sp
            )
        }
        Text(
            text = title,
            style = MonoTabularStyle,
            color = palette.ink,
            fontSize = 9.5.sp,
            fontWeight = FontWeight.Bold,
            letterSpacing = 1.4.sp,
            maxLines = 1,
            overflow = TextOverflow.Ellipsis,
            modifier = Modifier.weight(1f)
        )
        Box(
            modifier = Modifier
                .width(18.dp)
                .height(1.dp)
                .background(accent.copy(alpha = 0.6f))
        )
    }
}

/**
 * Starburst status callout pill reserved for high-signal live/alert badges.
 */
@Composable
fun StarburstBadge(
    text: String,
    backgroundColor: Color = Color.Unspecified,
    textColor: Color = Color.Unspecified,
    modifier: Modifier = Modifier,
    rotationDeg: Float = -4f,
    fontSize: TextUnit = 7.8.sp
) {
    val palette = P
    val bg = if (backgroundColor == Color.Unspecified) palette.yellow else backgroundColor
    val fg = if (textColor == Color.Unspecified) palette.inkDark else textColor
    val shape = remember { StarburstShape(points = 10, innerRatio = 0.82f) }
    Box(
        modifier = modifier
            .rotate(rotationDeg)
            .clip(shape)
            .background(bg)
            .padding(horizontal = 9.dp, vertical = 4.5.dp),
        contentAlignment = Alignment.Center
    ) {
        Text(
            text = text,
            style = MonoTabularStyle,
            color = fg,
            fontSize = fontSize,
            fontWeight = FontWeight.Black,
            letterSpacing = 0.5.sp,
            maxLines = 1
        )
    }
}

/**
 * Sleek chamfered Persona CTA button with taut 0.965x spring detent and crisp subtle shadow.
 */
@Composable
fun PersonaActionButton(
    label: String,
    modifier: Modifier = Modifier,
    backgroundColor: Color = Color.Unspecified,
    contentColor: Color = Color.Unspecified,
    borderColor: Color = Color.Unspecified,
    shadowColor: Color = Color.Unspecified,
    slantDp: Dp = 4.dp,
    fontSize: TextUnit = 9.sp,
    verticalPadding: Dp = 9.dp,
    horizontalPadding: Dp = 11.dp,
    leading: (@Composable () -> Unit)? = null,
    onClick: () -> Unit
) {
    val palette = P
    val targetBg = if (backgroundColor == Color.Unspecified) palette.primary else backgroundColor
    val targetFg = if (contentColor == Color.Unspecified) palette.onPrimary else contentColor
    val targetBdr = if (borderColor == Color.Unspecified) targetBg.copy(alpha = 0.9f) else borderColor
    val shd = if (shadowColor == Color.Unspecified) palette.shadowColor else shadowColor
    val interaction = remember { MutableInteractionSource() }
    val pressed by interaction.collectIsPressedAsState()

    val bg by animateColorAsState(
        targetValue = if (pressed) targetBg.copy(alpha = 0.88f) else targetBg,
        animationSpec = tween(MotionTokens.FAST_MS, easing = MotionTokens.EaseStandard),
        label = "p_btn_bg"
    )
    val scale by animateFloatAsState(
        targetValue = if (pressed) 0.965f else 1f,
        animationSpec = MotionTokens.detentSpring(),
        label = "p_btn_scale"
    )
    val shadowOff by animateDpAsState(
        targetValue = if (pressed) 0.5.dp else 2.dp,
        animationSpec = MotionTokens.detentSpring(),
        label = "p_btn_shd"
    )
    val shape = remember(slantDp) { SlantRectShape(slantDp) }

    Box(
        modifier = modifier
            .graphicsLayer {
                scaleX = scale
                scaleY = scale
                translationY = if (pressed) 1.dp.toPx() else 0f
            }
            .drawBehind {
                val s = slantDp.toPx().coerceIn(0f, size.width * 0.18f)
                val ox = shadowOff.toPx()
                val oy = shadowOff.toPx()
                val path = Path().apply {
                    moveTo(s + ox, oy)
                    lineTo(size.width + ox, oy)
                    lineTo(size.width - s + ox, size.height + oy)
                    lineTo(ox, size.height + oy)
                    close()
                }
                drawPath(path, shd.copy(alpha = 0.48f))
            }
            .clip(shape)
            .background(bg)
            .border(1.dp, targetBdr.copy(alpha = if (pressed) 1f else 0.85f), shape)
            .clickable(interactionSource = interaction, indication = null, onClick = onClick)
            .padding(vertical = verticalPadding, horizontal = horizontalPadding),
        contentAlignment = Alignment.Center
    ) {
        Row(
            verticalAlignment = Alignment.CenterVertically,
            horizontalArrangement = Arrangement.spacedBy(5.dp)
        ) {
            if (leading != null) leading()
            Text(
                text = label,
                style = MonoTabularStyle,
                color = targetFg,
                fontSize = fontSize,
                fontWeight = FontWeight.Black,
                letterSpacing = 0.9.sp,
                maxLines = 1,
                overflow = TextOverflow.Ellipsis
            )
        }
    }
}

/**
 * Refined selectable chip/segment tab with animated color cross-fade, subtle detent scale,
 * and crisp 1dp border transition.
 */
@Composable
fun PersonaTabChip(
    label: String,
    selected: Boolean,
    modifier: Modifier = Modifier,
    activeColor: Color = Color.Unspecified,
    activeTextColor: Color = Color.Unspecified,
    inactiveColor: Color = Color.Unspecified,
    slantDp: Dp = 3.dp,
    fontSize: TextUnit = 8.5.sp,
    verticalPadding: Dp = 6.dp,
    horizontalPadding: Dp = 8.dp,
    onClick: () -> Unit
) {
    val palette = P
    val actBg = if (activeColor == Color.Unspecified) palette.primary else activeColor
    val actFg = if (activeTextColor == Color.Unspecified) palette.onAccent(actBg) else activeTextColor
    val inBg = if (inactiveColor == Color.Unspecified) palette.surfaceElevated.copy(alpha = 0.78f) else inactiveColor
    val interaction = remember { MutableInteractionSource() }
    val pressed by interaction.collectIsPressedAsState()

    val bg by animateColorAsState(
        targetValue = if (selected) actBg else if (pressed) palette.surfaceElevated else inBg,
        animationSpec = tween(MotionTokens.FAST_MS, easing = MotionTokens.EaseStandard),
        label = "tab_chip_bg"
    )
    val fg by animateColorAsState(
        targetValue = if (selected) actFg else palette.textMuted,
        animationSpec = tween(MotionTokens.FAST_MS, easing = MotionTokens.EaseStandard),
        label = "tab_chip_fg"
    )
    val borderCol by animateColorAsState(
        targetValue = if (selected) actBg else palette.border,
        animationSpec = tween(MotionTokens.FAST_MS, easing = MotionTokens.EaseStandard),
        label = "tab_chip_bdr"
    )
    val scale by animateFloatAsState(
        targetValue = if (pressed) 0.96f else 1f,
        animationSpec = MotionTokens.detentSpring(),
        label = "tab_chip_s"
    )
    val shape = remember(slantDp) { SlantRectShape(slantDp) }
    Box(
        modifier = modifier
            .graphicsLayer {
                scaleX = scale
                scaleY = scale
            }
            .clip(shape)
            .background(bg)
            .border(1.dp, borderCol, shape)
            .clickable(interactionSource = interaction, indication = null, onClick = onClick)
            .padding(vertical = verticalPadding, horizontal = horizontalPadding),
        contentAlignment = Alignment.Center
    ) {
        Text(
            text = label,
            style = MonoTabularStyle,
            color = fg,
            fontSize = fontSize,
            fontWeight = if (selected) FontWeight.Black else FontWeight.Bold,
            letterSpacing = 0.5.sp,
            maxLines = 1
        )
    }
}

/**
 * Smooth animated telemetry meter bar with subtle chamfered geometry (zero choppy jumps).
 */
@Composable
fun PersonaStatBar(
    fraction: Float,
    fillColor: Color,
    modifier: Modifier = Modifier,
    height: Dp = 6.dp,
    trackColor: Color = Color.Unspecified,
    borderColor: Color = Color.Unspecified
) {
    val palette = P
    val track = if (trackColor == Color.Unspecified) palette.inkDark else trackColor
    val bdr = if (borderColor == Color.Unspecified) palette.border else borderColor
    val animatedFraction by animateFloatAsState(
        targetValue = fraction.coerceIn(0f, 1f),
        animationSpec = tween(durationMillis = MotionTokens.BAR_MS, easing = MotionTokens.EaseOutCrisp),
        label = "stat_bar_frac"
    )
    val animatedFill by animateColorAsState(
        targetValue = fillColor,
        animationSpec = tween(durationMillis = MotionTokens.FAST_MS, easing = MotionTokens.EaseStandard),
        label = "stat_bar_col"
    )
    Canvas(
        modifier = modifier
            .fillMaxWidth()
            .height(height)
    ) {
        val h = size.height
        val w = size.width
        val skew = (h * 0.45f).coerceAtMost(w * 0.06f)
        val trackPath = Path().apply {
            moveTo(skew, 0f)
            lineTo(w, 0f)
            lineTo(w - skew, h)
            lineTo(0f, h)
            close()
        }
        drawPath(trackPath, track)
        if (animatedFraction > 0.005f) {
            val fw = (w - skew) * animatedFraction
            val fillPath = Path().apply {
                moveTo(skew, 0f)
                lineTo(skew + fw, 0f)
                lineTo(fw, h)
                lineTo(0f, h)
                close()
            }
            drawPath(fillPath, animatedFill)
        }
        drawPath(trackPath, bdr, style = Stroke(width = 1.dp.toPx()))
    }
}
