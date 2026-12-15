#pragma once

// Target-only forced include of MaiCordApplicationNotificationTests: the notification owner
// (src/app/notifications/notifications.cpp) reads the test's clock. Linked libraries keep the real clock.
#include "maicord/core/time.hpp"

namespace maicord::notification_fixture {

u64 now() noexcept;

} // namespace maicord::notification_fixture

#define clock_monotonic_milliseconds ::maicord::notification_fixture::now
// The owner's Android-only parts (the deferred Show, conversations, Reply and Mark as Read), compiled in for the test.
#define MAICORD_NOTIFICATIONS_ANDROID
