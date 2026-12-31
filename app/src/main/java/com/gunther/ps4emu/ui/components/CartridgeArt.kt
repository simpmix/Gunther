package com.gunther.ps4emu.ui.components

import androidx.compose.foundation.Canvas
import androidx.compose.foundation.layout.fillMaxSize
import androidx.compose.runtime.Composable
import androidx.compose.ui.Modifier
import androidx.compose.ui.geometry.Offset
import androidx.compose.ui.geometry.Size
import androidx.compose.ui.graphics.Color
import androidx.compose.ui.graphics.Path
import androidx.compose.ui.graphics.drawscope.Stroke
import kotlin.math.PI
import kotlin.math.abs
import kotlin.math.cos
import kotlin.math.sin

/**
 * Bespoke monochrome geometric sleeve artwork drawn per Title ID with subtle scanlines,
 * registration hairlines, and deterministic generative emblems for user-imported titles.
 */
@Composable
fun CartridgeArt(
    titleId: String,
    modifier: Modifier = Modifier
) {
    Canvas(modifier = modifier.fillMaxSize()) {
        val w = size.width
        val h = size.height
        val cx = w * 0.5f
        val cy = h * 0.5f
        val r = minOf(w, h) * 0.34f

        // Subtle horizontal CRT micro-scanlines & registration crosshairs
        var sy = 0f
        while (sy < h) {
            drawLine(Color.White.copy(alpha = 0.03f), Offset(0f, sy), Offset(w, sy), 1f)
            sy += 6f
        }
        drawLine(Color.White.copy(alpha = 0.09f), Offset(0f, cy), Offset(w, cy), 1f)
        drawLine(Color.White.copy(alpha = 0.09f), Offset(cx, 0f), Offset(cx, h), 1f)
        val tick = minOf(w, h) * 0.08f
        drawLine(Color.White.copy(alpha = 0.25f), Offset(6f, 6f), Offset(6f + tick, 6f), 1.2f)
        drawLine(Color.White.copy(alpha = 0.25f), Offset(6f, 6f), Offset(6f, 6f + tick), 1.2f)
        drawLine(Color.White.copy(alpha = 0.25f), Offset(w - 6f, h - 6f), Offset(w - 6f - tick, h - 6f), 1.2f)
        drawLine(Color.White.copy(alpha = 0.25f), Offset(w - 6f, h - 6f), Offset(w - 6f, h - 6f - tick), 1.2f)

        when (titleId) {
            "BREW00001" -> {
                // Isometric wireframe 3D cube with solid top face & inner depth axis
                val dx = r * 0.86f
                val dy = r * 0.48f
                val top = Path().apply {
                    moveTo(cx, cy - r)
                    lineTo(cx + dx, cy - dy)
                    lineTo(cx, cy)
                    lineTo(cx - dx, cy - dy)
                    close()
                }
                val leftFace = Path().apply {
                    moveTo(cx - dx, cy - dy)
                    lineTo(cx, cy)
                    lineTo(cx, cy + r)
                    lineTo(cx - dx, cy + dy)
                    close()
                }
                drawPath(top, Color.White)
                drawPath(leftFace, Color.White.copy(alpha = 0.22f))
                drawLine(Color.White.copy(alpha = 0.92f), Offset(cx - dx, cy - dy), Offset(cx - dx, cy + dy), 2f)
                drawLine(Color.White.copy(alpha = 0.92f), Offset(cx + dx, cy - dy), Offset(cx + dx, cy + dy), 2f)
                drawLine(Color.White.copy(alpha = 0.92f), Offset(cx, cy), Offset(cx, cy + r), 2f)
                drawLine(Color.White.copy(alpha = 0.92f), Offset(cx - dx, cy + dy), Offset(cx, cy + r), 2f)
                drawLine(Color.White.copy(alpha = 0.92f), Offset(cx + dx, cy + dy), Offset(cx, cy + r), 2f)
            }
            "BREW00002" -> {
                // Moire / interference wave lines + center amplitude reticle
                for (row in -3..3) {
                    val baseY = cy + row * (h * 0.095f)
                    val path = Path().apply {
                        for (i in 0..28) {
                            val t = i / 28f
                            val x = t * w
                            val y = baseY + sin(t * 2f * PI.toFloat() * 1.6f + row * 0.55f) * (h * 0.09f)
                            if (i == 0) moveTo(x, y) else lineTo(x, y)
                        }
                    }
                    drawPath(
                        path,
                        Color.White.copy(alpha = if (row == 0) 1f else 0.35f + (3 - abs(row)) * 0.12f),
                        style = Stroke(if (row == 0) 2.2f else 1.4f)
                    )
                }
                drawCircle(Color.White.copy(alpha = 0.3f), radius = r * 0.72f, center = Offset(cx, cy), style = Stroke(1f))
            }
            "BREW00003" -> {
                // 8-bar diagnostic matrix + vertical pad column + pass markers
                val padX = w * 0.14f
                val barW = w * 0.54f
                val barH = (h * 0.68f) / 10f
                val startY = h * 0.16f
                for (i in 0..7) {
                    val y = startY + i * barH * 1.25f
                    drawRect(
                        color = Color.White.copy(alpha = if (i % 2 == 0) 0.95f else 0.58f),
                        topLeft = Offset(padX, y),
                        size = Size(barW * (0.68f + (i % 3) * 0.16f), barH * 0.78f)
                    )
                    drawRect(
                        color = Color.White,
                        topLeft = Offset(padX - 6f, y),
                        size = Size(3.5f, barH * 0.78f)
                    )
                }
                drawRect(
                    color = Color.White,
                    topLeft = Offset(padX + barW + 6f, startY),
                    size = Size(w * 0.15f, barH * 9.5f),
                    style = Stroke(1.8f)
                )
            }
            "BREW00004" -> {
                // Faceted crystalline octahedron silhouette + orbital ring
                val pTop = Offset(cx, cy - r * 1.05f)
                val pBot = Offset(cx, cy + r * 1.05f)
                val pL = Offset(cx - r * 0.9f, cy)
                val pR = Offset(cx + r * 0.9f, cy)
                val pMid = Offset(cx + r * 0.18f, cy + r * 0.14f)
                val facet = Path().apply {
                    moveTo(pTop.x, pTop.y); lineTo(pR.x, pR.y); lineTo(pMid.x, pMid.y); close()
                }
                val facet2 = Path().apply {
                    moveTo(pBot.x, pBot.y); lineTo(pL.x, pL.y); lineTo(pMid.x, pMid.y); close()
                }
                drawPath(facet, Color.White)
                drawPath(facet2, Color.White.copy(alpha = 0.28f))
                val edges = listOf(pTop to pL, pTop to pR, pTop to pMid, pBot to pL, pBot to pR, pBot to pMid, pL to pMid, pR to pMid)
                edges.forEach { (a, b) -> drawLine(Color.White, a, b, 1.8f) }
                drawCircle(Color.White.copy(alpha = 0.24f), radius = r * 1.18f, center = Offset(cx, cy), style = Stroke(1f))
            }
            "BREW00005" -> {
                // ZERO-VECTOR arcade starfighter + invader formation + dual plasma bolts
                val bw = w * 0.08f
                val bh = h * 0.085f
                for (row in 0..1) {
                    for (col in 0..4) {
                        val ix = w * 0.16f + col * (w * 0.155f)
                        val iy = h * 0.14f + row * (h * 0.16f)
                        drawRect(
                            color = Color.White.copy(alpha = if (row == 0) 0.95f else 0.62f),
                            topLeft = Offset(ix, iy),
                            size = Size(bw, bh)
                        )
                    }
                }
                drawRect(Color.White, topLeft = Offset(cx - 2f, h * 0.42f), size = Size(4f, h * 0.18f))
                drawRect(Color.White.copy(alpha = 0.5f), topLeft = Offset(cx - r * 0.36f, h * 0.49f), size = Size(2.5f, h * 0.11f))
                drawRect(Color.White.copy(alpha = 0.5f), topLeft = Offset(cx + r * 0.36f - 2.5f, h * 0.49f), size = Size(2.5f, h * 0.11f))
                val ship = Path().apply {
                    moveTo(cx, h * 0.64f)
                    lineTo(cx + r * 0.56f, h * 0.85f)
                    lineTo(cx + r * 0.16f, h * 0.80f)
                    lineTo(cx, h * 0.87f)
                    lineTo(cx - r * 0.16f, h * 0.80f)
                    lineTo(cx - r * 0.56f, h * 0.85f)
                    close()
                }
                drawPath(ship, Color.White)
            }
            else -> {
                // Deterministic procedural geometric sleeve emblem keyed to Title ID hash
                val seed = abs(titleId.hashCode())
                val sides = 5 + (seed % 4)
                val rotDeg = (seed % 360) * PI / 180.0
                val outerPoly = Path().apply {
                    for (i in 0 until sides) {
                        val ang = rotDeg + (i * 2.0 * PI / sides)
                        val px = cx + cos(ang).toFloat() * r
                        val py = cy + sin(ang).toFloat() * r
                        if (i == 0) moveTo(px, py) else lineTo(px, py)
                    }
                    close()
                }
                drawPath(outerPoly, Color.White, style = Stroke(2f))
                val innerPoly = Path().apply {
                    for (i in 0 until sides) {
                        val ang = rotDeg + PI / sides + (i * 2.0 * PI / sides)
                        val px = cx + cos(ang).toFloat() * (r * 0.54f)
                        val py = cy + sin(ang).toFloat() * (r * 0.54f)
                        if (i == 0) moveTo(px, py) else lineTo(px, py)
                    }
                    close()
                }
                drawPath(innerPoly, Color.White.copy(alpha = 0.25f))
                drawCircle(Color.White, radius = r * 0.18f, center = Offset(cx, cy))
            }
        }
    }
}
