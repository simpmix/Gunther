#include "gunther/audio/audio_mixer.h"

#include <algorithm>
#include <atomic>
#include <cmath>
#include <thread>

namespace gunther {

namespace {
struct ScopedOp {
    std::atomic<u32>& counter;
    explicit ScopedOp(std::atomic<u32>& c) : counter(c) {
        counter.fetch_add(1, std::memory_order_acq_rel);
    }
    ~ScopedOp() {
        counter.fetch_sub(1, std::memory_order_release);
    }
};

// C1-continuous soft-knee limiter (linear below 0.85, smooth tanh roll-off toward +-1.0)
inline f32 softLimitSample(f32 x) {
    if (!std::isfinite(x)) return 0.0f;
    constexpr f32 kKnee = 0.85f;
    constexpr f32 kHeadroom = 1.0f - kKnee;
    const f32 ax = std::fabs(x);
    if (ax <= kKnee) return x;
    const f32 limited = kKnee + kHeadroom * std::tanh((ax - kKnee) / kHeadroom);
    return (x < 0.0f) ? -limited : limited;
}
} // namespace

AudioMixer::AudioMixer() : ring_(kBufferFrames * kChannels, 0.0f) {}

void AudioMixer::reset() {
    resetting_.store(true, std::memory_order_seq_cst);
    // Wait until any in-flight push/pull leaves the ring buffer (bounded spin/yield, lock-free on audio thread)
    while (activeOps_.load(std::memory_order_acquire) != 0) {
        std::this_thread::yield();
    }
    readIdx_.store(0, std::memory_order_release);
    writeIdx_.store(0, std::memory_order_release);
    underruns_.store(0, std::memory_order_relaxed);
    peak_.store(0.0f, std::memory_order_relaxed);
    lastSampleL_ = 0.0f;
    lastSampleR_ = 0.0f;
    resamplePhase_ = 0.0;
    resampleSrcRate_ = 0;
    resetting_.store(false, std::memory_order_release);
}

void AudioMixer::setEnabled(bool enabled) {
    enabled_.store(enabled, std::memory_order_relaxed);
}

bool AudioMixer::isEnabled() const {
    return enabled_.load(std::memory_order_relaxed);
}

void AudioMixer::setMasterVolume(f32 volume) {
    masterVolume_.store(std::clamp(volume, 0.0f, 1.0f), std::memory_order_relaxed);
}

f32 AudioMixer::masterVolume() const {
    return masterVolume_.load(std::memory_order_relaxed);
}

std::size_t AudioMixer::availableFrames() const {
    std::size_t w = writeIdx_.load(std::memory_order_acquire);
    std::size_t r = readIdx_.load(std::memory_order_acquire);
    return w >= r ? (w - r) : (kBufferFrames - (r - w));
}

std::size_t AudioMixer::pushFloatStereoUnchecked(const f32* samples, std::size_t frameCount) {
    std::size_t w = writeIdx_.load(std::memory_order_relaxed);
    std::size_t r = readIdx_.load(std::memory_order_acquire);
    std::size_t freeFrames = (r > w) ? (r - w - 1) : (kBufferFrames - (w - r) - 1);
    std::size_t toWrite = std::min(frameCount, freeFrames);
    f32 localPeak = 0.0f;
    for (std::size_t i = 0; i < toWrite; ++i) {
        std::size_t pos = ((w + i) % kBufferFrames) * kChannels;
        f32 l = softLimitSample(samples[i * 2]);
        f32 rr = softLimitSample(samples[i * 2 + 1]);
        ring_[pos] = l;
        ring_[pos + 1] = rr;
        localPeak = std::max(localPeak, std::max(std::fabs(l), std::fabs(rr)));
    }
    writeIdx_.store((w + toWrite) % kBufferFrames, std::memory_order_release);
    peak_.store(std::max(localPeak, peak_.load(std::memory_order_relaxed) * 0.85f), std::memory_order_relaxed);
    return toWrite;
}

std::size_t AudioMixer::pushFloatStereo(const f32* samples, std::size_t frameCount) {
    if (!enabled_.load(std::memory_order_relaxed) || !samples || frameCount == 0) {
        return frameCount;
    }
    ScopedOp op(activeOps_);
    if (resetting_.load(std::memory_order_seq_cst)) return frameCount;
    return pushFloatStereoUnchecked(samples, frameCount);
}

std::size_t AudioMixer::pushFloatMono(const f32* samples, std::size_t frameCount) {
    if (!enabled_.load(std::memory_order_relaxed) || !samples || frameCount == 0) {
        return frameCount;
    }
    ScopedOp op(activeOps_);
    if (resetting_.load(std::memory_order_seq_cst)) return frameCount;
    std::size_t w = writeIdx_.load(std::memory_order_relaxed);
    std::size_t r = readIdx_.load(std::memory_order_acquire);
    std::size_t freeFrames = (r > w) ? (r - w - 1) : (kBufferFrames - (w - r) - 1);
    std::size_t toWrite = std::min(frameCount, freeFrames);
    f32 localPeak = 0.0f;
    for (std::size_t i = 0; i < toWrite; ++i) {
        std::size_t pos = ((w + i) % kBufferFrames) * kChannels;
        f32 s = softLimitSample(samples[i]);
        ring_[pos] = s;
        ring_[pos + 1] = s;
        localPeak = std::max(localPeak, std::fabs(s));
    }
    writeIdx_.store((w + toWrite) % kBufferFrames, std::memory_order_release);
    peak_.store(std::max(localPeak, peak_.load(std::memory_order_relaxed) * 0.85f), std::memory_order_relaxed);
    return toWrite;
}

std::size_t AudioMixer::pushS16Stereo(const i16* samples, std::size_t frameCount) {
    if (!enabled_.load(std::memory_order_relaxed) || !samples || frameCount == 0) {
        return frameCount;
    }
    ScopedOp op(activeOps_);
    if (resetting_.load(std::memory_order_seq_cst)) return frameCount;
    std::size_t w = writeIdx_.load(std::memory_order_relaxed);
    std::size_t r = readIdx_.load(std::memory_order_acquire);
    std::size_t freeFrames = (r > w) ? (r - w - 1) : (kBufferFrames - (w - r) - 1);
    std::size_t toWrite = std::min(frameCount, freeFrames);
    f32 localPeak = 0.0f;
    constexpr f32 kScale = 1.0f / 32768.0f;
    for (std::size_t i = 0; i < toWrite; ++i) {
        std::size_t pos = ((w + i) % kBufferFrames) * kChannels;
        f32 l = static_cast<f32>(samples[i * 2]) * kScale;
        f32 rr = static_cast<f32>(samples[i * 2 + 1]) * kScale;
        ring_[pos] = l;
        ring_[pos + 1] = rr;
        localPeak = std::max(localPeak, std::max(std::fabs(l), std::fabs(rr)));
    }
    writeIdx_.store((w + toWrite) % kBufferFrames, std::memory_order_release);
    peak_.store(std::max(localPeak, peak_.load(std::memory_order_relaxed) * 0.85f), std::memory_order_relaxed);
    return toWrite;
}

std::size_t AudioMixer::pushS16Mono(const i16* samples, std::size_t frameCount) {
    if (!enabled_.load(std::memory_order_relaxed) || !samples || frameCount == 0) {
        return frameCount;
    }
    ScopedOp op(activeOps_);
    if (resetting_.load(std::memory_order_seq_cst)) return frameCount;
    std::size_t w = writeIdx_.load(std::memory_order_relaxed);
    std::size_t r = readIdx_.load(std::memory_order_acquire);
    std::size_t freeFrames = (r > w) ? (r - w - 1) : (kBufferFrames - (w - r) - 1);
    std::size_t toWrite = std::min(frameCount, freeFrames);
    f32 localPeak = 0.0f;
    constexpr f32 kScale = 1.0f / 32768.0f;
    for (std::size_t i = 0; i < toWrite; ++i) {
        std::size_t pos = ((w + i) % kBufferFrames) * kChannels;
        f32 s = static_cast<f32>(samples[i]) * kScale;
        ring_[pos] = s;
        ring_[pos + 1] = s;
        localPeak = std::max(localPeak, std::fabs(s));
    }
    writeIdx_.store((w + toWrite) % kBufferFrames, std::memory_order_release);
    peak_.store(std::max(localPeak, peak_.load(std::memory_order_relaxed) * 0.85f), std::memory_order_relaxed);
    return toWrite;
}

std::size_t AudioMixer::pushResampledStereo(const f32* samples, std::size_t frameCount, u32 srcSampleRate) {
    if (!enabled_.load(std::memory_order_relaxed) || !samples || frameCount == 0 || srcSampleRate == 0) {
        return frameCount;
    }
    ScopedOp op(activeOps_);
    if (resetting_.load(std::memory_order_seq_cst)) return frameCount;
    if (srcSampleRate == kSampleRate) {
        resamplePhase_ = 0.0;
        resampleSrcRate_ = kSampleRate;
        return pushFloatStereoUnchecked(samples, frameCount);
    }
    if (resampleSrcRate_ != srcSampleRate) {
        resamplePhase_ = 0.0;
        resampleSrcRate_ = srcSampleRate;
    }
    const f64 ratio = static_cast<f64>(srcSampleRate) / static_cast<f64>(kSampleRate);
    const std::size_t maxOut = kBufferFrames / 2u;
    const f64 limit = static_cast<f64>(frameCount);
    const f64 startPhase = resamplePhase_;
    std::vector<f32> tmp;
    if (startPhase < limit) {
        const f64 estF = (limit - startPhase) / ratio;
        const std::size_t est = (estF >= static_cast<f64>(maxOut))
            ? maxOut
            : (static_cast<std::size_t>(std::ceil(estF)) + 1u);
        tmp.reserve(std::min<std::size_t>(est, maxOut) * kChannels);
    }
    std::size_t outFrames = 0;
    while (outFrames < maxOut) {
        const f64 srcPos = startPhase + static_cast<f64>(outFrames) * ratio;
        if (srcPos >= limit) break;
        const std::size_t idx0 = std::min(frameCount - 1u, static_cast<std::size_t>(srcPos));
        const std::size_t idx1 = std::min(frameCount - 1u, idx0 + 1u);
        const f32 frac = static_cast<f32>(srcPos - static_cast<f64>(idx0));
        if (frac == 0.0f || idx0 == idx1) {
            tmp.push_back(samples[idx0 * 2 + 0]);
            tmp.push_back(samples[idx0 * 2 + 1]);
        } else {
            tmp.push_back(samples[idx0 * 2 + 0] + (samples[idx1 * 2 + 0] - samples[idx0 * 2 + 0]) * frac);
            tmp.push_back(samples[idx0 * 2 + 1] + (samples[idx1 * 2 + 1] - samples[idx0 * 2 + 1]) * frac);
        }
        ++outFrames;
    }
    const std::size_t pushed = (outFrames > 0) ? pushFloatStereoUnchecked(tmp.data(), outFrames) : 0;
    const f64 endPos = startPhase + static_cast<f64>(pushed) * ratio;
    resamplePhase_ = (endPos >= limit) ? (endPos - limit) : 0.0;
    return pushed;
}

std::size_t AudioMixer::pullFloatStereo(f32* outSamples, std::size_t frameCount) {
    if (!outSamples || frameCount == 0) return 0;
    if (!enabled_.load(std::memory_order_relaxed)) {
        std::fill(outSamples, outSamples + frameCount * kChannels, 0.0f);
        lastSampleL_ = 0.0f;
        lastSampleR_ = 0.0f;
        return frameCount;
    }
    ScopedOp op(activeOps_);
    if (resetting_.load(std::memory_order_seq_cst)) {
        std::fill(outSamples, outSamples + frameCount * kChannels, 0.0f);
        lastSampleL_ = 0.0f;
        lastSampleR_ = 0.0f;
        return frameCount;
    }

    std::size_t r = readIdx_.load(std::memory_order_relaxed);
    std::size_t w = writeIdx_.load(std::memory_order_acquire);
    std::size_t avail = w >= r ? (w - r) : (kBufferFrames - (r - w));
    std::size_t toRead = std::min(frameCount, avail);
    f32 vol = masterVolume_.load(std::memory_order_relaxed);

    for (std::size_t i = 0; i < toRead; ++i) {
        std::size_t pos = ((r + i) % kBufferFrames) * kChannels;
        f32 l = ring_[pos] * vol;
        f32 rr = ring_[pos + 1] * vol;
        outSamples[i * 2] = l;
        outSamples[i * 2 + 1] = rr;
        lastSampleL_ = l;
        lastSampleR_ = rr;
    }
    if (toRead < frameCount) {
        // Smooth exponential fade-out tail on underrun eliminates audible clicks/pops
        std::size_t rem = frameCount - toRead;
        for (std::size_t i = 0; i < rem; ++i) {
            lastSampleL_ *= 0.92f;
            lastSampleR_ *= 0.92f;
            if (std::fabs(lastSampleL_) < 1e-5f) lastSampleL_ = 0.0f;
            if (std::fabs(lastSampleR_) < 1e-5f) lastSampleR_ = 0.0f;
            outSamples[(toRead + i) * 2] = lastSampleL_;
            outSamples[(toRead + i) * 2 + 1] = lastSampleR_;
        }
        if (avail > 0) {
            underruns_.fetch_add(1, std::memory_order_relaxed);
        }
        peak_.store(peak_.load(std::memory_order_relaxed) * 0.9f, std::memory_order_relaxed);
    }
    readIdx_.store((r + toRead) % kBufferFrames, std::memory_order_release);
    return toRead;
}

u64 AudioMixer::underrunCount() const {
    return underruns_.load(std::memory_order_relaxed);
}

f32 AudioMixer::peakLevel() const {
    return peak_.load(std::memory_order_relaxed);
}

} // namespace gunther
