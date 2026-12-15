#pragma once

// The conversion of a photo before it is uploaded, as Discord mobile converts it (upload_image_plan.hpp): the NDK's
// image decoder (AImageDecoder, which turns the picture as its orientation says) and the bitmap's JPEG encoder
// (AndroidBitmap_compress), into an anonymous memory file. Neither needs Java. The file picker (file_picker.cpp)
// converts its choices on a worker thread.

#include "content.hpp"

namespace maicord {

// Converts the item when its plan says so; `low`: Data Saving Mode is on and the network is cellular. The converted
// item is the JPEG: its descriptor, size and name. An item that does not decode, or a JPEG that does not get smaller,
// stays as it is. Any thread.
void android_upload_image_convert(AndroidContent* item, bool low) noexcept;

// Whether the active network is cellular, as Discord's network monitor names it: by its transports, Bluetooth first,
// then Wi-Fi, then cellular (so a VPN over a cellular network is cellular). Main thread or any attached thread.
bool android_network_cellular() noexcept;

} // namespace maicord
