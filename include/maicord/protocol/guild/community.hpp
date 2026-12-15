#pragma once

#include "maicord/protocol/http/rest.hpp"

namespace maicord {

// Community features: membership screening (the server rules form), the
// onboarding questions and scheduled events. Every request runs on the
// DETAILS lane through one account entry point; bodies are built here so the
// executable and the tests share one serializer, and the module only checks
// that a body is a bounded JSON object before sending it.

inline constexpr u64 kGuildVerificationGetRouteId = 0x4D56455246474554ull;
inline constexpr u64 kGuildVerificationSubmitRouteId = 0x4D56455246505554ull;
inline constexpr u64 kGuildOnboardingGetRouteId = 0x4F4E424F41524447ull;
inline constexpr u64 kGuildOnboardingSubmitRouteId = 0x4F4E424F41525350ull;
inline constexpr u64 kGuildEventsListRouteId = 0x4556454E544C5354ull;
inline constexpr u64 kGuildEventGetRouteId = 0x4556454E54474554ull;
inline constexpr u64 kGuildEventCreateRouteId = 0x4556454E54435254ull;
inline constexpr u64 kGuildEventInterestRouteId = 0x4556454E54525356ull;
inline constexpr u64 kGuildEventRsvpsRouteId = 0x4556454E54534D45ull;
inline constexpr u64 kGuildProfileGetRouteId = 0x4750524F46474554ull;
inline constexpr u64 kGuildJoinRouteId = 0x474A4F494E4D4521ull;
inline constexpr u64 kGuildVerificationUpdateRouteId = 0x4D56455246504154ull;
inline constexpr u64 kGuildTemplatesRouteId = 0x47544D504C495354ull;
inline constexpr u64 kGuildTemplateRouteId = 0x47544D50434F4445ull;
inline constexpr u64 kGuildDiscoveryRequirementsRouteId = 0x4449534352455153ull;
inline constexpr u64 kGuildDiscoveryMetadataRouteId = 0x444953434D455441ull;
inline constexpr u64 kDiscoveryCategoriesRouteId = 0x4449534343415453ull;
inline constexpr u64 kGuildDiscoverySubcategoryRouteId = 0x4449534353554243ull;
inline constexpr u64 kGuildProfileVisibilityRouteId = 0x4750524F46564953ull;
inline constexpr u64 kGuildJoinRequestsRouteId = 0x4A4F494E52455153ull;
// Server Hub: the space, its widgets' data and the account's consents (personalization).
inline constexpr u64 kGuildSpaceRouteId = 0x4753504143454745ull;
inline constexpr u64 kGuildSpaceHydrateRouteId = 0x4753504143454859ull;
inline constexpr u64 kUserConsentRouteId = 0x55434F4E53454E54ull;
// Server Guide (the new member welcome): https://docs.discord.food/resources/guild#new-member-welcome-object
inline constexpr u64 kGuildGuideRouteId = 0x4755494445474554ull;         // "GUIDEGET"
inline constexpr u64 kGuildGuideProgressRouteId = 0x4755494445505247ull; // "GUIDEPRG"
inline constexpr u64 kGuildGuideCompleteRouteId = 0x475549444544554Eull; // "GUIDEDUN"

// The Server Hub's hydrate target with four widget ids is the longest (about 190 bytes).
inline constexpr u32 kGuildCommunityMaximumTargetBytes = 224;
inline constexpr u32 kGuildCommunityMaximumBodyBytes = 48 * 1024;
inline constexpr u32 kGuildCommunityMaximumResponseBytes = 512 * 1024;

enum class GuildCommunityOperation : u8 {
    verification_get,    // GET    /guilds/{g}/member-verification?with_guild=false
    verification_submit, // PUT    /guilds/{g}/requests/@me            {version, form_fields}
    onboarding_get,      // GET    /guilds/{g}/onboarding
    onboarding_submit,   // POST   /guilds/{g}/onboarding-responses    {onboarding_responses, ..._seen}
    events_list,         // GET    /guilds/{g}/scheduled-events?with_user_count=true
    event_get,           // GET    /guilds/{g}/scheduled-events/{e}?with_user_count=true
    event_create,        // POST   /guilds/{g}/scheduled-events
    event_interested,    // PUT    /guilds/{g}/scheduled-events/{e}/users/@me  {"response":1}
    event_uninterested,  // DELETE /guilds/{g}/scheduled-events/{e}/users/@me
    event_rsvps,         // GET    /users/@me/scheduled-events?guild_ids={g}
    onboarding_update,   // PUT    /guilds/{g}/onboarding-responses    (Channels & Roles)
    guild_profile_get,   // GET    /guilds/{g}/profile                 (server tag popout)
    guild_join,          // PUT    /guilds/{g}/members/@me?lurker=true&session_id={s}  {}
    // Server Settings (Manage Server). Template operations name the template by `code`.
    verification_update,       // PATCH  /guilds/{g}/member-verification  {form_fields, enabled[, bulk_action]}
    templates_list,            // GET    /guilds/{g}/templates
    template_create,           // POST   /guilds/{g}/templates            {name, description}
    template_sync,             // PUT    /guilds/{g}/templates/{code}
    template_update,           // PATCH  /guilds/{g}/templates/{code}     {name, description}
    template_delete,           // DELETE /guilds/{g}/templates/{code}
    discovery_requirements,    // GET    /guilds/{g}/discovery-requirements
    discovery_metadata_get,    // GET    /guilds/{g}/discovery-metadata
    discovery_metadata_update, // PATCH  /guilds/{g}/discovery-metadata   (the read echoed, three keys replaced)
    discovery_categories,      // GET    /discovery/categories?locale=en-US&primary_only=false
    // A discovery subcategory, its id in `event_id` (0 is a valid one).
    discovery_subcategory_add,    // PUT    /guilds/{g}/discovery-categories/{id}
    discovery_subcategory_remove, // DELETE /guilds/{g}/discovery-categories/{id}
    // Apply from Profile: the server profile's visibility alone.
    guild_profile_visibility, // PATCH  /guilds/{g}/profile               {"visibility":n}
    // The submitted applications, read for their total (the official client's fetch, first page of 25).
    join_requests_submitted, // GET    /guilds/{g}/requests?status=SUBMITTED&limit=25
    // Server Hub. space_hydrate's `code` is the widget ids joined by "&widget_ids=".
    space_get,     // GET    /guilds/{g}/space
    space_hydrate, // GET    /guilds/{g}/space/widgets/hydrate?widget_ids={id}&widget_ids={id}
    consent_get,   // GET    /users/@me/consent
    // The hub's sharing modal (the official client's personalisation switch); the answer is the consents.
    consent_grant,  // POST   /users/@me/consent                   {"grant":["personalization"],"revoke":[]}
    consent_revoke, // POST   /users/@me/consent                   {"grant":[],"revoke":["personalization"]}
    // Server Guide: the guide, the account's progress through its actions, and one action done (its channel in
    // event_id; no body).
    guide_get,      // GET    /guilds/{g}/new-member-welcome
    guide_progress, // GET    /guilds/{g}/new-member-actions
    guide_complete, // POST   /guilds/{g}/new-member-action/{c}
    count,
};

// Body bytes are borrowed for the call only; the REST client copies them.
struct GuildCommunityRequest {
    u64 guild_id;
    u64 event_id;
    const u8* body;
    u32 body_bytes;
    GuildCommunityOperation operation;
    u8 reserved[3];
    // A template operation's code (letters and digits); empty for the others.
    Utf8View code;
};
static_assert(sizeof(GuildCommunityRequest) == 48);
// Template replies carry the whole serialized server: the list and a new template's reply take the large response
// path (GET and JSON POST only there).
inline constexpr u32 kGuildTemplateMaximumResponseBytes = 2 * 1024 * 1024;
bool guild_community_operation_large_reply(GuildCommunityOperation) noexcept;

bool guild_community_request_valid(const GuildCommunityRequest&) noexcept;
bool guild_community_operation_has_body(GuildCommunityOperation) noexcept;

enum class GuildCommunityWriteError : u8 { none, invalid_input, output_capacity };
struct GuildCommunityWriteResult {
    u64 route_id;
    u32 target_bytes;
    RestMethod method;
    GuildCommunityWriteError error;
    constexpr bool ok() const noexcept { return error == GuildCommunityWriteError::none; }
};
// Writes the target ("/api/v9/...") for a valid request. The body is the
// request's own (checked by guild_community_request_valid) except for
// event_interested, whose fixed body is written to `body`. session_id (the
// Gateway session, alphanumeric) is guild_join's: the lurked server's
// GUILD_CREATE goes to that session; empty omits it.
GuildCommunityWriteResult guild_community_write_target(const GuildCommunityRequest&, Slice<u8> target,
                                                       Utf8View session_id = {}) noexcept;
// {"response":1}; returns the bytes written or 0.
u32 guild_community_write_interest_body(Slice<u8> body) noexcept;
// consent_grant's or consent_revoke's body; returns the bytes written or 0.
u32 guild_community_write_consent_body(Slice<u8> body, bool grant) noexcept;
// The fixed body of guild_join ({}); returns the bytes written or 0.
u32 guild_community_write_join_body(Slice<u8> body) noexcept;
// guild_join's X-Context-Properties line: base64 of an empty object (e30=).
// Returns the bytes written (rest_append_extra_header) or 0.
u32 guild_community_write_join_context(Slice<u8> output) noexcept;

enum class GuildCommunityOutcome : u8 {
    ok,
    not_found,    // 404 / unknown guild, event or form
    forbidden,    // 403
    rate_limited, // 429
    invalid,      // 400 (the body names the problem)
    unavailable,  // other statuses and transport failures
    malformed,
};
GuildCommunityOutcome guild_community_classify(u16 http_status) noexcept;

inline constexpr u32 kGuildVerificationFieldMaximum = 8;
inline constexpr u32 kGuildVerificationValueMaximum = 32;
inline constexpr u32 kGuildVerificationTextBytes = 12 * 1024;

enum class GuildVerificationFieldType : u8 { unknown, terms, text_input, paragraph, multiple_choice, verification };
struct GuildVerificationText {
    u16 offset, bytes;
};
struct GuildVerificationField {
    GuildVerificationText label, description, placeholder;
    // TERMS: the rules; MULTIPLE_CHOICE: the choices.
    GuildVerificationText values[kGuildVerificationValueMaximum];
    u8 value_count;
    GuildVerificationFieldType type;
    bool required;
};
struct GuildVerificationForm {
    GuildVerificationField fields[kGuildVerificationFieldMaximum];
    GuildVerificationText description;
    u8 field_count;
    bool truncated; // text, values or fields could not be retained completely
    char text[kGuildVerificationTextBytes];
    u32 text_used;
};
inline Utf8View guild_verification_text(const GuildVerificationForm& form, GuildVerificationText text) noexcept {
    return {form.text + text.offset, text.bytes};
}
// Decodes GET /guilds/{g}/member-verification. False for a body that is not a
// form object (fields of an unknown type decode as unknown).
bool guild_verification_decode(Utf8View body, Slice<u32> scratch, GuildVerificationForm* output) noexcept;
// Whether the complete form can be answered here: no lost text/fields and no
// required field of an unknown type.
bool guild_verification_supported(const GuildVerificationForm&) noexcept;

// One answer per decoded field, in field order.
struct GuildVerificationAnswer {
    Utf8View text; // TEXT_INPUT / PARAGRAPH
    u32 choice;    // MULTIPLE_CHOICE index
    bool agreed;   // TERMS / VERIFICATION
    bool answered;
};
// Required answers present: terms agreed, choices in range, text non-blank.
bool guild_verification_answers_complete(const GuildVerificationForm&, ConstSlice<GuildVerificationAnswer>) noexcept;
// PUT body: {"version":...,"form_fields":[<each original field object plus
// "response">]}. The original form body is re-read so every field is echoed
// exactly as the server sent it. Incomplete/unsupported forms or missing required
// answers are refused. Returns the bytes written, 0 on failure.
u32 guild_verification_write_submit(Utf8View form_body, ConstSlice<GuildVerificationAnswer> answers,
                                    Slice<u32> scratch, Slice<u8> output) noexcept;
enum class GuildApplicationStatus : u8 { unknown, started, submitted, rejected, approved };
// The join request returned by the PUT.
GuildApplicationStatus guild_verification_decode_status(Utf8View body, Slice<u32> scratch) noexcept;

inline constexpr u32 kGuildOnboardingPromptMaximum = 16;
inline constexpr u32 kGuildOnboardingOptionMaximum = 128;
inline constexpr u32 kGuildOnboardingDefaultChannelMaximum = 32;
inline constexpr u32 kGuildOnboardingTextBytes = 16 * 1024;
// The role and channel IDs that all options grant, in one pool.
inline constexpr u32 kGuildOnboardingGrantMaximum = 512;

struct GuildOnboardingOption {
    u64 id;
    GuildVerificationText title, description, emoji;
    u64 emoji_id;
    bool selected; // in the member's saved responses
    bool picked;   // selected by guild_onboarding_toggle since the decode
    bool emoji_animated;
    bool seen; // in the member's onboarding_responses_seen
    // role_ids and channel_ids: counts and first indexes in GuildOnboarding::grants.
    u8 role_count, channel_count;
    u16 first_role, first_channel;
};
struct GuildOnboardingPrompt {
    u64 id;
    GuildVerificationText title;
    u16 first_option, option_count;
    bool single_select, required, in_onboarding;
    bool seen;     // in the member's onboarding_prompts_seen
    bool disabled; // hidden from members
};
struct GuildOnboarding {
    GuildOnboardingPrompt prompts[kGuildOnboardingPromptMaximum];
    GuildOnboardingOption options[kGuildOnboardingOptionMaximum];
    u64 default_channels[kGuildOnboardingDefaultChannelMaximum];
    // Grants that do not fit are dropped: they only name what an option gives.
    u64 grants[kGuildOnboardingGrantMaximum];
    u32 prompt_count, option_count, default_channel_count, grant_count;
    bool enabled, truncated; // incomplete display or saved selections; cannot submit
    char text[kGuildOnboardingTextBytes];
    u32 text_used;
};
inline Utf8View guild_onboarding_text(const GuildOnboarding& onboarding, GuildVerificationText text) noexcept {
    return {onboarding.text + text.offset, text.bytes};
}
bool guild_onboarding_decode(Utf8View body, Slice<u32> scratch, GuildOnboarding* output) noexcept;
// Prompts shown in the onboarding flow (in_onboarding), in order.
u32 guild_onboarding_flow_prompts(const GuildOnboarding&, Slice<u16> output) noexcept;
// Selection rules: single-select prompts keep one option. The option's `picked` follows its new state. Returns
// whether the selection changed.
bool guild_onboarding_toggle(GuildOnboarding*, u32 prompt, u32 option) noexcept;
bool guild_onboarding_prompt_answered(const GuildOnboarding&, u32 prompt) noexcept;
// POST body with selected options and every flow prompt/option as seen at
// `seen_ms`. Editing (PUT) includes all prompts instead. Incomplete models are
// refused. Returns the bytes written, 0 on failure.
u32 guild_onboarding_write_responses(const GuildOnboarding&, u64 seen_ms, Slice<u8> output,
                                     bool editing = false) noexcept;

// Server Guide (the new member welcome, https://docs.discord.food/resources/guild#new-member-welcome-object): the
// welcome message and its authors, up to five new-member actions (view or chat in a channel) and up to seven resource
// channels, each with a title, a description and an emoji; the account's progress marks the actions done.
inline constexpr u32 kGuildGuideActionMaximum = 5, kGuildGuideResourceMaximum = 7, kGuildGuideAuthorMaximum = 10;
inline constexpr u32 kGuildGuideTextBytes = 4 * 1024;
struct GuildGuideItem {
    u64 channel_id, emoji_id;
    GuildVerificationText title, description, emoji;
    bool emoji_animated;
    bool chat;      // an action whose type is CHAT (send a message there), else VIEW
    bool completed; // an action the account has done (guild_guide_decode_progress)
};
struct GuildGuide {
    GuildGuideItem actions[kGuildGuideActionMaximum], resources[kGuildGuideResourceMaximum];
    u64 authors[kGuildGuideAuthorMaximum];
    GuildVerificationText message; // "[@username]" stands for the reader's name
    u32 action_count, resource_count, author_count;
    bool enabled, truncated;
    char text[kGuildGuideTextBytes];
    u32 text_used;
};
inline Utf8View guild_guide_text(const GuildGuide& guide, GuildVerificationText text) noexcept {
    return {guide.text + text.offset, text.bytes};
}
// GET /guilds/{g}/new-member-welcome. False for a body that is not the welcome object; items without a channel are
// left out.
bool guild_guide_decode(Utf8View body, Slice<u32> scratch, GuildGuide* output) noexcept;
// GET /guilds/{g}/new-member-actions ({"channel_actions":{"<channel>":{"completed":true}}}): marks the guide's
// actions done. False for a body that is not that object.
bool guild_guide_decode_progress(Utf8View body, Slice<u32> scratch, GuildGuide* guide) noexcept;

inline constexpr u32 kScheduledEventNameBytes = 256;
inline constexpr u32 kScheduledEventDescriptionBytes = 1024;
inline constexpr u32 kScheduledEventLocationBytes = 128;
inline constexpr u32 kScheduledEventImageBytes = 48;

enum class ScheduledEventStatus : u8 { unknown, scheduled, active, completed, canceled };
enum class ScheduledEventEntity : u8 { unknown, stage, voice, external };

struct ScheduledEvent {
    u64 id, guild_id, channel_id;
    u64 start_ms, end_ms; // Unix milliseconds; end 0 when open-ended
    u32 user_count;
    ScheduledEventStatus status;
    ScheduledEventEntity entity;
    bool user_count_known;
    bool interested; // the current account marked it Interested
    bool interested_known;
    u8 image_bytes;
    u8 location_bytes;
    u16 name_bytes;
    u16 description_bytes;
    char name[kScheduledEventNameBytes];
    char description[kScheduledEventDescriptionBytes];
    char location[kScheduledEventLocationBytes];
    char image[kScheduledEventImageBytes];
};
// Decodes one event object (REST or a GUILD_SCHEDULED_EVENT_* dispatch).
bool scheduled_event_decode(const Utf8View& object, const Slice<u32>& scratch,
                            ScheduledEvent* output) noexcept;
using ScheduledEventVisitor = bool (*)(void* context, const ScheduledEvent&) noexcept;
// Decodes an array of events (list response or guild_scheduled_events);
// malformed rows are skipped. Returns the number visited, ~0u on failure.
u32 scheduled_event_decode_list(Utf8View array, Slice<u32> scratch, ScheduledEventVisitor, void* context) noexcept;
struct ScheduledEventUser {
    u64 event_id, guild_id, user_id;
};
// GUILD_SCHEDULED_EVENT_USER_ADD/REMOVE and /users/@me/scheduled-events rows.
bool scheduled_event_decode_user(Utf8View object, Slice<u32> scratch, ScheduledEventUser* output) noexcept;
using ScheduledEventUserVisitor = bool (*)(void* context, const ScheduledEventUser&) noexcept;
u32 scheduled_event_decode_users(Utf8View array, Slice<u32> scratch, ScheduledEventUserVisitor,
                                 void* context) noexcept;

struct ScheduledEventCreate {
    Utf8View name, description, location;
    u64 channel_id;
    u64 start_unix_seconds, end_unix_seconds; // end 0: none (required for external)
    ScheduledEventEntity entity;
};
inline constexpr u32 kScheduledEventNameMaximum = 100;        // code points
inline constexpr u32 kScheduledEventDescriptionMaximum = 1000; // code points
inline constexpr u32 kScheduledEventLocationMaximum = 100;     // code points
enum class ScheduledEventCreateError : u8 {
    none,
    name,     // empty or too long
    description,
    location, // external events need one
    channel,  // stage/voice events need one
    start,    // not in the future
    end,      // external events need an end after the start
};
ScheduledEventCreateError scheduled_event_create_validate(const ScheduledEventCreate&, u64 now_unix_seconds) noexcept;
// POST body; privacy_level 2 (server only). Returns the bytes written or 0.
u32 scheduled_event_write_create(const ScheduledEventCreate&, Slice<u8> output) noexcept;
// https://discord.com/events/{guild}/{event}
u32 scheduled_event_write_link(u64 guild_id, u64 event_id, Slice<char> output) noexcept;

// Server profile (the server tag popout)
inline constexpr u32 kGuildProfileNameBytes = 256;
inline constexpr u32 kGuildProfileDescriptionBytes = 1024;
inline constexpr u32 kGuildProfileHashBytes = 64;
inline constexpr u32 kGuildProfileTagBytes = 32;
inline constexpr u32 kGuildProfileTraits = 5;
inline constexpr u32 kGuildProfileTraitBytes = 96;
inline constexpr u32 kGuildProfileEmojiNameBytes = 32;
// game_application_ids holds at most 20.
inline constexpr u32 kGuildProfileGames = 20;
// The API error code for a profile the server limits ("Private Server").
inline constexpr u64 kGuildProfilePrivateErrorCode = 50001;

// The profile's features list holds only the community ones.
enum GuildProfileFeature : u32 {
    guild_profile_discoverable = 1u << 0,      // DISCOVERABLE: joinable without an invite
    guild_profile_tags = 1u << 1,              // GUILD_TAGS
    guild_profile_community = 1u << 2,         // COMMUNITY
    guild_profile_verified = 1u << 3,          // VERIFIED
    guild_profile_partnered = 1u << 4,         // PARTNERED
    guild_profile_verification_gate = 1u << 5, // MEMBER_VERIFICATION_GATE_ENABLED
    guild_profile_manual_approval = 1u << 6,   // MEMBER_VERIFICATION_MANUAL_APPROVAL
};
struct GuildProfileTrait {
    u64 emoji_id; // a custom emoji, else emoji_name names a Unicode one
    u8 label_bytes, emoji_name_bytes;
    bool emoji_animated;
    char label[kGuildProfileTraitBytes];
    char emoji_name[kGuildProfileEmojiNameBytes];
};
// A game the server plays: activity_level 2 is high (the official card marks it).
inline constexpr u8 kGuildProfileActivityHigh = 2;
struct GuildProfileGame {
    u64 id;
    u32 score; // activity_score
    u8 level;  // activity_level
};
struct GuildProfile {
    u64 id;
    u32 online_count, member_count;
    u32 premium_subscription_count; // boosts
    u32 brand_color; // 0xRRGGBB when has_brand_color
    u32 features;    // GuildProfileFeature
    bool has_brand_color;
    u8 premium_tier; // boost level 0-3
    u8 icon_bytes, banner_bytes, badge_bytes, tag_bytes, trait_count;
    u16 name_bytes, description_bytes;
    char name[kGuildProfileNameBytes];
    char description[kGuildProfileDescriptionBytes];
    char icon[kGuildProfileHashBytes];   // icon_hash
    char banner[kGuildProfileHashBytes]; // custom_banner_hash
    char badge[kGuildProfileHashBytes];  // badge_hash (the tag's badge image)
    char tag[kGuildProfileTagBytes];
    GuildProfileTrait traits[kGuildProfileTraits]; // in position order, empty slots skipped
    // game_application_ids by activity score, highest first (ties keep their order).
    GuildProfileGame games[kGuildProfileGames];
    u8 game_count;
};
// Decodes GET /guilds/{g}/profile. False without an id or name, or for a body
// that is not an object; unknown members are ignored and long text truncates.
bool guild_profile_decode(Utf8View body, Slice<u32> scratch, GuildProfile* output) noexcept;

// Server Hub (the official client's guild space)
inline constexpr u32 kGuildSpaceWidgets = 8;
inline constexpr u32 kGuildSpaceIdBytes = 24;
inline constexpr u32 kGuildSpaceTitleBytes = 128;
// An Image & Text widget's text: 500 characters at most.
inline constexpr u32 kGuildSpaceTextBytes = 1536;
// The official client lists the first 20 entries and the account's own; the answer may hold it past them.
inline constexpr u32 kGuildSpaceLeaders = 24;
inline constexpr u32 kGuildSpaceGames = 5;
inline constexpr u32 kGuildSpacePlayers = 4;
inline constexpr u32 kGuildSpaceLeaderGames = 3;
// The widget kinds MaiCord shows. Whiteboard and popular music read as other.
enum class GuildSpaceWidgetType : u8 { other, leaderboard, popular_games, image_text };
struct GuildSpaceWidget {
    char id[kGuildSpaceIdBytes];
    char kind[16];
    char default_title[kGuildSpaceTitleBytes];
    char title[kGuildSpaceTitleBytes]; // config.title
    char text[kGuildSpaceTextBytes];   // config.text
    u16 order, text_bytes;
    u8 id_bytes, kind_bytes, default_title_bytes, title_bytes, column;
    GuildSpaceWidgetType type;
    bool hydrate, locked;
};
struct GuildSpaceLeader {
    u64 user_id;
    u64 games[kGuildSpaceLeaderGames]; // application_ids: the last one played first
    u32 value;                         // ms played (stat 1), days (2) or games (3). A week of play fits.
    u32 rank, seconds;                 // seconds: time_played_seconds
    u16 game_total;                    // application_count
    u8 game_count;
};
struct GuildSpaceGame {
    u64 id;
    u32 players; // total_users
};
// A widget's data from the hydrate request. The decoder sets `ready` for each widget it answered.
struct GuildSpaceData {
    bool ready;
    u8 stat, next_stat, leader_count, game_count, player_count;
    u32 week_start; // week_start_ts, Unix seconds
    u32 total_users, total_games;
    u64 computed_ms; // computed_at: when the standings were last updated
    GuildSpaceLeader leaders[kGuildSpaceLeaders];
    GuildSpaceGame games[kGuildSpaceGames];
    u64 players[kGuildSpacePlayers]; // user_ids
};
struct GuildSpace {
    GuildSpaceWidget widgets[kGuildSpaceWidgets];
    GuildSpaceData data[kGuildSpaceWidgets];
    u32 count;
    char banner[kGuildProfileHashBytes]; // header.custom_banner_hash
    u8 banner_bytes;
};
// GET /guilds/{g}/space: the widgets in display order (by column, then by order). False for a body that is not a space.
bool guild_space_decode(Utf8View body, Slice<u32> scratch, GuildSpace* output) noexcept;
// GET /guilds/{g}/space/widgets/hydrate: {"widgets":[{"id","data"}]} into the data of the widgets with those ids.
bool guild_space_hydrate_decode(Utf8View body, Slice<u32> scratch, GuildSpace* space) noexcept;

} // namespace maicord
