#include "frecency_settings.hpp"
#include "envelope.hpp"
#include "../account/account_ui_runtime.hpp"
#include "../shell/state.hpp"
#include "maicord/protocol/user/settings_proto.hpp"

namespace maicord::app_detail {
namespace {

struct FrecencySettings {
    u8* message;
    u64 profile_id, self_user_id, revision;
    u32 bytes, capacity, data_version;
    bool current;
};
FrecencySettings settings;

void drop() noexcept {
    dispose(settings.message, settings.capacity);
    settings.message = nullptr;
    settings.bytes = settings.capacity = settings.data_version = 0;
    settings.current = false;
    ++settings.revision;
}
// The copy belongs to the open account; another account starts without one.
void bind() noexcept {
    const u64 profile = g_app.account.status.profile_id;
    const u64 self = g_app.account_ui ? g_app.account_ui->chat_state.self_user_id : 0;
    if (settings.profile_id == profile && settings.self_user_id == self)
        return;
    drop();
    settings.profile_id = profile;
    settings.self_user_id = self;
}
u32 message_version(ConstSlice<u8> message) noexcept {
    UserSettingsValue version{};
    return user_settings_proto_read(user_settings_proto_group(message, user_settings_versions),
                                    {user_settings_versions, 3, 0, UserSettingsKind::enumeration}, &version)
               ? static_cast<u32>(version.number)
               : 0;
}
// Takes the committed message as the copy.
void replace(u8* message, u32 bytes, u32 capacity, bool current) noexcept {
    dispose(settings.message, settings.capacity);
    settings.message = message;
    settings.bytes = bytes;
    settings.capacity = capacity;
    settings.data_version = message_version({message, bytes});
    settings.current = current || settings.current;
    ++settings.revision;
    application_request_frame();
}
// Without a fitting message the copy is no longer current.
void stale() noexcept {
    settings.current = false;
    ++settings.revision;
}

} // namespace

bool application_frecency_settings_current() noexcept {
    bind();
    return settings.current;
}
u64 application_frecency_settings_revision() noexcept {
    bind();
    return settings.revision;
}
u32 application_frecency_settings_version() noexcept {
    bind();
    return settings.data_version;
}
ConstSlice<u8> application_frecency_settings_message() noexcept {
    bind();
    return {settings.message, settings.bytes};
}

bool application_frecency_settings_answer(Utf8View body, bool* out_of_date) noexcept {
    // The base64 text never decodes to more than three quarters of the body.
    const u32 capacity = body.bytes / 4 * 3 + 3;
    bind();
    u8* message = body.bytes <= kRestClientMaximumResponseBytes ? commit_pages<u8>(capacity) : nullptr;
    if (!message)
        return false;
    const auto response = user_settings_proto_decode_response(body, kFrecencySettingsGroups, {message, capacity}, ~0u);
    *out_of_date = response.out_of_date;
    if (!response.extracted.ok() || !response.settings_present) {
        dispose(message, capacity);
        return false;
    }
    if (settings.current && message_version({message, response.extracted.bytes}) < settings.data_version)
        dispose(message, capacity);
    else
        replace(message, response.extracted.bytes, capacity, true);
    return true;
}

void application_frecency_settings_gateway(const GatewayClientEvent& event, ConstSlice<u8> payload) noexcept {
    if (event.kind == GatewayClientEventKind::ready) {
        stale();
        return;
    }
    // Nothing is held until a feature asked for the settings: it then gets them whole.
    if (event.kind != GatewayClientEventKind::dispatch ||
        event.dispatch_kind != GatewayClientDispatchKind::frecency_settings)
        return;
    bind();
    if (!settings.message)
        return;
    // An empty payload: the update did not fit the Gateway's record.
    const Utf8View text{reinterpret_cast<const char*>(payload.data), payload.count ? payload.count - 1 : 0};
    const bool partial = payload.count && payload[payload.count - 1];
    const u32 capacity = text.bytes / 4 * 3 + 3;
    u8* update = payload.count ? commit_pages<u8>(capacity) : nullptr;
    if (!update) {
        stale();
        return;
    }
    const auto extracted =
        user_settings_proto_extract_base64(text, kFrecencySettingsGroups, {}, {update, capacity}, ~0u);
    // A malformed update changes nothing, nor does a partial one without a group the features read.
    if (extracted.ok() && (extracted.present_mask || !partial)) {
        u32 present = 0;
        const ConstSlice<u8> base{settings.message, settings.bytes}, groups{update, extracted.bytes};
        const u32 bytes = user_settings_proto_merge(base, groups, kFrecencySettingsGroups, partial, {}, &present);
        u8* message = commit_pages<u8>(bytes);
        if (message) {
            user_settings_proto_merge(base, groups, kFrecencySettingsGroups, partial, {message, bytes}, &present);
            replace(message, bytes, bytes, !partial);
        } else
            stale();
    }
    dispose(update, capacity);
}

void application_frecency_settings_release() noexcept {
    drop();
    settings.profile_id = settings.self_user_id = 0;
}

} // namespace maicord::app_detail
