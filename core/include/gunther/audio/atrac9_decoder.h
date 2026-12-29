#pragma once

#include "gunther/common/types.h"

#include <array>
#include <vector>

namespace gunther::audio {

struct Atrac9Config {
    u32 sampleRate = 48000;
    u32 channels = 2;
    u32 frameSamples = 256;
    u32 superframeFrames = 4;
    u32 superframeBytes = 0;
    u32 frameBytes = 0;
    u8 version = 0;
    bool valid = false;
};

// Clean-room PS4 ATRAC9 configuration parser & frame decoder interface (used by libSceAjm).
Atrac9Config parseAtrac9Config(const u8 configData[4]);

class Atrac9Decoder {
public:
    bool init(const u8 configData[4]);
    void reset();
    const Atrac9Config& config() const { return cfg_; }
    bool initialized() const { return cfg_.valid; }

    // Decodes one ATRAC9 superframe into interleaved stereo float PCM (48 kHz ready for AudioMixer).
    // Returns number of output stereo frames written.
    std::size_t decodeSuperframeToStereo(const u8* data, std::size_t bytes, std::vector<f32>& outStereo);

private:
    Atrac9Config cfg_{};
    std::array<f32, 512> prevOverlapL_{};
    std::array<f32, 512> prevOverlapR_{};
    u64 framesDecoded_ = 0;
};

// Multi-channel (5.1 / 7.1 / mono / stereo) -> stereo float downmix helper.
void downmixToStereo(const f32* inSamples, u32 inChannels, std::size_t frameCount, std::vector<f32>& outStereo);

} // namespace gunther::audio
