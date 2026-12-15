// The REST targets and responses of rich presence cards: the public applications and activity metadata requests, the
// application icons they return, and the button URLs a card may open (plain http(s) links only).
#include "maicord/core/memory.hpp"
#include "maicord/model/user/activity.hpp"
#include "../../support/test_check.hpp"
#include "maicord/core/win32_kernel.hpp"

namespace maicord::profile_activity_test {
u32 scratch[16384];
bool same(Utf8View a, Utf8View b) noexcept { return utf8_equal(a, b); }

void test_requests() noexcept {
    u8 target[256];
    const u64 ids[] = {5, 6};
    u32 bytes = user_activity_applications_target({ids, 2}, {target, sizeof(target)});
    const u64 zero[] = {5, 0};
    const u64 many[] = {1, 2, 3, 4};
    check(same({reinterpret_cast<const char*>(target), bytes},
               utf8_literal("/api/v9/applications/public?application_ids=5&application_ids=6")) &&
              !user_activity_applications_target({zero, 2}, {target, sizeof(target)}) &&
              !user_activity_applications_target({many, 4}, {target, sizeof(target)}),
          "requests: public applications by ID, at most three");
    bytes = user_activity_metadata_target(42, utf8_literal("abc123"), 5, {target, sizeof(target)});
    const bool metadata =
        same({reinterpret_cast<const char*>(target), bytes},
             utf8_literal("/api/v9/users/42/sessions/abc123/activities/5/metadata"));
    bytes = user_activity_metadata_target(42, utf8_literal("h:xbox,1"), 0, {target, sizeof(target)});
    check(metadata &&
              same({reinterpret_cast<const char*>(target), bytes},
                   utf8_literal("/api/v9/users/42/sessions/h:xbox,1/activities/0/metadata")) &&
              !user_activity_metadata_target(42, utf8_literal("a/b"), 5, {target, sizeof(target)}) &&
              !user_activity_metadata_target(42, {}, 5, {target, sizeof(target)}),
          "requests: activity metadata by session and application (0 for none)");
    struct Seen {
        u64 ids[4];
        char icons[4][16];
        u32 bytes[4], count;
    } seen{};
    const auto visit = [](void* context, u64 id, Utf8View icon) noexcept {
        auto& v = *static_cast<Seen*>(context);
        if (v.count < 4 && icon.bytes <= 16) {
            v.ids[v.count] = id;
            copy_bytes(v.icons[v.count], icon.data, icon.bytes);
            v.bytes[v.count++] = icon.bytes;
        }
    };
    check(user_activity_applications_decode(
              utf8_literal(R"([{"id":"5","name":"X","icon":"abc"},{"id":"6","icon":null}])"), {scratch, 16384},
              visit, &seen) &&
              seen.count == 2 && seen.ids[0] == 5 && same({seen.icons[0], seen.bytes[0]}, utf8_literal("abc")) &&
              seen.ids[1] == 6 && !seen.bytes[1] &&
              !user_activity_applications_decode(utf8_literal(R"({"id":"5"})"), {scratch, 16384}, visit, &seen),
          "requests: application icons decode, null icons are empty");
    char url[256];
    const auto body = utf8_literal(R"({"button_urls":["https://example.invalid/a b","https://example.invalid/b"]})");
    const auto unsafe = utf8_literal(R"j({"button_urls":["javascript:alert(1)"]})j");
    bytes = user_activity_button_url(body, {scratch, 16384}, 1, {url, sizeof(url)});
    check(same({url, bytes}, utf8_literal("https://example.invalid/b")) &&
              !user_activity_button_url(body, {scratch, 16384}, 0, {url, sizeof(url)}) &&
              !user_activity_button_url(unsafe, {scratch, 16384}, 0, {url, sizeof(url)}) &&
              !user_activity_button_url(body, {scratch, 16384}, 2, {url, sizeof(url)}),
          "requests: button URLs must be plain http(s) links");
}
} // namespace maicord::profile_activity_test

extern "C" __declspec(noreturn) void WINAPI maicord_profile_activity_entry() noexcept {
    maicord::profile_activity_test::test_requests();
    maicord::test_process_exit(maicord::g_failures ? 1 : 0);
}
