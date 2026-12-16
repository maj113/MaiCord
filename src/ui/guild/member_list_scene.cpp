#include "maicord/ui/account/profile_appearance.hpp"
#include "maicord/core/hash.hpp"
#include "maicord/ui/guild/member_list_scene.hpp"
#include "maicord/ui/account/profile_media.hpp"
#include "maicord/model/guild/thread_member_store.hpp"
#include "maicord/core/memory.hpp"
#include "maicord/core/decimal.hpp"
#include "maicord/core/utf.hpp"
#include "maicord/model/chat/chat_state.hpp"
#include "maicord/model/guild/member_store.hpp"
#include "maicord/model/user/private_channel_store.hpp"
#include "maicord/ui/plugins/slots.hpp"
#include "maicord/ui/core/scene.hpp"
#include "maicord/ui/widgets/activity_status.hpp"
#include "maicord/ui/chat/messages/scene.hpp"
#if defined(MAICORD_TOUCH_SHELL)
#include "maicord/ui/chat/channel_details_scene.hpp"
#endif

namespace maicord {
namespace {

inline constexpr u32 kMemberListRootId = 1;
#if defined(MAICORD_TOUCH_SHELL)
// The details page's lead (channel_details_scene.hpp): keyed apart from the rows (2 + index * 4 + part).
inline constexpr u32 kMemberListLeadId = ~0u;
#endif

UiLayoutStyle row_style(float row_height) noexcept {
    UiLayoutStyle style = ui_layout_style();
    style.width = ui_layout_fill();
    style.height = ui_layout_fixed(row_height);
    style.horizontal_alignment = UiLayoutAlignment::stretch;
    return style;
}

UiLayoutStyle avatar_style() noexcept {
    UiLayoutStyle style = ui_layout_style();
    style.width = ui_layout_fixed(32.0f);
    style.height = ui_layout_fixed(32.0f);
    style.margin = UiInsets{8.0f, 6.0f, 0.0f, 0.0f};
    return style;
}

UiLayoutStyle label_style() noexcept {
    UiLayoutStyle style = ui_layout_style();
    style.width = ui_layout_fill();
    style.height = ui_layout_fill();
    style.margin = UiInsets{50.0f, 8.0f, 18.0f, 8.0f};
    style.flags = static_cast<u16>(ui_layout_node_visible | ui_layout_node_text_content);
    return style;
}

UiLayoutStyle group_label_style() noexcept {
    UiLayoutStyle style = label_style();
    style.margin = UiInsets{8.0f, 9.0f, 8.0f, 9.0f};
    return style;
}

UiLayoutStyle status_style() noexcept {
    UiLayoutStyle style = ui_layout_style();
    style.width = ui_layout_fixed(10.0f);
    style.height = ui_layout_fixed(10.0f);
    style.margin = UiInsets{31.0f, 28.0f, 0.0f, 0.0f};
    return style;
}

#if defined(MAICORD_TOUCH_SHELL)
// The details page's table rows (DiscordMobileRef.md §2.3, capture 14): a card kUiTouchCardMargin inside the page's
// sides, the avatar in the row's icon box with the status dot on its lower right as on the desktop row, the name and
// status lines from the label inset, and the row's trailing badge (a plugin's) as far from the card's edge as the rule
// for a row's ends puts a line of text (ui_touch_row_inset); a heading is a group title kUiTouchGroupGap above its
// card, which leaves the card above it a gap.
constexpr float kTouchAvatarLeft = kUiTouchCardMargin + ui_touch_row_inset(kUiTouchRowHeight, kUiTouchRowIconBox);
constexpr float kTouchAvatarTop = ui_touch_row_inset(kUiTouchRowHeight, kUiTouchRowIconBox);
constexpr float kTouchLabelInset = (kUiTouchRowHeight - 28.f) * .5f;
constexpr float kTouchLabelEnd = kUiTouchCardMargin + ui_touch_row_inset(kUiTouchRowHeight, kUiTouchLabelLine);

UiLayoutStyle touch_avatar_style() noexcept {
    UiLayoutStyle style = avatar_style();
    style.width = style.height = ui_layout_fixed(kUiTouchRowIconBox);
    style.margin = UiInsets{kTouchAvatarLeft, kTouchAvatarTop, 0.0f, 0.0f};
    return style;
}

UiLayoutStyle touch_label_style() noexcept {
    UiLayoutStyle style = label_style();
    style.margin = UiInsets{kUiTouchCardMargin + kUiTouchRowLabelInset, kTouchLabelInset, kTouchLabelEnd,
                            kTouchLabelInset};
    return style;
}

UiLayoutStyle touch_group_label_style() noexcept {
    UiLayoutStyle style = label_style();
    style.margin = UiInsets{kUiTouchCardMargin, kUiTouchRowHeight - kUiTouchLabelLine - kUiTouchGroupGap,
                            kUiTouchCardMargin, kUiTouchGroupGap};
    return style;
}

UiLayoutStyle touch_status_style() noexcept {
    UiLayoutStyle style = status_style();
    style.margin = UiInsets{kTouchAvatarLeft + 23.0f, kTouchAvatarTop + 22.0f, 0.0f, 0.0f};
    return style;
}
#endif

MemberListSceneResult failure(const MemberListScene* scene, MemberListSceneError error) noexcept {
    return MemberListSceneResult{error, scene->first, scene->count, scene->scroll_dips, false};
}

float clamp_scroll(const MemberListView& source, const UiRect& viewport,
                   float requested, float row_height) noexcept {
    const float content = static_cast<float>(member_list_view_count(source)) * row_height;
    const float maximum_scroll = maximum(0.0f, content - ui_rect_height(viewport));
    return minimum(maximum(requested, 0.0f), maximum_scroll);
}

UiVirtualRange member_virtual_range(u32 count, float scroll, float viewport_height, float row_height) noexcept {
    if (count == 0 || viewport_height <= 0.0f) return UiVirtualRange{};
    const u32 first_visible = minimum(count - 1, static_cast<u32>(scroll / row_height));
    const u32 first =
        first_visible > kMemberListSceneOverscanRows ? first_visible - kMemberListSceneOverscanRows : 0;
    const float visible_rows_f = viewport_height / row_height;
    const u32 visible_rows = static_cast<u32>(visible_rows_f) + 2u;
    const u32 requested = visible_rows + kMemberListSceneOverscanRows * 2u;
    return UiVirtualRange{first, minimum(requested, count - first),
                          static_cast<float>(first) * row_height - scroll};
}

void clear_materialization(MemberListScene* scene) noexcept {
    scene->source = nullptr;
    scene->members = nullptr;
    scene->users = nullptr;
    scene->state = nullptr;
    scene->source_revision = 0;
    scene->source_count = 0;
    scene->first = 0;
    scene->count = 0;
    scene->active = false;
    ui_widget_manager_reset(&scene->widgets);
    member_media_cache_reset(scene->media_cache);
}

bool source_current(const MemberListView* source,
                    const GuildMemberStore* members, const UserStore* users,
                    const ChatStateStore* state) noexcept {
    if (!source) return true;
    if (source->source_user_revision != users->revision ||
        source->source_permission_mutations != state->permission_mutations ||
        (source->guild_id && source->source_member_revision != members->revision)) return false;
    return !source->thread_mode || (source->source_threads &&
        source->source_thread_revision == source->source_threads->revision &&
        source->source_thread_generation == source->source_threads->generation &&
        thread_member_store_owns(*source->source_threads, source->guild_id, source->list_id));
}

} // namespace

bool member_list_scene_initialize(MemberListScene* scene, Slice<MemberListRowWidget> rows,
                                  Slice<UiWidget> widgets, Slice<UiLayoutNode> layout_nodes) noexcept {
    reset_value<MemberListScene>(scene);
    scene->focused_source_index = kUiListNoSelection;
    scene->rows = rows;
    return ui_widget_manager_initialize(&scene->widgets, widgets, layout_nodes);
}

MemberListSceneResult member_list_scene_update(MemberListScene* scene,
                                               const MemberListView* source,
                                               const GuildMemberStore* members,
                                               const UserStore* users,
                                               const ChatStateStore* state, const UiRect& viewport,
                                               float requested_scroll_dips) noexcept {
    if (!source || !ui_rect_has_area(viewport)) {
        const bool changed =
            scene->active || scene->source != source || scene->members != members ||
            scene->users != users || scene->state != state ||
            scene->source_revision != (source ? source->revision : 0) ||
            scene->source_count != (source ? member_list_view_count(*source) : 0) ||
            !ui_rect_equal(scene->viewport, viewport) || !source_current(source, members, users, state);
        if (!changed) return MemberListSceneResult{MemberListSceneError::none, 0, 0, 0.f, false};
        clear_materialization(scene);
        // Remember the hidden publication without retaining materialized rows.
        // A repeated synchronization need not reset handles or renew interest.
        scene->source = source;
        scene->members = members;
        scene->users = users;
        scene->state = state;
        scene->source_revision = source ? source->revision : 0;
        scene->source_count = source ? member_list_view_count(*source) : 0;
        scene->scroll_dips = 0;
        scene->viewport = viewport;
        if (scene->viewport_changed) scene->viewport_changed();
        return MemberListSceneResult{MemberListSceneError::none, 0, 0, 0.0f, true};
    }
    const float row_height = member_list_scene_row_height(*scene);
#if defined(MAICORD_TOUCH_SHELL)
    // The details page's lead scrolls above the rows and a card's gap follows them; the rows scroll by the page's
    // offset less the lead, and the first materialized row follows a spacer as tall as the lead.
    const MemberListRow* head = scene->details ? member_list_view_row(*source, 0) : nullptr;
    const float lead = scene->details ? ui_channel_details_lead(*scene->details, !head || head->kind == MemberListRowKind::member) : 0.f;
    const float tail = scene->details ? kUiTouchCardGap : 0.f;
    const float scroll = clamp_scroll(*source, {viewport.left, viewport.top, viewport.right, viewport.bottom - lead - tail},
                                      requested_scroll_dips, row_height);
    const UiVirtualRange range = member_virtual_range(member_list_view_count(*source), maximum(0.f, scroll - lead),
                                                      ui_rect_height(viewport), row_height);
    const float spacer = range.first ? 0.f : lead;
#else
    const float scroll = clamp_scroll(*source, viewport, requested_scroll_dips, row_height);
    const UiVirtualRange range =
        member_virtual_range(member_list_view_count(*source), scroll, ui_rect_height(viewport), row_height);
    constexpr float spacer = 0.f;
#endif
    const u32 required_widgets = 1 + (spacer > 0) + range.count * kMemberListWidgetsPerRow;
    if (range.count > scene->rows.count &&
        (!scene->row_storage || !ui_virtual_row_storage_grow(scene->row_storage, range.count)))
        return failure(scene, MemberListSceneError::capacity);
    if (scene->row_storage)
        scene->rows = ui_virtual_row_storage_rows<MemberListRowWidget>(*scene->row_storage);
    if (range.count > scene->rows.count || !ui_widget_manager_reserve(&scene->widgets, required_widgets))
        return failure(scene, MemberListSceneError::capacity);
    const GuildMemberStatus self_status =
        scene->self_presence ? static_cast<GuildMemberStatus>(*scene->self_presence) : GuildMemberStatus::unknown;
    const bool retained = scene->active && scene->source == source &&
                          scene->members == members && scene->users == users && scene->state == state &&
                          scene->source_revision == source->revision && scene->first == range.first &&
                          scene->materialized_self_status == self_status &&
                          scene->count == range.count && scene->source_count == member_list_view_count(*source) &&
                          source_current(source, members, users, state) &&
                          (!source->authoritative || !source->source_members ||
                           source->source_member_revision == source->source_members->revision)
#if defined(MAICORD_TOUCH_SHELL)
                          && scene->touch_rows == (scene->details != nullptr) && scene->lead == lead
#endif
        ;
#if defined(MAICORD_TOUCH_SHELL)
    const float local_scroll =
        maximum(0.0f, scroll - lead + spacer - static_cast<float>(range.first) * row_height);
#else
    const float local_scroll =
        maximum(0.0f, scroll - static_cast<float>(range.first) * row_height);
#endif
    if (retained) {
        if (ui_rect_equal(scene->viewport, viewport) && scene->scroll_dips == scroll)
            return MemberListSceneResult{MemberListSceneError::none, range.first, range.count, scroll, false};
        // Only the rebuild below writes layout specifications, so the measured sizes are current.
        const UiWidget* root = ui_widget_manager_resolve(scene->widgets, scene->root);
        if (!root ||
            !ui_widget_manager_set_scroll(&scene->widgets, scene->root, UiPoint{0.0f, local_scroll}) ||
            !ui_widget_manager_layout_rectangle(&scene->widgets, viewport, true).ok())
            return failure(scene, MemberListSceneError::layout);
        scene->viewport = viewport;
        scene->scroll_dips = scroll;
        ++scene->layout_passes;
        if (scene->viewport_changed) scene->viewport_changed();
        return MemberListSceneResult{MemberListSceneError::none, range.first, range.count, scroll, true};
    }

    u64 restore_focus = scene->focused_user_id;
    if (source->authoritative && scene->focused_source_index < member_list_view_count(*source)) {
        const auto* focused = member_list_view_row(*source, scene->focused_source_index);
        if (focused && focused->kind == MemberListRowKind::member) restore_focus = focused->user_id;
    }
    ui_widget_manager_reset(&scene->widgets);
    const UiWidgetResult root = ui_widget_manager_add_keyed(
        &scene->widgets, ui_widget_invalid_handle(), kMemberListRootId, UiWidgetKind::scroll_view, ui_widget_enabled,
        "MemberList", ui_layout_scroll_root_style());
    if (!root.ok()) {
        clear_materialization(scene);
        return failure(scene, MemberListSceneError::widget);
    }
    scene->root = root.handle;
#if defined(MAICORD_TOUCH_SHELL)
    const bool touch = scene->details != nullptr;
    if (spacer > 0 && !ui_widget_manager_add_keyed(&scene->widgets, root.handle, kMemberListLeadId,
                                                   UiWidgetKind::custom, ui_widget_enabled, "MemberListLead",
                                                   row_style(spacer))
                           .ok()) {
        clear_materialization(scene);
        return failure(scene, MemberListSceneError::widget);
    }
    const UiLayoutStyle row_layout = row_style(row_height),
                        avatar_layout = touch ? touch_avatar_style() : avatar_style(),
                        label_layout = touch ? touch_label_style() : label_style(),
                        group_layout = touch ? touch_group_label_style() : group_label_style(),
                        status_layout = touch ? touch_status_style() : status_style();
#else
    const UiLayoutStyle row_layout = row_style(row_height), avatar_layout = avatar_style(),
                        label_layout = label_style(), group_layout = group_label_style(),
                        status_layout = status_style();
#endif
    for (u32 local = 0; local < range.count; ++local) {
        const u32 source_index = range.first + local;
        const auto* resolved = member_list_view_row(*source, source_index);
        const bool resident = resolved &&
            (resolved->kind != MemberListRowKind::member || !source->guild_id ||
             (source->thread_mode && resolved->member_slot == ~0u &&
              user_store_find(*users, resolved->user_id)) ||
             (resolved->member_slot < members->capacity && members->records[resolved->member_slot].occupied &&
              members->records[resolved->member_slot].user_id == resolved->user_id));
        MemberListRow source_row = resident ? *resolved : MemberListRow{};
        // The account's own row shows its own status (self_presence), not the server's.
        if (source_row.kind == MemberListRowKind::member && self_status != GuildMemberStatus::unknown &&
            source_row.user_id && source_row.user_id == state->self_user_id)
            source_row.status = self_status;
        const bool member_row = resident && source_row.kind == MemberListRowKind::member;

        const u32 id = 2u + source_index * kMemberListWidgetsPerRow;
        const UiWidgetResult row = ui_widget_manager_add_keyed(
            &scene->widgets, root.handle, id, UiWidgetKind::button,
            member_row ? static_cast<u16>(ui_widget_enabled | ui_widget_hit_test | ui_widget_focusable)
                       : static_cast<u16>(ui_widget_enabled),
            "MemberRow", row_layout);
        const UiWidgetResult avatar =
            row.ok() ? ui_widget_manager_add_keyed(&scene->widgets, row.handle, id + 1, UiWidgetKind::image,
                                                   ui_widget_enabled, "MemberAvatar", avatar_layout)
                     : UiWidgetResult{};
        const UiWidgetResult label =
            avatar.ok() ? ui_widget_manager_add_keyed(
                              &scene->widgets, row.handle, id + 2, UiWidgetKind::text, ui_widget_enabled,
                              "MemberName", (member_row || !resident) ? label_layout : group_layout)
                        : UiWidgetResult{};
        const UiWidgetResult status =
            label.ok() ? ui_widget_manager_add_keyed(&scene->widgets, row.handle, id + 3, UiWidgetKind::custom,
                                                     ui_widget_enabled, "MemberStatus", status_layout)
                       : UiWidgetResult{};
        if (!row.ok() || !avatar.ok() || !label.ok() || !status.ok()) {
            clear_materialization(scene);
            return failure(scene, MemberListSceneError::widget);
        }
        scene->rows[local] = MemberListRowWidget{row.handle,        avatar.handle,  label.handle, status.handle,
                                                 source_row.user_id, source_index,   source_row.kind, resident,
                                                 source_row};
    }
    if (!ui_widget_manager_set_scroll(&scene->widgets, root.handle, UiPoint{0.0f, local_scroll}) ||
        !ui_widget_manager_layout_rectangle(&scene->widgets, viewport).ok()) {
        clear_materialization(scene);
        return failure(scene, MemberListSceneError::layout);
    }
    scene->source = source;
    scene->members = members;
    scene->users = users;
    scene->state = state;
    scene->viewport = viewport;
    scene->focused_user_id = restore_focus;
    scene->content_height = static_cast<float>(member_list_view_count(*source)) * row_height;
#if defined(MAICORD_TOUCH_SHELL)
    scene->content_height += lead + tail;
    scene->lead = lead;
    scene->touch_rows = touch;
#endif
    scene->scroll_dips = scroll;
    scene->source_revision = source->revision;
    scene->source_count = member_list_view_count(*source);
    scene->first = range.first;
    scene->count = range.count;
    scene->active = true;
    scene->materialized_self_status = self_status;
    ++scene->rebuilds;
    ++scene->layout_passes;
    if (restore_focus != 0) member_list_scene_focus_user(scene, restore_focus);
    if (scene->viewport_changed) scene->viewport_changed();
    return MemberListSceneResult{MemberListSceneError::none, range.first, range.count, scroll, true};
}

MemberListSceneResult member_list_scene_scroll(MemberListScene* scene, float delta_dips) noexcept {
    if (!ui_coordinate_valid(delta_dips)) return failure(scene, MemberListSceneError::invalid_input);
    return member_list_scene_update(scene, scene->source, scene->members, scene->users, scene->state,
                                    scene->viewport, scene->scroll_dips + delta_dips);
}

const MemberListRowWidget* member_list_scene_resolve(const MemberListScene& scene,
                                                     UiWidgetHandle widget) noexcept {
    // The four widgets of row n take the slots 1 + 4n to 4 + 4n, after the root.
    const u32 index = (widget.slot - 1u) / kMemberListWidgetsPerRow;
    return ui_widget_manager_resolve(scene.widgets, widget) && widget.slot && index < scene.count ? &scene.rows[index]
                                                                                                  : nullptr;
}

const UiLayoutNode* member_list_scene_layout_node(const MemberListScene& scene,
                                                  UiWidgetHandle widget) noexcept {
    return ui_widget_manager_layout_node(scene.widgets, widget);
}

MemberListHit member_list_scene_hit(const MemberListScene& scene, UiWidgetHandle hit) noexcept {
    const MemberListRowWidget* row = member_list_scene_resolve(scene, hit);
    return row && member_list_scene_row_resident(scene, static_cast<u32>(row - scene.rows.data)) &&
                   row->kind == MemberListRowKind::member
               ? MemberListHit{row->user_id, row->widget, row->source_index}
               : MemberListHit{};
}

MemberListHit member_list_scene_hit_test(const MemberListScene& scene, float x, float y) noexcept {
    return member_list_scene_hit(scene, ui_widget_manager_hit_test(scene.widgets, x, y));
}

bool member_list_scene_row_resident(const MemberListScene& scene, u32 index) noexcept {
    if (index >= scene.count || !scene.rows[index].resident) return false;
    const auto& row = scene.rows[index];
    const auto* resolved = member_list_view_row(*scene.source, row.source_index);
    return resolved && resolved->kind == row.kind && resolved->user_id == row.user_id;
}

bool member_list_scene_focus_user(MemberListScene* scene, u64 user_id) noexcept {
    if (user_id == 0) {
        scene->focused_user_id = 0;
        return ui_widget_manager_focus(&scene->widgets, ui_widget_invalid_handle());
    }
    for (u32 index = 0; index < scene->count; ++index) {
        if (member_list_scene_row_resident(*scene, index) && scene->rows[index].kind == MemberListRowKind::member &&
            scene->rows[index].user_id == user_id &&
            ui_widget_manager_focus(&scene->widgets, scene->rows[index].widget)) {
            scene->focused_user_id = user_id;
            scene->focused_source_index = scene->rows[index].source_index;
            return true;
        }
    }
    scene->focused_user_id = user_id;
    return true;
}

bool member_list_row_status(const MemberListScene& s, u32 index, const Slice<char>& storage,
                            UiActivityStatus* output) noexcept {
    reset_value(output);
    if (index >= s.count) return false;
    const auto& row = s.rows[index];
    if (row.kind != MemberListRowKind::member || row.source_row.status == GuildMemberStatus::offline)
        return false;
    const auto* global = user_appearance_find(s.users->appearance, row.user_id);
    const auto* guild = user_appearance_find(s.users->appearance, row.user_id, s.source->guild_id);
    return ui_user_activity_status(*s.users, row.user_id,
                                   guild && (guild->fields & appearance_activity) ? guild : global, storage, output);
}
Utf8View member_list_group_label(const MemberListScene& s, u32 index, Slice<char> storage) noexcept {
    if (index >= s.count || storage.count < 160) return {};
    const auto& row = s.rows[index];
    if (!row.resident || row.source_row.kind == MemberListRowKind::member) return {};
    const auto group_name = member_list_row_label(row.source_row, *s.members, *s.users, *s.state, s.source->guild_id);
    u32 used = utf8_truncated_length(group_name, 128);
    // Group heading format: "ONLINE — 75,000" (ASCII letters uppercased, em dash, grouped digits); the touch shell's
    // details page keeps the name's case ("Online — 6"), as Discord's mobile app.
    for (u32 i = 0; i < used; ++i) {
        const char c = group_name.data[i];
#if defined(MAICORD_TOUCH_SHELL)
        storage.data[i] = !s.details && c >= 'a' && c <= 'z' ? static_cast<char>(c - 'a' + 'A') : c;
#else
        storage.data[i] = c >= 'a' && c <= 'z' ? static_cast<char>(c - 'a' + 'A') : c;
#endif
    }
    const char separator[] = " \xE2\x80\x94 ";
    copy_bytes(storage.data + used, separator, sizeof(separator) - 1);
    used += sizeof(separator) - 1;
    u32 count = s.source->authoritative ? row.source_row.group_count : 0;
    if (!s.source->authoritative)
        for (u32 i = row.source_index + 1; i < s.source->count && s.source->rows[i].kind == MemberListRowKind::member; ++i)
            ++count;
    used += decimal_write_grouped(storage.data + used, count);
    if (s.source->thread_mode && s.source->incomplete) {
        static constexpr char partial[] = " (partial)";
        copy_bytes(storage.data + used, partial, sizeof(partial) - 1);
        used += sizeof(partial) - 1;
    }
    return {storage.data, used};
}
UiRect member_list_row_name_line(UiRect label) noexcept {
    label.top -= 4;
    label.bottom = label.top + 20;
    return label;
}
UiRect member_list_row_status_line(UiRect label) noexcept {
    return {label.left, label.top + 16, label.right, label.bottom + 4};
}
// The scene's rows (index < count) imply its source and stores.
u64 member_list_group_owner(const MemberListScene& s) noexcept {
#if defined(MAICORD_TOUCH_SHELL)
    if (s.details && s.source->guild_id) {
        const GuildRecord* guild = chat_state_store_find_guild(*s.state, s.source->guild_id);
        return guild ? guild->owner_id : 0;
    }
#endif
    if (s.source->guild_id || !s.state->private_channels) return 0;
    const auto* record = private_channel_store_find(*s.state->private_channels, s.source->list_id);
    return record ? record->owner_id : 0;
}
namespace {
// The row's name line: the label's top line when an activity status line shows under it.
UiRect member_name_line(const MemberListScene& s, u32 index, const UiRect& label) noexcept {
    char status_storage[kAppearanceActivityBytes];
    UiActivityStatus status{};
    return member_list_row_status(s, index, {status_storage, sizeof(status_storage)}, &status)
               ? member_list_row_name_line(label)
               : label;
}
// The width of the row's name, at most `room`: measured in its face (bold on the details page) when the scene
// measures, else 8 per byte.
float member_name_width(const MemberListScene& s, u32 index, float room) noexcept {
    const auto& row = s.rows[index];
    const auto name = member_list_row_label(row.source_row, *s.members, *s.users, *s.state, s.source->guild_id);
    const auto* a = user_appearance_find(s.users->appearance, row.user_id);
    const auto* guild = user_appearance_find(s.users->appearance, row.user_id, s.source->guild_id);
    const auto* name_style = guild && guild->name.font_id ? guild : a;
    const UiTextFace face = profile_name_face(name_style ? name_style->name.font_id : 0);
    UiTextMeasureValue measured{};
#if defined(MAICORD_TOUCH_SHELL)
    // The details page's names are bold (shell_text_presentation_member_output): measured so, under their own key.
    const TextStyleSpan bold{0, name.bytes, text_style_bold, 0, {}};
    const u32 key = s.details ? 0x4e414d42u : 0x4e414d45u;
    const ConstSlice<TextStyleSpan> spans =
        s.details ? ConstSlice<TextStyleSpan>{&bold, 1} : ConstSlice<TextStyleSpan>{};
#else
    constexpr u32 key = 0x4e414d45u;
    constexpr ConstSlice<TextStyleSpan> spans{};
#endif
    if (s.measure &&
        ui_text_measure_cache_measure(
            s.measure,
            {{key, hash64_words(kHash64Seed, name.data, name.bytes), 0, 0, 0}, name, spans, {room, 40},
             true, face},
            &measured)
            .ok())
        return minimum(room, measured.size.width);
    return minimum(room, name.bytes * 8.f);
}
} // namespace

UiBadgeWidget member_list_badge_resolve(const MemberListScene& s, u32 index) noexcept {
    if (index >= s.count) return {};
    const auto& row = s.rows[index];
    if (!member_list_scene_row_resident(s, index) || row.kind != MemberListRowKind::member) return {};
    const auto* a = user_appearance_find(s.users->appearance, row.user_id);
    if (!a || (!a->bot && (!a->primary_enabled || !a->primary_tag.bytes))) return {};
    const auto* label = member_list_scene_layout_node(s, row.label);
    if (!label) return {};
    auto line = member_name_line(s, index, label->content_rectangle);
    UiBadgeWidget b{};
    b.owner = row.label;
    if (a->bot) ui_app_badge(&b, a->public_flags);
    else {
        b.leading = true;
        b.style = text_style_subtext | text_style_bold;
        b.label = a->primary_tag.view();
    }
    const bool hovered = ui_widget_handle_equal(s.widgets.hovered, row.widget);
    b.opacity = row.source_row.status == GuildMemberStatus::offline && !hovered
                    ? .4f
                    : 1.f;
    const auto natural = ui_badge_widget_layout(s.measure, b, line);
    const float width = ui_rect_width(natural.outer);
    // "Next to names": the role dot's 12-DIP slot leads the name (shell_text_presentation_member_output).
    if (row.source_row.role_color && s.role_style == kMessageRoleColorsDot) line.left += 12;
    // The group owner's crown comes between the name and the tag (member_list_crown_rectangle).
    const u64 owner = member_list_group_owner(s);
    const float crown = owner && row.user_id == owner ? kUiMemberCrownGap + kUiMemberCrownExtent : 0;
    const float maximum_name = maximum(1.f, ui_rect_width(line) - width - kUiMemberTagGap - crown);
    const float end = member_name_width(s, index, maximum_name) + crown + kUiMemberTagGap;
    // The server tag ends there plus its width, the APP tag starts there.
    if (b.compact) line.left += end;
    else line.right = minimum(line.right, line.left + end + width);
    b.rectangle = ui_badge_widget_layout(s.measure, b, line).outer;
    return b;
}
UiRect member_list_crown_rectangle(const MemberListScene& s, u32 index) noexcept {
    if (index >= s.count) return {};
    const auto& row = s.rows[index];
    const u64 owner = member_list_group_owner(s);
    if (!owner || row.user_id != owner || row.kind != MemberListRowKind::member ||
        !member_list_scene_row_resident(s, index))
        return {};
    const auto* label = member_list_scene_layout_node(s, row.label);
    if (!label) return {};
    UiRect line = member_name_line(s, index, label->content_rectangle);
    if (row.source_row.role_color && s.role_style == kMessageRoleColorsDot) line.left += 12;
    // A long name ends short of the line's end: the crown and the row's tag stay inside it, as in
    // member_list_badge_resolve.
    const UiBadgeWidget tag = member_list_badge_resolve(s, index);
    const float after = tag.owner.generation ? ui_rect_width(tag.rectangle) + kUiMemberTagGap : 0;
    const float room = maximum(1.f, ui_rect_width(line) - kUiMemberCrownGap - kUiMemberCrownExtent - after);
    const float left = line.left + member_name_width(s, index, room) + kUiMemberCrownGap;
    const float middle = (line.top + line.bottom) * .5f, half = kUiMemberCrownExtent * .5f;
    return {left, middle - half, left + kUiMemberCrownExtent, middle + half};
}
UiPluginSlotBadge member_list_plugin_badge(const MemberListScene& s, u32 index) noexcept {
    UiPluginSlotBadge plugin{};
    if (!ui_plugin_slot_surface_active(kUiPluginSlotMemberBadge) || index >= s.count) return plugin;
    const auto& row = s.rows[index];
    if (!member_list_scene_row_resident(s, index) || row.kind != MemberListRowKind::member) return plugin;
    const auto* label = member_list_scene_layout_node(s, row.label);
    if (!label) return plugin;
    auto line = label->content_rectangle;
    line.top = (line.top + line.bottom) * .5f - 10;
    line.bottom = line.top + 20;
    if (!ui_plugin_slot_line_badge(kUiPluginSlotMemberBadge, row.user_id, row.label, line, s.measure, &plugin))
        return plugin;
    const auto tag = member_list_badge(s, member_media_scene_stamp(s), index);
    if (tag.label.bytes && plugin.badge.rectangle.left < tag.rectangle.right + 4) reset_value(&plugin);
    return plugin;
}
UiPluginSlotBadge member_list_plugin_hit(const MemberListScene& s, float x, float y, u64* user_id) noexcept {
    const auto* row = member_list_scene_resolve(s, ui_widget_manager_hit_test(s.widgets, x, y));
    if (!row) return {};
    const auto plugin = member_list_plugin_badge(s, static_cast<u32>(row - s.rows.data));
    if (!plugin.badge.label.bytes || !ui_rect_contains(plugin.badge.rectangle, x, y)) return {};
    if (user_id) *user_id = row->user_id;
    return plugin;
}
UiRect member_list_app_check_hit(const MemberListScene& s, float x, float y, u64* user_id,
                                 UiWidgetHandle* row_widget) noexcept {
    const auto* row = member_list_scene_resolve(s, ui_widget_manager_hit_test(s.widgets, x, y));
    if (!row) return {};
    const auto badge = member_list_badge(s, member_media_scene_stamp(s), static_cast<u32>(row - s.rows.data));
    const auto check = ui_app_badge_check(badge);
    if (!ui_rect_contains(check, x, y)) return {};
    *user_id = row->user_id;
    *row_widget = row->widget;
    return check;
}

namespace {
constexpr u8 kMemberMediaHovered = 1, kMemberMediaOffline = 2;
constexpr u32 kMemberMediaCacheLoad = kMemberMediaCacheCapacity * 3 / 4;
static_assert((kMemberMediaCacheCapacity & (kMemberMediaCacheCapacity - 1)) == 0);

// Every input of member_media_resolve and member_list_badge_resolve that is
// not per row: a change re-resolves every cached row. The caller has a source.
u64 member_media_stamp(const MemberListScene& s) noexcept {
    u64 h = hash64_mix(kHash64Seed, reinterpret_cast<usize>(s.users));
    h = hash64_mix(h, reinterpret_cast<usize>(s.members));
    h = hash64_mix(h, reinterpret_cast<usize>(s.state));
    h = hash64_mix(h, reinterpret_cast<usize>(s.measure));
    h = hash64_mix(h, s.source->guild_id);
    // The group owner's crown moves the tag after the name.
    h = hash64_mix(h, member_list_group_owner(s));
    h = hash64_mix(h, (static_cast<u64>(s.users->revision) << 32) | s.users->appearance.revision);
    h = hash64_mix(h, (static_cast<u64>(s.users->compactions) << 32) | s.users->evictions);
    // An activity status line moves the badge onto the name line.
    h = hash64_mix(h, (static_cast<u64>(s.users->activities.revision) << 32) | s.members->revision);
    // The requested ornament size follows the DPI. A role dot moves the badge after the name, Display Name Styles
    // changes the face the name is measured in, and Profile Decorations whether the nameplate and decoration show.
    h = hash64_mix(h, (static_cast<u64>(s.measure ? s.measure->generation : 0) << 32) | s.media_dpi << 4 |
                          g_ui_profile_decorations_off << 3 | s.role_style << 1 | g_ui_display_name_styles_off);
    return h | 1;
}

// The row's layout node, or null when it has no member media; member_media_entry checked the index.
const UiLayoutNode* member_media_row_node(const MemberListScene& s, u32 index) noexcept {
    const auto& row = s.rows[index];
    if (row.kind != MemberListRowKind::member || !row.user_id || !member_list_scene_row_resident(s, index))
        return nullptr;
    return member_list_scene_layout_node(s, row.widget);
}

// The miss half of member_media_entry: the row's node, then its entry by user, resolved when missing. Out of line,
// so the per-layer look-up saves no registers for the resolve.
__declspec(noinline) const MemberMediaCacheEntry* member_media_miss(const MemberListScene& s, u32 index, u64 key,
                                                                   const UiLayoutNode** row_node) noexcept {
    MemberMediaCache* cache = s.media_cache;
    const auto& row = s.rows[index];
    const u32 memory = index & (kMemberMediaRowMemory - 1);
    const UiLayoutNode* node = member_media_row_node(s, index);
    cache->row_keys[memory] = key;
    cache->row_nodes[memory] = node;
    cache->row_slots[memory] = ~0u;
    *row_node = node;
    if (!node) return nullptr;
    // member_media_resolve animates a hovered row's nameplate.
    const u32 hovered = s.widgets.hovered.generation ? s.widgets.hovered.slot : ~0u;
    const bool row_hovered = (row.widget.slot == hovered || row.avatar.slot == hovered ||
                              row.label.slot == hovered || row.status.slot == hovered) &&
                             ui_widget_manager_resolve(s.widgets, s.widgets.hovered);
    const u8 state = static_cast<u8>((row_hovered ? kMemberMediaHovered : 0) |
                                     (row.source_row.status == GuildMemberStatus::offline ? kMemberMediaOffline : 0));
    const float width = ui_rect_width(node->rectangle);
    constexpr u32 mask = kMemberMediaCacheCapacity - 1;
    u32 slot = static_cast<u32>(hash64_mix(kHash64Seed, row.user_id)) & mask;
    for (;; slot = (slot + 1) & mask) {
        const MemberMediaCacheEntry& entry = cache->entries[slot];
        if (!entry.user_id) break;
        if (entry.user_id == row.user_id) {
            if (entry.state == state && entry.width == width) {
                cache->row_slots[memory] = slot;
                return &entry;
            }
            break;
        }
    }
    if (!cache->entries[slot].user_id) {
        if (cache->count >= kMemberMediaCacheLoad) {
            member_media_cache_reset(cache);
            slot = static_cast<u32>(hash64_mix(kHash64Seed, row.user_id)) & mask;
        }
        ++cache->count;
    }
    MemberMediaCacheEntry& entry = cache->entries[slot];
    reset_value<MemberMediaCacheEntry>(&entry);
    entry.user_id = row.user_id;
    entry.width = width;
    entry.state = state;
    const float x = -node->rectangle.left, y = -node->rectangle.top;
    const UiBadgeWidget badge = member_list_badge_resolve(s, index);
    // A label too long for the copy stays uncached (0xFF) and keeps resolving.
    entry.badge_bytes = badge.owner.generation ? 0xFF : 0;
    if (badge.owner.generation && badge.label.bytes <= sizeof(entry.badge_text)) {
        entry.badge = true;
        entry.badge_leading = badge.leading;
        entry.badge_accent = badge.accent;
        entry.badge_bytes = static_cast<u8>(badge.label.bytes);
        copy_bytes(entry.badge_text, badge.label.data, badge.label.bytes);
        entry.badge_rectangle = member_media_offset(badge.rectangle, x, y);
    }
    member_media_cache_fill(s, index, badge, x, y, &entry);
    // A load reset above cleared the remembered rows.
    cache->row_keys[memory] = key;
    cache->row_nodes[memory] = node;
    cache->row_slots[memory] = slot;
    return &entry;
}

const MemberMediaCacheEntry* member_media_entry(const MemberListScene& s, u64 stamp, u32 index,
                                                const UiLayoutNode** row_node) noexcept {
    *row_node = nullptr;
    MemberMediaCache* cache = s.media_cache;
    if (index >= s.count) return nullptr;
    const auto& row = s.rows[index];
    if (cache->stamp != stamp) {
        member_media_cache_reset(cache);
        cache->stamp = stamp;
    }
    // Consumers look up a row's layers back to back: its residency, node and
    // entry hold while nothing the lookup reads has moved.
    u64 key = hash64_mix(stamp, (static_cast<u64>(index) << 32) | ui_widget_handle_bits(row.widget));
    key = hash64_mix(key, (static_cast<u64>(ui_widget_handle_bits(s.widgets.hovered)) << 32) | s.rebuilds);
    key = hash64_mix(key, (static_cast<u64>(s.layout_passes) << 32) | s.first);
    key = hash64_mix(key, s.source->revision) | 1;
    const u32 memory = index & (kMemberMediaRowMemory - 1);
    if (cache->row_keys[memory] != key) return member_media_miss(s, index, key, row_node);
    *row_node = cache->row_nodes[memory];
    return cache->row_slots[memory] == ~0u ? nullptr : &cache->entries[cache->row_slots[memory]];
}
} // namespace

void member_media_cache_reset(MemberMediaCache* cache) noexcept {
    if (!cache) return;
    // A lookup reads an entry only past its user ID and a row only past its key (never zero): clearing those empties
    // the cache without writing its 39 KB. The stamp and the resolve count stay.
    cache->count = 0;
    clear_bytes(cache->row_keys, sizeof(cache->row_keys));
    for (auto& entry : cache->entries) entry.user_id = 0;
}

u64 member_media_scene_stamp(const MemberListScene& s) noexcept {
    return s.active ? member_media_stamp(s) : 0;
}

u32 member_media_place(const MemberListScene& s, u64 stamp, u32 index,
                       MemberMediaPlacement (&out)[kMemberMediaLayerCount]) noexcept {
    const UiLayoutNode* node = nullptr;
    const auto* entry = member_media_entry(s, stamp, index, &node);
    if (!entry || !ui_rect_intersects(node->rectangle, s.viewport)) return 0;
    const u32 placed = entry->layer_mask & ~(entry->plain_avatar << static_cast<u32>(MemberMedia::avatar));
    const float x = node->rectangle.left, y = node->rectangle.top;
    for (u32 bits = placed; bits; bits &= bits - 1) {
        const u32 layer = static_cast<u32>(__builtin_ctz(bits));
        out[layer] = {entry->keys[layer], member_media_offset(entry->rectangles[layer], x, y), s.viewport,
                      ((entry->circular_mask >> layer) & 1u) != 0};
    }
    return placed;
}

bool member_plain_avatar_place(const MemberListScene& s, u64 stamp, u32 index, MemberMediaPlacement* out) noexcept {
    const UiLayoutNode* node = nullptr;
    const auto* entry = member_media_entry(s, stamp, index, &node);
    if (!entry || !entry->plain_avatar) return false;
    constexpr u32 avatar = static_cast<u32>(MemberMedia::avatar);
    const UiRect rectangle =
        member_media_offset(entry->rectangles[avatar], node->rectangle.left, node->rectangle.top);
    if (!ui_rect_intersects(rectangle, s.viewport)) return false;
    *out = {entry->keys[avatar], rectangle, s.viewport, true};
    return true;
}

UiBadgeWidget member_list_badge(const MemberListScene& s, u64 stamp, u32 index) noexcept {
    const UiLayoutNode* node = nullptr;
    const auto* entry = member_media_entry(s, stamp, index, &node);
    if (entry && !entry->badge && entry->badge_bytes == 0xFF) return member_list_badge_resolve(s, index);
    if (!entry || !entry->badge) return {};
    const auto& row = s.rows[index];
    UiBadgeWidget b{};
    b.owner = row.label;
    b.leading = entry->badge_leading;
    // Only the APP tag is an accent badge, and it is compact.
    b.accent = b.compact = entry->badge_accent;
    b.style = text_style_subtext | text_style_bold;
    b.label = {entry->badge_text, entry->badge_bytes};
    const bool hovered = ui_widget_handle_equal(s.widgets.hovered, row.widget);
    b.opacity = row.source_row.status == GuildMemberStatus::offline && !hovered ? .4f : 1.f;
    b.rectangle = member_media_offset(entry->badge_rectangle, node->rectangle.left, node->rectangle.top);
    return b;
}
} // namespace maicord
