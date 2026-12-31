package com.gunther.ps4emu.ui.theme

import androidx.compose.foundation.Canvas
import androidx.compose.foundation.layout.fillMaxSize
import androidx.compose.material3.MaterialTheme
import androidx.compose.material3.darkColorScheme
import androidx.compose.runtime.Composable
import androidx.compose.runtime.CompositionLocalProvider
import androidx.compose.runtime.Immutable
import androidx.compose.runtime.staticCompositionLocalOf
import androidx.compose.ui.Modifier
import androidx.compose.ui.geometry.Offset
import androidx.compose.ui.graphics.Color
import androidx.compose.ui.graphics.StrokeCap
import androidx.compose.ui.text.TextStyle
import androidx.compose.ui.text.font.FontFamily
import androidx.compose.ui.unit.dp

/**
 * Three handcrafted live Persona-inspired high-contrast palettes:
 * - PHANTOM (P5): Phantom Crimson, Pitch Black, Stark White, Electric Cyan, Acid Yellow, Hot Magenta
 * - VELVET (P3): Electric Cobalt, Deep Midnight, Stark White, Aqua Cyan, Signal Gold
 * - MIDNIGHT (P4): TV Signal Yellow, Ink Black, Stark White, Neon Crimson, Electric Teal
 */
enum class PersonaThemePreset(
    val id: Int,
    val displayName: String,
    val code: String,
    val tagline: String
) {
    PHANTOM(0, "PHANTOM", "P5", "CRIMSON CUTOUT"),
    VELVET(1, "VELVET", "P3", "COBALT ARC"),
    MIDNIGHT(2, "MIDNIGHT", "P4", "TV SIGNAL");

    companion object {
        fun fromId(id: Int): PersonaThemePreset = entries.firstOrNull { it.id == id } ?: PHANTOM
    }
}

@Immutable
data class PersonaPalette(
    val preset: PersonaThemePreset,
    val primary: Color,
    val primaryBright: Color,
    val onPrimary: Color,
    val bg: Color,
    val surface: Color,
    val surfaceElevated: Color,
    val ink: Color,
    val inkDark: Color,
    val textMuted: Color,
    val textDim: Color,
    val border: Color,
    val borderStrong: Color,
    val cyan: Color,      // FPS / Speed / HP feel
    val magenta: Color,   // JIT / Cache / SP feel
    val yellow: Color,    // Active / Warning / Turbo
    val danger: Color,    // Fault / Error / Alert
    val slashPrimary: Color,
    val slashSecondary: Color,
    val halftoneColor: Color,
    val shadowColor: Color
)

val PhantomPalette = PersonaPalette(
    preset = PersonaThemePreset.PHANTOM,
    primary = Color(0xFFE60012),
    primaryBright = Color(0xFFFF1A2E),
    onPrimary = Color(0xFFFFFFFF),
    bg = Color(0xFF060608),
    surface = Color(0xFF101016),
    surfaceElevated = Color(0xFF191922),
    ink = Color(0xFFFFFFFF),
    inkDark = Color(0xFF060608),
    textMuted = Color(0xFFD0D0DC),
    textDim = Color(0xFF8C8C9E),
    border = Color(0xFF333340),
    borderStrong = Color(0xFFFFFFFF),
    cyan = Color(0xFF00E5FF),
    magenta = Color(0xFFFF2E88),
    yellow = Color(0xFFFFE100),
    danger = Color(0xFFFF1A2E),
    slashPrimary = Color(0xFFE60012),
    slashSecondary = Color(0xFF1A0508),
    halftoneColor = Color(0xFFFF1A2E),
    shadowColor = Color(0xFF000000)
)

val VelvetPalette = PersonaPalette(
    preset = PersonaThemePreset.VELVET,
    primary = Color(0xFF0A5CFF),
    primaryBright = Color(0xFF2580FF),
    onPrimary = Color(0xFFFFFFFF),
    bg = Color(0xFF040814),
    surface = Color(0xFF0A142B),
    surfaceElevated = Color(0xFF112247),
    ink = Color(0xFFFFFFFF),
    inkDark = Color(0xFF040814),
    textMuted = Color(0xFFC4D7F7),
    textDim = Color(0xFF7291C7),
    border = Color(0xFF223C73),
    borderStrong = Color(0xFFFFFFFF),
    cyan = Color(0xFF00F0FF),
    magenta = Color(0xFFB478FF),
    yellow = Color(0xFFFFD400),
    danger = Color(0xFFFF3860),
    slashPrimary = Color(0xFF0A5CFF),
    slashSecondary = Color(0xFF091B42),
    halftoneColor = Color(0xFF00F0FF),
    shadowColor = Color(0xFF02040A)
)

val MidnightPalette = PersonaPalette(
    preset = PersonaThemePreset.MIDNIGHT,
    primary = Color(0xFFFFD800),
    primaryBright = Color(0xFFFFEA00),
    onPrimary = Color(0xFF0A0905),
    bg = Color(0xFF0A0905),
    surface = Color(0xFF16130B),
    surfaceElevated = Color(0xFF241F11),
    ink = Color(0xFFFFFFFF),
    inkDark = Color(0xFF0A0905),
    textMuted = Color(0xFFE0D8B8),
    textDim = Color(0xFF9E9470),
    border = Color(0xFF423A1B),
    borderStrong = Color(0xFFFFFFFF),
    cyan = Color(0xFF00E0C6),
    magenta = Color(0xFFFF2442),
    yellow = Color(0xFFFFEA00),
    danger = Color(0xFFFF2442),
    slashPrimary = Color(0xFFFFD800),
    slashSecondary = Color(0xFF241D07),
    halftoneColor = Color(0xFFFFD800),
    shadowColor = Color(0xFF000000)
)

fun personaPaletteFor(id: Int): PersonaPalette = when (PersonaThemePreset.fromId(id)) {
    PersonaThemePreset.PHANTOM -> PhantomPalette
    PersonaThemePreset.VELVET -> VelvetPalette
    PersonaThemePreset.MIDNIGHT -> MidnightPalette
}

val LocalPersonaPalette = staticCompositionLocalOf { PhantomPalette }

/** Active Persona palette shorthand inside any @Composable. */
val P: PersonaPalette
    @Composable
    get() = LocalPersonaPalette.current

// Legacy base constants retained for compatibility across existing references
val VoidBlack = Color(0xFF060608)
val CarbonBg = Color(0xFF0B0B10)
val ObsidianBg = VoidBlack
val SurfaceCard = Color(0xFF101016)
val SurfaceElevated = Color(0xFF191922)
val Hairline = Color(0xFF333340)
val HairlineStrong = Color(0xFF6B6B7E)
val PureWhite = Color(0xFFFFFFFF)
val OffWhite = Color(0xFFECECF2)
val TextPrimary = Color(0xFFFAFAFC)
val TextMuted = Color(0xFFD0D0DC)
val ZincDim = Color(0xFF8C8C9E)

val PsBlue = Color(0xFF0A5CFF)
val PsCyan = Color(0xFF00E5FF)
val PsViolet = Color(0xFFFF2E88)
val EmeraldOk = Color(0xFF00E5FF)
val AmberWarn = Color(0xFFFFE100)
val RoseErr = Color(0xFFFF1A2E)

// Razor-sharp Persona corner radii (0-2dp comic cutout geometry)
val RadiusPanel = 2.dp
val RadiusControl = 1.dp
val RadiusBadge = 0.dp

// Tabular monospace style for aligned hex dumps, counters, and metrics
val MonoTabularStyle = TextStyle(
    fontFamily = FontFamily.Monospace,
    fontFeatureSettings = "tnum"
)

/**
 * Legacy helper now renders crisp theme-reactive geometric backdrop dots/marks.
 */
@Composable
fun BlueprintDotGrid(
    modifier: Modifier = Modifier,
    spacingDp: Float = 16f,
    dotColor: Color = Color.Unspecified
) {
    val palette = P
    val resolvedDot = if (dotColor == Color.Unspecified) palette.halftoneColor.copy(alpha = 0.14f) else dotColor
    Canvas(modifier = modifier.fillMaxSize()) {
        val step = spacingDp * density
        if (step <= 4f) return@Canvas
        val r = 1.15f * density
        var row = 0
        var y = step * 0.5f
        while (y < size.height) {
            val offsetX = if (row % 2 == 1) step * 0.5f else 0f
            var x = offsetX + step * 0.3f
            while (x < size.width) {
                drawCircle(color = resolvedDot, radius = r, center = Offset(x, y))
                x += step
            }
            y += step
            row++
        }
    }
}

/**
 * Crisp 4-corner comic reticle ticks framing viewports and emblems.
 */
@Composable
fun CornerRegistrationTicks(
    modifier: Modifier = Modifier,
    color: Color = Color.Unspecified,
    armDp: Float = 9f,
    strokeDp: Float = 2f
) {
    val resolved = if (color == Color.Unspecified) P.ink else color
    Canvas(modifier = modifier.fillMaxSize()) {
        val a = armDp * density
        val sw = strokeDp * density
        val w = size.width
        val h = size.height
        // TL
        drawLine(resolved, Offset(0f, 0f), Offset(a, 0f), sw, StrokeCap.Square)
        drawLine(resolved, Offset(0f, 0f), Offset(0f, a), sw, StrokeCap.Square)
        // TR
        drawLine(resolved, Offset(w, 0f), Offset(w - a, 0f), sw, StrokeCap.Square)
        drawLine(resolved, Offset(w, 0f), Offset(w, a), sw, StrokeCap.Square)
        // BL
        drawLine(resolved, Offset(0f, h), Offset(a, h), sw, StrokeCap.Square)
        drawLine(resolved, Offset(0f, h), Offset(0f, h - a), sw, StrokeCap.Square)
        // BR
        drawLine(resolved, Offset(w, h), Offset(w - a, h), sw, StrokeCap.Square)
        drawLine(resolved, Offset(w, h), Offset(w, h - a), sw, StrokeCap.Square)
    }
}

@Composable
fun GuntherTheme(
    personaTheme: Int = 0,
    content: @Composable () -> Unit
) {
    val palette = personaPaletteFor(personaTheme)
    val scheme = darkColorScheme(
        primary = palette.primary,
        onPrimary = palette.onPrimary,
        secondary = palette.cyan,
        onSecondary = palette.inkDark,
        tertiary = palette.yellow,
        onTertiary = palette.inkDark,
        background = palette.bg,
        onBackground = palette.ink,
        surface = palette.surface,
        onSurface = palette.ink,
        surfaceVariant = palette.surfaceElevated,
        onSurfaceVariant = palette.textMuted,
        outline = palette.borderStrong,
        outlineVariant = palette.border,
        error = palette.danger,
        onError = palette.ink
    )
    CompositionLocalProvider(LocalPersonaPalette provides palette) {
        MaterialTheme(
            colorScheme = scheme,
            content = content
        )
    }
}
