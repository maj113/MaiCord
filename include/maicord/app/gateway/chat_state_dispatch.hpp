#pragma once

#include "maicord/model/chat/channel_topic_store.hpp"
#include "maicord/model/guild/detail_store.hpp"

namespace maicord {

struct UserStore;

struct ChatStateStore;
enum class ChatStateStoreError : u8;

enum class GatewayClientDispatchKind : u8;
struct GatewayClientEvent;

enum class ChatStateApplyError : u8 { none, invalid_input, unsupported_event, invalid_payload, capacity };

struct ChatStateApplyResult {
    ChatStateStoreError store_error;
    ChatStateApplyError error;
    u32 guilds;
    u32 channels;
    u32 roles;
    u32 overwrites;
    u32 emojis;
    bool selection_changed;

    constexpr bool ok() const noexcept { return error == ChatStateApplyError::none; }
};

bool gateway_client_dispatch_is_state(GatewayClientDispatchKind kind) noexcept;
// Typed current-self authority is independent of the selected participant list.
// The complete payload is preflighted before any cached channel proof changes.
ChatStateApplyResult chat_state_apply_thread_authority(
    const GatewayClientEvent&, ConstSlice<u8>, ChatStateStore*) noexcept;
// Accepts a complete routed event, including validated notification metadata.
// Ordinary state uses its exact body prefix; malformed metadata publishes no
// state mutation. Already normalized ordinary events remain accepted.
ChatStateApplyResult chat_state_apply_gateway_event(ChatStateStore* store,
                                                          const GatewayClientEvent& event,
                                                          ConstSlice<u8> payload,
                                                          Slice<u64> guild_id_scratch,
                                                          UserStore* users = nullptr) noexcept;
#if defined(MAICORD_ACCOUNT_IMAGE)
// READY as a diff, once the stores hold an account image: a guild READY does not list goes,
// a listed one keeps its records (and the screen its rows) until its READY guild record replaces them, and the
// selection and the private channels stay (the end of READY removes those it did not list:
// application_account_images_observe). Off (the default), READY clears the guilds and private channels first.
void chat_state_apply_ready_as_diff(bool on) noexcept;
bool chat_state_ready_as_diff() noexcept;
#endif
// Server details of a guild create/update, applied after `state` took the
// same event so its permissions decide whether the raw feature names are
// kept: with Manage Server, or while permissions are still unresolved. A
// guild delete that is not an outage drops the guild and READY clears the
// store. True when the store changed.
bool guild_detail_store_apply_gateway_event(GuildDetailStore* store, const ChatStateStore& state,
                                            const GatewayClientEvent& event, ConstSlice<u8> payload) noexcept;
// Channel topics of an event the chat state accepted: a guild create replaces its guild's, a channel create or update
// that carried a topic sets it (null or empty clears it), a channel delete, a guild delete or an outage drops them,
// and READY clears the store.
void channel_topic_store_apply_gateway_event(ChannelTopicStore* store, const GatewayClientEvent& event,
                                             ConstSlice<u8> payload) noexcept;

}
