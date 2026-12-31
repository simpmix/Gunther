package com.gunther.ps4emu.ui.audio

import android.content.Context
import android.media.AudioAttributes
import android.media.AudioManager
import android.media.SoundPool
import androidx.compose.runtime.Composable
import androidx.compose.runtime.DisposableEffect
import androidx.compose.runtime.LaunchedEffect
import androidx.compose.runtime.remember
import androidx.compose.runtime.staticCompositionLocalOf
import androidx.compose.ui.platform.LocalContext
import java.io.File
import java.io.FileOutputStream
import java.nio.ByteBuffer
import java.nio.ByteOrder
import java.util.concurrent.ConcurrentHashMap
import java.util.concurrent.Executors
import kotlin.math.PI
import kotlin.math.exp
import kotlin.math.sin

/**
 * Tactile, subtle UI sound effects synthesized procedurally at 44.1 kHz (zero external assets).
 * Sounds are intentionally quiet and warm so they enhance responsiveness without ever feeling loud.
 */
enum class SfxType(val fileName: String, val gain: Float) {
    TAP("tap.wav", 0.55f),
    TAB("tab.wav", 0.60f),
    TOGGLE_ON("toggle_on.wav", 0.60f),
    TOGGLE_OFF("toggle_off.wav", 0.55f),
    CONFIRM("confirm.wav", 0.65f),
    BACK("back.wav", 0.55f),
    THEME("theme.wav", 0.70f),
    ERROR("error.wav", 0.65f)
}

class UiSfx(context: Context) {
    private val appContext = context.applicationContext
    private val audioManager = appContext.getSystemService(Context.AUDIO_SERVICE) as? AudioManager
    private val soundIds = ConcurrentHashMap<SfxType, Int>()
    private val loadedIds = ConcurrentHashMap.newKeySet<Int>()
    private val executor = Executors.newSingleThreadExecutor { r ->
        Thread(r, "gunther-ui-sfx").apply { isDaemon = true }
    }

    @Volatile
    var enabled: Boolean = true

    @Volatile
    private var released: Boolean = false

    private val soundPool: SoundPool? = try {
        val attrs = AudioAttributes.Builder()
            .setUsage(AudioAttributes.USAGE_ASSISTANCE_SONIFICATION)
            .setContentType(AudioAttributes.CONTENT_TYPE_SONIFICATION)
            .build()
        SoundPool.Builder()
            .setMaxStreams(4)
            .setAudioAttributes(attrs)
            .build()
            .apply {
                setOnLoadCompleteListener { _, sampleId, status ->
                    if (status == 0) loadedIds.add(sampleId)
                }
            }
    } catch (_: Exception) {
        null
    }

    init {
        executor.execute {
            try {
                if (released || soundPool == null) return@execute
                val dir = File(appContext.cacheDir, SFX_DIR).apply { mkdirs() }
                for (type in SfxType.entries) {
                    if (released) return@execute
                    val wavFile = File(dir, type.fileName)
                    if (!wavFile.isFile || wavFile.length() < 128L) {
                        val pcm = synthesize(type)
                        writeWav(wavFile, pcm)
                    }
                    val id = soundPool.load(wavFile.absolutePath, 1)
                    if (id > 0) soundIds[type] = id
                }
            } catch (_: Exception) {
                // Fail silently on restricted audio environments.
            }
        }
    }

    fun play(type: SfxType, forceWhenEnabledCheck: Boolean = false) {
        if (released || soundPool == null) return
        if (!enabled && !forceWhenEnabledCheck) return
        // Honor device silent / vibrate modes gracefully.
        val ringer = try {
            audioManager?.ringerMode ?: AudioManager.RINGER_MODE_NORMAL
        } catch (_: Exception) {
            AudioManager.RINGER_MODE_NORMAL
        }
        if (ringer != AudioManager.RINGER_MODE_NORMAL) return

        val id = soundIds[type] ?: return
        if (!loadedIds.contains(id)) return
        try {
            soundPool.play(id, type.gain, type.gain, 1, 0, 1.0f)
        } catch (_: Exception) {
        }
    }

    fun release() {
        if (released) return
        released = true
        executor.shutdownNow()
        try {
            soundPool?.release()
        } catch (_: Exception) {
        }
        soundIds.clear()
        loadedIds.clear()
    }

    companion object {
        private const val SAMPLE_RATE = 44100
        private const val SFX_DIR = "sfx_v1"

        private fun synthesize(type: SfxType): ShortArray = when (type) {
            SfxType.TAP -> makeTap()
            SfxType.TAB -> makeTab()
            SfxType.TOGGLE_ON -> makeToggle(ascending = true)
            SfxType.TOGGLE_OFF -> makeToggle(ascending = false)
            SfxType.CONFIRM -> makeConfirm()
            SfxType.BACK -> makeBack()
            SfxType.THEME -> makeTheme()
            SfxType.ERROR -> makeError()
        }

        // Ultra-short warm filtered mechanical click (~16 ms)
        private fun makeTap(): ShortArray {
            val n = (SAMPLE_RATE * 0.016).toInt()
            val buf = DoubleArray(n)
            var lp = 0.0
            for (i in 0 until n) {
                val t = i.toDouble() / SAMPLE_RATE
                val env = raisedAttack(i, 48) * exp(-t * 240.0)
                val body = sin(2.0 * PI * (1280.0 - t * 38000.0).coerceAtLeast(320.0) * t)
                val click = sin(2.0 * PI * 3200.0 * t) * exp(-t * 950.0)
                val raw = (body * 0.72 + click * 0.28) * env * 0.20
                lp += 0.36 * (raw - lp)
                buf[i] = lp
            }
            return toPcm16(buf)
        }

        // Soft airy upward sweep tick (~42 ms)
        private fun makeTab(): ShortArray {
            val n = (SAMPLE_RATE * 0.042).toInt()
            val buf = DoubleArray(n)
            var phase = 0.0
            var lp = 0.0
            for (i in 0 until n) {
                val t = i.toDouble() / SAMPLE_RATE
                val p = i.toDouble() / n
                val freq = 340.0 + 460.0 * (p * (2.0 - p))
                phase += 2.0 * PI * freq / SAMPLE_RATE
                val env = raisedAttack(i, 120) * exp(-t * 68.0)
                val tone = sin(phase) + 0.16 * sin(phase * 2.0) * (1.0 - p)
                val raw = tone * env * 0.17
                lp += 0.30 * (raw - lp)
                buf[i] = lp
            }
            return toPcm16(buf)
        }

        // Crisp dual-micro-tick detent up/down (~32 ms)
        private fun makeToggle(ascending: Boolean): ShortArray {
            val n = (SAMPLE_RATE * 0.032).toInt()
            val buf = DoubleArray(n)
            val f1 = if (ascending) 560.0 else 820.0
            val f2 = if (ascending) 940.0 else 440.0
            val split = (SAMPLE_RATE * 0.013).toInt()
            for (i in 0 until n) {
                val t = i.toDouble() / SAMPLE_RATE
                val env1 = if (i < split) raisedAttack(i, 36) * exp(-t * 210.0) else 0.0
                val t2 = (i - split).toDouble() / SAMPLE_RATE
                val env2 = if (i >= split) raisedAttack(i - split, 36) * exp(-t2 * 185.0) else 0.0
                val s = sin(2.0 * PI * f1 * t) * env1 * 0.78 + sin(2.0 * PI * f2 * t2.coerceAtLeast(0.0)) * env2
                buf[i] = s * 0.18
            }
            return toPcm16(buf)
        }

        // Sleek muted 2-note harmonic chime (~96 ms)
        private fun makeConfirm(): ShortArray {
            val n = (SAMPLE_RATE * 0.096).toInt()
            val buf = DoubleArray(n)
            val delay2 = (SAMPLE_RATE * 0.032).toInt()
            var lp = 0.0
            for (i in 0 until n) {
                val t = i.toDouble() / SAMPLE_RATE
                val env1 = raisedAttack(i, 90) * exp(-t * 36.0)
                val n1 = (sin(2.0 * PI * 523.25 * t) + 0.18 * sin(2.0 * PI * 1046.5 * t)) * env1 * 0.65
                var n2 = 0.0
                if (i >= delay2) {
                    val t2 = (i - delay2).toDouble() / SAMPLE_RATE
                    val env2 = raisedAttack(i - delay2, 90) * exp(-t2 * 30.0)
                    n2 = (sin(2.0 * PI * 783.99 * t2) + 0.16 * sin(2.0 * PI * 1567.98 * t2)) * env2 * 0.75
                }
                val raw = (n1 + n2) * 0.16
                lp += 0.34 * (raw - lp)
                buf[i] = lp
            }
            return toPcm16(buf)
        }

        // Soft muted low wood/sub tap (~36 ms)
        private fun makeBack(): ShortArray {
            val n = (SAMPLE_RATE * 0.036).toInt()
            val buf = DoubleArray(n)
            var phase = 0.0
            var lp = 0.0
            for (i in 0 until n) {
                val t = i.toDouble() / SAMPLE_RATE
                val p = i.toDouble() / n
                val freq = 310.0 - 150.0 * p
                phase += 2.0 * PI * freq / SAMPLE_RATE
                val env = raisedAttack(i, 90) * exp(-t * 95.0)
                val raw = sin(phase) * env * 0.21
                lp += 0.24 * (raw - lp)
                buf[i] = lp
            }
            return toPcm16(buf)
        }

        // Crystalline restrained chord shimmer on theme switch (~122 ms)
        private fun makeTheme(): ShortArray {
            val n = (SAMPLE_RATE * 0.122).toInt()
            val buf = DoubleArray(n)
            val freqs = doubleArrayOf(440.0, 554.37, 659.25, 880.0)
            val delays = intArrayOf(0, 620, 1240, 1860)
            var lp = 0.0
            for (i in 0 until n) {
                var sum = 0.0
                for (k in freqs.indices) {
                    val idx = i - delays[k]
                    if (idx >= 0) {
                        val tk = idx.toDouble() / SAMPLE_RATE
                        val env = raisedAttack(idx, 120) * exp(-tk * (22.0 + k * 3.5))
                        sum += sin(2.0 * PI * freqs[k] * tk) * env * (0.34 - k * 0.04)
                    }
                }
                val raw = sum * 0.21
                lp += 0.38 * (raw - lp)
                buf[i] = lp
            }
            return toPcm16(buf)
        }

        // Restrained muted low double-pulse (~105 ms)
        private fun makeError(): ShortArray {
            val n = (SAMPLE_RATE * 0.105).toInt()
            val buf = DoubleArray(n)
            val second = (SAMPLE_RATE * 0.048).toInt()
            var lp = 0.0
            for (i in 0 until n) {
                val t1 = i.toDouble() / SAMPLE_RATE
                val p1 = if (i < second) {
                    raisedAttack(i, 80) * exp(-t1 * 62.0) * sin(2.0 * PI * 196.0 * t1)
                } else 0.0
                val p2 = if (i >= second) {
                    val t2 = (i - second).toDouble() / SAMPLE_RATE
                    raisedAttack(i - second, 80) * exp(-t2 * 48.0) * sin(2.0 * PI * 155.56 * t2)
                } else 0.0
                val raw = (p1 * 0.85 + p2) * 0.22
                lp += 0.25 * (raw - lp)
                buf[i] = lp
            }
            return toPcm16(buf)
        }

        private fun raisedAttack(sampleIndex: Int, rampSamples: Int): Double {
            if (sampleIndex >= rampSamples) return 1.0
            val p = sampleIndex.toDouble() / rampSamples.coerceAtLeast(1)
            return 0.5 * (1.0 - kotlin.math.cos(PI * p))
        }

        private fun toPcm16(samples: DoubleArray): ShortArray {
            val out = ShortArray(samples.size)
            val fadeSamples = minOf(64, samples.size / 4).coerceAtLeast(1)
            for (i in samples.indices) {
                val tail = if (i >= samples.size - fadeSamples) {
                    (samples.size - 1 - i).toDouble() / fadeSamples
                } else 1.0
                val clamped = (samples[i] * tail).coerceIn(-0.98, 0.98)
                out[i] = (clamped * 32767.0).toInt().toShort()
            }
            return out
        }

        private fun writeWav(file: File, pcm: ShortArray) {
            val dataBytes = pcm.size * 2
            val bb = ByteBuffer.allocate(44 + dataBytes).order(ByteOrder.LITTLE_ENDIAN)
            bb.put('R'.code.toByte()).put('I'.code.toByte()).put('F'.code.toByte()).put('F'.code.toByte())
            bb.putInt(36 + dataBytes)
            bb.put('W'.code.toByte()).put('A'.code.toByte()).put('V'.code.toByte()).put('E'.code.toByte())
            bb.put('f'.code.toByte()).put('m'.code.toByte()).put('t'.code.toByte()).put(' '.code.toByte())
            bb.putInt(16) // PCM chunk size
            bb.putShort(1) // AudioFormat = PCM
            bb.putShort(1) // NumChannels = Mono
            bb.putInt(SAMPLE_RATE)
            bb.putInt(SAMPLE_RATE * 2) // ByteRate
            bb.putShort(2) // BlockAlign
            bb.putShort(16) // BitsPerSample
            bb.put('d'.code.toByte()).put('a'.code.toByte()).put('t'.code.toByte()).put('a'.code.toByte())
            bb.putInt(dataBytes)
            for (s in pcm) bb.putShort(s)
            FileOutputStream(file).use { it.write(bb.array()) }
        }
    }
}

val LocalUiSfx = staticCompositionLocalOf<UiSfx?> { null }

@Composable
fun rememberUiSfx(enabled: Boolean): UiSfx {
    val context = LocalContext.current
    val sfx = remember(context) { UiSfx(context) }
    LaunchedEffect(sfx, enabled) {
        sfx.enabled = enabled
    }
    DisposableEffect(sfx) {
        onDispose { sfx.release() }
    }
    return sfx
}
