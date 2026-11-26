#include "gif_favorites.hpp"
#include "../shell/state.hpp"
#include "../chat/channel_authority.hpp"
#include "picker.hpp"
#include "../settings/account_broker.hpp"
#include "maicord/core/memory.hpp"
#include "maicord/core/time.hpp"
#include "maicord/protocol/media/media_catalog.hpp"


namespace maicord::app_detail {
namespace {
constexpr u32 kQueueCapacity = 8, kUrlBytes = kMediaCatalogMaximumUrlBytes;
// After a failed load, how long a GIF hover alone waits before asking again.
constexpr u64 kHoverRetryHoldMs = 5'000;
struct FavoriteBank {
    u32 bytes, group_bytes, record_count, index_words, entry_count;
    u8* group;
    GifFavoriteRecord* records;
    u32* index;
};
struct FavoriteAction {
    char url[kUrlBytes], src[kUrlBytes];
    u32 url_bytes, src_bytes, width, height;
    GifFavoriteFormat format;
    bool desired;
};
bool usable_text(const Utf8View& text) noexcept {
    return text.bytes && text.bytes <= kUrlBytes && utf8_validate(text).valid;
}
void release_bank(FavoriteBank* bank) noexcept {
    if (bank)
        dispose(bank, bank->bytes);
}
FavoriteBank* decode(ConstSlice<u8> group) noexcept {
    const auto measure = gif_favorites_measure(group);
    if (!measure.ok())
        return nullptr;
    const u32 records_offset = (static_cast<u32>(sizeof(FavoriteBank)) + measure.group_bytes + 7) & ~7u;
    const u32 index_offset =
        records_offset + measure.entry_count * static_cast<u32>(sizeof(GifFavoriteRecord));
    const u32 bytes = index_offset + measure.index_words * static_cast<u32>(sizeof(u32));
    auto* bank = commit_pages<FavoriteBank>(bytes);
    if (!bank)
        return nullptr;
    bank->bytes = bytes;
    bank->group = reinterpret_cast<u8*>(bank) + sizeof(FavoriteBank);
    bank->records = reinterpret_cast<GifFavoriteRecord*>(reinterpret_cast<u8*>(bank) + records_offset);
    bank->index = reinterpret_cast<u32*>(reinterpret_cast<u8*>(bank) + index_offset);
    const auto result = gif_favorites_decode(group, {bank->group, measure.group_bytes},
                                             {bank->records, measure.entry_count}, {bank->index, measure.index_words});
    if (!result.ok()) {
        release_bank(bank);
        return nullptr;
    }
    bank->group_bytes = result.group_bytes;
    bank->record_count = result.record_count;
    bank->index_words = result.index_words;
    bank->entry_count = result.entry_count;
    return bank;
}
} // namespace

struct ApplicationGifFavorites : AccountBroker {
    FavoriteBank* bank;
    FavoriteAction* queue;
    u64 hover_retry_at, revision, data_revision;
    u64 hover_scope, hover_channel, hover_epoch;
    u32 queue_count;
    bool visible, hovered, failed;
    char failed_url[kUrlBytes];
    u32 failed_url_bytes;
    Utf8View status;
};
namespace {
u32 write(Slice<u8> output) noexcept;
void saved(FrecencySaveOutcome outcome) noexcept;
constexpr FrecencyWriter kWriter{write, saved};

bool interested(const ApplicationGifFavorites& p) noexcept {
    return p.visible || p.hovered;
}
bool hover_current(const ApplicationGifFavorites& p) noexcept {
    return g_app.account_ui && p.hover_scope == g_app.plugin_account_scope_serial && p.hover_channel &&
           p.hover_epoch == g_app.load_trace.channel_epoch &&
           p.hover_channel == g_app.account_ui->active_channel_id &&
           p.hover_channel == g_app.account_ui->chat_state.selected_channel_id &&
           application_channel_readable(g_app, p.hover_channel);
}
void changed(ApplicationGifFavorites& p, bool data = false) noexcept {
    ++p.revision;
    if (data)
        ++p.data_revision;
    application_media_picker_favorites_changed();
    application_request_frame();
}
bool favorite(const ApplicationGifFavorites& p, const Utf8View& url) noexcept {
    return p.bank && gif_favorites_find({p.bank->records, p.bank->record_count},
                                        {p.bank->index, p.bank->index_words}, url);
}
Utf8View url(const FavoriteAction& action) noexcept {
    return {action.url, action.url_bytes};
}
void drop_action(ApplicationGifFavorites& p) noexcept {
    if (!p.queue_count)
        return;
    --p.queue_count;
    if (p.queue_count)
        memmove(p.queue, p.queue + 1, p.queue_count * sizeof(FavoriteAction));
    secure_clear_bytes(p.queue + p.queue_count, sizeof(FavoriteAction));
    if (!p.queue_count) {
        dispose(p.queue, kQueueCapacity * sizeof(FavoriteAction));
        p.queue = nullptr;
    }
}
void mark_failure(ApplicationGifFavorites& p, Utf8View status, bool drop = false) noexcept {
    p.failed = true;
    p.status = status;
    if (drop && p.queue_count) {
        p.failed_url_bytes = p.queue[0].url_bytes;
        copy_bytes(p.failed_url, p.queue[0].url, p.failed_url_bytes);
        drop_action(p);
    }
}
void replace_bank(ApplicationGifFavorites& p, FavoriteBank* bank) noexcept {
    auto* old = p.bank;
    if (old && bank && old->group_bytes == bank->group_bytes &&
        bytes_equal(old->group, bank->group, bank->group_bytes)) {
        // Only the version or the authority changed. Preserve immutable
        // record borrows and visible preview identities for identical data.
        release_bank(bank);
        changed(p);
        return;
    }
    p.bank = bank;
    // Refresh borrowed picker records before disposing any previous bank.
    changed(p, true);
    release_bank(old);
}
void clear_scope(ApplicationGifFavorites& p) noexcept {
    p.authoritative = false;
    p.hovered = false;
    p.hover_scope = p.hover_channel = p.hover_epoch = 0;
    p.fetch_wanted = false;
    p.hover_retry_at = 0;
    dispose(p.queue, kQueueCapacity * sizeof(FavoriteAction));
    p.queue = nullptr;
    p.queue_count = 0;
    p.failed_url_bytes = 0;
    p.failed = false;
    reset_value(&p.status);
    p.settings_revision = 0;
    replace_bank(p, nullptr);
}
// Tells the settings lane what the favorites need: a current copy while the picker or a GIF hover shows them, or
// while a queued change waits for one, then the save of the head change. A copy only a hover wants waits out a
// failed load's hold, so a pointer crossing GIFs does not ask on every entry.
void schedule(ApplicationGifFavorites& p) noexcept {
    if (p.queue_count && !p.authoritative)
        p.fetch_wanted = true;
    const bool want = p.fetch_wanted && (interested(p) || p.queue_count);
    application_frecency_settings_want(
        &kWriter, !want ? 0 : p.visible || p.queue_count ? 1 : maximum<u64>(1, p.hover_retry_at));
    application_frecency_settings_save(&kWriter, p.queue_count && p.authoritative ? 1 : 0);
}
// Without interest nothing new is asked for, but a GET in flight completes: its copy serves the next hover or
// opening.
void withdraw_unused_interest(ApplicationGifFavorites& p) noexcept {
    if (interested(p) || p.queue_count)
        return;
    p.fetch_wanted = false;
    schedule(p);
}
// Reads the settings-proto/2 copy again once it changed: the favorites it holds, and whether a write may build on
// them. Without a current copy (none yet, or a new session) the favorites are fetched when something wants them.
void read_settings(ApplicationGifFavorites& p) noexcept {
    const u64 revision = application_frecency_settings_revision();
    if (p.settings_revision == revision)
        return;
    p.settings_revision = revision;
    const ConstSlice<u8> message = application_frecency_settings_message();
    FavoriteBank* bank = message.data ? decode(user_settings_proto_group(message, 2)) : nullptr;
    const bool current = application_frecency_settings_current();
    p.authoritative = bank && current;
    if (p.authoritative) {
        p.fetch_wanted = false;
        p.hover_retry_at = 0;
    } else if (application_frecency_settings_failed() || current) {
        // The GET failed, or its favorites cannot be read: a GIF hover asks again only after a hold, the picker
        // when it opens again.
        if (p.fetch_wanted) {
            mark_failure(p, utf8_literal("Couldn't load favorites. Try again."));
            p.fetch_wanted = false;
            p.hover_retry_at = clock_monotonic_milliseconds() + kHoverRetryHoldMs;
        }
    } else {
        p.fetch_wanted = true;
        p.failed = false;
    }
    if (bank)
        replace_bank(p, bank);
    else
        changed(p);
    schedule(p);
}
// The head change written on the copy's favorites; 0 when the copy already holds it.
u32 write(Slice<u8> output) noexcept {
    const auto* p = g_app.gif_favorites;
    if (!p || !p->queue_count || !p->bank)
        return 0;
    const auto& action = p->queue[0];
    if (favorite(*p, url(action)) == action.desired)
        return 0;
    const u32 index_bytes = gif_favorites_index_words(p->bank->entry_count) * static_cast<u32>(sizeof(u32));
    u8* index = index_bytes ? commit_pages<u8>(index_bytes) : nullptr;
    if (index_bytes && !index)
        return ~0u;
    const GifFavoriteMutation mutation{url(action),
                                       {action.src, action.src_bytes},
                                       action.width,
                                       action.height,
                                       0,
                                       action.format,
                                       action.desired ? GifFavoriteMutationKind::add : GifFavoriteMutationKind::remove};
    const auto written =
        gif_favorites_write_group({p->bank->group, p->bank->group_bytes}, mutation, {index, index_bytes}, output);
    dispose(index, index_bytes);
    return written.ok() ? written.bytes : ~0u;
}
// The answer to the save of the head change: it holds the change, or the change fails with a status.
void saved(FrecencySaveOutcome outcome) noexcept {
    auto* p = g_app.gif_favorites;
    if (!p || !broker_scope(*p) || !p->queue_count)
        return;
    read_settings(*p);
    const auto& action = p->queue[0];
    if (outcome == FrecencySaveOutcome::saved && favorite(*p, url(action)) == action.desired) {
        if (utf8_equal({p->failed_url, p->failed_url_bytes}, url(action)))
            p->failed_url_bytes = 0;
        drop_action(*p);
        p->failed = false;
        reset_value(&p->status);
    } else
        mark_failure(*p,
                     outcome == FrecencySaveOutcome::failed
                         ? utf8_literal("Couldn't confirm the change. Check your favorites.")
                     : outcome == FrecencySaveOutcome::rejected
                         ? utf8_literal("Couldn't update favorites. You may have reached the limit.")
                         : utf8_literal("Favorites changed on another device. Try again."),
                     true);
    schedule(*p);
    changed(*p);
}

bool open_interest(bool hover) noexcept {
    if (!account_online())
        return false;
    if (!g_app.gif_favorites) {
        g_app.gif_favorites = commit_pages<ApplicationGifFavorites>();
        if (!g_app.gif_favorites)
            return false;
    }
    auto& p = *g_app.gif_favorites;
    application_gif_favorites_synchronize();
    const bool became_visible = !interested(p);
    if (hover) {
        p.hovered = true;
        p.hover_scope = g_app.plugin_account_scope_serial;
        p.hover_channel = g_app.account_ui->active_channel_id;
        p.hover_epoch = g_app.load_trace.channel_epoch;
    } else {
        p.visible = true;
    }
    bool scheduled = false;
    if (!p.authoritative && !p.fetch_wanted && (!p.failed || became_visible)) {
        p.fetch_wanted = true;
        p.failed = false;
        reset_value(&p.status);
        scheduled = true;
    }
    schedule(p);
    if (became_visible || scheduled)
        changed(p);
    return broker_scope(p);
}
} // namespace
bool application_gif_favorites_open() noexcept {
    return open_interest(false);
}
void application_gif_favorites_set_visible(bool visible) noexcept {
    if (visible) {
        application_gif_favorites_open();
        return;
    }
    auto* p = g_app.gif_favorites;
    if (!p || !p->visible)
        return;
    p->visible = false;
    withdraw_unused_interest(*p);
    changed(*p);
}
void application_gif_favorites_set_hovered(bool hovered) noexcept {
    if (hovered && account_online() && g_app.account_ui->active_channel_id &&
        g_app.account_ui->active_channel_id == g_app.account_ui->chat_state.selected_channel_id &&
        application_channel_readable(g_app, g_app.account_ui->active_channel_id)) {
        open_interest(true);
        return;
    }
    auto* p = g_app.gif_favorites;
    if (!p || !p->hovered)
        return;
    p->hovered = false;
    p->hover_scope = p->hover_channel = p->hover_epoch = 0;
    withdraw_unused_interest(*p);
    changed(*p);
}
void application_gif_favorites_release() noexcept {
    auto* p = g_app.gif_favorites;
    if (!p)
        return;
    g_app.gif_favorites = nullptr;
    application_frecency_settings_want(&kWriter, 0);
    application_frecency_settings_save(&kWriter, 0);
    application_media_picker_favorites_changed();
    release_bank(p->bank);
    dispose(p->queue, kQueueCapacity * sizeof(FavoriteAction));
    dispose(p, sizeof(ApplicationGifFavorites));
}
void application_gif_favorites_synchronize() noexcept {
    auto* p = g_app.gif_favorites;
    if (!p)
        return;
    if (!broker_scope(*p)) {
        if (p->profile_id || p->self_user_id) {
            clear_scope(*p);
            p->profile_id = p->self_user_id = 0;
        }
        if (!account_online())
            return;
        broker_bind(*p);
        p->fetch_wanted = interested(*p);
    }
    if (p->hovered && !hover_current(*p)) {
        // The hover's source is gone (another account scope, channel or visit).
        p->hovered = false;
        p->hover_scope = p->hover_channel = p->hover_epoch = 0;
        withdraw_unused_interest(*p);
        changed(*p);
    }
    read_settings(*p);
}
ApplicationGifFavoritesView application_gif_favorites_view() noexcept {
    const auto* p = g_app.gif_favorites;
    if (!p || !broker_scope(*p))
        return {};
    return {p->bank ? ConstSlice<GifFavoriteRecord>{p->bank->records, p->bank->record_count}
                    : ConstSlice<GifFavoriteRecord>{},
            p->revision,
            p->data_revision,
            p->authoritative,
            p->fetch_wanted && (interested(*p) || p->queue_count),
            p->failed,
            p->status};
}
// The saved key for `key`: itself when an entry already uses it (an older
// save), else the official client's normalised form (signature parameters
// dropped from a Discord attachment URL).
static Utf8View saved_key(const ApplicationGifFavorites& p, Utf8View key, Slice<char> buffer) noexcept {
    if (!usable_text(key) || favorite(p, key))
        return key;
    const u32 bytes = gif_favorites_key(key, buffer);
    return bytes ? Utf8View{buffer.data, bytes} : key;
}
ApplicationGifFavoriteState application_gif_favorites_state(Utf8View key) noexcept {
    const auto* p = g_app.gif_favorites;
    if (!p || !broker_scope(*p))
        return {false, false, false, account_online()};
    char normal[kUrlBytes];
    key = saved_key(*p, key, {normal, kUrlBytes});
    bool pending = false;
    for (u32 i = 0; i < p->queue_count; ++i)
        if (utf8_equal(url(p->queue[i]), key)) {
            pending = true;
            break;
        }
    return {favorite(*p, key), pending,
            utf8_equal({p->failed_url, p->failed_url_bytes}, key) && p->failed_url_bytes, account_online() && !pending};
}
bool application_gif_favorites_toggle(Utf8View key, Utf8View src, u32 width, u32 height,
                                      GifFavoriteFormat format) noexcept {
    if (!usable_text(key) || !account_online() || src.bytes > kUrlBytes ||
        (src.bytes && !utf8_validate(src).valid))
        return false;
    const bool was_visible = g_app.gif_favorites && g_app.gif_favorites->visible;
    if (!g_app.gif_favorites && !application_gif_favorites_open())
        return false;
    auto& p = *g_app.gif_favorites;
    if (!was_visible)
        p.visible = false;
    application_gif_favorites_synchronize();
    if (!broker_scope(p))
        return false;
    char normal[kUrlBytes], source[kUrlBytes];
    key = saved_key(p, key, {normal, kUrlBytes});
    if (src.bytes) {
        const u32 source_bytes = gif_favorites_src(src, {source, kUrlBytes});
        if (!source_bytes)
            return false;
        src = {source, source_bytes};
        if (application_gif_favorites_image_src(src))
            format = GifFavoriteFormat::image;
    }
    const bool desired = !favorite(p, key);
    // Opaque or older saved entries can still be removed by their exact key.
    // Adding requires the catalog's supported source and representation.
    if (desired &&
        (!usable_text(src) || (format != GifFavoriteFormat::image && format != GifFavoriteFormat::video)))
        return false;
    for (u32 i = 0; i < p.queue_count; ++i)
        if (utf8_equal(url(p.queue[i]), key))
            return false;
    if (p.queue_count == kQueueCapacity) {
        mark_failure(p, utf8_literal("Too many changes at once. Try again in a moment."));
        changed(p);
        return false;
    }
    if (!p.queue) {
        p.queue = commit_pages<FavoriteAction>(sizeof(FavoriteAction) * kQueueCapacity);
        if (!p.queue) {
            mark_failure(p, utf8_literal("Couldn't update favorites. Try again."));
            changed(p);
            return false;
        }
    }
    auto& action = p.queue[p.queue_count++];
    copy_bytes(action.url, key.data, key.bytes);
    action.url_bytes = key.bytes;
    copy_bytes(action.src, src.data, src.bytes);
    action.src_bytes = src.bytes;
    action.width = width;
    action.height = height;
    action.format = format;
    action.desired = desired;
    p.failed = false;
    reset_value(&p.status);
    if (utf8_equal({p.failed_url, p.failed_url_bytes}, key))
        p.failed_url_bytes = 0;
    schedule(p);
    changed(p);
    return true;
}
} // namespace maicord::app_detail
