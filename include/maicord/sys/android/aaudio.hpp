#pragma once

// AAudio (libaaudio.so, <aaudio/AAudio.h>): the audio streams of the Android build, as the NDK declares them. MaiCord
// reads and writes its streams from its own threads (AAudioStream_read and _write) and needs none of the callbacks.
// Every import is in src/core/android/imports.txt; tools/check_android_abi.py compares these declarations and
// constants with the NDK's.

extern "C" {

typedef struct AAudioStreamStruct AAudioStream;
typedef struct AAudioStreamBuilderStruct AAudioStreamBuilder;
typedef int aaudio_result_t;
typedef int aaudio_direction_t;
typedef int aaudio_format_t;
typedef int aaudio_sharing_mode_t;
typedef int aaudio_performance_mode_t;
typedef int aaudio_usage_t;
typedef int aaudio_content_type_t;
typedef int aaudio_input_preset_t;
typedef int aaudio_stream_state_t;
typedef int aaudio_session_id_t;
typedef int clockid_t;

aaudio_result_t AAudio_createStreamBuilder(AAudioStreamBuilder** builder);
void AAudioStreamBuilder_setDirection(AAudioStreamBuilder* builder, aaudio_direction_t direction);
void AAudioStreamBuilder_setFormat(AAudioStreamBuilder* builder, aaudio_format_t format);
void AAudioStreamBuilder_setSampleRate(AAudioStreamBuilder* builder, int sampleRate);
void AAudioStreamBuilder_setChannelCount(AAudioStreamBuilder* builder, int channelCount);
void AAudioStreamBuilder_setSharingMode(AAudioStreamBuilder* builder, aaudio_sharing_mode_t sharingMode);
void AAudioStreamBuilder_setPerformanceMode(AAudioStreamBuilder* builder, aaudio_performance_mode_t mode);
void AAudioStreamBuilder_setUsage(AAudioStreamBuilder* builder, aaudio_usage_t usage);
void AAudioStreamBuilder_setContentType(AAudioStreamBuilder* builder, aaudio_content_type_t contentType);
void AAudioStreamBuilder_setInputPreset(AAudioStreamBuilder* builder, aaudio_input_preset_t inputPreset);
void AAudioStreamBuilder_setSessionId(AAudioStreamBuilder* builder, aaudio_session_id_t sessionId);
aaudio_result_t AAudioStreamBuilder_openStream(AAudioStreamBuilder* builder, AAudioStream** stream);
aaudio_result_t AAudioStreamBuilder_delete(AAudioStreamBuilder* builder);

aaudio_result_t AAudioStream_close(AAudioStream* stream);
aaudio_result_t AAudioStream_requestStart(AAudioStream* stream);
aaudio_result_t AAudioStream_requestPause(AAudioStream* stream);
aaudio_stream_state_t AAudioStream_getState(AAudioStream* stream);
aaudio_session_id_t AAudioStream_getSessionId(AAudioStream* stream);
aaudio_result_t AAudioStream_read(AAudioStream* stream, void* buffer, int numFrames, __INT64_TYPE__ timeoutNanoseconds);
aaudio_result_t AAudioStream_write(AAudioStream* stream, const void* buffer, int numFrames,
                                   __INT64_TYPE__ timeoutNanoseconds);
aaudio_result_t AAudioStream_setBufferSizeInFrames(AAudioStream* stream, int numFrames);
int AAudioStream_getBufferSizeInFrames(AAudioStream* stream);
int AAudioStream_getFramesPerBurst(AAudioStream* stream);
__INT64_TYPE__ AAudioStream_getFramesWritten(AAudioStream* stream);
__INT64_TYPE__ AAudioStream_getFramesRead(AAudioStream* stream);
aaudio_result_t AAudioStream_getTimestamp(AAudioStream* stream, clockid_t clockid, __INT64_TYPE__* framePosition,
                                          __INT64_TYPE__* timeNanoseconds);
}

namespace maicord {

inline constexpr int kAAudioOk = 0;
inline constexpr int kAAudioDirectionOutput = 0;
inline constexpr int kAAudioDirectionInput = 1;
inline constexpr int kAAudioFormatI16 = 1;
inline constexpr int kAAudioFormatFloat = 2;
inline constexpr int kAAudioSharingShared = 1;
inline constexpr int kAAudioPerformanceNone = 10;
inline constexpr int kAAudioPerformanceLowLatency = 12;
inline constexpr int kAAudioUsageMedia = 1;
inline constexpr int kAAudioUsageVoiceCommunication = 2;
inline constexpr int kAAudioUsageNotification = 5;
inline constexpr int kAAudioContentSpeech = 1;
inline constexpr int kAAudioContentMusic = 2;
inline constexpr int kAAudioContentSonification = 4;
inline constexpr int kAAudioInputVoiceRecognition = 6;
inline constexpr int kAAudioInputVoiceCommunication = 7;
inline constexpr int kAAudioStateDisconnected = 13;
inline constexpr int kAAudioSessionIdNone = -1;
inline constexpr int kAAudioSessionIdAllocate = 0;

} // namespace maicord
