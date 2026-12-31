package com.gunther.ps4emu.ui.components

import androidx.compose.foundation.Canvas
import androidx.compose.foundation.layout.fillMaxSize
import androidx.compose.runtime.Composable
import androidx.compose.ui.Modifier
import androidx.compose.ui.geometry.Offset
import androidx.compose.ui.geometry.Size
import androidx.compose.ui.graphics.Color
import androidx.compose.ui.graphics.Path
import androidx.compose.ui.graphics.StrokeCap
import androidx.compose.ui.graphics.drawscope.DrawScope
import androidx.compose.ui.graphics.drawscope.Stroke
import com.gunther.ps4emu.ui.theme.P
import kotlin.math.PI
import kotlin.math.abs
import kotlin.math.cos
import kotlin.math.sin

/**
 * Bold Persona-poster geometric sleeve artwork with diagonal color splits,
 * comic halftone dot matrices, starburst corner flashes, and crisp graphic linework per Title ID.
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
            "BREW00005" -> PosterPalette(Color(0xFF140406), Color(0xFFE60012), Color(0xFFFFE100), Color(0xFF00E5FF))
            "BREW00001" -> PosterPalette(Color(0xFF06101B), Color(0xFF00B8D4), Color(0xFFFF2E88), Color(0xFFFFE100))
            "BREW00002" -> PosterPalette(Color(0xFF17051A), Color(0xFFFF2E88), Color(0xFF00E5FF), Color(0xFFFFE100))
            "BREW00003" -> PosterPalette(Color(0xFF141104), Color(0xFFFFD800), Color(0xFFFF1A2E), Color(0xFF00E5FF))
            "BREW00004" -> PosterPalette(Color(0xFF040A1E), Color(0xFF0A5CFF), Color(0xFF00F0FF), Color(0xFFFFD400))
            else -> {
                val seed = abs(titleId.hashCode())
                val options = listOf(
                    PosterPalette(palette.inkDark, palette.primary, palette.cyan, palette.yellow),
                    PosterPalette(Color(0xFF080E1E), Color(0xFF0A5CFF), Color(0xFFFFD400), Color(0xFF00F0FF)),
                    PosterPalette(Color(0xFF150614), Color(0xFFFF2E88), Color(0xFFFFE100), Color(0xFF00E5FF)),
                    PosterPalette(Color(0xFF141105), Color(0xFFFFD800), Color(0xFFFF2442), Color(0xFF00E0C6))
                )
                options[seed % options.size]
            }
        }

        // Sharp diagonal two-tone poster split
        drawRect(bgA)
        val split = Path().apply {
            moveTo(w * 0.42f, 0f)
            lineTo(w, 0f)
            lineTo(w, h)
            lineTo(w * 0.14f, h)
            close()
        }
        drawPath(split, bgB)

        // Graphic slash streak slicing cleanly between halves
        val slash = Path().apply {
            moveTo(w * 0.36f, 0f)
            lineTo(w * 0.44f, 0f)
            lineTo(w * 0.16f, h)
            lineTo(w * 0.08f, h)
            close()
        }
        drawPath(slash, Color.White)

        // Comic halftone dots along left ink half
        val step = (minOf(w, h) * 0.11f).coerceAtLeast(8f)
        var row = 0
        var y = step * 0.5f
        while (y < h) {
            var x = if (row % 2 == 0) step * 0.35f else step * 0.85f
            while (x < w * 0.46f) {
                drawCircle(
                    color = accent1.copy(alpha = 0.25f),
                    radius = step * 0.16f,
                    center = Offset(x, y)
                )
                x += step
            }
            y += step
            row++
        }

        // Corner starburst flash badge accent
        drawStarBurst(Offset(w * 0.86f, h * 0.22f), minOf(w, h) * 0.24f, minOf(w, h) * 0.14f, 9, accent1.copy(alpha = 0.9f))

        when (titleId) {
            "BREW00001" -> {
                // Isometric wireframe 3D cube with hard black comic shadow & bright faces
                val dx = r * 0.88f
                val dy = r * 0.48f
                fun drawCube(ox: Float, oy: Float, topCol: Color, leftCol: Color, rightCol: Color, edge: Color) {
                    val mx = cx + ox
                    val my = cy + oy
                    val top = Path().apply {
                        moveTo(mx, my - r); lineTo(mx + dx, my - dy); lineTo(mx, my); lineTo(mx - dx, my - dy); close()
                    }
                    val leftFace = Path().apply {
                        moveTo(mx - dx, my - dy); lineTo(mx, my); lineTo(mx, my + r); lineTo(mx - dx, my + dy); close()
                    }
                    val rightFace = Path().apply {
                        moveTo(mx + dx, my - dy); lineTo(mx, my); lineTo(mx, my + r); lineTo(mx + dx, my + dy); close()
                    }
                    drawPath(top, topCol)
                    drawPath(leftFace, leftCol)
                    drawPath(rightFace, rightCol)
                    drawPath(top, edge, style = Stroke(2.2f))
                    drawPath(leftFace, edge, style = Stroke(2.2f))
                    drawPath(rightFace, edge, style = Stroke(2.2f))
                }
                drawCube(5f, 5f, Color.Black, Color.Black, Color.Black, Color.Black)
                drawCube(0f, 0f, Color.White, accent1, accent2, Color.Black)
            }
            "BREW00002" -> {
                // High-voltage interference wave poster
                for (rowIdx in -3..3) {
                    val baseY = cy + rowIdx * (h * 0.105f)
                    val path = Path().apply {
                        for (i in 0..26) {
                            val t = i / 26f
                            val x = t * w
                            val yPt = baseY + sin(t * 2f * PI.toFloat() * 1.8f + rowIdx * 0.5f) * (h * 0.095f)
                            if (i == 0) moveTo(x, yPt) else lineTo(x, yPt)
                        }
                    }
                    val col = when (rowIdx) {
                        0 -> Color.White
                        -1, 1 -> accent1
                        else -> Color.Black.copy(alpha = 0.72f)
                    }
                    drawPath(path, col, style = Stroke(if (rowIdx == 0) 4.2f else 2.6f, cap = StrokeCap.Square))
                }
                drawStarBurst(Offset(cx, cy), r * 0.56f, r * 0.34f, 8, Color.Black)
                drawStarBurst(Offset(cx, cy), r * 0.44f, r * 0.25f, 8, accent2)
            }
            "BREW00003" -> {
                // 8-bar diagnostic matrix framed like a Persona battle meter
                val padX = w * 0.13f
                val barW = w * 0.56f
                val barH = (h * 0.68f) / 10f
                val startY = h * 0.16f
                for (i in 0..7) {
                    val yBar = startY + i * barH * 1.24f
                    val bw = barW * (0.64f + (i % 3) * 0.18f)
                    val fillCol = if (i % 3 == 0) Color.White else if (i % 3 == 1) Color.Black else accent1
                    drawRect(Color.Black, Offset(padX + 3f, yBar + 2.5f), Size(bw, barH * 0.78f))
                    drawRect(fillCol, Offset(padX, yBar), Size(bw, barH * 0.78f))
                    drawRect(Color.Black, Offset(padX, yBar), Size(bw, barH * 0.78f), style = Stroke(1.6f))
                    drawRect(accent2, Offset(padX - 8f, yBar), Size(5f, barH * 0.78f))
                }
                drawRect(Color.Black, Offset(padX + barW + 8f, startY), Size(w * 0.16f, barH * 9.5f))
                drawRect(Color.White, Offset(padX + barW + 6f, startY - 2f), Size(w * 0.16f, barH * 9.5f), style = Stroke(2.4f))
            }
            "BREW00004" -> {
                // Faceted crystalline octahedron with comic shadow & orbital slash
                val pTop = Offset(cx, cy - r * 1.06f)
                val pBot = Offset(cx, cy + r * 1.06f)
                val pL = Offset(cx - r * 0.92f, cy)
                val pR = Offset(cx + r * 0.92f, cy)
                val pMid = Offset(cx + r * 0.16f, cy + r * 0.14f)
                val shOff = Offset(5f, 5f)
                val outline = Path().apply {
                    moveTo(pTop.x + shOff.x, pTop.y + shOff.y)
                    lineTo(pR.x + shOff.x, pR.y + shOff.y)
                    lineTo(pBot.x + shOff.x, pBot.y + shOff.y)
                    lineTo(pL.x + shOff.x, pL.y + shOff.y)
                    close()
                }
                drawPath(outline, Color.Black)
                val f1 = Path().apply { moveTo(pTop.x, pTop.y); lineTo(pR.x, pR.y); lineTo(pMid.x, pMid.y); close() }
                val f2 = Path().apply { moveTo(pTop.x, pTop.y); lineTo(pL.x, pL.y); lineTo(pMid.x, pMid.y); close() }
                val f3 = Path().apply { moveTo(pBot.x, pBot.y); lineTo(pL.x, pL.y); lineTo(pMid.x, pMid.y); close() }
                val f4 = Path().apply { moveTo(pBot.x, pBot.y); lineTo(pR.x, pR.y); lineTo(pMid.x, pMid.y); close() }
                drawPath(f1, Color.White)
                drawPath(f2, accent1)
                drawPath(f3, Color(0xFF061634))
                drawPath(f4, accent2)
                listOf(pTop to pL, pTop to pR, pTop to pMid, pBot to pL, pBot to pR, pBot to pMid, pL to pMid, pR to pMid)
                    .forEach { (a, b) -> drawLine(Color.Black, a, b, 2.4f) }
            }
            "BREW00005" -> {
                // ZERO-VECTOR: bold comic arcade starfighter + invader wave + acid yellow laser slash
                val bw = w * 0.085f
                val bh = h * 0.09f
                for (rowIdx in 0..1) {
                    for (col in 0..4) {
                        val ix = w * 0.14f + col * (w * 0.16f)
                        val iy = h * 0.14f + rowIdx * (h * 0.17f)
                        drawRect(Color.Black, Offset(ix + 3f, iy + 3f), Size(bw, bh))
                        drawRect(if (rowIdx == 0) Color.White else accent1, Offset(ix, iy), Size(bw, bh))
                        drawRect(Color.Black, Offset(ix, iy), Size(bw, bh), style = Stroke(1.6f))
                    }
                }
                // High-energy laser bolts
                drawRect(accent1, Offset(cx - 3f, h * 0.36f), Size(6f, h * 0.25f))
                drawRect(accent2, Offset(cx - r * 0.42f, h * 0.45f), Size(4f, h * 0.16f))
                drawRect(accent2, Offset(cx + r * 0.42f - 4f, h * 0.45f), Size(4f, h * 0.16f))
                // Starfighter with hard black shadow
                fun shipAt(ox: Float, oy: Float) = Path().apply {
                    moveTo(cx + ox, h * 0.60f + oy)
                    lineTo(cx + r * 0.66f + ox, h * 0.87f + oy)
                    lineTo(cx + r * 0.18f + ox, h * 0.80f + oy)
                    lineTo(cx + ox, h * 0.90f + oy)
                    lineTo(cx - r * 0.18f + ox, h * 0.80f + oy)
                    lineTo(cx - r * 0.66f + ox, h * 0.87f + oy)
                    close()
                }
                drawPath(shipAt(4f, 4f), Color.Black)
                drawPath(shipAt(0f, 0f), Color.White)
                drawPath(shipAt(0f, 0f), Color.Black, style = Stroke(2.2f))
            }
            else -> {
                // Deterministic bold Persona poster emblem for user-imported ELF/fPKG titles
                val seed = abs(titleId.hashCode())
                val sides = 5 + (seed % 3)
                val rotDeg = (seed % 360) * PI / 180.0
                fun polyAt(ox: Float, oy: Float, rad: Float, phase: Double) = Path().apply {
                    for (i in 0 until sides) {
                        val ang = rotDeg + phase + (i * 2.0 * PI / sides)
                        val px = cx + ox + cos(ang).toFloat() * rad
                        val py = cy + oy + sin(ang).toFloat() * rad
                        if (i == 0) moveTo(px, py) else lineTo(px, py)
                    }
                    close()
                }
                drawPath(polyAt(4.5f, 4.5f, r * 1.05f, 0.0), Color.Black)
                drawPath(polyAt(0f, 0f, r * 1.05f, 0.0), Color.White)
                drawPath(polyAt(0f, 0f, r * 1.05f, 0.0), Color.Black, style = Stroke(2.5f))
                drawPath(polyAt(0f, 0f, r * 0.60f, PI / sides), accent1)
                drawPath(polyAt(0f, 0f, r * 0.60f, PI / sides), Color.Black, style = Stroke(1.8f))
                drawCircle(Color.Black, radius = r * 0.22f, center = Offset(cx, cy))
                drawCircle(accent2, radius = r * 0.13f, center = Offset(cx, cy))
            }
        }
    }
}

private data class PosterPalette(
    val bgDark: Color,
    val bgPop: Color,
    val accent1: Color,
    val accent2: Color
)

private fun DrawScope.drawStarBurst(
    center: Offset,
    rOuter: Float,
    rInner: Float,
    points: Int,
    color: Color
) {
    val total = points * 2
    val p = Path().apply {
        for (i in 0 until total) {
            val a = -PI / 2.0 + i * 2.0 * PI / total
            val rr = if (i % 2 == 0) rOuter else rInner
            val x = center.x + cos(a).toFloat() * rr
            val y = center.y + sin(a).toFloat() * rr
            if (i == 0) moveTo(x, y) else lineTo(x, y)
        }
        close()
    }
    drawPath(p, color)
}
