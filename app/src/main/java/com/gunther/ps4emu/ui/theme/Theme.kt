package com.gunther.ps4emu.ui.theme

import androidx.compose.material3.MaterialTheme
import androidx.compose.material3.darkColorScheme
import androidx.compose.runtime.Composable
import androidx.compose.ui.graphics.Color

// Pure OLED monochrome design palette
val VoidBlack = Color(0xFF000000)
val CarbonBg = Color(0xFF070707)
val ObsidianBg = VoidBlack
val SurfaceCard = Color(0xFF0E0E10)
val SurfaceElevated = Color(0xFF18181B)
val Hairline = Color(0xFF27272A)
val HairlineStrong = Color(0xFF3F3F46)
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

@Composable
fun GuntherTheme(content: @Composable () -> Unit) {
    MaterialTheme(
        colorScheme = GuntherMonochromeScheme,
        content = content
    )
}
