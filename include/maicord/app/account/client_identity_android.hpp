#pragma once

#include "maicord/app/account/user_client_configuration.hpp"

namespace maicord {

// What the Android client reads from its device to describe it (Build and the default Locale; the system properties
// behind them). Each value is NUL-terminated, empty when the device has none.
struct AndroidClientDevice {
    // ro.product.device and ro.product.model: Build.DEVICE and Build.MODEL.
    char device[kGatewayUserMaximumDeviceBytes + 1];
    char model[kGatewayUserMaximumDeviceBytes + 1];
    // ro.build.version.release and ro.build.version.sdk: Build.VERSION.RELEASE and SDK_INT.
    char release[kGatewayUserMaximumDeviceBytes + 1];
    char sdk[kGatewayUserMaximumDeviceBytes + 1];
    // persist.sys.locale, else ro.product.locale: the system's language tag.
    char locale[kGatewayUserMaximumDeviceBytes + 1];
};

void android_client_device_read(AndroidClientDevice* device) noexcept;

// The install's device_vendor_id: the random UUID kept in data_path's device-vendor-id file, made and kept on first
// use, and a terminator. False when no UUID can be read or made.
bool android_client_vendor_id(char (&output)[kGatewayUserLaunchIdBytes + 1]) noexcept;

// Fills the device-derived part of an Android configuration: storage's locale, discord_locale, accept_language,
// timezone, os_version, os_sdk_version, device, device_model_name and device_vendor_id, and every property except the
// launch ID and signature.
UserClientConfigurationResult android_client_identity_build(const AndroidClientDevice& device, Utf8View vendor_id,
                                                            UserClientConfigurationStorage* storage,
                                                            GatewayUserProperties* properties) noexcept;

}
