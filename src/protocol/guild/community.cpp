#include "maicord/protocol/guild/community.hpp"
#include "maicord/protocol/guild/community_admin.hpp"
#include "maicord/core/ascii.hpp"
#include "maicord/core/color_hex.hpp"
#include "maicord/core/decimal.hpp"
#include "maicord/core/memory.hpp"
#include "maicord/core/name_list.hpp"
#include "maicord/protocol/encoding/json_ids.hpp"
#include "maicord/protocol/guild/admin.hpp"
#include "maicord/protocol/encoding/writer.hpp"
#include "maicord/core/json_scan.hpp"
#include "../encoding/json_helpers.hpp"
#include "../encoding/json_field_lists.hpp"
#include "field_table.hpp"

namespace maicord {
namespace {
using protocol_detail::FieldDef;
using protocol_detail::kFieldNotify;
using protocol_detail::member_index;
using protocol_detail::ObjectReader;
using protocol_detail::read_member;
using protocol_detail::read_object;
constexpr u32 kDepth = 32;
using protocol_detail::kLenientCodes;

// Decodes a JSON string into output, truncated at a code point boundary.
u32 decode_text(const JsonValue& value, char* output, u32 capacity) noexcept {
    u32 copied;
    protocol_detail::clip_text(value, output, capacity, 4096, &copied);
    return copied;
}
// A bounded text bank: decoded strings are appended and addressed by offset.
struct Bank {
    char* data;
    u32 capacity;
    u32* used;
    bool* truncated;
    GuildVerificationText add(JsonValue value, u32 limit = 4096) noexcept {
        if (value.kind == JsonValueKind::null_value) return {};
        JsonString source{};
        if (!json_value_as_string(value, &source)) {
            *truncated = true;
            return {};
        }
        const u32 room = capacity - *used;
        const auto decoded =
            json_string_decode_utf8(source, {data + *used, minimum(room, minimum<u32>(limit, 0xFFFF))});
        if (!decoded.ok()) {
            *truncated = true;
            return {};
        }
        const GuildVerificationText text{static_cast<u16>(*used), static_cast<u16>(decoded.bytes)};
        *used += decoded.bytes;
        return text;
    }
};

struct Scan {
    JsonIndexedDocument document;
    bool ok;
};
Scan scan(const Utf8View& body, const Slice<u32>& scratch) noexcept {
    if (!body.bytes || body.bytes > kGuildCommunityMaximumResponseBytes || !scratch.data ||
        !scratch.count)
        return {{}, false};
    const auto scanned = json_scan_structurals_avx1(body, scratch);
    if (!scanned.ok()) return {{}, false};
    return {{body, {scratch.data, scanned.count}}, true};
}

bool snowflake_string_array(const JsonIndexedDocument& document, JsonValue array, u64* output, u32 capacity,
                            u32* count) noexcept {
    struct Pass {
        u64* output;
        u32 capacity, count;
    } pass{output, capacity, 0};
    if (array.kind != JsonValueKind::array) return false;
    const bool ok = json_visit_indexed_array(document, array, kDepth,
                                             +[](void* opaque, u32, JsonValue value) noexcept {
                                                 auto& p = *static_cast<Pass*>(opaque);
                                                 u64 id = 0;
                                                 if (!json_value_to_snowflake(value, &id)) return true;
                                                 if (p.output && p.count < p.capacity)
                                                     p.output[p.count] = id;
                                                 ++p.count;
                                                 return true;
                                             },
                                             &pass)
                        .ok();
    *count = pass.count;
    return ok;
}

struct FormPass {
    JsonIndexedDocument document;
    GuildVerificationForm* form;
    Bank bank;
    GuildVerificationField* field;
    JsonValue fields;
    bool fields_seen;
};
GuildVerificationFieldType field_type(JsonValue value) noexcept {
    JsonString name{};
    if (!json_value_as_string(value, &name)) return GuildVerificationFieldType::unknown;
    switch (member_index<"TERMS", "TEXT_INPUT", "PARAGRAPH", "MULTIPLE_CHOICE", "VERIFICATION">(name)) {
    case 0: return GuildVerificationFieldType::terms;
    case 1: return GuildVerificationFieldType::text_input;
    case 2: return GuildVerificationFieldType::paragraph;
    case 3: return GuildVerificationFieldType::multiple_choice;
    case 4: return GuildVerificationFieldType::verification;
    default: return GuildVerificationFieldType::unknown;
    }
}
bool form_value(void* opaque, u32, JsonValue value) noexcept {
    auto& p = *static_cast<FormPass*>(opaque);
    if (p.field->value_count >= kGuildVerificationValueMaximum) {
        p.form->truncated = true;
        return true;
    }
    if (value.kind == JsonValueKind::string)
        p.field->values[p.field->value_count++] = p.bank.add(value, 2048);
    else p.form->truncated = true;
    return true;
}
bool form_field_member(void* opaque, JsonString name, JsonValue value) noexcept {
    auto& p = *static_cast<FormPass*>(opaque);
    auto& f = *p.field;
    switch (member_index<"field_type", "label", "description", "placeholder", "required", "values", "choices">(name)) {
    case 0: f.type = field_type(value); break;
    case 1: f.label = p.bank.add(value, 512); break;
    case 2: f.description = p.bank.add(value, 1024); break;
    case 3: f.placeholder = p.bank.add(value, 256); break;
    case 4: json_value_to_bool(value, &f.required); break;
    case 5:
    case 6:
        if (value.kind == JsonValueKind::array)
            return json_visit_indexed_array(p.document, value, kDepth, form_value, &p).ok();
        if (value.kind != JsonValueKind::null_value) p.form->truncated = true;
        break;
    default: break;
    }
    return true;
}
bool form_field(void* opaque, u32, JsonValue value) noexcept {
    auto& p = *static_cast<FormPass*>(opaque);
    if (value.kind != JsonValueKind::object || p.form->field_count >= kGuildVerificationFieldMaximum) {
        p.form->truncated = true;
        return true;
    }
    p.field = &p.form->fields[p.form->field_count++];
    if (!json_visit_indexed_object(p.document, value, kDepth, form_field_member, &p).ok()) return false;
    if (p.field->type == GuildVerificationFieldType::terms && !p.field->value_count)
        p.form->truncated = true;
    return true;
}
bool form_member(void* opaque, JsonString name, JsonValue value) noexcept {
    auto& p = *static_cast<FormPass*>(opaque);
    switch (member_index<"description", "form_fields">(name)) {
    case 0: p.form->description = p.bank.add(value, 2048); break;
    case 1:
        if (value.kind != JsonValueKind::array) return false;
        p.fields = value;
        p.fields_seen = true;
        break;
    default: break;
    }
    return true;
}
bool decode_form(const JsonIndexedDocument& document, GuildVerificationForm* output) noexcept {
    auto& form = *output;
    reset_value(&form);
    FormPass pass{
        document, &form, {form.text, kGuildVerificationTextBytes, &form.text_used, &form.truncated},
        nullptr,  {},    false};
    if (!json_visit_root_object(document.input, document.structurals, kDepth, form_member, &pass).ok() ||
        !pass.fields_seen)
        return false;
    return json_visit_indexed_array(document, pass.fields, kDepth, form_field, &pass).ok();
}

struct OnboardingPass {
    JsonIndexedDocument document;
    GuildOnboarding* onboarding;
    Bank bank;
    GuildOnboardingPrompt* prompt;
    GuildOnboardingOption* option;
    JsonValue prompts, responses, prompts_seen_map, responses_seen_map;
    bool prompts_seen;
    bool responses_seen;
};
// A member of onboarding_prompts_seen or onboarding_responses_seen: its name is a prompt or an option ID.
template <bool Prompt> bool seen_member(void* opaque, JsonString name, JsonValue) noexcept {
    auto& o = *static_cast<OnboardingPass*>(opaque)->onboarding;
    u64 id = 0;
    for (u32 i = 0; i < name.encoded.bytes && name.encoded.data[i] >= '0' && name.encoded.data[i] <= '9'; ++i)
        id = id * 10 + static_cast<u64>(name.encoded.data[i] - '0');
    if constexpr (Prompt) {
        for (u32 i = 0; i < o.prompt_count; ++i) o.prompts[i].seen |= o.prompts[i].id == id;
    } else {
        for (u32 i = 0; i < o.option_count; ++i) o.options[i].seen |= o.options[i].id == id;
    }
    return true;
}
bool onboarding_response(void* opaque, u32 index, JsonValue value) noexcept {
    auto& p = *static_cast<OnboardingPass*>(opaque);
    auto& o = *p.onboarding;
    u64 id = 0;
    if (!json_value_to_snowflake(value, &id) || index >= 750) {
        o.truncated = true;
        return true;
    }
    bool matched = false;
    for (u32 i = 0; i < o.option_count; ++i) {
        if (o.options[i].id != id) continue;
        o.options[i].selected = true;
        matched = true;
    }
    if (!matched) o.truncated = true;
    return true;
}
// The emoji object of an onboarding option or a guide item: Slot names the pass member that points at it.
template <typename Pass, auto Slot> bool emoji_member(void* opaque, JsonString name, JsonValue value) noexcept {
    auto& p = *static_cast<Pass*>(opaque);
    auto& target = *(p.*Slot);
    switch (member_index<"name", "id", "animated">(name)) {
    case 0: target.emoji = p.bank.add(value, 64); break;
    case 1:
        if (value.kind != JsonValueKind::null_value) json_value_to_snowflake(value, &target.emoji_id);
        break;
    case 2: json_value_to_bool(value, &target.emoji_animated); break;
    default: break;
    }
    return true;
}
// Appends an option's role or channel IDs to the grant pool. IDs past the end of the pool are dropped.
void option_grants(OnboardingPass& p, JsonValue value, u16* first, u8* count) noexcept {
    auto& o = *p.onboarding;
    const u32 room = minimum(kGuildOnboardingGrantMaximum - o.grant_count, 255u);
    u32 found = 0;
    snowflake_string_array(p.document, value, o.grants + o.grant_count, room, &found);
    found = minimum(found, room);
    *first = static_cast<u16>(o.grant_count);
    *count = static_cast<u8>(found);
    o.grant_count += found;
}
bool option_member(void* opaque, JsonString name, JsonValue value) noexcept {
    auto& p = *static_cast<OnboardingPass*>(opaque);
    auto& o = *p.option;
    switch (member_index<"id", "title", "description", "emoji", "role_ids", "channel_ids">(name)) {
    case 0: return json_value_to_snowflake(value, &o.id);
    case 1: o.title = p.bank.add(value, 512); break;
    case 2: o.description = p.bank.add(value, 512); break;
    case 3:
        if (value.kind == JsonValueKind::object)
            return json_visit_indexed_object(p.document, value, kDepth,
                                             emoji_member<OnboardingPass, &OnboardingPass::option>, &p)
                .ok();
        break;
    case 4: option_grants(p, value, &o.first_role, &o.role_count); break;
    case 5: option_grants(p, value, &o.first_channel, &o.channel_count); break;
    default: break;
    }
    return true;
}
bool prompt_option(void* opaque, u32, JsonValue value) noexcept {
    auto& p = *static_cast<OnboardingPass*>(opaque);
    auto& o = *p.onboarding;
    if (value.kind != JsonValueKind::object || o.option_count >= kGuildOnboardingOptionMaximum) {
        o.truncated = true;
        return true;
    }
    GuildOnboardingOption decoded{};
    p.option = &decoded;
    if (!json_visit_indexed_object(p.document, value, kDepth, option_member, &p).ok() || !decoded.id) {
        o.truncated = true;
        return true;
    }
    o.options[o.option_count++] = decoded;
    ++p.prompt->option_count;
    return true;
}
bool prompt_member(void* opaque, JsonString name, JsonValue value) noexcept {
    auto& p = *static_cast<OnboardingPass*>(opaque);
    auto& prompt = *p.prompt;
    switch (member_index<"id", "title", "single_select", "required", "in_onboarding", "options", "disabled">(name)) {
    case 0: return json_value_to_snowflake(value, &prompt.id);
    case 1: prompt.title = p.bank.add(value, 512); break;
    case 2: json_value_to_bool(value, &prompt.single_select); break;
    case 3: json_value_to_bool(value, &prompt.required); break;
    case 4: json_value_to_bool(value, &prompt.in_onboarding); break;
    case 5:
        if (value.kind != JsonValueKind::array) {
            p.onboarding->truncated = true;
            return true;
        }
        prompt.first_option = static_cast<u16>(p.onboarding->option_count);
        prompt.option_count = 0;
        return json_visit_indexed_array(p.document, value, kDepth, prompt_option, &p).ok();
    case 6: json_value_to_bool(value, &prompt.disabled); break;
    default: break;
    }
    return true;
}
bool onboarding_prompt(void* opaque, u32, JsonValue value) noexcept {
    auto& p = *static_cast<OnboardingPass*>(opaque);
    auto& o = *p.onboarding;
    if (value.kind != JsonValueKind::object || o.prompt_count >= kGuildOnboardingPromptMaximum) {
        o.truncated = true;
        return true;
    }
    GuildOnboardingPrompt decoded{};
    decoded.first_option = static_cast<u16>(o.option_count);
    p.prompt = &decoded;
    const u32 options_before = o.option_count;
    if (!json_visit_indexed_object(p.document, value, kDepth, prompt_member, &p).ok() || !decoded.id) {
        o.option_count = options_before; // drop the options of a rejected prompt
        o.truncated = true;
        return true;
    }
    o.prompts[o.prompt_count++] = decoded;
    return true;
}
bool onboarding_member(void* opaque, JsonString name, JsonValue value) noexcept {
    auto& p = *static_cast<OnboardingPass*>(opaque);
    auto& o = *p.onboarding;
    switch (member_index<"prompts", "default_channel_ids", "responses", "enabled", "onboarding_prompts_seen",
                         "onboarding_responses_seen">(name)) {
    case 0:
        if (value.kind != JsonValueKind::array) {
            o.truncated = true;
            return true;
        }
        p.prompts = value;
        p.prompts_seen = true;
        break;
    case 1: {
        u32 count = 0;
        snowflake_string_array(p.document, value, o.default_channels, kGuildOnboardingDefaultChannelMaximum, &count);
        o.default_channel_count = minimum(count, kGuildOnboardingDefaultChannelMaximum);
        break;
    }
    case 2:
        if (p.responses_seen || value.kind != JsonValueKind::array) o.truncated = true;
        p.responses_seen = true;
        p.responses = value;
        break;
    case 3: json_value_to_bool(value, &o.enabled); break;
    case 4: p.prompts_seen_map = value; break;
    case 5: p.responses_seen_map = value; break;
    default: break;
    }
    return true;
}

struct GuidePass {
    JsonIndexedDocument document;
    GuildGuide* guide;
    Bank bank;
    GuildGuideItem* item;
    bool actions; // the item array being read: new_member_actions, else resource_channels
};
bool guide_item_member(void* opaque, JsonString name, JsonValue value) noexcept {
    auto& p = *static_cast<GuidePass*>(opaque);
    auto& item = *p.item;
    switch (member_index<"channel_id", "title", "description", "emoji", "action_type">(name)) {
    case 0: json_value_to_snowflake(value, &item.channel_id); break;
    case 1: item.title = p.bank.add(value, 256); break;
    case 2: item.description = p.bank.add(value, 800); break;
    case 3:
        if (value.kind == JsonValueKind::object)
            return json_visit_indexed_object(p.document, value, kDepth, emoji_member<GuidePass, &GuidePass::item>,
                                             &p)
                .ok();
        break;
    case 4: {
        u64 type = 0;
        item.chat = json_value_to_u64(value, &type) && type == 1;
        break;
    }
    default: break;
    }
    return true;
}
bool guide_item(void* opaque, u32, JsonValue value) noexcept {
    auto& p = *static_cast<GuidePass*>(opaque);
    auto& g = *p.guide;
    u32& count = p.actions ? g.action_count : g.resource_count;
    if (value.kind != JsonValueKind::object ||
        count >= (p.actions ? kGuildGuideActionMaximum : kGuildGuideResourceMaximum)) {
        g.truncated = true;
        return true;
    }
    GuildGuideItem decoded{};
    p.item = &decoded;
    if (!json_visit_indexed_object(p.document, value, kDepth, guide_item_member, &p).ok() || !decoded.channel_id) {
        g.truncated = true;
        return true;
    }
    (p.actions ? g.actions : g.resources)[count++] = decoded;
    return true;
}
bool guide_message_member(void* opaque, JsonString name, JsonValue value) noexcept {
    auto& p = *static_cast<GuidePass*>(opaque);
    auto& g = *p.guide;
    switch (member_index<"author_ids", "message">(name)) {
    case 0: {
        u32 count = 0;
        snowflake_string_array(p.document, value, g.authors, kGuildGuideAuthorMaximum, &count);
        g.author_count = minimum(count, kGuildGuideAuthorMaximum);
        break;
    }
    case 1: g.message = p.bank.add(value, 1200); break;
    default: break;
    }
    return true;
}
bool guide_member(void* opaque, JsonString name, JsonValue value) noexcept {
    auto& p = *static_cast<GuidePass*>(opaque);
    auto& g = *p.guide;
    const u32 index = member_index<"enabled", "welcome_message", "new_member_actions", "resource_channels">(name);
    switch (index) {
    case 0: json_value_to_bool(value, &g.enabled); break;
    case 1:
        if (value.kind == JsonValueKind::object)
            return json_visit_indexed_object(p.document, value, kDepth, guide_message_member, &p).ok();
        break;
    case 2:
    case 3:
        if (value.kind != JsonValueKind::array) break;
        p.actions = index == 2;
        return json_visit_indexed_array(p.document, value, kDepth, guide_item, &p).ok();
    default: break;
    }
    return true;
}
// A member of channel_actions: its name is the action's channel, its value {"completed":bool}.
bool progress_member(void* opaque, JsonString name, JsonValue value) noexcept {
    auto& p = *static_cast<GuidePass*>(opaque);
    u64 channel = 0;
    for (u32 i = 0; i < name.encoded.bytes && name.encoded.data[i] >= '0' && name.encoded.data[i] <= '9'; ++i)
        channel = channel * 10 + static_cast<u64>(name.encoded.data[i] - '0');
    bool completed = false;
    if (value.kind == JsonValueKind::object)
        json_value_to_bool(protocol_detail::object_member(p.document, value, utf8_literal("completed"), kDepth),
                           &completed);
    for (u32 i = 0; i < p.guide->action_count; ++i)
        if (p.guide->actions[i].channel_id == channel) p.guide->actions[i].completed = completed;
    return true;
}
bool progress_root(void* opaque, JsonString name, JsonValue value) noexcept {
    auto& p = *static_cast<GuidePass*>(opaque);
    if (member_index<"channel_actions">(name) != 0 || value.kind != JsonValueKind::object) return true;
    return json_visit_indexed_object(p.document, value, kDepth, progress_member, &p).ok();
}

// An event's entity_metadata may say where it takes place.
constexpr FieldDef kMetadataDefs[]{{"location", MAICORD_FIELD_LABEL(ScheduledEvent, location, location_bytes)}};
MAICORD_FIELD_TABLE(kMetadataSpec, kMetadataDefs, nullptr, kLenientCodes, kDepth, 0, 0, 0, 0, 16);
// The hook reads entity_metadata (3) and, once its count is stored, notes that user_count (11) was read.
bool event_hook(ObjectReader& r, u32 index, const JsonValue& value) noexcept {
    if (index == 11) {
        reinterpret_cast<ScheduledEvent*>(r.base)->user_count_known = true;
        return true;
    }
    if (value.kind != JsonValueKind::object) return true;
    ObjectReader metadata{{r.document, 0}, &kMetadataSpec, r.base, 0};
    return read_object(metadata, value) == 0;
}
// An id, the guild, the start and the metadata that does not read fail the event; status and entity are cut to 255
// and then to what they name.
constexpr FieldDef kEventDefs[]{
    {"id", MAICORD_FIELD_SNOWFLAKE(ScheduledEvent, id)},
    {"guild_id", MAICORD_FIELD_SNOWFLAKE(ScheduledEvent, guild_id)},
    {"scheduled_start_time", MAICORD_FIELD_TIMESTAMP_OR_NULL(ScheduledEvent, start_ms)},
    {"entity_metadata", MAICORD_FIELD_HOOK},
    {"channel_id", MAICORD_FIELD_SNOWFLAKE(ScheduledEvent, channel_id)},
    {"name", MAICORD_FIELD_LABEL(ScheduledEvent, name, name_bytes)},
    {"description", MAICORD_FIELD_LABEL(ScheduledEvent, description, description_bytes)},
    {"image", MAICORD_FIELD_LABEL(ScheduledEvent, image, image_bytes)},
    {"scheduled_end_time", MAICORD_FIELD_TIMESTAMP_OR_NULL(ScheduledEvent, end_ms)},
    {"status", MAICORD_FIELD_SATURATE(ScheduledEvent, status)},
    {"entity_type", MAICORD_FIELD_SATURATE(ScheduledEvent, entity)},
    {"user_count", MAICORD_ROW(field_saturate, kFieldNotify, ScheduledEvent, user_count)},
};
MAICORD_FIELD_TABLE(kEventSpec, kEventDefs, event_hook, kLenientCodes, kDepth, 1 | 2 | 4 | 8, 0, 0, 0, 16);
bool event_valid(ScheduledEvent& e) noexcept {
    if (static_cast<u8>(e.status) > static_cast<u8>(ScheduledEventStatus::canceled))
        e.status = ScheduledEventStatus::unknown;
    if (static_cast<u8>(e.entity) > static_cast<u8>(ScheduledEventEntity::external))
        e.entity = ScheduledEventEntity::unknown;
    return e.id && e.guild_id && e.start_ms;
}
bool decode_event(const JsonIndexedDocument& document, JsonValue value, ScheduledEvent* output) noexcept {
    if (value.kind != JsonValueKind::object) return false;
    ScheduledEvent decoded{};
    ObjectReader r{{&document, 0}, &kEventSpec, reinterpret_cast<u8*>(&decoded), 0};
    if (read_object(r, value) != 0 || !event_valid(decoded)) return false;
    *output = decoded;
    return true;
}
bool user_member(void* opaque, JsonString name, JsonValue value) noexcept {
    auto& u = *static_cast<ScheduledEventUser*>(opaque);
    switch (member_index<"guild_scheduled_event_id", "guild_id", "user_id">(name)) {
    case 0: json_value_to_snowflake(value, &u.event_id); break;
    case 1: json_value_to_snowflake(value, &u.guild_id); break;
    case 2: json_value_to_snowflake(value, &u.user_id); break;
    default: break;
    }
    return true;
}
bool decode_user(const JsonIndexedDocument& document, JsonValue value, ScheduledEventUser* output) noexcept {
    if (value.kind != JsonValueKind::object) return false;
    ScheduledEventUser decoded{};
    if (!json_visit_indexed_object(document, value, kDepth, user_member, &decoded).ok() ||
        !decoded.event_id)
        return false;
    *output = decoded;
    return true;
}

bool timestamp_string(ProtocolWriter& w, u64 unix_seconds) noexcept {
    char stamp[32];
    const u32 bytes = guild_admin_format_timestamp(unix_seconds, {stamp, sizeof(stamp)});
    return bytes && protocol_write(&w, '"', ConstSlice<u8>{reinterpret_cast<const u8*>(stamp), bytes}, '"');
}
u32 codepoints(const Utf8View& text, bool* valid) noexcept {
    const auto checked = utf8_validate(text);
    *valid = checked.valid;
    return checked.codepoints;
}
bool blank(Utf8View text) noexcept {
    for (u32 i = 0; i < text.bytes; ++i)
        if (!ascii_is_space(text.data[i])) return false;
    return true;
}
} // namespace

bool guild_community_operation_has_body(GuildCommunityOperation operation) noexcept {
    using Op = GuildCommunityOperation;
    return operation == Op::verification_submit || operation == Op::onboarding_submit ||
           operation == Op::onboarding_update || operation == Op::event_create ||
           operation == Op::verification_update || operation == Op::template_create ||
           operation == Op::template_update || operation == Op::discovery_metadata_update ||
           operation == Op::guild_profile_visibility;
}

bool guild_community_operation_large_reply(GuildCommunityOperation operation) noexcept {
    using Op = GuildCommunityOperation;
    // The REST client's large response path takes GET and JSON POST only; a sync or an update (PUT, PATCH) reads
    // its reply within the ordinary 256 KiB.
    return operation == Op::templates_list || operation == Op::template_create;
}

bool guild_community_request_valid(const GuildCommunityRequest& request) noexcept {
    for (const u8 reserved : request.reserved)
        if (reserved) return false;
    if (request.operation >= GuildCommunityOperation::count || !request.guild_id) return false;
    const auto op = request.operation;
    const bool event = op == GuildCommunityOperation::event_get || op == GuildCommunityOperation::event_interested ||
                       op == GuildCommunityOperation::event_uninterested ||
                       op == GuildCommunityOperation::guide_complete;
    const bool subcategory = op == GuildCommunityOperation::discovery_subcategory_add ||
                             op == GuildCommunityOperation::discovery_subcategory_remove;
    if (!subcategory && event != (request.event_id != 0)) return false;
    if (subcategory && request.event_id > 0xFFFFFFFFull) return false;
    const bool coded = op == GuildCommunityOperation::template_sync || op == GuildCommunityOperation::template_update ||
                       op == GuildCommunityOperation::template_delete;
    if (op == GuildCommunityOperation::space_hydrate) {
        // Widget ids joined by "&widget_ids=": letters, digits and that separator only.
        if (!request.code.bytes) return false;
        for (u32 i = 0; i < request.code.bytes; ++i)
            if (!ascii_is_alnum(request.code.data[i]) && request.code.data[i] != '&' && request.code.data[i] != '=' &&
                request.code.data[i] != '_')
                return false;
    } else if (coded ? !guild_template_code_valid(request.code) : (request.code.data || request.code.bytes))
        return false;
    if (!guild_community_operation_has_body(op)) return !request.body && !request.body_bytes;
    if (!request.body || request.body_bytes < 2 || request.body_bytes > kGuildCommunityMaximumBodyBytes)
        return false;
    // A JSON object: the module never forwards anything else.
    u32 first = 0, last = request.body_bytes;
    while (first < last && ascii_is_space(static_cast<char>(request.body[first]))) ++first;
    while (last > first && ascii_is_space(static_cast<char>(request.body[last - 1]))) --last;
    return last - first >= 2 && request.body[first] == '{' && request.body[last - 1] == '}';
}

namespace {
// What precedes the suffix: /api/v9/guilds/{g}, that plus /scheduled-events/{e}, or nothing.
enum class CommunityPath : u8 { guild, event, root };
// What the target ends with after the suffix.
enum class CommunityTail : u8 { none, code, event_id, guild_id, session };
struct CommunityRoute {
    u64 route_id;
    RestMethod method;
    CommunityPath path;
    CommunityTail tail;
};
constexpr CommunityRoute community_route(u64 route_id, RestMethod method, CommunityPath path = CommunityPath::guild,
                                         CommunityTail tail = CommunityTail::none) noexcept {
    return {route_id, method, path, tail};
}
// One row per GuildCommunityOperation, in its order, and its suffix in kCommunitySuffixes.
constexpr CommunityRoute kCommunityRoutes[]{
    community_route(kGuildVerificationGetRouteId, RestMethod::get),
    community_route(kGuildVerificationSubmitRouteId, RestMethod::put),
    community_route(kGuildOnboardingGetRouteId, RestMethod::get),
    community_route(kGuildOnboardingSubmitRouteId, RestMethod::post),
    community_route(kGuildEventsListRouteId, RestMethod::get),
    community_route(kGuildEventGetRouteId, RestMethod::get, CommunityPath::event),
    community_route(kGuildEventCreateRouteId, RestMethod::post),
    community_route(kGuildEventInterestRouteId, RestMethod::put, CommunityPath::event),
    community_route(kGuildEventInterestRouteId, RestMethod::delete_method, CommunityPath::event),
    community_route(kGuildEventRsvpsRouteId, RestMethod::get, CommunityPath::root, CommunityTail::guild_id),
    community_route(kGuildOnboardingSubmitRouteId, RestMethod::put),
    community_route(kGuildProfileGetRouteId, RestMethod::get),
    community_route(kGuildJoinRouteId, RestMethod::put, CommunityPath::guild, CommunityTail::session),
    community_route(kGuildVerificationUpdateRouteId, RestMethod::patch),
    community_route(kGuildTemplatesRouteId, RestMethod::get),
    community_route(kGuildTemplatesRouteId, RestMethod::post),
    community_route(kGuildTemplateRouteId, RestMethod::put, CommunityPath::guild, CommunityTail::code),
    community_route(kGuildTemplateRouteId, RestMethod::patch, CommunityPath::guild, CommunityTail::code),
    community_route(kGuildTemplateRouteId, RestMethod::delete_method, CommunityPath::guild, CommunityTail::code),
    community_route(kGuildDiscoveryRequirementsRouteId, RestMethod::get),
    community_route(kGuildDiscoveryMetadataRouteId, RestMethod::get),
    community_route(kGuildDiscoveryMetadataRouteId, RestMethod::patch),
    community_route(kDiscoveryCategoriesRouteId, RestMethod::get, CommunityPath::root),
    community_route(kGuildDiscoverySubcategoryRouteId, RestMethod::put, CommunityPath::guild, CommunityTail::event_id),
    community_route(kGuildDiscoverySubcategoryRouteId, RestMethod::delete_method, CommunityPath::guild,
                    CommunityTail::event_id),
    community_route(kGuildProfileVisibilityRouteId, RestMethod::patch),
    community_route(kGuildJoinRequestsRouteId, RestMethod::get),
    community_route(kGuildSpaceRouteId, RestMethod::get),
    community_route(kGuildSpaceHydrateRouteId, RestMethod::get, CommunityPath::guild, CommunityTail::code),
    community_route(kUserConsentRouteId, RestMethod::get, CommunityPath::root),
    community_route(kUserConsentRouteId, RestMethod::post, CommunityPath::root),
    community_route(kUserConsentRouteId, RestMethod::post, CommunityPath::root),
    community_route(kGuildGuideRouteId, RestMethod::get),
    community_route(kGuildGuideProgressRouteId, RestMethod::get),
    community_route(kGuildGuideCompleteRouteId, RestMethod::post, CommunityPath::guild, CommunityTail::event_id),
};
// Their suffixes. Joining a discoverable server from its tag is a lurker join (lurker=true); session_id names the
// Gateway session that receives the GUILD_CREATE. The official client asks in its own locale for every category.
constexpr char kCommunitySuffixes[] =
    "/member-verification?with_guild=false\0/requests/@me\0/onboarding\0/onboarding-responses\0"
    "/scheduled-events?with_user_count=true\0?with_user_count=true\0/scheduled-events\0/users/@me\0/users/@me\0"
    "/api/v9/users/@me/scheduled-events?guild_ids=\0/onboarding-responses\0/profile\0/members/@me?lurker=true\0"
    "/member-verification\0/templates\0/templates\0/templates/\0/templates/\0/templates/\0/discovery-requirements\0"
    "/discovery-metadata\0/discovery-metadata\0/api/v9/discovery/categories?locale=en-US&primary_only=false\0"
    "/discovery-categories/\0/discovery-categories/\0/profile\0/requests?status=SUBMITTED&limit=25\0/space\0"
    "/space/widgets/hydrate?widget_ids=\0/api/v9/users/@me/consent\0/api/v9/users/@me/consent\0"
    "/api/v9/users/@me/consent\0/new-member-welcome\0/new-member-actions\0/new-member-action/\0";
static_assert(sizeof(kCommunityRoutes) / sizeof(kCommunityRoutes[0]) ==
                  static_cast<usize>(GuildCommunityOperation::count) &&
              name_list_count(kCommunitySuffixes) == static_cast<usize>(GuildCommunityOperation::count));
} // namespace

GuildCommunityWriteResult guild_community_write_target(const GuildCommunityRequest& request,
                                                       Slice<u8> target, Utf8View session_id) noexcept {
    GuildCommunityWriteResult result{};
    if (!guild_community_request_valid(request) || session_id.bytes > 64) {
        result.error = GuildCommunityWriteError::invalid_input;
        return result;
    }
    for (u32 i = 0; i < session_id.bytes; ++i) {
        const char c = session_id.data[i];
        if (!ascii_is_alnum(c)) {
            result.error = GuildCommunityWriteError::invalid_input;
            return result;
        }
    }
    const auto index = static_cast<u32>(request.operation);
    const auto& r = kCommunityRoutes[index];
    const Utf8View suffix = name_list_at(kCommunitySuffixes, index);
    ProtocolWriter route{target, 0};
    bool ok = (r.path == CommunityPath::root || protocol_write(&route, "/api/v9/guilds/", request.guild_id)) &&
              (r.path != CommunityPath::event || protocol_write(&route, "/scheduled-events/", request.event_id)) &&
              protocol_write(&route, suffix);
    switch (r.tail) {
    case CommunityTail::code: ok = ok && protocol_write(&route, request.code); break;
    case CommunityTail::event_id: ok = ok && protocol_write(&route, request.event_id); break;
    case CommunityTail::guild_id: ok = ok && protocol_write(&route, request.guild_id); break;
    case CommunityTail::session:
        ok = ok && (!session_id.bytes || protocol_write(&route, "&session_id=", session_id));
        break;
    case CommunityTail::none: break;
    }
    result.method = r.method;
    result.route_id = r.route_id;
    if (!ok) {
        result.error = GuildCommunityWriteError::output_capacity;
        return result;
    }
    result.target_bytes = route.used;
    return result;
}

u32 guild_community_write_interest_body(Slice<u8> body) noexcept {
    ProtocolWriter w{body, 0};
    return protocol_write(&w, "{\"response\":1}") ? w.used : 0;
}

u32 guild_community_write_consent_body(Slice<u8> body, bool grant) noexcept {
    ProtocolWriter w{body, 0};
    return protocol_write(&w, grant ? "{\"grant\":[\"personalization\"],\"revoke\":[]}"
                                    : "{\"grant\":[],\"revoke\":[\"personalization\"]}")
               ? w.used
               : 0;
}

u32 guild_community_write_join_body(Slice<u8> body) noexcept {
    ProtocolWriter w{body, 0};
    return protocol_write(&w, "{}") ? w.used : 0;
}

u32 guild_community_write_join_context(Slice<u8> output) noexcept {
    // base64("{}"): an empty context object.
    static constexpr u8 kEmptyContext[]{'e', '3', '0', '='};
    const u32 written = rest_append_extra_header(output, 0, utf8_literal("X-Context-Properties"),
                                                 {kEmptyContext, sizeof(kEmptyContext)});
    return written == ~0u ? 0 : written;
}

GuildCommunityOutcome guild_community_classify(u16 status) noexcept {
    if (status >= 200 && status < 300) return GuildCommunityOutcome::ok;
    if (status == 404) return GuildCommunityOutcome::not_found;
    if (status == 403 || status == 401) return GuildCommunityOutcome::forbidden;
    if (status == 429) return GuildCommunityOutcome::rate_limited;
    if (status == 400) return GuildCommunityOutcome::invalid;
    return GuildCommunityOutcome::unavailable;
}

bool guild_verification_decode(Utf8View body, Slice<u32> scratch, GuildVerificationForm* output) noexcept {
    const auto s = scan(body, scratch);
    return s.ok && decode_form(s.document, output);
}

bool guild_verification_supported(const GuildVerificationForm& form) noexcept {
    if (form.truncated) return false;
    for (u32 i = 0; i < form.field_count; ++i)
        if (form.fields[i].required && form.fields[i].type == GuildVerificationFieldType::unknown)
            return false;
    return true;
}

bool guild_verification_answers_complete(const GuildVerificationForm& form,
                                         ConstSlice<GuildVerificationAnswer> answers) noexcept {
    if (answers.count < form.field_count) return false;
    for (u32 i = 0; i < form.field_count; ++i) {
        const auto& field = form.fields[i];
        const auto& answer = answers[i];
        if (!field.required) continue;
        switch (field.type) {
        case GuildVerificationFieldType::terms:
        case GuildVerificationFieldType::verification:
            if (!answer.agreed) return false;
            break;
        case GuildVerificationFieldType::text_input:
        case GuildVerificationFieldType::paragraph:
            if (!answer.answered || blank(answer.text)) return false;
            break;
        case GuildVerificationFieldType::multiple_choice:
            if (!answer.answered || answer.choice >= field.value_count) return false;
            break;
        default: return false;
        }
    }
    return true;
}

namespace {
struct SubmitPass {
    JsonValue version, fields;
    bool version_seen, fields_seen;
};
bool submit_member(void* opaque, JsonString name, JsonValue value) noexcept {
    auto& p = *static_cast<SubmitPass*>(opaque);
    switch (member_index<"version", "form_fields">(name)) {
    case 0:
        p.version = value;
        p.version_seen = true;
        break;
    case 1:
        if (value.kind == JsonValueKind::array) {
            p.fields = value;
            p.fields_seen = true;
        }
        break;
    default: break;
    }
    return true;
}
struct ResponseScan {
    bool has_response;
};
bool response_key(void* opaque, JsonString name, JsonValue) noexcept {
    if (json_string_equals_ascii(name, utf8_literal("response")))
        static_cast<ResponseScan*>(opaque)->has_response = true;
    return true;
}
} // namespace

u32 guild_verification_write_submit(Utf8View form_body, ConstSlice<GuildVerificationAnswer> answers,
                                    Slice<u32> scratch, Slice<u8> output) noexcept {
    const auto s = scan(form_body, scratch);
    if (!s.ok) return 0;
    GuildVerificationForm form;
    if (!decode_form(s.document, &form) || !guild_verification_supported(form) ||
        !guild_verification_answers_complete(form, answers))
        return 0;
    ProtocolWriter w{output, 0};
    SubmitPass pass{};
    if (!json_visit_root_object(form_body, s.document.structurals, kDepth, submit_member, &pass).ok() ||
        !pass.fields_seen)
        return 0;
    bool ok = protocol_write(&w, "{\"version\":");
    if (pass.version_seen && (pass.version.kind == JsonValueKind::string || pass.version.kind == JsonValueKind::number))
        ok = ok && protocol_write(&w, pass.version.source);
    else ok = ok && protocol_write(&w, "null");
    ok = ok && protocol_write(&w, ",\"form_fields\":[");
    struct FieldPass {
        const JsonIndexedDocument* document;
        ProtocolWriter* writer;
        ConstSlice<GuildVerificationAnswer> answers;
        u32 index;
        bool ok;
    } fields{&s.document, &w, answers, 0, ok};
    ok = ok &&
         json_visit_indexed_array(
             s.document, pass.fields, kDepth,
             +[](void* opaque, u32, JsonValue value) noexcept {
                 auto& f = *static_cast<FieldPass*>(opaque);
                 if (value.kind != JsonValueKind::object || value.source.bytes < 2) {
                     f.ok = false;
                     return false;
                 }
                 ResponseScan existing{};
                 json_visit_indexed_object(*f.document, value, kDepth, response_key, &existing);
                 // The original object minus its closing brace, then the response.
                 u32 end = value.source.bytes - 1;
                 while (end > 1 && ascii_is_space(value.source.data[end - 1])) --end;
                 const bool empty = end == 1;
                 bool ok = (f.index == 0 || protocol_write(f.writer, ',')) &&
                           protocol_write(f.writer, Utf8View{value.source.data, end});
                 const GuildVerificationAnswer answer = f.index < f.answers.count ? f.answers[f.index]
                                                                                   : GuildVerificationAnswer{};
                 struct TypePass {
                     GuildVerificationFieldType type;
                 } type{};
                 json_visit_indexed_object(*f.document, value, kDepth,
                                           +[](void* o, JsonString n, JsonValue v) noexcept {
                                               if (json_string_equals_ascii(n, utf8_literal("field_type")))
                                                   static_cast<TypePass*>(o)->type = field_type(v);
                                               return true;
                                           },
                                           &type);
                 if (!existing.has_response) {
                     ok = ok && (empty || protocol_write(f.writer, ',')) && protocol_write(f.writer, "\"response\":");
                     switch (type.type) {
                     case GuildVerificationFieldType::terms:
                     case GuildVerificationFieldType::verification:
                         ok = ok && protocol_write(f.writer, answer.agreed ? "true" : "false");
                         break;
                     case GuildVerificationFieldType::text_input:
                     case GuildVerificationFieldType::paragraph:
                         ok = ok && protocol_write(f.writer, or_null(answer.answered, json_text(answer.text)));
                         break;
                     case GuildVerificationFieldType::multiple_choice:
                         ok = ok && protocol_write(f.writer, or_null(answer.answered, answer.choice));
                         break;
                     default:
                         ok = ok && protocol_write(f.writer, "null");
                         break;
                     }
                 }
                 ok = ok && protocol_write(f.writer, '}');
                 ++f.index;
                 f.ok = f.ok && ok;
                 return ok;
             },
             &fields)
             .ok() &&
         fields.ok;
    ok = ok && protocol_write(&w, "]}");
    return ok ? w.used : 0;
}

GuildApplicationStatus guild_verification_decode_status(Utf8View body, Slice<u32> scratch) noexcept {
    const auto s = scan(body, scratch);
    if (!s.ok) return GuildApplicationStatus::unknown;
    GuildApplicationStatus status = GuildApplicationStatus::unknown;
    json_visit_root_object(body, s.document.structurals, kDepth,
                           +[](void* opaque, JsonString name, JsonValue value) noexcept {
                               JsonString text{};
                               if (!json_string_equals_ascii(name, utf8_literal("application_status")) ||
                                   !json_value_as_string(value, &text))
                                   return true;
                               auto& out = *static_cast<GuildApplicationStatus*>(opaque);
                               static constexpr GuildApplicationStatus kStatuses[]{
                                   GuildApplicationStatus::approved, GuildApplicationStatus::submitted,
                                   GuildApplicationStatus::rejected, GuildApplicationStatus::started,
                                   GuildApplicationStatus::unknown};
                               out = kStatuses[member_index<"APPROVED", "SUBMITTED", "REJECTED", "STARTED">(text)];
                               return true;
                           },
                           &status);
    return status;
}

bool guild_onboarding_decode(Utf8View body, Slice<u32> scratch, GuildOnboarding* output) noexcept {
    const auto s = scan(body, scratch);
    if (!s.ok) return false;
    auto& o = *output;
    reset_value(&o);
    OnboardingPass pass{};
    pass.document = s.document;
    pass.onboarding = &o;
    pass.bank = {o.text, kGuildOnboardingTextBytes, &o.text_used, &o.truncated};
    if (!json_visit_root_object(body, s.document.structurals, kDepth, onboarding_member, &pass).ok())
        return false;
    if (pass.prompts_seen && !json_visit_indexed_array(s.document, pass.prompts, kDepth, onboarding_prompt, &pass).ok())
        return false;
    if (pass.responses_seen && pass.responses.kind == JsonValueKind::array &&
        !json_visit_indexed_array(s.document, pass.responses, kDepth, onboarding_response, &pass).ok())
        return false;
    if (pass.prompts_seen_map.kind == JsonValueKind::object)
        json_visit_indexed_object(s.document, pass.prompts_seen_map, kDepth, seen_member<true>, &pass);
    if (pass.responses_seen_map.kind == JsonValueKind::object)
        json_visit_indexed_object(s.document, pass.responses_seen_map, kDepth, seen_member<false>, &pass);
    return true;
}

bool guild_guide_decode(Utf8View body, Slice<u32> scratch, GuildGuide* output) noexcept {
    const auto s = scan(body, scratch);
    if (!s.ok) return false;
    auto& g = *output;
    reset_value(&g);
    GuidePass pass{};
    pass.document = s.document;
    pass.guide = &g;
    pass.bank = {g.text, kGuildGuideTextBytes, &g.text_used, &g.truncated};
    return json_visit_root_object(body, s.document.structurals, kDepth, guide_member, &pass).ok();
}

bool guild_guide_decode_progress(Utf8View body, Slice<u32> scratch, GuildGuide* guide) noexcept {
    const auto s = scan(body, scratch);
    if (!s.ok) return false;
    GuidePass pass{};
    pass.document = s.document;
    pass.guide = guide;
    for (u32 i = 0; i < guide->action_count; ++i) guide->actions[i].completed = false;
    return json_visit_root_object(body, s.document.structurals, kDepth, progress_root, &pass).ok();
}

u32 guild_onboarding_flow_prompts(const GuildOnboarding& onboarding, Slice<u16> output) noexcept {
    u32 count = 0;
    for (u32 i = 0; i < onboarding.prompt_count; ++i) {
        const auto& prompt = onboarding.prompts[i];
        if (!prompt.in_onboarding || !prompt.option_count) continue;
        if (output.data && count < output.count) output[count] = static_cast<u16>(i);
        ++count;
    }
    return count;
}

bool guild_onboarding_toggle(GuildOnboarding* onboarding, u32 prompt_index, u32 option_index) noexcept {
    if (prompt_index >= onboarding->prompt_count) return false;
    const auto& prompt = onboarding->prompts[prompt_index];
    if (option_index >= prompt.option_count) return false;
    auto* options = onboarding->options + prompt.first_option;
    const bool selected = !options[option_index].selected;
    if (prompt.single_select && selected)
        for (u32 i = 0; i < prompt.option_count; ++i)
            options[i].selected = false;
    options[option_index].selected = options[option_index].picked = selected;
    return true;
}

bool guild_onboarding_prompt_answered(const GuildOnboarding& onboarding, u32 prompt_index) noexcept {
    if (prompt_index >= onboarding.prompt_count) return false;
    const auto& prompt = onboarding.prompts[prompt_index];
    for (u32 i = 0; i < prompt.option_count; ++i)
        if (onboarding.options[prompt.first_option + i].selected) return true;
    return false;
}

u32 guild_onboarding_write_responses(const GuildOnboarding& onboarding, u64 seen_ms, Slice<u8> output,
                                     bool editing) noexcept {
    if (onboarding.truncated) return 0;
    ProtocolWriter w{output, 0};
    bool ok = protocol_write(&w, "{\"onboarding_responses\":[");
    bool first = true;
    for (u32 i = 0; ok && i < onboarding.prompt_count; ++i) {
        const auto& prompt = onboarding.prompts[i];
        if (!editing && !prompt.in_onboarding) continue;
        for (u32 o = 0; ok && o < prompt.option_count; ++o) {
            const auto& option = onboarding.options[prompt.first_option + o];
            if (!option.selected) continue;
            ok = (first || protocol_write(&w, ',')) && protocol_write(&w, snowflake_text(option.id));
            first = false;
        }
    }
    ok = ok && protocol_write(&w, "],\"onboarding_prompts_seen\":{");
    first = true;
    for (u32 i = 0; ok && i < onboarding.prompt_count; ++i) {
        const auto& prompt = onboarding.prompts[i];
        if (!editing && !prompt.in_onboarding) continue;
        ok = (first || protocol_write(&w, ',')) && protocol_write(&w, snowflake_text(prompt.id), ':', seen_ms);
        first = false;
    }
    ok = ok && protocol_write(&w, "},\"onboarding_responses_seen\":{");
    first = true;
    for (u32 i = 0; ok && i < onboarding.prompt_count; ++i) {
        const auto& prompt = onboarding.prompts[i];
        if (!editing && !prompt.in_onboarding) continue;
        for (u32 o = 0; ok && o < prompt.option_count; ++o) {
            ok = (first || protocol_write(&w, ',')) &&
                 protocol_write(&w, snowflake_text(onboarding.options[prompt.first_option + o].id), ':', seen_ms);
            first = false;
        }
    }
    ok = ok && protocol_write(&w, "}}");
    return ok ? w.used : 0;
}

bool scheduled_event_decode(const Utf8View& object, const Slice<u32>& scratch,
                            ScheduledEvent* output) noexcept {
    const auto s = scan(object, scratch);
    if (!s.ok) return false;
    ScheduledEvent decoded{};
    ObjectReader r{{&s.document, 0}, &kEventSpec, reinterpret_cast<u8*>(&decoded), 0};
    if (!json_visit_root_object(object, s.document.structurals, kDepth, read_member, &r).ok() ||
        !event_valid(decoded))
        return false;
    *output = decoded;
    return true;
}

namespace {
template <typename Item, bool (*Decode)(const JsonIndexedDocument&, JsonValue, Item*) noexcept>
u32 decode_array(Utf8View array, Slice<u32> scratch, bool (*visitor)(void*, const Item&) noexcept,
                 void* context) noexcept {
    const auto s = scan(array, scratch);
    if (!s.ok || !visitor) return ~0u;
    struct Pass {
        const JsonIndexedDocument* document;
        bool (*visitor)(void*, const Item&) noexcept;
        void* context;
        u32 count;
    } pass{&s.document, visitor, context, 0};
    const auto read = json_visit_root_array(
        array, s.document.structurals, kDepth,
        +[](void* opaque, u32, JsonValue value) noexcept {
            auto& p = *static_cast<Pass*>(opaque);
            Item item{};
            if (Decode(*p.document, value, &item)) {
                ++p.count;
                return p.visitor(p.context, item);
            }
            return true;
        },
        &pass);
    return read.ok() ? pass.count : ~0u;
}
} // namespace

u32 scheduled_event_decode_list(Utf8View array, Slice<u32> scratch, ScheduledEventVisitor visitor,
                                void* context) noexcept {
    return decode_array<ScheduledEvent, decode_event>(array, scratch, visitor, context);
}

bool scheduled_event_decode_user(Utf8View object, Slice<u32> scratch, ScheduledEventUser* output) noexcept {
    const auto s = scan(object, scratch);
    if (!s.ok) return false;
    ScheduledEventUser decoded{};
    if (!json_visit_root_object(object, s.document.structurals, kDepth, user_member, &decoded).ok() ||
        !decoded.event_id)
        return false;
    *output = decoded;
    return true;
}

u32 scheduled_event_decode_users(Utf8View array, Slice<u32> scratch, ScheduledEventUserVisitor visitor,
                                 void* context) noexcept {
    return decode_array<ScheduledEventUser, decode_user>(array, scratch, visitor, context);
}

ScheduledEventCreateError scheduled_event_create_validate(const ScheduledEventCreate& create,
                                                          u64 now_unix_seconds) noexcept {
    bool valid = false;
    const u32 name = codepoints(create.name, &valid);
    if (!valid || !name || name > kScheduledEventNameMaximum || blank(create.name))
        return ScheduledEventCreateError::name;
    const u32 description = codepoints(create.description, &valid);
    if (!valid || description > kScheduledEventDescriptionMaximum)
        return ScheduledEventCreateError::description;
    if (create.entity == ScheduledEventEntity::external) {
        const u32 location = codepoints(create.location, &valid);
        if (!valid || !location || location > kScheduledEventLocationMaximum || blank(create.location))
            return ScheduledEventCreateError::location;
    } else if (create.entity == ScheduledEventEntity::stage || create.entity == ScheduledEventEntity::voice) {
        if (!create.channel_id) return ScheduledEventCreateError::channel;
    } else {
        return ScheduledEventCreateError::channel;
    }
    if (create.start_unix_seconds <= now_unix_seconds) return ScheduledEventCreateError::start;
    if ((create.entity == ScheduledEventEntity::external && !create.end_unix_seconds) ||
        (create.end_unix_seconds && create.end_unix_seconds <= create.start_unix_seconds))
        return ScheduledEventCreateError::end;
    return ScheduledEventCreateError::none;
}

u32 scheduled_event_write_create(const ScheduledEventCreate& create, Slice<u8> output) noexcept {
    if (scheduled_event_create_validate(create, 0) != ScheduledEventCreateError::none) return 0;
    ProtocolWriter w{output, 0};
    bool ok = protocol_write(&w, "{\"name\":", json_text(create.name), ",\"description\":",
                             or_null(create.description.bytes && !blank(create.description),
                                     json_text(create.description)),
                             ",\"privacy_level\":2,\"scheduled_start_time\":") &&
              timestamp_string(w, create.start_unix_seconds) && protocol_write(&w, ",\"scheduled_end_time\":") &&
              (create.end_unix_seconds ? timestamp_string(w, create.end_unix_seconds) : protocol_write(&w, "null")) &&
              protocol_write(&w, ",\"entity_type\":", static_cast<u64>(create.entity));
    if (create.entity == ScheduledEventEntity::external)
        ok = ok && protocol_write(&w, ",\"channel_id\":null,\"entity_metadata\":{\"location\":",
                                  json_text(create.location), '}');
    else
        ok = ok && protocol_write(&w, ",\"channel_id\":", snowflake_text(create.channel_id),
                                  ",\"entity_metadata\":null");
    ok = ok && protocol_write(&w, '}');
    return ok ? w.used : 0;
}

u32 scheduled_event_write_link(u64 guild_id, u64 event_id, Slice<char> output) noexcept {
    if (!guild_id || !event_id) return 0;
    ProtocolWriter w{{reinterpret_cast<u8*>(output.data), output.count}, 0};
    const bool ok = protocol_write(&w, "https://discord.com/events/", guild_id, '/', event_id);
    return ok ? w.used : 0;
}

namespace {
struct ProfileActivity;
// The profile read, and the game_activity members kept until the games are known.
struct ProfileReader : ObjectReader {
    ProfileActivity* activity;
};
// "#rrggbb" (the brand colour form) or a number; ~0u otherwise.
u32 profile_color(JsonValue value) noexcept {
    u64 number = 0;
    if (json_value_to_u64(value, &number)) return number <= 0xFFFFFF ? static_cast<u32>(number) : ~0u;
    char text[16];
    const u32 bytes = decode_text(value, text, sizeof(text));
    u32 color = 0;
    return bytes == 7 && text[0] == '#' && color_hex_parse_rgb24({text, 7}, &color) ? color : ~0u;
}
bool visit_profile_feature(void* context, u32, JsonValue feature) noexcept {
    static constexpr u32 bits[]{guild_profile_discoverable, guild_profile_tags, guild_profile_community,
                                guild_profile_verified, guild_profile_partnered, guild_profile_verification_gate,
                                guild_profile_manual_approval};
    JsonString text{};
    if (!json_value_as_string(feature, &text)) return true;
    const u32 known = member_index<"DISCOVERABLE", "GUILD_TAGS", "COMMUNITY", "VERIFIED", "PARTNERED",
                                   "MEMBER_VERIFICATION_GATE_ENABLED", "MEMBER_VERIFICATION_MANUAL_APPROVAL">(text);
    if (known < 7) *static_cast<u32*>(context) |= bits[known];
    return true;
}
struct ProfileTraitItem {
    GuildProfileTrait trait;
    u64 position;
    bool positioned;
};
bool visit_profile_trait_member(void* context, JsonString key, JsonValue value) noexcept {
    auto& e = *static_cast<ProfileTraitItem*>(context);
    switch (member_index<"label", "position", "emoji_id", "emoji_name", "emoji_animated">(key)) {
    case 0: e.trait.label_bytes = static_cast<u8>(decode_text(value, e.trait.label, kGuildProfileTraitBytes)); break;
    case 1: e.positioned = json_value_to_u64(value, &e.position); break;
    case 2: json_value_to_nullable_snowflake(value, &e.trait.emoji_id); break;
    case 3:
        e.trait.emoji_name_bytes = static_cast<u8>(decode_text(value, e.trait.emoji_name, kGuildProfileEmojiNameBytes));
        break;
    case 4: json_value_to_bool(value, &e.trait.emoji_animated); break;
    default: break;
    }
    return true;
}
struct ProfileTraits {
    const JsonIndexedDocument* document;
    GuildProfileTrait slots[kGuildProfileTraits];
};
bool visit_profile_trait(void* context, u32, JsonValue item) noexcept {
    auto& t = *static_cast<ProfileTraits*>(context);
    if (item.kind != JsonValueKind::object) return true;
    ProfileTraitItem entry{};
    json_visit_indexed_object(*t.document, item, kDepth, visit_profile_trait_member, &entry);
    if (entry.positioned && entry.position < kGuildProfileTraits && entry.trait.label_bytes)
        t.slots[entry.position] = entry.trait;
    return true;
}
bool visit_profile_game_id(void* context, u32, JsonValue item) noexcept {
    auto& o = *static_cast<GuildProfile*>(context);
    u64 id = 0;
    if (o.game_count < kGuildProfileGames && json_value_to_snowflake(item, &id) && id)
        o.games[o.game_count++] = {id, 0, 0};
    return true;
}
// game_activity: {"<application id>": {activity_level, activity_score}}, kept until the ids are known.
struct ProfileActivity {
    const JsonIndexedDocument* document;
    GuildProfileGame entries[kGuildProfileGames];
    u32 count;
};
bool visit_profile_activity_member(void* context, JsonString key, JsonValue value) noexcept {
    auto& game = *static_cast<GuildProfileGame*>(context);
    u64 number = 0;
    switch (member_index<"activity_level", "activity_score">(key)) {
    case 0:
        if (json_value_to_u64(value, &number)) game.level = static_cast<u8>(minimum<u64>(number, 255));
        break;
    case 1:
        if (json_value_to_u64(value, &number))
            game.score = static_cast<u32>(minimum<u64>(number, 0xFFFFFFFFull));
        break;
    default: break;
    }
    return true;
}
bool visit_profile_activity(void* context, JsonString key, JsonValue value) noexcept {
    auto& a = *static_cast<ProfileActivity*>(context);
    GuildProfileGame game{};
    if (a.count >= kGuildProfileGames || value.kind != JsonValueKind::object || !decimal_parse(key.encoded, &game.id))
        return true;
    json_visit_indexed_object(*a.document, value, kDepth, visit_profile_activity_member, &game);
    a.entries[a.count++] = game;
    return true;
}
// The members that need more than a copy: the brand colour, the features, the traits, the games and their activity.
bool profile_hook(ObjectReader& r, u32 index, const JsonValue& value) noexcept {
    auto& o = *reinterpret_cast<GuildProfile*>(r.base);
    const bool array = value.kind == JsonValueKind::array;
    switch (index) {
    case 9: {
        const u32 color = profile_color(value);
        o.has_brand_color = color != ~0u;
        o.brand_color = o.has_brand_color ? color : 0;
        break;
    }
    case 10:
        if (array) json_visit_indexed_array(*r.document, value, kDepth, visit_profile_feature, &o.features);
        break;
    case 11:
        if (array) {
            // Up to five {label, position}, laid out by position.
            ProfileTraits traits{r.document, {}};
            json_visit_indexed_array(*r.document, value, kDepth, visit_profile_trait, &traits);
            o.trait_count = 0;
            for (const auto& slot : traits.slots)
                if (slot.label_bytes) o.traits[o.trait_count++] = slot;
        }
        break;
    case 14:
        o.game_count = 0;
        if (array) json_visit_indexed_array(*r.document, value, kDepth, visit_profile_game_id, &o);
        break;
    default: {
        auto* activity = static_cast<ProfileReader&>(r).activity;
        if (value.kind == JsonValueKind::object) {
            activity->count = 0;
            json_visit_indexed_object(*r.document, value, kDepth, visit_profile_activity, activity);
        }
        break;
    }
    }
    return true;
}
// A member that does not fit is passed over; text reads up to 4096 bytes.
constexpr FieldDef kProfileDefs[]{
    {"id", MAICORD_FIELD_SNOWFLAKE(GuildProfile, id)},
    {"name", MAICORD_FIELD_LABEL(GuildProfile, name, name_bytes)},
    {"description", MAICORD_FIELD_LABEL(GuildProfile, description, description_bytes)},
    {"icon_hash", MAICORD_FIELD_LABEL(GuildProfile, icon, icon_bytes)},
    {"custom_banner_hash", MAICORD_FIELD_LABEL(GuildProfile, banner, banner_bytes)},
    {"badge_hash", MAICORD_FIELD_LABEL(GuildProfile, badge, badge_bytes)},
    {"tag", MAICORD_FIELD_LABEL(GuildProfile, tag, tag_bytes)},
    {"online_count", MAICORD_FIELD_SATURATE(GuildProfile, online_count)},
    {"member_count", MAICORD_FIELD_SATURATE(GuildProfile, member_count)},
    {"brand_color_primary", MAICORD_FIELD_HOOK},
    {"features", MAICORD_FIELD_HOOK},
    {"traits", MAICORD_FIELD_HOOK},
    {"premium_subscription_count", MAICORD_FIELD_SATURATE(GuildProfile, premium_subscription_count)},
    {"premium_tier", MAICORD_FIELD_SATURATE(GuildProfile, premium_tier)},
    {"game_application_ids", MAICORD_FIELD_HOOK},
    {"game_activity", MAICORD_FIELD_HOOK},
};
MAICORD_FIELD_TABLE(kProfileSpec, kProfileDefs, profile_hook, kLenientCodes, kDepth, 0, 0, 0, 0, 16);
} // namespace

bool guild_profile_decode(Utf8View body, Slice<u32> scratch, GuildProfile* output) noexcept {
    reset_value(output);
    const auto scanned = scan(body, scratch);
    if (!scanned.ok) return false;
    ProfileActivity activity{&scanned.document, {}, 0};
    ProfileReader reader{{{&scanned.document, 0}, &kProfileSpec, reinterpret_cast<u8*>(output), 0}, &activity};
    const bool read = json_visit_root_object(body, scanned.document.structurals, kDepth, read_member, &reader).ok();
    // A boost level is 0-3.
    output->premium_tier = minimum<u8>(output->premium_tier, 3);
    if (!read) return false;
    // The games by activity score, highest first; a stable insertion sort keeps equal scores in their order.
    auto& games = output->games;
    for (u32 i = 0; i < output->game_count; ++i)
        for (u32 k = 0; k < activity.count; ++k)
            if (activity.entries[k].id == games[i].id) {
                games[i].score = activity.entries[k].score;
                games[i].level = activity.entries[k].level;
            }
    for (u32 i = 1; i < output->game_count; ++i) {
        const GuildProfileGame game = games[i];
        u32 at = i;
        for (; at > 0 && games[at - 1].score < game.score; --at) games[at] = games[at - 1];
        games[at] = game;
    }
    return output->id && output->name_bytes;
}

namespace {
using protocol_detail::ItemReader;
using protocol_detail::ObjectSpec;
using protocol_detail::read_item;
constexpr FieldDef kSpacePositionDefs[]{{"column", MAICORD_FIELD_SATURATE(GuildSpaceWidget, column)},
                                        {"order", MAICORD_FIELD_SATURATE(GuildSpaceWidget, order)}};
MAICORD_FIELD_TABLE(kSpacePositionSpec, kSpacePositionDefs, nullptr, kLenientCodes, kDepth);
// An Image & Text widget's text is up to 500 characters: it reads up to 2048 bytes.
constexpr FieldDef kSpaceConfigDefs[]{{"title", MAICORD_FIELD_LABEL(GuildSpaceWidget, title, title_bytes)},
                                      {"text", MAICORD_FIELD_LABEL(GuildSpaceWidget, text, text_bytes)}};
MAICORD_FIELD_TABLE(kSpaceConfigSpec, kSpaceConfigDefs, nullptr, kLenientCodes, kDepth, 0, 0, 0, 0, 8);
// position and config are objects read into the same widget.
bool space_widget_hook(ObjectReader& r, u32 index, const JsonValue& value) noexcept {
    if (value.kind != JsonValueKind::object) return true;
    const ObjectSpec* spec = index == 5 ? static_cast<const ObjectSpec*>(&kSpacePositionSpec) : &kSpaceConfigSpec;
    ObjectReader inner{{r.document, 0}, spec, r.base, 0};
    return read_object(inner, value) == 0;
}
constexpr FieldDef kSpaceWidgetDefs[]{
    {"id", MAICORD_FIELD_LABEL(GuildSpaceWidget, id, id_bytes)},
    {"type", MAICORD_FIELD_LABEL(GuildSpaceWidget, kind, kind_bytes)},
    {"default_title", MAICORD_FIELD_LABEL(GuildSpaceWidget, default_title, default_title_bytes)},
    {"requires_hydration", MAICORD_FIELD_BOOL(GuildSpaceWidget, hydrate)},
    {"locked", MAICORD_FIELD_BOOL(GuildSpaceWidget, locked)},
    {"position", MAICORD_FIELD_HOOK},
    {"config", MAICORD_FIELD_HOOK},
};
MAICORD_FIELD_TABLE(kSpaceWidgetSpec, kSpaceWidgetDefs, space_widget_hook, kLenientCodes, kDepth, 1,
                    sizeof(GuildSpaceWidget));

// application_ids: the games played, the last one first (the official client shows three icons, or two and a count).
bool space_leader_hook(ObjectReader& r, u32, const JsonValue& value) noexcept {
    auto& leader = *reinterpret_cast<GuildSpaceLeader*>(r.base);
    u32 count = 0;
    if (value.kind == JsonValueKind::array)
        snowflake_string_array(*r.document, value, leader.games, kGuildSpaceLeaderGames, &count);
    leader.game_count = static_cast<u8>(minimum(count, kGuildSpaceLeaderGames));
    return true;
}
constexpr FieldDef kSpaceLeaderDefs[]{
    {"user_id", MAICORD_FIELD_SNOWFLAKE(GuildSpaceLeader, user_id)},
    {"rank", MAICORD_FIELD_SATURATE(GuildSpaceLeader, rank)},
    {"value", MAICORD_FIELD_SATURATE(GuildSpaceLeader, value)},
    {"time_played_seconds", MAICORD_FIELD_SATURATE(GuildSpaceLeader, seconds)},
    {"application_ids", MAICORD_FIELD_HOOK},
    {"application_count", MAICORD_FIELD_SATURATE(GuildSpaceLeader, game_total)},
};
MAICORD_FIELD_TABLE(kSpaceLeaderSpec, kSpaceLeaderDefs, space_leader_hook, kLenientCodes, kDepth, 1,
                    sizeof(GuildSpaceLeader));
constexpr FieldDef kSpaceGameDefs[]{{"application_id", MAICORD_FIELD_SNOWFLAKE(GuildSpaceGame, id)},
                                    {"total_users", MAICORD_FIELD_SATURATE(GuildSpaceGame, players)}};
MAICORD_FIELD_TABLE(kSpaceGameSpec, kSpaceGameDefs, nullptr, kLenientCodes, kDepth, 1, sizeof(GuildSpaceGame));
// The lists of a leaderboard (entries) and of popular games (games, user_ids).
bool space_data_hook(ObjectReader& r, u32 index, const JsonValue& value) noexcept {
    auto& d = *reinterpret_cast<GuildSpaceData*>(r.base);
    if (value.kind != JsonValueKind::array) return true;
    if (index == 4) {
        u32 count = 0;
        snowflake_string_array(*r.document, value, d.players, kGuildSpacePlayers, &count);
        d.player_count = static_cast<u8>(minimum(count, kGuildSpacePlayers));
        return true;
    }
    const bool leaders = index == 2;
    ItemReader items{{r.document, 0}, leaders ? static_cast<const ObjectSpec*>(&kSpaceLeaderSpec) : &kSpaceGameSpec,
                     leaders ? reinterpret_cast<u8*>(d.leaders) : reinterpret_cast<u8*>(d.games),
                     leaders ? kGuildSpaceLeaders : kGuildSpaceGames, 0};
    json_visit_indexed_array(*r.document, value, kDepth, read_item, &items);
    (leaders ? d.leader_count : d.game_count) = static_cast<u8>(items.count);
    return true;
}
constexpr FieldDef kSpaceDataDefs[]{
    {"stat", MAICORD_FIELD_SATURATE(GuildSpaceData, stat)},
    {"week_start_ts", MAICORD_FIELD_SATURATE(GuildSpaceData, week_start)},
    {"entries", MAICORD_FIELD_HOOK},
    {"games", MAICORD_FIELD_HOOK},
    {"user_ids", MAICORD_FIELD_HOOK},
    {"total_users", MAICORD_FIELD_SATURATE(GuildSpaceData, total_users)},
    {"total_games", MAICORD_FIELD_SATURATE(GuildSpaceData, total_games)},
    {"next_stat", MAICORD_FIELD_SATURATE(GuildSpaceData, next_stat)},
    {"computed_at", MAICORD_FIELD_TIMESTAMP(GuildSpaceData, computed_ms)},
};
MAICORD_FIELD_TABLE(kSpaceDataSpec, kSpaceDataDefs, space_data_hook, kLenientCodes, kDepth);

struct SpaceRead {
    const JsonIndexedDocument* document;
    GuildSpace* space;
    bool hydrate, widgets;
};
// One hydrated widget, {"id","data"}: its data goes to the space's widget with that id.
struct SpaceItem {
    JsonValue id, data;
};
bool space_item_member(void* context, JsonString name, JsonValue value) noexcept {
    auto& item = *static_cast<SpaceItem*>(context);
    const u32 index = member_index<"id", "data">(name);
    if (index < 2) (index ? item.data : item.id) = value;
    return true;
}
bool space_hydrated(void* context, u32, JsonValue value) noexcept {
    auto& s = *static_cast<SpaceRead*>(context);
    SpaceItem item{};
    char id[kGuildSpaceIdBytes];
    if (value.kind != JsonValueKind::object ||
        !json_visit_indexed_object(*s.document, value, kDepth, space_item_member, &item).ok() ||
        item.data.kind != JsonValueKind::object)
        return true;
    const u32 id_bytes = decode_text(item.id, id, sizeof(id));
    for (u32 i = 0; i < s.space->count; ++i) {
        const auto& widget = s.space->widgets[i];
        if (!id_bytes || widget.id_bytes != id_bytes || !bytes_equal(widget.id, id, id_bytes)) continue;
        auto& data = s.space->data[i];
        reset_value(&data);
        ObjectReader reader{{s.document, 0}, &kSpaceDataSpec, reinterpret_cast<u8*>(&data), 0};
        data.ready = read_object(reader, item.data) == 0;
    }
    return true;
}
constexpr FieldDef kSpaceHeaderDefs[]{{"custom_banner_hash", MAICORD_FIELD_LABEL(GuildSpace, banner, banner_bytes)}};
MAICORD_FIELD_TABLE(kSpaceHeaderSpec, kSpaceHeaderDefs, nullptr, kLenientCodes, kDepth);
bool space_root(void* context, JsonString name, JsonValue value) noexcept {
    auto& s = *static_cast<SpaceRead*>(context);
    // header: the hub's own banner (custom_banner_hash).
    if (!s.hydrate && value.kind == JsonValueKind::object && json_string_equals_ascii(name, utf8_literal("header"))) {
        ObjectReader reader{{s.document, 0}, &kSpaceHeaderSpec, reinterpret_cast<u8*>(s.space), 0};
        read_object(reader, value);
    }
    if (!json_string_equals_ascii(name, utf8_literal("widgets")) || value.kind != JsonValueKind::array)
        return true;
    s.widgets = true;
    if (s.hydrate) return json_visit_indexed_array(*s.document, value, kDepth, space_hydrated, &s).ok();
    ItemReader items{{s.document, 0}, &kSpaceWidgetSpec, reinterpret_cast<u8*>(s.space->widgets),
                     kGuildSpaceWidgets, 0};
    // A space holds a few widgets: those past the capacity are left out.
    json_visit_indexed_array(*s.document, value, kDepth, read_item, &items);
    s.space->count = items.count;
    return true;
}
bool space_read(Utf8View body, Slice<u32> scratch, GuildSpace* space, bool hydrate) noexcept {
    const auto scanned = scan(body, scratch);
    SpaceRead s{&scanned.document, space, hydrate, false};
    return scanned.ok &&
           json_visit_root_object(body, scanned.document.structurals, kDepth, space_root, &s).ok() && s.widgets;
}
} // namespace

bool guild_space_decode(Utf8View body, Slice<u32> scratch, GuildSpace* output) noexcept {
    reset_value(output);
    if (!space_read(body, scratch, output, false)) return false;
    auto& w = output->widgets;
    for (u32 i = 0; i < output->count; ++i) {
        const u32 kind = member_index<"leaderboard", "popular_games", "image_text">(
            JsonString{{w[i].kind, w[i].kind_bytes}, 0, false});
        w[i].type = kind < 3 ? static_cast<GuildSpaceWidgetType>(kind + 1) : GuildSpaceWidgetType::other;
    }
    // The main column (0), then the side column, each by order; a stable insertion sort.
    for (u32 i = 1; i < output->count; ++i) {
        const GuildSpaceWidget widget = w[i];
        const u32 key = static_cast<u32>(widget.column) << 16 | widget.order;
        u32 at = i;
        for (; at > 0 && (static_cast<u32>(w[at - 1].column) << 16 | w[at - 1].order) > key; --at)
            w[at] = w[at - 1];
        w[at] = widget;
    }
    return true;
}

bool guild_space_hydrate_decode(Utf8View body, Slice<u32> scratch, GuildSpace* space) noexcept {
    return space_read(body, scratch, space, true);
}

} // namespace maicord
