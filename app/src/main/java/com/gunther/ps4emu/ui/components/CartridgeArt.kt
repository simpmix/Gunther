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
import kotlin.math.cos
import kotlin.math.sin

/**
 * Bespoke monochrome geometric sleeve artwork drawn per Title ID so no cartridge
 * looks like an empty gray box.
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

        // Subtle dark blueprint hairlines
        drawLine(Color.White.copy(alpha = 0.08f), Offset(0f, cy), Offset(w, cy), 1f)
        drawLine(Color.White.copy(alpha = 0.08f), Offset(cx, 0f), Offset(cx, h), 1f)

        when (titleId) {
            "BREW00001" -> {
                // Isometric wireframe 3D cube with solid white top face
                val dx = r * 0.86f
                val dy = r * 0.48f
                val top = Path().apply {
                    moveTo(cx, cy - r)
                    lineTo(cx + dx, cy - dy)
                    lineTo(cx, cy)
                    lineTo(cx - dx, cy - dy)
                    close()
                }
                drawPath(top, Color.White)
                drawLine(Color.White.copy(alpha = 0.9f), Offset(cx - dx, cy - dy), Offset(cx - dx, cy + dy), 2f)
                drawLine(Color.White.copy(alpha = 0.9f), Offset(cx + dx, cy - dy), Offset(cx + dx, cy + dy), 2f)
                drawLine(Color.White.copy(alpha = 0.9f), Offset(cx, cy), Offset(cx, cy + r), 2f)
                drawLine(Color.White.copy(alpha = 0.9f), Offset(cx - dx, cy + dy), Offset(cx, cy + r), 2f)
                drawLine(Color.White.copy(alpha = 0.9f), Offset(cx + dx, cy + dy), Offset(cx, cy + r), 2f)
            }
            "BREW00002" -> {
                // Moire / interference wave lines
                for (row in -3..3) {
                    val baseY = cy + row * (h * 0.095f)
                    val path = Path().apply {
                        for (i in 0..24) {
                            val t = i / 24f
                            val x = t * w
                            val y = baseY + sin(t * 2f * PI.toFloat() * 1.5f + row * 0.55f) * (h * 0.09f)
                            if (i == 0) moveTo(x, y) else lineTo(x, y)
                        }
                    }
                    drawPath(path, Color.White.copy(alpha = if (row == 0) 1f else 0.35f + (3 - kotlin.math.abs(row)) * 0.12f), style = Stroke(if (row == 0) 2.2f else 1.4f))
                }
            }
            "BREW00003" -> {
                // 8-bar diagnostic matrix + vertical pad column
                val padX = w * 0.14f
                val barW = w * 0.54f
                val barH = (h * 0.68f) / 10f
                val startY = h * 0.16f
                for (i in 0..7) {
                    drawRect(
                        color = Color.White.copy(alpha = if (i % 2 == 0) 0.95f else 0.55f),
                        topLeft = Offset(padX, startY + i * barH * 1.25f),
                        size = Size(barW, barH * 0.78f)
                    )
                }
                drawRect(
                    color = Color.White,
                    topLeft = Offset(padX + barW + 4f, startY),
                    size = Size(w * 0.16f, barH * 9.5f),
                    style = Stroke(1.8f)
                )
            }
            "BREW00004" -> {
                // Faceted crystalline octahedron silhouette
                val pTop = Offset(cx, cy - r * 1.05f)
                val pBot = Offset(cx, cy + r * 1.05f)
                val pL = Offset(cx - r * 0.9f, cy)
                val pR = Offset(cx + r * 0.9f, cy)
                val pMid = Offset(cx + r * 0.18f, cy + r * 0.14f)
                val facet = Path().apply {
                    moveTo(pTop.x, pTop.y); lineTo(pR.x, pR.y); lineTo(pMid.x, pMid.y); close()
                }
                drawPath(facet, Color.White)
                val edges = listOf(pTop to pL, pTop to pR, pTop to pMid, pBot to pL, pBot to pR, pBot to pMid, pL to pMid, pR to pMid)
                edges.forEach { (a, b) -> drawLine(Color.White, a, b, 1.8f) }
            }
            "BREW00005" -> {
                // ZERO-VECTOR arcade starfighter + invader formation + laser bolt
                val bw = w * 0.08f
                val bh = h * 0.085f
                for (row in 0..1) {
                    for (col in 0..4) {
                        val ix = w * 0.16f + col * (w * 0.155f)
                        val iy = h * 0.16f + row * (h * 0.16f)
                        drawRect(
                            color = Color.White.copy(alpha = if (row == 0) 0.95f else 0.62f),
                            topLeft = Offset(ix, iy),
                            size = Size(bw, bh)
                        )
                    }
                }
                // Vertical plasma bolt
                drawRect(Color.White, topLeft = Offset(cx - 2f, h * 0.44f), size = Size(4f, h * 0.18f))
                // Player starfighter silhouette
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
                // User-imported ELF hex reticle emblem
                val hex = Path().apply {
                    for (i in 0..5) {
                        val ang = (i * 60.0 - 30.0) * PI / 180.0
                        val px = cx + cos(ang).toFloat() * r
                        val py = cy + sin(ang).toFloat() * r
                        if (i == 0) moveTo(px, py) else lineTo(px, py)
                    }
                    close()
                }
                drawPath(hex, Color.White, style = Stroke(2f))
                drawCircle(Color.White, radius = r * 0.25f, center = Offset(cx, cy))
            }
        }
    }
}
