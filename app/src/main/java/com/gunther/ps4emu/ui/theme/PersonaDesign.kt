package com.gunther.ps4emu.ui.theme

import androidx.compose.animation.core.Spring
import androidx.compose.animation.core.animateFloatAsState
import androidx.compose.animation.core.spring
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
import androidx.compose.ui.graphics.Color
import androidx.compose.ui.graphics.Outline
import androidx.compose.ui.graphics.Path
import androidx.compose.ui.graphics.Shape
import androidx.compose.ui.graphics.drawscope.Stroke
import androidx.compose.ui.graphics.drawscope.rotate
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
 * Skewed parallelogram shape (negative slant evokes Persona action ribbons and cards).
 */
class SlantRectShape(
    private val slantDp: Dp = 7.dp,
    private val reverse: Boolean = false
) : Shape {
    override fun createOutline(size: Size, layoutDirection: LayoutDirection, density: Density): Outline {
        val s = with(density) { slantDp.toPx() }.coerceIn(0f, size.width * 0.25f)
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
 * Jagged chamfered cutout polygon (inspired by Persona dialogue & title plates).
 */
class CutoutPlateShape(
    private val skewDp: Dp = 6.dp,
    private val notchDp: Dp = 4.dp
) : Shape {
    override fun createOutline(size: Size, layoutDirection: LayoutDirection, density: Density): Outline {
        val s = with(density) { skewDp.toPx() }.coerceIn(0f, size.width * 0.16f)
        val n = with(density) { notchDp.toPx() }.coerceIn(0f, minOf(size.width, size.height) * 0.2f)
        val path = Path().apply {
            moveTo(s, 0f)
            lineTo(size.width - n * 0.4f, n * 0.35f)
            lineTo(size.width, n * 1.1f)
            lineTo(size.width - s, size.height)
            lineTo(n * 0.5f, size.height - n * 0.3f)
            lineTo(0f, size.height - n)
            close()
        }
        return Outline.Generic(path)
    }
}

/**
 * Spiky comic starburst shape for LIVE, 60FPS, fPKG, JIT, VK, and alert badges.
 */
class StarburstShape(
    private val points: Int = 10,
    private val innerRatio: Float = 0.72f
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
 * Theme-tuned dramatic Persona background canvas:
 * - PHANTOM (P5): Diagonal crimson slash wedge + halftone matrix + floating geometric stars.
 * - VELVET (P3): Sweeping electric cobalt orbital arcs + aqua halftone corner + slanted rays.
 * - MIDNIGHT (P4): Slanted TV-stage frame stripes + amber/yellow halftone matrix + corner starbursts.
 * Tuned to stay rich and punchy while preserving crisp foreground text contrast.
 */
@Composable
fun PersonaBackdrop(modifier: Modifier = Modifier) {
    val palette = P
    Canvas(modifier = modifier.fillMaxSize()) {
        val w = size.width
        val h = size.height

        drawRect(palette.bg)

        when (palette.preset) {
            PersonaThemePreset.PHANTOM -> {
                // Bold diagonal crimson graphic wedge along upper-right -> lower-left
                val wedge = Path().apply {
                    moveTo(w * 0.54f, 0f)
                    lineTo(w, 0f)
                    lineTo(w, h * 0.44f)
                    lineTo(w * 0.14f, h * 0.92f)
                    lineTo(0f, h * 0.72f)
                    lineTo(w * 0.38f, 0f)
                    close()
                }
                drawPath(wedge, palette.slashSecondary)

                // Razor crimson diagonal slash streaks
                val streak1 = Path().apply {
                    moveTo(w * 0.74f, 0f)
                    lineTo(w * 0.88f, 0f)
                    lineTo(w * 0.12f, h)
                    lineTo(w * 0.02f, h)
                    close()
                }
                drawPath(streak1, palette.primary.copy(alpha = 0.24f))

                val streak2 = Path().apply {
                    moveTo(w * 0.90f, 0f)
                    lineTo(w * 0.94f, 0f)
                    lineTo(w * 0.20f, h)
                    lineTo(w * 0.16f, h)
                    close()
                }
                drawPath(streak2, palette.ink.copy(alpha = 0.06f))

                // Faint sharp geometric 5-point comic stars
                drawStarOutline(Offset(w * 0.84f, h * 0.16f), w * 0.16f, 5, 0.44f, palette.primary.copy(alpha = 0.22f), 2.5f, -14f)
                drawStarOutline(Offset(w * 0.14f, h * 0.62f), w * 0.13f, 5, 0.44f, palette.ink.copy(alpha = 0.07f), 2f, 18f)
                drawStarOutline(Offset(w * 0.82f, h * 0.84f), w * 0.10f, 4, 0.32f, palette.yellow.copy(alpha = 0.12f), 1.8f, 12f)

                // Graduated halftone dot matrix along upper-right & lower-left edges
                val step = 15f * density
                var row = 0
                var y = step * 0.5f
                while (y < h) {
                    var x = if (row % 2 == 0) step * 0.4f else step * 0.9f
                    while (x < w) {
                        val diag = (x / w) + (1f - y / h)
                        if (diag > 1.25f) {
                            val t = ((diag - 1.25f) / 0.75f).coerceIn(0f, 1f)
                            drawCircle(
                                color = palette.halftoneColor.copy(alpha = 0.16f * t),
                                radius = (1.1f + 2.1f * t) * density,
                                center = Offset(x, y)
                            )
                        } else if (x < w * 0.38f && y > h * 0.58f) {
                            val t = ((0.38f - x / w) + (y / h - 0.58f)).coerceIn(0f, 1f)
                            drawCircle(
                                color = palette.ink.copy(alpha = 0.08f * t),
                                radius = (0.9f + 1.5f * t) * density,
                                center = Offset(x, y)
                            )
                        }
                        x += step
                    }
                    y += step
                    row++
                }
            }

            PersonaThemePreset.VELVET -> {
                // Deep cobalt sweeping concentric orbital arcs (P3R energy)
                val arcCenter = Offset(w * 0.92f, h * 0.22f)
                drawCircle(
                    color = palette.primary.copy(alpha = 0.20f),
                    radius = w * 0.68f,
                    center = arcCenter,
                    style = Stroke(width = 28f * density)
                )
                drawCircle(
                    color = palette.cyan.copy(alpha = 0.16f),
                    radius = w * 0.48f,
                    center = arcCenter,
                    style = Stroke(width = 6f * density)
                )
                drawCircle(
                    color = palette.ink.copy(alpha = 0.06f),
                    radius = w * 0.84f,
                    center = arcCenter,
                    style = Stroke(width = 2f * density)
                )
                val botCenter = Offset(w * 0.05f, h * 0.86f)
                drawCircle(
                    color = palette.primaryBright.copy(alpha = 0.18f),
                    radius = w * 0.52f,
                    center = botCenter,
                    style = Stroke(width = 18f * density)
                )
                // Sleek slanted light beam
                val ray = Path().apply {
                    moveTo(w * 0.15f, 0f)
                    lineTo(w * 0.32f, 0f)
                    lineTo(w * 0.95f, h)
                    lineTo(w * 0.72f, h)
                    close()
                }
                drawPath(ray, palette.slashSecondary.copy(alpha = 0.65f))
                // Fine aqua halftone dots
                val step = 16f * density
                var y = step * 0.5f
                while (y < h) {
                    var x = step * 0.5f
                    while (x < w) {
                        val d = ((x - w * 0.15f) / w)
                        val alpha = (0.08f + (1f - y / h).coerceIn(0f, 1f) * 0.10f) * (if (d > 0.3f) 1f else 0.45f)
                        drawCircle(
                            color = palette.halftoneColor.copy(alpha = alpha),
                            radius = 1.25f * density,
                            center = Offset(x, y)
                        )
                        x += step
                    }
                    y += step
                }
            }

            PersonaThemePreset.MIDNIGHT -> {
                // Iconic TV-stage slanted concentric blocks (P4G vibe)
                val stripeW = w * 0.14f
                val slant = h * 0.25f
                for (i in 0..3) {
                    val x0 = w * (0.08f + i * 0.24f)
                    val p = Path().apply {
                        moveTo(x0, 0f)
                        lineTo(x0 + stripeW, 0f)
                        lineTo(x0 + stripeW - slant, h)
                        lineTo(x0 - slant, h)
                        close()
                    }
                    drawPath(p, if (i % 2 == 0) palette.primary.copy(alpha = 0.12f) else palette.slashSecondary)
                }
                // Bold top-right signal yellow accent wedge
                val corner = Path().apply {
                    moveTo(w * 0.66f, 0f)
                    lineTo(w, 0f)
                    lineTo(w, h * 0.18f)
                    close()
                }
                drawPath(corner, palette.primary.copy(alpha = 0.28f))
                // Thin crimson & teal horizon streaks
                drawLine(palette.magenta.copy(alpha = 0.26f), Offset(0f, h * 0.36f), Offset(w, h * 0.14f), 3f * density)
                drawLine(palette.cyan.copy(alpha = 0.22f), Offset(0f, h * 0.78f), Offset(w, h * 0.62f), 2.5f * density)
                // TV halftone dots
                val step = 15f * density
                var row = 0
                var y = step * 0.4f
                while (y < h) {
                    var x = if (row % 2 == 1) step * 0.5f else 0f
                    while (x < w) {
                        val edgeBoost = if (y < h * 0.28f || y > h * 0.78f) 1.4f else 0.7f
                        drawCircle(
                            color = palette.halftoneColor.copy(alpha = 0.10f * edgeBoost),
                            radius = (1.15f * edgeBoost) * density,
                            center = Offset(x, y)
                        )
                        x += step
                    }
                    y += step
                    row++
                }
            }
        }
    }
}

private fun androidx.compose.ui.graphics.drawscope.DrawScope.drawStarOutline(
    center: Offset,
    radius: Float,
    points: Int,
    innerRatio: Float,
    color: Color,
    strokeWidth: Float,
    rotationDeg: Float
) {
    rotate(rotationDeg, pivot = center) {
        val total = points * 2
        val path = Path().apply {
            for (i in 0 until total) {
                val a = -PI / 2.0 + i * 2.0 * PI / total
                val rr = if (i % 2 == 0) radius else radius * innerRatio
                val x = center.x + cos(a).toFloat() * rr
                val y = center.y + sin(a).toFloat() * rr
                if (i == 0) moveTo(x, y) else lineTo(x, y)
            }
            close()
        }
        drawPath(path, color, style = Stroke(width = strokeWidth))
    }
}

/**
 * Diagonal graphic hazard/slash divider bar replacing plain 1dp grey hairlines.
 */
@Composable
fun PersonaSlashDivider(
    modifier: Modifier = Modifier,
    height: Dp = 5.dp,
    stripeColor: Color = Color.Unspecified,
    baseColor: Color = Color.Unspecified
) {
    val palette = P
    val fg = if (stripeColor == Color.Unspecified) palette.primary else stripeColor
    val bg = if (baseColor == Color.Unspecified) palette.inkDark else baseColor
    Canvas(
        modifier = modifier
            .fillMaxWidth()
            .height(height)
            .background(bg)
    ) {
        val h = size.height
        val w = size.width
        val step = h * 2.6f
        val sw = h * 1.15f
        var x = -h
        while (x < w + h) {
            val p = Path().apply {
                moveTo(x, h)
                lineTo(x + h * 0.9f, 0f)
                lineTo(x + h * 0.9f + sw, 0f)
                lineTo(x + sw, h)
                close()
            }
            drawPath(p, fg)
            x += step
        }
    }
}

/**
 * Handcrafted ransom-note / cutout title plate inspired by Persona's iconic headers.
 * Renders each character on alternating angled stark-white, primary, and pitch-black tiles
 * with bold solid offset shadows.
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
    val rotations = remember { floatArrayOf(-5f, 3.5f, -2.5f, 4f, -4f, 2f, -3f, 3.5f) }
    val chars = remember(text) { text.toList() }
    Row(
        modifier = modifier,
        horizontalArrangement = Arrangement.spacedBy((-1.5).dp),
        verticalAlignment = Alignment.CenterVertically
    ) {
        chars.forEachIndexed { idx, ch ->
            if (ch == ' ') {
                Spacer(Modifier.width((fontSize.value * 0.36f).dp))
                return@forEachIndexed
            }
            val isAccent = idx == accentIndex || (chars.size > 6 && idx == chars.size - 2)
            val isWhiteTile = !isAccent && ((idx % 2 == 0) == invertedStart)
            val tileBg = when {
                isAccent -> palette.primary
                isWhiteTile -> palette.ink
                else -> palette.inkDark
            }
            val tileFg = when {
                isAccent -> palette.onPrimary
                isWhiteTile -> palette.inkDark
                else -> palette.ink
            }
            val borderColor = if (isWhiteTile) palette.inkDark else palette.ink
            val shadowCol = if (isAccent) palette.inkDark else palette.primary
            val rot = rotations[idx % rotations.size]
            val yOff = if (idx % 2 == 0) (-1).dp else 1.5.dp
            Box(
                modifier = Modifier
                    .offset(y = yOff)
                    .rotate(rot)
                    .drawBehind {
                        drawRect(
                            color = shadowCol,
                            topLeft = Offset(2.5.dp.toPx(), 2.5.dp.toPx()),
                            size = size
                        )
                    }
                    .background(tileBg)
                    .border(1.4.dp, borderColor)
                    .padding(horizontal = 4.5.dp, vertical = 1.dp),
                contentAlignment = Alignment.Center
            ) {
                Text(
                    text = ch.toString(),
                    color = tileFg,
                    fontSize = fontSize,
                    fontWeight = FontWeight.Black,
                    lineHeight = fontSize * 1.02f
                )
            }
        }
    }
}

/**
 * Skewed Persona card with hard solid offset drop shadow (zero blur!) and bold stark border.
 */
@Composable
fun PersonaPanel(
    modifier: Modifier = Modifier,
    containerColor: Color = Color.Unspecified,
    borderColor: Color = Color.Unspecified,
    shadowColor: Color = Color.Unspecified,
    shadowOffsetX: Dp = 4.dp,
    shadowOffsetY: Dp = 4.dp,
    borderWidth: Dp = 1.8.dp,
    contentPadding: PaddingValues = PaddingValues(12.dp),
    content: @Composable ColumnScope.() -> Unit
) {
    val palette = P
    val bg = if (containerColor == Color.Unspecified) palette.surface else containerColor
    val bdr = if (borderColor == Color.Unspecified) palette.borderStrong else borderColor
    val shd = if (shadowColor == Color.Unspecified) palette.primary else shadowColor
    Column(
        modifier = modifier
            .drawBehind {
                drawRect(
                    color = shd,
                    topLeft = Offset(shadowOffsetX.toPx(), shadowOffsetY.toPx()),
                    size = size
                )
            }
            .background(bg)
            .border(borderWidth, bdr)
            .padding(contentPadding),
        content = content
    )
}

/**
 * Sharp angled section ribbon tag (e.g. "01 // DISPLAY & ORIENTATION").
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
    val onAccent = if (accent == palette.yellow || accent == palette.cyan || accent == palette.ink) palette.inkDark else palette.onPrimary
    Row(
        modifier = modifier.fillMaxWidth(),
        verticalAlignment = Alignment.CenterVertically,
        horizontalArrangement = Arrangement.spacedBy(0.dp)
    ) {
        Box(
            modifier = Modifier
                .clip(SlantRectShape(6.dp))
                .background(accent)
                .border(1.4.dp, palette.inkDark, SlantRectShape(6.dp))
                .padding(horizontal = 10.dp, vertical = 4.dp)
        ) {
            Text(
                text = index,
                style = MonoTabularStyle,
                color = onAccent,
                fontSize = 9.sp,
                fontWeight = FontWeight.Black,
                letterSpacing = 0.8.sp
            )
        }
        Box(
            modifier = Modifier
                .offset(x = (-4).dp)
                .weight(1f)
                .clip(SlantRectShape(6.dp))
                .background(palette.inkDark)
                .border(1.2.dp, accent, SlantRectShape(6.dp))
                .padding(horizontal = 12.dp, vertical = 4.dp)
        ) {
            Text(
                text = title,
                style = MonoTabularStyle,
                color = palette.ink,
                fontSize = 9.5.sp,
                fontWeight = FontWeight.Black,
                letterSpacing = 1.4.sp,
                maxLines = 1,
                overflow = TextOverflow.Ellipsis
            )
        }
    }
}

/**
 * Spiky starburst comic pill badge for status labels (LIVE, 60FPS, fPKG, JIT, VK, etc.).
 */
@Composable
fun StarburstBadge(
    text: String,
    backgroundColor: Color = Color.Unspecified,
    textColor: Color = Color.Unspecified,
    modifier: Modifier = Modifier,
    rotationDeg: Float = -8f,
    fontSize: TextUnit = 8.sp
) {
    val palette = P
    val bg = if (backgroundColor == Color.Unspecified) palette.yellow else backgroundColor
    val fg = if (textColor == Color.Unspecified) palette.inkDark else textColor
    val shape = remember { StarburstShape(points = 10, innerRatio = 0.78f) }
    Box(
        modifier = modifier
            .rotate(rotationDeg)
            .clip(shape)
            .background(bg)
            .border(1.2.dp, palette.inkDark, shape)
            .padding(horizontal = 9.dp, vertical = 5.dp),
        contentAlignment = Alignment.Center
    ) {
        Text(
            text = text,
            style = MonoTabularStyle,
            color = fg,
            fontSize = fontSize,
            fontWeight = FontWeight.Black,
            letterSpacing = 0.4.sp,
            maxLines = 1
        )
    }
}

/**
 * Skewed parallelogram Persona action button with hard offset shadow & crisp spring tap pop.
 */
@Composable
fun PersonaActionButton(
    label: String,
    modifier: Modifier = Modifier,
    backgroundColor: Color = Color.Unspecified,
    contentColor: Color = Color.Unspecified,
    borderColor: Color = Color.Unspecified,
    shadowColor: Color = Color.Unspecified,
    slantDp: Dp = 8.dp,
    fontSize: TextUnit = 9.sp,
    verticalPadding: Dp = 9.dp,
    horizontalPadding: Dp = 10.dp,
    leading: (@Composable () -> Unit)? = null,
    onClick: () -> Unit
) {
    val palette = P
    val bg = if (backgroundColor == Color.Unspecified) palette.primary else backgroundColor
    val fg = if (contentColor == Color.Unspecified) palette.onPrimary else contentColor
    val bdr = if (borderColor == Color.Unspecified) palette.ink else borderColor
    val shd = if (shadowColor == Color.Unspecified) palette.inkDark else shadowColor
    val interaction = remember { MutableInteractionSource() }
    val pressed by interaction.collectIsPressedAsState()
    val scale by animateFloatAsState(
        targetValue = if (pressed) 0.94f else 1f,
        animationSpec = spring(dampingRatio = 0.55f, stiffness = Spring.StiffnessHigh),
        label = "p_btn_scale"
    )
    val tx by animateFloatAsState(
        targetValue = if (pressed) 2f else 0f,
        animationSpec = spring(dampingRatio = 0.6f, stiffness = Spring.StiffnessHigh),
        label = "p_btn_tx"
    )
    val shape = remember(slantDp) { SlantRectShape(slantDp) }

    Box(
        modifier = modifier
            .graphicsLayer {
                scaleX = scale
                scaleY = scale
                translationX = tx * density
                translationY = tx * density
            }
            .drawBehind {
                val s = slantDp.toPx().coerceIn(0f, size.width * 0.25f)
                val ox = (if (pressed) 1.5.dp else 3.5.dp).toPx()
                val oy = (if (pressed) 1.5.dp else 3.5.dp).toPx()
                val path = Path().apply {
                    moveTo(s + ox, oy)
                    lineTo(size.width + ox, oy)
                    lineTo(size.width - s + ox, size.height + oy)
                    lineTo(ox, size.height + oy)
                    close()
                }
                drawPath(path, shd)
            }
            .clip(shape)
            .background(bg)
            .border(1.6.dp, bdr, shape)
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
                color = fg,
                fontSize = fontSize,
                fontWeight = FontWeight.Black,
                letterSpacing = 0.8.sp,
                maxLines = 1,
                overflow = TextOverflow.Ellipsis
            )
        }
    }
}

/**
 * Skewed selectable chip/segment tab with snappy spring pop and vibrant active fill.
 */
@Composable
fun PersonaTabChip(
    label: String,
    selected: Boolean,
    modifier: Modifier = Modifier,
    activeColor: Color = Color.Unspecified,
    activeTextColor: Color = Color.Unspecified,
    inactiveColor: Color = Color.Unspecified,
    slantDp: Dp = 5.dp,
    fontSize: TextUnit = 8.5.sp,
    verticalPadding: Dp = 6.dp,
    horizontalPadding: Dp = 8.dp,
    onClick: () -> Unit
) {
    val palette = P
    val actBg = if (activeColor == Color.Unspecified) palette.primary else activeColor
    val actFg = if (activeTextColor == Color.Unspecified) {
        if (actBg == palette.yellow || actBg == palette.cyan || actBg == palette.ink) palette.inkDark else palette.onPrimary
    } else activeTextColor
    val inBg = if (inactiveColor == Color.Unspecified) palette.inkDark.copy(alpha = 0.92f) else inactiveColor
    val scale by animateFloatAsState(
        targetValue = if (selected) 1.03f else 1f,
        animationSpec = spring(dampingRatio = 0.55f, stiffness = Spring.StiffnessMediumLow),
        label = "tab_chip_s"
    )
    val lift by animateFloatAsState(
        targetValue = if (selected) -1.5f else 0f,
        animationSpec = spring(dampingRatio = 0.6f, stiffness = Spring.StiffnessMedium),
        label = "tab_chip_y"
    )
    val shape = remember(slantDp) { SlantRectShape(slantDp) }
    Box(
        modifier = modifier
            .graphicsLayer {
                scaleX = scale
                scaleY = scale
                translationY = lift * density
            }
            .drawBehind {
                if (selected) {
                    val s = slantDp.toPx().coerceIn(0f, size.width * 0.25f)
                    val ox = 2.dp.toPx()
                    val oy = 2.5.dp.toPx()
                    val p = Path().apply {
                        moveTo(s + ox, oy)
                        lineTo(size.width + ox, oy)
                        lineTo(size.width - s + ox, size.height + oy)
                        lineTo(ox, size.height + oy)
                        close()
                    }
                    drawPath(p, palette.ink)
                }
            }
            .clip(shape)
            .background(if (selected) actBg else inBg)
            .border(if (selected) 1.6.dp else 1.dp, if (selected) palette.ink else palette.border, shape)
            .clickable(onClick = onClick)
            .padding(vertical = verticalPadding, horizontal = horizontalPadding),
        contentAlignment = Alignment.Center
    ) {
        Text(
            text = label,
            style = MonoTabularStyle,
            color = if (selected) actFg else palette.textMuted,
            fontSize = fontSize,
            fontWeight = FontWeight.Black,
            letterSpacing = 0.4.sp,
            maxLines = 1
        )
    }
}

/**
 * Persona HP/SP-inspired skewed parallelogram telemetry meter bar.
 */
@Composable
fun PersonaStatBar(
    fraction: Float,
    fillColor: Color,
    modifier: Modifier = Modifier,
    height: Dp = 8.dp,
    trackColor: Color = Color.Unspecified,
    borderColor: Color = Color.Unspecified
) {
    val palette = P
    val track = if (trackColor == Color.Unspecified) palette.inkDark else trackColor
    val bdr = if (borderColor == Color.Unspecified) palette.ink else borderColor
    val clamped = fraction.coerceIn(0f, 1f)
    Canvas(
        modifier = modifier
            .fillMaxWidth()
            .height(height)
    ) {
        val h = size.height
        val w = size.width
        val skew = (h * 0.65f).coerceAtMost(w * 0.1f)
        val trackPath = Path().apply {
            moveTo(skew, 0f)
            lineTo(w, 0f)
            lineTo(w - skew, h)
            lineTo(0f, h)
            close()
        }
        drawPath(trackPath, track)
        if (clamped > 0.01f) {
            val fw = (w - skew) * clamped
            val fillPath = Path().apply {
                moveTo(skew, 0f)
                lineTo(skew + fw, 0f)
                lineTo(fw, h)
                lineTo(0f, h)
                close()
            }
            drawPath(fillPath, fillColor)
        }
        drawPath(trackPath, bdr, style = Stroke(width = 1.2.dp.toPx()))
    }
}
