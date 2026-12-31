#pragma once

#include "gunther/common/types.h"

#include <atomic>
#include <vector>

namespace gunther {

// Lock-free SPSC stereo ring buffer operating at 48 kHz (standard PS4 AudioOut rate).
class AudioMixer {
public:
    static constexpr u32 kSampleRate = 48000;
    static constexpr u32 kChannels = 2;
    static constexpr std::size_t kBufferFrames = 16384; // ~341 ms buffer

    AudioMixer();

    void reset();
    void setEnabled(bool enabled);
    bool isEnabled() const;
    void setMasterVolume(f32 volume); // 0.0 .. 1.0
    f32 masterVolume() const;

    // Push interleaved stereo float samples (-1..1)
    std::size_t pushFloatStereo(const f32* samples, std::size_t frameCount);
    // Push mono float samples (upmixed to stereo)
    std::size_t pushFloatMono(const f32* samples, std::size_t frameCount);
    // Push interleaved stereo S16 PCM samples
    std::size_t pushS16Stereo(const i16* samples, std::size_t frameCount);
    // Push mono S16 PCM samples (upmixed to stereo)
    std::size_t pushS16Mono(const i16* samples, std::size_t frameCount);
    // Push interleaved stereo float samples from an arbitrary sample rate (e.g. 44100/32000/24000 Hz)
    // linearly resampled to 48 kHz for pitch-accurate AAudio playback.
    std::size_t pushResampledStereo(const f32* samples, std::size_t frameCount, u32 srcSampleRate);

    // Pull interleaved stereo float samples for AAudio / host output
    std::size_t pullFloatStereo(f32* outSamples, std::size_t frameCount);

    std::size_t availableFrames() const;
    u64 underrunCount() const;
    f32 peakLevel() const;

private:
    std::size_t pushFloatStereoUnchecked(const f32* samples, std::size_t frameCount);

    std::vector<f32> ring_; // kBufferFrames * kChannels
    std::atomic<std::size_t> writeIdx_{0};
    std::atomic<std::size_t> readIdx_{0};
    std::atomic<bool> enabled_{true};
    std::atomic<f32> masterVolume_{0.85f};
    std::atomic<u64> underruns_{0};
    std::atomic<f32> peak_{0.0f};
    std::atomic<bool> resetting_{false};
    std::atomic<u32> activeOps_{0};
    f32 lastSampleL_ = 0.0f;
    f32 lastSampleR_ = 0.0f;
    f64 resamplePhase_ = 0.0;
    u32 resampleSrcRate_ = 0;
};

} // namespace gunther
