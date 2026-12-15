#include "frecency_settings.hpp"
#include "account_broker.hpp"
#include "../net/rest_rate_retry.hpp"
#include "maicord/app/account/account_paths.hpp"
#include "maicord/app/net/file_persistence.hpp"
#include "maicord/core/log.hpp"
#include "maicord/protocol/encoding/base64.hpp"

namespace maicord::app_detail {
namespace {

// GIF favorites, emoji preferences and command frecency.
constexpr u32 kClients = 3;
struct Client {
    const FrecencyWriter* writer;
    u64 want_at, save_at;
    bool sent;
};
struct FrecencySettings {
    u8* message;
    Client clients[kClients];
    u64 profile_id, self_user_id, revision, request_id, retry_at;
    u32 bytes, capacity, data_version;
    u8 attempts;
    bool current, failed, fetching, resent, admission_busy, stale_request;
    // The account's copy on disk (account_paths_frecency); empty without one.
    wchar_t path[kAccountProfileMaximumPathCharacters];
};
FrecencySettings settings;

// Forgets the copy and the clients' wishes; a request in flight is answered for nobody.
void drop() noexcept {
    dispose(settings.message);
    settings.message = nullptr;
    settings.bytes = settings.capacity = settings.data_version = 0;
    reset_value(&settings.clients);
    settings.retry_at = settings.attempts = 0;
    settings.current = settings.failed = settings.resent = settings.admission_busy = false;
    settings.stale_request = settings.request_id != 0;
    settings.path[0] = 0;
    ++settings.revision;
}
u32 message_version(ConstSlice<u8> message) noexcept {
    UserSettingsValue version{};
    return user_settings_proto_read(user_settings_proto_group(message, user_settings_versions),
                                    {user_settings_versions, 3, 0, UserSettingsKind::enumeration}, &version)
               ? static_cast<u32>(version.number)
               : 0;
}
void adopt(u8* message, u32 bytes, u32 capacity, bool current) noexcept {
    dispose(settings.message);
    settings.message = message;
    settings.bytes = bytes;
    settings.capacity = capacity;
    settings.data_version = message_version({message, bytes});
    settings.current = current || settings.current;
    ++settings.revision;
    application_request_frame();
}
// The last session's copy (Discord's cached UserSettingsProtoStore): the features show it until the session's GET
// answers. It is not current, so the first wish still GETs. A copy of another user, of another version, or one that
// does not parse is refused: the features start from their seeds. Runs after drop(), which emptied the path.
void load() noexcept {
    AccountPaths paths;
    if (!settings.profile_id || !settings.self_user_id || !account_paths_resolve(&paths).ok() ||
        !account_paths_frecency(paths, settings.path))
        return;
    constexpr u32 kFileBytes = kFrecencyCopyHeaderBytes + kRestClientMaximumResponseBytes / 4 * 3 + 3;
    u8* file = commit_pages<u8>(kFileBytes);
    const FileReadResult read = file ? file_persistence_read_file(settings.path, {file, kFileBytes})
                                     : FileReadResult{0, 0, FileReadError::open};
    u8* message = read.ok() ? commit_pages<u8>(read.bytes) : nullptr;
    const auto decoded = message ? frecency_copy_decode({file, read.bytes}, settings.self_user_id,
                                                        {message, read.bytes})
                                 : UserSettingsExtractResult{0, 0, UserSettingsProtoError::input};
    dispose(file);
    if (decoded.ok() && decoded.bytes) {
        adopt(message, decoded.bytes, read.bytes, false);
        return;
    }
    dispose(message);
    if (read.ok()) log_u64(LogLevel::warning, "settings", "frecency_copy_refused", static_cast<u64>(decoded.error));
}
// Keeps the copy for the next start. Not durable: a write that a power loss cut is refused then, and the start GETs.
void save() noexcept {
    const u32 length = wide_length(settings.path, kAccountProfileMaximumPathCharacters);
    if (!length || !settings.bytes) return;
    const u32 bytes = kFrecencyCopyHeaderBytes + settings.bytes;
    u8* file = commit_pages<u8>(bytes);
    if (!file || !frecency_copy_encode(settings.self_user_id, {settings.message, settings.bytes}, {file, bytes}) ||
        !file_persistence_write_atomic(settings.path, length, {file, bytes}, false).ok())
        log_write(LogLevel::warning, "settings", "frecency_copy_write_failed");
    dispose(file);
}
// The copy belongs to the open account; another account starts from its own copy on disk, or without one.
void bind() noexcept {
    const u64 profile = g_app.account.status.profile_id;
    const u64 self = g_app.account_ui ? g_app.account_ui->chat_state.self_user_id : 0;
    if (settings.profile_id == profile && settings.self_user_id == self) return;
    drop();
    settings.profile_id = profile;
    settings.self_user_id = self;
    load();
}
Client* client(const FrecencyWriter* writer) noexcept {
    bind();
    Client* free = nullptr;
    for (auto& c : settings.clients) {
        if (c.writer == writer) return &c;
        if (!c.writer && !free) free = &c;
    }
    if (free) free->writer = writer;
    return free;
}
// A copy from the server; the disk keeps it too when it differs from the one held (the answer to a save that changed
// nothing, or a GET of the copy that the last session left, writes nothing).
void replace(u8* message, u32 bytes, u32 capacity, bool current) noexcept {
    const bool changed = bytes != settings.bytes || !bytes_equal(message, settings.message, bytes);
    adopt(message, bytes, capacity, current);
    if (changed) save();
}
// The copy is no longer known to be the account's: the next wish GETs it.
void stale() noexcept {
    settings.current = false;
    ++settings.revision;
    application_request_frame();
}
// A GET or PATCH answer, {"settings": <base64>, "out_of_date": bool}. An answer older than the current copy (a GET
// that an update overtook) leaves the copy.
bool answer(Utf8View body, bool* out_of_date) noexcept {
    // The base64 text never decodes to more than three quarters of the body.
    const u32 capacity = body.bytes / 4 * 3 + 3;
    u8* message = body.bytes <= kRestClientMaximumResponseBytes ? commit_pages<u8>(capacity) : nullptr;
    if (!message) return false;
    const auto response = user_settings_proto_decode_response(body, kFrecencySettingsGroups, {message, capacity}, ~0u);
    *out_of_date = response.out_of_date;
    if (!response.extracted.ok() || !response.settings_present) {
        dispose(message);
        return false;
    }
    if (settings.current && message_version({message, response.extracted.bytes}) < settings.data_version)
        dispose(message);
    else replace(message, response.extracted.bytes, capacity, true);
    return true;
}
// When the lane has work: a GET while the copy is not current and a client wants it (a save needs it too), else the
// earliest save. Never before a 429's retry time.
u64 due() noexcept {
    u64 at = 0;
    for (const auto& c : settings.clients) {
        const u64 client_at = settings.current ? c.save_at : c.want_at ? c.want_at : c.save_at;
        if (client_at && (!at || client_at < at)) at = client_at;
    }
    return at ? maximum(at, settings.retry_at) : 0;
}
void report(FrecencySaveOutcome outcome) noexcept {
    for (auto& c : settings.clients)
        if (c.sent) {
            c.sent = false;
            c.writer->saved(outcome);
        }
}

}

void application_frecency_settings_want(const FrecencyWriter* writer, u64 due_ms) noexcept {
    if (auto* c = client(writer)) c->want_at = due_ms;
}
void application_frecency_settings_save(const FrecencyWriter* writer, u64 due_ms) noexcept {
    auto* c = client(writer);
    // An earlier due time pulls the save forward; a later one does not push it back.
    if (c) c->save_at = due_ms && c->save_at ? minimum(c->save_at, due_ms) : due_ms;
}
bool application_frecency_settings_current() noexcept {
    bind();
    return settings.current;
}
bool application_frecency_settings_failed() noexcept {
    bind();
    return settings.failed;
}
u64 application_frecency_settings_revision() noexcept {
    bind();
    return settings.revision;
}
ConstSlice<u8> application_frecency_settings_message() noexcept {
    bind();
    return {settings.message, settings.bytes};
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
    if (!settings.message) return;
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
        } else stale();
    }
    dispose(update);
}

bool application_frecency_settings_pending(u64 now_ms) noexcept {
    bind();
    const u64 at = due();
    return account_online() && !settings.request_id && at && at <= now_ms;
}

bool application_frecency_settings_submit(u64 request_id, u64 now_ms) noexcept {
    if (!request_id || !application_frecency_settings_pending(now_ms)) return false;
    const bool fetch = !settings.current;
    u8* buffer = nullptr;
    u32 proto = 0, buffer_bytes = 0;
    ConstSlice<u8> body{};
    if (!fetch) {
        // Measure every due client's groups; a client with nothing left or a change it cannot write is answered now.
        for (auto& c : settings.clients) {
            if (!c.save_at || c.save_at > now_ms) continue;
            c.save_at = 0;
            const u32 bytes = c.writer->write({});
            if (!bytes || bytes == ~0u) {
                c.writer->saved(bytes ? FrecencySaveOutcome::rejected : FrecencySaveOutcome::saved);
                continue;
            }
            c.sent = true;
            proto += bytes;
        }
        if (!proto) return false;
        const u32 json = base64_encoded_size(proto) + 64;
        buffer_bytes = proto + json;
        buffer = commit_pages<u8>(buffer_bytes);
        if (!buffer) {
            report(FrecencySaveOutcome::failed);
            return false;
        }
        u32 at = 0;
        for (const auto& c : settings.clients)
            if (c.sent) at += c.writer->write({buffer + at, proto - at});
        body = {buffer + proto, user_settings_proto_write_patch_json({buffer, proto}, settings.data_version,
                                                                     {buffer + proto, json}, true)};
    }
    const auto admitted = account_module_frecency_settings(
        g_app.account.instance, fetch ? AccountGifFavoritesOperation::fetch : AccountGifFavoritesOperation::update,
        body, request_id);
    dispose(buffer);
    if (!admitted.ok()) {
        log_u64(LogLevel::warning, "settings", "frecency_settings_refused", static_cast<u64>(admitted.error));
        // Busy: the lane's next turn writes the same changes again.
        settings.admission_busy = admitted.error == RestClientSubmitError::busy;
        for (auto& c : settings.clients)
            if (c.sent && settings.admission_busy) {
                c.sent = false;
                c.save_at = now_ms;
            }
        if (fetch && !settings.admission_busy) {
            settings.failed = true;
            for (auto& c : settings.clients) c.want_at = 0;
            stale();
        }
        report(FrecencySaveOutcome::failed);
        return false;
    }
    settings.request_id = request_id;
    settings.fetching = fetch;
    return true;
}

bool application_frecency_settings_response(const RestClientResponse& response, Utf8View body) noexcept {
    if (!settings.request_id || response.request_id != settings.request_id) return false;
    settings.request_id = 0;
    settings.admission_busy = false;
    if (settings.stale_request) {
        settings.stale_request = false;
        return true;
    }
    if (const u64 retry_at = rest_rate_retry_deadline(response); retry_at && ++settings.attempts < 3) {
        // Rate limited: the same request goes again at the server's time.
        settings.retry_at = retry_at;
        for (auto& c : settings.clients)
            if (c.sent) {
                c.sent = false;
                c.save_at = retry_at;
            }
        return true;
    }
    settings.attempts = 0;
    settings.retry_at = 0;
    bool out_of_date = false;
    const bool answered = response.succeeded() && answer(body, &out_of_date);
    if (!answered)
        log_u64(LogLevel::warning, "settings", settings.fetching ? "frecency_settings_get_status" :
                "frecency_settings_save_status", response.status_code);
    if (settings.fetching) {
        settings.failed = !answered;
        for (auto& c : settings.clients) c.want_at = 0;
        if (!answered) stale();
        return true;
    }
    if (answered && out_of_date && !settings.resent) {
        // The answer holds the newer copy: the same changes are written on it once more.
        settings.resent = true;
        for (auto& c : settings.clients)
            if (c.sent) {
                c.sent = false;
                c.save_at = 1;
            }
        return true;
    }
    settings.resent = false;
    // A save without an answer leaves its outcome unknown, unlike one the server refused: the next wish gets the copy
    // again.
    if (!answered && (!response.transport_ok() || response.status_code < 400 || response.status_code >= 500))
        stale();
    report(!answered ? FrecencySaveOutcome::failed
                     : out_of_date ? FrecencySaveOutcome::conflict : FrecencySaveOutcome::saved);
    return true;
}

u64 application_frecency_settings_next_wake() noexcept {
    bind();
    return account_online() && !settings.request_id && !settings.admission_busy &&
                   g_app.message_history_request_owner == MessageHistoryRequestOwner::none
               ? due()
               : 0;
}

void application_frecency_settings_release() noexcept {
    drop();
    settings.request_id = 0;
    settings.stale_request = false;
    settings.profile_id = settings.self_user_id = 0;
}

}
