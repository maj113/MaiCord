#pragma once

// The transcode of a video before it is uploaded, as Discord mobile transcodes it (upload_video_plan.hpp): the file's
// tracks read by the NDK's extractor, each picture decoded into a codec byte buffer, sampled to the target's size
// (upload_video_scale) into the H.264 encoder's input buffer with its own time, and the new MP4 written by the NDK's
// muxer with the source's audio copied and its rotation kept. Neither needs Java. The file picker (file_picker.cpp)
// transcodes its choices on its converter thread.

#include "maicord/os/linux/interlocked.hpp"

#include "content.hpp"
#include "upload_video_plan.hpp"

namespace maicord {

// Transcodes the item unless Discord would send it as it is (upload_video_skip against `limit`, the channel's upload
// allowance, 0 for none). The transcoded item is the MP4: its descriptor, size and name. An item that is not a video
// the codecs read, or whose transcode fails or is abandoned, stays as it is, as Discord then sends the original.
// `abandoned` stops the transcode when set; `progress` gets the share done, in thousandths. Any thread.
void android_upload_video_convert(AndroidContent* item, UploadVideoQuality quality, u64 limit,
                                  const volatile LONG* abandoned, volatile LONG* progress) noexcept;

} // namespace maicord
