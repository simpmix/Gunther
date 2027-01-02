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
 * Pure-Kotlin 44.1 kHz stereo 16-bit PCM concert-hall symphony orchestra boot theme synthesizer.
 *
 * Original ~8.2 s five-section symphonic opening (zero external audio assets):
 * 1. Double Bass & Cello section (D2 / A2 / D3 / F#3) with bowed sawtooth harmonics, filtered
 *    bow-rosin attack noise, and dual wooden body-resonance formants (165 Hz / 310 Hz).
 * 2. Viola & Violin choir (10 stereo desks across the hall stage) swelling from an intimate
 *    tuning fifth (0.05 s) into a radiant D Lydian / Maj9 fanfare chord (3.8 s) and serene
 *    D add9 resolution (5.6 s - 8.2 s), with per-desk vibrato (4.7 - 5.8 Hz) and violin
 *    body formant EQ (290 / 540 / 2250 Hz).
 * 3. French Horn choir (D3 / A3 / D4 / F#4) rising at 1.75 s with dynamic brass waveshaping
 *    (bell brightens organically with crescendo) and warm 1350 Hz roll-off.
 * 4. Timpani roll crescendo (D2 kettle with authentic mallet pitch-drop) building to a deep
 *    felt-mallet orchestral downbeat impact at 4.05 s.
 * 5. 11-note D Lydian Concert Harp glissando (2.70 s - 4.02 s) crowned by crystalline Celesta
 *    harmonic bells (4.10 s - 6.80 s).
 *
 * Acoustic chain: asymmetric stereo early reflections (17 / 29 / 43 / 61 ms) -> 4 damped prime
 * comb filters + 2 cascaded allpass diffusers per channel -> speaker-safe 55 Hz HPF -> soft tape
 * limiter calibrated at 0.52 peak amplitude for rich, distortion-free phone-speaker presence.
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
        }, "gunther-symphony-$myGen").apply {
            isDaemon = true
            priority = Thread.NORM_PRIORITY + 1
        }
        synchronized(lock) {
            if (released || sessionGen.get() != myGen) return
            renderThread = thread
        }
        thread.start()
    }

    /** Smooth 250 ms cosine fade-out so the concert hall melts naturally on skip/launch. */
    fun fadeOutAndStop() {
        val currentGen = sessionGen.get()
        if (currentGen == 0) return
        fadeOutGen = currentGen
        fadeOutRequested = true
    }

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

            if (track.state != AudioTrack.STATE_INITIALIZED) return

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

            val engine = SymphonyEngine()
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
                    engine.step(frameIndex + i)
                    var outL = engine.sampleL
                    var outR = engine.sampleR

                    if (fadeCursor >= 0) {
                        val gain = if (fadeCursor >= FADE_OUT_FRAMES) {
                            0.0
                        } else {
                            0.5 * (1.0 + cos(PI * fadeCursor.toDouble() / FADE_OUT_FRAMES))
                        }
                        outL *= gain
                        outR *= gain
                        fadeCursor++
                    }

                    val mag = maxOf(kotlin.math.abs(outL), kotlin.math.abs(outR)).toFloat()
                    if (mag > peakEnv) peakEnv = mag

                    pcm[i * 2] = (outL.coerceIn(-PEAK_CEILING, PEAK_CEILING) * 32767.0).toInt().toShort()
                    pcm[i * 2 + 1] = (outR.coerceIn(-PEAK_CEILING, PEAK_CEILING) * 32767.0).toInt().toShort()
                }

                val written = track.write(pcm, 0, framesThisChunk * 2, AudioTrack.WRITE_BLOCKING)
                if (written < 0) break

                frameIndex += framesThisChunk
                if (sessionGen.get() == myGen && !released) {
                    _progress.value = (frameIndex.toFloat() / TOTAL_FRAMES).coerceIn(0f, 1f)
                    _envelope.value = (peakEnv / PEAK_CEILING.toFloat()).coerceIn(0f, 1f)
                }

                if (fadeCursor >= FADE_OUT_FRAMES) break
            }

            if (sessionGen.get() == myGen && !released && fadeCursor < 0) {
                try {
                    track.stop()
                } catch (_: Exception) {
                }
            }
        } catch (_: Throwable) {
            // Gracefully ignore missing/busy audio devices.
        } finally {
            synchronized(lock) {
                if (activeTrack === track) activeTrack = null
                if (renderThread === Thread.currentThread()) renderThread = null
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
     * Five-section concert-hall symphony DSP engine (allocation-free per sample).
     */
    private class SymphonyEngine {
        private val dt = 1.0 / SAMPLE_RATE
        var sampleL = 0.0
            private set
        var sampleR = 0.0
            private set

        // Fast deterministic PRNG for bow-rosin friction noise (zero allocations)
        private var rngState = 0x5EEDCAFE

        // Section 1: Double Bass & Cello desk voices
        private val bassDefs = arrayOf(
            StringDef(73.42, 0.05, 1.45, 5.10, 1.15, 0.25, -0.35, 2),   // D2 double bass pedal
            StringDef(110.00, 0.28, 1.80, 5.20, 1.10, 0.19, 0.30, 2),   // A2 fifth foundation
            StringDef(146.83, 0.90, 2.35, 5.35, 1.05, 0.22, -0.22, 3),  // D3 cello singing core
            StringDef(185.00, 3.60, 4.30, 5.45, 1.05, 0.15, 0.26, 3)    // F#3 warm cello third
        )
        private val bassPhases = DoubleArray(bassDefs.size * 3)
        private val bassVibBias = DoubleArray(bassDefs.size * 3)
        private val bassBody1L = BiquadBP(165.0, 2.2)
        private val bassBody2L = BiquadBP(310.0, 1.8)
        private val bassBody1R = BiquadBP(165.0, 2.2)
        private val bassBody2R = BiquadBP(310.0, 1.8)

        // Section 2: Viola & Violin choir (10 stereo desks spanning tuning fifth -> Lydian bloom -> D add9)
        private val violinDefs = arrayOf(
            // Opening tuning veil
            StringDef(220.00, 0.08, 1.55, 3.90, 0.85, 0.105, -0.46, 2), // A3 viola
            StringDef(293.66, 0.22, 1.75, 4.90, 1.00, 0.115, 0.42, 2),  // D4 viola
            // Rising thematic swell
            StringDef(329.63, 1.15, 2.70, 5.00, 0.95, 0.095, -0.58, 2), // E4 suspended 9th
            StringDef(369.99, 1.65, 3.40, 5.55, 1.05, 0.120, 0.56, 2),  // F#4 major 3rd warmth
            StringDef(415.30, 2.40, 3.65, 4.45, 0.72, 0.052, -0.30, 2), // G#4 Lydian shimmer
            // Heroic downbeat fanfare chord (D Lydian / Maj9 peaking at ~4.1 s)
            StringDef(440.00, 2.05, 3.95, 5.65, 1.05, 0.125, -0.68, 2), // A4 violin II
            StringDef(554.37, 3.05, 4.18, 5.15, 0.85, 0.092, 0.64, 2),  // C#5 Maj7 lift
            StringDef(587.33, 3.55, 4.30, 5.80, 1.10, 0.140, -0.18, 2), // D5 violin I crown
            StringDef(659.25, 3.72, 4.42, 5.95, 1.05, 0.100, 0.72, 2),  // E5 airy add9 resolution
            StringDef(739.99, 3.85, 4.50, 5.40, 0.95, 0.072, -0.50, 2)  // F#5 luminous top desk
        )
        private val violinPhases = DoubleArray(violinDefs.size * 3)
        private val violinVibBias = DoubleArray(violinDefs.size * 3)
        private val violinVibRate = DoubleArray(violinDefs.size * 3)
        private val deskDetune = doubleArrayOf(
            2.0.pow(-8.6 / 1200.0),
            1.0,
            2.0.pow(7.9 / 1200.0)
        )
        private var violinLpL = 0.0
        private var violinLpR = 0.0
        private val vBody1L = BiquadBP(290.0, 1.6)
        private val vBody2L = BiquadBP(540.0, 1.5)
        private val vBody3L = BiquadBP(2250.0, 2.0)
        private val vBody1R = BiquadBP(290.0, 1.6)
        private val vBody2R = BiquadBP(540.0, 1.5)
        private val vBody3R = BiquadBP(2250.0, 2.0)

        // Bow-rosin filtered noise breath
        private var rosinLp = 0.0
        private var rosinHp = 0.0

        // Section 3: French Horn Choir (brass waveshaping)
        private val hornDefs = arrayOf(
            HornDef(146.83, 1.85, 3.85, 5.20, 0.95, 0.145, -0.42), // D3 Horn 4
            HornDef(220.00, 2.15, 3.98, 5.30, 0.92, 0.130, 0.36),  // A3 Horn 3
            HornDef(293.66, 2.85, 4.10, 5.35, 0.88, 0.140, -0.18), // D4 Horn 2
            HornDef(369.99, 3.45, 4.22, 5.45, 0.85, 0.105, 0.48)   // F#4 Horn 1 heroic lead
        )
        private val hornPhases = DoubleArray(hornDefs.size)
        private var hornLpL = 0.0
        private var hornLpR = 0.0

        // Section 4: Timpani roll crescendo -> resonant downbeat boom at 4.05 s
        private val timpaniHits = arrayOf(
            // (timeSec, freqHz, amp, decayRate, pan)
            TimpaniHit(1.25, 73.42, 0.055, 5.8, -0.25),
            TimpaniHit(1.62, 73.42, 0.068, 5.6, -0.25),
            TimpaniHit(1.94, 73.42, 0.082, 5.4, -0.22),
            TimpaniHit(2.22, 73.42, 0.095, 5.2, -0.22),
            TimpaniHit(2.47, 73.42, 0.112, 5.0, -0.20),
            TimpaniHit(2.69, 110.00, 0.108, 4.6, 0.22), // A2 accent kettle
            TimpaniHit(2.89, 73.42, 0.130, 4.9, -0.20),
            TimpaniHit(3.07, 73.42, 0.148, 4.8, -0.18),
            TimpaniHit(3.23, 73.42, 0.165, 4.7, -0.18),
            TimpaniHit(3.37, 73.42, 0.185, 4.6, -0.16),
            TimpaniHit(3.50, 73.42, 0.205, 4.5, -0.16),
            TimpaniHit(3.62, 73.42, 0.225, 4.4, -0.15),
            TimpaniHit(3.73, 73.42, 0.245, 4.3, -0.15),
            TimpaniHit(3.83, 73.42, 0.268, 4.2, -0.14),
            TimpaniHit(3.92, 73.42, 0.290, 4.1, -0.14),
            TimpaniHit(4.05, 73.42, 0.440, 1.55, -0.10) // Grand orchestral downbeat stroke!
        )

        // Section 5: 11-note D Lydian Concert Harp Glissando + Celesta Sparkle
        private val harpNotes = arrayOf(
            PluckDef(293.66, 2.70, 0.115, -0.52, 2.1, false), // D4
            PluckDef(329.63, 2.83, 0.110, -0.42, 2.2, false), // E4
            PluckDef(369.99, 2.96, 0.108, -0.32, 2.3, false), // F#4
            PluckDef(415.30, 3.09, 0.095, -0.22, 2.4, false), // G#4 (Lydian sparkle)
            PluckDef(440.00, 3.22, 0.110, -0.12, 2.4, false), // A4
            PluckDef(493.88, 3.35, 0.104, -0.02, 2.5, false), // B4
            PluckDef(554.37, 3.48, 0.104, 0.10, 2.6, false),  // C#5
            PluckDef(587.33, 3.61, 0.112, 0.22, 2.6, false),  // D5
            PluckDef(659.25, 3.74, 0.106, 0.34, 2.7, false),  // E5
            PluckDef(739.99, 3.88, 0.108, 0.46, 2.8, false),  // F#5
            PluckDef(880.00, 4.02, 0.118, 0.56, 2.2, false),  // A5 glissando summit
            // Crystalline Celesta bells answering after the downbeat
            PluckDef(1174.66, 4.12, 0.072, -0.34, 1.9, true), // D6
            PluckDef(880.00, 4.55, 0.068, 0.32, 2.0, true),   // A5
            PluckDef(1479.98, 5.02, 0.052, -0.22, 2.1, true), // F#6 shimmer
            PluckDef(1318.51, 5.55, 0.050, 0.38, 2.2, true),  // E6
            PluckDef(587.33, 6.08, 0.068, 0.00, 1.55, true)   // D5 final resolution bell
        )

        // Asymmetric stereo concert-hall early reflections (17 / 29 / 43 / 61 ms)
        private val erBufL = DoubleArray((SAMPLE_RATE * 0.070).toInt())
        private val erBufR = DoubleArray((SAMPLE_RATE * 0.070).toInt())
        private var erIdx = 0
        private val tap17 = (SAMPLE_RATE * 0.017).toInt()
        private val tap29 = (SAMPLE_RATE * 0.029).toInt()
        private val tap43 = (SAMPLE_RATE * 0.043).toInt()
        private val tap61 = (SAMPLE_RATE * 0.061).toInt()

        // Concert hall Schroeder reverb: 4 prime-length damped combs + 2 cascaded allpass per channel
        private val combsL = arrayOf(
            DampedComb(1559, 0.80, 0.42),
            DampedComb(2069, 0.82, 0.45),
            DampedComb(2617, 0.84, 0.48),
            DampedComb(3191, 0.81, 0.50)
        )
        private val combsR = arrayOf(
            DampedComb(1621, 0.80, 0.42),
            DampedComb(2131, 0.82, 0.45),
            DampedComb(2689, 0.84, 0.48),
            DampedComb(3257, 0.81, 0.50)
        )
        private val ap1L = AllPass(347, 0.52)
        private val ap2L = AllPass(113, 0.48)
        private val ap1R = AllPass(379, 0.52)
        private val ap2R = AllPass(131, 0.48)

        // Speaker-safe 55 Hz 1-pole high-pass filter (prevents rattle on tiny mobile speakers)
        private val hpfCoeff = exp(-TWO_PI * 55.0 / SAMPLE_RATE)
        private var hpfPrevInL = 0.0
        private var hpfPrevOutL = 0.0
        private var hpfPrevInR = 0.0
        private var hpfPrevOutR = 0.0

        init {
            for (d in bassDefs.indices) {
                for (v in 0 until 3) {
                    bassPhases[d * 3 + v] = ((d * 5 + v * 11) % 17) / 17.0
                    bassVibBias[d * 3 + v] = ((d * 7 + v * 3) % 13) / 13.0 * TWO_PI
                }
            }
            for (d in violinDefs.indices) {
                for (v in 0 until 3) {
                    val idx = d * 3 + v
                    violinPhases[idx] = ((d * 9 + v * 13) % 23) / 23.0
                    violinVibBias[idx] = ((d * 5 + v * 7) % 19) / 19.0 * TWO_PI
                    violinVibRate[idx] = 4.7 + ((d * 3 + v * 11) % 12) * 0.10 // 4.7 - 5.8 Hz
                }
            }
        }

        private fun nextNoise(): Double {
            var x = rngState
            x = x xor (x shl 13)
            x = x xor (x ushr 17)
            x = x xor (x shl 5)
            rngState = x
            return (x.toDouble() / Int.MAX_VALUE.toDouble()).coerceIn(-1.0, 1.0)
        }

        fun step(sampleIdx: Int) {
            val t = sampleIdx * dt

            // Soft bow-rosin band-passed friction breath (peaking gently on string entrances)
            val white = nextNoise()
            rosinLp += 0.24 * (white - rosinLp)
            rosinHp += 0.10 * (rosinLp - rosinHp)
            val rosinNoise = rosinLp - rosinHp

            // 1. Double Bass & Cello Section
            var bassL = 0.0
            var bassR = 0.0
            val bassVibEnv = smoothRamp(t, 0.55, 1.90)
            for (d in bassDefs.indices) {
                val def = bassDefs[d]
                if (t < def.startSec) continue
                val env = smoothRamp(t, def.startSec, def.peakSec) * expAfter(t, def.fadeStartSec, def.fadeTauSec)
                if (env < 1e-5) continue
                val atkAge = t - def.startSec
                val rosinAtk = if (atkAge < 0.28) sin(PI * (atkAge / 0.28)) * 0.055 else 0.0
                val panAng = (def.pan * 0.5 + 0.5) * (PI * 0.5)
                val pL = cos(panAng)
                val pR = sin(panAng)
                val gain = (def.gain * env) / 3.0
                for (v in 0 until 3) {
                    val idx = d * 3 + v
                    val vib = 1.0 + 0.0022 * bassVibEnv * sin(TWO_PI * (4.6 + v * 0.14) * t + bassVibBias[idx])
                    var p = bassPhases[idx] + def.freqHz * deskDetune[v] * vib * dt
                    if (p >= 1.0) p -= 1.0
                    bassPhases[idx] = p
                    val w = bowedWave(TWO_PI * p, 6) + rosinNoise * rosinAtk
                    bassL += w * gain * pL
                    bassR += w * gain * pR
                }
            }
            // Dual wooden cello/bass body resonance formants (165 Hz + 310 Hz)
            val bassResL = bassL * 0.62 + bassBody1L.process(bassL) * 0.42 + bassBody2L.process(bassL) * 0.28
            val bassResR = bassR * 0.62 + bassBody1R.process(bassR) * 0.42 + bassBody2R.process(bassR) * 0.28

            // 2. Viola & Violin Choir (10 stereo desks)
            var vRawL = 0.0
            var vRawR = 0.0
            val vVibEnv = smoothRamp(t, 0.45, 1.75)
            for (d in violinDefs.indices) {
                val def = violinDefs[d]
                if (t < def.startSec) continue
                val env = smoothRamp(t, def.startSec, def.peakSec) * expAfter(t, def.fadeStartSec, def.fadeTauSec)
                if (env < 1e-5) continue
                val atkAge = t - def.startSec
                val rosinAtk = if (atkAge < 0.24) sin(PI * (atkAge / 0.24)) * 0.065 else 0.0
                val panAng = (def.pan * 0.5 + 0.5) * (PI * 0.5)
                val pL = cos(panAng)
                val pR = sin(panAng)
                val gain = (def.gain * env) / 3.0
                for (v in 0 until 3) {
                    val idx = d * 3 + v
                    val vib = 1.0 + 0.0034 * vVibEnv * sin(TWO_PI * violinVibRate[idx] * t + violinVibBias[idx])
                    var p = violinPhases[idx] + def.freqHz * deskDetune[v] * vib * dt
                    if (p >= 1.0) p -= 1.0
                    violinPhases[idx] = p
                    val w = bowedWave(TWO_PI * p, 5) + rosinNoise * rosinAtk
                    vRawL += w * gain * pL
                    vRawR += w * gain * pR
                }
            }
            // Expressive bow-pressure low-pass sweep + wooden violin body formant EQ (290 / 540 / 2250 Hz)
            val vCut = when {
                t < 4.15 -> 720.0 + 2580.0 * smoothRamp(t, 0.10, 4.15)
                else -> 3300.0 - 1750.0 * smoothRamp(t, 4.15, 7.60)
            }
            val vAlpha = (1.0 - exp(-TWO_PI * vCut * dt)).coerceIn(0.02, 0.85)
            violinLpL += vAlpha * (vRawL - violinLpL)
            violinLpR += vAlpha * (vRawR - violinLpR)
            val vOutL = violinLpL * 0.58 + vBody1L.process(violinLpL) * 0.28 +
                vBody2L.process(violinLpL) * 0.24 + vBody3L.process(violinLpL) * 0.16
            val vOutR = violinLpR * 0.58 + vBody1R.process(violinLpR) * 0.28 +
                vBody2R.process(violinLpR) * 0.24 + vBody3R.process(violinLpR) * 0.16

            // 3. French Horn Choir (velocity-controlled warm brass waveshaping)
            var hRawL = 0.0
            var hRawR = 0.0
            for (h in hornDefs.indices) {
                val def = hornDefs[h]
                if (t < def.startSec) continue
                val env = smoothRamp(t, def.startSec, def.peakSec) * expAfter(t, def.fadeStartSec, def.fadeTauSec)
                if (env < 1e-5) continue
                var p = hornPhases[h] + def.freqHz * dt
                if (p >= 1.0) p -= 1.0
                hornPhases[h] = p
                val th = TWO_PI * p
                // Brass bell opens brighter with dynamic swell via soft waveshaping
                val brassDrive = 0.85 + env * 2.15
                val brass = tanh(brassDrive * (sin(th) * 0.85 + sin(2.0 * th) * 0.22 + sin(3.0 * th) * 0.08))
                val amp = brass * def.gain * env
                val panAng = (def.pan * 0.5 + 0.5) * (PI * 0.5)
                hRawL += amp * cos(panAng)
                hRawR += amp * sin(panAng)
            }
            val hCut = 520.0 + 920.0 * smoothRamp(t, 1.85, 4.15)
            val hAlpha = (1.0 - exp(-TWO_PI * hCut * dt)).coerceIn(0.02, 0.72)
            hornLpL += hAlpha * (hRawL - hornLpL)
            hornLpR += hAlpha * (hRawR - hornLpR)

            // 4. Timpani Roll Crescendo -> Grand Downbeat Impact
            var timpL = 0.0
            var timpR = 0.0
            for (hit in timpaniHits) {
                if (t < hit.timeSec) continue
                val nt = t - hit.timeSec
                if (nt > 2.4) continue
                // Authentic kettle pitch drop (1.048x -> 1.000x over ~90 ms)
                val env = (if (nt < 0.006) nt / 0.006 else 1.0) * exp(-nt * hit.decayRate)
                val pitchEnv = 1.0 + 0.048 * exp(-nt * 18.0)
                val w = TWO_PI * hit.freqHz * pitchEnv * nt
                // Felt-mallet fundamental + membrane overtones (1.50x, 2.00x)
                val mallet = (sin(w) * 0.76 + sin(w * 1.50) * 0.16 * exp(-nt * 4.5) +
                    sin(w * 2.00) * 0.08 * exp(-nt * 7.0)) * env * hit.amp
                val panAng = (hit.pan * 0.5 + 0.5) * (PI * 0.5)
                timpL += mallet * cos(panAng)
                timpR += mallet * sin(panAng)
            }

            // 5. 11-Note Concert Harp Glissando + Crystalline Celesta Bells
            var harpL = 0.0
            var harpR = 0.0
            for (note in harpNotes) {
                if (t < note.startSec) continue
                val nt = t - note.startSec
                if (nt > 3.2) continue
                val atk = if (nt < 0.005) 0.5 * (1.0 - cos(PI * nt / 0.005)) else 1.0
                val w = TWO_PI * note.freqHz * nt
                val sig = if (note.isCelesta) {
                    sin(w) * 0.62 * exp(-nt * note.decay) +
                        sin(w * 2.0) * 0.22 * exp(-nt * note.decay * 1.5) +
                        sin(w * 3.0) * 0.10 * exp(-nt * note.decay * 2.4) +
                        sin(w * 4.02) * 0.06 * exp(-nt * note.decay * 3.4)
                } else {
                    // Concert harp plucked gut string warmth
                    sin(w) * 0.68 * exp(-nt * note.decay) +
                        sin(w * 2.0) * 0.21 * exp(-nt * note.decay * 1.8) +
                        sin(w * 3.0) * 0.08 * exp(-nt * note.decay * 2.9) +
                        sin(w * 4.0) * 0.03 * exp(-nt * note.decay * 4.2)
                }
                val amp = sig * atk * note.gain
                val panAng = (note.pan * 0.5 + 0.5) * (PI * 0.5)
                harpL += amp * cos(panAng)
                harpR += amp * sin(panAng)
            }

            val dryL = bassResL * 0.90 + vOutL * 0.95 + hornLpL * 0.78 + timpL * 0.92 + harpL
            val dryR = bassResR * 0.90 + vOutR * 0.95 + hornLpR * 0.78 + timpR * 0.92 + harpR

            // Concert-Hall Acoustics: asymmetric early reflections (17 / 29 / 43 / 61 ms)
            val erSize = erBufL.size
            erBufL[erIdx] = dryL
            erBufR[erIdx] = dryR
            val eL17 = erBufL[(erIdx - tap17 + erSize) % erSize]
            val eR29 = erBufR[(erIdx - tap29 + erSize) % erSize]
            val eL43 = erBufL[(erIdx - tap43 + erSize) % erSize]
            val eR61 = erBufR[(erIdx - tap61 + erSize) % erSize]
            val eR17 = erBufR[(erIdx - tap17 + erSize) % erSize]
            val eL29 = erBufL[(erIdx - tap29 + erSize) % erSize]
            val eR43 = erBufR[(erIdx - tap43 + erSize) % erSize]
            val eL61 = erBufL[(erIdx - tap61 + erSize) % erSize]
            erIdx++
            if (erIdx >= erSize) erIdx = 0

            val erL = eL17 * 0.24 + eR29 * 0.18 + eL43 * 0.14 + eR61 * 0.10
            val erR = eR17 * 0.24 + eL29 * 0.18 + eR43 * 0.14 + eL61 * 0.10

            // Late reverb: 4 prime damped combs + 2 cascaded allpass diffusers per channel
            val sendL = dryL * 0.52 + dryR * 0.16 + erL * 0.48 + harpL * 0.22
            val sendR = dryR * 0.52 + dryL * 0.16 + erR * 0.48 + harpR * 0.22
            var sumL = 0.0
            var sumR = 0.0
            for (k in combsL.indices) {
                sumL += combsL[k].process(sendL)
                sumR += combsR[k].process(sendR)
            }
            val wetL = ap2L.process(ap1L.process(sumL / combsL.size))
            val wetR = ap2R.process(ap1R.process(sumR / combsR.size))

            var mixL = dryL * 0.62 + erL * 0.36 + wetL * 0.54
            var mixR = dryR * 0.62 + erR * 0.36 + wetR * 0.54

            // Speaker-safe 55 Hz 1-pole high-pass filter
            val hpL = hpfCoeff * (hpfPrevOutL + mixL - hpfPrevInL)
            hpfPrevInL = mixL
            hpfPrevOutL = hpL
            mixL = hpL

            val hpR = hpfCoeff * (hpfPrevOutR + mixR - hpfPrevInR)
            hpfPrevInR = mixR
            hpfPrevOutR = hpR
            mixR = hpR

            // Global smooth cosine attack (55 ms) & graceful silence tail taper (last 650 ms)
            val mAtk = if (sampleIdx < ATTACK_FRAMES) {
                0.5 * (1.0 - cos(PI * sampleIdx.toDouble() / ATTACK_FRAMES))
            } else 1.0
            val mRel = when {
                sampleIdx >= TOTAL_FRAMES - 1 -> 0.0
                sampleIdx > TOTAL_FRAMES - FINAL_TAPER_FRAMES -> {
                    val u = (sampleIdx - (TOTAL_FRAMES - FINAL_TAPER_FRAMES)).toDouble() / FINAL_TAPER_FRAMES
                    0.5 * (1.0 + cos(PI * u))
                }
                else -> 1.0
            }
            val masterEnv = mAtk * mRel
            sampleL = PEAK_CEILING * tanh((mixL * MASTER_DRIVE * masterEnv) / SOFT_KNEE)
            sampleR = PEAK_CEILING * tanh((mixR * MASTER_DRIVE * masterEnv) / SOFT_KNEE)
        }

        private fun bowedWave(theta: Double, harmonics: Int): Double {
            val s1 = sin(theta)
            val c1 = cos(theta)
            val s2 = 2.0 * s1 * c1
            val c2 = c1 * c1 - s1 * s1
            val s3 = s2 * c1 + c2 * s1
            val c3 = c2 * c1 - s2 * s1
            val s4 = s3 * c1 + c3 * s1
            val c4 = c3 * c1 - s3 * s1
            val s5 = s4 * c1 + c4 * s1
            return if (harmonics >= 6) {
                val c5 = c4 * c1 - s4 * s1
                val s6 = s5 * c1 + c5 * s1
                s1 * 0.44 - s2 * 0.23 + s3 * 0.14 - s4 * 0.09 + s5 * 0.06 - s6 * 0.04
            } else {
                s1 * 0.48 - s2 * 0.24 + s3 * 0.14 - s4 * 0.08 + s5 * 0.05
            }
        }

        private fun smoothRamp(t: Double, startSec: Double, endSec: Double): Double {
            if (t <= startSec) return 0.0
            if (t >= endSec) return 1.0
            return 0.5 * (1.0 - cos(PI * (t - startSec) / (endSec - startSec)))
        }

        private fun expAfter(t: Double, startSec: Double, tauSec: Double): Double {
            if (t <= startSec) return 1.0
            return exp(-(t - startSec) / tauSec)
        }
    }

    private data class StringDef(
        val freqHz: Double,
        val startSec: Double,
        val peakSec: Double,
        val fadeStartSec: Double,
        val fadeTauSec: Double,
        val gain: Double,
        val pan: Double,
        val desks: Int
    )

    private data class HornDef(
        val freqHz: Double,
        val startSec: Double,
        val peakSec: Double,
        val fadeStartSec: Double,
        val fadeTauSec: Double,
        val gain: Double,
        val pan: Double
    )

    private data class TimpaniHit(
        val timeSec: Double,
        val freqHz: Double,
        val amp: Double,
        val decayRate: Double,
        val pan: Double
    )

    private data class PluckDef(
        val freqHz: Double,
        val startSec: Double,
        val gain: Double,
        val pan: Double,
        val decay: Double,
        val isCelesta: Boolean
    )

    /** Lightweight constant-skirt bandpass resonator (for wooden cello & violin body formants). */
    private class BiquadBP(freqHz: Double, q: Double) {
        private val b0: Double
        private val b2: Double
        private val a1: Double
        private val a2: Double
        private var x1 = 0.0
        private var x2 = 0.0
        private var y1 = 0.0
        private var y2 = 0.0

        init {
            val w0 = TWO_PI * freqHz / SAMPLE_RATE
            val alpha = sin(w0) / (2.0 * q)
            val a0 = 1.0 + alpha
            b0 = alpha / a0
            b2 = -alpha / a0
            a1 = (-2.0 * cos(w0)) / a0
            a2 = (1.0 - alpha) / a0
        }

        fun process(x: Double): Double {
            val y = b0 * x + b2 * x2 - a1 * y1 - a2 * y2
            x2 = x1
            x1 = x
            y2 = y1
            y1 = y
            return y
        }
    }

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
        private const val STEREO_FRAME_BYTES = 4
        private const val TOTAL_DURATION_SEC = 8.20
        private const val TOTAL_FRAMES = (SAMPLE_RATE * TOTAL_DURATION_SEC).toInt()
        private const val CHUNK_FRAMES = 1024
        private const val ATTACK_FRAMES = (SAMPLE_RATE * 0.055).toInt()
        private const val FINAL_TAPER_FRAMES = (SAMPLE_RATE * 0.650).toInt()
        private const val FADE_OUT_FRAMES = (SAMPLE_RATE * 0.250).toInt()
        private const val PEAK_CEILING = 0.52
        private const val SOFT_KNEE = 0.44
        private const val MASTER_DRIVE = 1.48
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
