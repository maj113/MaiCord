#pragma once
#include "maicord/app/gateway/client_event.hpp"
#include "maicord/model/guild/detail_store.hpp"
#include "maicord/model/notifications/message_notifications.hpp"
#include "maicord/protocol/gateway/typing_events.hpp"

namespace maicord {

struct GatewayMessageReactionEvent;
struct RelationshipMutation;

struct GatewayClientNotificationThreadRecord {
    MessageNotificationThreadSetting thread;
    u32 flags, known_gates, gates, reserved;
};
bool gateway_client_notification_entry(const GatewayClientEvent&, ConstSlice<u8>,
                                       MessageNotificationGuildSetting*) noexcept;
bool gateway_client_notification_override_at(ConstSlice<u8>, u32, MessageNotificationOverride*) noexcept;
bool gateway_client_notification_sidecar(ConstSlice<u8>, GatewayClientNotificationSidecar*,
                                         ConstSlice<u8>*) noexcept;
bool gateway_client_notification_thread_at(ConstSlice<u8>, u32,
                                           GatewayClientNotificationThreadRecord*) noexcept;
bool gateway_client_notification_trim(const GatewayClientEvent&, ConstSlice<u8>, GatewayClientEvent*,
                                      ConstSlice<u8>*) noexcept;
struct GatewayClientDispatchRouteResult;
// Same two-pass READY producer used by the outer preflight. Policy
// failure emits incomplete plus nonarming completion, never transport failure.
// `guilds`: the READY event's payload (its servers' IDs); the entries of other servers are not published.
// `document`: null, or READY's document (its index lies outside both scratches).
GatewayClientDispatchRouteResult gateway_client_publish_notification_snapshot(
    const GatewayReady&, ConstSlice<u8> guilds, Slice<u32> array_scratch, Slice<u32> object_scratch,
    Slice<char> payload_scratch, u64 sequence, u64 now_ms,
    bool (*publish)(void*, const GatewayClientEvent&, ConstSlice<u8>) noexcept, void* context,
    const JsonIndexedDocument* document = nullptr) noexcept;

struct GatewayClientDispatchRouteResult {
    GatewayEventDecodeError event_error;
    GatewayClientDispatchRouteError error;
    JsonScanError scan_error;
    JsonReadError read_error;
    u32 error_offset;
    u32 detail;
    // A state record failed only because its payload scratch was full; the
    // same record may fit a larger scratch.
    bool payload_overflow;

    constexpr bool ok() const noexcept { return error == GatewayClientDispatchRouteError::none; }
};

// The pointer-free relationship record at *cursor of a relationship event's payload, as the route or the snapshot
// stream wrote it; the cursor moves past it.
void gateway_client_relationship_record(ConstSlice<u8> payload, u32* cursor, RelationshipMutation* mutation) noexcept;
using GatewayRelationshipPublish = bool (*)(void* context, const GatewayClientEvent& event,
                                            ConstSlice<u8> payload) noexcept;
// Used by the READY worker and by credential-free queue fixtures. A
// completion is queued only after every relationship and initial presence
// record validates and is queued. Consumers stage rows until that completion. `document`: null, or a document
// that holds both values (READY's), which they are then read through.
// payload: kGatewayClientDispatchPayloadCapacity bytes of scratch for the presences' records.
GatewayClientDispatchRouteResult gateway_client_publish_relationship_snapshot(
    JsonValue relationships, JsonValue merged_presences, Slice<u32> array_scratch,
    Slice<u32> object_scratch, Slice<char> payload, u64 sequence, u64 now_ms, GatewayRelationshipPublish publish,
    void* context, const JsonIndexedDocument* document = nullptr) noexcept;
enum class GatewayVoiceStateSource : u8 {
    guild,  // The voice_states value of a READY guild or GUILD_CREATE object: replaces guild_id's states.
    update, // VOICE_STATE_UPDATE data.
    batch,  // VOICE_STATE_UPDATE_BATCH or CALL_CREATE data: the rows of its voice_states.
};
// Queues session-free voice_state_snapshot chunks, preceded by user_snapshot
// batches for embedded member users. Every row validates before anything is
// queued; malformed documents are skipped. Returns false only when queueing
// fails. `data` (see the source) is read through `document`, which holds it.
// payload must hold kGatewayClientDispatchPayloadCapacity.
bool gateway_client_publish_voice_states(const JsonIndexedDocument& document, JsonValue data,
                                         GatewayVoiceStateSource source, u64 guild_id, Slice<char> payload,
                                         u64 sequence, u64 now_ms, GatewayRelationshipPublish publish,
                                         void* context) noexcept;
// PASSIVE_UPDATE_V2: the server sends voice joins, moves and leaves for guilds the
// session does not actively subscribe as updated_voice_states/removed_voice_states
// instead of VOICE_STATE_UPDATE. updated_members users precede the rows. The data is read through the frame's
// index (gateway_client_route_dispatch reads it after this), else scanned into `scratch`.
bool gateway_client_publish_passive_voice_states(const GatewayEnvelope& envelope, Slice<u32> scratch,
                                                 Slice<char> payload, u64 sequence, u64 now_ms,
                                                 GatewayRelationshipPublish publish, void* context) noexcept;
// The next three publish one array of a READY guild or GUILD_CREATE object, the value that
// gateway_client_publish_guild_arrays found. Each needs a publish callback, a nonzero guild_id, 64 entries
// of scratch and a payload of kGatewayClientDispatchPayloadCapacity bytes.
// stage_instances[]: one replace snapshot for guild_id when it is an array (malformed rows are skipped).
bool gateway_client_publish_stage_instances(JsonValue instances, u64 guild_id, Slice<u32> scratch,
                                            Slice<char> payload, u64 sequence, u64 now_ms,
                                            GatewayRelationshipPublish publish, void* context) noexcept;
// guild_scheduled_events[]: one verbatim guild_scheduled_event_snapshot when it is an array that fits.
bool gateway_client_publish_scheduled_events(JsonValue events, u64 guild_id, Slice<char> payload, u64 sequence,
                                             u64 now_ms, GatewayRelationshipPublish publish, void* context) noexcept;
// stickers[]: one verbatim guild_stickers_update when the list is present and fits.
bool gateway_client_publish_guild_stickers(JsonValue stickers, u64 guild_id, Slice<u32> scratch, Slice<char> payload,
                                           u64 sequence, u64 now_ms, GatewayRelationshipPublish publish,
                                           void* context) noexcept;
// The voice states, stage instances, scheduled events and stickers of a READY guild or GUILD_CREATE
// object, in that order. One visit finds the four arrays (the last duplicate key wins, as in each
// publisher). `document`: null, or a document that holds `guild` and whose index lies outside `scratch`
// (the visit then needs no scan). Returns false only when queueing fails.
bool gateway_client_publish_guild_arrays(JsonValue guild, u64 guild_id, Slice<u32> scratch, Slice<char> payload,
                                         u64 sequence, u64 now_ms, GatewayRelationshipPublish publish,
                                         void* context, const JsonIndexedDocument* document = nullptr) noexcept;
// STAGE_INSTANCE_CREATE/UPDATE/DELETE as a one-record stage_instance_snapshot.
// A malformed instance routes as unknown (never a session failure).
GatewayClientDispatchRouteResult gateway_client_route_stage_instance(const GatewayEnvelope& envelope,
                                                                     Slice<u32> scratch, u32 maximum_depth,
                                                                     Slice<char> payload_scratch,
                                                                     GatewayClientEvent* event,
                                                                     ConstSlice<u8>* payload) noexcept;
// READY_SUPPLEMENTAL guilds[] carry the initial voice_states of every available
// guild (READY guilds do not). Each listed guild replaces its states; entries
// without voice_states are skipped. `data` is read through `document`, which holds it.
bool gateway_client_publish_supplemental_voice_states(const JsonIndexedDocument& document, JsonValue data,
                                                      Slice<char> payload, u64 sequence, u64 now_ms,
                                                      GatewayRelationshipPublish publish, void* context) noexcept;
// The friends' presences of `merged_presences`, read through `document`, which holds it.
GatewayClientDispatchRouteResult gateway_client_publish_friend_presences(
    const JsonIndexedDocument& document, JsonValue merged_presences, Slice<char> payload, u64 sequence,
    u64 now_ms, GatewayRelationshipPublish publish, void* context) noexcept;
// READY_SUPPLEMENTAL merged_presences.guilds, aligned with its guilds array:
// each presence is published as a PRESENCE_UPDATE of its guild (a user account
// gets them only for its friends and the users it has an open DM with, whose
// status the DM rows show even without an activity).
// `data` and each presence are read through `document`, which holds them.
// Malformed rows are skipped; only a full mailbox fails.
// payload: kGatewayClientDispatchPayloadCapacity bytes of scratch, as for the friends' presences.
GatewayClientDispatchRouteResult gateway_client_publish_guild_presences(
    const JsonIndexedDocument& document, JsonValue data, Slice<char> payload, u64 sequence, u64 now_ms,
    GatewayRelationshipPublish publish, void* context) noexcept;

// Shared unread-channel normalization. Staging storage may be touched on error;
// the descriptor and payload are committed only after the complete array validates.
GatewayClientDispatchRouteResult gateway_client_route_channel_cursors(const GatewayEnvelope& envelope,
    Slice<u32> structural_scratch, u32 maximum_depth, Slice<char> storage,
    GatewayClientEvent* event, ConstSlice<u8>* payload) noexcept;
// Record `index` of a channel cursor payload as gateway_client_route_channel_cursors wrote it.
GatewayClientChannelCursor gateway_client_channel_cursor_record(ConstSlice<u8> payload, u32 index) noexcept;
// Deterministic worker-side routing boundary. It decodes supported message
// mutations while the Gateway envelope views are still valid. Returned payload
// bytes point into content_scratch or bulk_ids and must be copied before reuse.
// message_scratch (app/chat/messages/event_scratch.hpp) is the storage MESSAGE_CREATE/UPDATE decode into; a message
// dispatch routed without one fails as invalid input, every other event needs none.
struct GatewayMessageDecodeScratch;
GatewayClientDispatchRouteResult gateway_client_route_dispatch(
    const GatewayEnvelope& envelope, Slice<u32> structural_scratch, u32 maximum_depth,
    Slice<char> content_scratch, Slice<u64> bulk_ids, u64 self_user_id, GatewayClientEvent* event,
    ConstSlice<u8>* payload, GatewayMessageDecodeScratch* message_scratch = nullptr) noexcept;
inline GatewayClientDispatchRouteResult gateway_client_route_dispatch(
    const GatewayEnvelope& envelope, Slice<u32> structural_scratch, u32 maximum_depth,
    Slice<char> content_scratch, Slice<u64> bulk_ids, GatewayClientEvent* event, ConstSlice<u8>* payload,
    GatewayMessageDecodeScratch* message_scratch = nullptr) noexcept {
    return gateway_client_route_dispatch(envelope, structural_scratch, maximum_depth, content_scratch,
                                         bulk_ids, 0, event, payload, message_scratch);
}
// The pointer-free marker queued in place of a dispatch its route rejected:
// error metadata, the recovery kind its event family needs, and for the
// remaining (unknown) kind the event name. Never payload contents.
void gateway_client_route_failure_event(const GatewayEnvelope& envelope,
                                        const GatewayClientDispatchRouteResult& routed, u64 now_ms,
                                        GatewayClientEvent* event) noexcept;
// Supplies `bytes` of committed storage for one oversized record, at a fixed
// base address. It may wait for the consumer to release the previous one.
struct GatewayClientLargeRecord {
    bool (*acquire)(void* context, u32 bytes, Slice<char>* storage) noexcept;
    void* context;
};
// gateway_client_route_dispatch, except that a state record overflowing
// content_scratch is routed again into growing spans (256 KiB doubling to
// kGatewayClientGuildRecordCapacity) of the large record storage. The payload
// then points into that storage.
GatewayClientDispatchRouteResult gateway_client_route_dispatch_large(
    const GatewayEnvelope& envelope, Slice<u32> structural_scratch, u32 maximum_depth,
    Slice<char> content_scratch, Slice<u64> bulk_ids, u64 self_user_id, GatewayClientLargeRecord large,
    GatewayClientEvent* event, ConstSlice<u8>* payload,
    GatewayMessageDecodeScratch* message_scratch = nullptr) noexcept;
GatewayClientDispatchRouteResult gateway_client_route_state_dispatch(
    const GatewayEnvelope& envelope, Slice<u32> structural_scratch, u32 maximum_depth,
    Slice<char> payload_scratch, u64 self_user_id, GatewayClientEvent* event, ConstSlice<u8>* payload,
    bool* handled) noexcept;
// Projects a REST channel receipt with the CHANNEL_CREATE rules. Keeps event metadata.
GatewayClientDispatchRouteResult gateway_client_route_channel_create(
    JsonValue data, Slice<u32> structural_scratch, u32 maximum_depth, Slice<char> storage,
    u64 self_user_id, GatewayClientEvent* event, ConstSlice<u8>* payload) noexcept;
GatewayClientDispatchRouteResult gateway_client_route_private_channel(
    JsonValue data, Slice<u32> structural_scratch, u32 maximum_depth, Slice<char> storage,
    GatewayClientEvent* event, ConstSlice<u8>* payload) noexcept;
GatewayClientDispatchRouteResult gateway_client_route_member_list_dispatch(
    const GatewayEnvelope& envelope, Slice<u32> structural_scratch, u32 maximum_depth,
    Slice<char> payload_scratch, GatewayClientEvent* event, ConstSlice<u8>* payload,
    bool* handled) noexcept;
// GUILD_MEMBER_REMOVE and GUILD_BAN_ADD/REMOVE: guild ID plus one user record.
GatewayClientDispatchRouteResult gateway_client_route_guild_admin_dispatch(
    const GatewayEnvelope& envelope, Slice<u32> structural_scratch, u32 maximum_depth,
    Slice<char> payload_scratch, GatewayClientEvent* event, ConstSlice<u8>* payload,
    bool* handled) noexcept;
// The guild and the user of a GUILD_MEMBER_REMOVE or GUILD_BAN_ADD/REMOVE event's one user record; name prefers the
// display name.
void gateway_client_event_guild_membership(const GatewayClientEvent& event, ConstSlice<u8> payload, u64* guild_id,
                                           u64* user_id, Utf8View* name) noexcept;
GatewayClientDispatchRouteResult gateway_client_route_thread_member_dispatch(
    const GatewayEnvelope& envelope, Slice<u32> structural_scratch, u32 maximum_depth,
    Slice<char> payload_scratch, u64 self_user_id, GatewayClientEvent* event, ConstSlice<u8>* payload,
    bool* handled) noexcept;
// `document`: null, or READY's document, whose index lies outside both scratches (the guilds are then visited
// through it).
GatewayClientDispatchRouteResult gateway_client_route_ready(
    const GatewayReady& ready, Slice<u32> structural_scratch, Slice<u32> object_scratch, u32 maximum_depth,
    Slice<char> payload_scratch, GatewayClientEvent* event, ConstSlice<u8>* payload,
    const JsonIndexedDocument* document = nullptr) noexcept;
// Fallback for a full guild object whose typed route failed: reads only its
// "id" and produces an unavailable GUILD_CREATE (the guild stays listed and
// shows as unavailable). False when no single valid id can be read.
bool gateway_client_route_guild_placeholder(JsonValue guild, Slice<u32> structural_scratch,
                                            u32 maximum_depth, GatewayClientEvent* event) noexcept;
bool gateway_client_event_as_ready_guilds(const GatewayClientEvent& event, ConstSlice<u8> payload,
                                          Slice<u64> guild_ids, u32* guild_count) noexcept;
bool gateway_client_event_state_name(const GatewayClientEvent& event, ConstSlice<u8> payload,
                                     Utf8View* name) noexcept;
bool gateway_client_event_guild_icon(const GatewayClientEvent& event, ConstSlice<u8> payload,
                                     Utf8View* icon_hash) noexcept;
// The bytes of a channel's topic, which follows its name (GatewayClientStateMutation::topic).
constexpr u32 gateway_client_channel_topic_bytes(const GatewayClientStateMutation& state) noexcept {
    return state.topic ? state.topic - 1u : 0u;
}
// A channel create or update's topic (empty for a null or empty one); false when the event carried no topic.
bool gateway_client_event_channel_topic(const GatewayClientEvent& event, ConstSlice<u8> payload,
                                        Utf8View* topic) noexcept;
// Guild create/update payloads lead with the name, icon and banner strings.
constexpr u32 gateway_client_guild_banner_bytes(const GatewayClientStateMutation& state) noexcept {
    return state.guild_banner ? state.guild_banner - 1u : 0u;
}
constexpr u32 gateway_client_guild_strings_bytes(const GatewayClientStateMutation& state) noexcept {
    return static_cast<u32>(state.name_bytes) + state.icon_bytes + gateway_client_guild_banner_bytes(state) +
           state.guild_details_bytes;
}
// The banner hash (empty for a null banner); false when the event carried no
// banner key or the payload is malformed.
bool gateway_client_event_guild_banner(const GatewayClientEvent& event, ConstSlice<u8> payload,
                                       Utf8View* banner_hash) noexcept;
// Server details after the banner: the GuildDetails header (model/guild/detail_store.hpp), then the description, the
// vanity code and the feature names. Each name is one length byte and its UTF-8 bytes, in the order the server sent
// them. Fields are valid only where `known` (GuildDetailField) has their bit.
// False when the event carries no details record or it is malformed.
bool gateway_client_event_guild_details(const GatewayClientEvent& event, ConstSlice<u8> payload,
                                        GuildDetails* details, Utf8View* description,
                                        Utf8View* vanity_url_code, ConstSlice<u8>* feature_names) noexcept;
// A GUILD_CREATE channel record; the walk starts at zero *cursor and *index and moves both past each record.
struct GatewayClientGuildChannelRecord {
    GatewayClientStateMutation channel;
    Utf8View name;
    // Empty unless channel.topic says the record carried one.
    Utf8View topic;
    ConstSlice<u8> overwrites;
};
bool gateway_client_event_next_guild_channel(const GatewayClientEvent& event, ConstSlice<u8> payload, u32* cursor,
                                             u32* index, GatewayClientGuildChannelRecord* record) noexcept;
// Transient offsets into a typed packet; no role/name copies.
// Used output must not overlap event/payload. A failed scan may leave a partial
// output prefix; only a successful table may be used with guild_role_at.
bool gateway_client_event_guild_role_offsets(const GatewayClientEvent& event, ConstSlice<u8> payload,
                                             Slice<u32> offsets) noexcept;
// offset must come from a successful guild_role_offsets for this same packet, which checked the record's bounds.
void gateway_client_event_guild_role_at(ConstSlice<u8> payload, u32 offset, GatewayClientRoleMutation* role,
                                        Utf8View* name) noexcept;
// One emoji record of a guild event's emoji block and its roles and name, walked as the channels are.
struct GatewayClientGuildEmojiRecord {
    GatewayClientEmojiMutation emoji;
    ConstSlice<u8> roles;
    Utf8View name;
};
bool gateway_client_event_next_guild_emoji(const GatewayClientEvent& event, ConstSlice<u8> payload,
                                           u32* cursor, u32* index, GatewayClientGuildEmojiRecord* record) noexcept;
bool gateway_client_event_channel_overwrites(const GatewayClientEvent& event, ConstSlice<u8> payload,
                                             ConstSlice<u8>* overwrite_payload) noexcept;
bool gateway_client_permission_overwrite_at(ConstSlice<u8> overwrite_payload, u32 overwrite_count,
                                            u32 index,
                                            GatewayClientPermissionOverwriteMutation* overwrite) noexcept;
struct GatewayClientMemberListRecord {
    GatewayClientMemberListMutation mutation;
    ConstSlice<u8> roles, user_appearance, member_appearance;
    Utf8View nickname, display_name, avatar_hash, username;
};
// Reads the record at *cursor of a member list event's payload (the payload exactly as published) and moves the
// cursor past it. False for a record that names list position ~0 or an avatar hash that is not hexadecimal.
bool gateway_client_event_member_list_record(ConstSlice<u8> payload, u32* cursor,
                                             GatewayClientMemberListRecord* record) noexcept;
bool gateway_client_event_as_message(const GatewayClientEvent& event, const ConstSlice<u8>& payload,
                                     GatewayMessageEvent* message) noexcept;
bool gateway_client_event_as_message(const GatewayClientEvent& event, const ConstSlice<u8>& payload,
                                     const GatewayMessageRichScratch& rich_scratch,
                                     GatewayMessageEvent* message) noexcept;
// The checks of gateway_client_event_as_message alone: a message create/update whose payload matches it.
bool gateway_client_event_message_valid(const GatewayClientEvent& event, ConstSlice<u8> payload) noexcept;
// Reads only the copied scalar rich header; no rich descriptor arrays or JSON
// storage are materialized. A valid message without an interaction returns 0.
bool gateway_client_event_message_interaction_user(const GatewayClientEvent& event, ConstSlice<u8> payload,
                                                   u64* user_id) noexcept;
// The author of the referenced message, read the same way: its ID and its name (global name, else username). A
// message without a loaded referenced message gives 0 and an empty name.
bool gateway_client_event_message_reference_author(const GatewayClientEvent& event, ConstSlice<u8> payload,
                                                   u64* user_id, Utf8View* name) noexcept;
// The label of the message's first Checkpoint card (gateway_checkpoint_label), read from the copied component records
// alone; empty for a message without a card.
bool gateway_client_event_message_checkpoint(const GatewayClientEvent& event, ConstSlice<u8> payload,
                                             Utf8View* label) noexcept;
// Mention roles remain little-endian packed after message.content_bytes; the
// reconstructed GatewayMessageEvent carries no unaligned u64 view.
bool gateway_client_event_message_mention_role_at(const GatewayClientEvent& event, ConstSlice<u8> payload,
                                                  u32 index, u64* role_id) noexcept;
bool gateway_client_event_message_member_role_at(const GatewayClientEvent& event, ConstSlice<u8> payload,
                                                 u32 index, u64* role_id) noexcept;
bool gateway_client_event_message_author_name(const GatewayClientEvent& event, ConstSlice<u8> payload,
                                              Utf8View* name) noexcept;
bool gateway_client_event_message_author_avatar_hash(const GatewayClientEvent& event,
                                                     ConstSlice<u8> payload,
                                                     Utf8View* avatar_hash) noexcept;
// The author's server nickname; empty when the member has none.
bool gateway_client_event_message_member_nick(const GatewayClientEvent& event, ConstSlice<u8> payload,
                                              Utf8View* nick) noexcept;
bool gateway_client_event_message_mention_user_at(const GatewayClientEvent& event, ConstSlice<u8> payload,
                                                  u32 index, u64* user_id, Utf8View* name) noexcept;
// Finds the snapshot user list before the first synchronous call. Stops at the first false callback. Names borrow
// payload storage. The callback must not modify or invalidate the event or payload during this visit.
bool gateway_client_event_visit_message_snapshot_mention_users(
    const GatewayClientEvent& event, ConstSlice<u8> payload, void* context,
    bool (*visit)(void*, u64, Utf8View) noexcept) noexcept;
// Recipient add/remove system rows retain their subject (mentions[0]). The
// decoded event leaves mention_users empty; this borrows the first mention
// into storage for those types (a no-op otherwise).
inline bool gateway_client_event_message_system_target(const GatewayClientEvent& event,
                                                       const ConstSlice<u8>& payload,
                                                       GatewayMessageEvent* message,
                                                       GatewayMessageNamedUser* storage) noexcept {
    if (!message || !storage || (message->type != 1 && message->type != 2) || !event.message.mention_user_count ||
        message->mention_users.count)
        return true;
    u64 id = 0;
    Utf8View name{};
    if (!gateway_client_event_message_mention_user_at(event, payload, 0, &id, &name)) return false;
    *storage = {id, name};
    message->mention_users = {storage, 1};
    return true;
}
bool gateway_client_event_as_message_delete(const GatewayClientEvent& event, ConstSlice<u8> payload,
                                            GatewayMessageDeleteEvent* message) noexcept;
bool gateway_client_event_as_message_bulk_delete(const GatewayClientEvent& event, const ConstSlice<u8>& payload,
                                                 const Slice<u64>& ids,
                                                 GatewayMessageBulkDeleteEvent* message) noexcept;
bool gateway_client_event_as_message_reaction(const GatewayClientEvent& event, ConstSlice<u8> payload,
                                              GatewayMessageReactionEvent* reaction) noexcept;
bool gateway_client_event_as_typing_start(const GatewayClientEvent& event, ConstSlice<u8> payload,
                                          GatewayTypingStartEvent* typing) noexcept;

}
