#include "../guild/community.hpp"
#include "../guild/hub.hpp"
#include "../guild/guide.hpp"
#include "maicord/ui/shell/notice_band.hpp"
#include "../guild/banner.hpp"
#include "../voice/call.hpp"
#include "../voice/stage.hpp"
#include "../voice/channels.hpp"
#include "account_presentation.hpp"
#include "account_pump.hpp"
#include "account_text_retry.hpp"
#include "application_account_module.hpp"
#include "profile.hpp"
#include "dm_profile.hpp"
#include "../chat/composer/input.hpp"
#include "../chat/messages/feedback.hpp"
#include "../chat/messages/interaction.hpp"
#include "../chat/composer/commands.hpp"
#include "../chat/composer/attachments.hpp"
#include "friends.hpp"
#include "../settings/settings.hpp"
#include "../chat/messages/edit.hpp"
#include "maicord/ui/chat/messages/typing_presentation.hpp"
#include "../chat/threads/header.hpp"
#include "../chat/channel_authority.hpp"
#include "../chat/composer/reply_draft.hpp"
#include "../chat/polls/poll.hpp"
#include "../chat/search/search.hpp"
#include "login/ui.hpp"
#include "../chat/composer/text_form.hpp"
#include "../shell/touch_shell.hpp"
#if defined(MAICORD_TOUCH_SHELL)
#include "../shell/touch_layout.hpp"
#endif
#include "../chat/channel_details.hpp"
#include "../chat/channel_topic.hpp"
#include "../chat/threads/forum_form.hpp"
#include "../settings/theme_editor.hpp"
#include "../chat/composer/text_input.hpp"
#include "../voice/voice.hpp"
#include "../voice/application_voice_message.hpp"
#include "../plugins/plugins.hpp"
#include "../chat/private_channel.hpp"
#include "../chat/channel_follow.hpp"
#include "../settings/user_settings.hpp"
#include "../chat/messages/intro.hpp"

#include "../shell/state.hpp"

#include "maicord/core/log.hpp"
#include "maicord/core/log_event.hpp"
#include "maicord/core/memory.hpp"
#include "maicord/core/time.hpp"
#include "maicord/ui/chat/messages/text_coordinator.hpp"
#include "maicord/ui/theme/theme.hpp"
#include "maicord/ui/theme/style_projection.hpp"
#include "maicord/ui/plugins/slot_surfaces.hpp"

namespace maicord::app_detail {
namespace {
const UiLayoutNode* shell_node(UiSemantic semantic) noexcept {
    return ui_scene_node(g_app.shell_scene, semantic);
}
}

Utf8View application_account_notice() noexcept {
    const auto required = account_requirement_notice(g_app.account.status.required_action);
    if (required.bytes) return required;
    const auto mutation = application_message_mutation_notice_text();
    if (mutation.bytes) return mutation;
    if (g_app.account_ui && g_app.message_rejection_channel_id == g_app.account_ui->active_channel_id) {
        const auto rejection = api_rejection_notice(g_app.message_rejection);
        if (rejection.bytes) return rejection;
    }
    const auto sync = application_account_sync_notice();
    if (sync.bytes) return sync;
    const auto plugin = application_plugins_composer_notice();
    if (plugin.bytes) return plugin;
    return application_composer_status_notice();
}

UiRect application_viewport_dips() noexcept {
    const float scale = 96.0f / static_cast<float>(maximum(g_app.renderer.dpi, 1u));
    return UiRect{0.0f, 0.0f, static_cast<float>(g_app.renderer.width) * scale,
                  static_cast<float>(g_app.renderer.height) * scale};
}

bool synchronize_navigation_view() noexcept {
    if (!g_app.account_ui) return true;
    AccountUiRuntime& ui = *g_app.account_ui;
    ui.navigation_view.voice_states = &ui.voice_states;
    ui.navigation_view.private_rows = application_private_channel_rows();
#if defined(MAICORD_TOUCH_SHELL)
    ui.navigation_view.touch_active_now = application_friends_touch_active_now();
#endif
    const StageInstanceStore* stages = application_stage_instances();
    ui.navigation_view.stage_instances = stages;
    ui.navigation_view.voice_extras = &application_voice_channels_extras();
    application_channel_topic_navigation(&ui.navigation_view);
    application_guild_community_navigation(&ui.navigation_view);
    application_guild_hub_navigation(&ui.navigation_view);
    application_guild_guide_navigation(&ui.navigation_view);
    application_private_channel_navigation(&ui.navigation_view);
    // The official Home badge: incoming friend requests plus message requests. Each store is
    // counted again only after its revision changed (a key is the revision plus 1, zero without a store).
    const auto* requests = ui.chat_state.private_channels;
    const auto* relationships = application_friends_relationships();
    const u32 requests_key = requests ? requests->revision + 1 : 0;
    const u32 relationships_key = relationships ? relationships->revision + 1 : 0;
    if (ui.home_badge_requests != requests_key || ui.home_badge_relationships != relationships_key) {
        ui.home_badge_requests = requests_key;
        ui.home_badge_relationships = relationships_key;
        u32 home_badge = requests ? private_channel_store_request_counts(*requests).pending : 0;
        for (u32 i = 0; relationships && i < relationships->count; ++i)
            home_badge += relationships->records[i].type == RelationshipType::incoming;
        if (ui.navigation_view.home_badge != home_badge) {
            ui.navigation_view.home_badge = home_badge;
            ++ui.navigation_view.requests_revision;
        }
    }
    const bool friends_mode = application_friends_active();
    if (ui.navigation_view.friends_mode != friends_mode) {
        ui.navigation_view.friends_mode = friends_mode;
        ++ui.navigation_view.requests_revision;
    }
    ui.navigation_view.role_colors = g_app.preferences.role_colors_everywhere;
    if (ui.navigation_view.show_hidden != g_app.preferences.show_hidden_channels) {
        ui.navigation_view.show_hidden = g_app.preferences.show_hidden_channels;
        ++ui.navigation_view.requests_revision;
    }
    const bool voice_current = ui.navigation_view.source_voice_revision == ui.voice_states.revision &&
                               ui.navigation_view.source_stage_revision == (stages ? stages->revision : 0u) &&
                               ui.navigation_view.source_extras_revision ==
                                   application_voice_channels_extras().revision;
    // A thread listed for its recent activity leaves the list when that ends (application_navigation_next_wake).
    const u32 now = static_cast<u32>(clock_unix_milliseconds() / 1000);
    const bool threads_current = !ui.navigation_view.thread_active_until || now < ui.navigation_view.thread_active_until;
    if (threads_current && ui.navigation_view.source_guild_mutations == ui.chat_state.guild_mutations &&
        ui.navigation_view.source_channel_mutations == ui.chat_state.channel_mutations &&
        ui.navigation_view.source_selection_revision == ui.chat_state.selection_revision &&
        !ui.navigation_view.connected_voice_stale &&
        ui.navigation_view.source_folder_revision == ui.navigation_view.folder_revision &&
        ui.navigation_view.source_events_revision == ui.navigation_view.events_revision &&
        ui.navigation_view.source_requests_revision == ui.navigation_view.requests_revision) {
        return voice_current || !navigation_view_refresh_voice(&ui.navigation_view) ||
               synchronize_shell_widget_scenes();
    }
    ui.navigation_view.now_seconds = now;
    const NavigationViewResult rebuilt =
        navigation_view_rebuild(&ui.navigation_view, ui.chat_state);
    if (!rebuilt.ok()) {
        log_u64(LogLevel::error, "ui", "navigation_view_error", static_cast<u64>(rebuilt.error));
        return false;
    }
    return synchronize_shell_widget_scenes();
}

u64 application_navigation_next_wake() noexcept {
    const u32 until = g_app.account_ui ? g_app.account_ui->navigation_view.thread_active_until : 0;
    if (!until) return 0;
    const u64 unix_now = clock_unix_milliseconds();
    const u64 end = u64{until} * 1000;
    return clock_monotonic_milliseconds() + (end > unix_now ? end - unix_now : 0);
}

bool synchronize_shell_widget_scenes() noexcept {
    const auto* styles = application_theme().styles;
    message_composer_scene_bind_theme_styles(&g_app.message_composer_scene, styles);
    message_scene_bind_theme_styles(&g_app.message_scene, styles);
    application_sync_attachment_drop_target();
    const bool friends = application_friends_active();
    if (g_app.account_ui && !friends) {
        AccountUiRuntime& ui = *g_app.account_ui;
        const auto* selected =
            chat_state_store_find_channel(ui.chat_state, ui.chat_state.selected_channel_id);
        const bool ordinary_thread = selected && (selected->type == 11 || selected->type == 12);
        const bool thread_source =
            ordinary_thread && selected->thread_archived_known && !selected->thread_archived &&
            thread_member_store_owns(ui.thread_member_store, selected->guild_id, selected->id);
        const bool awaiting_restoration = !selected && ui.chat_state.restore_channel_id &&
                                          !ui.member_list.thread_mode && ui.member_list.authoritative &&
                                          ui.member_list.guild_id && ui.member_list.count;
        const u64 list_id =
            awaiting_restoration
                ? ui.member_list.list_id
                : member_list_channel_cached_id(&g_app.member_list_identity, ui.chat_state,
                                                ui.chat_state.selected_channel_id);
        const u64 guild_id =
            awaiting_restoration ? ui.member_list.guild_id : ui.chat_state.selected_guild_id;
        const u32 prior_extent = ui.member_list.authoritative && ui.member_list.guild_id == guild_id &&
                                         ui.member_list.list_id == list_id
                                     ? member_list_view_count(ui.member_list)
                                     : 0;
        const MemberListViewResult members =
            thread_source
                ? member_list_view_thread(&ui.member_list, ui.thread_member_store,
                                                        ui.guild_member_store, ui.user_store,
                                                        ui.chat_state, selected->guild_id, selected->id)
            : selected && selected->type == 3
                // The account's own row: the frame's own status; the member and presence numberings match.
                ? member_list_view_private(&ui.member_list, ui.user_store, ui.chat_state, selected->id,
                                           {application_friends_relationships(),
                                            static_cast<GuildMemberStatus>(ui.navigation_view.self_presence)})
                : member_list_view_rebuild(&ui.member_list, ui.guild_member_store,
                                                         ui.user_store, ui.chat_state,
                                                         ordinary_thread ? 0 : guild_id, list_id);
        if (!members.ok()) {
            log_u64(LogLevel::error, "ui", "member_list_projection_error", static_cast<u64>(members.error));
            return false;
        }
        if (members.changed && ui.member_list.thread_mode && ui.member_list.incomplete)
            log_u64(LogLevel::warning, "ui", "thread_member_list_incomplete_retained_ids",
                    ui.member_list.member_count);
        const auto* scope = guild_member_store_list(ui.guild_member_store, guild_id, list_id);
        if (!ordinary_thread && ((selected && selected->guild_id) || awaiting_restoration) &&
            prior_extent && (!scope || !scope->authoritative))
            member_list_view_await_sync(&ui.member_list, guild_id, list_id, prior_extent);
    }
    const NavigationView* navigation =
        g_app.account_ui ? &g_app.account_ui->navigation_view : nullptr;
    const UiLayoutNode* guild_rail = shell_node(UiSemantic::guild_navigation);
    const UiLayoutNode* channel_navigation = shell_node(UiSemantic::channel_navigation);
    const UiLayoutNode* message_view = shell_node(UiSemantic::message_view);
    const UiLayoutNode* composer = shell_node(UiSemantic::composer);
    const UiLayoutNode* members = shell_node(UiSemantic::member_sidebar);
    const UiRect guild_viewport = guild_rail ? guild_rail->rectangle : UiRect{};
    const UiRect channel_viewport = channel_navigation ? channel_navigation->rectangle : UiRect{};
    UiRect message_viewport = !friends && message_view ? message_view->rectangle : UiRect{};
    const bool selected_readable =
        !friends && g_app.account_ui &&
        g_app.account_ui->active_channel_id == g_app.account_ui->chat_state.selected_channel_id &&
        application_channel_readable(g_app, g_app.account_ui->active_channel_id);
    const u32 header_revision = g_app.thread_header.revision;
    const float thread_height = application_thread_header_project(
        &g_app.thread_header, &g_app.shell_scene,
        !friends && g_app.account_ui ? g_app.account_ui->chat_state.selected_channel_id : 0,
        message_viewport, message_viewport);
    message_viewport.top = minimum(message_viewport.bottom, message_viewport.top + thread_height);
    if (!selected_readable) reset_value(&message_viewport);
    if (header_revision != g_app.thread_header.revision)
        content_text_retention_invalidate(&g_app.renderer.content_text_retention);
    char reply_label_storage[256];
    Utf8View reply_label{};
    u64 composer_context_message_id = 0;
    if (!friends && g_app.message_edit.editor_active) {
        constexpr Utf8View edit_label = utf8_literal("Editing message");
        copy_bytes(reply_label_storage, edit_label.data, edit_label.bytes);
        reply_label = Utf8View{reply_label_storage, edit_label.bytes};
        composer_context_message_id = g_app.message_edit.message_id;
    } else if (!friends && g_app.account_ui) {
        reply_label = application_reply_draft_label({reply_label_storage, sizeof(reply_label_storage)});
        composer_context_message_id = application_reply_draft().message_id;
    }
    const Utf8View community_notice = !friends ? application_guild_community_composer_notice() : Utf8View{};
    const MessageComposerFollow follow =
        !friends && !community_notice.bytes ? application_channel_follow_mode() : MessageComposerFollow::none;
    MessageComposerProjectionContext composer_projection{
        g_app.account_ui ? &g_app.account_ui->user_store : nullptr,
        g_app.account_ui ? &g_app.account_ui->chat_state : nullptr,
        g_app.account_ui ? g_app.account_ui->chat_state.selected_guild_id : 0,
        follow != MessageComposerFollow::none ? kChannelFollowNotice : community_notice};
    application_commands_composer(&composer_projection);
    composer_projection.games = g_app.renderer.game_store;
#if defined(MAICORD_TOUCH_SHELL)
    composer_projection.touch = (g_app.shell_scene.layout_flags & ui_shell_layout_touch) != 0;
    composer_projection.reply_name_color =
        composer_projection.touch && !friends && g_app.account_ui && !g_app.message_edit.editor_active
            ? application_reply_draft_author_color()
            : 0;
#endif
    composer_projection.follow = follow;
    char typing_label_storage[kMessageTypingLabelMaximumBytes];
    Utf8View typing_label{};
    MessageTypingName typing_names[3]{};
    u32 typing_named = 0;
    bool typing_collapsible = false;
    if (!friends && g_app.account_ui && g_app.account_ui->active_channel_id != 0) {
        const MessageTypingPresentationResult built = message_typing_presentation_build(
            g_app.account_ui->typing_store, g_app.account_ui->user_store,
            g_app.account_ui->active_channel_id, g_app.account_ui->chat_state.self_user_id,
            Slice<char>{typing_label_storage, kMessageTypingLabelMaximumBytes}, typing_names);
        if (!built.ok()) {
            log_u64(LogLevel::warning, "ui", "typing_label_error", static_cast<u64>(built.error));
        } else {
            typing_label = Utf8View{typing_label_storage, built.bytes};
            typing_named = built.named;
            typing_collapsible = built.users <= 3;
        }
    }
    bool voice_notice_error = false;
    const auto voice_notice = !friends ? application_voice_message_notice(&voice_notice_error) : Utf8View{};
    if (voice_notice.bytes) typing_label = voice_notice;
    const auto account_notice = application_account_notice();
    if (account_notice.bytes) typing_label = account_notice;
    auto composer_attachments = application_attachment_input();
    composer_attachments.retained_content = application_message_edit_retains_content();
    const auto* read_channel =
        !friends && g_app.account_ui &&
                g_app.account_ui->active_channel_id == g_app.account_ui->chat_state.selected_channel_id
            ? chat_state_store_find_channel(g_app.account_ui->chat_state,
                                               g_app.account_ui->active_channel_id)
            : nullptr;
    const bool show_unread = read_channel && read_channel->read_state_known &&
                             (read_channel->actions & channel_action_read_history) &&
                             read_channel->last_read_message_id < read_channel->last_message_id;
    const auto* selected_row =
        navigation ? navigation_view_find_channel(*navigation, navigation->selected_channel_id) : nullptr;
    message_composer_scene_set_voice(
        &g_app.message_composer_scene,
        !friends && g_app.account_ui
            ? application_voice_message_view(selected_row ? selected_row->actions : 0,
                                             g_app.account.status.required_action != AccountRequirement::none ||
                                                 community_notice.bytes != 0)
            : nullptr);
    // The selected server's banner sets the channel list's top inset.
    application_guild_banner_project(clock_monotonic_milliseconds());
#if defined(MAICORD_TOUCH_SHELL)
    // The touch shell's rail holds Discord's 48-DIP tiles (rail_scene.cpp).
    g_app.guild_rail_scene.touch_tile =
        g_app.shell_scene.layout_flags & ui_shell_layout_touch ? kUiTouchGuildRailTile : 0.f;
#else
    // The shell's band along the top holds the tiles in a row.
    guild_rail_scene_set_horizontal(&g_app.guild_rail_scene,
                                    (g_app.shell_scene.layout_flags & ui_shell_layout_rail_top) != 0);
#endif
    u64 stage = 1;
    do {
#define MAICORD_SHELL_SCENE_STEP(expression)                                                               \
    if (!(expression)) {                                                                                   \
        break;                                                                                             \
    }                                                                                                      \
    ++stage

        MAICORD_SHELL_SCENE_STEP(guild_rail_scene_update(&g_app.guild_rail_scene, navigation,
                                                         guild_viewport, g_app.guild_rail_scene.scroll_dips)
                                     .ok());
        MAICORD_SHELL_SCENE_STEP(shell_navigation_scene_update(&g_app.shell_navigation_scene, navigation,
                                                               channel_viewport,
                                                               g_app.shell_navigation_scene.scroll_dips)
                                     .ok());
        g_app.message_scene.pixel_scale = static_cast<float>(maximum(g_app.renderer.dpi, 96u)) / 96.0f;
        MAICORD_SHELL_SCENE_STEP(message_scene_set_unread_cursor(
            &g_app.message_scene, show_unread ? read_channel->id : 0,
            show_unread ? read_channel->last_read_message_id : 0, show_unread));
        application_message_intro_synchronize();
        MAICORD_SHELL_SCENE_STEP(message_scene_update(&g_app.message_scene, message_viewport).ok());
        const MessageComposerReplySnapshot reply = application_reply_draft();
        MAICORD_SHELL_SCENE_STEP(
            message_composer_scene_update(
                &g_app.message_composer_scene, &g_app.message_composer,
                composer ? composer->rectangle : UiRect{},
                selected_row && (selected_row->actions & channel_action_send_messages) != 0,
                reply_label.bytes != 0 ? composer_context_message_id : 0, reply_label,
                g_app.account_ui ? &composer_projection : nullptr, typing_label, composer_attachments,
                g_app.account.status.required_action != AccountRequirement::none ||
                    community_notice.bytes != 0,
                reply.mention_reply_author, !g_app.message_edit.editor_active,
                application_message_mutation_notice_is_error() ||
                    application_composer_status_notice_is_error() || voice_notice_error,
                !reply.message_id || application_channel_readable(g_app, reply.channel_id))
                .ok());
        g_app.message_composer_scene.typing_dots = typing_label.bytes && typing_label.data == typing_label_storage;
        // The typing names draw bold; only the dots row names anyone.
        auto& typing_scene = g_app.message_composer_scene;
        typing_scene.typing_name_count = static_cast<u8>(typing_scene.typing_dots ? typing_named : 0);
        typing_scene.typing_collapsible = typing_scene.typing_dots && typing_collapsible;
        for (u32 i = 0; i < typing_scene.typing_name_count; ++i)
            typing_scene.typing_names[i] = typing_names[i];
        if (g_app.message_composer_pointer_selection &&
            !g_app.message_composer_scene.widgets.captured.generation)
            end_message_composer_pointer_selection();
        g_app.member_list_scene.viewport_changed = []() noexcept {
            synchronize_member_subscription(clock_monotonic_milliseconds());
        };
        g_app.member_list_scene.measure =
            g_app.account_ui ? &g_app.account_ui->text_measure_cache : nullptr;
        g_app.member_list_scene.media_cache =
            g_app.account_ui ? &g_app.account_ui->member_media_cache : nullptr;
        g_app.member_list_scene.media_dpi = static_cast<u16>(g_app.renderer.dpi);
        g_app.member_list_scene.role_style = g_app.preferences.role_style;
        g_app.member_list_scene.self_presence =
            g_app.account_ui ? &g_app.account_ui->navigation_view.self_presence : nullptr;
        UiRect member_viewport = !friends && members && !g_app.shell_scene.side_panel_profile ? members->rectangle : UiRect{};
#if defined(MAICORD_TOUCH_SHELL)
        member_viewport = application_channel_details_update(member_viewport);
        const MemberListView* member_source =
            application_channel_details_members(g_app.account_ui ? &g_app.account_ui->member_list : nullptr);
#endif
        UiPluginSlotNode member_header;
        if (ui_rect_has_area(member_viewport) && ui_plugin_member_list_header(&member_header))
            member_viewport.top = minimum(member_viewport.bottom, member_viewport.top + kUiPluginMemberListHeaderHeight);
        const auto member_scene = member_list_scene_update(
#if defined(MAICORD_TOUCH_SHELL)
            &g_app.member_list_scene, member_source,
#else
            &g_app.member_list_scene, g_app.account_ui ? &g_app.account_ui->member_list : nullptr,
#endif
            g_app.account_ui ? &g_app.account_ui->guild_member_store : nullptr,
            g_app.account_ui ? &g_app.account_ui->user_store : nullptr,
            g_app.account_ui ? &g_app.account_ui->chat_state : nullptr, member_viewport,
            g_app.member_list_scene.scroll_dips);
        MAICORD_SHELL_SCENE_STEP(member_scene.ok());
        message_action_bar_synchronize(&g_app.message_action_bar, g_app.message_scene);

#undef MAICORD_SHELL_SCENE_STEP
        return true;
    } while (false);
    log_u64(LogLevel::error, "ui", "shell_widget_scene_stage_failed", stage);
    return false;
}

bool synchronize_shell_layout() noexcept {
    if (!g_app.renderer_ready) return true;
    const auto* styles = application_theme().styles;
    const auto& theme_metrics = ui_theme_metrics(styles);
    message_composer_scene_bind_theme_styles(&g_app.message_composer_scene, styles);
    message_scene_bind_theme_styles(&g_app.message_scene, styles);
    const float width_dip = static_cast<float>(g_app.renderer.width) * 96.0f /
                            static_cast<float>(maximum<u32>(g_app.renderer.dpi, 1));
    const float height_dip = static_cast<float>(g_app.renderer.height) * 96.0f /
                             static_cast<float>(maximum<u32>(g_app.renderer.dpi, 1));
    const bool friends = application_friends_active();
    UiShellLayoutMetrics metrics = friends ? ui_friends_shell_layout_metrics(theme_metrics)
                                           : ui_guild_channel_shell_layout_metrics(theme_metrics);
    metrics.navigation_footer_reserve = application_voice_panel_reserve();
    metrics.notice_height = g_app.shell_scene.notice ? g_app.shell_scene.notice->height : 0.f;
    metrics.flags = static_cast<u16>(metrics.flags | shell_header_flags(friends));
    if (application_server_list_top()) metrics.flags = static_cast<u16>(metrics.flags | ui_shell_layout_rail_top);
    const UiShellView view = friends ? UiShellView::friends
                             : g_app.account_ui && g_app.account_ui->chat_state.home_selected
                                 ? UiShellView::private_channels
                                 : UiShellView::guild_channel;
    const bool home = g_app.account_ui && g_app.account_ui->chat_state.home_selected;
    const auto* selected =
        g_app.account_ui
            ? chat_state_store_find_channel(g_app.account_ui->chat_state,
                                               g_app.account_ui->chat_state.selected_channel_id)
            : nullptr;
    const bool group_dm = home && selected && selected->type == 3;
    const bool empty_home = home && !g_app.account_ui->chat_state.selected_channel_id;
    if (home && !friends && selected && selected->type == 1)
        if (const auto* rows = application_private_channel_rows())
            metrics.private_identity_width = ui_private_header_identity_width(*rows, selected->id);
    metrics.navigation_width =
        g_app.channel_pane_width > 0.0f ? g_app.channel_pane_width : metrics.navigation_width;
    metrics.member_sidebar_width =
        g_app.member_pane_width > 0.0f ? g_app.member_pane_width : metrics.member_sidebar_width;
    if (!g_app.member_pane_visible || (home && !group_dm))
        metrics.flags = static_cast<u16>(metrics.flags & ~static_cast<u16>(ui_shell_layout_members));
    if (friends || (home && !group_dm)) metrics.member_sidebar_width = 0.0f;
    const UiSidePanelInput side_input = application_side_panel_input();
    const UiSidePanelPlan side = ui_side_panel_plan(side_input);
    g_app.shell_scene.side_panel_profile = !friends && home && side_input.channel_type == 1;
    g_app.shell_scene.side_panel_unavailable = g_app.shell_scene.side_panel_profile && side.unavailable;
    if (g_app.shell_scene.side_panel_profile) {
        metrics.member_sidebar_width = side.width;
        if (side.panel == UiSidePanel::profile)
            metrics.flags = static_cast<u16>(metrics.flags | ui_shell_layout_members);
    }
    if (empty_home)
        metrics.flags = static_cast<u16>(metrics.flags & ~static_cast<u16>(ui_shell_layout_composer));
    // Search results take the member-pane slot, so the chat column and its
    // composer stay whole beside the pane instead of running underneath it.
    // The touch shell shows search as a page of its own: its chat may lie in another pane space, right of the window
    // (search over channel details), where no slot fits.
    if (!friends && application_search_active() && !kUiTouchShell) {
        const float content_left = ui_scene_content_rectangle(g_app.shell_scene, UiSemantic::content).left;
        metrics.member_sidebar_width = ui_search_panel_width(width_dip - content_left);
        metrics.flags = static_cast<u16>(metrics.flags | ui_shell_layout_members);
    }
    if (!friends) {
        const bool navigation = (metrics.flags & ui_shell_layout_navigation) != 0;
        const float content_left = ui_shell_rail_inline(metrics) + metrics.content_gutter_before +
                                   (navigation ? metrics.navigation_width + metrics.navigation_gutter_before : 0.f);
        if (const float split = application_call_chat_split(width_dip - content_left); split > 0) {
            metrics.content_gutter_before += split;
            metrics.flags = static_cast<u16>(metrics.flags & ~static_cast<u16>(ui_shell_layout_members));
        }
    }
    float composer_chrome = 0.f;
    if (friends) {
        metrics.composer_height = 0.f;
        metrics.composer_overlap = 0.f;
    } else {
        const bool command_bar = application_commands_bar_visible();
        const bool context = application_reply_draft().message_id != 0 || g_app.message_edit.editor_active;
        const u8 attachment_row = application_attachment_row();
        composer_chrome = message_composer_scene_chrome_height(context, attachment_row, styles, command_bar);
        // The touch shell's chat page is the width beside Home.
        const float composer_width =
            kUiTouchShell ? maximum(0.f, width_dip - ui_touch_home(width_dip) - metrics.composer_margin.left -
                                             metrics.composer_margin.right)
                : ui_scene_composer_width(metrics, width_dip);
        metrics.composer_height = message_composer_scene_cached_height(g_app.message_composer_scene, context,
                                                                       attachment_row, composer_width, command_bar);
        // The typing strip is the composer's top row: it draws over the list's bottom space (see
        // composer_overlap).
        metrics.composer_overlap = message_composer_scene_chrome_height(false, 0, styles);
    }
    const auto update_metrics_revision = [&]() noexcept {
        metrics.revision = 1'000u + ui_extent_units(metrics.composer_height) * 31u +
                           ui_extent_units(metrics.navigation_width) * 131u +
                           ui_extent_units(metrics.member_sidebar_width) * 521u +
                           ui_extent_units(metrics.guild_rail_width) * 1'031u +
                           ui_extent_units(metrics.title_bar_height) * 2'053u +
                           ui_extent_units(metrics.navigation_header_height) * 4'099u +
                           ui_extent_units(metrics.member_sidebar_top) * 8'209u +
                           ui_extent_units(metrics.navigation_gutter_before) * 16'411u +
                           ui_extent_units(metrics.content_gutter_before) * 32'771u +
                           (styles && styles->ready ? styles->geometry_revision : 0u) * 65'537u +
                           static_cast<u32>(metrics.flags) * 7u + (g_app.member_pane_visible ? 1u : 0u) +
                           ui_extent_units(metrics.navigation_footer_reserve) * 3u +
                           ui_extent_units(metrics.notice_height) * 524'287u +
                           ui_extent_units(metrics.private_identity_width) * 1'048'583u;
    };
    update_metrics_revision();
#if defined(MAICORD_TOUCH_SHELL)
    const auto lay_out = [&]() noexcept {
        if constexpr (kUiTouchShell) {
            UiTouchShellLayout touch{};
            application_touch_shell_layout(width_dip, &touch);
            // Context menus open as bottom sheets at every width, as Discord's tablets show them too (centred, at most
            // kUiTouchSheetMaximumWidth wide).
            g_app.popup_scene.sheets = true;
            return ui_scene_layout_touch(&g_app.shell_scene, view, metrics, touch, width_dip, height_dip);
        }
        return ui_scene_layout_with_metrics(&g_app.shell_scene, view, metrics, width_dip, height_dip);
    };
#define MAICORD_SHELL_LAY_OUT() lay_out()
#else
#define MAICORD_SHELL_LAY_OUT() ui_scene_layout_with_metrics(&g_app.shell_scene, view, metrics, width_dip, height_dip)
#endif
    u64 stage = 1;
    do {
#define MAICORD_SHELL_LAYOUT_STEP(expression)                                                              \
    if (!(expression)) {                                                                                   \
        break;                                                                                             \
    }                                                                                                      \
    ++stage

        MAICORD_SHELL_LAYOUT_STEP(MAICORD_SHELL_LAY_OUT());
        MAICORD_SHELL_LAYOUT_STEP(synchronize_shell_widget_scenes());
        if (g_app.message_composer_scene.active) {
            MAICORD_SHELL_LAYOUT_STEP(
                renderer_bind_message_composer_scene(&g_app.renderer, &g_app.message_composer_scene));
            float measured = 0;
            MAICORD_SHELL_LAYOUT_STEP(renderer_measure_message_composer(&g_app.renderer, &measured));
            g_app.message_composer_scene.measured_row_height =
                measured - composer_chrome -
                message_composer_scene_controls_rows_height(g_app.message_composer_scene,
                                                            ui_rect_width(g_app.message_composer_scene.viewport));
            if (measured != metrics.composer_height) {
                metrics.composer_height = measured;
                update_metrics_revision();
                MAICORD_SHELL_LAYOUT_STEP(MAICORD_SHELL_LAY_OUT());
                MAICORD_SHELL_LAYOUT_STEP(synchronize_shell_widget_scenes());
                MAICORD_SHELL_LAYOUT_STEP(renderer_measure_message_composer(&g_app.renderer, &measured));
                g_app.message_composer_scene.measured_row_height =
                    measured - composer_chrome -
                    message_composer_scene_controls_rows_height(
                        g_app.message_composer_scene, ui_rect_width(g_app.message_composer_scene.viewport));
            }
        }
#if defined(MAICORD_TOUCH_SHELL)
        application_reaction_viewer_touch();
#endif
        MAICORD_SHELL_LAYOUT_STEP(
            !g_app.reaction_viewer.active ||
            reaction_viewer_layout(&g_app.reaction_viewer, application_viewport_dips()));
        application_profile_layout(application_viewport_dips());
        MAICORD_SHELL_LAYOUT_STEP(renderer_bind_ui_scene(&g_app.renderer, &g_app.shell_scene));
        MAICORD_SHELL_LAYOUT_STEP(renderer_bind_thread_header(&g_app.renderer, &g_app.thread_header));
        MAICORD_SHELL_LAYOUT_STEP(renderer_bind_guild_rail_scene(&g_app.renderer, &g_app.guild_rail_scene));
        MAICORD_SHELL_LAYOUT_STEP(
            renderer_bind_shell_navigation_scene(&g_app.renderer, &g_app.shell_navigation_scene));
        MAICORD_SHELL_LAYOUT_STEP(renderer_bind_message_scene(&g_app.renderer, &g_app.message_scene));
        renderer_bind_message_action_bar(&g_app.renderer, &g_app.message_action_bar);
        MAICORD_SHELL_LAYOUT_STEP(
            renderer_bind_message_composer_scene(&g_app.renderer, &g_app.message_composer_scene));
        MAICORD_SHELL_LAYOUT_STEP(
            renderer_bind_member_list_scene(&g_app.renderer, &g_app.member_list_scene));
        MAICORD_SHELL_LAYOUT_STEP(renderer_bind_popup_scene(&g_app.renderer, &g_app.popup_scene));
        renderer_bind_reaction_viewer(&g_app.renderer, &g_app.reaction_viewer);
        MAICORD_SHELL_LAYOUT_STEP(application_friends_synchronize());

#undef MAICORD_SHELL_LAYOUT_STEP
#undef MAICORD_SHELL_LAY_OUT
        return true;
    } while (false);
    log_u64(LogLevel::error, "ui", "shell_layout_stage_failed", stage);
    return false;
}

bool rebuild_account_text_cache(bool scroll_refresh, bool scroll_moving) noexcept {
    if (!g_app.account_ui) return true;
    // Beneath the Settings modal the shell keeps converging (new messages,
    // a resize's wrapping); the modal's own text is restored afterwards.
    if (application_settings_active() && !renderer_theme_editor_visible(g_app.renderer) &&
        renderer_settings_hides_shell(g_app.renderer))
        return application_settings_synchronize();
    if (application_friends_active()) return application_friends_synchronize();
    AccountUiRuntime& ui = *g_app.account_ui;
    // message_text_coordinator_converge sets the count and each pass that it counts.
    MessageTextCoordinatorTrace trace;
    ui.message_poll_binding.now_ms = clock_unix_milliseconds();
    ui.message_poll_binding.can_vote =
        g_app.account.status.running && g_app.account.status.required_action == AccountRequirement::none;
    application_poll_synchronize();
    const bool reveal_spoilers = application_user_settings_reveal_spoilers(ui.active_channel_id);
    if (ui.message_text.reveal_spoilers != reveal_spoilers) ui.message_text.shift_layout_passes = 0;
    ui.message_text.reveal_spoilers = reveal_spoilers;
    if (!g_app.message_scene.active) {
        message_action_bar_synchronize(&g_app.message_action_bar, g_app.message_scene);
        return renderer_rebuild_content_text(&g_app.renderer, application_theme());
    }
    MessageTextCoordinatorResult coordinated = message_text_coordinator_converge(MessageTextCoordinatorRequest{
        &g_app.message_scene, &ui.message_text, &ui.text_measure_cache, &ui.chat_state, &ui.user_store,
        &ui.navigation_view, &application_theme(), clock_unix_milliseconds() / 1'000,
        renderer_text_measure_revision(g_app.renderer), &trace, scroll_refresh, scroll_moving});
    // Convergence may recycle message-row widget handles after the shell scenes were synchronized. Rebind (or close)
    // the hover action bar against that final scene before its emoji commands enter the retained text stream. The
    // selected poll card follows its converged row.
    if (coordinated.ok()) {
        application_poll_synchronize();
        application_message_text_selection_presented();
        message_action_bar_synchronize(&g_app.message_action_bar, g_app.message_scene);
        if (!renderer_rebuild_content_text(&g_app.renderer, application_theme()))
            coordinated.error = MessageTextCoordinatorError::finalization;
    }
    MessageTextPresentation& text = ui.message_text;
    // A text that failed to measure logs once while it keeps failing. A build that measured every text ends that run.
    if (coordinated.ok() && text.measure_failures == 0) renderer_text_measure_failures_settled();
    // A message whose text failed to lay out draws without the failing part, and the build succeeds. The build queues
    // each message revision once, so the log names it once.
    for (u32 index = 0; index < text.degradation_count; ++index) {
        const MessageTextDegradation& degraded = text.degradations[index];
        const u64 values[] = {degraded.message_id,
                              degraded.message_revision,
                              static_cast<u64>(degraded.error),
                              static_cast<u64>(degraded.stage),
                              static_cast<u64>(degraded.operation),
                              degraded.item_index,
                              static_cast<u64>(degraded.flow_error),
                              degraded.text_dropped ? 1u : 0u,
                              text.degraded_rows};
        LogEvent("message_text_row_degraded")
            .fields("message_id\0revision\0error\0stage\0operation\0item_index\0flow_error\0text_dropped\0"
                    "degraded_rows",
                    values)
            .write(LogLevel::warning, "ui");
    }
    text.degradation_count = 0;
    // The caller counts this failure after the return. A build that keeps failing writes its diagnostics at the 1st,
    // 2nd, 4th, 8th... failure in a row. It builds the shell text every time.
    if (!coordinated.ok() && !failure_log_due(ui.text_rebuild_failures + 1u)) {
        static_cast<void>(renderer_rebuild_shell_text(&g_app.renderer, application_theme()));
        return false;
    }
    if (!coordinated.ok()) {
        const u64 failed[] = {static_cast<u64>(coordinated.error),
                              static_cast<u64>(coordinated.scene_error),
                              static_cast<u64>(coordinated.presentation_error),
                              coordinated.passes,
                              ui.message_text.failure_message_id,
                              ui.message_text.failure_source_index,
                              static_cast<u64>(ui.message_text.failure_stage),
                              static_cast<u64>(ui.message_text.failure_operation),
                              ui.message_text.failure_item_index,
                              static_cast<u64>(ui.message_text.failure_flow_error),
                              ui.message_text.rich.skipped_components};
        LogEvent("message_text_coordinator_failed")
            .fields("error\0scene_error\0presentation_error\0passes\0failure_message_id\0failure_source_index\0"
                    "failure_stage\0failure_operation\0failure_item_index\0failure_flow_error\0skipped_components",
                    failed)
            .write(LogLevel::error, "ui");
        for (u32 pass = 0; pass < trace.count; ++pass) {
            const MessageTextCoordinatorPass& item = trace.passes[pass];
            const u64 values[] = {pass + 1u,      item.flags,         item.scroll_units, item.total_units,
                                  item.first,     item.count,         item.command_count, item.measurement_count};
            LogEvent("message_text_trace")
                .fields("pass\0flags\0scroll_units\0total_units\0first\0count\0commands\0measurements", values)
                .write(LogLevel::error, "ui");
        }
        const u64 render[] = {static_cast<u64>(ui.renderer_text.last_error),
                              static_cast<u64>(ui.renderer_text.last_shape_error), ui.renderer_text.quad_count,
                              ui.renderer_text.batch_count};
        LogEvent("content_text_build_failed")
            .fields("build_error\0shape_error\0quads\0batches", render)
            .write(LogLevel::error, "render");
        const bool fallback_built = renderer_rebuild_shell_text(&g_app.renderer, application_theme());
        log_u64(fallback_built ? LogLevel::warning : LogLevel::error, "render",
                "content_text_shell_fallback", fallback_built ? 1u : 0u);
    }
    return coordinated.ok();
}

namespace {
bool theme_consumers_pending;
}
bool application_refresh_theme_consumers(bool typography_changed, bool geometry_changed) noexcept {
    const auto* styles = application_theme().styles;
    message_scene_bind_theme_styles(&g_app.message_scene, styles);
    message_composer_scene_bind_theme_styles(&g_app.message_composer_scene, styles);
    application_search_theme_changed();
    popup_scene_bind_theme_styles(&g_app.popup_scene, styles);
    if (typography_changed) {
        application_text_form_theme_changed();
        application_forum_form_theme_changed();
    }
    if (typography_changed && g_app.account_ui) {
        auto& ui = *g_app.account_ui;
        ui_text_measure_cache_invalidate(&ui.text_measure_cache);
        message_markdown_cache_clear(&ui.message_markdown_cache);
        ui.message_text.measurement_count = 0;
        ui.message_text.measurement_history_count = 0;
        ui.message_text.measurement_history_offset = 0;
        ui.message_poll_binding.backend_revision = renderer_text_measure_revision(g_app.renderer);
    }
    if (typography_changed || geometry_changed) {
        g_app.message_composer_scene.measured_row_height = 0;
        g_app.pane_layout_pending = true;
    }
    content_text_retention_invalidate(&g_app.renderer.content_text_retention);
    g_app.renderer.retained_presentation.valid = false;
    theme_consumers_pending = true;
    return application_request_frame();
}
bool application_synchronize_theme_consumers() noexcept {
    if (!theme_consumers_pending || !g_app.renderer_ready) return true;
    theme_consumers_pending = false;
    const bool ready =
        synchronize_shell_layout() &&
        (g_app.login.visible ? application_refresh_login_view() : refresh_account_text_for_layout()) &&
        application_settings_synchronize() && application_theme_editor_synchronize() &&
        application_text_form_synchronize() && application_forum_form_synchronize() &&
        application_search_synchronize() && application_composer_text_input_synchronize();
    if (!ready) theme_consumers_pending = true;
    return ready;
}

}
