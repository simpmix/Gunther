package com.gunther.ps4emu.ui.components

import androidx.compose.foundation.Canvas
import androidx.compose.foundation.background
import androidx.compose.foundation.border
import androidx.compose.foundation.layout.*
import androidx.compose.material3.Text
import androidx.compose.runtime.Composable
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.draw.clip
import androidx.compose.ui.draw.drawBehind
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
import com.gunther.ps4emu.ui.theme.SlantRectShape
import kotlin.math.max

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
    val labelFg = if (accent == palette.yellow || accent == palette.cyan || accent == palette.ink) palette.inkDark else palette.onPrimary

    Column(
        modifier = modifier
            .drawBehind {
                drawRect(
                    color = accent.copy(alpha = 0.85f),
                    topLeft = Offset(2.5.dp.toPx(), 2.5.dp.toPx()),
                    size = size
                )
            }
            .background(palette.inkDark)
            .border(1.5.dp, palette.ink)
            .padding(horizontal = 8.dp, vertical = 6.dp)
    ) {
        Row(
            modifier = Modifier.fillMaxWidth(),
            horizontalArrangement = Arrangement.SpaceBetween,
            verticalAlignment = Alignment.CenterVertically
        ) {
            Box(
                modifier = Modifier
                    .clip(SlantRectShape(4.dp))
                    .background(accent)
                    .padding(horizontal = 6.dp, vertical = 1.dp)
            ) {
                Text(
                    text = label,
                    style = MonoTabularStyle,
                    color = labelFg,
                    fontSize = 7.5.sp,
                    fontWeight = FontWeight.Black,
                    letterSpacing = 0.8.sp
                )
            }
            Text(
                text = readout,
                style = MonoTabularStyle,
                color = palette.ink,
                fontSize = 8.5.sp,
                fontWeight = FontWeight.Bold
            )
        }
        Spacer(Modifier.height(5.dp))
        Canvas(
            modifier = Modifier
                .fillMaxWidth()
                .height(30.dp)
        ) {
            val w = size.width
            val h = size.height
            // Crisp diagonal graphic ticks & mid baseline
            drawLine(
                color = palette.border,
                start = Offset(0f, h * 0.5f),
                end = Offset(w, h * 0.5f),
                strokeWidth = 1f
            )
            var gx = 0f
            while (gx < w) {
                drawLine(
                    color = palette.ink.copy(alpha = 0.08f),
                    start = Offset(gx, 0f),
                    end = Offset((gx + 8f).coerceAtMost(w), h),
                    strokeWidth = 1f
                )
                gx += 18f
            }
            if (values.size < 2) return@Canvas
            val safeValues = values.map { if (it.isFinite() && it > 0f) it else 0f }
            val maxBase = max(safeValues.maxOrNull() ?: 1f, targetValue ?: 1f)
            val maxVal = max(maxBase, 1f)

            // High-contrast dashed target threshold marker (e.g. 16.6ms 60Hz)
            if (targetValue != null && targetValue > 0f) {
                val ty = h - ((targetValue / maxVal).coerceIn(0f, 1f) * (h - 6f)) - 3f
                var dx = 0f
                while (dx < w) {
                    drawLine(
                        color = palette.yellow,
                        start = Offset(dx, ty),
                        end = Offset((dx + 6f).coerceAtMost(w), ty),
                        strokeWidth = 1.6f
                    )
                    dx += 10f
                }
                drawRect(
                    color = palette.yellow,
                    topLeft = Offset(0f, ty - 2.5f),
                    size = androidx.compose.ui.geometry.Size(5f, 5f)
                )
            }

            val stepX = w / (safeValues.size - 1).coerceAtLeast(1)
            val path = Path()
            val fillPath = Path()
            var lastX = 0f
            var lastY = h - 3f
            safeValues.forEachIndexed { idx, v ->
                val x = idx * stepX
                val y = h - ((v / maxVal).coerceIn(0f, 1f) * (h - 6f)) - 3f
                if (idx == 0) {
                    path.moveTo(x, y)
                    fillPath.moveTo(x, h)
                    fillPath.lineTo(x, y)
                } else {
                    path.lineTo(x, y)
                    fillPath.lineTo(x, y)
                }
                lastX = x
                lastY = y
            }
            fillPath.lineTo(lastX, h)
            fillPath.close()
            drawPath(
                path = fillPath,
                brush = Brush.verticalGradient(
                    colors = listOf(accent.copy(alpha = 0.42f), accent.copy(alpha = 0.04f)),
                    startY = 0f,
                    endY = h
                )
            )
            // Under-stroke ink edge for sharp comic pop
            drawPath(
                path = path,
                color = palette.inkDark,
                style = Stroke(width = 4.2f, cap = StrokeCap.Square, join = StrokeJoin.Miter)
            )
            drawPath(
                path = path,
                color = accent,
                style = Stroke(width = 2.4f, cap = StrokeCap.Square, join = StrokeJoin.Miter)
            )
            // Sharp diamond trailing sample marker
            val dm = 4.2f
            val diamond = Path().apply {
                moveTo(lastX, lastY - dm)
                lineTo(lastX + dm, lastY)
                lineTo(lastX, lastY + dm)
                lineTo(lastX - dm, lastY)
                close()
            }
            drawPath(diamond, palette.ink)
            drawPath(diamond, palette.inkDark, style = Stroke(width = 1.2f))
        }
    }
}
