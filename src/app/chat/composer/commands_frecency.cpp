#include "commands_internal.hpp"
#include "../../settings/frecency_settings.hpp"
#include "maicord/app/net/file_persistence.hpp"
#include "maicord/core/log.hpp"
#include "maicord/core/scratch_pages.hpp"

namespace maicord::app_detail {
namespace commands_detail {

Commands* commands;
Commands* ensure_commands() noexcept {
    if (!commands)
        commands = commit_pages<Commands>();
    return commands;
}

Frecency* frecency;

} // namespace commands_detail
namespace {

// Unsaved uses outlive a restart: one small file per account profile.
bool frecency_store_path(u64 profile, wchar_t* path, u32 capacity) noexcept {
    return profile_data_path(profile, path, capacity, L"accounts\\command-uses-", L".pending");
}
void frecency_store_write() noexcept {
    const auto& f = *frecency;
    wchar_t path[512];
    u8 record[kCommandFrecencyPendingFileBytes];
    const u32 bytes = command_frecency_pending_encode({f.pending, f.pending_count}, {record, sizeof(record)});
    const u32 length = frecency_store_path(f.store_profile, path, 512) ? wide_length(path, 512) : 0;
    if (bytes && length && !file_persistence_write_atomic(path, length, {record, bytes}).ok())
        log_write(LogLevel::warning, "commands", "frecency_pending_write_failed");
}
// Reads the profile's unsaved uses once (again after a profile change).
inline void frecency_store_read(Frecency& f) noexcept {
    const u64 profile = g_app.account.status.profile_id;
    if (f.store_read && f.store_profile == profile)
        return;
    f.store_read = true;
    f.store_profile = profile;
    f.pending_count = f.sent_pending = 0;
    wchar_t path[512];
    u8 record[kCommandFrecencyPendingFileBytes];
    if (!frecency_store_path(profile, path, 512))
        return;
    const FileReadResult read = file_persistence_read_file(path, {record, sizeof(record)});
    u32 count = 0;
    if (read.ok() && command_frecency_pending_decode({record, read.bytes}, {f.pending, frecency_pending_uses}, &count))
        f.pending_count = count;
    if (f.pending_count && !f.save_due)
        f.save_due = clock_monotonic_milliseconds() + frecency_save_delay_ms;
}

} // namespace
namespace commands_detail {

Frecency* ensure_frecency() noexcept {
    if (!frecency)
        frecency = commit_pages<Frecency>();
    if (frecency)
        frecency_store_read(*frecency);
    return frecency;
}
static bool frecency_current() noexcept {
    return frecency && frecency_read(0) && frecency->loaded && application_frecency_settings_current();
}

} // namespace commands_detail
namespace {

// The frecency key: a built-in's negative id; otherwise the id, "\0group",
// "\0sub", and ":<guild>" for a server's own command used in that server.
Utf8View frecency_key(const ApplicationCommand& command, u64 guild, const Slice<char>& output) noexcept {
    ProtocolWriter w{{reinterpret_cast<u8*>(output.data), output.count}, 0};
    // Plugin commands are local; their ids are not Discord's and never reach the account's settings.
    if (plugin_command_application(command.application_id))
        return {};
    if (command.application_id == kBuiltinCommandApplication) {
        const bool ok = protocol_writer_append_byte(&w, '-') && protocol_writer_append_u64(&w, command.id);
        return ok ? Utf8View{output.data, w.used} : Utf8View{};
    }
    bool ok = protocol_writer_append_u64(&w, command.id);
    if (command.group_name.bytes)
        ok = ok && protocol_writer_append_byte(&w, 0) &&
             protocol_writer_append_bytes(&w, {reinterpret_cast<const u8*>(command.group_name.data),
                                               command.group_name.bytes});
    if (command.sub_name.bytes)
        ok = ok && protocol_writer_append_byte(&w, 0) &&
             protocol_writer_append_bytes(&w, {reinterpret_cast<const u8*>(command.sub_name.data),
                                               command.sub_name.bytes});
    if (command.guild_id && guild)
        ok = ok && protocol_writer_append_byte(&w, ':') && protocol_writer_append_u64(&w, guild);
    return ok && w.used <= kCommandFrecencyKeyBytes ? Utf8View{output.data, w.used} : Utf8View{};
}

} // namespace
namespace commands_detail {

// Records a used command (APPLICATION_COMMAND_USED) and schedules the save.
void frecency_track(const ApplicationCommand& command, u64 guild) noexcept {
    char storage[kCommandFrecencyKeyBytes + 32];
    const Utf8View key = frecency_key(command, guild, {storage, sizeof(storage)});
    auto* f = ensure_frecency();
    if (!f || !key.bytes)
        return;
    const u64 now = clock_unix_milliseconds();
    if (f->pending_count == frecency_pending_uses) {
        copy_bytes(f->pending, f->pending + 1, (frecency_pending_uses - 1) * sizeof(CommandFrecencyUse));
        --f->pending_count;
        f->sent_pending = f->sent_pending ? f->sent_pending - 1 : 0;
    }
    auto& use = f->pending[f->pending_count++];
    use.at = now;
    use.key_bytes = static_cast<u8>(key.bytes);
    copy_bytes(use.key, key.data, key.bytes);
    frecency_store_write();
    if (f->loaded) {
        command_frecency_track({f->entries, kCommandFrecencyMaximumEntries}, &f->count, key, now);
        f->count = command_frecency_compute({f->entries, kCommandFrecencyMaximumEntries}, f->count, now);
    }
    if (!f->save_due)
        f->save_due = clock_monotonic_milliseconds() + frecency_save_delay_ms;
}
// Drops the uses a save confirmed. Once the settings-proto/2 copy changed, reads its application_command_frecency
// again and replays the uses it does not hold yet; after a failed GET the next one waits a pause. False when the
// group cannot be read.
bool frecency_read(u32 confirmed) noexcept {
    auto& f = *frecency;
    copy_bytes(f.pending, f.pending + confirmed, (f.pending_count - confirmed) * sizeof(CommandFrecencyUse));
    f.pending_count -= confirmed;
    if (confirmed)
        frecency_store_write();
    const u64 revision = application_frecency_settings_revision();
    if (f.settings_revision == revision && !confirmed)
        return true;
    f.settings_revision = revision;
    if (application_frecency_settings_failed())
        f.retry_after = clock_monotonic_milliseconds() + frecency_retry_ms;
    const ConstSlice<u8> message = application_frecency_settings_message();
    if (!message.data)
        return true;
    u32 count = 0;
    f.loaded = command_frecency_decode(user_settings_proto_group(message, 7),
                                       {f.entries, kCommandFrecencyMaximumEntries}, &count);
    if (!f.loaded)
        return false;
    f.count = count;
    for (u32 n = 0; n < f.pending_count; ++n)
        command_frecency_track({f.entries, kCommandFrecencyMaximumEntries}, &f.count,
                               {f.pending[n].key, f.pending[n].key_bytes}, f.pending[n].at);
    f.count = command_frecency_compute({f.entries, kCommandFrecencyMaximumEntries}, f.count,
                                       clock_unix_milliseconds());
    return true;
}

} // namespace commands_detail
namespace {

u32 frecency_write(Slice<u8> output) noexcept {
    auto* f = frecency;
    if (!f || !f->loaded)
        return 0;
    f->sent_pending = f->pending_count;
    return command_frecency_write({f->entries, f->count}, output);
}
// A saved or overtaken save spends the uses it carried (an out_of_date answer discards them, as Discord's client
// does). A failed one is tried again over a fresh copy after a pause.
void frecency_saved(FrecencySaveOutcome outcome) noexcept {
    auto* f = frecency;
    if (!f)
        return;
    const u64 now = clock_monotonic_milliseconds();
    if (outcome == FrecencySaveOutcome::failed || outcome == FrecencySaveOutcome::rejected) {
        f->loaded = false;
        f->retry_after = now + frecency_retry_ms;
    } else
        frecency_read(f->sent_pending);
    f->sent_pending = 0;
    f->save_due = f->loaded && f->pending_count ? maximum(f->save_due, now + frecency_save_delay_ms) : 0;
    frecency_schedule();
}
constexpr FrecencyWriter kFrecencyWriter{frecency_write, frecency_saved};

} // namespace
namespace commands_detail {

// Tells the settings lane what the command frecency needs while the account session runs: a current copy while the
// picker shows commands or uses wait, then the save a few seconds after a use. After a failure both wait a pause.
void frecency_schedule() noexcept {
    const auto* f = frecency;
    if (!f)
        return;
    const bool ready = g_app.account.status.running && !g_app.account.status.failed &&
                       g_app.account.status.required_action == AccountRequirement::none;
    const bool current = frecency_current();
    const u64 retry = maximum<u64>(1, f->retry_after);
    application_frecency_settings_want(
        &kFrecencyWriter,
        ready && !current && (g_app.popup_owner_kind == PopupOwnerKind::commands || f->pending_count) ? retry : 0);
    application_frecency_settings_save(
        &kFrecencyWriter, ready && current && f->pending_count && f->save_due ? maximum(f->save_due, retry) : 0);
}
// The command's entry in the account's command frecency. The picker reads the
// copy it has while a newer one is fetched.
const CommandFrecencyEntry* frecency_entry(const ApplicationCommand& command, u64 guild) noexcept {
    if (!frecency || !frecency->loaded)
        return nullptr;
    char storage[kCommandFrecencyKeyBytes + 32];
    const Utf8View key = frecency_key(command, guild, {storage, sizeof(storage)});
    const auto& f = *frecency;
    for (u32 n = 0; n < f.count; ++n)
        if (f.entries[n].key_bytes == key.bytes && bytes_equal(f.entries[n].key, key.data, key.bytes))
            return f.entries + n;
    return nullptr;
}
// Score (hundredths) of a command among the 100 most frecent entries, or 0.
i32 frequently_score(const ApplicationCommand& command, u64 guild) noexcept {
    const auto* entry = frecency_entry(command, guild);
    if (!entry)
        return 0;
    u32 ahead = 0;
    for (u32 other = 0; other < frecency->count && ahead < frequently_ranked; ++other)
        ahead += frecency->entries[other].frecency > entry->frecency ? 1u : 0u;
    return ahead < frequently_ranked ? maximum(1, entry->score) : 0;
}
void advance_channel_index_epoch(Commands& c) noexcept {
    if (++c.channel_index_epoch == 0)
        ++c.channel_index_epoch;
}
bool retired_text(const Utf8View& text, const Arena& storage) noexcept {
    const usize pointer = reinterpret_cast<usize>(text.data);
    const usize base = reinterpret_cast<usize>(storage.base);
    return text.bytes && storage.base && pointer >= base && pointer - base < storage.reserved;
}
Utf8View field_text(const CommandIndex& index, JsonValue value, const char* key,
                    const Slice<char>& scratch) noexcept {
    Utf8View text{};
    command_json_text(command_member(index.document, value, {key, c_string_length(key)}), scratch, &text);
    return text;
}
Utf8View copy_label(char* out, u32 capacity, const Utf8View& a, const Utf8View& b, const Utf8View& c,
                    const Utf8View& d) noexcept {
    u32 n = 0;
    const Utf8View parts[] = {a, b, c, d};
    for (const auto part : parts)
        n += utf8_copy_truncated(out + n, capacity - n, part);
    return {out, n};
}
void close_popup() noexcept {
    if (g_app.popup_owner_kind == PopupOwnerKind::commands) {
        popup_scene_close(&g_app.popup_scene);
        set_popup_owner(PopupOwnerKind::none);
    }
}
void hide_popup() noexcept {
    auto& c = *commands;
    const u64 dismissed_document = c.dismissed_document;
    const u32 dismissed_revision = c.dismissed_revision;
    close_popup();
    c.dismissed_document = dismissed_document;
    c.dismissed_revision = dismissed_revision;
}
const CommandApplication* find_app(const CommandIndex& source, u64 id) noexcept {
    for (u32 n = 0; n < source.application_count; ++n)
        if (source.applications[n].id == id)
            return source.applications + n;
    return nullptr;
}
// The section name: the bot's username, else the app's name.
Utf8View section_name(const CommandApplication& app) noexcept {
    return app.bot_name.bytes ? app.bot_name : app.name;
}
bool starts_with_ignore_case(const Utf8View& text, const Utf8View& prefix) noexcept {
    return text.bytes >= prefix.bytes && ascii_equal_ignore_case({text.data, prefix.bytes}, prefix);
}
// Fuzzy match: needle's characters appear in order in text.
bool fuzzy_ignore_case(Utf8View needle, Utf8View text) noexcept {
    if (needle.bytes > text.bytes)
        return false;
    if (needle.bytes == text.bytes)
        return ascii_equal_ignore_case(needle, text);
    u32 at = 0;
    for (u32 n = 0; n < needle.bytes; ++n) {
        while (at < text.bytes && ascii_lower(text.data[at]) != ascii_lower(needle.data[n]))
            ++at;
        if (at++ == text.bytes)
            return false;
    }
    return true;
}
// Collator order, approximated case-insensitively.
i32 compare_names(Utf8View a, Utf8View b) noexcept {
    const u32 shared = minimum(a.bytes, b.bytes);
    for (u32 n = 0; n < shared; ++n) {
        const u8 x = ascii_lower(static_cast<u8>(a.data[n])), y = ascii_lower(static_cast<u8>(b.data[n]));
        if (x != y)
            return x < y ? -1 : 1;
    }
    return a.bytes == b.bytes ? 0 : a.bytes < b.bytes ? -1 : 1;
}

PickerQuery picker_query(Utf8View input) noexcept {
    u32 end = input.bytes;
    for (u32 at = 0; at < input.bytes; ++at)
        if (input.data[at] == ':') {
            end = at;
            while (end && input.data[end - 1] != ' ')
                --end;
            end = end ? end - 1 : at;
            break;
        }
    for (u32 at = 0, spaces = 0; at < end; ++at)
        if (input.data[at] == ' ' && ++spaces == 3) {
            end = at;
            break;
        }
    PickerQuery query{{input.data, end}, end < input.bytes};
    while (query.text.bytes && ascii_is_space(query.text.data[query.text.bytes - 1])) {
        --query.text.bytes;
        query.terminated = true;
    }
    return query;
}

} // namespace commands_detail
} // namespace maicord::app_detail
