package com.gunther.ps4emu.ui.components

import androidx.compose.animation.core.*
import androidx.compose.foundation.Canvas
import androidx.compose.foundation.clickable
import androidx.compose.foundation.interaction.MutableInteractionSource
import androidx.compose.foundation.layout.size
import androidx.compose.runtime.*
import androidx.compose.ui.Modifier
import androidx.compose.ui.geometry.CornerRadius
import androidx.compose.ui.geometry.Offset
import androidx.compose.ui.geometry.Size
import androidx.compose.ui.graphics.*
import androidx.compose.ui.graphics.drawscope.Stroke
import androidx.compose.ui.graphics.drawscope.rotate
import androidx.compose.ui.graphics.drawscope.translate
import androidx.compose.ui.unit.Dp
import androidx.compose.ui.unit.dp
import kotlin.math.PI
import kotlin.math.cos
import kotlin.math.sin

enum class GuntherMood {
    IDLE,
    RUNNING,
    PAUSED,
    FAULT,
    INSPECT,
    HAPPY,
    GLUM
}

object GuntherQuips {
    private val idle = listOf(
        "0x401000 smells like burnt solder.",
        "sleep is for people with JITs.",
        "left eye sees PM4. right eye sees nothing.",
        "no retail keys. quit poking.",
        "fed the TLB 400k bytes. still hungry.",
        "my hairclip is a valid exit code.",
        "tape says homebrew only. i obey.",
        "found 12 HLE modules in a toaster.",
        "do NOT ask what's under the monocle.",
        "flicker = character."
    )
    private val fault = listOf(
        "uh. that page bit me.",
        "sigfpe? not on my watch. rewind.",
        "spinning in circles is MY job.",
        "caught it before android cried."
    )
    private val happy = listOf(
        "A+ stability. weird.",
        "frame pacing actually behaved?!",
        "zero underruns. suspicious.",
        "clean pixels. give me coffee."
    )

    fun pick(mood: GuntherMood, seed: Int): String = when (mood) {
        GuntherMood.FAULT, GuntherMood.GLUM -> fault[seed.coerceAtLeast(0) % fault.size]
        GuntherMood.HAPPY -> happy[seed.coerceAtLeast(0) % happy.size]
        else -> idle[seed.coerceAtLeast(0) % idle.size]
    }
}

/**
 * Günther — avant-garde monochrome manga-ink female anime mascot.
 * Asymmetric choppy bob, crooked oscilloscope-prong ahoge, barcode hairclip,
 * giant bolted CRT monocle (left eye) with live reactive waveform/reticle,
 * hypnotic spiral deadpan right eye, sleepless hatch lines, snaggletooth smirk,
 * and oversized high-collar lab turtleneck. Pure B&W crisp vector art (~8 KB).
 */
@Composable
fun GuntherMascot(
    mood: GuntherMood = GuntherMood.IDLE,
    size: Dp = 112.dp,
    inverted: Boolean = false,
    onClick: (() -> Unit)? = null,
    modifier: Modifier = Modifier
) {
    val inf = rememberInfiniteTransition(label = "gunther_life")
    val phase by inf.animateFloat(
        initialValue = 0f,
        targetValue = (2.0 * PI).toFloat(),
        animationSpec = infiniteRepeatable(
            animation = tween(durationMillis = if (mood == GuntherMood.RUNNING) 1600 else 3600, easing = LinearEasing)
        ),
        label = "phase"
    )
    val blinkTick by inf.animateFloat(
        initialValue = 0f,
        targetValue = 1f,
        animationSpec = infiniteRepeatable(
            animation = tween(durationMillis = 4600, easing = LinearEasing)
        ),
        label = "blink"
    )
    var hopTrigger by remember { mutableIntStateOf(0) }
    val hopOffset by animateFloatAsState(
        targetValue = if (hopTrigger % 2 == 1) -6f else 0f,
        animationSpec = spring(dampingRatio = 0.42f, stiffness = 500f),
        finishedListener = { if (hopTrigger % 2 == 1) hopTrigger++ },
        label = "hop"
    )

    val paper = if (inverted) Color.Black else Color.White
    val ink = if (inverted) Color.White else Color.Black
    val midGray = if (inverted) Color(0xFFB4B4B4) else Color(0xFF3F3F46)

    val clickMod = if (onClick != null) {
        Modifier.clickable(
            indication = null,
            interactionSource = remember { MutableInteractionSource() }
        ) {
            hopTrigger++
            onClick()
        }
    } else Modifier

    Canvas(modifier = modifier.size(size).then(clickMod)) {
        val s = this.size.minDimension / 200f
        val bobY = sin(phase) * (if (mood == GuntherMood.RUNNING) 3.0f else 2.0f) + hopOffset
        val tilt = when (mood) {
            GuntherMood.FAULT -> -7.5f + sin(phase * 4f) * 1.5f
            GuntherMood.GLUM -> -4.5f
            GuntherMood.RUNNING -> 2.8f + sin(phase * 2f) * 0.8f
            else -> sin(phase * 0.5f) * 1.4f
        }
        val blinkClosed = mood == GuntherMood.IDLE && blinkTick > 0.94f && blinkTick < 0.985f

        // Subtle manga halftone dot band behind silhouette (pure editorial touch)
        val dotSpacing = 12f * s
        for (row in 2..14) {
            for (col in 2..14) {
                val dx = (col - 8f)
                val dy = (row - 8f)
                val d = dx * dx + dy * dy
                if (d in 18f..38f && (row + col) % 2 == 0) {
                    drawCircle(
                        color = paper.copy(alpha = 0.14f),
                        radius = (1.55f * s),
                        center = Offset(col * dotSpacing, row * dotSpacing + 6f * s)
                    )
                }
            }
        }

        // Tiny floating technical registration ticks outside head
        val tickStroke = Stroke(width = 1.6f * s)
        drawLine(paper.copy(alpha = 0.45f), Offset(12f * s, 18f * s), Offset(26f * s, 18f * s), tickStroke.width)
        drawLine(paper.copy(alpha = 0.45f), Offset(18f * s, 12f * s), Offset(18f * s, 26f * s), tickStroke.width)
        drawLine(paper.copy(alpha = 0.35f), Offset(176f * s, 174f * s), Offset(188f * s, 174f * s), tickStroke.width)
        drawLine(paper.copy(alpha = 0.35f), Offset(182f * s, 168f * s), Offset(182f * s, 180f * s), tickStroke.width)

        translate(top = bobY * s) {
            rotate(degrees = tilt, pivot = Offset(100f * s, 112f * s)) {
                // --- 1. Oversized asymmetric choppy bob hair (back silhouette in stark white rim + black core) ---
                val hairBack = Path().apply {
                    moveTo(32f * s, 112f * s)
                    cubicTo(24f * s, 62f * s, 56f * s, 30f * s, 102f * s, 30f * s)
                    cubicTo(148f * s, 30f * s, 176f * s, 66f * s, 168f * s, 122f * s)
                    // Jagged right crop
                    lineTo(158f * s, 150f * s)
                    lineTo(149f * s, 134f * s)
                    lineTo(140f * s, 152f * s)
                    // Bottom across behind neck
                    lineTo(58f * s, 150f * s)
                    // Longer sharp asymmetric left drape
                    lineTo(44f * s, 168f * s)
                    lineTo(41f * s, 136f * s)
                    lineTo(28f * s, 148f * s)
                    close()
                }
                drawPath(hairBack, color = ink)
                drawPath(hairBack, color = paper, style = Stroke(width = 3.2f * s, join = StrokeJoin.Miter))

                // Crooked broken-plug / oscilloscope ahoge antenna twitching on crown
                val ahogeTwitch = sin(phase * 2f) * (if (mood == GuntherMood.FAULT) 6f else 2.5f)
                val ahoge = Path().apply {
                    moveTo(96f * s, 33f * s)
                    cubicTo(90f * s, 18f * s, 108f * s, 8f * s, (124f + ahogeTwitch) * s, 18f * s)
                    lineTo((114f + ahogeTwitch) * s, 21f * s)
                    lineTo((122f + ahogeTwitch) * s, 29f * s)
                    lineTo(106f * s, 23f * s)
                    lineTo(101f * s, 33f * s)
                }
                drawPath(ahoge, color = paper)
                drawPath(ahoge, color = ink, style = Stroke(width = 1.6f * s))

                // --- 2. Oversized high-collar lab turtleneck jacket ---
                val jacket = Path().apply {
                    moveTo(36f * s, 200f * s)
                    lineTo(48f * s, 158f * s)
                    lineTo(66f * s, 142f * s)
                    lineTo(100f * s, 154f * s)
                    lineTo(134f * s, 142f * s)
                    lineTo(154f * s, 160f * s)
                    lineTo(164f * s, 200f * s)
                    close()
                }
                drawPath(jacket, color = paper)
                drawPath(jacket, color = ink, style = Stroke(width = 3f * s))

                // Stark black lapel shadows / geometric zip slash
                val innerCollar = Path().apply {
                    moveTo(74f * s, 146f * s)
                    lineTo(100f * s, 166f * s)
                    lineTo(126f * s, 146f * s)
                    lineTo(124f * s, 200f * s)
                    lineTo(76f * s, 200f * s)
                    close()
                }
                drawPath(innerCollar, color = ink)
                // Collar hatch lines & crisp off-center zipper
                drawLine(paper, Offset(104f * s, 164f * s), Offset(104f * s, 200f * s), 2.4f * s)
                for (i in 0..4) {
                    val y = (172f + i * 6f) * s
                    drawLine(paper, Offset(100f * s, y), Offset(108f * s, y), 1.4f * s)
                }
                // Sharp white jacket shoulder seam
                drawLine(ink, Offset(66f * s, 142f * s), Offset(82f * s, 182f * s), 2.4f * s)
                drawLine(ink, Offset(134f * s, 142f * s), Offset(118f * s, 182f * s), 2.4f * s)

                // --- 3. Pale angular anime face ---
                val face = Path().apply {
                    moveTo(60f * s, 72f * s)
                    lineTo(140f * s, 72f * s)
                    lineTo(138f * s, 114f * s)
                    lineTo(124f * s, 138f * s)
                    lineTo(100f * s, 148f * s)
                    lineTo(76f * s, 138f * s)
                    lineTo(62f * s, 114f * s)
                    close()
                }
                drawPath(face, color = paper)
                drawPath(face, color = ink, style = Stroke(width = 2.8f * s, join = StrokeJoin.Miter))

                // Subtle neck ink cast shadow under chin
                val neckShadow = Path().apply {
                    moveTo(86f * s, 144f * s)
                    lineTo(114f * s, 144f * s)
                    lineTo(100f * s, 158f * s)
                    close()
                }
                drawPath(neckShadow, color = midGray)

                // Dangling geometric diamond oscilloscope earring (viewer's left)
                drawLine(paper, Offset(58f * s, 114f * s), Offset(51f * s, 127f * s), 1.15f * s)
                val earring = Path().apply {
                    moveTo(51f * s, 127f * s)
                    lineTo(56f * s, 135f * s)
                    lineTo(51f * s, 143f * s)
                    lineTo(46f * s, 135f * s)
                    close()
                }
                drawPath(earring, color = ink)
                drawPath(earring, color = paper, style = Stroke(width = 1.2f * s))
                drawCircle(paper, radius = 1.4f * s, center = Offset(51f * s, 135f * s))

                // --- 4. Right eye (viewer's left): wide deadpan spiral / hypnotic anime eye ---
                val eyeCx = 79f * s
                val eyeCy = 104f * s
                if (blinkClosed) {
                    drawLine(ink, Offset(eyeCx - 12f * s, eyeCy + 2f * s), Offset(eyeCx + 12f * s, eyeCy), 3.4f * s)
                } else if (mood == GuntherMood.PAUSED) {
                    drawLine(ink, Offset(eyeCx - 12f * s, eyeCy - 3f * s), Offset(eyeCx + 12f * s, eyeCy - 3f * s), 3.2f * s)
                    drawCircle(ink, radius = 4.5f * s, center = Offset(eyeCx, eyeCy + 2f * s))
                    drawLine(ink, Offset(eyeCx - 10f * s, eyeCy + 7f * s), Offset(eyeCx + 9f * s, eyeCy + 7f * s), 1.4f * s)
                } else {
                    // Thick stylized manga upper lash wedge
                    val lash = Path().apply {
                        moveTo(eyeCx - 15f * s, eyeCy - 6f * s)
                        lineTo(eyeCx - 10f * s, eyeCy - 13f * s)
                        lineTo(eyeCx + 13f * s, eyeCy - 11f * s)
                        lineTo(eyeCx + 15f * s, eyeCy - 4f * s)
                        lineTo(eyeCx - 11f * s, eyeCy - 5f * s)
                        close()
                    }
                    drawPath(lash, color = ink)
                    // Outer iris oval + hypnotic concentric ring (or spiraling panic in FAULT)
                    drawOval(
                        color = ink,
                        topLeft = Offset(eyeCx - 8.5f * s, eyeCy - 4.5f * s),
                        size = Size(17f * s, 17f * s),
                        style = Stroke(width = 2.2f * s)
                    )
                    if (mood == GuntherMood.FAULT || mood == GuntherMood.GLUM) {
                        val spin = phase * 3.5f
                        val rMax = 7.2f * s
                        val spiral = Path().apply {
                            for (i in 0..24) {
                                val t = i / 24f
                                val ang = spin + t * (4f * PI.toFloat())
                                val rr = rMax * t
                                val px = eyeCx + cos(ang) * rr
                                val py = eyeCy + 4f * s + sin(ang) * rr
                                if (i == 0) moveTo(px, py) else lineTo(px, py)
                            }
                        }
                        drawPath(spiral, color = ink, style = Stroke(width = 1.6f * s))
                    } else {
                        drawCircle(ink, radius = 4.2f * s, center = Offset(eyeCx + 0.5f * s, eyeCy + 4f * s))
                        drawCircle(paper, radius = 1.8f * s, center = Offset(eyeCx - 2.2f * s, eyeCy + 1.4f * s))
                    }
                    // Sleepless-dev tiny diagonal under-eye hatching
                    for (k in 0..2) {
                        val hx = eyeCx - 7f * s + k * 5f * s
                        drawLine(ink, Offset(hx, eyeCy + 15f * s), Offset(hx - 2f * s, eyeCy + 19f * s), 1.1f * s)
                    }
                }

                // --- 5. Left eye (viewer's right): WEIRD BOLTED-ON CRT VISOR MONOCLE ---
                val mCx = 123f * s
                val mCy = 104f * s
                // Strap running across temple & cheek bolts
                drawLine(ink, Offset(102f * s, 102f * s), Offset(146f * s, 100f * s), 4.2f * s)
                drawRoundRect(
                    color = paper,
                    topLeft = Offset(mCx - 21f * s, mCy - 19f * s),
                    size = Size(42f * s, 38f * s),
                    cornerRadius = CornerRadius(7f * s, 7f * s)
                )
                drawRoundRect(
                    color = ink,
                    topLeft = Offset(mCx - 21f * s, mCy - 19f * s),
                    size = Size(42f * s, 38f * s),
                    cornerRadius = CornerRadius(7f * s, 7f * s),
                    style = Stroke(width = 3.2f * s)
                )
                // Inner dark CRT screen
                drawRoundRect(
                    color = ink,
                    topLeft = Offset(mCx - 16f * s, mCy - 14f * s),
                    size = Size(32f * s, 28f * s),
                    cornerRadius = CornerRadius(4f * s, 4f * s)
                )
                // Corner micro-bolts
                val boltOffsets = listOf(-17.5f to -15.5f, 17.5f to -15.5f, -17.5f to 15.5f, 17.5f to 15.5f)
                boltOffsets.forEach { (bx, by) ->
                    drawCircle(paper, radius = 1.4f * s, center = Offset(mCx + bx * s, mCy + by * s))
                }
                // Live reactive CRT screen contents!
                when (mood) {
                    GuntherMood.FAULT -> {
                        // Cracked jagged X
                        drawLine(paper, Offset(mCx - 10f * s, mCy - 8f * s), Offset(mCx + 10f * s, mCy + 8f * s), 3.0f * s)
                        drawLine(paper, Offset(mCx + 10f * s, mCy - 8f * s), Offset(mCx - 10f * s, mCy + 8f * s), 3.0f * s)
                    }
                    GuntherMood.PAUSED -> {
                        // Flatline
                        drawLine(paper, Offset(mCx - 11f * s, mCy), Offset(mCx + 11f * s, mCy), 2.2f * s)
                    }
                    GuntherMood.INSPECT -> {
                        // Scanning crosshair reticle
                        val scanX = sin(phase * 1.5f) * 5f * s
                        drawCircle(paper, radius = 7f * s, center = Offset(mCx + scanX, mCy), style = Stroke(1.6f * s))
                        drawLine(paper, Offset(mCx + scanX - 10f * s, mCy), Offset(mCx + scanX + 10f * s, mCy), 1.3f * s)
                        drawLine(paper, Offset(mCx + scanX, mCy - 10f * s), Offset(mCx + scanX, mCy + 10f * s), 1.3f * s)
                    }
                    GuntherMood.HAPPY -> {
                        // Crisp curved anime happy arc `^` inside CRT
                        val arc = Path().apply {
                            moveTo(mCx - 9f * s, mCy + 4f * s)
                            lineTo(mCx, mCy - 6f * s)
                            lineTo(mCx + 9f * s, mCy + 4f * s)
                        }
                        drawPath(arc, color = paper, style = Stroke(width = 3.0f * s, cap = StrokeCap.Round, join = StrokeJoin.Round))
                    }
                    GuntherMood.GLUM -> {
                        // Droopy diagonal slash
                        drawLine(paper, Offset(mCx - 9f * s, mCy - 3f * s), Offset(mCx + 9f * s, mCy + 4f * s), 2.5f * s)
                    }
                    else -> {
                        // Live oscillating oscilloscope wave!
                        val wave = Path().apply {
                            val amp = if (mood == GuntherMood.RUNNING) 8.5f else 4.5f
                            val freq = if (mood == GuntherMood.RUNNING) 3.2f else 1.8f
                            for (i in 0..16) {
                                val t = i / 16f
                                val x = (mCx - 13f * s) + t * 26f * s
                                val y = mCy + sin(t * freq * 2f * PI.toFloat() + phase * 3f) * amp * s
                                if (i == 0) moveTo(x, y) else lineTo(x, y)
                            }
                        }
                        drawPath(wave, color = paper, style = Stroke(width = 2.0f * s, cap = StrokeCap.Round))
                    }
                }
                // Crisp diagonal glass glint stripe on monocle corner
                drawLine(
                    paper.copy(alpha = 0.85f),
                    Offset(mCx - 12f * s, mCy - 12f * s),
                    Offset(mCx - 5f * s, mCy - 5f * s),
                    2.0f * s
                )

                // --- 6. Minimal nose tick & signature weird fanged smirk ---
                drawLine(ink, Offset(99f * s, 117f * s), Offset(97f * s, 121f * s), 1.8f * s)
                when (mood) {
                    GuntherMood.FAULT -> {
                        // Wobbly jagged panic mouth
                        val m = Path().apply {
                            moveTo(86f * s, 132f * s)
                            lineTo(93f * s, 128f * s)
                            lineTo(99f * s, 134f * s)
                            lineTo(106f * s, 128f * s)
                            lineTo(113f * s, 133f * s)
                        }
                        drawPath(m, color = ink, style = Stroke(width = 2.2f * s, join = StrokeJoin.Round))
                    }
                    GuntherMood.PAUSED, GuntherMood.GLUM -> {
                        drawLine(ink, Offset(88f * s, 131f * s), Offset(110f * s, 130f * s), 2.2f * s)
                    }
                    else -> {
                        // Mischievous crooked smirk with tiny white snaggletooth!
                        val smirk = Path().apply {
                            moveTo(86f * s, 129f * s)
                            quadraticTo(100f * s, 134f * s, 114f * s, 125f * s)
                        }
                        drawPath(smirk, color = ink, style = Stroke(width = 2.4f * s, cap = StrokeCap.Round))
                        if (mood == GuntherMood.HAPPY || mood == GuntherMood.RUNNING || hopTrigger % 2 == 1) {
                            val fang = Path().apply {
                                moveTo(104f * s, 130f * s)
                                lineTo(107f * s, 136f * s)
                                lineTo(110f * s, 128f * s)
                                close()
                            }
                            drawPath(fang, color = paper)
                            drawPath(fang, color = ink, style = Stroke(width = 1.4f * s))
                        }
                    }
                }

                // --- 7. Seamless asymmetric jagged bangs layered over forehead + barcode hairclip ---
                val bangs = Path().apply {
                    moveTo(42f * s, 88f * s)
                    lineTo(48f * s, 44f * s)
                    lineTo(100f * s, 29f * s)
                    lineTo(153f * s, 44f * s)
                    lineTo(157f * s, 86f * s)
                    // Sharp uneven manga bang cuts
                    lineTo(140f * s, 68f * s)
                    lineTo(132f * s, 86f * s)
                    lineTo(119f * s, 63f * s)
                    lineTo(105f * s, 92f * s)
                    lineTo(96f * s, 62f * s)
                    lineTo(80f * s, 86f * s)
                    lineTo(72f * s, 61f * s)
                    lineTo(57f * s, 91f * s)
                    close()
                }
                drawPath(bangs, color = ink)
                // Only stroke lower bang tips so forehead flows seamlessly out of crown hair
                val bangTips = Path().apply {
                    moveTo(156f * s, 85f * s)
                    lineTo(140f * s, 68f * s)
                    lineTo(132f * s, 86f * s)
                    lineTo(119f * s, 63f * s)
                    lineTo(105f * s, 92f * s)
                    lineTo(96f * s, 62f * s)
                    lineTo(80f * s, 86f * s)
                    lineTo(72f * s, 61f * s)
                    lineTo(57f * s, 91f * s)
                    lineTo(43f * s, 87f * s)
                }
                drawPath(bangTips, color = paper, style = Stroke(width = 1.4f * s, join = StrokeJoin.Miter))
                // Framing cheek side locks
                val lockL = Path().apply {
                    moveTo(45f * s, 76f * s); lineTo(57f * s, 91f * s); lineTo(61f * s, 126f * s); lineTo(52f * s, 113f * s); lineTo(44f * s, 134f * s); close()
                }
                val lockR = Path().apply {
                    moveTo(155f * s, 76f * s); lineTo(143f * s, 88f * s); lineTo(148f * s, 122f * s); lineTo(157f * s, 110f * s); lineTo(154f * s, 135f * s); close()
                }
                drawPath(lockL, color = ink)
                drawPath(lockR, color = ink)

                // Stark white manga hair sheen band across crown
                drawLine(paper, Offset(66f * s, 54f * s), Offset(92f * s, 49f * s), 3.6f * s)
                drawLine(paper, Offset(102f * s, 48f * s), Offset(112f * s, 49f * s), 3.6f * s)
                drawLine(paper, Offset(122f * s, 51f * s), Offset(136f * s, 55f * s), 2.4f * s)

                // Weird signature barcode hairclip on left side of bangs
                rotate(degrees = -18f, pivot = Offset(66f * s, 62f * s)) {
                    drawRect(paper, topLeft = Offset(52f * s, 56f * s), size = Size(24f * s, 9f * s))
                    drawRect(ink, topLeft = Offset(52f * s, 56f * s), size = Size(24f * s, 9f * s), style = Stroke(1.3f * s))
                    val barXs = listOf(55f, 58f, 60f, 64f, 68f, 70f, 73f)
                    barXs.forEachIndexed { idx, bx ->
                        drawLine(ink, Offset(bx * s, 57.5f * s), Offset(bx * s, 63.5f * s), (if (idx % 2 == 0) 1.8f else 0.9f) * s)
                    }
                }

                // Spark stress ticks floating next to head on FAULT
                if (mood == GuntherMood.FAULT) {
                    drawLine(paper, Offset(158f * s, 42f * s), Offset(174f * s, 30f * s), 2.6f * s)
                    drawLine(paper, Offset(164f * s, 58f * s), Offset(182f * s, 52f * s), 2.2f * s)
                    drawLine(paper, Offset(162f * s, 72f * s), Offset(178f * s, 76f * s), 2.0f * s)
                }
            }
        }
    }
}
