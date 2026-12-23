package com.gunther.ps4emu.ui.theme

import androidx.compose.material3.MaterialTheme
import androidx.compose.material3.darkColorScheme
import androidx.compose.runtime.Composable
import androidx.compose.ui.graphics.Color

val ObsidianBg = Color(0xFF090C16)
val SurfaceCard = Color(0xFF12182B)
val SurfaceElevated = Color(0xFF1A233E)
val PsBlue = Color(0xFF3B82FF)
val PsCyan = Color(0xFF22D3EE)
val PsViolet = Color(0xFF8B5CF6)
val EmeraldOk = Color(0xFF34D399)
val AmberWarn = Color(0xFFFBBF24)
val RoseErr = Color(0xFFF87171)
val TextPrimary = Color(0xFFF1F5F9)
val TextMuted = Color(0xFF94A3B8)

private val GuntherColorScheme = darkColorScheme(
    primary = PsBlue,
    onPrimary = Color.White,
    secondary = PsCyan,
    onSecondary = Color(0xFF031525),
    tertiary = PsViolet,
    background = ObsidianBg,
    onBackground = TextPrimary,
    surface = SurfaceCard,
    onSurface = TextPrimary,
    surfaceVariant = SurfaceElevated,
    onSurfaceVariant = TextMuted,
    error = RoseErr
)

@Composable
fun GuntherTheme(content: @Composable () -> Unit) {
    MaterialTheme(
        colorScheme = GuntherColorScheme,
        content = content
    )
}
