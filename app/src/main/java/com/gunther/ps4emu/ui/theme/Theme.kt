package com.gunther.ps4emu.ui.theme

import androidx.compose.animation.animateColorAsState
import androidx.compose.animation.core.CubicBezierEasing
import androidx.compose.animation.core.tween
import androidx.compose.foundation.Canvas
import androidx.compose.foundation.layout.fillMaxSize
import androidx.compose.material3.MaterialTheme
import androidx.compose.material3.darkColorScheme
import androidx.compose.runtime.Composable
import androidx.compose.runtime.CompositionLocalProvider
import androidx.compose.runtime.Immutable
import androidx.compose.runtime.getValue
import androidx.compose.runtime.staticCompositionLocalOf
import androidx.compose.ui.Modifier
import androidx.compose.ui.geometry.Offset
import androidx.compose.ui.graphics.Color
import androidx.compose.ui.graphics.StrokeCap
import androidx.compose.ui.graphics.luminance
import androidx.compose.ui.text.TextStyle
import androidx.compose.ui.text.font.FontFamily
import androidx.compose.ui.unit.dp

/**
 * Five handcrafted live Gunther editorial palettes:
 * - PHANTOM (PHM): Refined Crimson, Obsidian Ink, Stark White, Cyan, Signal Gold
 * - VELVET (VLV): Deep Cobalt, Midnight Slate, Crisp White, Aqua Cyan, Gold
 * - MIDNIGHT (MDN): Signal Yellow, Espresso Ink, Crisp White, Crimson, Teal
 * - MORIOH (MRH): Royal Violet, Sun Gold, Mint Teal, Deep Aubergine Ink, Hot Rose
 * - STARLIGHT (STR): Stand Emerald, Star Magenta, Tarot Gold, Obsidian Teal, Stark White
 */
enum class PersonaThemePreset(
    val id: Int,
    val displayName: String,
    val code: String,
    val tagline: String
) {
    PHANTOM(0, "PHANTOM", "PHM", "CRIMSON EDGE"),
    VELVET(1, "VELVET", "VLV", "COBALT ARC"),
    MIDNIGHT(2, "MIDNIGHT", "MDN", "TV SIGNAL"),
    MORIOH(3, "MORIOH", "MRH", "ROYAL POP"),
    STARLIGHT(4, "STARLIGHT", "STR", "EMERALD TAROT");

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
    val cyan: Color,      // FPS / Speed / Ready
    val magenta: Color,   // JIT / Cache / System
    val yellow: Color,    // Active / Warning / Turbo
    val danger: Color,    // Fault / Error / Alert
    val slashPrimary: Color,
    val slashSecondary: Color,
    val halftoneColor: Color,
    val shadowColor: Color
) {
    /** High-contrast foreground ink for any accent pill, badge, or active tab background. */
    fun onAccent(accent: Color): Color =
        if (accent.luminance() > 0.44f) inkDark else Color.White
}

val PhantomPalette = PersonaPalette(
    preset = PersonaThemePreset.PHANTOM,
    primary = Color(0xFFD91628),
    primaryBright = Color(0xFFFF3346),
    onPrimary = Color(0xFFFFFFFF),
    bg = Color(0xFF08080B),
    surface = Color(0xFF101117),
    surfaceElevated = Color(0xFF181A22),
    ink = Color(0xFFF3F3F7),
    inkDark = Color(0xFF08080B),
    textMuted = Color(0xFFB4B6C4),
    textDim = Color(0xFF727587),
    border = Color(0xFF252733),
    borderStrong = Color(0xFF474B5E),
    cyan = Color(0xFF2DD4E8),
    magenta = Color(0xFFF04E8F),
    yellow = Color(0xFFF6D23B),
    danger = Color(0xFFFF3B4D),
    slashPrimary = Color(0xFFD91628),
    slashSecondary = Color(0xFF160A0D),
    halftoneColor = Color(0xFFD91628),
    shadowColor = Color(0xFF020204)
)

val VelvetPalette = PersonaPalette(
    preset = PersonaThemePreset.VELVET,
    primary = Color(0xFF256BFF),
    primaryBright = Color(0xFF4D88FF),
    onPrimary = Color(0xFFFFFFFF),
    bg = Color(0xFF050914),
    surface = Color(0xFF0C1427),
    surfaceElevated = Color(0xFF13203D),
    ink = Color(0xFFF2F6FF),
    inkDark = Color(0xFF050914),
    textMuted = Color(0xFFADC0E4),
    textDim = Color(0xFF667CA8),
    border = Color(0xFF1E3158),
    borderStrong = Color(0xFF395894),
    cyan = Color(0xFF2EE6F5),
    magenta = Color(0xFFA782FF),
    yellow = Color(0xFFF5CE3A),
    danger = Color(0xFFFF476A),
    slashPrimary = Color(0xFF256BFF),
    slashSecondary = Color(0xFF0A1633),
    halftoneColor = Color(0xFF2EE6F5),
    shadowColor = Color(0xFF02040A)
)

val MidnightPalette = PersonaPalette(
    preset = PersonaThemePreset.MIDNIGHT,
    primary = Color(0xFFF2C81B),
    primaryBright = Color(0xFFFFDA45),
    onPrimary = Color(0xFF0C0A05),
    bg = Color(0xFF0A0906),
    surface = Color(0xFF14120C),
    surfaceElevated = Color(0xFF1E1B12),
    ink = Color(0xFFF7F4EA),
    inkDark = Color(0xFF0A0906),
    textMuted = Color(0xFFC9C1A4),
    textDim = Color(0xFF847C60),
    border = Color(0xFF2E291A),
    borderStrong = Color(0xFF554B2B),
    cyan = Color(0xFF25D8C0),
    magenta = Color(0xFFF2465D),
    yellow = Color(0xFFF7D133),
    danger = Color(0xFFFF3B54),
    slashPrimary = Color(0xFFF2C81B),
    slashSecondary = Color(0xFF1B1609),
    halftoneColor = Color(0xFFF2C81B),
    shadowColor = Color(0xFF030201)
)

val MoriohPalette = PersonaPalette(
    preset = PersonaThemePreset.MORIOH,
    primary = Color(0xFF9B3CFF),
    primaryBright = Color(0xFFB970FF),
    onPrimary = Color(0xFFFFFFFF),
    bg = Color(0xFF090612),
    surface = Color(0xFF130D24),
    surfaceElevated = Color(0xFF1E1536),
    ink = Color(0xFFFFFFFF),
    inkDark = Color(0xFF090612),
    textMuted = Color(0xFFC8BCE3),
    textDim = Color(0xFF8173A6),
    border = Color(0xFF302352),
    borderStrong = Color(0xFF5D449B),
    cyan = Color(0xFF00E5C8),
    magenta = Color(0xFFFF3385),
    yellow = Color(0xFFFFD600),
    danger = Color(0xFFFF3385),
    slashPrimary = Color(0xFF9B3CFF),
    slashSecondary = Color(0xFF1C0F38),
    halftoneColor = Color(0xFFFFD600),
    shadowColor = Color(0xFF040208)
)

val StarlightPalette = PersonaPalette(
    preset = PersonaThemePreset.STARLIGHT,
    primary = Color(0xFF14E096),
    primaryBright = Color(0xFF4BF2B5),
    onPrimary = Color(0xFF060D0C),
    bg = Color(0xFF060D0C),
    surface = Color(0xFF0C1816),
    surfaceElevated = Color(0xFF132623),
    ink = Color(0xFFFFFFFF),
    inkDark = Color(0xFF060D0C),
    textMuted = Color(0xFFB4D1CB),
    textDim = Color(0xFF698D85),
    border = Color(0xFF1D3833),
    borderStrong = Color(0xFF35685F),
    cyan = Color(0xFF14E096),
    magenta = Color(0xFFFF2B88),
    yellow = Color(0xFFFFE14D),
    danger = Color(0xFFFF2B88),
    slashPrimary = Color(0xFF14E096),
    slashSecondary = Color(0xFF0B211D),
    halftoneColor = Color(0xFFFF2B88),
    shadowColor = Color(0xFF020605)
)

fun personaPaletteFor(id: Int): PersonaPalette = when (PersonaThemePreset.fromId(id)) {
    PersonaThemePreset.PHANTOM -> PhantomPalette
    PersonaThemePreset.VELVET -> VelvetPalette
    PersonaThemePreset.MIDNIGHT -> MidnightPalette
    PersonaThemePreset.MORIOH -> MoriohPalette
    PersonaThemePreset.STARLIGHT -> StarlightPalette
}

val LocalPersonaPalette = staticCompositionLocalOf { PhantomPalette }

/** Active Persona palette shorthand inside any @Composable. */
val P: PersonaPalette
    @Composable
    get() = LocalPersonaPalette.current

// Legacy base constants retained for compatibility across existing references
val VoidBlack = Color(0xFF08080B)
val CarbonBg = Color(0xFF0D0E13)
val ObsidianBg = VoidBlack
val SurfaceCard = Color(0xFF101117)
val SurfaceElevated = Color(0xFF181A22)
val Hairline = Color(0xFF252733)
val HairlineStrong = Color(0xFF474B5E)
val PureWhite = Color(0xFFFFFFFF)
val OffWhite = Color(0xFFF3F3F7)
val TextPrimary = Color(0xFFF5F6FA)
val TextMuted = Color(0xFFB4B6C4)
val ZincDim = Color(0xFF727587)

val PsBlue = Color(0xFF256BFF)
val PsCyan = Color(0xFF2DD4E8)
val PsViolet = Color(0xFFF04E8F)
val EmeraldOk = Color(0xFF2DD4E8)
val AmberWarn = Color(0xFFF6D23B)
val RoseErr = Color(0xFFFF3B4D)

// Crisp refined hardware-cut corner radii
val RadiusPanel = 2.dp
val RadiusControl = 1.dp
val RadiusBadge = 0.dp

// Tabular monospace style for aligned hex dumps, counters, and metrics
val MonoTabularStyle = TextStyle(
    fontFamily = FontFamily.Monospace,
    fontFeatureSettings = "tnum"
)

private val ThemeEase = CubicBezierEasing(0.2f, 0f, 0f, 1f)
private const val THEME_ANIM_MS = 220

@Composable
private fun animCol(target: Color, label: String): Color {
    val c by animateColorAsState(
        targetValue = target,
        animationSpec = tween(durationMillis = THEME_ANIM_MS, easing = ThemeEase),
        label = label
    )
    return c
}

/**
 * Legacy helper rendering ultra-quiet theme-reactive micro-dots.
 */
@Composable
fun BlueprintDotGrid(
    modifier: Modifier = Modifier,
    spacingDp: Float = 18f,
    dotColor: Color = Color.Unspecified
) {
    val palette = P
    val resolvedDot = if (dotColor == Color.Unspecified) palette.halftoneColor.copy(alpha = 0.055f) else dotColor
    Canvas(modifier = modifier.fillMaxSize()) {
        val step = spacingDp * density
        if (step <= 4f) return@Canvas
        val r = 0.85f * density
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
 * Restraint-tuned 4-corner optical registration ticks framing viewports and emblems.
 */
@Composable
fun CornerRegistrationTicks(
    modifier: Modifier = Modifier,
    color: Color = Color.Unspecified,
    armDp: Float = 8f,
    strokeDp: Float = 1.4f
) {
    val resolved = if (color == Color.Unspecified) P.ink.copy(alpha = 0.5f) else color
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
    val target = personaPaletteFor(personaTheme)
    // Smooth 220ms cubic cross-fade across all palette roles when switching themes live.
    val palette = PersonaPalette(
        preset = target.preset,
        primary = animCol(target.primary, "p_primary"),
        primaryBright = animCol(target.primaryBright, "p_primaryBright"),
        onPrimary = animCol(target.onPrimary, "p_onPrimary"),
        bg = animCol(target.bg, "p_bg"),
        surface = animCol(target.surface, "p_surface"),
        surfaceElevated = animCol(target.surfaceElevated, "p_surfaceElevated"),
        ink = animCol(target.ink, "p_ink"),
        inkDark = animCol(target.inkDark, "p_inkDark"),
        textMuted = animCol(target.textMuted, "p_textMuted"),
        textDim = animCol(target.textDim, "p_textDim"),
        border = animCol(target.border, "p_border"),
        borderStrong = animCol(target.borderStrong, "p_borderStrong"),
        cyan = animCol(target.cyan, "p_cyan"),
        magenta = animCol(target.magenta, "p_magenta"),
        yellow = animCol(target.yellow, "p_yellow"),
        danger = animCol(target.danger, "p_danger"),
        slashPrimary = animCol(target.slashPrimary, "p_slashPrimary"),
        slashSecondary = animCol(target.slashSecondary, "p_slashSecondary"),
        halftoneColor = animCol(target.halftoneColor, "p_halftone"),
        shadowColor = animCol(target.shadowColor, "p_shadow")
    )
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
