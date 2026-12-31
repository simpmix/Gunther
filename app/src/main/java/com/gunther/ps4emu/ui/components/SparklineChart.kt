package com.gunther.ps4emu.ui.components

import androidx.compose.foundation.Canvas
import androidx.compose.foundation.background
import androidx.compose.foundation.border
import androidx.compose.foundation.layout.*
import androidx.compose.material3.Text
import androidx.compose.runtime.Composable
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.geometry.Offset
import androidx.compose.ui.graphics.Brush
import androidx.compose.ui.graphics.Color
import androidx.compose.ui.graphics.Path
import androidx.compose.ui.graphics.StrokeCap
import androidx.compose.ui.graphics.StrokeJoin
import androidx.compose.ui.graphics.drawscope.Stroke
import androidx.compose.ui.text.font.FontWeight
import androidx.compose.ui.unit.dp
import androidx.compose.ui.unit.sp
import com.gunther.ps4emu.ui.theme.MonoTabularStyle
import com.gunther.ps4emu.ui.theme.P
import kotlin.math.max

/**
 * Refined telemetry sparkline with smooth curved interpolation, subtle gradient wash,
 * hairline target marker, and glowing trailing sample dot.
 */
@Composable
fun SparklineChart(
    label: String,
    values: List<Float>,
    readout: String,
    targetValue: Float? = null,
    accentColor: Color = Color.Unspecified,
    modifier: Modifier = Modifier
) {
    val palette = P
    val accent = if (accentColor == Color.Unspecified) palette.cyan else accentColor

    Column(
        modifier = modifier
            .background(palette.inkDark)
            .border(1.dp, palette.border)
            .padding(horizontal = 8.dp, vertical = 6.dp)
    ) {
        Row(
            modifier = Modifier.fillMaxWidth(),
            horizontalArrangement = Arrangement.SpaceBetween,
            verticalAlignment = Alignment.CenterVertically
        ) {
            Row(
                verticalAlignment = Alignment.CenterVertically,
                horizontalArrangement = Arrangement.spacedBy(5.dp)
            ) {
                Box(
                    modifier = Modifier
                        .size(width = 6.dp, height = 6.dp)
                        .background(accent)
                )
                Text(
                    text = label,
                    style = MonoTabularStyle,
                    color = accent,
                    fontSize = 7.6.sp,
                    fontWeight = FontWeight.Black,
                    letterSpacing = 0.9.sp
                )
            }
            Text(
                text = readout,
                style = MonoTabularStyle,
                color = palette.textMuted,
                fontSize = 8.2.sp,
                fontWeight = FontWeight.SemiBold
            )
        }
        Spacer(Modifier.height(5.dp))
        Canvas(
            modifier = Modifier
                .fillMaxWidth()
                .height(32.dp)
        ) {
            val w = size.width
            val h = size.height
            // Whisper-light horizontal reference guides
            drawLine(palette.border.copy(alpha = 0.5f), Offset(0f, h * 0.25f), Offset(w, h * 0.25f), 0.8f)
            drawLine(palette.border.copy(alpha = 0.7f), Offset(0f, h * 0.50f), Offset(w, h * 0.50f), 0.8f)
            drawLine(palette.border.copy(alpha = 0.5f), Offset(0f, h * 0.75f), Offset(w, h * 0.75f), 0.8f)

            if (values.size < 2) return@Canvas
            val safeValues = values.map { if (it.isFinite() && it > 0f) it else 0f }
            val maxBase = max(safeValues.maxOrNull() ?: 1f, targetValue ?: 1f)
            val maxVal = max(maxBase * 1.1f, 1f)

            // Restrained dashed target line (e.g., 16.6ms 60Hz budget)
            if (targetValue != null && targetValue > 0f) {
                val ty = h - ((targetValue / maxVal).coerceIn(0f, 1f) * (h - 6f)) - 3f
                var dx = 0f
                while (dx < w) {
                    drawLine(
                        color = palette.yellow.copy(alpha = 0.65f),
                        start = Offset(dx, ty),
                        end = Offset((dx + 5f).coerceAtMost(w), ty),
                        strokeWidth = 1.1f
                    )
                    dx += 9f
                }
            }

            val stepX = w / (safeValues.size - 1).coerceAtLeast(1)
            val points = safeValues.mapIndexed { idx, v ->
                Offset(
                    x = idx * stepX,
                    y = h - ((v / maxVal).coerceIn(0f, 1f) * (h - 6f)) - 3f
                )
            }

            val linePath = Path().apply {
                moveTo(points.first().x, points.first().y)
                for (i in 0 until points.lastIndex) {
                    val p0 = points[i]
                    val p1 = points[i + 1]
                    val midX = (p0.x + p1.x) * 0.5f
                    cubicTo(midX, p0.y, midX, p1.y, p1.x, p1.y)
                }
            }
            val fillPath = Path().apply {
                addPath(linePath)
                lineTo(points.last().x, h)
                lineTo(points.first().x, h)
                close()
            }

            drawPath(
                path = fillPath,
                brush = Brush.verticalGradient(
                    colors = listOf(accent.copy(alpha = 0.28f), Color.Transparent),
                    startY = 0f,
                    endY = h
                )
            )
            drawPath(
                path = linePath,
                color = accent,
                style = Stroke(width = 2f, cap = StrokeCap.Round, join = StrokeJoin.Round)
            )

            // Crisp glowing trailing endpoint dot
            val last = points.last()
            drawCircle(color = accent.copy(alpha = 0.28f), radius = 6.5f, center = last)
            drawCircle(color = accent, radius = 3f, center = last)
            drawCircle(color = palette.ink, radius = 1.4f, center = last)
        }
    }
}
