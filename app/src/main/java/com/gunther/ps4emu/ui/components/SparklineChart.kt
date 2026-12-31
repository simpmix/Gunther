package com.gunther.ps4emu.ui.components

import androidx.compose.foundation.Canvas
import androidx.compose.foundation.background
import androidx.compose.foundation.border
import androidx.compose.foundation.layout.*
import androidx.compose.foundation.shape.RoundedCornerShape
import androidx.compose.material3.Text
import androidx.compose.runtime.Composable
import androidx.compose.ui.Modifier
import androidx.compose.ui.draw.clip
import androidx.compose.ui.geometry.Offset
import androidx.compose.ui.graphics.Brush
import androidx.compose.ui.graphics.Color
import androidx.compose.ui.graphics.Path
import androidx.compose.ui.graphics.StrokeCap
import androidx.compose.ui.graphics.StrokeJoin
import androidx.compose.ui.graphics.drawscope.Stroke
import androidx.compose.ui.text.font.FontFamily
import androidx.compose.ui.unit.dp
import androidx.compose.ui.unit.sp
import com.gunther.ps4emu.ui.theme.Hairline
import com.gunther.ps4emu.ui.theme.MonoTabularStyle
import com.gunther.ps4emu.ui.theme.PureWhite
import com.gunther.ps4emu.ui.theme.RadiusControl
import com.gunther.ps4emu.ui.theme.TextMuted
import com.gunther.ps4emu.ui.theme.VoidBlack
import kotlin.math.max

@Composable
fun SparklineChart(
    label: String,
    values: List<Float>,
    readout: String,
    targetValue: Float? = null,
    modifier: Modifier = Modifier
) {
    Column(
        modifier = modifier
            .clip(RoundedCornerShape(RadiusControl))
            .background(VoidBlack)
            .border(1.dp, Hairline, RoundedCornerShape(RadiusControl))
            .padding(horizontal = 8.dp, vertical = 6.dp)
    ) {
        Row(
            modifier = Modifier.fillMaxWidth(),
            horizontalArrangement = Arrangement.SpaceBetween
        ) {
            Text(label, style = MonoTabularStyle, color = TextMuted, fontSize = 8.5.sp, letterSpacing = 1.sp)
            Text(readout, style = MonoTabularStyle, color = PureWhite, fontSize = 8.5.sp)
        }
        Spacer(Modifier.height(4.dp))
        Canvas(
            modifier = Modifier
                .fillMaxWidth()
                .height(26.dp)
        ) {
            val w = size.width
            val h = size.height
            // Subtle baseline grid line
            drawLine(
                color = Color(0xFF27272A),
                start = Offset(0f, h * 0.5f),
                end = Offset(w, h * 0.5f),
                strokeWidth = 1f
            )
            if (values.size < 2) return@Canvas
            val safeValues = values.map { if (it.isFinite() && it > 0f) it else 0f }
            val maxBase = max(safeValues.maxOrNull() ?: 1f, targetValue ?: 1f)
            val maxVal = max(maxBase, 1f)
            // Dashed 60Hz (16.6ms) target reference line when requested
            if (targetValue != null && targetValue > 0f) {
                val ty = h - ((targetValue / maxVal).coerceIn(0f, 1f) * (h - 4f)) - 2f
                var dx = 0f
                while (dx < w) {
                    drawLine(
                        color = Color(0xFF71717A),
                        start = Offset(dx, ty),
                        end = Offset((dx + 5f).coerceAtMost(w), ty),
                        strokeWidth = 1f
                    )
                    dx += 9f
                }
            }
            val stepX = w / (safeValues.size - 1).coerceAtLeast(1)
            val path = Path()
            val fillPath = Path()
            var lastX = 0f
            var lastY = h - 2f
            safeValues.forEachIndexed { idx, v ->
                val x = idx * stepX
                val y = h - ((v / maxVal).coerceIn(0f, 1f) * (h - 4f)) - 2f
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
                    colors = listOf(PureWhite.copy(alpha = 0.22f), Color.Transparent),
                    startY = 0f,
                    endY = h
                )
            )
            drawPath(
                path = path,
                color = PureWhite,
                style = Stroke(width = 2.0f, cap = StrokeCap.Round, join = StrokeJoin.Round)
            )
            // Live sample anchor dot on trailing edge
            drawCircle(color = PureWhite, radius = 2.6f, center = Offset(lastX, lastY))
        }
    }
}
