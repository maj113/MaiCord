#include "page_common.hpp"
#include "maicord/core/deadline.hpp"
#include "maicord/core/memory.hpp"
#include "maicord/core/scratch_pages.hpp"

namespace maicord::app_detail::server_settings {
namespace {

inline const GuildRecord* guild() noexcept { return chat_state_store_find_guild(state(), owner->guild_id); }
// The custom invite link shows only to administrators.
bool link_admin() noexcept {
    return owner->access.owner || permission_has(owner->access.permissions, kPermissionAdministrator);
}
bool vanity_feature() noexcept { return guild_features() & guild_feature_vanity_url; }
Utf8View stored_banner() noexcept {
    const auto* g = guild();
    return g ? chat_state_store_guild_banner_hash(*g) : Utf8View{};
}
Utf8View stored_splash() noexcept {
    const auto* record = guild_details();
    return record ? guild_detail_store_splash(*record) : Utf8View{};
}
GuildBoostDraft stored() noexcept {
    const auto* record = guild_details();
    return {GuildProfileImageEdit::keep, GuildProfileImageEdit::keep,
            record && record->premium_progress_bar_enabled};
}
bool vanity_dirty() noexcept {
    const auto& p = *owner;
    const auto text = editor_text(editor_vanity);
    return p.vanity_loaded && !(text.bytes == p.vanity_base_bytes && bytes_equal(text.data, p.vanity_base, text.bytes));
}
bool guild_dirty() noexcept { return !guild_boost_equal(owner->boost_base, owner->boost_draft); }

void release_boost_images() noexcept {
    auto& p = *owner;
    release_picked(&p.banner);
    release_picked(&p.splash);
    release_uri(&p.banner_uri, &p.banner_uri_bytes);
    release_uri(&p.splash_uri, &p.splash_uri_bytes);
}
void load() noexcept {
    auto& p = *owner;
    release_boost_images();
    p.boost_base = p.boost_draft = stored();
    p.boost_echo_until = 0;
    p.vanity_error = false;
    set_editor(editor_vanity, {p.vanity_base, p.vanity_base_bytes});
}

void image_rows(Bank& bank, u64 id, u64 remove_id, Text label, Text description, u64 feature, Text level,
                GuildProfileImageEdit edit, const Picked& picked, bool stored_image, Utf8View* chip) noexcept {
    const bool unlocked = guild_features() & feature;
    const bool allowed = editable() && can_manage_guild();
    *chip = unlocked ? utf8_literal("Unlocked") : text_view(level);
    push_choices(id, label,
                 edit == GuildProfileImageEdit::remove ? Text("Removed when you save.")
                                                       : Text(picked_text(bank, picked, description)),
                 UiSettingsControlKind::action, allowed && unlocked && connected(), {chip, 1}, 0,
                 unlocked ? "Upload Background" : "Unlock with Boosting");
    const bool shown = edit == GuildProfileImageEdit::replace || (stored_image && edit == GuildProfileImageEdit::keep);
    if (shown)
        push_action(remove_id, "Remove", {},
                    edit == GuildProfileImageEdit::replace && !stored_image ? "Discard" : "Remove", allowed,
                    {UiSettingsVariant::standard, ui_settings_presentation_compact, kUiSettingsNoDefault});
}

void project(Bank& bank) noexcept {
    auto& p = *owner;
    auto& d = p.boost_draft;
    const bool edit = editable() && can_manage_guild();
    push_toggle(control_progress_bar, "Show Boost progress bar",
                "The bar shows Boost progress at the top of the channel list, under the server name or banner.",
                edit, d.progress_bar);
    static Utf8View chips[2];
    image_rows(bank, control_banner, control_banner_remove, "Server Banner Background",
               "This image will display at the top of your channels list. The recommended minimum size is 960x540 and "
               "recommended aspect ratio is 16:9.",
               guild_feature_banner, "LVL 2", d.banner, p.banner, stored_banner().bytes != 0, &chips[0]);
    image_rows(bank, control_splash, control_splash_remove, "Server Invite Background",
               "This image will display when your server invite is viewed in a browser, as well as in invite "
               "confirmation screens and Server Onboarding. The recommended minimum size is 1920x1080 and "
               "recommended aspect ratio is 16:9.",
               guild_feature_invite_splash, "LVL 1", d.splash, p.splash, stored_splash().bytes != 0, &chips[1]);
    if (!link_admin()) return;
    push_category(control_vanity_category, "Custom Invite Link",
                  "A short invite link of your own that anyone can use to join. The server needs at least one text "
                  "channel that every member can see.");
    if (!vanity_feature()) {
        push_notice("A custom invite link needs boost level 3.", "Unlock with Boosting");
        return;
    }
    if (p.vanity_failed) {
        push_error("Couldn't load the custom invite link", {}, "Try again");
        return;
    }
    if (!p.vanity_loaded) {
        push_loading("Loading the link…");
        return;
    }
    const u32 start = bank.used;
    bank.add("https://discord.gg/");
    bank.add(editor_text(editor_vanity));
    if (p.vanity_base_bytes) {
        bank.add(" · ");
        bank.number(p.vanity_uses);
        bank.add(text_view(p.vanity_uses == 1 ? " use" : " uses"));
    }
    push_editor(control_vanity, "Invite URL", bank.since(start), UiSettingsControlKind::edit, edit, editor_vanity, {});
    if (p.vanity_error)
        push_row(control_notice, guild_vanity_error_text(p.vanity_error_code), {}, UiSettingsControlKind::error, true,
                 false, {}, {UiSettingsVariant::critical, 0, kUiSettingsNoDefault});
    if (p.vanity_base_bytes)
        push_action(control_vanity_remove, "Remove Custom Invite Link", {}, "Remove", edit,
                    {UiSettingsVariant::critical, ui_settings_presentation_compact, kUiSettingsNoDefault});
}

void activate(const SettingsLayerActivation& activation) noexcept {
    auto& p = *owner;
    if (!can_manage_guild()) return;
    auto& d = p.boost_draft;
    const u64 id = activation.value.target.control_id;
    if (id == control_progress_bar) {
        d.progress_bar = activation.value.checked;
        animate_toggle(activation);
    } else if (id == control_banner && (guild_features() & guild_feature_banner)) {
        start_pick(Pick::banner);
        return;
    } else if (id == control_splash && (guild_features() & guild_feature_invite_splash)) {
        start_pick(Pick::splash);
        return;
    } else if (id == control_banner_remove || id == control_splash_remove) {
        const bool banner = id == control_banner_remove;
        release_picked(banner ? &p.banner : &p.splash);
        release_uri(banner ? &p.banner_uri : &p.splash_uri, banner ? &p.banner_uri_bytes : &p.splash_uri_bytes);
        const bool stored_image = (banner ? stored_banner() : stored_splash()).bytes != 0;
        (banner ? d.banner : d.splash) = stored_image ? GuildProfileImageEdit::remove : GuildProfileImageEdit::keep;
    } else if (id == control_vanity_remove && link_admin() && p.vanity_loaded) {
        set_editor(editor_vanity, {});
        p.vanity_error = false;
    } else return;
    repaint();
}

bool dirty() noexcept { return guild_dirty() || vanity_dirty(); }

bool can_save() noexcept {
    return can_manage_guild() && dirty() && (!vanity_dirty() || (link_admin() && vanity_feature()));
}

// The vanity PATCH first; the guild PATCH follows only when it succeeded.
Op next_save() noexcept {
    return vanity_dirty() && link_admin() ? Op::vanity_update : guild_dirty() ? Op::boost_update : Op::none;
}

bool reconcile(u64 now) noexcept {
    auto& p = *owner;
    const auto current = stored();
    if (p.boost_echo_until) {
        if (current.progress_bar == p.boost_base.progress_bar || deadline_due(now, p.boost_echo_until))
            p.boost_echo_until = 0;
        return false;
    }
    if (current.progress_bar == p.boost_base.progress_bar || mutation_pending() || guild_dirty())
        return false;
    p.boost_base.progress_bar = p.boost_draft.progress_bar = current.progress_bar;
    return true;
}

// The custom invite link is read once per settings visit.
bool ensure_data() noexcept {
    auto& p = *owner;
    return link_admin() && request_read(p.vanity_requested, p.vanity_failed, Op::vanity_get);
}

void notice_action() noexcept {
    auto& p = *owner;
    if (!p.vanity_failed) return;
    p.vanity_requested = false;
    if (!busy() && connected()) ensure_data();
}

}

void release_uri(u8** uri, u32* bytes) noexcept {
    if (*uri) pages_release(*uri);
    *uri = nullptr;
    *bytes = 0;
}

bool file_uri(const Picked& picked, u8** uri, u32* bytes) noexcept {
    if (*uri) return true;
    const auto kind = picked.info.source_kind;
    const u32 size = guild_image_data_uri_bytes(kind, picked.bytes);
    auto* made = size ? static_cast<u8*>(commit_pages(size)) : nullptr;
    if (!made || guild_image_write_data_uri(kind, {picked.data, picked.bytes}, {made, size}) != size) {
        if (made) pages_release(made);
        return false;
    }
    *uri = made;
    *bytes = size;
    return true;
}

bool image_uri(GuildImageProfile profile, const Picked& picked, u8** uri, u32* bytes) noexcept {
    if (*uri) return true;
    const u32 size = guild_image_data_uri_bytes(picked.info.kind, picked.info.bytes);
    auto* made = size ? static_cast<u8*>(commit_pages(size)) : nullptr;
    GuildImageInfo info{};
    if (!made || !application_guild_image_probe(profile, {picked.data, picked.bytes}, &info, {made, size})) {
        if (made) pages_release(made);
        return false;
    }
    *uri = made;
    *bytes = size;
    return true;
}

void boost_vanity_loaded(const GuildAdminVanity* vanity) noexcept {
    auto& p = *owner;
    p.vanity_loaded = vanity != nullptr;
    p.vanity_failed = vanity == nullptr;
    if (!vanity) return;
    const bool keep_draft = p.page == Page::boost_perks && vanity_dirty();
    copy_bytes(p.vanity_base, vanity->code, vanity->code_bytes);
    p.vanity_base_bytes = vanity->code_bytes;
    p.vanity_uses = vanity->uses;
    if (!keep_draft) set_editor(editor_vanity, {p.vanity_base, p.vanity_base_bytes});
}

bool boost_vanity_patch(GuildSettingsPatch* patch) noexcept {
    if (!link_admin() || !vanity_dirty()) return false;
    reset_value(patch);
    patch->fields = guild_settings_patch_vanity;
    patch->vanity_code = editor_text(editor_vanity);
    return true;
}

bool boost_guild_patch(GuildSettingsPatch* patch) noexcept {
    auto& p = *owner;
    const auto& d = p.boost_draft;
    if ((d.banner == GuildProfileImageEdit::replace &&
         !image_uri(GuildImageProfile::banner, p.banner, &p.banner_uri, &p.banner_uri_bytes)) ||
        (d.splash == GuildProfileImageEdit::replace && !file_uri(p.splash, &p.splash_uri, &p.splash_uri_bytes)))
        return false;
    if (!guild_boost_patch(d, stored_banner(), stored_splash(),
                           {reinterpret_cast<const char*>(p.banner_uri), p.banner_uri_bytes},
                           {reinterpret_cast<const char*>(p.splash_uri), p.splash_uri_bytes}, patch))
        return false;
    if (d.banner == GuildProfileImageEdit::replace)
        patch->banner_original = {p.banner.data, p.banner.bytes};
    if (d.splash == GuildProfileImageEdit::replace)
        patch->splash_original = {p.splash.data, p.splash.bytes};
    return true;
}

void boost_saved(Op op, bool ok, const Utf8View& body, u64 now) noexcept {
    auto& p = *owner;
    if (op == Op::vanity_update) {
        if (ok) {
            GuildAdminVanity vanity{};
            const auto text = editor_text(editor_vanity);
            if (guild_admin_decode_vanity(body, {p.scratch, kScratchUnits}, &vanity).ok()) {
                copy_bytes(p.vanity_base, vanity.code, vanity.code_bytes);
                p.vanity_base_bytes = vanity.code_bytes;
                p.vanity_uses = vanity.uses;
            } else {
                copy_bytes(p.vanity_base, text.data, text.bytes);
                p.vanity_base_bytes = static_cast<u8>(text.bytes);
            }
            set_editor(editor_vanity, {p.vanity_base, p.vanity_base_bytes});
            p.vanity_error = false;
        } else {
            p.vanity_error = true;
            p.vanity_error_code = body.bytes ? guild_asset_error_code(body, {p.scratch, kScratchUnits}) : 0;
        }
        return;
    }
    if (!ok) return;
    release_boost_images();
    p.boost_draft.banner = p.boost_draft.splash = GuildProfileImageEdit::keep;
    p.boost_base = p.boost_draft;
    p.boost_echo_until = deadline_after(now, kEchoMs);
}

#if defined(MAICORD_TOUCH_SHELL)
void boost_overview_load() noexcept {
    auto& p = *owner;
    p.boost_base = p.boost_draft = stored();
    p.boost_echo_until = 0;
}
bool boost_overview_dirty() noexcept { return can_manage_guild() && guild_dirty(); }
bool boost_overview_bar() noexcept { return owner->boost_draft.progress_bar; }
void boost_overview_set_bar(bool shown) noexcept { owner->boost_draft.progress_bar = shown; }
#endif

const PageOps kBoostPage{load,      project,   activate,    nullptr,       dirty,  can_save,
                         next_save, reconcile, ensure_data, notice_action, nullptr};

}
