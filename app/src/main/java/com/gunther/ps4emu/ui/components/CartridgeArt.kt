package com.gunther.ps4emu.ui.components

import androidx.compose.foundation.Canvas
import androidx.compose.foundation.layout.fillMaxSize
import androidx.compose.runtime.Composable
import androidx.compose.ui.Modifier
import androidx.compose.ui.geometry.Offset
import androidx.compose.ui.geometry.Size
import androidx.compose.ui.graphics.Brush
import androidx.compose.ui.graphics.Color
import androidx.compose.ui.graphics.Path
import androidx.compose.ui.graphics.StrokeCap
import androidx.compose.ui.graphics.StrokeJoin
import androidx.compose.ui.graphics.drawscope.Stroke
import com.gunther.ps4emu.ui.theme.P
import kotlin.math.PI
import kotlin.math.abs
import kotlin.math.cos
import kotlin.math.sin

/**
 * Minimalist editorial cartridge sleeve artwork:
 * restrained diagonal tonal split, whisper-light halftone texture, and crisp focal geometry
 * per Title ID (zero garish outline clutter).
 */
@Composable
fun CartridgeArt(
    titleId: String,
    modifier: Modifier = Modifier
) {
    val palette = P
    Canvas(modifier = modifier.fillMaxSize()) {
        val w = size.width
        val h = size.height
        val cx = w * 0.5f
        val cy = h * 0.5f
        val r = minOf(w, h) * 0.34f

        val (bgA, bgB, accent1, accent2) = when (titleId) {
            "BREW00005" -> PosterPalette(Color(0xFF14070A), Color(0xFF7D111D), Color(0xFFF6D23B), Color(0xFF2DD4E8))
            "BREW00001" -> PosterPalette(Color(0xFF07131B), Color(0xFF0C586C), Color(0xFF2DD4E8), Color(0xFFF6D23B))
            "BREW00002" -> PosterPalette(Color(0xFF16081A), Color(0xFF7A1C4E), Color(0xFF2DD4E8), Color(0xFFF6D23B))
            "BREW00003" -> PosterPalette(Color(0xFF151206), Color(0xFF6B5811), Color(0xFFF6D23B), Color(0xFF2DD4E8))
            "BREW00004" -> PosterPalette(Color(0xFF060E21), Color(0xFF123B94), Color(0xFF2EE6F5), Color(0xFFF5CE3A))
            else -> {
                val seed = abs(titleId.hashCode())
                val options = listOf(
                    PosterPalette(palette.inkDark, palette.primary.copy(alpha = 0.55f), palette.cyan, palette.yellow),
                    PosterPalette(Color(0xFF071022), Color(0xFF143C8A), Color(0xFFF5CE3A), Color(0xFF2EE6F5)),
                    PosterPalette(Color(0xFF140715), Color(0xFF72204D), Color(0xFFF6D23B), Color(0xFF2DD4E8)),
                    PosterPalette(Color(0xFF141207), Color(0xFF6D5A13), Color(0xFFFF476A), Color(0xFF25D8C0))
                )
                options[seed % options.size]
            }
        }

        // Rich tonal base + clean subtle diagonal plane
        drawRect(bgA)
        val split = Path().apply {
            moveTo(w * 0.54f, 0f)
            lineTo(w, 0f)
            lineTo(w, h)
            lineTo(w * 0.24f, h)
            close()
        }
        drawPath(split, bgB)

        // Single hairline diagonal divider instead of a thick white band
        drawLine(
            color = accent1.copy(alpha = 0.42f),
            start = Offset(w * 0.54f, 0f),
            end = Offset(w * 0.24f, h),
            strokeWidth = 1.4f
        )

        // Atmospheric spotlight behind focal glyph
        drawRect(
            brush = Brush.radialGradient(
                colors = listOf(accent1.copy(alpha = 0.16f), Color.Transparent),
                center = Offset(cx, cy),
                radius = minOf(w, h) * 0.72f
            )
        )

        // Whisper-light micro-dot texture along upper-left corner
        val step = (minOf(w, h) * 0.12f).coerceAtLeast(10f)
        var row = 0
        var y = step * 0.5f
        while (y < h * 0.75f) {
            var x = if (row % 2 == 0) step * 0.4f else step * 0.9f
            while (x < w * 0.44f) {
                drawCircle(
                    color = Color.White.copy(alpha = 0.08f),
                    radius = step * 0.09f,
                    center = Offset(x, y)
                )
                x += step
            }
            y += step
            row++
        }

        when (titleId) {
            "BREW00001" -> {
                // Sleek isometric 3D cube with crisp translucent faces
                val dx = r * 0.86f
                val dy = r * 0.46f
                val top = Path().apply {
                    moveTo(cx, cy - r * 0.96f); lineTo(cx + dx, cy - dy); lineTo(cx, cy); lineTo(cx - dx, cy - dy); close()
                }
                val leftFace = Path().apply {
                    moveTo(cx - dx, cy - dy); lineTo(cx, cy); lineTo(cx, cy + r * 0.96f); lineTo(cx - dx, cy + dy); close()
                }
                val rightFace = Path().apply {
                    moveTo(cx + dx, cy - dy); lineTo(cx, cy); lineTo(cx, cy + r * 0.96f); lineTo(cx + dx, cy + dy); close()
                }
                drawPath(top, Color.White.copy(alpha = 0.92f))
                drawPath(leftFace, accent1.copy(alpha = 0.75f))
                drawPath(rightFace, bgA.copy(alpha = 0.85f))
                val stroke = Stroke(width = 1.6f, join = StrokeJoin.Miter)
                drawPath(top, bgA.copy(alpha = 0.55f), style = stroke)
                drawPath(leftFace, Color.White.copy(alpha = 0.35f), style = stroke)
                drawPath(rightFace, accent2.copy(alpha = 0.65f), style = stroke)
            }
            "BREW00002" -> {
                // Clean harmonic synth waveform ribbons
                for (rowIdx in -2..2) {
                    val baseY = cy + rowIdx * (h * 0.11f)
                    val path = Path().apply {
                        for (i in 0..32) {
                            val t = i / 32f
                            val x = t * w
                            val env = sin(t * PI.toFloat())
                            val yPt = baseY + sin(t * 2f * PI.toFloat() * 1.9f + rowIdx * 0.55f) * (h * 0.11f) * env
                            if (i == 0) moveTo(x, yPt) else lineTo(x, yPt)
                        }
                    }
                    val col = when (rowIdx) {
                        0 -> Color.White.copy(alpha = 0.95f)
                        -1, 1 -> accent1.copy(alpha = 0.75f)
                        else -> accent2.copy(alpha = 0.28f)
                    }
                    drawPath(path, col, style = Stroke(if (rowIdx == 0) 2.4f else 1.4f, cap = StrokeCap.Round))
                }
                drawCircle(color = accent2, radius = 3.5f, center = Offset(cx, cy))
            }
            "BREW00003" -> {
                // Minimalist precision telemetry bar matrix
                val padX = w * 0.18f
                val barW = w * 0.64f
                val barH = (h * 0.56f) / 8f
                val startY = h * 0.22f
                val ratios = floatArrayOf(0.86f, 0.62f, 0.94f, 0.74f, 0.58f, 0.90f, 0.68f, 0.80f)
                for (i in 0..7) {
                    val yBar = startY + i * barH * 1.28f
                    val bh = barH * 0.58f
                    drawRect(Color.White.copy(alpha = 0.12f), Offset(padX, yBar), Size(barW, bh))
                    val fillCol = when (i) {
                        2, 5 -> Color.White.copy(alpha = 0.92f)
                        0, 3, 7 -> accent1.copy(alpha = 0.9f)
                        else -> accent2.copy(alpha = 0.82f)
                    }
                    drawRect(fillCol, Offset(padX, yBar), Size(barW * ratios[i], bh))
                }
            }
            "BREW00004" -> {
                // Faceted crystalline octahedron with restrained specular contrast
                val pTop = Offset(cx, cy - r * 1.02f)
                val pBot = Offset(cx, cy + r * 1.02f)
                val pL = Offset(cx - r * 0.86f, cy)
                val pR = Offset(cx + r * 0.86f, cy)
                val pMid = Offset(cx + r * 0.14f, cy + r * 0.12f)
                val f1 = Path().apply { moveTo(pTop.x, pTop.y); lineTo(pR.x, pR.y); lineTo(pMid.x, pMid.y); close() }
                val f2 = Path().apply { moveTo(pTop.x, pTop.y); lineTo(pL.x, pL.y); lineTo(pMid.x, pMid.y); close() }
                val f3 = Path().apply { moveTo(pBot.x, pBot.y); lineTo(pL.x, pL.y); lineTo(pMid.x, pMid.y); close() }
                val f4 = Path().apply { moveTo(pBot.x, pBot.y); lineTo(pR.x, pR.y); lineTo(pMid.x, pMid.y); close() }
                drawPath(f1, Color.White.copy(alpha = 0.90f))
                drawPath(f2, accent1.copy(alpha = 0.72f))
                drawPath(f3, bgA.copy(alpha = 0.88f))
                drawPath(f4, accent2.copy(alpha = 0.60f))
                listOf(pTop to pL, pTop to pR, pTop to pMid, pBot to pL, pBot to pR, pBot to pMid, pL to pMid, pR to pMid)
                    .forEach { (a, b) -> drawLine(Color.White.copy(alpha = 0.35f), a, b, 1.3f) }
                // Clean orbital ellipse accent
                drawOval(
                    color = accent1.copy(alpha = 0.45f),
                    topLeft = Offset(cx - r * 1.15f, cy - r * 0.34f),
                    size = Size(r * 2.30f, r * 0.68f),
                    style = Stroke(width = 1.2f)
                )
            }
            "BREW00005" -> {
                // ZERO-VECTOR: sleek minimal arcade delta craft & vector rails
                val bw = w * 0.065f
                val bh = h * 0.065f
                for (rowIdx in 0..1) {
                    for (col in 0..4) {
                        val ix = w * 0.17f + col * (w * 0.15f)
                        val iy = h * 0.18f + rowIdx * (h * 0.14f)
                        drawRect(
                            color = if (rowIdx == 0) Color.White.copy(alpha = 0.86f) else accent1.copy(alpha = 0.8f),
                            topLeft = Offset(ix, iy),
                            size = Size(bw, bh)
                        )
                    }
                }
                // Crisp vector tracer beams
                drawLine(accent1.copy(alpha = 0.9f), Offset(cx, h * 0.38f), Offset(cx, h * 0.56f), 2.4f, StrokeCap.Round)
                drawLine(accent2.copy(alpha = 0.65f), Offset(cx - r * 0.4f, h * 0.44f), Offset(cx - r * 0.4f, h * 0.58f), 1.5f, StrokeCap.Round)
                drawLine(accent2.copy(alpha = 0.65f), Offset(cx + r * 0.4f, h * 0.44f), Offset(cx + r * 0.4f, h * 0.58f), 1.5f, StrokeCap.Round)
                // Clean minimalist fighter silhouette
                val ship = Path().apply {
                    moveTo(cx, h * 0.58f)
                    lineTo(cx + r * 0.60f, h * 0.85f)
                    lineTo(cx + r * 0.16f, h * 0.78f)
                    lineTo(cx, h * 0.88f)
                    lineTo(cx - r * 0.16f, h * 0.78f)
                    lineTo(cx - r * 0.60f, h * 0.85f)
                    close()
                }
                drawPath(ship, Color.White.copy(alpha = 0.95f))
                drawCircle(accent2, radius = 2.6f, center = Offset(cx, h * 0.72f))
            }
            else -> {
                // Deterministic minimal geometric sigil for imported ELF/fPKG titles
                val seed = abs(titleId.hashCode())
                val sides = 5 + (seed % 3)
                val rotDeg = (seed % 360) * PI / 180.0
                fun polyAt(rad: Float, phase: Double) = Path().apply {
                    for (i in 0 until sides) {
                        val ang = rotDeg + phase + (i * 2.0 * PI / sides)
                        val px = cx + cos(ang).toFloat() * rad
                        val py = cy + sin(ang).toFloat() * rad
                        if (i == 0) moveTo(px, py) else lineTo(px, py)
                    }
                    close()
                }
                drawPath(polyAt(r * 1.0f, 0.0), Color.White.copy(alpha = 0.12f))
                drawPath(polyAt(r * 1.0f, 0.0), Color.White.copy(alpha = 0.85f), style = Stroke(width = 1.6f))
                drawPath(polyAt(r * 0.58f, PI / sides), accent1.copy(alpha = 0.85f))
                drawCircle(bgA, radius = r * 0.20f, center = Offset(cx, cy))
                drawCircle(accent2, radius = r * 0.11f, center = Offset(cx, cy))
            }
        }

        // Delicate inset frame rule for polished sleeve framing
        val inset = 5f
        drawRect(
            color = Color.White.copy(alpha = 0.10f),
            topLeft = Offset(inset, inset),
            size = Size(w - inset * 2f, h - inset * 2f),
            style = Stroke(width = 1f)
        )
    }
}

private data class PosterPalette(
    val bgDark: Color,
    val bgPop: Color,
    val accent1: Color,
    val accent2: Color
)
