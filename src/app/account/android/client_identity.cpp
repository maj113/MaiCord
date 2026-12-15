// The Android client's identity: the device-derived client properties of the official Android client (Discord 358200),
// read from the system properties behind android.os.Build and the default Locale, and the install's vendor ID.
#include "maicord/app/account/client_identity_android.hpp"
#include "maicord/app/net/file_persistence.hpp"
#include "maicord/core/ascii.hpp"
#include "maicord/core/data_path.hpp"
#include "maicord/core/memory.hpp"
#include "maicord/protocol/http/client_user_agent.hpp"
#include "maicord/sys/android/bionic.hpp"

namespace maicord {
namespace {

static_assert(kGatewayUserMaximumDeviceBytes + 1 == kAndroidPropertyValueBytes);

void property(const char* name, char (&output)[kAndroidPropertyValueBytes]) noexcept {
    if (__system_property_get(name, output) <= 0) output[0] = 0;
}

u32 text_bytes(const char* text) noexcept {
    u32 bytes = 0;
    while (text[bytes]) ++bytes;
    return bytes;
}

// A UUID as user_client_random_uuid writes it: 36 lowercase hex digits and dashes.
bool uuid_valid(const char* text) noexcept {
    for (u32 index = 0; index < kGatewayUserLaunchIdBytes; ++index) {
        const bool dash = index == 8 || index == 13 || index == 18 || index == 23;
        if (dash ? text[index] != '-' : !ascii_is_hex_digit(text[index])) return false;
    }
    return true;
}

bool locale_valid(const char* text, u32 bytes) noexcept {
    if (bytes == 0 || bytes >= kGatewayUserMaximumLocaleBytes) return false;
    for (u32 index = 0; index < bytes; ++index)
        if (!ascii_is_alnum(text[index]) && text[index] != '-') return false;
    return true;
}

// Copies a device value into storage of `capacity` bytes; its bytes, or 0 when it is empty or does not fit.
template <u32 Capacity> u32 keep(const char* value, char (&output)[Capacity]) noexcept {
    const u32 bytes = text_bytes(value);
    if (bytes >= Capacity) return 0;
    copy_bytes(output, value, bytes + 1);
    return bytes;
}

}

void android_client_device_read(AndroidClientDevice* device) noexcept {
    property("ro.product.device", device->device);
    property("ro.product.model", device->model);
    property("ro.build.version.release", device->release);
    property("ro.build.version.sdk", device->sdk);
    property("persist.sys.locale", device->locale);
    if (!device->locale[0]) property("ro.product.locale", device->locale);
}

bool android_client_vendor_id(char (&output)[kGatewayUserLaunchIdBytes + 1]) noexcept {
    wchar_t path[512];
    const DataPathResult located = data_path(path, 512, L"device-vendor-id", true);
    if (located.ok()) {
        const FileReadResult read =
            file_persistence_read_file(path, {reinterpret_cast<u8*>(output), kGatewayUserLaunchIdBytes},
                                       kGatewayUserLaunchIdBytes);
        output[kGatewayUserLaunchIdBytes] = 0;
        if (read.ok() && uuid_valid(output)) return true;
    }
    if (!user_client_random_uuid(output)) return false;
    // An ID that cannot be kept still serves this launch.
    if (located.ok())
        file_persistence_write_atomic(path, located.length,
                                      {reinterpret_cast<const u8*>(output), kGatewayUserLaunchIdBytes});
    return true;
}

UserClientConfigurationResult android_client_identity_build(const AndroidClientDevice& device, Utf8View vendor_id,
                                                            UserClientConfigurationStorage* storage,
                                                            GatewayUserProperties* properties) noexcept {
    // Locale.getDefault().toLanguageTag(), en-US when the device names none.
    const u32 tag_bytes = text_bytes(device.locale);
    const Utf8View tag = locale_valid(device.locale, tag_bytes) ? Utf8View{device.locale, tag_bytes}
                                                                : utf8_literal("en-US");
    copy_bytes(storage->locale, tag.data, tag.bytes);
    storage->locale[tag.bytes] = 0;
    const Utf8View locale{storage->locale, tag.bytes};
    storage->discord_locale_bytes =
        client_discord_locale(locale, {storage->discord_locale, kGatewayUserMaximumLocaleBytes});
    storage->accept_language_bytes =
        client_accept_language(locale, {}, {storage->accept_language, kRestUserAcceptLanguageMaximumBytes});
    storage->timezone_bytes = host_iana_timezone({storage->timezone, sizeof(storage->timezone)});

    const u32 release_bytes = keep(device.release, storage->os_version);
    const u32 sdk_bytes = keep(device.sdk, storage->os_sdk_version);
    if (!release_bytes || !sdk_bytes) return {0, UserClientConfigurationError::version};
    const u32 device_bytes = keep(device.device, storage->device);
    const u32 model_bytes = keep(device.model, storage->device_model_name);
    if (vendor_id.bytes != kGatewayUserLaunchIdBytes) return {0, UserClientConfigurationError::random};
    copy_bytes(storage->device_vendor_id, vendor_id.data, kGatewayUserLaunchIdBytes);

    *properties = GatewayUserProperties{
        utf8_literal(kClientOperatingSystem),
        utf8_literal(kClientBrowser),
        utf8_literal(kClientReleaseChannel),
        utf8_literal(kClientVersion),
        Utf8View{storage->os_version, release_bytes},
        {},
        {},
        locale,
        {},
        {},
        {},
        Utf8View{storage->os_sdk_version, sdk_bytes},
        kClientBuildNumber,
    };
    properties->device = {storage->device, device_bytes};
    properties->device_model_name = {storage->device_model_name, model_bytes};
    properties->device_vendor_id = {storage->device_vendor_id, kGatewayUserLaunchIdBytes};
    return {0, UserClientConfigurationError::none};
}

}
