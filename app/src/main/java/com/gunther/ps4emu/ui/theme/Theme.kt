package com.gunther.ps4emu.ui.theme

import androidx.compose.foundation.Canvas
import androidx.compose.foundation.layout.fillMaxSize
import androidx.compose.material3.MaterialTheme
import androidx.compose.material3.darkColorScheme
import androidx.compose.runtime.Composable
import androidx.compose.ui.Modifier
import androidx.compose.ui.geometry.Offset
import androidx.compose.ui.graphics.Color
import androidx.compose.ui.text.TextStyle
import androidx.compose.ui.text.font.FontFamily
import androidx.compose.ui.unit.dp

// Pure OLED monochrome hardware-manual design palette
val VoidBlack = Color(0xFF000000)
val CarbonBg = Color(0xFF060607)
val ObsidianBg = VoidBlack
val SurfaceCard = Color(0xFF0C0C0E)
val SurfaceElevated = Color(0xFF16161A)
val Hairline = Color(0xFF27272A)
val HairlineStrong = Color(0xFF52525B)
val PureWhite = Color(0xFFFFFFFF)
val OffWhite = Color(0xFFE4E4E7)
val TextPrimary = Color(0xFFFAFAFA)
val TextMuted = Color(0xFFA1A1AA)
val ZincDim = Color(0xFF71717A)

// Legacy aliases kept strictly monochrome so every screen stays sleek B&W
val PsBlue = PureWhite
val PsCyan = OffWhite
val PsViolet = TextMuted
val EmeraldOk = PureWhite
val AmberWarn = OffWhite
val RoseErr = PureWhite

// Sharp industrial corner radii (anti-rounded-slop)
val RadiusPanel = 4.dp
val RadiusControl = 3.dp
val RadiusBadge = 2.dp

// Tabular monospace style for aligned hex dumps, counters, and metrics
val MonoTabularStyle = TextStyle(
    fontFamily = FontFamily.Monospace,
    fontFeatureSettings = "tnum"
)

private val GuntherMonochromeScheme = darkColorScheme(
    primary = PureWhite,
    onPrimary = VoidBlack,
    secondary = OffWhite,
    onSecondary = VoidBlack,
    tertiary = TextMuted,
    onTertiary = VoidBlack,
    background = VoidBlack,
    onBackground = TextPrimary,
    surface = SurfaceCard,
    onSurface = TextPrimary,
    surfaceVariant = SurfaceElevated,
    onSurfaceVariant = TextMuted,
    outline = HairlineStrong,
    outlineVariant = Hairline,
    error = PureWhite,
    onError = VoidBlack
)

/**
 * Subtle hardware-drafting dot grid background rendered efficiently on GPU canvas.
 */
@Composable
fun BlueprintDotGrid(
    modifier: Modifier = Modifier,
    spacingDp: Float = 18f,
    dotColor: Color = Color(0xFF1F1F23)
) {
    Canvas(modifier = modifier.fillMaxSize()) {
        val step = spacingDp * density
        if (step <= 4f) return@Canvas
        val r = 0.85f * density
        var y = step * 0.5f
        while (y < size.height) {
            var x = step * 0.5f
            while (x < size.width) {
                drawCircle(color = dotColor, radius = r, center = Offset(x, y))
                x += step
            }
            y += step
        }
    }
}

/**
 * Crisp 4-corner registration bracket ticks drawn around hardware panels or viewports.
 */
@Composable
fun CornerRegistrationTicks(
    modifier: Modifier = Modifier,
    color: Color = Color(0xFF71717A),
    armDp: Float = 8f,
    strokeDp: Float = 1.2f
) {
    Canvas(modifier = modifier.fillMaxSize()) {
        val a = armDp * density
        val sw = strokeDp * density
        val w = size.width
        val h = size.height
        // TL
        drawLine(color, Offset(0f, 0f), Offset(a, 0f), sw)
        drawLine(color, Offset(0f, 0f), Offset(0f, a), sw)
        // TR
        drawLine(color, Offset(w, 0f), Offset(w - a, 0f), sw)
        drawLine(color, Offset(w, 0f), Offset(w, a), sw)
        // BL
        drawLine(color, Offset(0f, h), Offset(a, h), sw)
        drawLine(color, Offset(0f, h), Offset(0f, h - a), sw)
        // BR
        drawLine(color, Offset(w, h), Offset(w - a, h), sw)
        drawLine(color, Offset(w, h), Offset(w, h - a), sw)
    }
}

@Composable
fun GuntherTheme(content: @Composable () -> Unit) {
    MaterialTheme(
        colorScheme = GuntherMonochromeScheme,
        content = content
    )
}
