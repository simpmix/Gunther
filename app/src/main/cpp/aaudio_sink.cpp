#include "aaudio_sink.h"

#include <android/log.h>

#define AA_TAG "GuntherAAudio"

namespace gunther::android {

AAudioSink::AAudioSink(AudioMixer& mixer) : mixer_(mixer) {}

AAudioSink::~AAudioSink() {
    stop();
}

aaudio_data_callback_result_t AAudioSink::onDataCallback(
    AAudioStream* /*stream*/, void* userData, void* audioData, int32_t numFrames) {
    auto* self = static_cast<AAudioSink*>(userData);
    if (!self || numFrames <= 0) return AAUDIO_CALLBACK_RESULT_CONTINUE;
    self->mixer_.pullFloatStereo(static_cast<f32*>(audioData), static_cast<std::size_t>(numFrames));
    return AAUDIO_CALLBACK_RESULT_CONTINUE;
}

bool AAudioSink::start() {
    if (stream_) return true;
    AAudioStreamBuilder* builder = nullptr;
    if (AAudio_createStreamBuilder(&builder) != AAUDIO_OK || !builder) return false;

    AAudioStreamBuilder_setDirection(builder, AAUDIO_DIRECTION_OUTPUT);
    AAudioStreamBuilder_setSampleRate(builder, static_cast<int32_t>(AudioMixer::kSampleRate));
    AAudioStreamBuilder_setChannelCount(builder, static_cast<int32_t>(AudioMixer::kChannels));
    AAudioStreamBuilder_setFormat(builder, AAUDIO_FORMAT_PCM_FLOAT);
    AAudioStreamBuilder_setPerformanceMode(builder, AAUDIO_PERFORMANCE_MODE_LOW_LATENCY);
    AAudioStreamBuilder_setDataCallback(builder, onDataCallback, this);

    aaudio_result_t res = AAudioStreamBuilder_openStream(builder, &stream_);
    AAudioStreamBuilder_delete(builder);
    if (res != AAUDIO_OK || !stream_) {
        __android_log_print(ANDROID_LOG_WARN, AA_TAG, "Failed opening AAudio stream: %d", res);
        stream_ = nullptr;
        return false;
    }

    res = AAudioStream_requestStart(stream_);
    if (res != AAUDIO_OK) {
        AAudioStream_close(stream_);
        stream_ = nullptr;
        return false;
    }
    __android_log_print(ANDROID_LOG_INFO, AA_TAG, "AAudio stream started @ 48kHz stereo float");
    return true;
}

void AAudioSink::stop() {
    if (stream_) {
        AAudioStream_requestStop(stream_);
        AAudioStream_close(stream_);
        stream_ = nullptr;
    }
}

} // namespace gunther::android
