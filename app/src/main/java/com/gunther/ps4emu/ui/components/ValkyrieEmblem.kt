package com.gunther.ps4emu.ui.components

import androidx.compose.animation.core.Animatable
import androidx.compose.animation.core.FastOutSlowInEasing
import androidx.compose.animation.core.LinearEasing
import androidx.compose.animation.core.RepeatMode
import androidx.compose.animation.core.Spring
import androidx.compose.animation.core.animateFloat
import androidx.compose.animation.core.animateFloatAsState
import androidx.compose.animation.core.infiniteRepeatable
import androidx.compose.animation.core.rememberInfiniteTransition
import androidx.compose.animation.core.spring
import androidx.compose.animation.core.tween
import androidx.compose.foundation.Canvas
import androidx.compose.foundation.clickable
import androidx.compose.foundation.gestures.awaitEachGesture
import androidx.compose.foundation.gestures.awaitFirstDown
import androidx.compose.foundation.interaction.MutableInteractionSource
import androidx.compose.foundation.layout.Box
import androidx.compose.foundation.layout.fillMaxSize
import androidx.compose.foundation.layout.size
import androidx.compose.material3.MaterialTheme
import androidx.compose.material3.Text
import androidx.compose.runtime.Composable
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableFloatStateOf
import androidx.compose.runtime.remember
import androidx.compose.runtime.rememberCoroutineScope
import androidx.compose.runtime.setValue
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.geometry.Offset
import androidx.compose.ui.geometry.Size
import androidx.compose.ui.graphics.Color
import androidx.compose.ui.graphics.Path
import androidx.compose.ui.graphics.PathFillType
import androidx.compose.ui.graphics.StrokeCap
import androidx.compose.ui.graphics.drawscope.Stroke
import androidx.compose.ui.graphics.drawscope.rotate
import androidx.compose.ui.graphics.drawscope.scale
import androidx.compose.ui.graphics.drawscope.translate
import androidx.compose.ui.graphics.graphicsLayer
import androidx.compose.ui.hapticfeedback.HapticFeedbackType
import androidx.compose.ui.input.pointer.pointerInput
import androidx.compose.ui.platform.LocalHapticFeedback
import androidx.compose.ui.text.font.FontWeight
import androidx.compose.ui.unit.Dp
import androidx.compose.ui.unit.dp
import androidx.compose.ui.unit.sp
import com.gunther.ps4emu.ui.audio.LocalUiSfx
import com.gunther.ps4emu.ui.audio.SfxType
import kotlinx.coroutines.launch
import kotlin.math.PI
import kotlin.math.abs
import kotlin.math.cos
import kotlin.math.hypot
import kotlin.math.sin

/**
 * Operational state of the Project Valkyrie Sheared Monolith emblem.
 */
enum class ValkyrieState {
    IDLE,
    RUNNING,
    PAUSED,
    FAULT,
    SCAN,
    NOMINAL
}

/**
 * Crisp hardware-console status readouts.
 */
object ValkyrieReadouts {
    private val idleLines = listOf(
        "VALKYRIE CORE // LOCKED & READY",
        "A64 JIT + VULKAN PIPE ARMED",
        "MOUNT /APP0 OR FIRE ELF64",
        "ORBIS ARENA // ALL SYSTEMS HOT"
    )
    private val faultLines = listOf(
        "EXECUTION HALTED // INSPECT RIP",
        "SNAPSHOT REWIND AVAILABLE",
        "FAULT TRAPPED SAFELY"
    )
    private val nominalLines = listOf(
        "NOMINAL // ZERO FAULTS DETECTED",
        "FRAME PACING WITHIN BUDGET",
        "CLEAN RUNTIME TELEMETRY"
    )

    fun pick(state: ValkyrieState, seed: Int): String = when (state) {
        ValkyrieState.FAULT -> faultLines[abs(seed) % faultLines.size]
        ValkyrieState.NOMINAL -> nominalLines[abs(seed) % nominalLines.size]
        ValkyrieState.SCAN -> "AWAITING BINARY OR /APP0 INPUT"
        ValkyrieState.PAUSED -> "PIPELINE SUSPENDED // STEP READY"
        ValkyrieState.RUNNING -> "EXECUTION ACTIVE"
        ValkyrieState.IDLE -> idleLines[abs(seed) % idleLines.size]
    }
}

// Exact pre-clipped normalized geometry shared with gunther_emblem.svg & ic_launcher_foreground.xml.
// Fault shear plane: -23°, symmetric vertical twin-pole spindle with carved lancet aperture.
private const val FAULT_ANGLE_DEG = -23f
private const val FAULT_RAD = -23.0 * PI / 180.0
private val FAULT_TX = cos(FAULT_RAD).toFloat()
private val FAULT_TY = sin(FAULT_RAD).toFloat()
private const val BASE_SHIFT = 0.112f

private val TopOuter = floatArrayOf(
    0.0168f, -0.8160f, 0.0364f, -0.7729f, 0.0583f, -0.7308f, 0.0821f, -0.6894f,
    0.1346f, -0.6090f, 0.3318f, -0.3424f, 0.3809f, -0.2679f, 0.3987f, -0.2371f,
    -0.4495f, 0.1229f, -0.4616f, 0.0786f, -0.4678f, 0.0396f, -0.4700f, 0.0000f,
    -0.4678f, -0.0396f, -0.4616f, -0.0786f, -0.4516f, -0.1171f, -0.4382f, -0.1552f,
    -0.4217f, -0.1930f, -0.4025f, -0.2305f, -0.3809f, -0.2679f, -0.3318f, -0.3424f,
    -0.1625f, -0.5697f, -0.1077f, -0.6489f, -0.0821f, -0.6894f, -0.0583f, -0.7308f,
    -0.0364f, -0.7729f, -0.0168f, -0.8160f, 0.0000f, -0.8600f
)

private val TopInner = floatArrayOf(
    0.0000f, -0.4900f, -0.0222f, -0.4216f, -0.0461f, -0.3593f, -0.1269f, -0.1732f,
    -0.1444f, -0.1245f, -0.1571f, -0.0758f, -0.1614f, -0.0510f, -0.1641f, -0.0258f,
    -0.1649f, 0.0021f, 0.1430f, -0.1286f, 0.1269f, -0.1732f, 0.0340f, -0.3897f,
    0.0108f, -0.4550f
)

private val BotOuter = floatArrayOf(
    0.4495f, -0.1229f, 0.4616f, -0.0786f, 0.4678f, -0.0396f, 0.4700f, 0.0000f,
    0.4678f, 0.0396f, 0.4616f, 0.0786f, 0.4516f, 0.1171f, 0.4382f, 0.1552f,
    0.4217f, 0.1930f, 0.4025f, 0.2305f, 0.3809f, 0.2679f, 0.3318f, 0.3424f,
    0.1625f, 0.5697f, 0.1077f, 0.6489f, 0.0821f, 0.6894f, 0.0583f, 0.7308f,
    0.0364f, 0.7729f, 0.0168f, 0.8160f, 0.0000f, 0.8600f, -0.0168f, 0.8160f,
    -0.0364f, 0.7729f, -0.0583f, 0.7308f, -0.0821f, 0.6894f, -0.1346f, 0.6090f,
    -0.3318f, 0.3424f, -0.3809f, 0.2679f, -0.3987f, 0.2371f
)

private val BotInner = floatArrayOf(
    -0.1430f, 0.1286f, -0.1269f, 0.1732f, -0.0584f, 0.3301f, -0.0222f, 0.4216f,
    0.0000f, 0.4900f, 0.0222f, 0.4216f, 0.0461f, 0.3593f, 0.1269f, 0.1732f,
    0.1444f, 0.1245f, 0.1571f, 0.0758f, 0.1614f, 0.0510f, 0.1641f, 0.0258f,
    0.1649f, -0.0021f
)

/**
 * Project Valkyrie's Sheared Monolith crest: an asymmetric twin-pole spindle cleanly
 * fractured along a -23° fault plane, framing a floating counter-tilted diamond pupil
 * and eccentric broken-astrolabe arcs with orphan counterweight beads.
 *
 * Interactive at sizes >= 36.dp: supports drag/tilt 3D perspective wobble, touch-triggered
 * shear glitch flash, expanding double aura ring, rising `ゴ` / geometric impulse burst,
 * and subtle `UiSfx.TAP` audio feedback.
 */
@Composable
fun ValkyrieEmblem(
    state: ValkyrieState = ValkyrieState.IDLE,
    size: Dp = 84.dp,
    modifier: Modifier = Modifier,
    onClick: (() -> Unit)? = null
) {
    val primaryColor = MaterialTheme.colorScheme.primary
    val secondaryColor = MaterialTheme.colorScheme.secondary
    val tertiaryColor = MaterialTheme.colorScheme.tertiary
    val errorColor = MaterialTheme.colorScheme.error
    val voidColor = MaterialTheme.colorScheme.background
    val sfx = LocalUiSfx.current
    val haptics = LocalHapticFeedback.current
    val interactive = size >= 36.dp

    val transition = rememberInfiniteTransition(label = "valkyrie_monolith")
    val orbit by transition.animateFloat(
        initialValue = 0f,
        targetValue = 360f,
        animationSpec = infiniteRepeatable(
            animation = tween(
                durationMillis = when (state) {
                    ValkyrieState.RUNNING -> 4400
                    ValkyrieState.SCAN -> 3000
                    ValkyrieState.FAULT -> 1600
                    ValkyrieState.NOMINAL -> 18000
                    else -> 14000
                },
                easing = LinearEasing
            )
        ),
        label = "vk_orbit"
    )
    val breath by transition.animateFloat(
        initialValue = 0f,
        targetValue = 1f,
        animationSpec = infiniteRepeatable(
            animation = tween(
                durationMillis = when (state) {
                    ValkyrieState.RUNNING -> 1150
                    ValkyrieState.SCAN -> 900
                    ValkyrieState.FAULT -> 320
                    ValkyrieState.NOMINAL -> 2800
                    else -> 2400
                },
                easing = FastOutSlowInEasing
            ),
            repeatMode = RepeatMode.Reverse
        ),
        label = "vk_breath"
    )

    val faultBlend by animateFloatAsState(
        targetValue = if (state == ValkyrieState.FAULT) 1f else 0f,
        animationSpec = spring(dampingRatio = 0.7f, stiffness = Spring.StiffnessMediumLow),
        label = "vk_fault"
    )

    val ping = remember { Animatable(0f) }
    val glitch = remember { Animatable(0f) }
    val impulse = remember { Animatable(0f) }
    var targetTiltX by remember { mutableFloatStateOf(0f) }
    var targetTiltY by remember { mutableFloatStateOf(0f) }

    val tiltX by animateFloatAsState(
        targetValue = targetTiltX,
        animationSpec = spring(dampingRatio = 0.56f, stiffness = 420f),
        label = "vk_tilt_x"
    )
    val tiltY by animateFloatAsState(
        targetValue = targetTiltY,
        animationSpec = spring(dampingRatio = 0.56f, stiffness = 420f),
        label = "vk_tilt_y"
    )

    val scope = rememberCoroutineScope()
    val interaction = remember { MutableInteractionSource() }

    fun firePulse(withTapFeedback: Boolean) {
        scope.launch {
            launch {
                ping.snapTo(1f)
                ping.animateTo(
                    0f,
                    animationSpec = spring(dampingRatio = 0.60f, stiffness = Spring.StiffnessMedium)
                )
            }
            launch {
                glitch.snapTo(1f)
                glitch.animateTo(0f, animationSpec = tween(210, easing = FastOutSlowInEasing))
            }
            launch {
                impulse.snapTo(0f)
                impulse.animateTo(1f, animationSpec = tween(640, easing = FastOutSlowInEasing))
            }
        }
        if (withTapFeedback) {
            sfx?.play(SfxType.TAP)
            haptics.performHapticFeedback(HapticFeedbackType.TextHandleMove)
        }
    }

    val topPath = remember { Path().apply { fillType = PathFillType.EvenOdd } }
    val botPath = remember { Path().apply { fillType = PathFillType.EvenOdd } }
    val pupilPath = remember { Path() }

    val gestureMod = if (interactive) {
        Modifier.pointerInput(onClick) {
            awaitEachGesture {
                val down = awaitFirstDown(requireUnconsumed = false)
                val w = this.size.width.toFloat().coerceAtLeast(1f)
                val h = this.size.height.toFloat().coerceAtLeast(1f)
                val startPos = down.position
                var maxTravel = 0f

                fun applyTilt(pos: Offset) {
                    targetTiltX = ((pos.x - w * 0.5f) / (w * 0.5f)).coerceIn(-1.15f, 1.15f)
                    targetTiltY = ((pos.y - h * 0.5f) / (h * 0.5f)).coerceIn(-1.15f, 1.15f)
                }

                applyTilt(startPos)
                var currentPointerId = down.id
                while (true) {
                    val event = awaitPointerEvent()
                    val change = event.changes.firstOrNull { it.id == currentPointerId } ?: break
                    if (!change.pressed) {
                        val travelDp = maxTravel / density
                        targetTiltX = 0f
                        targetTiltY = 0f
                        if (travelDp < 14f) {
                            firePulse(withTapFeedback = true)
                            onClick?.invoke()
                        } else {
                            firePulse(withTapFeedback = false)
                        }
                        break
                    }
                    val dist = hypot(change.position.x - startPos.x, change.position.y - startPos.y)
                    if (dist > maxTravel) maxTravel = dist
                    applyTilt(change.position)
                    if (dist / density >= 6f) {
                        change.consume()
                    }
                }
                targetTiltX = 0f
                targetTiltY = 0f
            }
        }
    } else if (onClick != null) {
        Modifier.clickable(interactionSource = interaction, indication = null) {
            firePulse(withTapFeedback = true)
            onClick()
        }
    } else {
        Modifier
    }

    val pVal = ping.value
    val impVal = impulse.value
    val recoilScale = 1f - sin(pVal * PI.toFloat()) * 0.075f

    Box(
        modifier = modifier
            .size(size)
            .graphicsLayer {
                rotationX = -tiltY * 18f
                rotationY = tiltX * 18f
                cameraDistance = 12f * density
                scaleX = recoilScale
                scaleY = recoilScale
            }
            .then(gestureMod),
        contentAlignment = Alignment.Center
    ) {
        Canvas(modifier = Modifier.fillMaxSize()) {
            val w = this.size.width
            val h = this.size.height
            val cx = w * 0.5f
            val cy = h * 0.5f
            val r = minOf(w, h) * 0.455f
            val showDetail = r >= 18f

            val isPaused = state == ValkyrieState.PAUSED
            val isFault = state == ValkyrieState.FAULT

            val accent = if (isFault) errorColor else primaryColor
            val shardColor = if (isFault) errorColor else Color.White
            val pupilColor = if (isFault) Color.White else accent
            val primaryArcColor = if (isPaused) Color.White.copy(alpha = 0.42f) else Color.White
            val ghostArcColor = Color.White.copy(alpha = if (isPaused) 0.08f else 0.17f)

            val arcStroke = maxOf(1.25f, r * 0.036f)
            val ghostStroke = maxOf(0.8f, r * 0.011f)
            val dotRadius = maxOf(1.2f, r * 0.044f)

            // Expanding double aura rings on interaction
            if (pVal > 0.01f) {
                val rippleR = r * (0.80f + (1f - pVal) * 0.24f)
                drawCircle(
                    color = accent.copy(alpha = pVal * 0.78f),
                    radius = rippleR,
                    center = Offset(cx, cy),
                    style = Stroke(width = maxOf(1f, r * 0.028f))
                )
                val outerR = r * (0.72f + (1f - pVal) * 0.36f)
                drawCircle(
                    color = (if (isFault) errorColor else tertiaryColor).copy(alpha = pVal * 0.45f),
                    radius = outerR,
                    center = Offset(cx, cy),
                    style = Stroke(width = maxOf(0.8f, r * 0.014f))
                )
            }

            // Dynamic fault-plane shear offset (subtle breathing when calm, wider split on fault)
            val breathShift = when (state) {
                ValkyrieState.IDLE -> (breath - 0.5f) * 0.020f
                ValkyrieState.RUNNING -> (breath - 0.5f) * 0.032f
                ValkyrieState.SCAN -> (breath - 0.5f) * 0.024f
                ValkyrieState.FAULT -> (breath - 0.5f) * 0.028f
                ValkyrieState.NOMINAL -> (breath - 0.5f) * 0.008f
                ValkyrieState.PAUSED -> 0f
            }
            val tapKick = pVal * 0.042f
            val shear = r * (BASE_SHIFT + faultBlend * 0.048f + breathShift + tapKick)
            val dx = FAULT_TX * shear
            val dy = FAULT_TY * shear

            // Subtle counter-tension rotation on orbital astrolabe arcs
            val orbitDeg = when (state) {
                ValkyrieState.RUNNING -> orbit
                ValkyrieState.SCAN -> orbit * 1.15f
                ValkyrieState.FAULT -> -orbit * 0.85f
                ValkyrieState.PAUSED -> 0f
                ValkyrieState.NOMINAL -> sin(orbit * PI.toFloat() / 180f) * 3.5f
                ValkyrieState.IDLE -> sin(orbit * PI.toFloat() / 180f) * 4.5f
            }

            // Hypnotic tilted diamond-pupil orientation
            val pupilAngle = when (state) {
                ValkyrieState.FAULT -> 18f + (breath - 0.5f) * 4f
                ValkyrieState.SCAN -> -18f + breath * 26f
                ValkyrieState.RUNNING -> -10.5f + sin(orbit * PI.toFloat() / 180f) * 4f
                ValkyrieState.PAUSED -> -10.5f
                ValkyrieState.NOMINAL -> -10.5f
                ValkyrieState.IDLE -> -10.5f + (breath - 0.5f) * 4.2f
            }

            scale(scale = 1f, pivot = Offset(cx, cy)) {
                // Whisper outer counter-arcs (large sizes only to preserve crisp 24dp silhouette)
                if (showDetail) {
                    val gR = r * 0.93f
                    rotate(degrees = -orbitDeg * 0.25f, pivot = Offset(cx, cy)) {
                        drawArc(
                            color = ghostArcColor,
                            startAngle = -82f,
                            sweepAngle = 30f,
                            useCenter = false,
                            topLeft = Offset(cx - gR, cy - gR),
                            size = Size(gR * 2f, gR * 2f),
                            style = Stroke(width = ghostStroke, cap = StrokeCap.Butt)
                        )
                        drawArc(
                            color = ghostArcColor,
                            startAngle = 102f,
                            sweepAngle = 32f,
                            useCenter = false,
                            topLeft = Offset(cx - gR, cy - gR),
                            size = Size(gR * 2f, gR * 2f),
                            style = Stroke(width = ghostStroke, cap = StrokeCap.Butt)
                        )
                    }
                }

                // Primary eccentric broken astrolabe arcs + orphan counterweight beads
                rotate(degrees = orbitDeg, pivot = Offset(cx, cy)) {
                    val ulR = r * 0.775f
                    drawArc(
                        color = primaryArcColor,
                        startAngle = -166f,
                        sweepAngle = 68f,
                        useCenter = false,
                        topLeft = Offset(cx - ulR, cy - ulR),
                        size = Size(ulR * 2f, ulR * 2f),
                        style = Stroke(width = arcStroke, cap = StrokeCap.Butt)
                    )

                    val lrR = r * 0.765f
                    drawArc(
                        color = if (isFault) errorColor else primaryArcColor,
                        startAngle = 16f,
                        sweepAngle = 68f,
                        useCenter = false,
                        topLeft = Offset(cx - lrR, cy - lrR),
                        size = Size(lrR * 2f, lrR * 2f),
                        style = Stroke(width = arcStroke, cap = StrokeCap.Butt)
                    )

                    drawCircle(
                        color = accent.copy(alpha = if (isPaused) 0.55f else 1f),
                        radius = dotRadius,
                        center = Offset(cx - r * 0.775f, cy - r * 0.055f)
                    )
                    drawCircle(
                        color = primaryArcColor,
                        radius = dotRadius,
                        center = Offset(cx + r * 0.765f, cy + r * 0.055f)
                    )
                }

                // Brief chromatic shear glitch ghost shards during touch impulse
                val gVal = glitch.value
                if (gVal > 0.02f && showDetail) {
                    val gOff = r * 0.085f * gVal
                    topPath.reset()
                    appendContour(topPath, TopOuter, cx + dx - gOff, cy + dy + gOff * 0.25f, r)
                    appendContour(topPath, TopInner, cx + dx - gOff, cy + dy + gOff * 0.25f, r)
                    drawPath(topPath, color = secondaryColor.copy(alpha = gVal * 0.55f))

                    botPath.reset()
                    appendContour(botPath, BotOuter, cx - dx + gOff, cy - dy - gOff * 0.25f, r)
                    appendContour(botPath, BotInner, cx - dx + gOff, cy - dy - gOff * 0.25f, r)
                    drawPath(botPath, color = tertiaryColor.copy(alpha = gVal * 0.50f))
                }

                // Upper & lower sheared monolith shards
                topPath.reset()
                appendContour(topPath, TopOuter, cx + dx, cy + dy, r)
                appendContour(topPath, TopInner, cx + dx, cy + dy, r)
                drawPath(topPath, color = shardColor)

                botPath.reset()
                appendContour(botPath, BotOuter, cx - dx, cy - dy, r)
                appendContour(botPath, BotInner, cx - dx, cy - dy, r)
                drawPath(botPath, color = shardColor)

                // Crisp fault-seam telemetry ticks tucked cleanly along the -23° void kerf
                if (showDetail) {
                    val tickH = maxOf(1.5f, r * 0.032f)
                    val tickWMain = r * 0.130f
                    val tickWMicro = r * 0.036f
                    val leftTickAlpha = when (state) {
                        ValkyrieState.RUNNING -> 0.65f + breath * 0.35f
                        ValkyrieState.SCAN -> 0.35f + breath * 0.65f
                        ValkyrieState.PAUSED -> 0.45f
                        else -> 1f
                    }
                    val rightTickAlpha = when (state) {
                        ValkyrieState.RUNNING -> 1f - breath * 0.35f
                        ValkyrieState.SCAN -> 1f - breath * 0.65f
                        ValkyrieState.PAUSED -> 0.45f
                        else -> 1f
                    }

                    // Left seam ticks
                    translate(left = cx - r * 0.520f, top = cy + r * 0.221f) {
                        rotate(degrees = FAULT_ANGLE_DEG, pivot = Offset.Zero) {
                            drawRect(
                                color = (if (isFault) Color.White else accent).copy(alpha = leftTickAlpha),
                                topLeft = Offset(-tickWMain * 0.5f, -tickH * 0.5f),
                                size = Size(tickWMain, tickH)
                            )
                        }
                    }
                    translate(left = cx - r * 0.410f, top = cy + r * 0.174f) {
                        rotate(degrees = FAULT_ANGLE_DEG, pivot = Offset.Zero) {
                            drawRect(
                                color = Color.White.copy(alpha = 0.72f * leftTickAlpha),
                                topLeft = Offset(-tickWMicro * 0.5f, -tickH * 0.5f),
                                size = Size(tickWMicro, tickH)
                            )
                        }
                    }

                    // Right seam ticks
                    translate(left = cx + r * 0.520f, top = cy - r * 0.221f) {
                        rotate(degrees = FAULT_ANGLE_DEG, pivot = Offset.Zero) {
                            drawRect(
                                color = (if (isFault) errorColor else Color.White).copy(alpha = rightTickAlpha),
                                topLeft = Offset(-tickWMain * 0.5f, -tickH * 0.5f),
                                size = Size(tickWMain, tickH)
                            )
                        }
                    }
                    translate(left = cx + r * 0.410f, top = cy - r * 0.174f) {
                        rotate(degrees = FAULT_ANGLE_DEG, pivot = Offset.Zero) {
                            drawRect(
                                color = accent.copy(alpha = rightTickAlpha),
                                topLeft = Offset(-tickWMicro * 0.5f, -tickH * 0.5f),
                                size = Size(tickWMicro, tickH)
                            )
                        }
                    }
                }

                // Floating counter-tilted diamond pupil suspended inside the void fault kerf
                val pupilScale = when (state) {
                    ValkyrieState.RUNNING -> 0.96f + breath * 0.08f
                    ValkyrieState.FAULT -> 1.08f + breath * 0.07f
                    ValkyrieState.SCAN -> 0.94f + breath * 0.12f
                    ValkyrieState.NOMINAL -> 1.00f + breath * 0.03f
                    else -> 1f
                } * (1f + gVal * 0.18f)
                val pHw = r * 0.088f * pupilScale
                val pHh = r * 0.295f * pupilScale

                rotate(degrees = pupilAngle, pivot = Offset(cx, cy)) {
                    pupilPath.reset()
                    pupilPath.moveTo(cx, cy - pHh)
                    pupilPath.lineTo(cx + pHw, cy)
                    pupilPath.lineTo(cx, cy + pHh)
                    pupilPath.lineTo(cx - pHw, cy)
                    pupilPath.close()
                    drawPath(pupilPath, color = pupilColor)

                    if (isFault) {
                        // Stark inverted fracture slash cutting across the white fault pupil
                        val slashW = maxOf(1.2f, r * 0.024f)
                        drawLine(
                            color = voidColor,
                            start = Offset(cx - pHw * 1.15f, cy),
                            end = Offset(cx + pHw * 1.15f, cy),
                            strokeWidth = slashW,
                            cap = StrokeCap.Butt
                        )
                    } else {
                        drawCircle(
                            color = voidColor,
                            radius = maxOf(1.0f, r * 0.0275f),
                            center = Offset(cx, cy)
                        )
                    }
                }
            }
        }

        // Rising geometric diamond & katakana impulse burst on touch interaction
        if (interactive && impVal > 0.01f && impVal < 0.99f) {
            val fade = (1f - impVal).coerceIn(0f, 1f)
            val rise = impVal * (size.value * 0.42f)
            val burstColor = if (state == ValkyrieState.FAULT) errorColor else tertiaryColor
            val glyphSize = (size.value * 0.15f).coerceIn(9f, 17f)

            Text(
                text = "ゴ",
                color = primaryColor,
                fontSize = glyphSize.sp,
                fontWeight = FontWeight.Black,
                modifier = Modifier.graphicsLayer {
                    translationX = size.value * 0.30f * density
                    translationY = (-size.value * 0.12f - rise) * density
                    rotationZ = -14f + impVal * 10f
                    scaleX = 0.85f + impVal * 0.35f
                    scaleY = 0.85f + impVal * 0.35f
                    alpha = fade * 0.92f
                }
            )
            Text(
                text = "◆",
                color = burstColor,
                fontSize = (glyphSize * 0.78f).sp,
                fontWeight = FontWeight.Black,
                modifier = Modifier.graphicsLayer {
                    translationX = -size.value * 0.32f * density
                    translationY = (size.value * 0.06f - rise * 0.8f) * density
                    rotationZ = 22f + impVal * 45f
                    alpha = fade * 0.86f
                }
            )
            Text(
                text = "ゴ",
                color = secondaryColor,
                fontSize = (glyphSize * 0.72f).sp,
                fontWeight = FontWeight.Black,
                modifier = Modifier.graphicsLayer {
                    translationX = -size.value * 0.22f * density
                    translationY = (-size.value * 0.26f - rise * 0.65f) * density
                    rotationZ = 11f - impVal * 12f
                    alpha = fade * 0.78f
                }
            )
        }
    }
}

private fun appendContour(path: Path, coords: FloatArray, ox: Float, oy: Float, scale: Float) {
    if (coords.size < 6) return
    path.moveTo(ox + coords[0] * scale, oy + coords[1] * scale)
    var i = 2
    while (i < coords.size) {
        path.lineTo(ox + coords[i] * scale, oy + coords[i + 1] * scale)
        i += 2
    }
    path.close()
}
