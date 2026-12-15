// Only the touch shell shows conversation previews; the Linux application library compiles every unit of src/app, so
// without the switch this unit is empty.
#if defined(MAICORD_TOUCH_SHELL)
#include "private_preview.hpp"

#include "../account/account_ui_runtime.hpp"
#include "../shell/state.hpp"
#include "maicord/app/account/account_module_api.hpp"
#include "maicord/app/chat/messages/event_scratch.hpp"
#include "maicord/app/gateway/client_dispatch.hpp"
#include "maicord/core/log.hpp"
#include "maicord/core/memory.hpp"
#include "maicord/core/scratch_pages.hpp"
#include "maicord/core/time.hpp"
#include "maicord/protocol/messages/preload.hpp"
#include "maicord/ui/shell/navigation_scene.hpp"

namespace maicord::app_detail {
namespace {

// A refused or failed Preload Messages waits this long when the answer names no Retry-After.
constexpr u64 kRetryMs = 5'000;

struct PreviewOwner {
    u64 scope, profile;
    PrivatePreviewStore store;
    // The conversations already asked this session, sorted.
    u64* asked;
    u32 asked_count, asked_capacity;
    // The batch in flight, or waiting to be sent again.
    PreloadMessagesRequest request;
    u64 request_id, retry_at_ms;
};
PreviewOwner g_preview{};

void release_asked() noexcept {
    if (g_preview.asked) pages_release(g_preview.asked, usize{g_preview.asked_capacity} * sizeof(u64));
    g_preview.asked = nullptr;
    g_preview.asked_count = g_preview.asked_capacity = 0;
}

bool scope_current() noexcept {
    const u64 scope = g_app.plugin_account_scope_serial, profile = g_app.account.status.profile_id;
    if (g_preview.scope != scope || g_preview.profile != profile) {
        application_private_preview_release();
        g_preview.scope = scope;
        g_preview.profile = profile;
    }
    return scope && profile && g_app.account_ui && g_app.account.instance;
}

u32 asked_at(u64 channel_id) noexcept {
    u32 low = 0, high = g_preview.asked_count;
    while (low < high) {
        const u32 middle = low + (high - low) / 2;
        if (g_preview.asked[middle] < channel_id) low = middle + 1;
        else high = middle;
    }
    return low;
}

bool asked(u64 channel_id) noexcept {
    const u32 at = asked_at(channel_id);
    return at < g_preview.asked_count && g_preview.asked[at] == channel_id;
}

void ask(u64 channel_id) noexcept {
    const u32 at = asked_at(channel_id);
    if (at < g_preview.asked_count && g_preview.asked[at] == channel_id) return;
    if (g_preview.asked_count == g_preview.asked_capacity) {
        const u32 capacity = g_preview.asked_capacity ? g_preview.asked_capacity * 2 : 512;
        auto* grown = commit_pages<u64>(usize{capacity} * sizeof(u64));
        if (!grown) return;
        copy_bytes(grown, g_preview.asked, g_preview.asked_count * u32{sizeof(u64)});
        const u32 count = g_preview.asked_count;
        release_asked();
        g_preview.asked = grown;
        g_preview.asked_count = count;
        g_preview.asked_capacity = capacity;
    }
    copy_bytes(g_preview.asked + at + 1, g_preview.asked + at, (g_preview.asked_count - at) * u32{sizeof(u64)});
    g_preview.asked[at] = channel_id;
    ++g_preview.asked_count;
}

const ChannelRecord* private_channel(u64 channel_id) noexcept {
    const ChannelRecord* channel = chat_state_store_find_channel(g_app.account_ui->chat_state, channel_id);
    return channel && channel_is_private(channel->type) ? channel : nullptr;
}

void shown(bool changed) noexcept {
    if (!changed) return;
    saturating_increment(g_app.account_ui->navigation_view.revision);
    application_request_frame();
}

bool note_preloaded(void*, const PrivatePreviewInput& message) noexcept {
    // Only the conversations this account has: an answer for another one is not shown.
    if (private_channel(message.channel_id)) shown(private_preview_store_note(&g_preview.store, message));
    return true;
}

// Userdoccers, message flags: IS_VOICE_MESSAGE.
constexpr u32 kVoiceMessageFlag = 1u << 13;

u8 embed_media(GatewayMessageEmbedType type) noexcept {
    return type == GatewayMessageEmbedType::image                                               ? private_preview_image
           : type == GatewayMessageEmbedType::video || type == GatewayMessageEmbedType::gifv ? private_preview_video
                                                                                             : private_preview_other;
}

PrivatePreviewInput preview_input(const GatewayMessageEvent& message) noexcept {
    PrivatePreviewInput input{};
    input.channel_id = message.channel_id;
    input.message_id = message.id;
    input.author_id = message.author_id;
    input.content = message.content;
    if (message.stickers.count) input.sticker = message.stickers[0].name;
    if (message.poll.present) input.poll = message.poll.question;
    for (u32 i = 0; i < message.components.count && !input.checkpoint.bytes; ++i)
        if (message.components[i].type == gateway_component_checkpoint_card)
            input.checkpoint = gateway_checkpoint_label(message.components[i].style);
    if (message.embeds.count) {
        input.embed_title = message.embeds[0].title;
        input.embed_description = message.embeds[0].description;
        input.embed_url = message.embeds[0].url;
    }
    if (message.mention_users.count) input.member_id = message.mention_users[0].id;
    input.type = message.type;
    input.attachments = static_cast<u8>(minimum(message.attachments.count, 255u));
    for (u32 i = 0; i < message.attachments.count; ++i)
        input.attachment_media |= private_preview_attachment_media(message.attachments[i].content_type);
    input.embeds = static_cast<u8>(minimum(message.embeds.count, 255u));
    for (u32 i = 0; i < message.embeds.count; ++i) input.embed_media |= embed_media(message.embeds[i].type);
    input.voice = (message.flags & kVoiceMessageFlag) != 0;
    input.forwarded = message.snapshot.present;
    input.call_ongoing = message.call.present && !message.call.ended;
    input.call_joined = message.call.participated;
    return input;
}

}

const PrivatePreviewStore* application_private_previews() noexcept {
    return scope_current() ? &g_preview.store : nullptr;
}

void application_private_preview_gateway(const GatewayClientEvent& event, ConstSlice<u8> payload) noexcept {
    if (!scope_current()) return;
    if (event.kind == GatewayClientEventKind::ready) {
        g_preview.asked_count = 0;
        return;
    }
    if (event.kind != GatewayClientEventKind::dispatch) return;
    const auto kind = event.dispatch_kind;
    if (kind == GatewayClientDispatchKind::message_delete) {
        shown(private_preview_store_delete(&g_preview.store, event.message.channel_id, event.message.id));
        return;
    }
    if ((kind != GatewayClientDispatchKind::message_create && kind != GatewayClientDispatchKind::message_update) ||
        !private_channel(event.message.channel_id))
        return;
    GatewayMessageEvent message;
    if (!gateway_client_event_as_message(event, payload, g_message_event_scratch.view(), &message) ||
        (kind == GatewayClientDispatchKind::message_update &&
         !(message.fields & (gateway_message_field_content | gateway_message_field_call))))
        return;
    // An update of a call carries its end.
    const PrivatePreviewInput input = preview_input(message);
    shown(kind == GatewayClientDispatchKind::message_create ? private_preview_store_note(&g_preview.store, input)
                                                            : private_preview_store_edit(&g_preview.store, input));
}

void application_private_preview_restore(ConstSlice<PrivatePreview> records) noexcept {
    if (!scope_current()) {
        log_write(LogLevel::warning, "private", "preview_restore_without_account");
        return;
    }
    if (private_preview_store_restore(&g_preview.store, records)) shown(true);
    else log_write(LogLevel::warning, "private", "preview_restore_rejected");
}

void application_private_preview_synchronize() noexcept {
    if (!scope_current()) return;
    const MessageStore& store = g_app.message_view.store;
    const u64 channel_id = g_app.account_ui->active_channel_id;
    const MessageRecord* newest = store.count ? message_store_ordered_record(store, store.count - 1) : nullptr;
    if (!newest || newest->channel_id != channel_id || newest->delivery != MessageDeliveryState::authoritative ||
        !private_channel(channel_id))
        return;
    const MessageStoreResult found = message_store_find(store, newest->id);
    if (!found.ok()) return;
    // The loaded message's text alone, for a message no Gateway event or preload showed: a newest message without any
    // (an attachment, a call) keeps the line it has.
    const PrivatePreview* known = private_preview_store_find(g_preview.store, channel_id);
    if (known && known->message_id >= newest->id) return;
    PrivatePreviewInput input{};
    input.channel_id = channel_id;
    input.message_id = newest->id;
    input.author_id = newest->author_id;
    input.content = message_store_content(store, found.handle);
    input.type = newest->type;
    if (input.content.bytes && (newest->type == 0 || newest->type == 19 || newest->type == 4))
        shown(private_preview_store_note(&g_preview.store, input));
}

bool application_private_preview_pending(u64 now_ms) noexcept {
    if (!scope_current() || g_preview.request_id || now_ms < g_preview.retry_at_ms) return false;
    if (g_preview.request.count) return true;
    const AccountUiRuntime& ui = *g_app.account_ui;
    const ShellNavigationScene& scene = g_app.shell_navigation_scene;
    if (!ui.chat_state.home_selected || !(g_app.shell_scene.layout_flags & ui_shell_layout_touch) || !scene.active)
        return false;
    PreloadMessagesRequest& request = g_preview.request;
    for (u32 i = 0; i < scene.count && request.count < kPreloadMessagesMaximumChannels; ++i) {
        const u64 id = scene.rows[i].view.id;
        const ChannelRecord* channel = channel_is_private(scene.rows[i].view.type) ? private_channel(id) : nullptr;
        const PrivatePreview* preview = channel ? private_preview_store_find(g_preview.store, id) : nullptr;
        if (channel && channel->last_message_id && !asked(id) &&
            (!preview || preview->message_id < channel->last_message_id))
            request.channel_ids[request.count++] = id;
    }
    return request.count != 0;
}

bool application_private_preview_submit(u64 request_id, u64 now_ms) noexcept {
    if (!request_id || !application_private_preview_pending(now_ms)) return false;
    const RestClientSubmitResult submitted =
        account_module_preload_messages(g_app.account.instance, &g_preview.request, request_id);
    if (!submitted.ok()) {
        g_preview.retry_at_ms = now_ms + (submitted.error == RestClientSubmitError::busy ? 50 : kRetryMs);
        return false;
    }
    for (u32 i = 0; i < g_preview.request.count; ++i) ask(g_preview.request.channel_ids[i]);
    g_preview.request_id = request_id;
    return true;
}

bool application_private_preview_response(const RestClientResponse& response, Utf8View body) noexcept {
    if (!scope_current() || response.request_id != g_preview.request_id) return true;
    g_preview.request_id = 0;
    if (!response.succeeded()) {
        log_u64(LogLevel::warning, "private", "preload_messages_http_status", response.status_code);
        // A rate limit, a server error or a lost connection sends the batch again after its Retry-After (else 5 s);
        // any other answer ends it: those conversations show no preview until a message comes.
        const bool again = !response.transport_ok() || response.rate_limited || response.status_code == 429 ||
                           response.status_code >= 500;
        if (!again) {
            g_preview.request.count = 0;
            return true;
        }
        const u64 now = clock_monotonic_milliseconds();
        g_preview.retry_at_ms = maximum(response.retry_at_ms, now + maximum(response.rate.retry_after_ms, kRetryMs));
        return true;
    }
    g_preview.request.count = 0;
    AccountUiRuntime& ui = *g_app.account_ui;
    if (!preload_messages_decode(body, {ui.message_history_page_structurals, kMessageHistoryPageStructuralCount},
                                 {reinterpret_cast<char*>(ui.transient_scratch), kAccountUiTransientScratchBytes},
                                 ui.chat_state.self_user_id, note_preloaded, nullptr))
        log_write(LogLevel::warning, "private", "preload_messages_decode_failed");
    return true;
}

void application_private_preview_release() noexcept {
    private_preview_store_release(&g_preview.store);
    release_asked();
    reset_value(&g_preview);
}

}
#endif
