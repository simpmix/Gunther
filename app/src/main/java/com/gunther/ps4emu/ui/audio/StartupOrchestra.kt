package com.gunther.ps4emu.ui.audio

import android.content.Context
import android.media.AudioAttributes
import android.media.AudioFormat
import android.media.AudioManager
import android.media.AudioTrack
import androidx.compose.runtime.Composable
import androidx.compose.runtime.DisposableEffect
import androidx.compose.runtime.remember
import androidx.compose.runtime.staticCompositionLocalOf
import androidx.compose.ui.platform.LocalContext
import kotlinx.coroutines.flow.MutableStateFlow
import kotlinx.coroutines.flow.StateFlow
import kotlinx.coroutines.flow.asStateFlow
import java.util.concurrent.atomic.AtomicInteger
import kotlin.math.PI
import kotlin.math.cos
import kotlin.math.exp
import kotlin.math.pow
import kotlin.math.sin
import kotlin.math.sqrt
import kotlin.math.tanh

/**
 * Pure-Kotlin 44.1 kHz stereo 16-bit PCM orchestral cold-boot theme synthesizer (zero external assets).
 *
 * Original ~4.8 s serene harmonic composition inspired by classic console boot chimes:
 * - 0.0 s – 1.8 s: Whispered bowed string ensemble tuning fifth (D3 + A3 + E4), 5-voice gently detuned
 *   harmonics with delayed 5.2 Hz vibrato sweeping through a warm dual-pole low-pass filter (320 -> 2400 Hz).
 * - 1.4 s – 3.4 s: Luminous D Lydian / Maj9 orchestral bloom (D2/D3 sub-cello warmth, D3/A3/D4/F#4/A4/C#5/E5
 *   + subtle G#4 shimmer) with delicate harp/celesta harmonic overtone arpeggio (A4 -> E5 -> F#5 -> C#6 -> D5).
 * - 3.2 s – 4.8 s: Lush stereo Schroeder/comb concert-hall reverb tail decaying exponentially to exact silence.
 *
 * Output is passed through a gentle soft-knee limiter strictly capped at ~0.34 peak amplitude,
 * with cosine attack/release ramps and a smooth 250 ms cosine fade-out on skip/exit.
 */
class StartupOrchestra {
    private val _isPlaying = MutableStateFlow(false)
    val isPlaying: StateFlow<Boolean> = _isPlaying.asStateFlow()

    private val _progress = MutableStateFlow(0f)
    val progress: StateFlow<Float> = _progress.asStateFlow()

    private val _envelope = MutableStateFlow(0f)
    val envelope: StateFlow<Float> = _envelope.asStateFlow()

    private val sessionGen = AtomicInteger(0)
    private val lock = Any()

    @Volatile
    private var released = false

    @Volatile
    private var fadeOutRequested = false

    @Volatile
    private var fadeOutGen = -1

    @Volatile
    private var activeTrack: AudioTrack? = null

    @Volatile
    private var renderThread: Thread? = null

    /**
     * Starts playing the startup orchestral bloom on a background daemon thread.
     * Respects [enabled] and [AudioManager.RINGER_MODE_NORMAL].
     * Set [forcePreview] = true to allow on-demand audition from `04 SYS` when boot chime is toggled off.
     */
    fun play(context: Context, enabled: Boolean, forcePreview: Boolean = false) {
        if (released) return
        if (!enabled && !forcePreview) return

        val appCtx = context.applicationContext
        val ringerMode = try {
            val am = appCtx.getSystemService(Context.AUDIO_SERVICE) as? AudioManager
            am?.ringerMode ?: AudioManager.RINGER_MODE_NORMAL
        } catch (_: Exception) {
            AudioManager.RINGER_MODE_NORMAL
        }
        if (ringerMode != AudioManager.RINGER_MODE_NORMAL) return

        val myGen = sessionGen.incrementAndGet()
        val prevTrack: AudioTrack?
        val prevThread: Thread?
        synchronized(lock) {
            fadeOutRequested = false
            fadeOutGen = -1
            prevTrack = activeTrack
            activeTrack = null
            prevThread = renderThread
            renderThread = null
        }
        abortTrackQuietly(prevTrack)
        prevThread?.interrupt()

        val thread = Thread({
            runPlayback(myGen)
        }, "gunther-orchestra-$myGen").apply {
            isDaemon = true
            priority = Thread.NORM_PRIORITY + 1
        }
        synchronized(lock) {
            if (released || sessionGen.get() != myGen) return
            renderThread = thread
        }
        thread.start()
    }

    /**
     * Initiates a smooth 250 ms cosine fade-out so the reverb tail melts naturally on skip/exit.
     */
    fun fadeOutAndStop() {
        val currentGen = sessionGen.get()
        if (currentGen == 0) return
        fadeOutGen = currentGen
        fadeOutRequested = true
    }

    /**
     * Immediately stops playback and releases audio resources. Safe to call multiple times.
     */
    fun release() {
        if (released) return
        released = true
        sessionGen.incrementAndGet()
        val trackToStop: AudioTrack?
        val threadToStop: Thread?
        synchronized(lock) {
            fadeOutRequested = true
            trackToStop = activeTrack
            activeTrack = null
            threadToStop = renderThread
            renderThread = null
        }
        abortTrackQuietly(trackToStop)
        threadToStop?.interrupt()
        _isPlaying.value = false
        _envelope.value = 0f
        _progress.value = 0f
    }

    private fun runPlayback(myGen: Int) {
        var track: AudioTrack? = null
        try {
            val minBufBytes = AudioTrack.getMinBufferSize(
                SAMPLE_RATE,
                AudioFormat.CHANNEL_OUT_STEREO,
                AudioFormat.ENCODING_PCM_16BIT
            )
            if (minBufBytes <= 0) return

            // Keep buffer tight (~92 ms) so skip/exit 250 ms fade-out begins almost instantaneously.
            val chunkBytes = CHUNK_FRAMES * STEREO_FRAME_BYTES
            val bufferBytes = maxOf(minBufBytes, chunkBytes * 3)

            val attrs = AudioAttributes.Builder()
                .setUsage(AudioAttributes.USAGE_MEDIA)
                .setContentType(AudioAttributes.CONTENT_TYPE_MUSIC)
                .build()
            val format = AudioFormat.Builder()
                .setEncoding(AudioFormat.ENCODING_PCM_16BIT)
                .setSampleRate(SAMPLE_RATE)
                .setChannelMask(AudioFormat.CHANNEL_OUT_STEREO)
                .build()

            track = AudioTrack.Builder()
                .setAudioAttributes(attrs)
                .setAudioFormat(format)
                .setBufferSizeInBytes(bufferBytes)
                .setTransferMode(AudioTrack.MODE_STREAM)
                .build()

            if (track.state != AudioTrack.STATE_INITIALIZED) {
                return
            }

            synchronized(lock) {
                if (released || sessionGen.get() != myGen || (fadeOutRequested && fadeOutGen == myGen)) {
                    return
                }
                activeTrack = track
            }

            _isPlaying.value = true
            _progress.value = 0f
            _envelope.value = 0f

            track.play()

            val engine = SynthEngine()
            val pcm = ShortArray(CHUNK_FRAMES * 2)
            var frameIndex = 0
            var fadeCursor = -1

            while (frameIndex < TOTAL_FRAMES && !released && sessionGen.get() == myGen && !Thread.currentThread().isInterrupted) {
                if (fadeOutRequested && fadeOutGen == myGen && fadeCursor < 0) {
                    fadeCursor = 0
                }

                val framesThisChunk = minOf(CHUNK_FRAMES, TOTAL_FRAMES - frameIndex)
                var peakEnv = 0f

                for (i in 0 until framesThisChunk) {
                    val sampleIdx = frameIndex + i
                    engine.step(sampleIdx)
                    var outL = engine.sampleL
                    var outR = engine.sampleR

                    if (fadeCursor >= 0) {
                        val gain = if (fadeCursor >= FADE_OUT_FRAMES) {
                            0.0
                        } else {
                            val p = fadeCursor.toDouble() / FADE_OUT_FRAMES
                            0.5 * (1.0 + cos(PI * p))
                        }
                        outL *= gain
                        outR *= gain
                        fadeCursor++
                    }

                    val mag = maxOf(kotlin.math.abs(outL), kotlin.math.abs(outR)).toFloat()
                    if (mag > peakEnv) peakEnv = mag

                    val sL = (outL.coerceIn(-PEAK_CEILING, PEAK_CEILING) * 32767.0).toInt().toShort()
                    val sR = (outR.coerceIn(-PEAK_CEILING, PEAK_CEILING) * 32767.0).toInt().toShort()
                    pcm[i * 2] = sL
                    pcm[i * 2 + 1] = sR
                }

                val written = track.write(pcm, 0, framesThisChunk * 2, AudioTrack.WRITE_BLOCKING)
                if (written < 0) break

                frameIndex += framesThisChunk
                if (sessionGen.get() == myGen && !released) {
                    _progress.value = (frameIndex.toFloat() / TOTAL_FRAMES).coerceIn(0f, 1f)
                    _envelope.value = (peakEnv / PEAK_CEILING.toFloat()).coerceIn(0f, 1f)
                }

                if (fadeCursor >= FADE_OUT_FRAMES) {
                    break
                }
            }

            // Let the short remaining hardware buffer tail drain cleanly unless interrupted/released.
            if (sessionGen.get() == myGen && !released && fadeCursor < 0) {
                try {
                    track.stop()
                } catch (_: Exception) {
                }
            }
        } catch (_: Throwable) {
            // Gracefully ignore missing/busy audio devices or restricted environments.
        } finally {
            synchronized(lock) {
                if (activeTrack === track) {
                    activeTrack = null
                }
                if (renderThread === Thread.currentThread()) {
                    renderThread = null
                }
            }
            stopTrackQuietly(track)
            if (sessionGen.get() == myGen) {
                _isPlaying.value = false
                _envelope.value = 0f
                _progress.value = if (released) 0f else _progress.value
            }
        }
    }

    private fun abortTrackQuietly(track: AudioTrack?) {
        if (track == null) return
        try {
            if (track.playState == AudioTrack.PLAYSTATE_PLAYING) {
                track.pause()
                track.flush()
            }
        } catch (_: Exception) {
        }
        try {
            track.stop()
        } catch (_: Exception) {
        }
    }

    private fun stopTrackQuietly(track: AudioTrack?) {
        if (track == null) return
        abortTrackQuietly(track)
        try {
            track.release()
        } catch (_: Exception) {
        }
    }

    /**
     * Stateful DSP engine for the original D Lydian / Maj9 orchestral cold-boot theme.
     * Allocation-free per-sample processing with primitive arrays.
     */
    private class SynthEngine {
        private val dt = 1.0 / SAMPLE_RATE
        var sampleL = 0.0
            private set
        var sampleR = 0.0
            private set

        // 5-voice bowed string ensemble detuning (cents) and gentle stereo spread [-1, +1]
        private val detuneRatios = doubleArrayOf(
            2.0.pow(-11.4 / 1200.0),
            2.0.pow(-5.1 / 1200.0),
            1.0,
            2.0.pow(4.7 / 1200.0),
            2.0.pow(10.8 / 1200.0)
        )
        private val voicePanL = DoubleArray(5)
        private val voicePanR = DoubleArray(5)

        // String ensemble voice definitions: (freqHz, startSec, peakSec, fadeStartSec, fadeTauSec, gain, isWarmPad, stereoBias)
        private val stringDefs = arrayOf(
            // Phase 1: delicate whispered tuning fifth (D3 + A3 + E4)
            StringVoiceDef(146.83, 0.02, 1.35, 2.55, 0.56, 0.140, true, -0.22),  // D3 tuning root
            StringVoiceDef(220.00, 0.10, 1.45, 2.65, 0.54, 0.120, true, 0.18),   // A3 tuning fifth
            StringVoiceDef(329.63, 0.30, 1.60, 2.75, 0.52, 0.088, true, 0.34),   // E4 airy ninth whisper

            // Phase 2: serene D Lydian / Maj9 orchestral bloom
            StringVoiceDef(146.83, 1.28, 2.35, 2.95, 0.55, 0.120, true, -0.30),  // D3 core warmth
            StringVoiceDef(220.00, 1.38, 2.40, 2.95, 0.53, 0.105, true, 0.24),   // A3 anchor
            StringVoiceDef(293.66, 1.44, 2.42, 2.98, 0.50, 0.102, false, -0.10), // D4 bloom
            StringVoiceDef(369.99, 1.50, 2.46, 3.00, 0.48, 0.095, false, -0.36), // F#4 luminous major third
            StringVoiceDef(415.30, 1.62, 2.48, 2.86, 0.42, 0.036, false, 0.42),  // G#4 subtle Lydian whisper
            StringVoiceDef(440.00, 1.54, 2.50, 3.02, 0.48, 0.082, false, 0.28),  // A4 upper fifth
            StringVoiceDef(554.37, 1.68, 2.58, 3.06, 0.46, 0.068, false, -0.20), // C#5 Maj7 glow
            StringVoiceDef(659.25, 1.74, 2.62, 3.08, 0.45, 0.060, false, 0.32)   // E5 Maj9 shimmer
        )

        private val stringPhases = DoubleArray(stringDefs.size * 5)
        private val stringVibratoBias = DoubleArray(stringDefs.size * 5)

        // Soft sub-cello pedal warmth (D2 + D3 harmonic breath)
        private var celloPhase1 = 0.0
        private var celloPhase2 = 0.0

        // Delicate harp/celesta harmonic overtone arpeggio: A4 -> E5 -> F#5 -> C#6 -> D5
        private val chimeNotes = arrayOf(
            ChimeDef(440.00, 1.52, 0.072, -0.30, 2.6),  // A4
            ChimeDef(659.25, 1.84, 0.068, 0.26, 2.4),   // E5
            ChimeDef(739.99, 2.16, 0.066, -0.18, 2.3),  // F#5
            ChimeDef(1108.73, 2.52, 0.048, 0.34, 2.7),  // C#6 crystalline top sparkle
            ChimeDef(587.33, 2.94, 0.062, -0.05, 2.1)   // D5 serene resolution bell
        )

        // Cascaded 2-pole warm low-pass filter state (stereo)
        private var lpL1 = 0.0
        private var lpL2 = 0.0
        private var lpR1 = 0.0
        private var lpR2 = 0.0

        // Stereo Schroeder/comb hall reverb: 3 prime-length damped combs + 1 short allpass diffuser per channel
        private val combsL = arrayOf(
            DampedComb(1559, 0.75, 0.44),
            DampedComb(2069, 0.77, 0.46),
            DampedComb(2617, 0.79, 0.48)
        )
        private val combsR = arrayOf(
            DampedComb(1621, 0.75, 0.44),
            DampedComb(2131, 0.77, 0.46),
            DampedComb(2689, 0.79, 0.48)
        )
        private val allpassL = AllPass(347, 0.50)
        private val allpassR = AllPass(379, 0.50)

        init {
            val panPositions = doubleArrayOf(-0.68, -0.34, 0.0, 0.34, 0.68)
            for (v in 0 until 5) {
                val angle = (panPositions[v] * 0.5 + 0.5) * (PI * 0.5)
                voicePanL[v] = cos(angle)
                voicePanR[v] = sin(angle)
            }
            for (s in stringDefs.indices) {
                for (v in 0 until 5) {
                    // Deterministic pseudo-random starting phase offset so unison swells naturally without phase spike.
                    stringPhases[s * 5 + v] = ((s * 7 + v * 13) % 19) / 19.0
                    stringVibratoBias[s * 5 + v] = ((s * 3 + v * 5) % 11) / 11.0 * 2.0 * PI
                }
            }
        }

        fun step(sampleIdx: Int) {
            val t = sampleIdx * dt

            // 1. Sub-cello pedal warmth (D2 fundamental + whisper of D3)
            celloPhase1 += 73.416 * dt
            celloPhase2 += 146.832 * dt
            if (celloPhase1 >= 1.0) celloPhase1 -= 1.0
            if (celloPhase2 >= 1.0) celloPhase2 -= 1.0
            val celloEnv = smoothRamp(t, 0.90, 2.15) * expAfter(t, 2.95, 0.65)
            val cello = (sin(TWO_PI * celloPhase1) * 0.80 + sin(TWO_PI * celloPhase2) * 0.20) * celloEnv * 0.145

            var dryL = cello * 0.72
            var dryR = cello * 0.72

            // 2. 5-voice bowed string ensemble with delayed 5.2 Hz vibrato
            val vibEnv = smoothRamp(t, 0.35, 1.35)
            for (s in stringDefs.indices) {
                val def = stringDefs[s]
                if (t < def.startSec) continue
                val env = smoothRamp(t, def.startSec, def.peakSec) * expAfter(t, def.fadeStartSec, def.fadeTauSec)
                if (env < 1e-5) continue

                val biasL = sqrt(((1.0 - def.stereoBias) * 0.5).coerceIn(0.15, 0.85))
                val biasR = sqrt(((1.0 + def.stereoBias) * 0.5).coerceIn(0.15, 0.85))
                val scale = (def.gain * env) / 5.0

                for (v in 0 until 5) {
                    val idx = s * 5 + v
                    val vibLfo = sin(TWO_PI * (5.2 + v * 0.09) * t + stringVibratoBias[idx])
                    val vibFactor = 1.0 + 0.0028 * vibEnv * vibLfo
                    val freq = def.freqHz * detuneRatios[v] * vibFactor

                    var p = stringPhases[idx] + freq * dt
                    if (p >= 1.0) p -= 1.0
                    stringPhases[idx] = p

                    val theta = TWO_PI * p
                    // Warm band-limited bowed harmonic spectrum via Chebyshev recurrence (1 sin + 1 cos)
                    val s1 = sin(theta)
                    val c1 = cos(theta)
                    val s2 = 2.0 * s1 * c1
                    val c2 = c1 * c1 - s1 * s1
                    val s3 = s2 * c1 + c2 * s1
                    val c3 = c2 * c1 - s2 * s1
                    val s4 = s3 * c1 + c3 * s1
                    val sample = if (def.isWarmPad) {
                        val s5 = s4 * c1 + (c3 * c1 - s3 * s1) * s1
                        s1 * 0.62 + s2 * 0.23 + s3 * 0.10 + s4 * 0.035 + s5 * 0.015
                    } else {
                        s1 * 0.66 + s2 * 0.20 + s3 * 0.09 + s4 * 0.03
                    }

                    val w = sample * scale
                    dryL += w * (voicePanL[v] * 0.55 + biasL * 0.45)
                    dryR += w * (voicePanR[v] * 0.55 + biasR * 0.45)
                }
            }

            // 3. Sweeping warm dual-pole low-pass filter (320 Hz -> 2400 Hz -> ~1100 Hz)
            val cutoffHz = when {
                t < 2.25 -> {
                    val u = (t / 2.25).coerceIn(0.0, 1.0)
                    val eased = u * u * (3.0 - 2.0 * u)
                    320.0 + (2400.0 - 320.0) * eased
                }
                else -> {
                    val u = ((t - 2.25) / 2.55).coerceIn(0.0, 1.0)
                    2400.0 - (2400.0 - 1080.0) * (u * (2.0 - u))
                }
            }
            val alpha = (1.0 - exp(-TWO_PI * cutoffHz * dt)).coerceIn(0.01, 0.85)
            lpL1 += alpha * (dryL - lpL1)
            lpL2 += alpha * (lpL1 - lpL2)
            lpR1 += alpha * (dryR - lpR1)
            lpR2 += alpha * (lpR1 - lpR2)

            var outDryL = lpL2
            var outDryR = lpR2

            // 4. Delicate harp/celesta harmonic overtone arpeggio (bypasses low cutoff so sparkle breathes!)
            var chimeL = 0.0
            var chimeR = 0.0
            for (note in chimeNotes) {
                if (t < note.startSec) continue
                val nt = t - note.startSec
                if (nt > 2.6) continue
                val attack = if (nt < 0.008) 0.5 * (1.0 - cos(PI * (nt / 0.008))) else 1.0
                val env1 = attack * exp(-nt * note.decayRate)
                val env2 = attack * exp(-nt * (note.decayRate * 1.65))
                val env3 = attack * exp(-nt * (note.decayRate * 2.55))
                val env4 = attack * exp(-nt * (note.decayRate * 3.80))
                val w = TWO_PI * note.freqHz * nt
                val bell = sin(w) * 0.62 * env1 +
                    sin(w * 2.0) * 0.22 * env2 +
                    sin(w * 3.0) * 0.11 * env3 +
                    sin(w * 4.01) * 0.05 * env4
                val amp = bell * note.gain
                val panAng = (note.pan * 0.5 + 0.5) * (PI * 0.5)
                chimeL += amp * cos(panAng)
                chimeR += amp * sin(panAng)
            }

            outDryL += chimeL
            outDryR += chimeR

            // 5. Lush stereo Schroeder/comb hall reverb tail (mild cross-feed for spacious concert-hall image)
            val sendL = outDryL * 0.58 + outDryR * 0.18 + chimeL * 0.24
            val sendR = outDryR * 0.58 + outDryL * 0.18 + chimeR * 0.24

            var combSumL = 0.0
            var combSumR = 0.0
            for (k in combsL.indices) {
                combSumL += combsL[k].process(sendL)
                combSumR += combsR[k].process(sendR)
            }
            val wetL = allpassL.process(combSumL / combsL.size)
            val wetR = allpassR.process(combSumR / combsR.size)

            val rawL = outDryL * 0.62 + wetL * 0.52
            val rawR = outDryR * 0.62 + wetR * 0.52

            // 6. Global cosine attack (60 ms) + graceful final exponential/cosine silence taper (last 380 ms)
            val masterAttack = if (sampleIdx < ATTACK_FRAMES) {
                0.5 * (1.0 - cos(PI * (sampleIdx.toDouble() / ATTACK_FRAMES)))
            } else 1.0

            val masterRelease = when {
                sampleIdx >= TOTAL_FRAMES - 1 -> 0.0
                sampleIdx > TOTAL_FRAMES - FINAL_TAPER_FRAMES -> {
                    val u = (sampleIdx - (TOTAL_FRAMES - FINAL_TAPER_FRAMES)).toDouble() / FINAL_TAPER_FRAMES
                    0.5 * (1.0 + cos(PI * u))
                }
                else -> 1.0
            }

            val envMaster = masterAttack * masterRelease
            // Soft tanh knee limiter strictly capped at ~0.34 peak (warm, soothing phone-speaker presence)
            sampleL = PEAK_CEILING * tanh((rawL * MASTER_DRIVE * envMaster) / SOFT_KNEE)
            sampleR = PEAK_CEILING * tanh((rawR * MASTER_DRIVE * envMaster) / SOFT_KNEE)
        }

        private fun smoothRamp(t: Double, startSec: Double, endSec: Double): Double {
            if (t <= startSec) return 0.0
            if (t >= endSec) return 1.0
            val p = (t - startSec) / (endSec - startSec)
            return 0.5 * (1.0 - cos(PI * p))
        }

        private fun expAfter(t: Double, startSec: Double, tauSec: Double): Double {
            if (t <= startSec) return 1.0
            return exp(-(t - startSec) / tauSec)
        }
    }

    private data class StringVoiceDef(
        val freqHz: Double,
        val startSec: Double,
        val peakSec: Double,
        val fadeStartSec: Double,
        val fadeTauSec: Double,
        val gain: Double,
        val isWarmPad: Boolean,
        val stereoBias: Double
    )

    private data class ChimeDef(
        val freqHz: Double,
        val startSec: Double,
        val gain: Double,
        val pan: Double,
        val decayRate: Double
    )

    private class DampedComb(length: Int, private val feedback: Double, private val damp: Double) {
        private val buf = DoubleArray(length)
        private var idx = 0
        private var filterStore = 0.0

        fun process(input: Double): Double {
            val out = buf[idx]
            filterStore = out * (1.0 - damp) + filterStore * damp
            buf[idx] = input + filterStore * feedback
            idx++
            if (idx >= buf.size) idx = 0
            return out
        }
    }

    private class AllPass(length: Int, private val coeff: Double) {
        private val buf = DoubleArray(length)
        private var idx = 0

        fun process(input: Double): Double {
            val bufOut = buf[idx]
            val out = -coeff * input + bufOut
            buf[idx] = input + bufOut * coeff
            idx++
            if (idx >= buf.size) idx = 0
            return out
        }
    }

    companion object {
        private const val SAMPLE_RATE = 44100
        private const val STEREO_FRAME_BYTES = 4 // 2 channels * 16-bit PCM
        private const val TOTAL_DURATION_SEC = 4.80
        private const val TOTAL_FRAMES = (SAMPLE_RATE * TOTAL_DURATION_SEC).toInt()
        private const val CHUNK_FRAMES = 1024 // ~23.2 ms chunks for low-latency fade & envelope sync
        private const val ATTACK_FRAMES = (SAMPLE_RATE * 0.060).toInt()
        private const val FINAL_TAPER_FRAMES = (SAMPLE_RATE * 0.380).toInt()
        private const val FADE_OUT_FRAMES = (SAMPLE_RATE * 0.250).toInt()
        private const val PEAK_CEILING = 0.34
        private const val SOFT_KNEE = 0.30
        private const val MASTER_DRIVE = 1.65
        private const val TWO_PI = 2.0 * PI
    }
}

val LocalStartupOrchestra = staticCompositionLocalOf<StartupOrchestra?> { null }

@Composable
fun rememberStartupOrchestra(): StartupOrchestra {
    val orchestra = remember { StartupOrchestra() }
    DisposableEffect(orchestra) {
        onDispose { orchestra.release() }
    }
    return orchestra
}
