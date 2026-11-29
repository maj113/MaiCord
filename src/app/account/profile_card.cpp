// The profile card code the popout and the DM panel share: the seed, the Commands, the application icons and the
// bio's spoilers and links.
#include "profile.hpp"
#include "account_presentation.hpp"
#include "account_ui_runtime.hpp"
#include "../shell/content_input.hpp"
#include "../shell/overlay_input.hpp"
#include "../shell/state.hpp"
#include "maicord/app/account/account_module_api.hpp"
#include "maicord/core/decimal.hpp"
#include "maicord/core/utf.hpp"
#include "maicord/render/d3d11/renderer.hpp"
#include "maicord/render/text/renderer_text_storage.hpp"
#include "maicord/ui/chat/messages/text_presentation.hpp"

namespace maicord::app_detail {
namespace {
// The spoiler or link of the bio of `s` under the point, as the renderer published it (message id zero).
bool bio_hit(const ProfileScene& s, UiPoint point, MessageTextSemantic* hit) noexcept {
    const auto* text = g_app.renderer.content_text;
    const auto* bio = ui_widget_manager_layout_node(s.widgets, s.bio_widget);
    if (!text || !bio || !ui_rect_contains(bio->rectangle, point.x, point.y))
        return false;
    for (u32 i = text->content_hit_region_count; i > 0; --i) {
        const auto& r = text->content_hit_regions[i - 1];
        if (point.x < r.left || point.x >= r.right || point.y < r.top || point.y >= r.bottom ||
            r.semantic_index >= text->content_semantic_count)
            continue;
        const auto& semantic = text->content_semantics[r.semantic_index];
        if (!semantic.message_id && (semantic.kind == MessageMarkdownSemanticKind::spoiler ||
                                     semantic.kind == MessageMarkdownSemanticKind::link)) {
            *hit = semantic;
            return true;
        }
    }
    return false;
}
} // namespace

void application_profile_seed(UserProfile* d, u64 user, u64 guild) noexcept {
    const auto assign = [](auto* to, Utf8View from) noexcept {
        to->bytes = static_cast<u16>(minimum<u32>(sizeof(to->data), from.bytes));
        copy_bytes(to->data, from.data, to->bytes);
    };
    const auto& ui = *g_app.account_ui;
    user_profile_reset(d);
    d->user_id = user;
    d->guild_id = guild;
    if (const auto* u = user_store_find(ui.user_store, user)) {
        assign(&d->display_name, user_store_name(ui.user_store, *u));
        assign(&d->username, user_store_username(ui.user_store, *u));
        assign(&d->avatar, user_store_avatar_hash(*u));
    }
    if (const auto* member = guild_member_store_find(ui.guild_member_store, guild, user)) {
        assign(&d->nickname, guild_member_store_nickname(*member));
        // The member's cached roles show while the profile loads and stay if its fetch fails.
        const auto held = guild_member_store_role_ids(ui.guild_member_store, *member);
        d->role_count = static_cast<u16>(minimum<u32>(held.count, sizeof(d->roles) / sizeof(d->roles[0])));
        copy_bytes(d->roles, held.data, d->role_count * sizeof(u64));
    }
    if (const auto* a = user_appearance_find(ui.user_store.appearance, user))
        user_appearance_expand(*a, &d->user_appearance);
    if (const auto* a = guild ? user_appearance_find(ui.user_store.appearance, user, guild) : nullptr)
        user_appearance_expand(*a, &d->guild_appearance);
}
bool profile_commands_resolve(ProfileCommandSet* set, ProfileScene* scene, const UserProfile& profile,
                              u64 loaded_at) noexcept {
    const u64 channel = g_app.account_ui->chat_state.selected_channel_id;
    const u32 revision = application_commands_catalog_revision();
    const bool same_source = set->user == profile.user_id && set->loaded_at == loaded_at && set->channel == channel;
    if (same_source && set->settled && set->revision == revision)
        return false;
    u64 before[kProfileCommandMaximum];
    const u32 before_count = same_source ? set->count : ~0u;
    for (u32 i = 0; same_source && i < set->count; ++i)
        before[i] = set->commands[i].id;
    set->user = profile.user_id;
    set->loaded_at = loaded_at;
    set->channel = channel;
    set->revision = revision;
    set->application = profile.application_id;
    set->count = 0;
    // An app may register 100 global commands, more in servers. Surfaces
    // resolve one at a time on the UI thread, so they share this scratch.
    static ApplicationRootCommand roots[128];
    bool loading = false;
    const bool wanted =
        loaded_at && profile.user_appearance.bot && profile.application_id && profile.popular_command_count && channel;
    const u32 found =
        wanted ? application_commands_for_application(channel, profile.application_id, {roots, 128}, &loading) : 0;
    set->settled = !wanted || (!loading && g_app.account_ui->active_channel_id == channel);
    for (u32 i = 0; i < profile.popular_command_count && set->count < kProfileCommandMaximum; ++i)
        for (u32 k = 0; k < found; ++k) {
            const auto& root = roots[k];
            if (root.command_id != profile.popular_commands[i])
                continue;
            if (!root.nsfw && !root.subcommands && root.name.bytes) {
                const u32 n = set->count++;
                auto& name = set->names[n];
                auto& description = set->descriptions[n];
                name.bytes = static_cast<u16>(utf8_copy_truncated(name.data, root.name));
                description.bytes = static_cast<u16>(utf8_copy_truncated(description.data, root.description));
                set->commands[n] = {root.command_id, name.view(), description.view()};
            }
            break;
        }
    // The scene views only this set, so an early return above leaves its view current.
    scene->commands = {set->commands, set->count};
    // Only a different list lays the surface out again (an index still on its
    // way asks each frame without moving anything).
    bool changed = set->count != before_count;
    for (u32 i = 0; !changed && i < set->count; ++i)
        changed = set->commands[i].id != before[i];
    return changed;
}
void profile_application_remember(ProfileApplicationCache& cache, ProfileScene& scene, u64 id,
                                  const Utf8View& icon) noexcept {
    ProfileApplication* slot = nullptr;
    for (u32 i = 0; i < cache.count && !slot; ++i)
        if (cache.entries[i].id == id)
            slot = &cache.entries[i];
    if (!slot) {
        if (cache.count < kProfileApplicationCapacity)
            slot = &cache.entries[cache.count++];
        else {
            slot = &cache.entries[cache.next];
            cache.next = (cache.next + 1) % kProfileApplicationCapacity;
        }
    }
    slot->id = id;
    slot->icon.bytes = static_cast<u16>(icon.bytes <= sizeof(slot->icon.data) ? icon.bytes : 0);
    copy_bytes(slot->icon.data, icon.data, slot->icon.bytes);
    scene.applications = cache.view();
}
bool profile_application_missing(const ProfileApplicationCache& cache, const ProfileScene& scene) noexcept {
    for (u32 i = 0; i < scene.missing_icon_count; ++i)
        if (!profile_application_known(cache, scene.missing_icons[i]))
            return true;
    return false;
}
RestClientSubmitResult profile_application_request(ProfileApplicationCache& cache, ProfileScene& scene, u64 user,
                                                   u64 request_id) noexcept {
    char ids[kUserActivityMaximum * 21];
    u32 used = 0;
    cache.asked_count = 0;
    for (u32 i = 0; i < scene.missing_icon_count; ++i) {
        const u64 id = scene.missing_icons[i];
        if (profile_application_known(cache, id))
            continue;
        if (used)
            ids[used++] = ',';
        used += decimal_write(ids + used, id);
        cache.asked[cache.asked_count++] = id;
    }
    const auto result = account_module_profile_get(g_app.account.instance, user, 0, request_id, 5, {ids, used});
    if (!result.ok() && result.error != RestClientSubmitError::busy)
        profile_application_answer(cache, scene, {}, {});
    return result;
}
bool profile_application_answer(ProfileApplicationCache& cache, ProfileScene& scene,
                                const RestClientResponse& response, Utf8View body) noexcept {
    struct Batch {
        ProfileApplicationCache* cache;
        ProfileScene* scene;
    } batch{&cache, &scene};
    const auto visit = [](void* context, u64 id, Utf8View icon) noexcept {
        auto& b = *static_cast<Batch*>(context);
        for (u32 i = 0; i < b.cache->asked_count; ++i)
            if (b.cache->asked[i] == id)
                profile_application_remember(*b.cache, *b.scene, id, icon);
    };
    if (response.error == RestClientError::none && response.status_code == 200)
        user_activity_applications_decode(body, {g_app.account_ui->profile_decode.structurals, 16384}, visit, &batch);
    // Unknown or failed IDs are not asked for again this session; a rate limit tries again later.
    const bool limited = response.status_code == 429;
    for (u32 i = 0; !limited && i < cache.asked_count; ++i)
        if (!profile_application_known(cache, cache.asked[i]))
            profile_application_remember(cache, scene, cache.asked[i], {});
    cache.asked_count = 0;
    return limited;
}
bool application_profile_bio_pointer(ProfileScene* s, UiButtonPointerEvent event, UiPoint point) noexcept {
    if (event == UiButtonPointerEvent::cancel) {
        s->bio_pressed = 0;
        return false;
    }
    if (event != UiButtonPointerEvent::press && event != UiButtonPointerEvent::release)
        return false;
    MessageTextSemantic hit{};
    const bool over = bio_hit(*s, point, &hit);
    if (event == UiButtonPointerEvent::press) {
        if (!over)
            return false;
        s->bio_pressed = hit.source_offset + 1;
        window_capture_pointer(g_app.window);
        return true;
    }
    if (!s->bio_pressed)
        return false;
    const u32 pressed = s->bio_pressed;
    s->bio_pressed = 0;
    application_release_capture();
    if (!over || hit.source_offset + 1 != pressed)
        return true;
    if (hit.kind == MessageMarkdownSemanticKind::spoiler && s->bio_revealed_count < 64) {
        s->bio_revealed[s->bio_revealed_count++] = hit.source_offset;
        profile_scene_layout(s, application_viewport_dips(), true);
        if (refresh_account_text(true) && g_app.window)
            application_request_frame();
    } else if (hit.kind == MessageMarkdownSemanticKind::link) {
        const auto source = s->profile->guild_bio.bytes ? s->profile->guild_bio.view() : s->profile->bio.view();
        if (hit.source_offset + hit.source_bytes <= source.bytes)
            application_open_content_url({source.data + hit.source_offset, hit.source_bytes});
    }
    return true;
}
} // namespace maicord::app_detail
