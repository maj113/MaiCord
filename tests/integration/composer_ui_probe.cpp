#include "maicord/platform/window/win32.hpp"
#include "settings/emoji_preferences.hpp"
#include "../support/window_fixture.hpp"
#include "../support/model_store_fixtures.hpp"
#include "../support/composer_height_model.hpp"
#include "../support/account_module_fake.hpp"
#include "probe_account_ui.hpp"
#include "probe_present.hpp"
#include "../../tools/perf/probe_window.hpp"
#include "probe_glyph_ink.hpp"
#include "probe_capture.hpp"
#include "shell/state.hpp"
#include "shell/window_state.hpp"
#include "chat/composer/composer.hpp"
#include "chat/composer/input.hpp"
#include "chat/composer/reply_draft.hpp"
#include "chat/composer/commands.hpp"
#include "plugins/plugins.hpp"
#include "maicord/ui/chat/messages/text_coordinator.hpp"
#include "maicord/ui/theme/background_color_math.hpp"
#include "maicord/ui/chat/messages/author.hpp"
#include "maicord/core/log.hpp"
#include "maicord/core/memory.hpp"
#include "maicord/core/decimal.hpp"
#include "maicord/core/time.hpp"
#include "maicord/app/gateway/member_request_owner.hpp"
#include "../../src/render/d3d11/renderer_layout.hpp"
#include "maicord/render/d3d11/renderer_presentation.hpp"
#include "../support/application_action_captcha_stubs.hpp"

#include "maicord/core/win32_user.hpp"
#include "maicord/platform/window/key.hpp"
#include "maicord/sys/d3d11.hpp"
#include "maicord/model/guild/permission_bits.hpp"
#include "maicord/ui/media/picker.hpp"
#include "maicord/text/layout/pill_extent.hpp"
#include "../../src/app/chat/composer/game_search.hpp"
#include "../../src/app/settings/user_settings.hpp"
#include "../support/counted_text_measure.hpp"
#include "maicord/ui/text/timestamp_format.hpp"
#include "../support/test_output.hpp"

namespace maicord::app_detail {
constinit Application g_app{};
constinit D3D11Renderer Application::renderer{};
}
namespace maicord {
namespace composer_probe_detail {
using namespace app_detail;
constexpr u64 kGuild = 10, kSelf = 99, kSource = 21, kSourceMessage = 909, kTargetMessage = 900;
constexpr u32 kRows = 4;
struct Fixture {
    Theme theme;
    RoleRecord roles[2];
    PermissionOverwriteRecord overwrites[8];
    GuildRailRowWidget rail_rows[2];
    UiWidget rail_widgets[4];
    UiLayoutNode rail_nodes[4];
    ShellNavigationRowWidget navigation_rows[8];
    UiWidget navigation_widgets[34];
    UiLayoutNode navigation_nodes[34];
    UiWidget message_widgets[kRows * kMessageSceneWidgetsPerRow + 1];
    UiLayoutNode message_nodes[kRows * kMessageSceneWidgetsPerRow + 1];
    char composer_text[1024];
    TextHitSpan hit_spans[kTextHitSpanMaximum];
    TextHitRegion hit_scratch[kRendererContentHitRegionCapacity];
    TextDecoration decorations[kRendererTextDecorationCapacity];
    u16 channel_scratch[8];
    u8 visibility[8];
    ChannelSortKey channel_keys[8];
    u32 markdown[kMessageTextByteStyleScratchCapacity];
    TypingRecord typing_records[4];
    Utf8View typing, attachments;
    u32 picks, manages, gifs, stickers, emojis, history_calls, frame_requests;
    u32 emoji_loads;
    u32 attachment_queue_notices, unexpected_completions;
    u32 timestamp_pixel_proofs, clipped_timestamp_headers;
    GatewayMemberRequestOwner member_requests;
    u32 member_calls, member_cancels;
    bool commands_handled;
    // A selected command's chips and option bar, as application_commands_composer projects them.
    const MessageComposerProjectionContext* command;
    bool ready, refresh_ok;
    float expected_width;
};
Fixture* fixture;
bool WINAPI admit_member_query(void* instance, const GatewayGuildMemberRequest* request) noexcept {
    if (instance != fixture || !request)
        return false;
    ++fixture->member_calls;
    return gateway_member_request_admit(&fixture->member_requests, *request);
}
void WINAPI cancel_member_query(void* instance) noexcept {
    if (instance == fixture) {
        ++fixture->member_cancels;
        gateway_member_request_cancel_query(&fixture->member_requests);
    }
}
// A failed check goes to the log and to stdout, which CTest shows.
bool g_failure_reported = false;
bool require(bool value, u32 stage, const char* check = nullptr) noexcept {
    if (value)
        return true;
    g_failure_reported = true;
    log_u64(LogLevel::error, "probe", "composer_native_failure_stage", stage);
    char line[160];
    constexpr char prefix[] = "Composer UI probe failed: stage ";
    u32 bytes = sizeof(prefix) - 1;
    copy_bytes(line, prefix, bytes);
    bytes += decimal_write(line + bytes, stage);
    for (u32 i = 0; check && check[i] && bytes < sizeof(line) - 4; ++i) {
        if (i == 0)
            line[bytes++] = ' ';
        line[bytes++] = check[i];
    }
    line[bytes++] = '\r';
    line[bytes++] = '\n';
    DWORD written{};
    WriteFile(GetStdHandle(STD_OUTPUT_HANDLE), line, bytes, &written, nullptr);
    return false;
}

bool project() noexcept {
    if (!fixture || !fixture->ready)
        return true;
    auto& r = g_app.renderer;
    auto& ui = *g_app.account_ui;
    if (!require(navigation_view_rebuild(&ui.navigation_view, ui.chat_state).ok(), 230))
        return false;
    const auto reply = application_reply_draft();
    char reply_storage[kMessageComposerReplyLabelBytes]{};
    const auto reply_label = application_reply_draft_label({reply_storage, sizeof(reply_storage)});
    auto metrics = ui_guild_channel_shell_layout_metrics(kUiThemeMetricsDefault);
    metrics.flags = static_cast<u16>(metrics.flags & ~ui_shell_layout_members);
    metrics.member_sidebar_width = 0;
    // Compact available-width fixture topology only; the shipping minimum
    // (rail, sidebar and the minimum message width) stays enforced by the
    // application window, and that default width retains both rail and sidebar.
    if (r.width * 96.f / r.dpi <
        metrics.guild_rail_width + metrics.navigation_width + kUiShellMinimumMessageWidthDips)
        metrics.flags = static_cast<u16>(metrics.flags & ~ui_shell_layout_navigation);
    const float full_width = ui_scene_composer_width(metrics, r.width * 96.f / r.dpi);
    const bool command_bar = fixture->command && fixture->command->command_bar_name.bytes;
    // An attachment summary comes with its upload tile.
    UiComposerAttachmentTile tile{};
    tile.id = 1;
    tile.filename = fixture->attachments;
    const MessageComposerAttachmentInput attachments{fixture->attachments, true, true, false,
                                                     {&tile, fixture->attachments.bytes ? 1u : 0u}};
    const u8 attachment_row = message_composer_attachment_row(attachments);
    metrics.composer_height = message_composer_scene_cached_height(
        g_app.message_composer_scene, reply.message_id != 0, attachment_row, full_width, command_bar);
    MessageComposerProjectionContext projection{&ui.user_store, &ui.chat_state, kGuild};
    if (const auto* command = fixture->command) {
        projection.command = command->command;
        projection.option_chip_count = command->option_chip_count;
        copy_bytes(projection.option_chips, command->option_chips, sizeof(projection.option_chips));
        projection.command_bar_name = command->command_bar_name;
        projection.command_bar_detail = command->command_bar_detail;
        projection.command_bar_error = command->command_bar_error;
    }
    bool settled = false;
    for (u32 pass = 0; pass < 3; ++pass) {
        metrics.revision = 8100u + metrics.flags + ui_extent_units(metrics.composer_height) * 31u;
        if (!require(ui_scene_layout_with_metrics(&g_app.shell_scene, UiShellView::guild_channel, metrics,
                                                  r.width * 96.f / r.dpi, r.height * 96.f / r.dpi),
                     231) ||
            !guild_rail_scene_update(
                 &g_app.guild_rail_scene, &ui.navigation_view,
                 ui_scene_content_rectangle(g_app.shell_scene, UiSemantic::guild_navigation), 0)
                 .ok() ||
            !shell_navigation_scene_update(
                 &g_app.shell_navigation_scene, &ui.navigation_view,
                 ui_scene_content_rectangle(g_app.shell_scene, UiSemantic::channel_navigation), 0)
                 .ok() ||
            !message_composer_scene_update(
                 &g_app.message_composer_scene, &g_app.message_composer,
                 ui_scene_content_rectangle(g_app.shell_scene, UiSemantic::composer), true,
                 reply.message_id, reply_label, &projection, fixture->typing,
                 attachments, false, reply.mention_reply_author, true)
                 .ok())
            return false;
        float measured{};
        if (!require(renderer_measure_message_composer(&r, &measured), 232))
            return false;
        const float width = ui_rect_width(g_app.message_composer_scene.viewport);
        g_app.message_composer_scene.measured_row_height =
            measured -
            message_composer_scene_chrome_height(reply.message_id != 0, attachment_row, nullptr,
                                                 command_bar) -
            message_composer_scene_toolbar_height(width);
        if (measured == metrics.composer_height) {
            settled = true;
            break;
        }
        metrics.composer_height = measured;
    }
    if (!require(settled, 233) ||
        !message_scene_update(&g_app.message_scene,
                              ui_scene_content_rectangle(g_app.shell_scene, UiSemantic::message_view))
             .ok())
        return false;
    renderer_bind_navigation_view(&r, &ui.chat_state, &ui.user_store, &ui.navigation_view);
    r.message_measure_cache = &ui.text_measure_cache;
    renderer_bind_focus_owner(&r, g_app.context_focus);
    return message_text_coordinator_converge({&g_app.message_scene, &ui.message_text, &ui.text_measure_cache,
                                              &ui.chat_state, &ui.user_store, &ui.navigation_view, &fixture->theme,
                                              1'759'667'400ull, static_cast<u16>(r.dpi), nullptr})
               .ok() &&
           renderer_rebuild_content_text(&r, fixture->theme);
}

bool initialize(HWND window) noexcept {
    auto& ui = *g_app.account_ui;
    g_app.window = win32_window(window);
    g_app.account.instance = fixture;
    g_app.account.status.running = true;
    g_app.account.status.profile_id = 9;
    g_app.plugin_account_scope_serial = 7;
    g_app.login.caret_blink_ms = INFINITE;
    if (!require(
            chat_state_store_initialize(&ui.chat_state, {ui.guild_record_storage, 2},
                                           {ui.guild_order_storage, 2}, {ui.channel_record_storage, 8},
                                           {ui.channel_order_storage, 8}, {ui.chat_state_name_storage, 4096}) &&
                chat_state_store_bind_permissions(&ui.chat_state, {fixture->roles, 2},
                                                     {fixture->overwrites, 8}) &&
                user_store_initialize_owned(&ui.user_store, 4, 1024) &&
                navigation_view_initialize(
                    &ui.navigation_view, {ui.navigation_guild_rows, 2}, {ui.navigation_channel_rows, 8},
                    {fixture->channel_scratch, 8}, {fixture->visibility, 8}, {fixture->channel_keys, 8}) &&
                typing_store_initialize(&ui.typing_store, {fixture->typing_records, 4}),
            201))
        return false;
    if (!require(
            message_view_runtime_initialize(&g_app.message_view, ui_extent_units(80), 1, false).ok() &&
                message_rich_store_initialize_owned_sparse(&ui.message_rich_store, &ui.message_rich_record_storage,
                                                           kMessageViewItemCapacity,
                                                           {ui.message_rich_order, kMessageViewItemCapacity},
                                                           {ui.message_rich_text, kMessageRichTextCapacity}) &&
                message_view_runtime_bind_rich_store(&g_app.message_view, &ui.message_rich_store).ok() &&
                ui_scene_initialize_bootstrap(&g_app.shell_scene) &&
                ui_scene_layout_with_metrics(&g_app.shell_scene, UiShellView::guild_channel,
                                             ui_guild_channel_shell_layout_metrics(kUiThemeMetricsDefault), 624,
                                             600) &&
                guild_rail_scene_initialize(&g_app.guild_rail_scene, {fixture->rail_rows, 2},
                                            {fixture->rail_widgets, 4}, {fixture->rail_nodes, 4}) &&
                shell_navigation_scene_initialize(
                    &g_app.shell_navigation_scene, {fixture->navigation_rows, 8},
                    {fixture->navigation_widgets, 34}, {fixture->navigation_nodes, 34}) &&
                message_scene_initialize_owned(
                    &g_app.message_scene, &g_app.message_view.timeline, kRows, 1,
                    {fixture->message_widgets, kRows * kMessageSceneWidgetsPerRow + 1},
                    {fixture->message_nodes, kRows * kMessageSceneWidgetsPerRow + 1}) &&
                message_composer_initialize(&g_app.message_composer,
                                            {fixture->composer_text, sizeof(fixture->composer_text)}) &&
                message_composer_enable_history(&g_app.message_composer, 8192) &&
                message_composer_scene_initialize_owned(&g_app.message_composer_scene) &&
                message_draft_store_initialize(&ui.message_drafts, {ui.message_draft_records, 4},
                                               {ui.message_draft_text, 8192}) &&
                message_composer_controller_initialize(
                    &ui.message_composer_controller, &g_app.message_composer, &ui.message_drafts,
                    &g_app.message_view.timeline, {ui.message_request_text, kMessageRequestTextCapacity}),
            202))
        return false;
    auto& text = probe_bind_renderer_text(ui, fixture->hit_spans, fixture->hit_scratch, fixture->decorations);
    message_text_presentation_initialize(&ui.message_text, {ui.message_text_commands, kMaximumMessageTextCommands},
                                         {ui.message_text_utf8, kMaximumMessageTextUtf8Bytes},
                                         {ui.message_text_styles, kMaximumMessageTextStyleSpans},
                                         {ui.message_text_semantics, kMaximumMessageTextSemantics},
                                         {ui.message_text_measurements, kMaximumMessageTextMeasurements},
                                         {ui.message_text_spoiler_reveals, kMaximumMessageTextSpoilerReveals},
                                         {fixture->markdown, kMessageTextByteStyleScratchCapacity});
    if (!require(ui_text_measure_cache_initialize(
                         &ui.text_measure_cache,
                         {ui.message_text_measure_cache_records, kMaximumMessageTextMeasureCacheRecords},
                         renderer_text_measure_backend, &g_app.renderer) &&
                     renderer_bind_ui_scene(&g_app.renderer, &g_app.shell_scene) &&
                     renderer_bind_guild_rail_scene(&g_app.renderer, &g_app.guild_rail_scene) &&
                     renderer_bind_shell_navigation_scene(&g_app.renderer, &g_app.shell_navigation_scene) &&
                     renderer_bind_message_scene(&g_app.renderer, &g_app.message_scene) &&
                     renderer_bind_message_composer_scene(&g_app.renderer, &g_app.message_composer_scene) &&
                     renderer_bind_text_storage(&g_app.renderer, &text) &&
                     renderer_bind_message_text_presentation(&g_app.renderer, &ui.message_text),
                 203))
        return false;
    if (!require(
            chat_state_store_upsert_guild(&ui.chat_state, {kGuild, utf8_literal("Native composer"),
                                                                 GuildMutationKind::create, 98})
                    .ok() &&
                chat_state_store_upsert_role(
                    &ui.chat_state,
                    {kGuild,
                     kGuild,
                     kPermissionViewChannel | kPermissionReadMessageHistory |
                         kPermissionSendMessages | kPermissionAttachFiles,
                     {}}) &&
                chat_state_store_set_self_roles(&ui.chat_state, kGuild, 98, kSelf, {}) &&
                chat_state_store_upsert_channel(
                    &ui.chat_state, {kSource, kGuild, 0, utf8_literal("compose-review"), 0, 0, 0})
                    .ok() &&
                user_store_upsert(&ui.user_store, kSelf, utf8_literal("Alex"),
                                          utf8_literal("alex"))
                    .ok() &&
                user_store_upsert(&ui.user_store, 98, utf8_literal("Avery"),
                                          utf8_literal("avery"))
                    .ok(),
            204))
        return false;
    chat_state_store_recompute_guild_permissions(&ui.chat_state, kGuild);
    if (!require(
            chat_state_store_select_channel(&ui.chat_state, kSource).ok() &&
                message_composer_controller_select_channel(&ui.message_composer_controller, kSource).ok(),
            205))
        return false;
    ui.active_channel_id = kSource;
    GatewayMessageEvent message{};
    message.id = kSourceMessage;
    message.channel_id = kSource;
    message.author_id = 98;
    message.timestamp_ms = 1'759'667'400'000ull;
    message.content = utf8_literal("Write a clear reply, <@98>, in your preferred language.");
    message.fields = gateway_message_field_id | gateway_message_field_channel_id |
                     gateway_message_field_author_id | gateway_message_field_timestamp |
                     gateway_message_field_content;
    if (!require(message_timeline_apply_created(&g_app.message_view.timeline, message).ok(), 206))
        return false;
    fixture->ready = true;
    return project();
}

bool geometry() noexcept {
    auto& scene = g_app.message_composer_scene;
    const auto* edit = message_composer_scene_layout_node(scene, MessageComposerControl::edit);
    if (!require(edit != nullptr, 220))
        return false;
    if (!require(ui_rect_width(scene.viewport) == fixture->expected_width, 221) ||
        !require(scene.widgets.count == kMessageComposerWidgetCapacity, 223))
        return false;
    const MessageComposerControl controls[]{MessageComposerControl::add_attachment,
                                            MessageComposerControl::edit,
                                            MessageComposerControl::gif,
                                            MessageComposerControl::sticker,
                                            MessageComposerControl::emoji,
                                            MessageComposerControl::send};
    UiRect regions[6]{};
    for (u32 i = 0; i < 6; ++i) {
        if (!message_composer_scene_control_visible(scene, controls[i])) {
            // GIF and sticker fold into the emoji picker between the compact
            // and inline widths; folded buttons take no space or focus.
            if (!require((controls[i] == MessageComposerControl::gif ||
                          controls[i] == MessageComposerControl::sticker) &&
                             fixture->expected_width >= kComposerCompactWidth &&
                             fixture->expected_width < kComposerInlineWidth &&
                             !message_composer_scene_focus_control(&scene, controls[i]),
                         246))
                return false;
            continue;
        }
        const auto* node = message_composer_scene_layout_node(scene, controls[i]);
        if (!require(node && ui_rect_has_area(node->rectangle) &&
                         ui_rect_equal(node->rectangle,
                                       ui_rect_intersection(node->rectangle, node->clip_rectangle)),
                     224))
            return false;
        const bool send = controls[i] == MessageComposerControl::send;
        // A selected command's icon replaces Add and takes no input.
        const bool command_icon =
            controls[i] == MessageComposerControl::add_attachment && scene.command.name_bytes != 0;
        const bool enabled = (!send || message_composer_scene_can_send(scene)) && !command_icon;
        if (send && !require(ui_widget_manager_input_enabled(scene.widgets, scene.send) == enabled, 225))
            return false;
        const auto expected = enabled ? controls[i] : MessageComposerControl::none;
        if (!require(message_composer_scene_hit_test(
                         scene, (node->rectangle.left + node->rectangle.right) * .5f,
                         (node->rectangle.top + node->rectangle.bottom) * .5f) == expected,
                     226))
            return false;
        regions[i] = node->rectangle;
        for (u32 j = 0; j < i; ++j)
            if (ui_rect_has_area(ui_rect_intersection(regions[i], regions[j])))
                return false;
    }
    if (message_composer_scene_toolbar_height(fixture->expected_width) > 0.f) {
        const auto* toolbar = ui_widget_manager_layout_node(scene.widgets, scene.controls);
        if (!require(toolbar != nullptr, 227))
            return false;
        const float gap = toolbar->spec.style.gap;
        if (!require(regions[2].top + .01f >= regions[1].bottom + gap, 228))
            return false;
        for (u32 i = 3; i < 6; ++i) {
            const bool same_row = regions[i].top == regions[i - 1].top;
            if (!require(same_row ? regions[i].left + .01f >= regions[i - 1].right + gap
                                  : regions[i].top + .01f >= regions[i - 1].bottom + gap &&
                                        regions[i].left == regions[2].left,
                         229))
                return false;
        }
        if (fixture->expected_width == 232.f &&
            !require(ui_rect_width(edit->content_rectangle) >= 168.f &&
                         message_composer_scene_toolbar_height(232.f) == 36.f,
                     237))
            return false;
        if (fixture->expected_width == 160.f &&
            !require(regions[2].top == regions[3].top && regions[3].top == regions[4].top &&
                         regions[5].top > regions[4].top &&
                         message_composer_scene_toolbar_height(160.f) == 72.f,
                     238))
            return false;
    }
    // The 624-DIP window minimum keeps a single editor row: attach, editor,
    // emoji and send share it with at least 156 DIP of editable width.
    if (fixture->expected_width == 304.f &&
        !require(message_composer_scene_toolbar_height(304.f) == 0.f &&
                     ui_rect_width(edit->content_rectangle) >= 156.f && regions[4].top == regions[0].top &&
                     regions[5].top == regions[0].top && regions[4].left + .01f >= regions[1].right,
                 245))
        return false;
    if (message_composer_scene_toolbar_height(fixture->expected_width) == 0.f &&
        regions[4].top != regions[0].top)
        return false;
    return true;
}

bool pixel_color(const D3D11_MAPPED_SUBRESOURCE& mapped, UiRect region, Color wanted,
                 u32 minimum_pixels = 24, bool check_contrast = false) noexcept {
    const auto& r = g_app.renderer;
    const float scale = r.dpi / 96.f;
    u32 pixels{}, contrasted{};
    const u32 background_x = minimum(r.width - 1, static_cast<u32>(maximum(0.f, region.left * scale + 1)));
    const u32 background_y = minimum(r.height - 1, static_cast<u32>(maximum(0.f, region.top * scale + 1)));
    const auto* background_pixel =
        static_cast<const u8*>(mapped.pData) + background_y * mapped.RowPitch + background_x * 4;
    const double background = background_color_luminance(
        {background_pixel[2] / 255.f, background_pixel[1] / 255.f, background_pixel[0] / 255.f, 1});
    for (u32 i = 0; i < r.content_text->quad_count; ++i) {
        const auto& q = r.content_text->quads[i];
        if (q.color.red != wanted.red || q.color.green != wanted.green || q.color.blue != wanted.blue)
            continue;
        const auto bounds = ui_rect_intersection(region, {q.left, q.top, q.right, q.bottom});
        if (!ui_rect_has_area(bounds))
            continue;
        const i32 expected[]{static_cast<i32>(wanted.blue * 255 + .5f),
                             static_cast<i32>(wanted.green * 255 + .5f),
                             static_cast<i32>(wanted.red * 255 + .5f)};
        for (i32 y = maximum(0, static_cast<i32>(bounds.top * scale));
             y < minimum(static_cast<i32>(r.height), static_cast<i32>(bounds.bottom * scale + 1)); ++y)
            for (i32 x = maximum(0, static_cast<i32>(bounds.left * scale));
                 x < minimum(static_cast<i32>(r.width), static_cast<i32>(bounds.right * scale + 1)); ++x) {
                const auto* p = static_cast<const u8*>(mapped.pData) + y * mapped.RowPitch + x * 4;
                i32 distance{};
                for (u32 c = 0; c < 3; ++c) {
                    const auto d = p[c] - expected[c];
                    distance += d < 0 ? -d : d;
                }
                if (distance <= 48) {
                    ++pixels;
                    const double ink =
                        background_color_luminance({p[2] / 255.f, p[1] / 255.f, p[0] / 255.f, 1});
                    const double contrast =
                        (maximum(ink, background) + .05) / (minimum(ink, background) + .05);
                    if (contrast >= 4.5)
                        ++contrasted;
                    if (pixels >= minimum_pixels && (!check_contrast || contrasted >= 6))
                        return true;
                }
            }
    }
    return false;
}

bool visual_contract(const D3D11_MAPPED_SUBRESOURCE& mapped) noexcept {
    auto& scene = g_app.message_composer_scene;
    auto& r = g_app.renderer;
    if (!require(geometry(), 210))
        return false;
    const auto* edit = message_composer_scene_layout_node(scene, MessageComposerControl::edit);
    if (!edit)
        return false;
    const auto bounds = ui_rect_intersection(edit->content_rectangle, edit->clip_rectangle);
    if (!g_app.message_composer.bytes) {
        if (!require(pixel_color(mapped, bounds, fixture->theme.text_secondary, 24, true), 211))
            return false;
    } else if (!require(pixel_color(mapped, bounds, fixture->theme.text_primary), 212))
        return false;
    bool timestamp = false;
    bool clipped_timestamp = false;
    const auto& text = g_app.account_ui->message_text;
    for (u32 i = 0; i < text.command_count; ++i) {
        const auto& command = text.commands[i];
        if (command.message_id != kSourceMessage)
            continue;
        MessageAuthorLayout header{};
        if (!message_author_layout(g_app.message_scene, command, g_app.account_ui->chat_state,
                                   g_app.account_ui->user_store, &g_app.account_ui->text_measure_cache,
                                   fixture->theme, &header))
            continue;
        const auto timestamp_bounds =
            ui_rect_intersection(header.timestamp.rectangle, header.timestamp.clip);
        if (fixture->expected_width == 160.f) {
            if (!require(command.styles.count > 1, 241))
                return false;
            const auto& tail = command.styles[1];
            if (!require(tail.byte_count && tail.byte_offset <= command.text.bytes &&
                             tail.byte_count <= command.text.bytes - tail.byte_offset,
                         242))
                return false;
            const Utf8View label{command.text.data + tail.byte_offset, tail.byte_count};
            const TextStyleSpan style{0, label.bytes, tail.flags};
            UiTextMeasureValue measured{};
            const UiTextMeasureRequest request{{command.message_id, 0, command.message_revision, 0, 0},
                                               label,
                                               {&style, 1},
                                               {1024.f, 64.f},
                                               true};
            if (!require(renderer_text_measure_backend(&r, request, &measured) &&
                             measured.line_count == 1 && measured.size.width > 0.f,
                         243))
                return false;
            const bool fits = header.timestamp.text.bytes && ui_rect_has_area(timestamp_bounds) &&
                              measured.size.width <= ui_rect_width(timestamp_bounds) + .01f &&
                              measured.size.height <= ui_rect_height(timestamp_bounds) + .01f;
            u32 secondary_quads{};
            for (u32 q = 0; q < r.content_text->quad_count; ++q) {
                const auto& glyph = r.content_text->quads[q];
                if (glyph.color.red == fixture->theme.text_secondary.red &&
                    glyph.color.green == fixture->theme.text_secondary.green &&
                    glyph.color.blue == fixture->theme.text_secondary.blue &&
                    ui_rect_has_area(ui_rect_intersection(
                        timestamp_bounds, {glyph.left, glyph.top, glyph.right, glyph.bottom})))
                    ++secondary_quads;
            }
            log_u64(LogLevel::info, "composer_timestamp160", "natural_width_milli",
                    static_cast<u64>(measured.size.width * 1000.f));
            log_u64(LogLevel::info, "composer_timestamp160", "visible_width_milli",
                    static_cast<u64>(maximum(0.f, ui_rect_width(timestamp_bounds)) * 1000.f));
            log_u64(LogLevel::info, "composer_timestamp160", "projected_bytes",
                    header.timestamp.text.bytes);
            log_u64(LogLevel::info, "composer_timestamp160", "secondary_quads", secondary_quads);
            if (!fits) {
                // The compact composer fixture also narrows the timeline. Its
                // avatar and measured author may leave only a timestamp
                // fragment, which cannot establish full timestamp contrast.
                if (!require(measured.size.width > ui_rect_width(timestamp_bounds) + .01f &&
                                 (!header.timestamp.text.bytes ||
                                  header.timestamp.rectangle.left >= header.name.rectangle.right + 8.f) &&
                                 (!secondary_quads ||
                                  pixel_color(mapped, timestamp_bounds, fixture->theme.text_secondary, 1)),
                             244))
                    return false;
                clipped_timestamp = true;
                continue;
            }
        }
        if (header.timestamp.text.bytes)
            timestamp =
                timestamp || pixel_color(mapped, timestamp_bounds, fixture->theme.text_secondary, 24, true);
    }
    if (!require(timestamp || clipped_timestamp, 213))
        return false;
    fixture->timestamp_pixel_proofs += timestamp ? 1u : 0u;
    fixture->clipped_timestamp_headers += clipped_timestamp ? 1u : 0u;
    if (g_app.message_composer.anchor != g_app.message_composer.caret &&
        !require(r.composer_layout.selection_count > 0, 214))
        return false;
    if (g_app.message_composer.anchor != g_app.message_composer.caret) {
        const float scale = r.dpi / 96.f;
        const u32 sx = minimum(r.width - 1, static_cast<u32>(maximum(0.f, bounds.right * scale - 1)));
        const u32 sy = minimum(r.height - 1, static_cast<u32>(maximum(0.f, bounds.top * scale + 1)));
        const auto* background = static_cast<const u8*>(mapped.pData) + sy * mapped.RowPitch + sx * 4;
        const i32 expected[]{
            static_cast<i32>(background[0] * .62f + fixture->theme.accent.blue * 255.f * .38f + .5f),
            static_cast<i32>(background[1] * .62f + fixture->theme.accent.green * 255.f * .38f + .5f),
            static_cast<i32>(background[2] * .62f + fixture->theme.accent.red * 255.f * .38f + .5f)};
        u32 selection_pixels{};
        for (u32 i = 0; i < r.content_text->quad_count; ++i) {
            const auto& q = r.content_text->quads[i];
            if (q.color.alpha != .38f || q.color.red != fixture->theme.accent.red ||
                q.color.green != fixture->theme.accent.green || q.color.blue != fixture->theme.accent.blue)
                continue;
            const auto clipped = ui_rect_intersection(bounds, {q.left, q.top, q.right, q.bottom});
            for (i32 y = maximum(0, static_cast<i32>(clipped.top * scale));
                 y < minimum(static_cast<i32>(r.height), static_cast<i32>(clipped.bottom * scale)); ++y)
                for (i32 x = maximum(0, static_cast<i32>(clipped.left * scale));
                     x < minimum(static_cast<i32>(r.width), static_cast<i32>(clipped.right * scale)); ++x) {
                    const auto* pixel = static_cast<const u8*>(mapped.pData) + y * mapped.RowPitch + x * 4;
                    i32 distance{};
                    for (u32 c = 0; c < 3; ++c) {
                        const i32 difference = pixel[c] - expected[c];
                        distance += difference < 0 ? -difference : difference;
                    }
                    if (distance <= 24)
                        ++selection_pixels;
                }
        }
        if (!require(selection_pixels >= 24, 217))
            return false;
    }
    if (g_app.message_composer.focused && !require(scene.caret_visible && r.composer_layout.active, 215))
        return false;
    if (g_app.message_composer.focused) {
        const float scale = r.dpi / 96.f;
        const i32 x = maximum(static_cast<i32>(bounds.left * scale),
                              minimum(static_cast<i32>(bounds.right * scale) - 1,
                                      static_cast<i32>(r.composer_layout.caret.left * scale + .5f)));
        const i32 top = maximum(0, static_cast<i32>(r.composer_layout.caret.top * scale + .5f));
        const i32 bottom = minimum(
            static_cast<i32>(r.height),
            static_cast<i32>((r.composer_layout.caret.top + r.composer_layout.caret.height) * scale));
        u32 caret_pixels{};
        for (i32 y = top; y < bottom; ++y) {
            const auto* pixel = static_cast<const u8*>(mapped.pData) + y * mapped.RowPitch + x * 4;
            const i32 channels[]{static_cast<i32>(fixture->theme.text_primary.blue * 255.f + .5f),
                                 static_cast<i32>(fixture->theme.text_primary.green * 255.f + .5f),
                                 static_cast<i32>(fixture->theme.text_primary.red * 255.f + .5f)};
            i32 delta{};
            for (u32 c = 0; c < 3; ++c) {
                const i32 difference = pixel[c] - channels[c];
                delta += difference < 0 ? -difference : difference;
            }
            if (delta <= 24)
                ++caret_pixels;
        }
        if (!require(caret_pixels >= 2, 216))
            return false;
    }
    return true;
}

bool capture(const wchar_t* filename) noexcept {
    return probe_capture_composer_frame(
        filename, fixture->theme, fixture->typing, kSourceMessage, kTargetMessage, project,
        [](bool value, u32 stage) noexcept { return require(value, stage); }, visual_contract);
}

struct Keyboard {
    BYTE prior[256];
    bool valid;
    Keyboard(bool control = false, bool shift = false) noexcept : valid(GetKeyboardState(prior) != FALSE) {
        BYTE keys[256]{};
        keys[key::ctrl] = control ? 0x80 : 0;
        keys[key::shift] = shift ? 0x80 : 0;
        valid = valid && SetKeyboardState(keys) != FALSE;
    }
    ~Keyboard() noexcept {
        if (valid)
            SetKeyboardState(prior);
    }
};
bool key(u32 code, bool control = false, bool shift = false) noexcept {
    Keyboard keyboard(control, shift);
    return keyboard.valid && handle_composer_key(code) && fixture->refresh_ok;
}
bool text(Utf8View expected, const wchar_t* value) noexcept {
    if (!focus_message_composer_control(MessageComposerControl::edit) || !key('A', true) || !key(key::backspace))
        return false;
    Keyboard keyboard;
    if (!keyboard.valid)
        return false;
    for (u32 i = 0; value[i]; ++i)
        if (!handle_composer_character(value[i]))
            return false;
    return utf8_equal(message_composer_text(g_app.message_composer), expected) && project();
}
bool resize(u32 width, u32 height, u32 dpi, float composer_width) noexcept {
    fixture->expected_width = composer_width;
    renderer_set_dpi(&g_app.renderer, dpi);
    return require(renderer_resize(&g_app.renderer, width, height), 234) && require(project(), 235) &&
           require(geometry(), 236);
}
LPARAM center(MessageComposerControl control) noexcept {
    const auto* node = message_composer_scene_layout_node(g_app.message_composer_scene, control);
    if (!node)
        return 0;
    const float scale = g_app.renderer.dpi / 96.f;
    return MAKELPARAM(static_cast<u16>((node->rectangle.left + node->rectangle.right) * .5f * scale),
                      static_cast<u16>((node->rectangle.top + node->rectangle.bottom) * .5f * scale));
}
bool pointer(MessageComposerControl control) noexcept {
    if (!project())
        return false;
    const auto point = center(control);
    if (message_composer_scene_hit_test(
            g_app.message_composer_scene, static_cast<short>(LOWORD(point)) * 96.f / g_app.renderer.dpi,
            static_cast<short>(HIWORD(point)) * 96.f / g_app.renderer.dpi) != control)
        return false;
    const bool result = handle_composer_click(window_test::pointer_down(window_test::x_of(point), window_test::y_of(point)));
    end_message_composer_pointer_selection();
    return result && fixture->refresh_ok;
}
bool button(MessageComposerControl control) noexcept {
    Keyboard keyboard;
    if (!keyboard.valid || !focus_message_composer_control(control))
        return false;
    return handle_composer_button_key(key::space, true, false) &&
           handle_composer_button_key(key::space, true, true) &&
           handle_composer_button_key(key::space, false, false) && fixture->refresh_ok;
}
bool disabled_send() noexcept {
    const auto queued = g_app.account_ui->message_composer_controller.queued;
    const auto history = fixture->history_calls;
    if (g_app.message_composer.bytes || message_composer_scene_can_send(g_app.message_composer_scene) ||
        handle_composer_click(window_test::pointer_down(window_test::x_of(center(MessageComposerControl::send)), window_test::y_of(center(MessageComposerControl::send)))) ||
        focus_message_composer_control(MessageComposerControl::send))
        return false;
    Keyboard keyboard;
    if (!keyboard.valid)
        return false;
    handle_composer_button_key(key::space, true, false);
    handle_composer_button_key(key::space, false, false);
    return g_app.account_ui->message_composer_controller.queued == queued &&
           fixture->history_calls == history && !g_app.button_keyboard.pressed.manager;
}
bool compact160_routes() noexcept {
    const MessageComposerControl controls[]{MessageComposerControl::add_attachment,
                                            MessageComposerControl::gif, MessageComposerControl::sticker,
                                            MessageComposerControl::emoji};
    u32* counts[]{&fixture->picks, &fixture->gifs, &fixture->stickers, &fixture->emojis};
    const auto queued = g_app.account_ui->message_composer_controller.queued;
    const auto history = fixture->history_calls;
    for (u32 i = 0; i < 4; ++i) {
        const auto before = *counts[i];
        if (!require(pointer(controls[i]) && *counts[i] == before + 1 && button(controls[i]) &&
                         *counts[i] == before + 2 && !g_app.button_keyboard.pressed.manager,
                     239))
            return false;
    }
    // The final wrapped Send target must be reachable, but this viewport
    // case cancels its held key instead of adding another queue request.
    Keyboard keyboard;
    if (!require(keyboard.valid && handle_composer_hover(window_test::pointer_move(window_test::x_of(center(MessageComposerControl::send)), window_test::y_of(center(MessageComposerControl::send)))) &&
                     focus_message_composer_control(MessageComposerControl::send) &&
                     handle_composer_button_key(key::space, true, false) &&
                     handle_composer_button_key(key::space, true, true) &&
                     handle_composer_button_key(key::escape, true, false) &&
                     handle_composer_button_key(key::space, false, false) &&
                     !g_app.button_keyboard.pressed.manager &&
                     g_app.account_ui->message_composer_controller.queued == queued &&
                     fixture->history_calls == history && pointer(MessageComposerControl::edit),
                 240))
        return false;
    return fixture->refresh_ok;
}
bool routing() noexcept {
    const MessageComposerControl controls[]{MessageComposerControl::add_attachment, MessageComposerControl::gif,
                                            MessageComposerControl::sticker, MessageComposerControl::emoji};
    u32* counts[]{&fixture->picks, &fixture->gifs, &fixture->stickers, &fixture->emojis};
    for (u32 i = 0; i < 4; ++i) {
        const auto before = *counts[i];
        if (!pointer(controls[i]) || *counts[i] != before + 1 || !button(controls[i]) ||
            *counts[i] != before + 2 || g_app.button_keyboard.pressed.manager)
            return false;
    }
    if (!application_reply_draft_set(kSourceMessage, true) || !project() ||
        !pointer(MessageComposerControl::reply_mention) || application_reply_draft().mention_reply_author ||
        !button(MessageComposerControl::reply_mention) || !application_reply_draft().mention_reply_author)
        return false;
    if (!pointer(MessageComposerControl::cancel_reply) || application_reply_draft().message_id ||
        !application_reply_draft_set(kSourceMessage) || !project() ||
        !button(MessageComposerControl::cancel_reply) || application_reply_draft().message_id)
        return false;
    fixture->attachments = {};
    fixture->typing = {};
    if (!text(utf8_literal("Pointer send through the real queue"), L"Pointer send through the real queue"))
        return false;
    const u32 queued = g_app.account_ui->message_composer_controller.queued;
    if (!pointer(MessageComposerControl::send) ||
        g_app.account_ui->message_composer_controller.queued != queued + 1 || g_app.message_composer.bytes)
        return false;
    if (!text(utf8_literal("Keyboard send through the real queue"),
              L"Keyboard send through the real queue") ||
        !button(MessageComposerControl::send) ||
        g_app.account_ui->message_composer_controller.queued != queued + 2 || g_app.message_composer.bytes)
        return false;
    return fixture->history_calls == 2;
}

bool stale_geometry() noexcept {
    auto& r = g_app.renderer;
    auto& scene = g_app.message_composer_scene;
    if (!project() || !text_composer_layout_current(r.composer_layout, scene))
        return false;
    const auto prior = scene.viewport;
    auto resized = prior;
    resized.right = resized.left + 232;
    const MessageComposerProjectionContext projection{&g_app.account_ui->user_store,
                                                      &g_app.account_ui->chat_state, kGuild};
    if (!message_composer_scene_update(&scene, &g_app.message_composer, resized, true, 0, {}, &projection)
             .ok() ||
        text_composer_layout_current(r.composer_layout, scene) || !project() ||
        !text_composer_layout_current(r.composer_layout, scene))
        return false;
    if (message_composer_select_all(&g_app.message_composer) != MessageComposerResult::changed ||
        text_composer_layout_current(r.composer_layout, scene) || !refresh_message_composer_ui() ||
        !text_composer_layout_current(r.composer_layout, scene))
        return false;
    const u64 old_document = g_app.message_composer.document_identity;
    if (!message_composer_restore(&g_app.message_composer, kSource, utf8_literal("Restored source 😀"), 0,
                                  0) ||
        old_document == g_app.message_composer.document_identity ||
        text_composer_layout_current(r.composer_layout, scene) || !refresh_message_composer_ui() ||
        !text_composer_layout_current(r.composer_layout, scene))
        return false;
    auto& model = g_app.message_composer;
    const u32 anchor = model.anchor, caret = model.caret;
    // Reject offsets inside the final emoji and beyond the document even
    // when revision stamps still describe the current layout.
    const u32 invalid_positions[]{model.bytes - 1, model.bytes + 1};
    for (const u32 position : invalid_positions) {
        model.anchor = position;
        const bool bad_anchor = !text_composer_layout_current(r.composer_layout, scene);
        model.anchor = anchor;
        model.caret = position;
        const bool bad_caret = !text_composer_layout_current(r.composer_layout, scene);
        model.caret = caret;
        if (!bad_anchor || !bad_caret) return false;
    }
    return text_composer_layout_current(r.composer_layout, scene);
}

bool warm(u32 sample) noexcept {
    for (u32 i = 0; i < 4; ++i)
        if (!project() || !probe_present(&g_app.renderer, fixture->theme))
            return false;
    auto& r = g_app.renderer;
    auto& scene = g_app.message_composer_scene;
    auto& controller = g_app.account_ui->message_composer_controller;
    const auto counters = [&](u32 (&out)[14]) noexcept {
        const u32 values[]{scene.layout_passes,
                           g_app.shell_scene.layout_passes,
                           r.composer_layout.builds,
                           r.content_text->rebuilds,
                           r.glyph_text.cache_builds,
                           r.paint_stream_builds,
                           r.paint_instance_uploads,
                           r.text_instance_uploads,
                           r.media_instance_uploads,
                           r.painted_frames,
                           text_measure_calls(&g_app.account_ui->text_measure_cache),
                           controller.drafts->revision,
                           controller.queued,
                           fixture->frame_requests};
        copy_bytes(out, values, sizeof(values));
    };
    u32 before[14];
    counters(before);
    const u64 signature = scene.display_signature;
    const auto arena = scene.owned_storage.committed;
    const auto edit_arena = r.composer_layout.storage.arena.committed;
    for (u32 i = 0; i < 8; ++i) {
        application_tick_message_composer_caret(clock_monotonic_milliseconds());
        if (!project() || !probe_present(&r, fixture->theme))
            return false;
    }
    u32 after[14];
    counters(after);
    constexpr const char* names[]{"composer_layout_delta", "shell_layout_delta",
                                  "edit_shape_delta",   "text_build_delta",      "glyph_cache_delta",
                                  "paint_build_delta",  "paint_upload_delta",    "text_upload_delta",
                                  "media_upload_delta", "painted_delta",         "measure_delta",
                                  "draft_commit_delta", "queued_delta",          "frame_request_delta"};
    bool valid = scene.display_signature == signature &&
                 scene.owned_storage.committed == arena &&
                 r.composer_layout.storage.arena.committed == edit_arena && arena > 0 &&
                 arena <= scene.owned_storage.reserved;
    log_u64(LogLevel::info, "composer_warm", "sample", sample);
    for (u32 i = 0; i < 14; ++i) {
        log_u64(LogLevel::info, "composer_warm", names[i], after[i] - before[i]);
        valid = valid && after[i] == before[i];
    }
    log_u64(LogLevel::info, "composer_warm", "scene_committed_bytes", scene.owned_storage.committed);
    log_u64(LogLevel::info, "composer_warm", "scene_reserved_bytes", scene.owned_storage.reserved);
    log_u64(LogLevel::info, "composer_warm", "scene_committed_delta",
            scene.owned_storage.committed - arena);
    log_u64(LogLevel::info, "composer_warm", "edit_geometry_committed_delta",
            r.composer_layout.storage.arena.committed - edit_arena);
    log_u64(LogLevel::info, "composer_warm", "display_signature_changed",
            scene.display_signature != signature);
    return valid;
}

// Typing dots steps: each patches the dots' three quads in the retained
// stream, uploads only them and presents only their damage; the pixels match
// a full rebuild at the same phase. Once the instance buffer's tail is spent,
// a step uploads the whole stream once and the ring restarts.
bool typing_dots_steps() noexcept {
    auto& r = g_app.renderer;
    auto& scene = g_app.message_composer_scene;
    const auto& theme = fixture->theme;
    fixture->typing = utf8_literal("Avery is typing…");
    if (!require(project(), 240, "project"))
        return false;
    const auto* typing = message_composer_scene_layout_node(scene, MessageComposerControl::typing_indicator);
    if (!require(typing && r.content_text && r.message_composer_scene == &scene &&
                     message_composer_scene_typing_label(scene).bytes,
                 240, "typing_row"))
        return false;
    scene.typing_dots = true;
    // These presents only settle the two flip buffers; display pacing is not
    // under test. Each takes its slot as an accepted BeginFrame would, so a
    // slowly composing desktop (a software adapter) cannot time the wait out.
    const auto present = [&]() noexcept {
        if (r.graphics.surface.frame_latency_waitable)
            r.begin_frame_permit = true;
        return probe_present(&r, theme);
    };
    const auto full = [&]() noexcept {
        presentation_damage_invalidate_full(&r.presentation_damage);
        return present();
    };
    const auto paint = [&]() noexcept {
        return d3d11_renderer_paint_layout(&r, theme, renderer_capture_presentation_stamp(r, theme));
    };
    // The dots' box with the damage fringe, in pixels.
    const float scale = r.dpi / 96.f;
    const UiRect row = ui_typing_dots_row({typing->rectangle.left, typing->rectangle.top + kUiTypingLabelDrop,
                                           typing->rectangle.right, typing->rectangle.bottom + kUiTypingLabelDrop});
    const float middle = (row.top + row.bottom) * .5f;
    const RECT box{static_cast<LONG>((row.left - 2) * scale) - 1, static_cast<LONG>((middle - 5.5f) * scale) - 1,
                   static_cast<LONG>((row.right + 2) * scale) + 2, static_cast<LONG>((middle + 5.5f) * scale) + 2};
    // A full rebuild at the same phase draws the same pixels where the step drew.
    const auto rebuild = [&](const ProbeTargetReadback& stepped, u32 stage) noexcept {
        r.retained_presentation.valid = false;
        presentation_damage_invalidate_full(&r.presentation_damage);
        ProbeTargetReadback rebuilt{};
        if (!require(paint() && !probe_target_readback(r, &rebuilt), stage, "rebuild_readback") ||
            !require(stepped.width == rebuilt.width && stepped.height == rebuilt.height && box.left >= 0 &&
                         box.top >= 0 && static_cast<u32>(box.right) <= rebuilt.width &&
                         static_cast<u32>(box.bottom) <= rebuilt.height,
                     stage, "rebuild_extent"))
            return false;
        for (u32 y = static_cast<u32>(box.top); y < static_cast<u32>(box.bottom); ++y)
            if (!bytes_equal(static_cast<const u8*>(stepped.mapped.pData) + y * stepped.mapped.RowPitch + box.left * 4,
                             static_cast<const u8*>(rebuilt.mapped.pData) + y * rebuilt.mapped.RowPitch + box.left * 4,
                             static_cast<u32>(box.right - box.left) * 4))
                return require(false, stage, "rebuild_pixels");
        return true;
    };
    const auto next = [&]() noexcept {
        scene.typing_phase = static_cast<u16>((scene.typing_phase + 1) % kUiTypingDotsPhases);
    };
    // Phase before the step, the warm-up step's phase, the stepped phase.
    const u16 phases[][3]{{4, 3, 5}, {11, 10, 12}, {22, 21, 23}, {0, 1, kUiTypingDotsRest}, {kUiTypingDotsRest, 6, 7}};
    for (const auto& phase : phases) {
        scene.typing_phase = phase[0];
        if (!require(full(), 241, "full_present") ||
            !require(r.typing_dots.paint.quads == kUiTypingDotCount, 241, "dots_recorded"))
            return false;
        // The first step after a full frame repaints what the other buffer missed.
        scene.typing_phase = phase[1];
        if (!require(present(), 242, "warm_step_present"))
            return false;
        const u32 builds = r.paint_stream_builds, uploads = r.paint_instance_uploads,
                  texts = r.content_text->rebuilds, text_uploads = r.text_instance_uploads,
                  dot_uploads = r.typing_dots.uploads;
        const u64 bytes = r.paint_upload_bytes;
        scene.typing_phase = phase[2];
        ProbeTargetReadback stepped{};
        if (!require(paint() && !probe_target_readback(r, &stepped), 243, "step_readback"))
            return false;
        const RECT dirty = *r.present_dirty_rect.native();
        log_u64(LogLevel::info, "composer_dots", "step_draws", r.draw_calls_last_frame);
        log_u64(LogLevel::info, "composer_dots", "step_dirty_px",
                static_cast<u64>(dirty.right - dirty.left) * static_cast<u64>(dirty.bottom - dirty.top));
        if (!require(r.paint_stream_builds == builds, 244, "step_builds_nothing") ||
            !require(r.content_text->rebuilds == texts && r.text_instance_uploads == text_uploads, 244,
                     "step_keeps_text") ||
            !require(r.paint_instance_uploads == uploads && r.typing_dots.uploads == dot_uploads + 1 &&
                         r.paint_upload_bytes == bytes + kUiTypingDotCount * sizeof(PaintQuad),
                     244, "step_uploads_dots_only"))
            return false;
        if (!require(r.present_required && !r.present_full, 245, "step_partial_present") ||
            !require(dirty.left >= box.left && dirty.top >= box.top && dirty.right <= box.right &&
                         dirty.bottom <= box.bottom && dirty.right > dirty.left,
                     245, "step_dirty_in_dots_box"))
            return false;
        if (!rebuild(stepped, 246))
            return false;
        // Presents the rebuilt frame; nothing moves, so nothing presents after it.
        if (!require(present(), 247, "settle_present"))
            return false;
        const u32 presents = r.full_present_draws + r.partial_present_draws;
        if (!require(probe_present(&r, theme) && r.full_present_draws + r.partial_present_draws == presents, 247,
                     "idle_presents_nothing"))
            return false;
    }
    // Steps fill the instance buffer's tail three quads at a time, then one
    // full upload restarts the ring; the stream is never rebuilt.
    if (!require(full() && full(), 248, "ring_full_present"))
        return false;
    const u32 builds = r.paint_stream_builds, uploads = r.paint_instance_uploads,
              dot_uploads = r.typing_dots.uploads;
    const u32 room = (r.pipeline.ui_instance_capacity - r.paint_stream.count) / kUiTypingDotCount;
    u32 steps = 0;
    while (r.paint_instance_uploads == uploads && steps <= room) {
        next();
        if (!require(paint(), 249, "ring_step"))
            return false;
        ++steps;
    }
    log_u64(LogLevel::info, "composer_dots", "ring_steps", steps);
    if (!require(steps == room + 1 && r.paint_instance_uploads == uploads + 1, 250, "ring_restarts_once") ||
        !require(r.typing_dots.uploads == dot_uploads + room && r.paint_stream_builds == builds, 250,
                 "ring_step_uploads") ||
        !require(full() && full(), 250, "ring_settle_present"))
        return false;
    // Steps after the restart draw from the ring again and match a rebuild.
    next();
    if (!require(present(), 251, "ring_warm_step"))
        return false;
    next();
    ProbeTargetReadback wrapped{};
    if (!require(paint() && !probe_target_readback(r, &wrapped), 252, "ring_step_readback") ||
        !rebuild(wrapped, 252) || !require(present(), 252, "ring_rebuild_present"))
        return false;
    scene.typing_dots = false;
    scene.typing_phase = kUiTypingDotsRest;
    fixture->typing = {};
    return require(project() && full(), 253, "restore");
}

// A selected command as application_commands_composer projects it: the
// option bar stacked over the editor (here the active option's failed
// check in the danger colour) and the typed options as chips, each value
// ending at its end marker (U+2063): a plain one and the active, failed one.
bool option_chips() noexcept {
    static MessageComposerProjectionContext command{};
    command.command.name_bytes = 5;
    command.option_chip_count = 2;
    // "/pick" " mode:" "Two" marker " count:" "x" marker
    command.option_chips[0] = {5, 6, 11, 14, 17, 0};
    command.option_chips[1] = {17, 18, 24, 25, 28,
                               static_cast<u8>(message_composer_chip_active | message_composer_chip_error)};
    command.command_bar_name = utf8_literal("count");
    command.command_bar_detail = utf8_literal("Input a valid integer.");
    command.command_bar_error = true;
    fixture->typing = fixture->attachments = {};
    const auto& scene = g_app.message_composer_scene;
    MessageComposerChipRange chips[2]{};
    // An end marker outside every chip (no command yet) still lays out with the
    // caret after it.
    const bool stray = text(utf8_literal("a\xE2\x81\xA3"), L"a\u2063");
    // The chips name the typed draft's positions: the command applies once it is typed.
    const bool typed = stray && text(utf8_literal("/pick mode:Two\xE2\x81\xA3 count:x\xE2\x81\xA3"),
                                     L"/pick mode:Two\u2063 count:x\u2063");
    fixture->command = &command;
    const bool failed =
        typed && project() && scene.command_bar_error &&
        ui_rect_has_area(message_composer_scene_command_bar_text_rectangle(scene)) &&
        message_composer_scene_chip_ranges(scene, {chips, 2}) == 2 && !chips[0].open_end &&
        (chips[1].flags & message_composer_chip_error) && capture(L"composer-command-option-error-dark96.bmp");
    command.option_chips[1].flags = message_composer_chip_active;
    command.command_bar_detail = utf8_literal("How many to pick");
    command.command_bar_error = false;
    const bool active = project() && !scene.command_bar_error && capture(L"composer-command-option-active-dark96.bmp");
    fixture->command = nullptr;
    return require(failed, 16, "option chips with a failed check") &&
           require(active, 16, "option chips with the active option") && text({}, L"") && project();
}

bool same_color(const Color& a, const Color& b) noexcept {
    const auto near = [](float x, float y) noexcept { return (x < y ? y - x : x - y) < .002f; };
    return near(a.red, b.red) && near(a.green, b.green) && near(a.blue, b.blue) && near(a.alpha, b.alpha);
}
const u8* frame_pixel(const D3D11_MAPPED_SUBRESOURCE& mapped, i32 x, i32 y) noexcept {
    return static_cast<const u8*>(mapped.pData) + y * mapped.RowPitch + x * 4;
}
i32 pixel_distance(const u8* a, const u8* b) noexcept {
    i32 distance{};
    for (u32 c = 0; c < 3; ++c) {
        const i32 d = a[c] - b[c];
        distance += d < 0 ? -d : d;
    }
    return distance;
}
// "game chip pill: 144 dpi, gaps 5.12 and 4.87 px, height 1.60 em" on stdout, which CTest shows with a failure.
void report_gaps(const char* what, u32 dpi, float top, float bottom, float height_in_ems) noexcept {
    char line[160];
    u32 bytes = 0;
    const auto put = [&](const char* words) noexcept {
        for (u32 i = 0; words[i]; ++i)
            line[bytes++] = words[i];
    };
    const auto number = [&](float value) noexcept {
        if (value < 0) {
            line[bytes++] = '-';
            value = -value;
        }
        const u32 hundredths = static_cast<u32>(value * 100.f + .5f);
        bytes += decimal_write(line + bytes, hundredths / 100);
        line[bytes++] = '.';
        line[bytes++] = static_cast<char>('0' + hundredths / 10 % 10);
        line[bytes++] = static_cast<char>('0' + hundredths % 10);
    };
    put(what);
    put(": ");
    bytes += decimal_write(line + bytes, dpi);
    put(" dpi, gaps ");
    number(top);
    put(" and ");
    number(bottom);
    put(" px, height ");
    number(height_in_ems);
    put(" em\r\n");
    DWORD written{};
    WriteFile(GetStdHandle(STD_OUTPUT_HANDLE), line, bytes, &written, nullptr);
}
// The vertical extent of the ink in columns [left, right) over rows [first, last], in device pixels: the rows whose
// pixels differ from the same row's pixel at `fill_x` (the plain fill the text sits on), with the partial coverage of
// the first and last of them counted, so a fraction of a device pixel shows.
bool ink_extent(const D3D11_MAPPED_SUBRESOURCE& mapped, i32 left, i32 right, i32 fill_x, i32 first, i32 last,
                float* top, float* bottom) noexcept {
    float coverage[64]{};
    float peak = 0;
    if (!require(last - first < 64 && right > left && first > 0, 261, "pill_rows"))
        return false;
    for (i32 y = first; y <= last; ++y) {
        const u8* fill = frame_pixel(mapped, fill_x, y);
        for (i32 x = left; x < right; ++x)
            coverage[y - first] =
                maximum(coverage[y - first], static_cast<float>(pixel_distance(frame_pixel(mapped, x, y), fill)));
        peak = maximum(peak, coverage[y - first]);
    }
    i32 ink_first = -1, ink_last = -1;
    for (i32 y = first; y <= last; ++y) {
        coverage[y - first] /= peak > 0 ? peak : 1.f;
        if (coverage[y - first] > .15f) {
            ink_first = ink_first < 0 ? y : ink_first;
            ink_last = y;
        }
    }
    if (!require(peak > 96.f && ink_first >= 0, 262, "pill_ink"))
        return false;
    *top = ink_first + (1.f - minimum(1.f, coverage[ink_first - first]));
    *bottom = ink_last + minimum(1.f, coverage[ink_last - first]);
    return true;
}
// The ink sits as far from the pill's top edge as from its bottom edge (within `tolerance`), and the pill is
// `height_in_ems` tall (within half a device pixel). Edges and ink are in device pixels.
bool pill_balanced(const char* what, float pill_top, float pill_bottom, float ink_top, float ink_bottom,
                   float height_in_ems, float tolerance) noexcept {
    const float top_gap = ink_top - pill_top, bottom_gap = pill_bottom - ink_bottom;
    const float difference = top_gap < bottom_gap ? bottom_gap - top_gap : top_gap - bottom_gap;
    const float em = g_app.renderer.composer_layout.em_size * g_app.renderer.dpi / 96.f;
    const float height = (pill_bottom - pill_top) / em, error = (height - height_in_ems) * em;
    const bool centred = difference <= tolerance, sized = (error < 0 ? -error : error) <= .5f;
    if (!centred || !sized)
        report_gaps(what, g_app.renderer.dpi, top_gap, bottom_gap, height);
    return require(centred, 263, "pill_gaps_equal") && require(sized, 264, "pill_height");
}
// The game search chip ("@game" and its query) is a pill centred on its text, measured on the frame the renderer drew:
// the pill is the bordered quad of the option-fill token and the ink is read from the pixels of its name segment.
bool chip_centred(const D3D11_MAPPED_SUBRESOURCE& mapped) noexcept {
    const auto& r = g_app.renderer;
    const auto& tokens = fixture->theme.tokens;
    const float scale = r.dpi / 96.f;
    const PaintQuad *box = nullptr, *name = nullptr;
    for (u32 i = 0; i < r.paint_stream.count; ++i) {
        const auto& q = r.paint_stream.quads[i];
        if (!box && q.border_width == 1.f && q.radius == fixture->theme.scale.radius_sm &&
            same_color(q.fill, tokens.option.fill))
            box = &q;
        else if (box && !name && same_color(q.fill, tokens.option.key) && q.top > box->top && q.bottom < box->bottom)
            name = &q;
    }
    if (!require(box && name, 260, "pill_quads"))
        return false;
    // Rows inside the 1 DIP border; columns inside the name segment.
    const i32 first = static_cast<i32>(box->top * scale + 2.f), last = static_cast<i32>(box->bottom * scale - 2.f);
    const i32 left = static_cast<i32>(name->left * scale + 3.f), right = static_cast<i32>(name->right * scale - 3.f);
    float ink_top{}, ink_bottom{};
    // The pill's bottom border row is drawn (the pill is taller than its line and the editor's clip must let it out):
    // it differs from the name segment's fill, read in the plain padding before the text.
    const i32 border_row = static_cast<i32>(box->bottom * scale - .5f);
    return require(last < static_cast<i32>(r.height), 261, "pill_rows") &&
           require(pixel_distance(frame_pixel(mapped, left, border_row), frame_pixel(mapped, left, border_row - 4)) > 20,
                   269, "pill_bottom_border_clipped") &&
           ink_extent(mapped, left, right, left - 1, first, last, &ink_top, &ink_bottom) &&
           pill_balanced("game chip pill", box->top * scale, box->bottom * scale, ink_top, ink_bottom,
                         kTextChipPillHeight, .5f);
}
// A user mention in the draft ("@game": the mention background of the text layer) is a pill centred on its text too.
// The text layer's solid quads have hard pixel edges, so its centring is held to one device pixel, not half. The pill's
// rows are the ones whose pixels leave the editor's fill in its first column (the editor's clip cuts the pill's left
// padding off at the text's left edge).
bool mention_centred(const D3D11_MAPPED_SUBRESOURCE& mapped) noexcept {
    const auto& r = g_app.renderer;
    const auto& scene = g_app.message_composer_scene;
    const float scale = r.dpi / 96.f;
    const auto display = message_composer_scene_display_text(scene);
    u32 first_unit = 0, last_unit = 0, count = 0;
    TextEditMetric metric{};
    if (!require(scene.projection_span_count == 1 &&
                     scene.projection_spans[0].kind == MessageComposerProjectionKind::user &&
                     utf8_utf16_position_for_byte_offset(display, scene.projection_spans[0].display_first, &first_unit) &&
                     utf8_utf16_position_for_byte_offset(display, scene.projection_spans[0].display_last, &last_unit) &&
                     text_edit_layout_range_geometry(r.composer_layout, first_unit, last_unit, {&metric, 1}, &count) &&
                     count == 1,
                 266, "mention_range"))
        return false;
    const i32 pad_x = static_cast<i32>(metric.left * scale + .5f);
    // The pill overflows the line by about 3 DIP; the editor's border lies further out.
    const i32 first = static_cast<i32>((metric.top - 4.f) * scale),
              last = static_cast<i32>((metric.top + metric.height + 4.f) * scale);
    if (!require(last < static_cast<i32>(r.height) && last - first < 64 && first > 0, 261, "pill_rows"))
        return false;
    // The fill is read at the line's middle; the editor's own colour above the pill.
    const u8* fill = frame_pixel(mapped, pad_x, static_cast<i32>((metric.top + metric.height * .5f) * scale));
    const u8* outside = frame_pixel(mapped, pad_x, first);
    const i32 full = pixel_distance(fill, outside);
    if (!require(full > 12, 267, "mention_fill"))
        return false;
    float rows[64]{};
    i32 pill_first = -1, pill_last = -1;
    for (i32 y = first; y <= last; ++y) {
        rows[y - first] = minimum(1.f, static_cast<float>(pixel_distance(frame_pixel(mapped, pad_x, y), outside)) / full);
        if (rows[y - first] > .1f) {
            pill_first = pill_first < 0 ? y : pill_first;
            pill_last = y;
        }
    }
    float ink_top{}, ink_bottom{};
    return require(pill_first >= 0, 268, "mention_rows") &&
           ink_extent(mapped, pad_x + 1, static_cast<i32>((metric.left + metric.width - 1.f) * scale), pad_x,
                      pill_first + 2, pill_last - 2,
                      &ink_top, &ink_bottom) &&
           pill_balanced("mention pill", pill_first + (1.f - rows[pill_first - first]),
                         pill_last + rows[pill_last - first], ink_top, ink_bottom, kTextInlinePillHeight, 1.f);
}
template <typename Contract>
bool pill_frame(const wchar_t* filename, Contract contract) noexcept {
    return probe_capture_composer_frame(
        filename, fixture->theme, fixture->typing, kSourceMessage, kTargetMessage, project,
        [](bool value, u32 stage) noexcept { return require(value, stage); }, contract);
}
// Replaces the draft whole: typed one character at a time, a game chip's head mark alone is a stray mark the composer
// repairs.
bool set_draft(Utf8View value) noexcept {
    return focus_message_composer_control(MessageComposerControl::edit) && key('A', true) && key(key::backspace) &&
           message_composer_insert_utf8(&g_app.message_composer, value) == MessageComposerResult::changed && project();
}
// The composer's pills (the game search chip and a user mention) at 100% and 150%.
bool pills() noexcept {
    fixture->typing = fixture->attachments = {};
    // A user whose name has capitals' height and a descender, like the chip's "@game": its ink centres where the pill
    // should.
    const bool user = user_store_upsert(&g_app.account_ui->user_store, 97, utf8_literal("game"), utf8_literal("game")).ok();
    const bool chip_100 = user && set_draft(utf8_literal("\xE2\x81\xA4@game:star\xE2\x81\xA2")) &&
                          pill_frame(L"composer-game-chip-pill-dark96.bmp", chip_centred);
    const bool mention_100 = chip_100 && set_draft(utf8_literal("<@97>")) &&
                             pill_frame(L"composer-mention-pill-dark96.bmp", mention_centred);
    const bool chip_150 = mention_100 && resize(1638, 1170, 144, 772) &&
                          set_draft(utf8_literal("\xE2\x81\xA4@game:star\xE2\x81\xA2")) &&
                          pill_frame(L"composer-game-chip-pill-dark144.bmp", chip_centred);
    const bool mention_150 =
        chip_150 && set_draft(utf8_literal("<@97>")) && pill_frame(L"composer-mention-pill-dark144.bmp", mention_centred);
    return require(mention_150 && resize(1092, 780, 96, 772) && text({}, L"") && project(), 265,
                   "composer pills at 100% and 150%");
}
// Spelling squiggles: a synthetic misspelling span paints danger-token quads
// under the word inside the edit box (no spell checker involved).
bool spelling_marks() noexcept {
    auto& scene = g_app.message_composer_scene;
    auto& r = g_app.renderer;
    static constexpr TextCompositionSpan span{0, 5, 0, 0, 0, TextCompositionLineStyle::squiggle,
                                              TextCompositionAttribute::input_error, 0, false};
    scene.spelling = {&span, 1};
    scene.spelling_text_revision = g_app.message_composer.text_revision;
    ++scene.composition_revision;
    const auto* edit = message_composer_scene_layout_node(scene, MessageComposerControl::edit);
    const bool painted = project() && edit &&
                         d3d11_renderer_paint_layout(&r, fixture->theme, renderer_capture_presentation_stamp(r, fixture->theme));
    const Color danger = fixture->theme.tokens.accent.danger;
    u32 marks = 0;
    for (u32 i = 0; painted && i < r.paint_stream.count; ++i) {
        const auto& q = r.paint_stream.quads[i];
        if (q.fill.red == danger.red && q.fill.green == danger.green && q.fill.blue == danger.blue &&
            q.top >= edit->content_rectangle.top && q.bottom <= edit->content_rectangle.bottom + 1 &&
            q.left >= edit->content_rectangle.left - 1 && q.right <= edit->content_rectangle.right + 1)
            ++marks;
    }
    scene.spelling = {};
    ++scene.composition_revision;
    return painted && marks >= 3;
}

bool member_query_transitions() noexcept {
    struct Restore {
        AccountFake fake;
        bool focused;
        ~Restore() noexcept {
            g_account_fake = fake;
            g_app.message_composer.focused = focused;
            fixture->commands_handled = false;
        }
    } restore{g_account_fake, g_app.message_composer.focused};
    g_account_fake.guild_members_request = admit_member_query;
    g_account_fake.guild_members_query_cancel = cancel_member_query;
    g_app.message_composer.focused = true;
    const auto replace = [](Utf8View value) noexcept {
        message_composer_select_all(&g_app.message_composer);
        return composer_apply_result(message_composer_insert_utf8(&g_app.message_composer, value), true);
    };
    if (!require(replace(utf8_literal("@pending")) &&
                     g_app.composer_autocomplete.member_query_guild_id == kGuild,
                 350))
        return false;
    const u64 due = application_mention_member_query_next_wake();
    application_mention_member_query_tick(due);
    auto& owner = fixture->member_requests;
    gateway_member_request_sent(&owner, &owner.query);
    // The server never answers (rate limited): the search waits for no reply.
    if (!require(due && fixture->member_calls == 1 && owner.query_current && !owner.query_pending, 351))
        return false;
    fixture->commands_handled = true;
    const u32 cancellations = fixture->member_cancels;
    if (!require(replace(utf8_literal("/command")) &&
                     fixture->member_cancels == cancellations + 1 && !owner.query_current &&
                     !owner.query_pending && !application_mention_member_query_next_wake() &&
                     !gateway_member_request_next(owner),
                 352))
        return false;
    fixture->commands_handled = false;
    application_member_query_note(kGuild, kSource, utf8_literal("search"));
    if (!require(replace(utf8_literal("@new")), 353))
        return false;
    const u64 composer_due = application_mention_member_query_next_wake();
    const u32 before_withdrawal = fixture->member_cancels;
    application_member_query_cancel();
    if (!require(composer_due && application_mention_member_query_next_wake() == composer_due &&
                     fixture->member_cancels == before_withdrawal,
                 354))
        return false;
    application_mention_member_query_tick(composer_due);
    if (!require(fixture->member_calls == 2 && owner.query_current && replace({}) &&
                     !owner.query_current && !application_mention_member_query_next_wake(),
                 355))
        return false;
    return message_composer_restore(&g_app.message_composer, kSource, {}, 0, 0) && project();
}

// Text size in chat and other typography commits back to back (a slider drag) with the draft, the messages and the
// shell showing: after each, the composer lays its draft out at the chat size, the whole text build is accepted and
// keeps its text, nothing is rejected, and a second round of the same commits adds no glyph-atlas entry or face.
bool chat_size_churn() noexcept {
    auto& r = g_app.renderer;
    auto& ui = *g_app.account_ui;
    const auto live = renderer_text_system(&r, UiTextFace::normal);
    const UiThemeTypography original = live.typography ? live.typography->value : UiThemeTypography{};
    static UiResolvedThemeStyles bank;
    const auto commit = [&](const UiThemeTypography& value) noexcept {
        RendererTypographyCandidate candidate{};
        const bool applied = renderer_prepare_typography(&r, value, &candidate) &&
                             renderer_commit_typography(&r, &candidate);
        renderer_discard_typography(&candidate);
        return applied;
    };
    struct Restore {
        decltype(commit)& commit;
        UiThemeTypography original;
        ~Restore() noexcept {
            commit(original);
            message_scene_bind_theme_styles(&g_app.message_scene, nullptr);
            message_composer_scene_bind_theme_styles(&g_app.message_composer_scene, nullptr);
            ui_text_measure_cache_invalidate(&g_app.account_ui->text_measure_cache);
            g_app.message_composer_scene.measured_row_height = 0;
        }
    } restore{commit, original};
    if (!require(project() && r.content_text && r.content_text->quad_count && r.composer_layout.active, 360,
                 "chat_churn_baseline"))
        return false;
    const u32 baseline = r.content_text->quad_count, rejected = r.content_text->rejected;
    constexpr float sizes[]{20, 12, 24, 0, 18, 14, 0, 24, 20, 20};
    u32 entries = 0, faces = 0;
    for (u32 round = 0; round < 2; ++round) {
        for (const float size : sizes) {
            auto value = original;
            value.chat_size = size;
            bank = {};
            ui_text_measure_cache_invalidate(&ui.text_measure_cache);
            const bool bound = commit(value) && ui_theme_styles_apply(&bank, value, UiThemeMetrics{}).ok();
            message_scene_bind_theme_styles(&g_app.message_scene, &bank);
            message_composer_scene_bind_theme_styles(&g_app.message_composer_scene, &bank);
            g_app.message_composer_scene.measured_row_height = 0;
            const bool built = bound && project();
            const float chat_em = size ? size : original.body_size;
            if (!require(built && r.content_text->quad_count >= baseline / 3 && r.content_text->rejected == rejected &&
                             r.content_text->last_error == RendererTextBuildError::none &&
                             r.composer_layout.active && r.composer_layout.em_size == chat_em &&
                             renderer_text_system(&r, ui_text_face_chat(UiTextFace::normal)).em_size == chat_em &&
                             r.glyph_text.system.em_size == original.body_size,
                         361, "chat_churn_rebuild"))
                return false;
        }
        if (!round) {
            entries = r.glyph_text.allocator.entry_count;
            faces = r.glyph_text.font_face_count;
        }
    }
    return require(r.glyph_text.allocator.entry_count <= entries + 16 && r.glyph_text.font_face_count <= faces + 1, 362,
                   "chat_churn_atlas_bounded");
}

// The first focused composer of an account asks for its emoji frecency, so the snapshot is there before a ':' list
// opens; a second refresh of the focused composer does not ask again.
bool composer_focus_loads_preferences() noexcept {
    const bool focused = g_app.message_composer.focused;
    g_app.message_composer.focused = true;
    const u32 before = fixture->emoji_loads;
    refresh_message_composer_ui();
    const u32 first = fixture->emoji_loads - before;
    refresh_message_composer_ui();
    const u32 second = fixture->emoji_loads - before;
    g_app.message_composer.focused = focused;
    return require(first == 1, 363, "composer_focus_loads_frecency") &&
           require(second == 1, 364, "composer_second_focus_does_not_reload");
}

// The ':' query ranks by the account's emoji frecency, so typing it asks for that snapshot (not only the emoji picker).
// The probe has no popup storage: the suggestions are built and the snapshot asked for, then opening their popup fails.
bool emoji_query_loads_preferences() noexcept {
    const bool focused = g_app.message_composer.focused;
    g_app.message_composer.focused = true;
    const u32 before = fixture->emoji_loads;
    message_composer_select_all(&g_app.message_composer);
    composer_apply_result(message_composer_insert_utf8(&g_app.message_composer, utf8_literal(":skunk")), true);
    const u32 loads = fixture->emoji_loads - before;
    const bool emoji_kind = g_app.composer_autocomplete.kind == ComposerAutocompleteKind::emoji;
    message_composer_select_all(&g_app.message_composer);
    composer_apply_result(message_composer_insert_utf8(&g_app.message_composer, {}), true);
    g_app.message_composer.focused = focused;
    return require(emoji_kind, 358, "emoji_query_lists_emoji") && require(loads >= 1, 357, "emoji_query_loads_frecency");
}

bool scenarios() noexcept {
    if (!composer_focus_loads_preferences() || !member_query_transitions() || !emoji_query_loads_preferences())
        return false;
    if (!require(resize(624, 600, 96, 304) && disabled_send() &&
                     capture(L"composer-default304-dark-placeholder96.bmp"),
                 1))
        return false;
    if (!require(resize(312, 600, 96, 232) && capture(L"composer-compact232-dark-placeholder96.bmp"), 2))
        return false;
    if (!require(pointer(MessageComposerControl::edit) &&
                     text(utf8_literal("Živjo 日本語 café 😀"), L"Živjo 日本語 café 😀") &&
                     capture(L"composer-compact232-dark-unicode96.bmp") && require(spelling_marks(), 15),
                 3))
        return false;
    if (!require(key(key::home, false, true) &&
                     g_app.message_composer.anchor != g_app.message_composer.caret &&
                     capture(L"composer-compact232-dark-selection96.bmp"),
                 4))
        return false;
    if (!require(key(key::end) && key(key::enter, false, true) && handle_composer_character('N') &&
                     handle_composer_character('e') && handle_composer_character('w') &&
                     capture(L"composer-compact232-dark-multiline96.bmp") &&
                     g_app.renderer.composer_layout.layout_height >
                         g_app.renderer.composer_layout.em_size &&
                     warm(1),
                 5))
        return false;
    if (!require(chat_size_churn(), 360))
        return false;
    if (!require(resize(240, 600, 96, 160) && text(utf8_literal("Živjo 😀"), L"Živjo 😀") &&
                     compact160_routes() && capture(L"composer-compact160-dark96.bmp"),
                 14))
        return false;
    fixture->theme = kLightTheme;
    if (!require(text({}, L"") && resize(468, 900, 144, 232) &&
                     capture(L"composer-compact232-light-placeholder144.bmp"),
                 6))
        return false;
    if (!require(text(utf8_literal("Unicode stays readable 😀"), L"Unicode stays readable 😀") &&
                     capture(L"composer-compact232-light-unicode144.bmp"),
                 7))
        return false;
    fixture->typing = utf8_literal("Avery is typing…");
    fixture->attachments = utf8_literal("1 file ready");
    if (!require(application_reply_draft_set(kSourceMessage, true) && project() &&
                     capture(L"composer-compact232-light-context144.bmp") && warm(2),
                 8))
        return false;
    fixture->theme = kLightTheme;
    if (!require(resize(460, 600, 96, kComposerInlineWidth) &&
                     capture(L"composer-boundary380-light96.bmp"),
                 9))
        return false;
    fixture->theme = kDefaultTheme;
    fixture->theme.text_secondary = {.85f, .73f, .42f, 1};
    fixture->attachments = {};
    fixture->typing = {};
    application_reply_draft_cancel();
    if (!require(text({}, L"") && resize(624, 600, 96, 304) &&
                     capture(L"composer-custom-secondary-dark96.bmp"),
                 10))
        return false;
    fixture->theme = kDefaultTheme;
    fixture->theme.background = background_theme_defaults();
    if (!require(resize(468, 900, 144, 232) && capture(L"composer-gradient-dark144.bmp"), 11))
        return false;
    fixture->theme = kDefaultTheme;
    if (!require(resize(1092, 780, 96, 772) &&
                     text(utf8_literal("Native composer restored"), L"Native composer restored") &&
                     stale_geometry() && capture(L"composer-wide-restored-dark96.bmp"),
                 12))
        return false;
    fixture->typing = utf8_literal("Avery is typing…");
    fixture->attachments = utf8_literal("1 file ready");
    if (!require(project() && routing() && fixture->attachment_queue_notices == 2 &&
                     fixture->unexpected_completions == 0 && fixture->refresh_ok &&
                     fixture->timestamp_pixel_proofs == 12 && fixture->clipped_timestamp_headers == 1,
                 13))
        return false;
    if (!require(typing_dots_steps(), 15))
        return false;
    if (!require(option_chips(), 16) || !require(pills(), 17))
        return false;
    log_u64(LogLevel::info, "composer_native", "unexpected_completions", fixture->unexpected_completions);
    log_u64(LogLevel::info, "composer_native", "attachment_queue_notices",
            fixture->attachment_queue_notices);
    log_u64(LogLevel::info, "composer_native", "timestamp_pixel_proofs", fixture->timestamp_pixel_proofs);
    log_u64(LogLevel::info, "composer_native", "clipped_timestamp_headers",
            fixture->clipped_timestamp_headers);
    log_write(LogLevel::info, "probe", "composer_native_unicode_selection_multiline_current_gpu_passed");
    log_write(LogLevel::info, "probe", "composer_native_pointer_keyboard_reply_send_controller_passed");
    log_write(LogLevel::info, "probe", "composer_native_resize_selection_document_geometry_fences_passed");
    log_write(LogLevel::info, "probe", "composer_native_secondary_placeholder_timestamp_gpu_passed");
    log_write(LogLevel::info, "probe", "composer_native_compact_dark_light_retained_frames_passed");
    log_write(LogLevel::info, "probe",
              "composer_native_injected_dialog_picker_transport_no_live_ime_clipboard");
    log_write(LogLevel::info, "probe", "composer_native_queue_only_unexpected_completion_zero");
    log_write(LogLevel::info, "probe", "composer_native_compact160_wrapped_controls_cancelled_send_passed");
    log_write(LogLevel::info, "probe", "composer_native_compact160_measured_timestamp_clipped");
    log_write(LogLevel::info, "probe", "composer_native_typing_dots_steps_patch_retained_stream_passed");
    return true;
}
} // namespace composer_probe_detail

// Native focused-view fixture for shipping composer layout/input/controller.
// Compact viewports exercise the reusable API; the shipping 624-DIP minimum
// window is unchanged. Transport, dialogs, picker presentation and scheduling
// are fixture boundaries; no live account, network or clipboard is used.
bool composer_ui_probe() noexcept {
    using namespace app_detail;
    using namespace composer_probe_detail;
    if (!log_open())
        return false;
    fixture = static_cast<Fixture*>(
        VirtualAlloc(nullptr, sizeof(Fixture), MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE));
    g_app.account_ui = static_cast<AccountUiRuntime*>(
        VirtualAlloc(nullptr, sizeof(AccountUiRuntime), MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE));
    if (!fixture || !g_app.account_ui)
        return false;
    fixture->theme = kDefaultTheme;
    fixture->refresh_ok = true;
    fixture->expected_width = 304;
    // The header time follows the user's locale. A 24-hour "14:30" at 96 DPI has only about 8 pixels at the
    // exact secondary colour, below the 24 that stage 213 needs, so the probe sets the 12-hour cycle.
    timestamp_set_hour_cycle(HourCycle::h12);
    const HINSTANCE instance = GetModuleHandleW(nullptr);
    WNDCLASSW type{};
    type.lpfnWndProc = DefWindowProcW;
    type.hInstance = instance;
    type.lpszClassName = L"MaiCordComposerUiProbe";
    if (!RegisterClassW(&type))
        return false;
    // Never activated, no taskbar button, opened behind every other window.
    constexpr DWORD kWindowExStyle = WS_EX_NOREDIRECTIONBITMAP | probe_window::kExtendedStyle;
    RECT bounds{0, 0, 624, 600};
    if (!AdjustWindowRectEx(&bounds, WS_OVERLAPPEDWINDOW, FALSE, kWindowExStyle))
        return false;
    HWND window = CreateWindowExW(kWindowExStyle, type.lpszClassName, L"MaiCord native composer",
                                  WS_OVERLAPPEDWINDOW, 32, 32, bounds.right - bounds.left,
                                  bounds.bottom - bounds.top, nullptr, nullptr, instance, nullptr);
    if (!window)
        return false;
    struct Cleanup {
        HWND window;
        ~Cleanup() noexcept {
            end_message_composer_pointer_selection();
            renderer_shutdown(&g_app.renderer);
            message_scene_release(&g_app.message_scene);
            message_composer_scene_release(&g_app.message_composer_scene);
            message_composer_release(&g_app.message_composer);
            message_view_runtime_release(&g_app.message_view);
            message_rich_store_release(&g_app.account_ui->message_rich_store);
            ui_scene_release(&g_app.shell_scene);
            DestroyWindow(window);
            VirtualFree(g_app.account_ui, 0, MEM_RELEASE);
            VirtualFree(fixture, 0, MEM_RELEASE);
            fixture = nullptr;
            log_close();
        }
    } cleanup{window};
    probe_window::show(window);
    SetFocus(window);
    application_window_observe_position(win32_window(window), window_state(win32_window(window)) | state_geometry);
    g_window_state.keyboard_focus = GetFocus() == window;
    if (!require(GetFocus() == window, 100, "focus") ||
        !require(renderer_initialize(&g_app.renderer, probe_window_surface(window)), 100, "renderer_initialize") ||
        !require(initialize(window), 100, "initialize"))
        return false;
    if (scenarios())
        return true;
    if (!g_failure_reported)
        require(false, 199, "unlabelled_check");
    return false;
}
} // namespace maicord

// Explicit surrounding boundaries. Shipping composer character/key/pointer
// input, focus/reply ownership, edit commands, draft commits and send queue are
// compiled directly. Picker/file dialog admission is observed without opening
// those unrelated surfaces; no live account transport is installed.
namespace maicord::app_detail {
using namespace composer_probe_detail;
void application_emoji_preferences_load() noexcept {
    ++fixture->emoji_loads;
}
ApplicationEmojiUse application_emoji_preferences_scan(Utf8View) noexcept {
    return {};
}
void application_emoji_preferences_track_message(const ApplicationEmojiUse&) noexcept {
}
bool application_guild_community_composer_press() noexcept {
    return false;
}
bool application_request_frame() noexcept {
    ++fixture->frame_requests;
    return true;
}
UiRect application_viewport_dips() noexcept {
    return {0, 0, g_app.renderer.width * 96.f / g_app.renderer.dpi,
            g_app.renderer.height * 96.f / g_app.renderer.dpi};
}
bool synchronize_shell_layout() noexcept {
    fixture->refresh_ok = fixture->refresh_ok && project();
    return fixture->refresh_ok;
}
bool refresh_account_frame() noexcept {
    return synchronize_shell_layout();
}
bool refresh_account_text(bool) noexcept {
    return synchronize_shell_layout();
}
bool pump_message_history() noexcept {
    ++fixture->history_calls;
    return true;
}
bool application_commands_sync(bool* handled) noexcept {
    if (handled)
        *handled = fixture->commands_handled;
    return true;
}
// No @game token is ever typed here (src/app/chat/composer/game_search.hpp).
bool application_game_search_sync(bool* handled) noexcept {
    *handled = false;
    return true;
}
bool application_user_settings_game_mentions_autocomplete() noexcept {
    return false;
}
// Sticker suggestions are off here.
bool application_user_settings_sticker_autocomplete() noexcept {
    return false;
}
bool application_media_picker_inline(UiMediaPickerKind, Utf8View, UiRect, bool) noexcept {
    return true;
}
bool application_composer_prepare_send(bool* handled) noexcept {
    *handled = false;
    return true;
}
void application_composer_note_sent(u64) noexcept {}
void application_composer_slowmode_cooldown(u64, u64, u64) noexcept {}
bool application_clear_channel_attachments() noexcept {
    return false;
}
bool application_mention_confirmation_request() noexcept {
    return false;
}
bool application_commands_send(bool* handled) noexcept {
    if (handled)
        *handled = false;
    return true;
}
bool application_plugins_compose(bool* handled) noexcept {
    *handled = false;
    return true;
}
void application_commands_dismiss() noexcept {
}
void application_commands_prepare_delete(bool) noexcept {
}
bool application_commands_close() noexcept {
    return true;
}
void application_plugins_menu_dismissed() noexcept {
}
void application_profile_tick(u64) noexcept {
}
bool application_composer_text_input_composing() noexcept {
    return false;
}
void application_composer_text_input_suspend() noexcept {
}
bool application_pick_attachments() noexcept {
    ++fixture->picks;
    return true;
}
bool application_plugin_surfaces_activate(u64, const PluginSurfaceTarget&, u64) noexcept {
    return false;
}
// Polls are unavailable here, so the add button goes straight to the picker.
bool application_attachment_add_menu() noexcept {
    return application_pick_attachments();
}
bool application_manage_attachments() noexcept {
    ++fixture->manages;
    return true;
}
bool application_paste_attachments() noexcept {
    return false;
}
// The upload strip is exercised by the unit suite; this fixture has no drafts.
bool application_attachment_strip_activate(UiComposerAttachmentHit) noexcept {
    return true;
}
// Voice messages are covered by maicord_voice_message; none is recorded here.
bool application_voice_message_activate(MessageComposerControl) noexcept {
    return false;
}
bool application_voice_message_bar_click() noexcept {
    return false;
}
bool application_attachment_strip_character(u32) noexcept {
    return false;
}
bool application_media_picker_open(UiMediaPickerKind kind) noexcept {
    if (kind == UiMediaPickerKind::gif)
        ++fixture->gifs;
    else if (kind == UiMediaPickerKind::sticker)
        ++fixture->stickers;
    else if (kind == UiMediaPickerKind::emoji)
        ++fixture->emojis;
    else
        return false;
    return true;
}
bool application_attachment_prepare_send(u64 channel, Slice<UploadedAttachment>, Slice<u64>,
                                         u32* count, Slice<u64>) noexcept {
    if (channel != kSource || !count)
        return false;
    *count = 0;
    return true;
}
void application_attachment_did_queue(ConstSlice<u64> ids, u64 nonce) noexcept {
    // Context-row attachment labels are synthetic presentation. Both actual
    // send queues contain text only, so no upload record can be transferred.
    ++fixture->attachment_queue_notices;
    if (ids.count || !nonce)
        fixture->refresh_ok = false;
}
void application_message_forward_completion(const MessageSendCompletion&) noexcept {
    // No transport/history/Gateway delivery receipt is injected by this probe.
    // An exercised completion would exceed the queue-only fixture contract.
    ++fixture->unexpected_completions;
    fixture->refresh_ok = false;
    log_write(LogLevel::error, "probe", "composer_native_unexpected_forward_completion");
}
void application_attachment_complete(u64) noexcept {
    ++fixture->unexpected_completions;
    fixture->refresh_ok = false;
    log_write(LogLevel::error, "probe", "composer_native_unexpected_attachment_completion");
}
bool application_attachment_send_refused(u64) noexcept {
    ++fixture->unexpected_completions;
    fixture->refresh_ok = false;
    log_write(LogLevel::error, "probe", "composer_native_unexpected_attachment_refusal");
    return true;
}
bool application_thread_actions_channel_sendable(u64 channel) noexcept {
    const auto* record = chat_state_store_find_channel(g_app.account_ui->chat_state, channel);
    return channel == kSource && application_channel_readable(g_app, channel) && record &&
           (record->actions & channel_action_send_messages);
}
bool cancel_message_edit_editor() noexcept {
    return false;
}
bool queue_message_edit() noexcept {
    return false;
}
bool dismiss_popup() noexcept {
    return false;
}
} // namespace maicord::app_detail
extern "C" __declspec(noreturn) void WINAPI maicord_composer_ui_probe_entry() noexcept {
    maicord::test_process_exit(maicord::composer_ui_probe() ? 0 : 1);
}
