#include "gunther/audio/audio_mixer.h"

#include <algorithm>
#include <cmath>

namespace gunther {

AudioMixer::AudioMixer() : ring_(kBufferFrames * kChannels, 0.0f) {}

void AudioMixer::reset() {
    readIdx_.store(0, std::memory_order_release);
    writeIdx_.store(0, std::memory_order_release);
    underruns_.store(0, std::memory_order_relaxed);
    peak_.store(0.0f, std::memory_order_relaxed);
    std::fill(ring_.begin(), ring_.end(), 0.0f);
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

std::size_t AudioMixer::pushFloatStereo(const f32* samples, std::size_t frameCount) {
    if (!enabled_.load(std::memory_order_relaxed) || !samples || frameCount == 0) {
        return frameCount;
    }
    std::size_t w = writeIdx_.load(std::memory_order_relaxed);
    std::size_t r = readIdx_.load(std::memory_order_acquire);
    std::size_t freeFrames = (r > w) ? (r - w - 1) : (kBufferFrames - (w - r) - 1);
    std::size_t toWrite = std::min(frameCount, freeFrames);
    f32 localPeak = 0.0f;
    for (std::size_t i = 0; i < toWrite; ++i) {
        std::size_t pos = ((w + i) % kBufferFrames) * kChannels;
        f32 l = std::clamp(samples[i * 2], -1.0f, 1.0f);
        f32 rr = std::clamp(samples[i * 2 + 1], -1.0f, 1.0f);
        ring_[pos] = l;
        ring_[pos + 1] = rr;
        localPeak = std::max(localPeak, std::max(std::fabs(l), std::fabs(rr)));
    }
    writeIdx_.store((w + toWrite) % kBufferFrames, std::memory_order_release);
    peak_.store(std::max(localPeak, peak_.load(std::memory_order_relaxed) * 0.85f), std::memory_order_relaxed);
    return toWrite;
}

std::size_t AudioMixer::pushS16Stereo(const i16* samples, std::size_t frameCount) {
    if (!enabled_.load(std::memory_order_relaxed) || !samples || frameCount == 0) {
        return frameCount;
    }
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

std::size_t AudioMixer::pullFloatStereo(f32* outSamples, std::size_t frameCount) {
    if (!outSamples || frameCount == 0) return 0;
    if (!enabled_.load(std::memory_order_relaxed)) {
        std::fill(outSamples, outSamples + frameCount * kChannels, 0.0f);
        return frameCount;
    }

    std::size_t r = readIdx_.load(std::memory_order_relaxed);
    std::size_t w = writeIdx_.load(std::memory_order_acquire);
    std::size_t avail = w >= r ? (w - r) : (kBufferFrames - (r - w));
    std::size_t toRead = std::min(frameCount, avail);
    f32 vol = masterVolume_.load(std::memory_order_relaxed);

    for (std::size_t i = 0; i < toRead; ++i) {
        std::size_t pos = ((r + i) % kBufferFrames) * kChannels;
        outSamples[i * 2] = ring_[pos] * vol;
        outSamples[i * 2 + 1] = ring_[pos + 1] * vol;
    }
    if (toRead < frameCount) {
        std::fill(outSamples + toRead * kChannels, outSamples + frameCount * kChannels, 0.0f);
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
