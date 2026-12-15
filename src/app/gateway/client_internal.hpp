#pragma once
#include "maicord/app/gateway/client.hpp"
#include "maicord/app/gateway/client_event.hpp"
#include "maicord/app/gateway/client_voice.hpp"
#include "maicord/app/account/client_session_metadata.hpp"
#include "maicord/app/voice/receive.hpp"
#include "maicord/app/gateway/stream_session.hpp"
#include "maicord/app/gateway/go_live_stream.hpp"
#include "maicord/app/voice/send.hpp"

#include "maicord/core/byte_queue.hpp"
#include "maicord/core/interlocked.hpp"
#include "maicord/core/reserved_bytes.hpp"
#include "maicord/core/stable_storage.hpp"
#include "maicord/core/time.hpp"
#include "maicord/platform/net/tls_client.hpp"
#include "maicord/protocol/gateway/etf.hpp"
#include "maicord/protocol/gateway/endpoint.hpp"
#include "maicord/protocol/gateway/qos_token.hpp"
#include "maicord/protocol/gateway/session.hpp"
#include "maicord/protocol/http/websocket_frame.hpp"
#include "maicord/protocol/http/websocket_handshake.hpp"
#include "dispatch_common.hpp"
#include "relationship_dispatch.hpp"
#include "ready_projection.hpp"
#include "subscription_thread_owner.hpp"
#include "self_status_owner.hpp"
#include "maicord/app/gateway/member_request_owner.hpp"
#include "maicord/app/chat/messages/event_scratch.hpp"
#include "maicord/app/gateway/channel_info_requests.hpp"

#include "maicord/os/thread.hpp"

namespace maicord {
namespace client_detail {}
using namespace client_detail;
namespace client_detail {

inline constexpr char kGatewayUrl[] = "wss://gateway.discord.gg";
inline constexpr u32 kHandshakeBytes = 128 * 1024 + kGatewayClientDispatchPayloadCapacity;
inline constexpr u32 kEncryptedInputBytes = 128 * 1024;
inline constexpr u32 kSessionInputBytes = 128 * 1024;
inline constexpr u32 kMessageBytes = 128 * 1024;
// Large READY payloads use separately reserved message and structural banks.
// Commit their prefixes only as decoding/scanning needs more capacity; wire,
// per-record and mailbox payload limits remain independent.
inline constexpr u32 kStructuralCount = kGatewaySessionMaximumStructuralCount;
inline constexpr u32 kInitialStructuralCount = 1024;
inline constexpr u32 kInitialDecodedMessageBytes = 4096;
inline constexpr u32 kPlainOutputBytes = 64 * 1024;
// One TLS record: the 5-byte header and at most 2^14 + 2048 bytes of ciphertext (RFC 5246 6.2.3, RFC 8446 5.2);
// tls_client_encrypt takes at most one record's plaintext.
inline constexpr u32 kRecordOutputBytes = 5 + 16 * 1024 + 2048;
inline constexpr u64 kPhaseTimeoutMs = 15'000;
// zstd-stream storage: the window plus one message's ETF, growing for a
// large READY and trimmed back afterwards.
inline constexpr u32 kZstdInitialStorageBytes = 384u * 1024u;
inline constexpr u32 kZstdStorageBytes =
    kGatewaySessionMaximumDecodedMessageBytes + kZstdMaximumWindowBytes + kZstdMessageSlackBytes;
// An ETF command: binaries and integers outgrow their JSON text by at most 2.5x.
inline constexpr u32 kEtfCommandBytes = 12u * 1024u;
// The desktop client's connect reasons once its app skeleton has mounted. A live
// capture of the official client sends them on every normal identify, including
// the first one after an interactive sign-in.
inline constexpr char kGatewayConnectReasons[] = "AppSkeleton";

static_assert(kGatewayClientDispatchPayloadCapacity <= kHandshakeBytes - kMessageBytes,
              "Gateway dispatch output must fit in the disjoint scratch half");

// Close frame codes for close_transport: none, an empty close frame (the page's
// WebSocket.close()), or the code the frame carries.
inline constexpr u32 kCloseWithoutFrame = 0;
inline constexpr u32 kCloseWithoutCode = 1;
// The page reconnects with 4000 (op 7, a missed heartbeat acknowledgement).
inline constexpr u32 kCloseReconnect = 4000;
// A close frame still unwritten after this long is dropped with the connection.
inline constexpr u64 kCloseFrameTimeoutMs = 1'000;

// Handshake sends come first; from pong on the send carries a Gateway frame (gateway_action on:
// one that also holds the plaintext record to erase).
enum class SendPurpose : u8 {
    none,
    // The close frame of a connection being dropped.
    closing,
    tls_handshake,
    websocket_opening,
    pong,
    gateway_action,
    guild_subscription,
    voice_state,
    self_status,
    guild_members,
    stream,
    channel_info,
};

struct GatewayClientRuntime {
    NetworkResolver resolver;
    NetworkConnection connection;
    TlsClient tls;
    ByteQueue encrypted_input;
    GatewaySession session;
    GatewayEndpoint endpoint;
    GatewayEndpoint initial_endpoint;
    GatewayClientMailbox events;
    // An oversized guild record (beyond the ring) is routed into this
    // reservation, committed only while one is in flight. The worker owns it
    // while large_record_lease is 0; from the external push until the UI
    // copied the payload out, the consumer owns it and decommits it.
    ReservedBytes large_record;
    volatile LONG large_record_lease;
    // Compressed payloads beyond handshake_output's first half (a large READY);
    // committed only while such a payload is received and inflated.
    ReservedBytes compressed_spill;
    HANDLE mailbox_space;
    // Records or snapshots published since the consumer was last signaled. The worker
    // signals once per handled network event (gateway_worker_handler).
    bool notify_pending;
    u64 mailbox_deadline_ms;
    SecureBuffer credential;
    GatewayResumeState resume;
    // Live Gateway sequence of `resume`; written by the worker, read by it and by the snapshot reader.
    volatile LONG64 resume_sequence;
    GatewayReactionBatchCursor reaction_batch;
    u64 resume_user_id; // Protected by resume_lock together with its matching session.
    SRWLOCK resume_lock;
    // A token READY handed out (AUTH_TOKEN_REFRESH) that the owner has not taken yet; under resume_lock.
    SecureBuffer refreshed_credential;
    // A token the owner replaced (a password or MFA change) that the worker sends from its next IDENTIFY or RESUME;
    // under resume_lock (gateway_adopt_replacement_credential).
    SecureBuffer replacement_credential;
    SRWLOCK subscription_lock;
    NetworkSignal subscription_signal;
#if defined(MAICORD_ACCOUNT_IMAGE)
    // Connect now (gateway_client_connect_now): set by the owner, taken by the worker at the signal. The next HELLO
    // then beats at once.
    volatile LONG connect_now;
    bool heartbeat_after_hello;
    // The radio is up (gateway_client_beat_early): set by the owner, taken by the worker at the signal.
    volatile LONG beat_early;
    // The app is in the background (gateway_client_set_background): set by the owner, read by the worker, whose op 37
    // frames wait while it is set. background_cleared: the frames that empty the held guilds went out since the app
    // went to the background (drive_background_subscriptions).
    volatile LONG background;
    bool background_cleared;
    // The member list the background frames park (GatewayParkedList), set with background. Under subscription_lock.
    GatewayParkedList parked;
    // The guilds the server may hold op 37 subscriptions of for this session: each guild a frame went to since the
    // READY (a RESUME keeps the server's subscriptions, so a reconnect keeps the list), until a background frame
    // empties them. Past 64 guilds the newest are not held (hold_guild).
    u64 held_guilds[64];
    u32 held_guild_count;
    // The owner's stop is an account switch's (gateway_client_park): the close keeps the session resumable.
    volatile LONG park;
    // The session is an account image's (another process's), resumed: the server still holds that process's member
    // list ranges, and answers an identical op 37 with no SYNC. Each guild's ranges are withdrawn once before this
    // process asks for them (withdraw_inherited_channels); a READY ends the inherited session.
    bool inherited_session;
    u32 withdrawn_guild_count;
    u64 withdrawn_guilds[16];
#endif
    GatewayGuildSubscription desired_subscription;
    GatewaySubscriptionThreadOwner thread_subscription_owner;
    GatewaySelfStatusOwner self_status;
    GatewayMemberRequestOwner member_requests;
    GatewayChannelInfoRequests channel_info; // Under subscription_lock.
    u8* self_status_group;
    u32 self_status_group_bytes;
    u64 self_status_deadline_ms;
    GatewayLocalPresence local_presence; // Under subscription_lock.
    GatewayVoiceControl voice;
    VoiceConnection voice_connection;
    VoiceReceive voice_receive;
    VoiceSend voice_send;
    NetworkSignal voice_send_signal; // Capture thread: queued frames or new settings.
    SRWLOCK voice_lock;
    NetworkSignal voice_signal;
    GatewayVoiceStateUpdate desired_voice;
    GatewayClientVoiceSnapshot voice_snapshot;
    GatewayClientVoiceVideoSnapshot voice_video_snapshot; // Under voice_lock.
    // A new value for each publication of the four snapshots, never zero. The worker writes it under voice_lock. A
    // reader that sees its last value again has current copies.
    volatile LONG voice_revision;
    // UI-requested stopped video users (under voice_lock), applied by the worker.
    u64 video_unwanted[kVoiceVideoUnwantedUsers];
    u32 video_unwanted_count;
    bool video_unwanted_dirty;
    // Watched stream video want (tagged voice_video_wanted IDs), under voice_lock.
    u64 stream_unwanted_owner;
    bool stream_wants_dirty;
    GatewayVideoFrames video_frames; // Under voice_lock; installed by the worker.
    bool video_frames_dirty;
    // Set under voice_lock with each of the three dirty flags above. The worker reads it without the lock.
    volatile LONG video_wants_pending;
    // The user volumes that the UI thread wants, under voice_lock. The UI thread never takes the playback lock: the
    // worker copies this table into the playback (apply_user_audio). users_pending is set under voice_lock with each
    // change, and the worker reads it without the lock.
    VoiceUserAudio desired_users[kVoicePlaybackUsers];
    u32 desired_user_count;
    volatile LONG users_pending;
    bool voice_request_pending;
    // Go Live watch. UI requests are under voice_lock; the session is worker-owned.
    GatewayStreamSession stream;
    GatewayStreamKey desired_stream;
    GatewayClientStreamSnapshot stream_snapshot; // Under voice_lock.
    u32 desired_stream_volume;
    bool stream_request_pending, stream_volume_pending;
    // Go Live sending (go_live_stream.hpp). UI commands queue under voice_lock;
    // the session is worker-owned.
    GatewayGoLive go_live;
    GoLiveCommand go_live_commands[kGatewayGoLiveCommands];
    u32 go_live_command_count;
    GoLiveSnapshot go_live_snapshot; // Under voice_lock.
    void* go_live_backend;           // The producers' context; under voice_lock until the worker installs it.
    bool go_live_backend_dirty;
#if defined(MAICORD_CAMERA_SEND)
    // The call's camera stream (camera_send.hpp), worker-owned; its producers are set under voice_lock until the worker
    // installs them.
    CameraSend camera_send;
    const CameraProducer* camera_backend;
    void* camera_backend_context;
    bool camera_backend_dirty;
#endif
    struct GatewayUserRuntime* user;
    GatewayClient* owner;
    GatewayOutboundQueue outbound;
    // Heartbeat QoS, kept across reconnects; qos_reported is the last activity state.
    GatewayQosState qos;
    GatewayQosPayload qos_reported;
    bool qos_known;
    // The heartbeat session opcode 41 announces.
    ClientHeartbeatSession time_spent;
    // clips.allow_voice_recording is false (opcode 4 flags).
    bool voice_recording_disallowed;
    // The presence the last identify carried (opcode 3 after READY repeats it when it is not plain Online).
    GatewayPresenceUpdate identify_presence;
    GatewayReconnectBackoff reconnect_backoff;
    // Consecutive READY payloads that could not be projected.
    u32 ready_failures;
    u32 allocation_bytes;
    u32 next_address; // The index in resolver.addresses of the next address to try.
    const u8* send_data;
    u64 deadline_ms;
    Clock clock;
    i64 start_counter;
    u32 send_bytes;
    u32 send_offset;
    u32 outstanding_socket_operations;
    u32 heartbeat_jitter;
    TlsHandshakeState after_tls_send;
    SendPurpose send_purpose;
    GatewayClientFailureStage failure_stage;
    GatewaySessionError session_error;
    WebSocketHandshakeError handshake_error;
    WebSocketError websocket_error;
    GatewayDecodeError gateway_decode_error;
    GatewayEventDecodeError event_decode_error;
    ZstdError compression_error;
    EtfError etf_error;
    JsonScanError json_scan_error;
    JsonReadError json_read_error;
    u32 route_error_offset;
    u32 route_detail;
    u32 subscription_revision;
    u32 sent_subscription_revision;
    u32 active_subscription_revision;
    GatewayGuildSubscription desired_members;
    u32 members_revision;
    u32 sent_members_revision;
    // Encoded-frame digests of the two desired op 37 slots: an identical request keeps its revision.
    u64 subscription_digest, members_digest;
    // What this session's op 37 frames already told the server, per guild: its features (sent once a session), its
    // member list ranges (sent again only when they change) and its followed users (members_digest, an order-free
    // digest; the server keeps them per guild), as the desktop client's subscription store keeps.
    struct SentGuildSubscription {
        u64 guild_id, ranges_digest, members_digest;
    } sent_guilds[16];
    u32 sent_guild_count;
    // The followed users the server holds (the members key), and when a set that only dropped users may go out.
    u64 sent_members_guild, members_release_ms;
    u32 sent_member_count;
    u64 sent_member_ids[kGatewayGuildSubscriptionMaximumMembers];
    u64 rate_deadline_ms;
    u64 reconnect_deadline_ms;
    // The last heartbeat acknowledgement or connection start (zero before the first); a session silent for
    // three minutes is identified afresh rather than resumed.
    u64 last_ack_ms;
    u64 self_user_id;
    GatewayStateRecovery state_recovery;
    u8 pending_pong_bytes;
    bool tls_initialized;
    bool resolver_released;
    bool stopping;
    bool failed;
    bool reconnecting;
    bool has_pending_pong;
    // Started on the default endpoint: fresh sessions go to the launch's last resume host.
    bool follows_resume_url;
    // The connection dropped without a close frame: resume against initial_endpoint until the next READY.
    bool resume_on_main_gateway;
    // A close frame is being written; the connection drops when it is, or at closing_deadline_ms.
    bool closing;
    u64 closing_deadline_ms;
    u8 pending_pong[125];
    u8 encrypted_storage[kEncryptedInputBytes];
    u8 handshake_output[kHandshakeBytes];
    u8 session_input[kSessionInputBytes];
    StableStorage structural_scratch;
    StableStorage decoded_message;
    StableStorage zstd_storage;
    StableStorage ready_record_index;
    // READY's top-level arrays are indexed here, so the message's own index (structural_scratch) stays intact.
    StableStorage ready_arrays;
    union {
        u8 plain_output[kPlainOutputBytes];
        u32 ready_object_scratch[kPlainOutputBytes / sizeof(u32)];
    };
    u8 gateway_payload[4096];
#if !defined(__ANDROID__)
    // Android sends the JSON text itself (send_control_command).
    u8 gateway_etf[kEtfCommandBytes];
#endif
    u8 record_output[kRecordOutputBytes];
    // The arrays one message dispatch decodes into (~36 KB, committed when the first message arrives).
    GatewayMessageDecodeScratch message_scratch;
};

template <u32 Capacity> struct GatewayUserTextStorage {
    char data[Capacity];
    u32 bytes;
};

struct GatewayUserRuntime {
    ZstdStreamDecoder zstd;
    // READY's QoS data, re-encoded for later identifies' qos_token.
    u8 qos_derived[kGatewayQosDerivedMaximumBytes];
    u32 qos_derived_bytes;
    bool has_qos_derived;
    AccountProfileMetadata metadata;
    u64 since_ms;
    GatewayUserTextStorage<kGatewayUserMaximumOperatingSystemBytes> operating_system;
    GatewayUserTextStorage<kGatewayUserMaximumBrowserBytes> browser;
    GatewayUserTextStorage<kGatewayUserMaximumReleaseChannelBytes> release_channel;
    GatewayUserTextStorage<kGatewayUserMaximumVersionBytes> client_version;
    GatewayUserTextStorage<kGatewayUserMaximumVersionBytes> os_version;
    GatewayUserTextStorage<kGatewayUserMaximumArchitectureBytes> os_arch;
    GatewayUserTextStorage<kGatewayUserMaximumArchitectureBytes> app_arch;
    GatewayUserTextStorage<kGatewayUserMaximumLocaleBytes> system_locale;
    GatewayUserTextStorage<kGatewayUserLaunchIdBytes> client_launch_id;
    GatewayUserTextStorage<kGatewayUserMaximumUserAgentBytes> browser_user_agent;
    GatewayUserTextStorage<kGatewayUserMaximumVersionBytes> browser_version;
    GatewayUserTextStorage<kGatewayUserMaximumVersionBytes> os_sdk_version;
    GatewayUserTextStorage<kGatewayUserLaunchIdBytes> launch_signature;
#if defined(_WIN32)
    GatewayUserTextStorage<kGatewayUserMaximumVersionBytes> os_build_revision;
#elif defined(__ANDROID__)
    // The Android client's device properties (the three texts at the end of GatewayUserProperties).
    GatewayUserTextStorage<kGatewayUserMaximumDeviceBytes> device;
    GatewayUserTextStorage<kGatewayUserMaximumDeviceBytes> device_model_name;
    GatewayUserTextStorage<kGatewayUserLaunchIdBytes> device_vendor_id;
#else
    // The Linux desktop client's host properties (GatewayUserProperties::linux_desktop and the four texts after it): an
    // identify without them is the Windows object, which needs an os_sdk_version the Linux client has none of.
    bool linux_desktop;
    GatewayUserTextStorage<kGatewayUserMaximumHostBytes> window_manager;
    GatewayUserTextStorage<kGatewayUserMaximumHostBytes> distro;
    GatewayUserTextStorage<kGatewayUserMaximumRuntimeBytes> runtime_environment;
    GatewayUserTextStorage<kGatewayUserMaximumRuntimeBytes> display_server;
#endif
#if defined(__ANDROID__)
    u64 client_build_number;
#else
    u32 client_build_number;
#endif
    u32 native_build_number;
    ClientSessionMetadata* session_metadata;
    GatewayUserStatus status;
    bool has_since;
    bool afk;
};

inline constexpr u32 kGatewayUserRuntimeOffset =
    (static_cast<u32>(sizeof(GatewayClientRuntime)) + static_cast<u32>(alignof(GatewayUserRuntime)) - 1) &
    ~(static_cast<u32>(alignof(GatewayUserRuntime)) - 1);
inline constexpr u32 kGatewayUserClientRuntimeBytes =
    kGatewayUserRuntimeOffset + static_cast<u32>(sizeof(GatewayUserRuntime));

Slice<u32> main_index_view(GatewayClientRuntime* runtime) noexcept;
Slice<u8> decoded_message_view(GatewayClientRuntime* runtime) noexcept;
bool grow_decoded_message(void* context, u32 required, Slice<u8>* backed) noexcept;
bool grow_main_index(void* context, u32 required, Slice<u32>* backed) noexcept;
Slice<u8> zstd_storage_view(GatewayClientRuntime* runtime) noexcept;
bool grow_zstd_storage(void* context, u32 required, Slice<u8>* backed) noexcept;
bool grow_compressed_message(void* context, u32 required, Slice<u8>* backed) noexcept;
Slice<u32> ready_record_index_view(GatewayClientRuntime* runtime) noexcept;
Slice<u32> ready_arrays_view(GatewayClientRuntime* runtime) noexcept;
bool grow_ready_record_index(void* context, u32 required, Slice<u32>* backed) noexcept;
void trim_message_banks(GatewayClientRuntime* runtime) noexcept;
void release_runtime_allocation(GatewayClient* client) noexcept;
GatewayClientRuntime* user_runtime(const GatewayClient* client) noexcept;
GatewayClientRuntime* live_user_runtime(GatewayClient* client) noexcept;
ClientSessionMetadata* session_metadata(const GatewayClientRuntime* runtime) noexcept;
void drive_client_activity(GatewayClientRuntime* runtime, u64 now_ms) noexcept;
void client_session_ready(GatewayClientRuntime* runtime) noexcept;
bool wake_worker(GatewayClient* client, NetworkSignal* signal) noexcept;
void post_subscription_change(GatewayClient* client, GatewayClientRuntime* runtime) noexcept;
GatewayClientResult invalid_input_result() noexcept;

bool take_fast_connect(char (&launch_id)[kGatewayUserLaunchIdBytes + 1]) noexcept;
#if defined(MAICORD_ACCOUNT_IMAGE)
// The first HELLO of the profile's client: the offered session (gateway_user_offer_resume), once.
bool take_offered_resume(u64 profile_id, GatewayResumeState* session, u64* self_user_id, u8* self_status) noexcept;
// The first HELLO of a client that has no session yet: takes the session offered for its profile (an account image's:
// a start, or a switch back to the account) and prepares its RESUME, as another process's (inherited_session). False
// without an offer for this profile.
bool adopt_offered_resume(GatewayClientRuntime* runtime) noexcept;
#endif
// The presence status the page's store holds: unknown before the launch's first
// session opened, then the last status sent after a READY.
GatewayUserStatus launch_presence_status() noexcept;
void note_launch_presence(GatewayUserStatus status) noexcept;
void remember_gateway_url(const GatewayResumeState& resume) noexcept;
bool remembered_gateway_url(GatewayEndpoint* endpoint) noexcept;
// After READY, ahead of opcode 41: the identify's presence unless plain Online, the
// idle voice state, then the session's presence when it differs (caller is the worker).
void queue_ready_outputs(GatewayClientRuntime* runtime) noexcept;
// The presence the session settles on after READY: the saved status (Online without
// one) with the local idle state. Caller holds subscription_lock.
GatewayPresenceUpdate ready_presence(const GatewayClientRuntime* runtime) noexcept;
bool qos_active(const GatewayQosState& qos) noexcept;
GatewayUserIdentify user_identify(const GatewayUserRuntime& user, Utf8View token,
                                  char (&heartbeat_id)[kGatewayUserLaunchIdBytes]) noexcept;
void store_user_configuration(GatewayUserRuntime* user,
                              const GatewayUserClientConfiguration& configuration) noexcept;
GatewayClientPhase load_phase(const GatewayClient* client) noexcept;
void publish_phase(GatewayClient* client, GatewayClientPhase phase) noexcept;
void publish_event(GatewayClientRuntime* runtime, const GatewayClientEvent& event) noexcept;
GatewayClientEvent bare_event(GatewayClientEventKind kind, u64 now_ms) noexcept;
void publish_marker(GatewayClientRuntime* runtime, GatewayClientEventKind kind, u64 now_ms) noexcept;
void publish_reconnecting(GatewayClientRuntime* runtime, u64 now_ms, u32 delay_ms) noexcept;
void notify_consumer(GatewayClient* client, GatewayClientRuntime* runtime) noexcept;
bool publish_event_payload(GatewayClient* client, GatewayClientRuntime* runtime,
                           const GatewayClientEvent& event, const ConstSlice<u8>& payload) noexcept;
bool acquire_large_record(void* opaque, u32 bytes, Slice<char>* storage) noexcept;
void settle_large_record(GatewayClientRuntime* runtime) noexcept;
void release_large_record(GatewayClientRuntime* runtime) noexcept;

struct RelationshipStreamBinding {
    GatewayClient* client;
    GatewayClientRuntime* runtime;
};

bool publish_relationship_stream(void* opaque, const GatewayClientEvent& event,
                                 ConstSlice<u8> payload) noexcept;
Slice<char> dispatch_scratch(GatewayClientRuntime* runtime) noexcept;
Slice<u32> object_scratch(GatewayClientRuntime* runtime) noexcept;
void publish_resume(GatewayClientRuntime* runtime, const GatewayResumeState& state) noexcept;
// Makes a token the owner replaced (gateway_client_replace_credential) the session's credential.
void gateway_adopt_replacement_credential(GatewayClientRuntime* runtime) noexcept;
// Two secure copies of a token (1..kGatewayUserMaximumTokenBytes visible ASCII bytes): `worker_slot` takes one, the
// owner the other through gateway_client_take_refreshed_credential. The copies are made before either holder changes,
// so a malformed token or a failed allocation leaves both on the old one.
bool gateway_hand_over_token(GatewayClient* client, GatewayClientRuntime* runtime, SecureBuffer* worker_slot,
                             ConstSlice<u8> token) noexcept;
void publish_failure(GatewayClient* client, GatewayClientError error, u32 native_error) noexcept;
void publish_voice_snapshot(GatewayClientRuntime* runtime) noexcept;
void reset_voice(GatewayClientRuntime* runtime) noexcept;
void apply_video_wants(GatewayClient* client, GatewayClientRuntime* runtime) noexcept;
#if defined(MAICORD_CAMERA_SEND)
// The camera's producers and Select Protocol's encode offer, before each voice drive.
void apply_camera(GatewayClient* client, GatewayClientRuntime* runtime) noexcept;
#endif
// Worker: copies a changed user volume table into the playback.
void apply_user_audio(GatewayClientRuntime* runtime) noexcept;
void apply_go_live(GatewayClient* client, GatewayClientRuntime* runtime, u64 now_ms) noexcept;

struct ReadyProjectionBinding {
    GatewayClient* client;
    GatewayClientRuntime* runtime;
    AccountRequirement required_action;
};

bool ready_projection_work(void* opaque) noexcept;
bool publish_ready_projection(void* opaque, const GatewayClientEvent& event,
                              ConstSlice<u8> payload) noexcept;
u32 next_worker_wait(const GatewayClient* client, const GatewayClientRuntime* runtime,
                     u64 now_ms) noexcept;
void release_resolver(GatewayClientRuntime* runtime) noexcept;
void clear_resume(GatewayClientRuntime* runtime) noexcept;
void clear_user_transport(GatewayClientRuntime* runtime) noexcept;

struct SelfSettingsJson {
    JsonIndexedDocument document;
    JsonValue encoded;
    u64 type;
    u8 seen;
    bool partial, typed_settings;
};

bool self_settings_json(Utf8View source, SelfSettingsJson* parsed) noexcept;
bool self_settings_observe_locked(GatewayClientRuntime* runtime, JsonValue value, bool partial) noexcept;
bool self_settings_apply_locked(GatewayClientRuntime* runtime, ConstSlice<u8> group,
                                const SelfStatusSettingsProjection& projection) noexcept;
// USER_SETTINGS_PROTO_UPDATE, parsed once by self_settings_json for both.
bool self_settings_dispatch(GatewayClientRuntime* runtime, const SelfSettingsJson& parsed) noexcept;
void settings_stores_dispatch(GatewayClient* client, GatewayClientRuntime* runtime, const SelfSettingsJson& parsed,
                              const GatewayEnvelope& envelope, u64 now_ms) noexcept;
bool begin_resolution(GatewayClient* client, GatewayClientRuntime* runtime, NetworkLoop* loop,
                      u64 now_ms) noexcept;
// close_code: kCloseWithoutFrame, kCloseWithoutCode or the close frame's code (see close_transport).
bool schedule_reconnect(GatewayClient* client, GatewayClientRuntime* runtime, GatewayLifecycleAction action,
                        u64 now_ms, u32 delay_ms, u32 close_code) noexcept;
void begin_shutdown(GatewayClient* client, GatewayClientRuntime* runtime) noexcept;
#if defined(MAICORD_ACCOUNT_IMAGE)
// The close of a stop: no frame for a failed connection, 4000 for an account switch's (gateway_client_park: the
// session stays resumable), else the page's sign-out, an empty close frame (which ends the session).
inline u32 shutdown_close_code(GatewayClientRuntime* runtime) noexcept {
    return runtime->failed ? kCloseWithoutFrame : ReadAcquire(&runtime->park) ? kCloseReconnect : kCloseWithoutCode;
}
#endif
void finish_close(GatewayClientRuntime* runtime) noexcept;
// The per-session output state a new identify or resume restates.
void reset_session_outputs(GatewayClientRuntime* runtime) noexcept;
bool shutdown_drained(GatewayClientRuntime* runtime) noexcept;
NetworkWorkerStep fail_and_drain(GatewayClient* client, GatewayClientRuntime* runtime,
                                 GatewayClientError error, u32 native_error) noexcept;
NetworkWorkerStep reconnect_or_fail(GatewayClient* client, GatewayClientRuntime* runtime,
                                    GatewayClientError error, u32 native_error, u64 now_ms) noexcept;
bool start_receive(GatewayClientRuntime* runtime) noexcept;
bool ensure_receive(GatewayClientRuntime* runtime) noexcept;
bool continue_send(GatewayClientRuntime* runtime) noexcept;
bool start_connect_candidate(NetworkLoop* loop, GatewayClientRuntime* runtime) noexcept;
bool begin_websocket_opening(GatewayClientRuntime* runtime) noexcept;
bool drive_tls_handshake(GatewayClientRuntime* runtime) noexcept;
bool queue_pong(GatewayClientRuntime* runtime, ConstSlice<u8> payload) noexcept;
bool send_pending_pong(GatewayClientRuntime* runtime) noexcept;

enum class OutboundDrive : u8 { idle, sending, rate_limited, failed };

OutboundDrive send_control_command(GatewayClientRuntime* runtime, GatewayCommandWriteResult command,
                                   SendPurpose purpose) noexcept;
OutboundDrive drive_gateway_outbound(GatewayClient* client, GatewayClientRuntime* runtime,
                                     u64 now_ms) noexcept;
OutboundDrive drive_application_output(GatewayClient* client, GatewayClientRuntime* runtime,
                                       u64 now_ms) noexcept;
OutboundDrive send_ready_output(GatewayClientRuntime* runtime, GatewayLifecycleAction action, u64 now_ms) noexcept;

enum class PlaintextDrive : u8 { receive, sending, reconnecting, failed };

PlaintextDrive fail_plaintext(GatewayClientRuntime* runtime, GatewayClientFailureStage stage) noexcept;
PlaintextDrive fail_session_event(GatewayClientRuntime* runtime,
                                  const GatewaySessionEvent& event) noexcept;

struct PrivateChannelPublish {
    GatewayClient* client;
    GatewayClientRuntime* runtime;
    u64 sequence;
    u64 now_ms;
    GatewayClientDispatchRouteResult route;
    bool publish_failed;
};

// READY_SUPPLEMENTAL's lazy private channels, read through `document` (which holds them), each routed as
// CHANNEL_CREATE and published; the first one that cannot be routed or published stops the rest.
PrivateChannelPublish publish_private_channels(GatewayClient* client, GatewayClientRuntime* runtime,
                                               const JsonIndexedDocument& document, JsonValue channels,
                                               u64 sequence, u64 now_ms) noexcept;
PlaintextDrive drive_queued_actions(GatewayClient* client, GatewayClientRuntime* runtime,
                                    u64 now_ms) noexcept;
PlaintextDrive resume_reconnect(GatewayClient* client, GatewayClientRuntime* runtime, u64 now_ms) noexcept;
void checkpoint_resume_sequence(GatewayClientRuntime* runtime) noexcept;

template <class Target>
void note_route_error(Target* target, const GatewayClientDispatchRouteResult& route) noexcept {
    target->event_decode_error = route.event_error;
    target->json_scan_error = route.scan_error;
    target->json_read_error = route.read_error;
    target->route_error_offset = route.error_offset;
    target->route_detail = route.detail;
}

// Registers the READY document as the scan source until the projection returns.
struct ReadyScanSource {
    void set(const JsonIndexedDocument& document) noexcept {
        json_scan_source_set(document.input, document.structurals);
    }
    ~ReadyScanSource() { json_scan_source_clear(); }
};

GatewayClientResult start_client(GatewayClient* client, SecureBuffer* credential,
                                 const AccountProfileMetadata* user_metadata,
                                 const GatewayUserClientConfiguration* user_configuration,
                                 const GatewayEndpoint* gateway_endpoint) noexcept;

}
}
