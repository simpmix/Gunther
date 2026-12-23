#pragma once

#include "gunther/audio/audio_mixer.h"
#include <aaudio/AAudio.h>

namespace gunther::android {

class AAudioSink {
public:
    explicit AAudioSink(AudioMixer& mixer);
    ~AAudioSink();

    bool start();
    void stop();
    bool isRunning() const { return stream_ != nullptr; }

private:
    static aaudio_data_callback_result_t onDataCallback(
        AAudioStream* stream, void* userData, void* audioData, int32_t numFrames);

    AudioMixer& mixer_;
    AAudioStream* stream_ = nullptr;
};

} // namespace gunther::android
