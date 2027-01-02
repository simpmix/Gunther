package com.gunther.ps4emu.ui.screens

import android.os.SystemClock
import androidx.compose.animation.AnimatedContent
import androidx.compose.animation.animateColorAsState
import androidx.compose.animation.core.LinearEasing
import androidx.compose.animation.core.animateFloat
import androidx.compose.animation.core.animateFloatAsState
import androidx.compose.animation.core.infiniteRepeatable
import androidx.compose.animation.core.rememberInfiniteTransition
import androidx.compose.animation.core.tween
import androidx.compose.animation.fadeIn
import androidx.compose.animation.fadeOut
import androidx.compose.animation.togetherWith
import androidx.compose.foundation.Canvas
import androidx.compose.foundation.background
import androidx.compose.foundation.border
import androidx.compose.foundation.clickable
import androidx.compose.foundation.interaction.MutableInteractionSource
import androidx.compose.foundation.layout.*
import androidx.compose.material3.Text
import androidx.compose.runtime.*
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.draw.clip
import androidx.compose.ui.geometry.Offset
import androidx.compose.ui.graphics.Brush
import androidx.compose.ui.graphics.Color
import androidx.compose.ui.graphics.StrokeCap
import androidx.compose.ui.graphics.drawscope.Stroke
import androidx.compose.ui.graphics.drawscope.rotate
import androidx.compose.ui.hapticfeedback.HapticFeedbackType
import androidx.compose.ui.platform.LocalContext
import androidx.compose.ui.platform.LocalHapticFeedback
import androidx.compose.ui.text.font.FontWeight
import androidx.compose.ui.text.style.TextAlign
import androidx.compose.ui.text.style.TextOverflow
import androidx.compose.ui.unit.dp
import androidx.compose.ui.unit.sp
import com.gunther.ps4emu.native.EmulatorBridge
import com.gunther.ps4emu.native.PreloadStatus
import com.gunther.ps4emu.ui.audio.LocalStartupOrchestra
import com.gunther.ps4emu.ui.audio.LocalUiSfx
import com.gunther.ps4emu.ui.audio.SfxType
import com.gunther.ps4emu.ui.audio.StartupOrchestra
import com.gunther.ps4emu.ui.components.AmbientGlyphDrift
import com.gunther.ps4emu.ui.components.DiagonalSpeedLinesOverlay
import com.gunther.ps4emu.ui.components.EditorialCheckerRibbon
import com.gunther.ps4emu.ui.components.ValkyrieEmblem
import com.gunther.ps4emu.ui.components.ValkyrieState
import com.gunther.ps4emu.ui.theme.*
import kotlinx.coroutines.Dispatchers
import kotlinx.coroutines.delay
import kotlinx.coroutines.withContext
import kotlin.math.PI
import kotlin.math.cos
import kotlin.math.sin

private val PreloadPhases = listOf("CPU", "BENCH", "GPU", "TUNE", "CACHE", "READY")

private val EngineeringTips = listOf(
    "Live boot probe tunes FP16, BCn, anisotropy, VB/IB rings & JIT caps per SoC.",
    "Persistent .gshc cache skips redundant GCN → SPIR-V compiles across boots.",
    "28 starter shaders + 8 staple textures pre-warm loading screens & UI quads.",
    "Snapdragon Adreno, Dimensity Mali/Immortalis & Exynos Xclipse use custom presets.",
    "Adaptive Sweet Spot holds peak clocks without tripping Android thermal throttling."
)

/**
 * Dynamic hardware check, per-SoC/per-GPU tuning & shader/texture preloading startup screen.
 * Runs 6 live native phases (CPU -> BENCH -> GPU -> TUNE -> CACHE -> READY) paired with the
 * ~8.2 s concert-hall symphony orchestra opening, holding comfortably (~5.4 s minimum) while
 * staying instantly skippable via `SKIP ▸`.
 */
@Composable
fun StartupLoadingScreen(
    configReady: Boolean = true,
    ambientMotionEnabled: Boolean,
    bootChimeEnabled: Boolean = true,
    orchestra: StartupOrchestra? = null,
    onStatusUpdate: (PreloadStatus) -> Unit,
    onFinished: () -> Unit
) {
    val palette = P
    val context = LocalContext.current
    val sfx = LocalUiSfx.current
    val activeOrchestra = orchestra ?: LocalStartupOrchestra.current
    val haptics = LocalHapticFeedback.current

    var status by remember { mutableStateOf(PreloadStatus()) }
    var tipIndex by remember { mutableIntStateOf(0) }
    var burstKey by remember { mutableIntStateOf(0) }
    var exited by remember { mutableStateOf(false) }

    val startTimeMs = remember { SystemClock.elapsedRealtime() }

    val orchestraEnv = activeOrchestra?.envelope?.collectAsState()?.value ?: 0f
    val orchestraProgress = activeOrchestra?.progress?.collectAsState()?.value ?: 0f
    val smoothEnv by animateFloatAsState(
        targetValue = orchestraEnv.coerceIn(0f, 1f),
        animationSpec = tween(durationMillis = 120, easing = MotionTokens.EaseStandard),
        label = "orchestra_env"
    )

    fun finishOnce(fromSkip: Boolean) {
        if (exited) return
        exited = true
        activeOrchestra?.fadeOutAndStop()
        if (fromSkip) {
            sfx?.play(SfxType.TAP)
            haptics.performHapticFeedback(HapticFeedbackType.TextHandleMove)
        }
        onFinished()
    }

    // Play original PS3-inspired harmonic orchestral bloom cleanly on startup appear
    LaunchedEffect(activeOrchestra, bootChimeEnabled) {
        if (!exited && bootChimeEnabled) {
            activeOrchestra?.play(context, enabled = true)
        }
    }

    // Rotate engineering tips smoothly while preloading runs
    LaunchedEffect(Unit) {
        while (!exited) {
            delay(2200)
            tipIndex = (tipIndex + 1) % EngineeringTips.size
        }
    }

    // Kick off real native preload after nativeConfigure sets dataDir, and poll every ~80 ms
    LaunchedEffect(configReady) {
        if (!configReady) return@LaunchedEffect
        withContext(Dispatchers.IO) {
            runCatching { EmulatorBridge.nativeStartPreload() }
        }
        var playedDoneChime = false
        while (!exited) {
            val raw = withContext(Dispatchers.IO) {
                runCatching { EmulatorBridge.nativeGetPreloadStatusJson() }.getOrDefault("")
            }
            val parsed = PreloadStatus.fromJson(raw)
            if (raw.isNotBlank()) {
                status = parsed
                onStatusUpdate(parsed)
            }
            if (parsed.done) {
                if (!playedDoneChime) {
                    playedDoneChime = true
                    burstKey++
                    sfx?.play(SfxType.CONFIRM)
                }
                val elapsed = SystemClock.elapsedRealtime() - startTimeMs
                val minRemain = (5400L - elapsed).coerceAtLeast(0L)
                delay(maxOf(450L, minRemain))
                finishOnce(fromSkip = false)
                break
            }
            delay(80)
        }
    }

    val inf = rememberInfiniteTransition(label = "startup_dial")
    val dialDeg by inf.animateFloat(
        initialValue = 0f,
        targetValue = 360f,
        animationSpec = infiniteRepeatable(tween(12000, easing = LinearEasing)),
        label = "dial_rot"
    )
    val auraPhase by inf.animateFloat(
        initialValue = 0f,
        targetValue = 1f,
        animationSpec = infiniteRepeatable(tween(5200, easing = LinearEasing)),
        label = "aura_phase"
    )
    val progressAnim by animateFloatAsState(
        targetValue = if (status.done) 1f else status.progress.coerceIn(0.04f, 0.99f),
        animationSpec = tween(durationMillis = 160, easing = MotionTokens.EaseOutCrisp),
        label = "startup_prog"
    )
    val phaseAccent by animateColorAsState(
        targetValue = when (status.phase.uppercase()) {
            "READY" -> palette.cyan
            "CACHE", "VULKAN" -> palette.magenta
            "TUNE" -> palette.yellow
            "GPU" -> palette.cyan
            "BENCH" -> palette.yellow
            else -> palette.primary
        },
        animationSpec = tween(MotionTokens.TAB_MS, easing = MotionTokens.EaseStandard),
        label = "startup_phase_col"
    )

    val trapInteraction = remember { MutableInteractionSource() }
    Box(
        modifier = Modifier
            .fillMaxSize()
            .background(palette.bg)
            .clickable(interactionSource = trapInteraction, indication = null) {}
    ) {
        PersonaBackdrop()

        DiagonalSpeedLinesOverlay(
            triggerKey = burstKey,
            continuous = !status.done,
            enabled = ambientMotionEnabled,
            lineColor = phaseAccent,
            secondaryColor = palette.yellow
        )

        AmbientGlyphDrift(
            enabled = ambientMotionEnabled,
            burstKey = burstKey,
            burstColor = phaseAccent
        )

        Column(
            modifier = Modifier
                .fillMaxSize()
                .statusBarsPadding()
                .navigationBarsPadding(),
            verticalArrangement = Arrangement.SpaceBetween
        ) {
            // Top editorial checker ribbon + masthead skip chip
            Column {
                EditorialCheckerRibbon(
                    height = 5.dp,
                    primaryColor = palette.primary,
                    accentColor = palette.yellow
                )
                Row(
                    modifier = Modifier
                        .fillMaxWidth()
                        .padding(horizontal = 16.dp, vertical = 12.dp),
                    horizontalArrangement = Arrangement.SpaceBetween,
                    verticalAlignment = Alignment.CenterVertically
                ) {
                    Row(
                        verticalAlignment = Alignment.CenterVertically,
                        horizontalArrangement = Arrangement.spacedBy(7.dp)
                    ) {
                        Box(
                            modifier = Modifier
                                .clip(SlantRectShape(2.5.dp))
                                .background(phaseAccent)
                                .padding(horizontal = 6.dp, vertical = 2.dp)
                        ) {
                            Text(
                                text = "BOOT",
                                style = MonoTabularStyle,
                                color = palette.onAccent(phaseAccent),
                                fontSize = 7.4.sp,
                                fontWeight = FontWeight.Black,
                                letterSpacing = 0.8.sp
                            )
                        }
                        Text(
                            text = "VALKYRIE // HARDWARE TUNE & CACHE",
                            style = MonoTabularStyle,
                            color = palette.textMuted,
                            fontSize = 8.4.sp,
                            fontWeight = FontWeight.Bold,
                            letterSpacing = 1.2.sp
                        )
                    }

                    // Immediate skip chip (preload continues silently in background)
                    Box(
                        modifier = Modifier
                            .clip(SlantRectShape(3.5.dp))
                            .background(palette.surfaceElevated)
                            .border(1.dp, palette.borderStrong, SlantRectShape(3.5.dp))
                            .clickable { finishOnce(fromSkip = true) }
                            .padding(horizontal = 11.dp, vertical = 5.dp)
                    ) {
                        Text(
                            text = "SKIP ▸",
                            style = MonoTabularStyle,
                            color = palette.ink,
                            fontSize = 8.4.sp,
                            fontWeight = FontWeight.Black,
                            letterSpacing = 0.8.sp
                        )
                    }
                }
            }

            // Center hero: interactive Sheared Monolith crest + orbiting tick dial + progress rail
            Column(
                modifier = Modifier
                    .fillMaxWidth()
                    .padding(horizontal = 22.dp),
                horizontalAlignment = Alignment.CenterHorizontally,
                verticalArrangement = Arrangement.spacedBy(16.dp)
            ) {
                Box(
                    modifier = Modifier.size(182.dp),
                    contentAlignment = Alignment.Center
                ) {
                    // Ultra-subtle concentric harmonic aura rings breathing with the orchestral bloom
                    Canvas(modifier = Modifier.requiredSize(256.dp)) {
                        val cx = size.width * 0.5f
                        val cy = size.height * 0.5f
                        val baseR = size.minDimension * 0.255f
                        val maxSpread = size.minDimension * 0.235f
                        val resonance = if (smoothEnv > 0.01f) smoothEnv else (if (status.done) 0.28f else 0.14f)
                        val bloomBoost = (orchestraProgress * 0.35f).coerceIn(0f, 0.35f)

                        // Soft luminous inner radial halo
                        drawCircle(
                            brush = Brush.radialGradient(
                                colors = listOf(
                                    phaseAccent.copy(alpha = (0.045f + resonance * 0.075f).coerceAtMost(0.12f)),
                                    palette.cyan.copy(alpha = (0.018f + resonance * 0.030f).coerceAtMost(0.05f)),
                                    Color.Transparent
                                ),
                                center = Offset(cx, cy),
                                radius = baseR + maxSpread * (0.65f + resonance * 0.35f)
                            ),
                            radius = baseR + maxSpread * (0.65f + resonance * 0.35f),
                            center = Offset(cx, cy)
                        )

                        // Three serene expanding concentric rings synced gently with bloom amplitude
                        val ringColors = arrayOf(phaseAccent, palette.cyan, palette.yellow)
                        for (rIdx in 0 until 3) {
                            val offset = rIdx / 3f
                            val p = if (ambientMotionEnabled) {
                                (auraPhase + offset + bloomBoost * 0.4f) % 1f
                            } else {
                                (0.20f + rIdx * 0.28f).coerceIn(0f, 1f)
                            }
                            val eased = 1f - (1f - p) * (1f - p)
                            val ringRadius = baseR + maxSpread * eased + resonance * 8.dp.toPx()
                            val fade = sin(p * PI).toFloat().coerceIn(0f, 1f)
                            val alpha = (fade * (0.06f + resonance * 0.16f)).coerceIn(0f, 0.22f)
                            drawCircle(
                                color = ringColors[rIdx].copy(alpha = alpha),
                                radius = ringRadius,
                                center = Offset(cx, cy),
                                style = Stroke(width = (1.0f + (1f - eased) * 0.6f) * density)
                            )
                        }
                    }
                    CornerRegistrationTicks(
                        color = phaseAccent.copy(alpha = 0.55f),
                        armDp = 12f,
                        strokeDp = 1.4f
                    )
                    // Subtle orbiting radar ticks around crest
                    Canvas(modifier = Modifier.fillMaxSize()) {
                        val cx = size.width * 0.5f
                        val cy = size.height * 0.5f
                        val rInner = size.minDimension * 0.42f
                        val rOuter = size.minDimension * 0.47f
                        rotate(degrees = if (ambientMotionEnabled) dialDeg else 0f, pivot = Offset(cx, cy)) {
                            for (i in 0 until 24) {
                                val ang = (i * 15.0) * PI / 180.0
                                val isMajor = i % 6 == 0
                                val r0 = if (isMajor) rInner - 3.dp.toPx() else rInner
                                val c = cos(ang).toFloat()
                                val s = sin(ang).toFloat()
                                drawLine(
                                    color = (if (isMajor) phaseAccent else palette.borderStrong)
                                        .copy(alpha = if (isMajor) 0.9f else 0.5f),
                                    start = Offset(cx + c * r0, cy + s * r0),
                                    end = Offset(cx + c * rOuter, cy + s * rOuter),
                                    strokeWidth = (if (isMajor) 2f else 1f) * density,
                                    cap = StrokeCap.Square
                                )
                            }
                        }
                    }
                    ValkyrieEmblem(
                        state = if (status.done) ValkyrieState.NOMINAL else ValkyrieState.SCAN,
                        size = 128.dp,
                        onClick = { burstKey++ }
                    )
                }

                Column(
                    horizontalAlignment = Alignment.CenterHorizontally,
                    verticalArrangement = Arrangement.spacedBy(4.dp)
                ) {
                    PersonaTitlePlate(
                        text = "GUNTHER",
                        fontSize = 28.sp,
                        accentIndex = 2
                    )
                    Text(
                        text = status.detail.ifBlank { "Warming starter GCN → SPIR-V bank & Vulkan pipeline cache..." },
                        style = MonoTabularStyle,
                        color = palette.textMuted,
                        fontSize = 9.sp,
                        fontWeight = FontWeight.Medium,
                        maxLines = 1,
                        overflow = TextOverflow.Ellipsis,
                        textAlign = TextAlign.Center
                    )
                }

                // Phase progression rail: CACHE -> SPIRV -> VULKAN -> READY
                Row(
                    modifier = Modifier.fillMaxWidth(),
                    horizontalArrangement = Arrangement.spacedBy(6.dp)
                ) {
                    val activeIdx = status.phaseIndex
                    PreloadPhases.forEachIndexed { idx, phase ->
                        val completed = idx < activeIdx || status.done
                        val current = idx == activeIdx && !status.done
                        val chipColor by animateColorAsState(
                            targetValue = when {
                                completed -> palette.cyan
                                current -> phaseAccent
                                else -> palette.surface
                            },
                            animationSpec = tween(MotionTokens.FAST_MS),
                            label = "ph_$phase"
                        )
                        val txtCol = when {
                            completed -> palette.onAccent(palette.cyan)
                            current -> palette.onAccent(phaseAccent)
                            else -> palette.textDim
                        }
                        Box(
                            modifier = Modifier
                                .weight(1f)
                                .clip(SlantRectShape(3.dp))
                                .background(chipColor)
                                .border(
                                    width = 1.dp,
                                    color = if (completed || current) chipColor else palette.border,
                                    shape = SlantRectShape(3.dp)
                                )
                                .padding(vertical = 5.dp),
                            contentAlignment = Alignment.Center
                        ) {
                            Text(
                                text = if (completed) "✓ $phase" else phase,
                                style = MonoTabularStyle,
                                color = txtCol,
                                fontSize = 6.2.sp,
                                fontWeight = FontWeight.Black,
                                letterSpacing = 0.2.sp,
                                maxLines = 1
                            )
                        }
                    }
                }

                // Skewed animated progress bar with percent readout
                Column(verticalArrangement = Arrangement.spacedBy(6.dp)) {
                    Row(
                        modifier = Modifier.fillMaxWidth(),
                        horizontalArrangement = Arrangement.SpaceBetween,
                        verticalAlignment = Alignment.CenterVertically
                    ) {
                        Text(
                            text = if (status.done) "PIPELINE READY" else "PRELOADING  ·  ${status.phase.uppercase()}",
                            style = MonoTabularStyle,
                            color = phaseAccent,
                            fontSize = 8.4.sp,
                            fontWeight = FontWeight.Black,
                            letterSpacing = 1.sp
                        )
                        Text(
                            text = "%3d%%".format((progressAnim * 100f).toInt().coerceIn(0, 100)),
                            style = MonoTabularStyle,
                            color = palette.ink,
                            fontSize = 11.sp,
                            fontWeight = FontWeight.Black
                        )
                    }
                    PersonaStatBar(
                        fraction = progressAnim,
                        fillColor = phaseAccent,
                        height = 9.dp
                    )
                }

                // Live Detected Hardware & Custom Tuning Card
                Column(
                    modifier = Modifier
                        .fillMaxWidth()
                        .background(palette.surface.copy(alpha = 0.94f))
                        .border(1.dp, phaseAccent.copy(alpha = 0.45f))
                        .padding(horizontal = 10.dp, vertical = 8.dp),
                    verticalArrangement = Arrangement.spacedBy(4.dp)
                ) {
                    Row(
                        modifier = Modifier.fillMaxWidth(),
                        horizontalArrangement = Arrangement.SpaceBetween,
                        verticalAlignment = Alignment.CenterVertically
                    ) {
                        Text(
                            text = status.socLabel.ifBlank { "PROBING SoC..." },
                            style = MonoTabularStyle,
                            color = palette.ink,
                            fontSize = 8.4.sp,
                            fontWeight = FontWeight.Black,
                            maxLines = 1,
                            overflow = TextOverflow.Ellipsis,
                            modifier = Modifier.weight(1f)
                        )
                        Text(
                            text = status.gpuLabel.ifBlank { "VULKAN 1.1+" },
                            style = MonoTabularStyle,
                            color = palette.cyan,
                            fontSize = 7.6.sp,
                            fontWeight = FontWeight.Bold,
                            maxLines = 1,
                            overflow = TextOverflow.Ellipsis
                        )
                    }
                    Text(
                        text = status.tuneSummary.ifBlank { "Evaluating per-chip FP16, BCn, TBDR arena & JIT budget..." },
                        style = MonoTabularStyle,
                        color = palette.yellow,
                        fontSize = 7.2.sp,
                        fontWeight = FontWeight.Bold,
                        maxLines = 1,
                        overflow = TextOverflow.Ellipsis
                    )
                    Row(
                        modifier = Modifier.fillMaxWidth(),
                        horizontalArrangement = Arrangement.spacedBy(6.dp)
                    ) {
                        MiniSpecBadge(if (status.fp16Mode) "FP16 2x" else "FP32", palette.cyan, Modifier.weight(1f))
                        MiniSpecBadge(status.bcnMode.ifBlank { "BCn" }, palette.magenta, Modifier.weight(1f))
                        MiniSpecBadge(
                            if (status.aniso > 0f) "%.0fx ANISO".format(status.aniso) else "ANISO",
                            palette.yellow,
                            Modifier.weight(1f)
                        )
                        MiniSpecBadge(
                            if (status.jitCap > 0) "JIT ${status.jitCap}/SL" else "JIT",
                            palette.primary,
                            Modifier.weight(1f)
                        )
                    }
                }

                // Real tabular telemetry counters grid (2 compact rows of 3)
                Column(verticalArrangement = Arrangement.spacedBy(5.dp)) {
                    Row(
                        modifier = Modifier.fillMaxWidth(),
                        horizontalArrangement = Arrangement.spacedBy(6.dp)
                    ) {
                        StartupCounterCell(
                            "CPU MB/s",
                            if (status.cpuBwMBs > 1f) "%.0f".format(status.cpuBwMBs) else "—",
                            palette.yellow,
                            Modifier.weight(1f)
                        )
                        StartupCounterCell("SHD CACHED", status.shadersCached.toString(), palette.cyan, Modifier.weight(1f))
                        StartupCounterCell("COMPILED", status.shadersCompiled.toString(), palette.magenta, Modifier.weight(1f))
                    }
                    Row(
                        modifier = Modifier.fillMaxWidth(),
                        horizontalArrangement = Arrangement.spacedBy(6.dp)
                    ) {
                        StartupCounterCell("TEX WARM", status.texturesWarmed.toString(), palette.cyan, Modifier.weight(1f))
                        StartupCounterCell("PIPES", status.pipelinesWarmed.toString(), palette.primary, Modifier.weight(1f))
                        StartupCounterCell("ELAPSED", "${status.elapsedMs}ms", palette.ink, Modifier.weight(1f))
                    }
                }
            }

            // Bottom rotating engineering tip + checker ribbon
            Column(verticalArrangement = Arrangement.spacedBy(10.dp)) {
                AnimatedContent(
                    targetState = EngineeringTips[tipIndex],
                    transitionSpec = { fadeIn(tween(240)) togetherWith fadeOut(tween(180)) },
                    label = "startup_tip",
                    modifier = Modifier
                        .fillMaxWidth()
                        .padding(horizontal = 24.dp)
                ) { tip ->
                    Text(
                        text = "▸ $tip",
                        style = MonoTabularStyle,
                        color = palette.textDim,
                        fontSize = 8.2.sp,
                        lineHeight = 12.5.sp,
                        textAlign = TextAlign.Center,
                        modifier = Modifier.fillMaxWidth()
                    )
                }
                EditorialCheckerRibbon(
                    height = 5.dp,
                    primaryColor = palette.cyan,
                    accentColor = palette.primary
                )
            }
        }
    }
}

@Composable
private fun MiniSpecBadge(
    text: String,
    accent: Color,
    modifier: Modifier = Modifier
) {
    val palette = P
    Box(
        modifier = modifier
            .background(palette.inkDark)
            .border(1.dp, accent.copy(alpha = 0.50f))
            .padding(vertical = 2.5.dp, horizontal = 3.dp),
        contentAlignment = Alignment.Center
    ) {
        Text(
            text = text,
            style = MonoTabularStyle,
            color = accent,
            fontSize = 6.2.sp,
            fontWeight = FontWeight.Black,
            maxLines = 1,
            overflow = TextOverflow.Ellipsis
        )
    }
}

@Composable
private fun StartupCounterCell(
    label: String,
    value: String,
    accent: Color,
    modifier: Modifier = Modifier
) {
    val palette = P
    Column(
        modifier = modifier
            .background(palette.surface.copy(alpha = 0.92f))
            .border(1.dp, palette.border)
            .padding(horizontal = 6.dp, vertical = 7.dp),
        horizontalAlignment = Alignment.CenterHorizontally,
        verticalArrangement = Arrangement.spacedBy(2.dp)
    ) {
        Text(
            text = label,
            style = MonoTabularStyle,
            color = accent.copy(alpha = 0.88f),
            fontSize = 6.4.sp,
            fontWeight = FontWeight.Bold,
            letterSpacing = 0.5.sp,
            maxLines = 1
        )
        Text(
            text = value,
            style = MonoTabularStyle,
            color = palette.ink,
            fontSize = 10.6.sp,
            fontWeight = FontWeight.Black,
            maxLines = 1
        )
    }
}
