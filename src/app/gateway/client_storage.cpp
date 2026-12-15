#include "client_internal.hpp"
#include "maicord/core/scratch_pages.hpp"
#include "maicord/core/ascii.hpp"
#include "maicord/app/gateway/guild_folders.hpp"
#include "maicord/app/gateway/user_settings.hpp"
#include "maicord/app/account/user_client_configuration.hpp"
#include "maicord/protocol/http/client_user_agent.hpp"
#include "maicord/protocol/user/settings_proto.hpp"
#include "../../protocol/encoding/json_field_lists.hpp"

namespace maicord {
namespace client_detail {

Slice<u32> main_index_view(GatewayClientRuntime* runtime) noexcept {
    return {stable_storage_data<u32>(runtime->structural_scratch), runtime->structural_scratch.capacity};
}
Slice<u8> decoded_message_view(GatewayClientRuntime* runtime) noexcept {
    return {stable_storage_data<u8>(runtime->decoded_message), runtime->decoded_message.capacity};
}

// Index and message storage grows only before shutdown, the READY deadline and owner cancellation.
static bool growth_allowed(const GatewayClientRuntime* runtime) noexcept {
    return !runtime->stopping &&
           !(runtime->mailbox_deadline_ms && clock_monotonic_milliseconds() >= runtime->mailbox_deadline_ms) &&
           !read_acquire(&runtime->events.cancelled);
}

bool grow_decoded_message(void* context, u32 required, Slice<u8>* backed) noexcept {
    auto* runtime = static_cast<GatewayClientRuntime*>(context);
    if (!growth_allowed(runtime) || !stable_storage_grow(&runtime->decoded_message, required)) return false;
    *backed = decoded_message_view(runtime);
    return true;
}

bool grow_main_index(void* context, u32 required, Slice<u32>* backed) noexcept {
    auto* runtime = static_cast<GatewayClientRuntime*>(context);
    if (!growth_allowed(runtime) || !stable_storage_grow(&runtime->structural_scratch, required))
        return false;
    *backed = main_index_view(runtime);
    return true;
}

Slice<u8> zstd_storage_view(GatewayClientRuntime* runtime) noexcept {
    return {stable_storage_data<u8>(runtime->zstd_storage), runtime->zstd_storage.capacity};
}
bool grow_zstd_storage(void* context, u32 required, Slice<u8>* backed) noexcept {
    auto* runtime = static_cast<GatewayClientRuntime*>(context);
    if (!growth_allowed(runtime) || !stable_storage_grow(&runtime->zstd_storage, required)) return false;
    *backed = zstd_storage_view(runtime);
    return true;
}

bool grow_compressed_message(void* context, u32 required, Slice<u8>* backed) noexcept {
    auto* runtime = static_cast<GatewayClientRuntime*>(context);
    if (!required) {
        reserved_bytes_decommit(&runtime->compressed_spill);
        return true;
    }
    if (runtime->stopping || !reserved_bytes_commit(&runtime->compressed_spill, required)) return false;
    *backed = {runtime->compressed_spill.base, runtime->compressed_spill.committed};
    return true;
}

Slice<u32> ready_record_index_view(GatewayClientRuntime* runtime) noexcept {
    return {stable_storage_data<u32>(runtime->ready_record_index), runtime->ready_record_index.capacity};
}
Slice<u32> ready_arrays_view(GatewayClientRuntime* runtime) noexcept {
    return {stable_storage_data<u32>(runtime->ready_arrays), runtime->ready_arrays.capacity};
}
bool grow_ready_record_index(void* context, u32 required, Slice<u32>* backed) noexcept {
    auto* runtime = static_cast<GatewayClientRuntime*>(context);
    if (!growth_allowed(runtime) || !stable_storage_grow(&runtime->ready_record_index, required))
        return false;
    *backed = ready_record_index_view(runtime);
    return true;
}

// Decoded bytes and indexes never outlive their event. After a payload such
// as READY grows them past 1 MiB, the pages are returned before the next one.
static constexpr u32 kRetainedDecodedMessageBytes = 256 * 1024;
static constexpr u32 kRetainedStructuralCount = kRetainedDecodedMessageBytes / sizeof(u32);

void trim_message_banks(GatewayClientRuntime* runtime) noexcept {
    if (runtime->decoded_message.capacity > 4 * kRetainedDecodedMessageBytes &&
        runtime->session.message_storage.data == stable_storage_data<u8>(runtime->decoded_message) &&
        stable_storage_shrink(&runtime->decoded_message, kRetainedDecodedMessageBytes))
        runtime->session.message_storage = decoded_message_view(runtime);
    if (runtime->structural_scratch.capacity > 4 * kRetainedStructuralCount &&
        runtime->session.structural_scratch.data == stable_storage_data<u32>(runtime->structural_scratch) &&
        stable_storage_shrink(&runtime->structural_scratch, kRetainedStructuralCount))
        runtime->session.structural_scratch = main_index_view(runtime);
    if (runtime->ready_record_index.capacity > kInitialStructuralCount)
        stable_storage_shrink(&runtime->ready_record_index, kInitialStructuralCount);
    if (runtime->ready_arrays.capacity > kInitialStructuralCount)
        stable_storage_shrink(&runtime->ready_arrays, kInitialStructuralCount);
    // The window moves to the front; the pages past it and the next message's room are returned.
    if (runtime->user && runtime->session.zstd_stream == &runtime->user->zstd &&
        runtime->zstd_storage.capacity > 4 * kZstdInitialStorageBytes) {
        const u32 keep = zstd_stream_compact(&runtime->user->zstd);
        const u32 target = maximum(kZstdInitialStorageBytes, keep + kZstdMessageSlackBytes);
        if (stable_storage_shrink(&runtime->zstd_storage, target))
            zstd_stream_set_storage(&runtime->user->zstd, zstd_storage_view(runtime));
    }
}

static void wipe_storage(const StableStorage& storage) noexcept {
    if (storage.arena.base) SecureZeroMemory(storage.arena.base, storage.arena.committed);
}

static void release_wiped_storage(StableStorage* storage) noexcept {
    wipe_storage(*storage);
    stable_storage_release(storage);
}

void release_runtime_allocation(GatewayClient* client) noexcept {
    auto* runtime = static_cast<GatewayClientRuntime*>(client->runtime);
    const u32 bytes = runtime->allocation_bytes;
    release_wiped_storage(&runtime->structural_scratch);
    reserved_bytes_release(&runtime->large_record);
    reserved_bytes_release(&runtime->compressed_spill);
    release_wiped_storage(&runtime->decoded_message);
    release_wiped_storage(&runtime->zstd_storage);
    release_wiped_storage(&runtime->ready_record_index);
    release_wiped_storage(&runtime->ready_arrays);
    if (runtime->self_status_group) {
        SecureZeroMemory(runtime->self_status_group, kSelfStatusSettingsMaximumGroupBytes);
        pages_release(runtime->self_status_group);
        runtime->self_status_group = nullptr;
    }
    secure_buffer_release(&runtime->refreshed_credential);
    secure_buffer_release(&runtime->replacement_credential);
    SecureZeroMemory(runtime, bytes);
    pages_release(runtime);
}

void gateway_adopt_replacement_credential(GatewayClientRuntime* runtime) noexcept {
    AcquireSRWLockExclusive(&runtime->resume_lock);
    if (runtime->replacement_credential.data) {
        secure_buffer_release(&runtime->credential);
        secure_buffer_transfer(&runtime->credential, &runtime->replacement_credential);
    }
    ReleaseSRWLockExclusive(&runtime->resume_lock);
}

bool gateway_hand_over_token(GatewayClient* client, GatewayClientRuntime* runtime, SecureBuffer* worker_slot,
                             ConstSlice<u8> token) noexcept {
    if (!ascii_graphic_string(token, kGatewayUserMaximumTokenBytes, true)) return false;
    SecureBuffer worker{}, owner{};
    if (!secure_buffer_initialize(&worker, token.count).ok() || !secure_buffer_assign(&worker, token).ok() ||
        !secure_buffer_initialize(&owner, token.count).ok() || !secure_buffer_assign(&owner, token).ok()) {
        secure_buffer_release(&worker);
        secure_buffer_release(&owner);
        return false;
    }
    AcquireSRWLockExclusive(&runtime->resume_lock);
    secure_buffer_release(worker_slot);
    secure_buffer_transfer(worker_slot, &worker);
    secure_buffer_release(&runtime->refreshed_credential);
    secure_buffer_transfer(&runtime->refreshed_credential, &owner);
    ReleaseSRWLockExclusive(&runtime->resume_lock);
    if (client->notification_event) event_set(client->notification_event);
    return true;
}

static bool is_user(const GatewayClientRuntime* runtime) noexcept { return runtime && runtime->user; }

GatewayClientRuntime* user_runtime(const GatewayClient* client) noexcept {
    auto* runtime =
        client && client->runtime ? static_cast<GatewayClientRuntime*>(client->runtime) : nullptr;
    return is_user(runtime) ? runtime : nullptr;
}

// The runtime of a started user client whose worker is neither stopping nor failed.
GatewayClientRuntime* live_user_runtime(GatewayClient* client) noexcept {
    if (!client || !client->runtime || !client->worker.thread) return nullptr;
    auto* runtime = static_cast<GatewayClientRuntime*>(client->runtime);
    return !runtime->stopping && !runtime->failed ? runtime : nullptr;
}

ClientSessionMetadata* session_metadata(const GatewayClientRuntime* runtime) noexcept {
    return is_user(runtime) ? runtime->user->session_metadata : nullptr;
}

// The desktop client is active while focused (foregrounded) or connected to
// a call (rtc_connected).
static u8 activity_reasons(const GatewayClientRuntime* runtime) noexcept {
    const VoiceConnection& voice = runtime->voice_connection;
    const bool rtc =
        voice.socket.phase == VoiceSocketPhase::open && voice.udp.phase == VoiceUdpPhase::ready;
    return static_cast<u8>(
        (client_session_metadata_focused(session_metadata(runtime)) ? gateway_qos_foregrounded : 0) |
        (rtc ? gateway_qos_rtc_connected : 0));
}

static bool client_active(const GatewayClientRuntime* runtime) noexcept {
    return activity_reasons(runtime) != 0;
}

static bool session_established(const GatewayClientRuntime* runtime) noexcept {
    const GatewayLifecycle& lifecycle = runtime->session.lifecycle;
    return lifecycle.phase == GatewayLifecyclePhase::ready ||
           (lifecycle.phase == GatewayLifecyclePhase::awaiting_session && lifecycle.attempting_resume);
}

// A heartbeat outside the interval, as the desktop client sends one.
static void queue_heartbeat_now(GatewayClientRuntime* runtime) noexcept {
    if (gateway_outbound_enqueue(&runtime->outbound, GatewayLifecycleAction::send_heartbeat))
        gateway_qos_send_now(&runtime->qos);
}

// Opcode 41 and a heartbeat, in an identified session.
static void queue_time_spent_session(GatewayClientRuntime* runtime,
                                     const ClientHeartbeatSession& session) noexcept {
    if (!session.valid || runtime->session.lifecycle.phase != GatewayLifecyclePhase::ready) return;
    runtime->time_spent = session;
    if (gateway_outbound_enqueue(&runtime->outbound, GatewayLifecycleAction::send_time_spent_session))
        queue_heartbeat_now(runtime);
}

// While active, the heartbeat session is used every kClientHeartbeatIntervalMs,
// starting when the client first becomes active.
static u64 client_activity_deadline(const GatewayClientRuntime* runtime, u64 now_ms) noexcept {
    ClientSessionMetadata* metadata = session_metadata(runtime);
    if (!metadata || runtime->stopping || !client_active(runtime)) return 0;
    const u64 due = client_session_metadata_refresh_due(metadata);
    return due > now_ms ? due : now_ms;
}

// Reports activity changes to the heartbeat QoS (becoming active sends a
// heartbeat at once), and uses the heartbeat session while active; a new
// session is announced with opcode 41.
void drive_client_activity(GatewayClientRuntime* runtime, u64 now_ms) noexcept {
    ClientSessionMetadata* metadata = session_metadata(runtime);
    if (!metadata || runtime->stopping) return;
    const GatewayQosPayload reported = gateway_qos_payload(activity_reasons(runtime));
    if (!runtime->qos_known || !(reported == runtime->qos_reported)) {
        runtime->qos_known = true;
        runtime->qos_reported = reported;
        if (gateway_qos_update(&runtime->qos, reported, session_established(runtime)) &&
            !gateway_outbound_enqueue(&runtime->outbound, GatewayLifecycleAction::send_heartbeat))
            runtime->qos.has_immediate = false;
    }
    const u64 due = client_activity_deadline(runtime, now_ms);
    if (!due || now_ms < due) return;
    client_session_metadata_refreshed(metadata, now_ms);
    ClientHeartbeatSession session{};
    if (client_session_metadata_use_session(metadata, true, clock_unix_milliseconds(), &session))
        queue_time_spent_session(runtime, session);
}

// READY uses the heartbeat session too, starting one only when active, and
// announces it with opcode 41.
void client_session_ready(GatewayClientRuntime* runtime) noexcept {
    if (ClientSessionMetadata* metadata = session_metadata(runtime)) {
        ClientHeartbeatSession session{};
        client_session_metadata_use_session(metadata, client_active(runtime), clock_unix_milliseconds(),
                                            &session);
        queue_time_spent_session(runtime, session);
    }
}

// True once the worker is certain to wake for `signal`: it was already pending or the post took. The caller's lock
// orders its request before the first load, the post's compare-exchange before the second.
bool wake_worker(GatewayClient* client, NetworkSignal* signal) noexcept {
    return read_acquire(&signal->pending) != 0 || network_signal_post(&client->worker.loop, signal, 1).ok() ||
           read_acquire(&signal->pending) != 0;
}

void post_subscription_change(GatewayClient* client, GatewayClientRuntime* runtime) noexcept {
    network_signal_post(&client->worker.loop, &runtime->subscription_signal, 1);
    if (client->notification_event) event_set(client->notification_event);
}

GatewayClientResult invalid_input_result() noexcept {
    GatewayClientResult value{};
    value.error = GatewayClientError::invalid_input;
    return value;
}

}
// A launch that starts with a stored token fast-connects once, with the page's own
// launch ID; an interactive sign-in spends it first, as the page only fast-connects
// when it loads with a token.
static volatile LONG fast_connect_taken;
// The page's presence store: unknown until its first session opens, then the
// status it last committed, which survives a sign-out. Status + 1; zero is unknown.
static volatile LONG launch_presence;
// The page's socket connects every later session, a sign-out and the next
// sign-in included, to the last READY's resume_gateway_url.
static SRWLOCK remembered_url_lock;
static char remembered_url[kGatewayResumeUrlCapacity];
static u32 remembered_url_bytes;
#if defined(MAICORD_ACCOUNT_IMAGE)
// The session an account image equals, until the first HELLO of its profile takes it (or the image's apply withdraws
// it); offered_profile is zero for none.
static SRWLOCK offered_lock;
static GatewayResumeState offered_session;
static u64 offered_profile, offered_self;
static u8 offered_status;
static bool offer_taken;
#endif

void gateway_user_launch_signed_in() noexcept { write_release(&fast_connect_taken, 1); }

#if defined(MAICORD_ACCOUNT_IMAGE)
void gateway_user_offer_resume(u64 profile_id, u64 self_user_id, const GatewayResumeState& session,
                               u8 self_status) noexcept {
    AcquireSRWLockExclusive(&offered_lock);
    offered_session = session;
    offered_profile = gateway_resume_validate(session) ? profile_id : 0;
    offered_self = self_user_id;
    offered_status = self_status;
    offer_taken = false;
    ReleaseSRWLockExclusive(&offered_lock);
}

bool gateway_user_withdraw_resume() noexcept {
    AcquireSRWLockExclusive(&offered_lock);
    const bool taken = offer_taken;
    gateway_resume_clear(&offered_session);
    offered_profile = offered_self = 0;
    offered_status = 0;
    offer_taken = false;
    ReleaseSRWLockExclusive(&offered_lock);
    return taken;
}
#endif

namespace client_detail {

bool take_fast_connect(char (&launch_id)[kGatewayUserLaunchIdBytes + 1]) noexcept {
    return InterlockedCompareExchange(&fast_connect_taken, 1, 0) == 0 && user_client_random_uuid(launch_id);
}

#if defined(MAICORD_ACCOUNT_IMAGE)
bool take_offered_resume(u64 profile_id, GatewayResumeState* session, u64* self_user_id, u8* self_status) noexcept {
    AcquireSRWLockExclusive(&offered_lock);
    const bool offered = profile_id && offered_profile == profile_id;
    if (offered) {
        *session = offered_session;
        *self_user_id = offered_self;
        *self_status = offered_status;
        gateway_resume_clear(&offered_session);
        offered_profile = 0;
        offer_taken = true;
    }
    ReleaseSRWLockExclusive(&offered_lock);
    return offered;
}

bool adopt_offered_resume(GatewayClientRuntime* runtime) noexcept {
    GatewayResumeState offered;
    u64 offered_self = 0;
    u8 offered_status = 0;
    if (runtime->resume.valid || !runtime->user ||
        !take_offered_resume(runtime->user->metadata.profile_id, &offered, &offered_self, &offered_status))
        return false;
    AcquireSRWLockExclusive(&runtime->resume_lock);
    runtime->resume = offered;
    runtime->resume_user_id = offered_self;
    ReleaseSRWLockExclusive(&runtime->resume_lock);
    runtime->resume_sequence = static_cast<LONG64>(offered.sequence);
    // No READY names the user either: the session's own user is the one its voice, its stream and the dispatches that
    // name the user (mentions, own messages) need, and the next saved session keeps it.
    runtime->self_user_id = offered_self;
    GatewayLifecycle& lifecycle = runtime->session.lifecycle;
    lifecycle.last_sequence = offered.sequence;
    lifecycle.has_sequence = lifecycle.resume_available = lifecycle.attempting_resume = true;
    gateway_resume_clear(&offered);
    // Another process's session: its member list ranges are still the server's (withdraw_inherited_channels).
    runtime->inherited_session = true;
    runtime->withdrawn_guild_count = 0;
    // No READY brings the account's settings: the status the session holds names it until one does.
    if (offered_status) {
        AcquireSRWLockExclusive(&runtime->subscription_lock);
        gateway_self_status_resume(&runtime->self_status, offered_self,
                                   static_cast<GatewayUserStatus>(offered_status - 1));
        ReleaseSRWLockExclusive(&runtime->subscription_lock);
    }
    return true;
}
#endif

GatewayUserStatus launch_presence_status() noexcept {
    const LONG status = ReadAcquire(&launch_presence);
    return status ? static_cast<GatewayUserStatus>(status - 1) : GatewayUserStatus::unknown;
}

void note_launch_presence(GatewayUserStatus status) noexcept {
    write_release(&launch_presence, static_cast<LONG>(status) + 1);
}

void remember_gateway_url(const GatewayResumeState& resume) noexcept {
    if (!resume.valid || !resume.resume_url_bytes || resume.resume_url_bytes > kGatewayResumeUrlCapacity)
        return;
    AcquireSRWLockExclusive(&remembered_url_lock);
    copy_bytes(remembered_url, resume.resume_url, resume.resume_url_bytes);
    remembered_url_bytes = resume.resume_url_bytes;
    ReleaseSRWLockExclusive(&remembered_url_lock);
}

bool remembered_gateway_url(GatewayEndpoint* endpoint) noexcept {
    AcquireSRWLockShared(&remembered_url_lock);
    const bool parsed = remembered_url_bytes &&
                        gateway_endpoint_parse_with_policy(Utf8View{remembered_url, remembered_url_bytes},
                                                           GatewayEndpointPolicy::user_v9_etf_zstd_stream,
                                                           endpoint) == GatewayEndpointError::none;
    ReleaseSRWLockShared(&remembered_url_lock);
    return parsed;
}

// The heartbeat QoS activity identify reports (the upcoming state, else the current one).
bool qos_active(const GatewayQosState& qos) noexcept {
    return qos.has_upcoming ? qos.upcoming.active : qos.has_current && qos.current.active;
}

}
namespace {

// The user text fields in GatewayUserProperties order (its first twelve views, then launch_signature) and where
// each lives in GatewayUserRuntime.
struct UserTextSlot {
    u16 data, bytes;
};
#define MAICORD_USER_TEXT_SLOT(field)                                                       \
    {narrow_constant<u16, __builtin_offsetof(GatewayUserRuntime, field.data)>(),             \
     narrow_constant<u16, __builtin_offsetof(GatewayUserRuntime, field.bytes)>()}
constexpr UserTextSlot kUserTextSlots[]{
    MAICORD_USER_TEXT_SLOT(operating_system), MAICORD_USER_TEXT_SLOT(browser),
    MAICORD_USER_TEXT_SLOT(release_channel),  MAICORD_USER_TEXT_SLOT(client_version),
    MAICORD_USER_TEXT_SLOT(os_version),       MAICORD_USER_TEXT_SLOT(os_arch),
    MAICORD_USER_TEXT_SLOT(app_arch),         MAICORD_USER_TEXT_SLOT(system_locale),
    MAICORD_USER_TEXT_SLOT(client_launch_id), MAICORD_USER_TEXT_SLOT(browser_user_agent),
    MAICORD_USER_TEXT_SLOT(browser_version),  MAICORD_USER_TEXT_SLOT(os_sdk_version),
    MAICORD_USER_TEXT_SLOT(launch_signature)};
#undef MAICORD_USER_TEXT_SLOT
inline constexpr u32 kUserTextViews = 12;
static_assert(__builtin_offsetof(GatewayUserProperties, operating_system) == 0 &&
              __builtin_offsetof(GatewayUserProperties, os_sdk_version) == (kUserTextViews - 1) * sizeof(Utf8View));

Utf8View load_user_text(const GatewayUserRuntime& user, const UserTextSlot& slot) noexcept {
    const auto* storage = reinterpret_cast<const u8*>(&user);
    return {reinterpret_cast<const char*>(storage + slot.data), *reinterpret_cast<const u32*>(storage + slot.bytes)};
}

void store_user_text(GatewayUserRuntime* user, const UserTextSlot& slot, const Utf8View& text) noexcept {
    auto* storage = reinterpret_cast<u8*>(user);
    copy_bytes(storage + slot.data, text.data, text.bytes);
    *reinterpret_cast<u32*>(storage + slot.bytes) = text.bytes;
}

template <u32 Capacity> void store_host_text(GatewayUserTextStorage<Capacity>* storage, const Utf8View& text) noexcept {
    storage->bytes = text.bytes < Capacity ? text.bytes : Capacity;
    copy_bytes(storage->data, text.data, storage->bytes);
}

}
namespace client_detail {

// heartbeat_id backs the request-time heartbeat session the live metadata reports.
GatewayUserIdentify user_identify(const GatewayUserRuntime& user, Utf8View token,
                                  char (&heartbeat_id)[kGatewayUserLaunchIdBytes]) noexcept {
    GatewayUserIdentify identify{token, {}, user.since_ms, user.status, user.has_since, user.afk};
    auto& properties = identify.properties;
    auto* views = reinterpret_cast<Utf8View*>(&properties);
    for (u32 i = 0; i != kUserTextViews; ++i) views[i] = load_user_text(user, kUserTextSlots[i]);
    properties.launch_signature = load_user_text(user, kUserTextSlots[kUserTextViews]);
    properties.client_build_number = user.client_build_number;
    properties.native_build_number = user.native_build_number;
#if defined(_WIN32)
    properties.os_build_revision = {user.os_build_revision.data, user.os_build_revision.bytes};
#elif defined(__ANDROID__)
    properties.device = {user.device.data, user.device.bytes};
    properties.device_model_name = {user.device_model_name.data, user.device_model_name.bytes};
    properties.device_vendor_id = {user.device_vendor_id.data, user.device_vendor_id.bytes};
#else
    properties.linux_desktop = user.linux_desktop;
    properties.window_manager = {user.window_manager.data, user.window_manager.bytes};
    properties.distro = {user.distro.data, user.distro.bytes};
    properties.runtime_environment = {user.runtime_environment.data, user.runtime_environment.bytes};
    properties.display_server = {user.display_server.data, user.display_server.bytes};
#endif
    if (user.session_metadata) {
        const GatewayUserProperties live =
            client_session_metadata_properties(user.session_metadata, heartbeat_id);
        identify.properties.client_heartbeat_session_id = live.client_heartbeat_session_id;
        identify.properties.client_app_state = live.client_app_state;
        identify.client_app_state = client_session_metadata_focused(user.session_metadata)
                                        ? utf8_literal(MAICORD_CLIENT_APP_STATE_FOCUSED)
                                        : utf8_literal(MAICORD_CLIENT_APP_STATE_UNFOCUSED);
    }
    return identify;
}

void store_user_configuration(GatewayUserRuntime* user,
                              const GatewayUserClientConfiguration& configuration) noexcept {
    const GatewayUserProperties& properties = configuration.properties;
    const auto* views = reinterpret_cast<const Utf8View*>(&properties);
    for (u32 i = 0; i != kUserTextViews; ++i) store_user_text(user, kUserTextSlots[i], views[i]);
    store_user_text(user, kUserTextSlots[kUserTextViews], properties.launch_signature);
    user->client_build_number = properties.client_build_number;
    user->native_build_number = properties.native_build_number;
#if defined(_WIN32)
    store_host_text(&user->os_build_revision, properties.os_build_revision);
#elif defined(__ANDROID__)
    store_host_text(&user->device, properties.device);
    store_host_text(&user->device_model_name, properties.device_model_name);
    store_host_text(&user->device_vendor_id, properties.device_vendor_id);
#else
    user->linux_desktop = properties.linux_desktop;
    store_host_text(&user->window_manager, properties.window_manager);
    store_host_text(&user->distro, properties.distro);
    store_host_text(&user->runtime_environment, properties.runtime_environment);
    store_host_text(&user->display_server, properties.display_server);
#endif
    user->session_metadata = configuration.metadata;
    user->since_ms = configuration.since_ms;
    user->status = configuration.status;
    user->has_since = configuration.has_since;
    user->afk = configuration.afk;
}

GatewayClientPhase load_phase(const GatewayClient* client) noexcept {
    return static_cast<GatewayClientPhase>(ReadAcquire(&client->phase));
}

static GatewayClientError load_error(const GatewayClient* client) noexcept {
    return static_cast<GatewayClientError>(ReadAcquire(&client->error));
}

void publish_phase(GatewayClient* client, GatewayClientPhase phase) noexcept {
    write_release(&client->phase, static_cast<LONG>(phase));
}

void publish_event(GatewayClientRuntime* runtime, const GatewayClientEvent& event) noexcept {
    if (spsc_mailbox_push(&runtime->events, event, ConstSlice<u8>{nullptr, 0}).ok())
        runtime->notify_pending = true;
}

__declspec(noinline) GatewayClientEvent bare_event(GatewayClientEventKind kind, u64 now_ms) noexcept {
    GatewayClientEvent event{};
    event.timestamp_ms = now_ms;
    event.kind = kind;
    return event;
}

void publish_marker(GatewayClientRuntime* runtime, GatewayClientEventKind kind, u64 now_ms) noexcept {
    publish_event(runtime, bare_event(kind, now_ms));
}

void notify_consumer(GatewayClient* client, GatewayClientRuntime* runtime) noexcept {
    if (runtime->notify_pending) {
        runtime->notify_pending = false;
        event_set(client->notification_event);
    }
}

bool publish_event_payload(GatewayClient* client, GatewayClientRuntime* runtime,
                           const GatewayClientEvent& event, const ConstSlice<u8>& payload) noexcept {
    const u64 deadline =
        runtime->mailbox_deadline_ms ? runtime->mailbox_deadline_ms : clock_monotonic_milliseconds() + kPhaseTimeoutMs;
    // A record routed into the large storage is handed over in place.
    if (payload.count && runtime->large_record.base && payload.data == runtime->large_record.base)
        return payload.count <= runtime->large_record.committed &&
               gateway_mailbox_publish_external(&runtime->events, runtime->mailbox_space, client->notification_event,
                                                deadline, event, payload.count, &runtime->large_record_lease,
                                                &runtime->notify_pending);
    return gateway_mailbox_publish(&runtime->events, runtime->mailbox_space, client->notification_event, deadline,
                                   event, payload, &runtime->notify_pending);
}

// Worker side: commits `bytes` of the large record storage, first waiting
// for the UI to take the previous oversized record.
bool acquire_large_record(void* opaque, u32 bytes, Slice<char>* storage) noexcept {
    auto* runtime = static_cast<GatewayClientRuntime*>(opaque);
    // Both routes pass the runtime and their own storage slot; start_client set the owner and reserved the bytes
    // (reserved_bytes_commit refuses an unreserved one).
    if (runtime->stopping) return false;
    GatewayClient* client = runtime->owner;
    const u64 deadline =
        runtime->mailbox_deadline_ms ? runtime->mailbox_deadline_ms : clock_monotonic_milliseconds() + kPhaseTimeoutMs;
    if (!gateway_mailbox_wait_lease(&runtime->events, runtime->mailbox_space, client->notification_event, deadline,
                                    &runtime->large_record_lease) ||
        !reserved_bytes_commit(&runtime->large_record, bytes))
        return false;
    *storage = {reinterpret_cast<char*>(runtime->large_record.base), runtime->large_record.committed};
    return true;
}

// Worker side: returns pages of a large record that was routed but not handed over.
void settle_large_record(GatewayClientRuntime* runtime) noexcept {
    if (!ReadAcquire(&runtime->large_record_lease) && runtime->large_record.committed)
        reserved_bytes_decommit(&runtime->large_record);
}

// Consumer side, after an external record was copied out or discarded.
void release_large_record(GatewayClientRuntime* runtime) noexcept {
    reserved_bytes_decommit(&runtime->large_record);
    WriteRelease(&runtime->large_record_lease, 0);
}

bool publish_relationship_stream(void* opaque, const GatewayClientEvent& event,
                                 ConstSlice<u8> payload) noexcept {
    const auto* binding = static_cast<const RelationshipStreamBinding*>(opaque);
    return publish_event_payload(binding->client, binding->runtime, event, payload);
}

// The second half of the handshake buffer: a dispatch is routed from the first half.
Slice<char> dispatch_scratch(GatewayClientRuntime* runtime) noexcept {
    return {reinterpret_cast<char*>(runtime->handshake_output + kMessageBytes),
            kGatewayClientDispatchPayloadCapacity};
}
Slice<u32> object_scratch(GatewayClientRuntime* runtime) noexcept {
    return {runtime->ready_object_scratch, static_cast<u32>(kPlainOutputBytes / sizeof(u32))};
}

void publish_resume(GatewayClientRuntime* runtime, const GatewayResumeState& state) noexcept {
    AcquireSRWLockExclusive(&runtime->resume_lock);
    runtime->resume = state;
    runtime->resume_sequence = static_cast<LONG64>(state.sequence);
    runtime->resume_user_id = runtime->self_user_id;
    ReleaseSRWLockExclusive(&runtime->resume_lock);
}

}

GatewayClientResult gateway_client_status(const GatewayClient* client) noexcept {
    if (!client) return invalid_input_result();
    GatewayClientResult value{};
    value.phase = load_phase(client);
    value.error = load_error(client);
    value.native_error = static_cast<u32>(ReadAcquire(&client->native_error));
    value.hello_elapsed_us = static_cast<u64>(ReadAcquire64(&client->hello_elapsed_us));
    value.close_code = static_cast<u16>(ReadAcquire(&client->close_code));
    return value;
}

namespace client_detail {

void publish_failure(GatewayClient* client, GatewayClientError error, u32 native_error) noexcept {
    if (InterlockedCompareExchange(&client->error, static_cast<LONG>(error),
                                   static_cast<LONG>(GatewayClientError::none)) ==
        static_cast<LONG>(GatewayClientError::none))
        write_release(&client->native_error, static_cast<LONG>(native_error));
    publish_phase(client, GatewayClientPhase::failed);
}

void publish_voice_snapshot(GatewayClientRuntime* runtime) noexcept {
    const auto& setup = runtime->voice.setup;
    GatewayClientVoiceSnapshot snapshot{runtime->self_user_id,
                                        setup.guild_id,
                                        setup.channel_id,
                                        setup.generation,
                                        setup.flags,
                                        setup.present_flags,
                                        setup.phase,
                                        runtime->voice.error,
                                        runtime->voice.awaiting_acknowledgement,
                                        voice_connection_socket_phase(runtime->voice_connection),
                                        runtime->voice_connection.error,
                                        runtime->voice_connection.identify_submitted,
                                        runtime->voice_connection.socket.close_code,
                                        runtime->voice_connection.udp.phase,
                                        runtime->voice_connection.udp.error};
    snapshot.transmitting = voice_send_transmitting(runtime->voice_send);
    snapshot.round_trip =
        voice_round_trip_step(static_cast<u32>(read_acquire(&runtime->voice_send.cells.round_trip)));
    snapshot.speaking_count = voice_receive_speaking(
        &runtime->voice_receive, {snapshot.speaking_users, kGatewayVoiceSpeakingUsers}, clock_monotonic_milliseconds());
    // The local user is never received; transmitting counts as speaking.
    if (const u64 self = runtime->self_user_id; self && voice_send_speaking(runtime->voice_send)) {
        u32 at = 0;
        while (at < snapshot.speaking_count && snapshot.speaking_users[at] < self) ++at;
        if ((at == snapshot.speaking_count || snapshot.speaking_users[at] != self) &&
            snapshot.speaking_count < kGatewayVoiceSpeakingUsers) {
#pragma clang loop vectorize(disable) interleave(disable)
            for (u32 k = snapshot.speaking_count; k > at; --k)
                snapshot.speaking_users[k] = snapshot.speaking_users[k - 1];
            snapshot.speaking_users[at] = self;
            ++snapshot.speaking_count;
        }
    }
    GatewayClientVoiceVideoSnapshot video{};
    video.generation = setup.generation;
    VoiceVideoUser users[kGatewayVoiceVideoUsers];
    video.count = voice_video_users(runtime->voice_connection, runtime->self_user_id, {users, kGatewayVoiceVideoUsers});
    for (u32 i = 0; i != video.count; ++i)
        video.users[i] = {users[i].user_id, users[i].ssrc, users[i].kind, users[i].quality, {}};
    const auto stream = gateway_stream_session_snapshot(runtime->stream, runtime->self_user_id);
    GoLiveSnapshot live{};
    const bool live_changed = gateway_go_live_publish(&runtime->go_live, &live);
    // Only the worker writes the four snapshots: it compares them without the lock and takes it for a change.
    if (snapshot == runtime->voice_snapshot && video == runtime->voice_video_snapshot &&
        stream == runtime->stream_snapshot && !live_changed)
        return;
    AcquireSRWLockExclusive(&runtime->voice_lock);
    copy_value(&runtime->voice_snapshot, snapshot);
    copy_value(&runtime->voice_video_snapshot, video);
    copy_value(&runtime->stream_snapshot, stream);
    copy_value(&runtime->go_live_snapshot, live);
    // The count is one for the process: a new runtime never repeats a value that a reader holds from an old one.
    static volatile LONG publications;
    write_release(&runtime->voice_revision, InterlockedIncrement(&publications));
    ReleaseSRWLockExclusive(&runtime->voice_lock);
    // The handler's notify_consumer wakes the consumer once for this and the records of the same network event.
    runtime->notify_pending = true;
}

void reset_voice(GatewayClientRuntime* runtime) noexcept {
    voice_connection_stop(&runtime->voice_connection);
    voice_receive_stop(&runtime->voice_receive);
    voice_send_stop(&runtime->voice_send);
    gateway_voice_release(&runtime->voice);
    // The stream connection is bound to this Gateway session; nothing is sent.
    gateway_stream_session_reset(&runtime->stream, GatewayStreamEnd::session);
    voice_setup_release(&runtime->stream.control.setup);
    gateway_go_live_reset(&runtime->go_live, GatewayStreamEnd::session);
    voice_setup_release(&runtime->go_live.control.setup);
    AcquireSRWLockExclusive(&runtime->voice_lock);
    runtime->voice_request_pending = false;
    runtime->stream_request_pending = false;
    runtime->go_live_command_count = 0;
    reset_value(&runtime->desired_voice);
    runtime->video_unwanted_count = 0;
    runtime->video_unwanted_dirty = false;
    runtime->stream_unwanted_owner = 0;
    runtime->stream_wants_dirty = false;
    ReleaseSRWLockExclusive(&runtime->voice_lock);
    gateway_stream_session_want_video(&runtime->stream, 0, true);
    publish_voice_snapshot(runtime);
}

// Decoder threads request keyframes; the voice drive after this wake sends them.
static void wake_voice_worker(void* context) noexcept {
    auto* client = static_cast<GatewayClient*>(context);
    auto* runtime = static_cast<GatewayClientRuntime*>(client->runtime);
    if (runtime) // A pending signal fails the post's compare-exchange: the wake it stands for is still to come.
        network_signal_post(&client->worker.loop, &runtime->voice_send_signal, 1);
}
// Decoder keyframe requests: tagged SSRCs belong to the watched stream.
static void route_keyframe(void* context, u32 ssrc) noexcept {
    auto* runtime = static_cast<GatewayClientRuntime*>(context);
    gateway_stream_session_keyframe(&runtime->voice_receive.video, &runtime->stream, ssrc);
}

#if defined(MAICORD_CAMERA_SEND)
void apply_camera(GatewayClient* client, GatewayClientRuntime* runtime) noexcept {
    auto& camera = runtime->camera_send;
    camera.wake = wake_voice_worker;
    camera.wake_context = client;
    // The UI thread sets the producers under voice_lock and then wakes the worker.
    if (static_cast<const volatile bool&>(runtime->camera_backend_dirty)) {
        AcquireSRWLockExclusive(&runtime->voice_lock);
        camera.producer = runtime->camera_backend;
        camera.producer_context = runtime->camera_backend_context;
        runtime->camera_backend_dirty = false;
        ReleaseSRWLockExclusive(&runtime->voice_lock);
        if (camera.producer) camera.producer->bind(camera.producer_context, wake_voice_worker, client);
    }
    runtime->voice_receive.camera = &camera;
    // Select Protocol offers what the camera can send, with encode true.
    runtime->voice_connection.video_encodable = camera_send_offer(camera);
}
#endif

void apply_video_wants(GatewayClient* client, GatewayClientRuntime* runtime) noexcept {
    auto& video = runtime->voice_receive.video;
    video.wake = wake_voice_worker;
    video.wake_context = client;
    runtime->stream.receive.video.wake = wake_voice_worker;
    runtime->stream.receive.video.wake_context = client;
    // The UI thread wakes the worker after it sets the flag, so a request that is not visible here has a later drive.
    if (!read_acquire(&runtime->video_wants_pending)) return;
    AcquireSRWLockExclusive(&runtime->voice_lock);
    write_release(&runtime->video_wants_pending, 0);
    if (runtime->video_unwanted_dirty) {
        copy_bytes(video.unwanted, runtime->video_unwanted, runtime->video_unwanted_count * static_cast<u32>(sizeof(u64)));
        video.unwanted_count = runtime->video_unwanted_count;
        runtime->video_unwanted_dirty = false;
    }
    if (runtime->stream_wants_dirty) {
        gateway_stream_session_want_video(&runtime->stream, runtime->stream_unwanted_owner,
                                          !runtime->stream_unwanted_owner);
        runtime->stream_wants_dirty = false;
    }
    const bool frames_changed = runtime->video_frames_dirty;
    const GatewayVideoFrames frames = runtime->video_frames;
    runtime->video_frames_dirty = false;
    ReleaseSRWLockExclusive(&runtime->voice_lock);
    if (frames_changed) {
        if (video.frames.push_frame && video.frames.context != frames.sink.context)
            voice_video_sink_stop(&video);
        video.frames = frames.sink;
        gateway_stream_session_set_target(&runtime->stream, frames.sink);
        if (frames.bind_keyframes) frames.bind_keyframes(frames.context, {runtime, route_keyframe});
    }
}

void apply_user_audio(GatewayClientRuntime* runtime) noexcept {
    // The UI thread wakes the worker after it sets the word, so a change that is not visible here has a later event.
    if (!read_acquire(&runtime->users_pending)) return;
    // A copy on the stack: the UI thread never waits for the playback lock through voice_lock.
    VoiceUserAudio users[kVoicePlaybackUsers];
    AcquireSRWLockExclusive(&runtime->voice_lock);
    write_release(&runtime->users_pending, 0);
    const u32 count = runtime->desired_user_count;
    copy_bytes(users, runtime->desired_users, count * static_cast<u32>(sizeof(VoiceUserAudio)));
    ReleaseSRWLockExclusive(&runtime->voice_lock);
    voice_playback_set_users(&runtime->voice_receive.playback, {users, count});
}

void apply_go_live(GatewayClient* client, GatewayClientRuntime* runtime, u64 now_ms) noexcept {
    GoLiveCommand commands[kGatewayGoLiveCommands];
    u32 count = 0;
    // The UI thread queues a command or sets the backend under voice_lock and then wakes the worker. A change that
    // these reads miss came after them, and its wake drives again. So only a change needs the lock.
    if (static_cast<const volatile u32&>(runtime->go_live_command_count) ||
        static_cast<const volatile bool&>(runtime->go_live_backend_dirty)) {
        AcquireSRWLockExclusive(&runtime->voice_lock);
        if (runtime->go_live_backend_dirty) {
            runtime->go_live.backend_context = runtime->go_live_backend;
            runtime->go_live_backend_dirty = false;
        }
        count = runtime->go_live_command_count;
        copy_bytes(commands, runtime->go_live_commands, count * static_cast<u32>(sizeof(GoLiveCommand)));
        runtime->go_live_command_count = 0;
        ReleaseSRWLockExclusive(&runtime->voice_lock);
    }
    auto& live = runtime->go_live;
    live.wake = wake_voice_worker;
    live.wake_context = client;
    live.decodable = voice_video_sink_decodable(runtime->voice_receive.video);
    for (u32 i = 0; i != count; ++i)
        gateway_go_live_command(&live, commands[i], runtime->self_user_id,
                                {runtime->resume.session_id, runtime->resume.session_id_bytes}, now_ms);
    if (count) publish_voice_snapshot(runtime);
}

bool ready_projection_work(void* opaque) noexcept {
    const auto& runtime = *static_cast<ReadyProjectionBinding*>(opaque)->runtime;
    return !runtime.stopping && runtime.mailbox_deadline_ms &&
           clock_monotonic_milliseconds() < runtime.mailbox_deadline_ms && !read_acquire(&runtime.events.cancelled);
}
bool publish_ready_projection(void* opaque, const GatewayClientEvent& event,
                              ConstSlice<u8> payload) noexcept {
    auto& binding = *static_cast<ReadyProjectionBinding*>(opaque);
    if (event.kind == GatewayClientEventKind::ready) {
        // The first record of READY: the projection publishes the rest as it routes it.
        write_release(&binding.client->required_action, static_cast<LONG>(binding.required_action));
        binding.runtime->self_user_id = event.state.id;
        reset_value(&binding.runtime->reaction_batch);
        reset_voice(binding.runtime);
    }
    return publish_event_payload(binding.client, binding.runtime, event, payload);
}

// While the user transmits, the capture thread wakes the worker for each frame, and each wake publishes the voice
// snapshot. If the frames stop (the device left), this wake publishes the snapshot, and `transmitting` goes off.
u64 transmit_check(const GatewayClientRuntime* runtime, u64 now_ms) noexcept {
    return runtime->voice_snapshot.transmitting ? now_ms + 1'000 : 0;
}
u32 next_worker_wait(const GatewayClient* client, const GatewayClientRuntime* runtime,
                     u64 now_ms) noexcept {
    if (runtime->closing) return wait_milliseconds_until(now_ms, runtime->closing_deadline_ms);
    if (runtime->stopping) return INFINITE;
    if (runtime->reconnecting) {
        const u64 main_deadline = runtime->resolver.pending || runtime->outstanding_socket_operations
                                      ? 0
                                      : runtime->reconnect_deadline_ms;
        const u64 deadline = earliest_deadline(
            earliest_deadline(earliest_deadline(main_deadline, voice_connection_deadline(runtime->voice_connection)),
                              voice_receive_deadline(runtime->voice_receive)),
            earliest_deadline(earliest_deadline(gateway_stream_session_deadline(runtime->stream),
                                                gateway_go_live_deadline(runtime->go_live)),
                              transmit_check(runtime, now_ms)));
        return deadline ? wait_milliseconds_until(now_ms, deadline) : INFINITE;
    }
    u64 deadline = runtime->deadline_ms;
    deadline = earliest_deadline(deadline, runtime->voice.acknowledgement_deadline_ms);
    deadline = earliest_deadline(deadline, runtime->self_status_deadline_ms);
    deadline = earliest_deadline(deadline, voice_connection_deadline(runtime->voice_connection));
    deadline = earliest_deadline(deadline, voice_receive_deadline(runtime->voice_receive));
    deadline = earliest_deadline(deadline, gateway_stream_session_deadline(runtime->stream));
    deadline = earliest_deadline(deadline, gateway_go_live_deadline(runtime->go_live));
    deadline = earliest_deadline(deadline, transmit_check(runtime, now_ms));
    if (runtime->session.lifecycle.heartbeat_interval_ms != 0)
        deadline = earliest_deadline(deadline, runtime->session.lifecycle.next_heartbeat_ms);
    deadline = earliest_deadline(deadline, client_activity_deadline(runtime, now_ms));
    deadline = earliest_deadline(deadline, runtime->members_release_ms);
    deadline = earliest_deadline(deadline, runtime->rate_deadline_ms);
    deadline = earliest_deadline(
        deadline, gateway_state_recovery_deadline(runtime->state_recovery,
                                                  load_phase(client) == GatewayClientPhase::ready));
    if (runtime->outbound.count != 0 && runtime->send_purpose == SendPurpose::none &&
        runtime->rate_deadline_ms == 0)
        return 0;
    GatewayVoiceStateUpdate voice_command;
    GatewayStreamCommand stream_command;
    if (runtime->send_purpose == SendPurpose::none && !runtime->rate_deadline_ms &&
        runtime->session.lifecycle.phase == GatewayLifecyclePhase::ready &&
        (gateway_voice_next(runtime->voice, &voice_command) ||
         gateway_stream_next(runtime->stream.control, &stream_command) ||
         gateway_stream_next(runtime->go_live.control, &stream_command)))
        return 0;
    return deadline == 0 ? INFINITE : wait_milliseconds_until(now_ms, deadline);
}

void release_resolver(GatewayClientRuntime* runtime) noexcept {
    if (runtime->resolver_released || !network_resolver_release(&runtime->resolver)) return;
    runtime->resolver_released = true;
    runtime->next_address = 0;
}

void clear_resume(GatewayClientRuntime* runtime) noexcept {
    reset_value(&runtime->reaction_batch);
    AcquireSRWLockExclusive(&runtime->resume_lock);
    gateway_resume_clear(&runtime->resume);
    runtime->resume_sequence = 0;
    runtime->resume_user_id = 0;
    ReleaseSRWLockExclusive(&runtime->resume_lock);
}

void clear_user_transport(GatewayClientRuntime* runtime) noexcept {
    zstd_stream_clear(&runtime->user->zstd);
    wipe_storage(runtime->zstd_storage);
    SecureZeroMemory(runtime->handshake_output, kHandshakeBytes);
    wipe_storage(runtime->decoded_message);
    wipe_storage(runtime->ready_record_index);
    wipe_storage(runtime->ready_arrays);
}

static bool self_settings_json_member(void* opaque, JsonString key, JsonValue value) noexcept {
    auto& parsed = *static_cast<SelfSettingsJson*>(opaque);
    const u8 field = static_cast<u8>(
        protocol_detail::member_bit<"settings", "proto", "type", "partial">(key));
    if (!field) return true;
    if (parsed.seen & field) return false;
    parsed.seen |= field;
    if (field == 1 && value.kind == JsonValueKind::object) {
        parsed.typed_settings = true;
        return json_visit_indexed_object(parsed.document, value, 16, self_settings_json_member, &parsed)
            .ok();
    }
    if (field == 1 || field == 2) {
        parsed.encoded = value;
        return value.kind == JsonValueKind::string;
    }
    if (field == 4) return json_value_to_u64(value, &parsed.type);
    return json_value_to_bool(value, &parsed.partial);
}

bool self_settings_json(Utf8View source, SelfSettingsJson* parsed) noexcept {
    u32 structural[64];
    const auto scan = json_scan_structurals_avx1(source, {structural, 64});
    if (!scan.ok()) return false;
    parsed->document = {source, {structural, scan.count}};
    return json_visit_root_object(source, parsed->document.structurals, 16, self_settings_json_member,
                                  parsed)
        .ok();
}

// The user's interface locale (localization.locale) becomes X-Discord-Locale,
// and clips.allow_voice_recording (true unless set) the opcode 4 flag;
// settings without them leave the current values.
static void observe_settings_metadata(GatewayClientRuntime* runtime, JsonValue value, bool partial) noexcept {
    Utf8View encoded{};
    if (!json_value_as_plain_string(value, &encoded)) return;
    u8 extracted[1024];
    const UserSettingsExtractResult settings = user_settings_proto_extract_base64(
        encoded,
        user_settings_group_bit(user_settings_localization) | user_settings_group_bit(user_settings_clips),
        {}, {extracted, sizeof(extracted)});
    if (!settings.ok()) return;
    const ConstSlice<u8> groups{extracted, settings.bytes};
    UserSettingsValue locale{};
    if (user_settings_proto_read(user_settings_proto_group(groups, user_settings_localization),
                                 {user_settings_localization, 1, 0, UserSettingsKind::string}, &locale) &&
        locale.present)
        client_session_metadata_set_locale(session_metadata(runtime), {locale.text, locale.text_bytes});
    const ConstSlice<u8> clips = user_settings_proto_group(groups, user_settings_clips);
    if (partial && !clips.count) return;
    UserSettingsValue recording{};
    const bool allowed = !user_settings_proto_read(
                             clips, {user_settings_clips, 1, 0, UserSettingsKind::boolean}, &recording) ||
                         !recording.present || recording.number != 0;
    runtime->voice_recording_disallowed = !allowed;
}

// The caller is the worker, between dispatch routes: the dispatch scratch holds the decoded group.
bool self_settings_observe_locked(GatewayClientRuntime* runtime, JsonValue value, bool partial) noexcept {
    observe_settings_metadata(runtime, value, partial);
    Utf8View encoded{};
    u8* const group = reinterpret_cast<u8*>(dispatch_scratch(runtime).data);
    static_assert(kSelfStatusSettingsMaximumGroupBytes <= kGatewayClientDispatchPayloadCapacity);
    SelfStatusSettingsProjection projection{};
    const bool decoded = json_value_as_plain_string(value, &encoded) &&
                         self_status_settings_decode_base64(encoded, {group, kSelfStatusSettingsMaximumGroupBytes},
                                                            &projection) == SelfStatusSettingsError::none;
    if (decoded && !projection.present && partial) return true;
    if (decoded) return self_settings_apply_locked(runtime, {group, projection.group_bytes}, projection);
    auto& owner = runtime->self_status;
    ++owner.revision_serial;
    owner.authoritative = owner.settings_known = false;
    runtime->self_status_group_bytes = 0;
    return false;
}

bool self_settings_apply_locked(GatewayClientRuntime* runtime, ConstSlice<u8> group,
                                const SelfStatusSettingsProjection& projection) noexcept {
    auto& owner = runtime->self_status;
    ++owner.revision_serial;
    if (!runtime->self_status_group)
        runtime->self_status_group = static_cast<u8*>(commit_pages(kSelfStatusSettingsMaximumGroupBytes));
    if (!runtime->self_status_group) {
        owner.authoritative = owner.settings_known = false;
        return false;
    }
    SelfCustomStatus before{}, after{};
    bool shared_before = true, shared_after = true;
    self_status_settings_read_custom({runtime->self_status_group, runtime->self_status_group_bytes}, &before);
    self_status_settings_read_show_game({runtime->self_status_group, runtime->self_status_group_bytes},
                                        &shared_before);
    copy_bytes(runtime->self_status_group, group.data, group.count);
    runtime->self_status_group_bytes = group.count;
    self_status_settings_read_custom({runtime->self_status_group, runtime->self_status_group_bytes}, &after);
    self_status_settings_read_show_game({runtime->self_status_group, runtime->self_status_group_bytes},
                                        &shared_after);
    if ((!self_custom_status_equal(before, after) ||
         (shared_before != shared_after && runtime->local_presence.game)) &&
        ++owner.revision == 0)
        owner.revision = 1;
    owner.settings_known = true;
    // No saved status (Userdoccers: "unknown" by default) stays unconfirmed, never a fabricated Online.
    if (!projection.present || !projection.known) owner.authoritative = false;
    else gateway_self_status_observe(&owner, projection.status);
    return true;
}

// USER_SETTINGS_PROTO_UPDATE of type 1: its status group.
bool self_settings_dispatch(GatewayClientRuntime* runtime, const SelfSettingsJson& parsed) noexcept {
    if (parsed.type != 1) return false;
    AcquireSRWLockExclusive(&runtime->subscription_lock);
    const bool observed = self_settings_observe_locked(runtime, parsed.encoded, parsed.partial);
    ReleaseSRWLockExclusive(&runtime->subscription_lock);
    runtime->notify_pending = true;
    return observed;
}

// Type 1 settings carry the guild folder layout beside the status group, and feed the app's user
// settings store. Type 2 settings carry the groups of GIF favorites, emoji preferences and command frecency.
void settings_stores_dispatch(GatewayClient* client, GatewayClientRuntime* runtime, const SelfSettingsJson& parsed,
                              const GatewayEnvelope& envelope, u64 now_ms) noexcept {
    RelationshipStreamBinding binding{client, runtime};
    if (parsed.type == 2 && parsed.typed_settings && (parsed.seen & 7) == 7)
        gateway_client_publish_frecency_settings(parsed.encoded, parsed.partial, dispatch_scratch(runtime),
                                                 {acquire_large_record, runtime}, envelope.sequence,
                                                 envelope.has_sequence, now_ms, publish_relationship_stream,
                                                 &binding);
    if (parsed.type != 1 || parsed.encoded.kind != JsonValueKind::string) return;
    gateway_client_publish_guild_folders(parsed.encoded, parsed.partial, dispatch_scratch(runtime),
                                         envelope.sequence, envelope.has_sequence, now_ms,
                                         publish_relationship_stream, &binding);
    gateway_client_publish_user_settings(parsed.encoded, {}, parsed.partial, dispatch_scratch(runtime),
                                         envelope.sequence, envelope.has_sequence, now_ms,
                                         publish_relationship_stream, &binding);
}

}
}
