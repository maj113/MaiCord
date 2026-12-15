// The chat requests of src/app/chat: each reaches the transport with the official client's exact target, method,
// route and body, and the answers decode. One entry each.
#include "maicord/app/chat/account_private_channel.hpp"
#include "maicord/core/memory.hpp"
#include "maicord/core/win32_kernel.hpp"
#include "maicord/app/chat/account_preload_messages.hpp"
#include "maicord/model/chat/private_preview.hpp"
#include "maicord/app/chat/account_saved_messages.hpp"
#include "../../support/rest_submit_hook.hpp"
#include "../../support/test_check.hpp"

namespace maicord {
namespace private_channel_account_test {
RestCapture capture;
bool target(Utf8View expected) noexcept {
    return utf8_equal({reinterpret_cast<const char*>(capture.target), capture.target_bytes}, expected);
}
bool body(Utf8View expected) noexcept {
    return utf8_equal({reinterpret_cast<const char*>(capture.body), capture.body_bytes}, expected);
}
bool route(RestMethod method, u64 major_key) noexcept {
    return capture.route.method == method && capture.route.major_key == major_key &&
           capture.route.major == (major_key ? RestMajorParameter::channel : RestMajorParameter::none);
}
PrivateChannelActionRequest action(PrivateChannelActionKind kind, u64 channel = 10, u64 user = 0) noexcept {
    PrivateChannelActionRequest request{};
    request.kind = kind;
    request.channel_id = channel;
    request.user_id = user;
    return request;
}
void transport() noexcept {
    RestClient details{};
    auto create = action(PrivateChannelActionKind::create, 0);
    create.recipients[0] = 2;
    create.recipients[1] = 3;
    create.recipient_count = 2;
    // Opening a private channel: POST /users/@me/channels {recipients:[ids]}.
    check(account_private_channel_submit(&details, &create, 101).ok() && capture.safe && capture.client == &details &&
              capture.request_id == 101 && capture.json && target(utf8_literal("/api/v9/users/@me/channels")) &&
              body(utf8_literal(R"({"recipients":["2","3"]})")) && route(RestMethod::post, 0),
          "private channel: group create posts the recipient list in the shared DM bucket");
    create.recipients[0] = 7;
    create.recipient_count = 1;
    check(account_private_channel_submit(&details, &create, 102).ok() && body(utf8_literal(R"({"recipients":["7"]})")),
          "private channel: a single recipient creates or returns the one-to-one DM");
    auto add = action(PrivateChannelActionKind::add_recipient, 10, 4);
    check(account_private_channel_submit(&details, &add, 103).ok() && capture.safe && !capture.json &&
              !capture.body_bytes && target(utf8_literal("/api/v9/channels/10/recipients/4")) &&
              route(RestMethod::put, 10),
          "private channel: add people is a bodyless PUT on the channel recipient");
    auto remove = action(PrivateChannelActionKind::remove_recipient, 10, 4);
    check(account_private_channel_submit(&details, &remove, 104).ok() && !capture.body_bytes &&
              target(utf8_literal("/api/v9/channels/10/recipients/4")) &&
              route(RestMethod::delete_method, 10),
          "private channel: remove from group is a DELETE on the same recipient");
    auto rename = action(PrivateChannelActionKind::rename);
    const auto name = utf8_literal("Weekend \"plans\" 🎉");
    copy_bytes(rename.name, name.data, name.bytes);
    rename.name_bytes = static_cast<u16>(name.bytes);
    check(account_private_channel_submit(&details, &rename, 105).ok() && capture.json &&
              target(utf8_literal("/api/v9/channels/10")) &&
              body(utf8_literal(R"({"name":"Weekend \"plans\" 🎉"})")) && route(RestMethod::patch, 10),
          "private channel: rename PATCHes an escaped name");
    rename.name_bytes = 0;
    check(account_private_channel_submit(&details, &rename, 106).ok() && body(utf8_literal(R"({"name":""})")),
          "private channel: an empty name clears the custom group name");
    auto leave = action(PrivateChannelActionKind::leave);
    check(account_private_channel_submit(&details, &leave, 107).ok() &&
              target(utf8_literal("/api/v9/channels/10?silent=false")) && !capture.body_bytes &&
              route(RestMethod::delete_method, 10),
          "private channel: leave announces the departure by default");
    leave.silent = true;
    check(account_private_channel_submit(&details, &leave, 108).ok() &&
              target(utf8_literal("/api/v9/channels/10?silent=true")),
          "private channel: silent leave sets the silent query");
    auto ring = action(PrivateChannelActionKind::ring);
    check(account_private_channel_submit(&details, &ring, 109).ok() && capture.json &&
              target(utf8_literal("/api/v9/channels/10/call/ring")) && body(utf8_literal(R"({"recipients":null})")),
          "private channel: ring without recipients rings everyone");
    auto stop = action(PrivateChannelActionKind::stop_ringing);
    check(account_private_channel_submit(&details, &stop, 110).ok() &&
              target(utf8_literal("/api/v9/channels/10/call/stop-ringing")) && body(utf8_literal("{}")),
          "private channel: decline stops ringing with an empty body");
    stop.recipients[0] = 4;
    stop.recipient_count = 1;
    check(account_private_channel_submit(&details, &stop, 111).ok() && body(utf8_literal(R"({"recipients":["4"]})")),
          "private channel: stop ringing can target listed members");

    char long_name[kPrivateChannelNameMaximumCodepoints + 1];
    for (auto& c : long_name) c = 'a';
    const bool longest = private_channel_name_valid({long_name, sizeof(long_name) - 1});
    const bool over = !private_channel_name_valid({long_name, sizeof(long_name)});
    long_name[0] = static_cast<char>(0xff);
    check(longest && over && !private_channel_name_valid({long_name, 1}),
          "private channel: names over the limit or not UTF-8 are refused");
}
} // namespace private_channel_account_test
} // namespace maicord
extern "C" __declspec(noreturn) void WINAPI maicord_account_private_channel_test_entry() noexcept {
    maicord::rest_install_capture(maicord::private_channel_account_test::capture);
    maicord::private_channel_account_test::transport();
    maicord::test_process_exit(maicord::g_failures ? 1 : 0);
}

namespace maicord {
namespace private_preview_test {
RestCapture capture;
bool shows(const PrivatePreviewStore& store, u64 channel, u64 message, PrivatePreviewKind kind, Utf8View text,
           u32 count = 0) noexcept {
    const PrivatePreview* preview = private_preview_store_find(store, channel);
    return preview && preview->message_id == message && preview->kind == kind && preview->count == count &&
           utf8_equal({preview->text, preview->text_bytes}, text);
}

void request() noexcept {
    RestClient details{};
    PreloadMessagesRequest preload{};
    preload.channel_ids[0] = 1440000000000000001ull;
    preload.channel_ids[1] = 22;
    preload.count = 2;
    // Userdoccers, Preload Messages: POST /channels/preload-messages {"channel_ids":[...]}.
    const auto& route = capture.route;
    check(account_preload_messages_submit(&details, &preload, 301).ok() && capture.safe && capture.client == &details &&
              capture.request_id == 301 && capture.json &&
              utf8_equal({reinterpret_cast<const char*>(capture.target), capture.target_bytes},
                         utf8_literal("/api/v9/channels/preload-messages")) &&
              utf8_equal({reinterpret_cast<const char*>(capture.body), capture.body_bytes},
                         utf8_literal(R"({"channel_ids":["1440000000000000001","22"]})")) &&
              route.method == RestMethod::post && route.major == RestMajorParameter::none && !route.major_key &&
              rest_route_valid(route),
          "preload: one JSON POST of the channels' IDs as strings, in the shared bucket");
    for (u32 i = 0; i < kPreloadMessagesMaximumChannels; ++i)
        preload.channel_ids[i] = 0xFFFFFFFFFFFFFFFFull - i;
    preload.count = kPreloadMessagesMaximumChannels;
    const u32 submissions = capture.submissions;
    check(account_preload_messages_submit(&details, &preload, 302).ok() && capture.submissions == submissions + 1 &&
              capture.body_bytes == kPreloadMessagesBodyBytes,
          "preload: 100 channels of the longest IDs fit the body");
    preload.count = kPreloadMessagesMaximumChannels + 1;
    PreloadMessagesRequest zero{};
    zero.count = 1;
    PreloadMessagesRequest none{};
    check(!account_preload_messages_submit(&details, &preload, 303).ok() &&
              !account_preload_messages_submit(&details, &zero, 304).ok() &&
              !account_preload_messages_submit(&details, &none, 305).ok() &&
              capture.submissions == submissions + 1,
          "preload: more than 100 channels, a zero ID or none send nothing");
}

struct Seen {
    u32 count;
    PrivatePreviewStore store;
};
bool seen(void* context, const PrivatePreviewInput& message) noexcept {
    auto& s = *static_cast<Seen*>(context);
    ++s.count;
    private_preview_store_note(&s.store, message);
    return true;
}

void answer() noexcept {
    static u32 structurals[4096];
    static char text[8192];
    // Userdoccers' message object: type, flags (IS_VOICE_MESSAGE 1 << 13), mentions, attachments' content_type,
    // embeds' type, title and url, sticker_items, poll.question.text, message_snapshots and call.
    const auto body = utf8_literal(
        R"([{"id":"500","channel_id":"20","type":0,"author":{"id":"7","username":"kit"},)"
        R"("content":"line\none \"quoted\" \u00e9",)"
        R"("attachments":[],"embeds":[],"referenced_message":{"id":"1","content":"not this"}},)"
        R"({"id":"600","channel_id":"30","type":0,"author":{"id":"8"},"content":"",)"
        R"("attachments":[{"id":"9","filename":"cat.png","content_type":"image/png"},)"
        R"({"id":"10","filename":"dog.gif","content_type":"image/gif"}],"sticker_items":[]},)"
        R"({"id":"700","channel_id":"40","author":{"id":"8"},"content":"","sticker_items":[{"id":"3","name":"Wave"}]},)"
        R"({"id":"800","channel_id":"50","author":{"id":"8"},"content":"",)"
        R"("embeds":[{"type":"rich","title":"Release notes","url":"https://example.com"}]},)"
        R"({"id":"810","channel_id":"51","type":3,"author":{"id":"8"},"content":"",)"
        R"("call":{"participants":["8","99"],"ended_timestamp":"2025-01-01T00:00:00.000000+00:00"}},)"
        R"({"id":"811","channel_id":"52","type":3,"author":{"id":"8"},"content":"",)"
        R"("call":{"participants":["8"],"ended_timestamp":"2025-01-01T00:00:00.000000+00:00"}},)"
        R"({"id":"812","channel_id":"53","type":3,"author":{"id":"8"},"content":"",)"
        R"("call":{"participants":["8"],"ended_timestamp":null}},)"
        R"({"id":"820","channel_id":"54","type":1,"author":{"id":"8"},"content":"",)"
        R"("mentions":[{"id":"12","username":"pal"}]},)"
        R"({"id":"830","channel_id":"55","type":0,"flags":8192,"author":{"id":"8"},"content":"",)"
        R"("attachments":[{"id":"11","filename":"voice-message.ogg","content_type":"audio/ogg"}]},)"
        R"({"id":"840","channel_id":"56","type":0,"author":{"id":"8"},"content":"",)"
        R"("poll":{"question":{"text":"Lunch?"},"answers":[]}},)"
        R"({"id":"850","channel_id":"57","type":0,"author":{"id":"8"},"content":"",)"
        R"("message_snapshots":[{"message":{"content":"elsewhere"}}]},)"
        R"({"id":"900","author":{"id":"8"},"content":"no channel"},"not a message"])");
    Seen s{};
    check(preload_messages_decode(body, {structurals, 4096}, {text, sizeof(text)}, 99, seen, &s) && s.count == 11 &&
              shows(s.store, 20, 500, PrivatePreviewKind::text, utf8_literal("line one \"quoted\" \xC3\xA9")) &&
              private_preview_store_find(s.store, 20)->author_id == 7 &&
              shows(s.store, 30, 600, PrivatePreviewKind::images, {}, 2) &&
              shows(s.store, 40, 700, PrivatePreviewKind::sticker, utf8_literal("Wave")) &&
              shows(s.store, 50, 800, PrivatePreviewKind::text, utf8_literal("Release notes")) &&
              !private_preview_store_find(s.store, 0),
          "preload: each message's channel, author, unescaped content, attachments by medium, sticker and embed "
          "title; a message without a channel and a non-object are left out");
    check(shows(s.store, 51, 810, PrivatePreviewKind::call_ended, {}) &&
              shows(s.store, 52, 811, PrivatePreviewKind::call_missed, {}) &&
              shows(s.store, 53, 812, PrivatePreviewKind::call_ongoing, {}) &&
              shows(s.store, 54, 820, PrivatePreviewKind::member_added, {}) &&
              private_preview_store_find(s.store, 54)->member_id == 12 &&
              shows(s.store, 55, 830, PrivatePreviewKind::voice, {}) &&
              shows(s.store, 56, 840, PrivatePreviewKind::poll, utf8_literal("Lunch?")) &&
              shows(s.store, 57, 850, PrivatePreviewKind::forward, {}),
          "preload: a call this account joined, missed or still going on; a member added; a voice message; a poll; "
          "a forward");
    private_preview_store_release(&s.store);
    Seen none{};
    check(!preload_messages_decode(utf8_literal(R"({"messages":[]})"), {structurals, 4096}, {text, sizeof(text)}, 99,
                                   seen, &none) &&
              !preload_messages_decode(utf8_literal("[{"), {structurals, 4096}, {text, sizeof(text)}, 99, seen,
                                       &none) &&
              preload_messages_decode(utf8_literal("[]"), {structurals, 4096}, {text, sizeof(text)}, 99, seen,
                                      &none) &&
              !none.count,
          "preload: an object or broken JSON fails, an empty array shows nothing");
    Seen small{};
    check(preload_messages_decode(body, {structurals, 4096}, {text, 8}, 99, seen, &small) && small.count == 9 &&
              !private_preview_store_find(small.store, 20) && !private_preview_store_find(small.store, 50),
          "preload: a message whose text does not fit is left out");
    private_preview_store_release(&small.store);
}
} // namespace private_preview_test
} // namespace maicord

extern "C" __declspec(noreturn) void WINAPI maicord_private_preview_test_entry() noexcept {
    using namespace maicord::private_preview_test;
    maicord::rest_install_capture(capture);
    request();
    answer();
    maicord::test_process_exit(maicord::g_failures ? 1 : 0);
}

// For Later on the touch shell: the requests of Discord's bookmarks and reminders (their exact targets, bodies and
// routes) and the decoder of their answers and gateway events.
namespace maicord {
namespace for_later_test {
RestCapture capture;
Utf8View target() noexcept { return {reinterpret_cast<const char*>(capture.target), capture.target_bytes}; }
Utf8View body() noexcept { return {reinterpret_cast<const char*>(capture.body), capture.body_bytes}; }
// Submits `request` and checks the route's method; the target and body stay in the capture.
bool sent(RestClient* rest, const SavedMessagesRequest& request, u64 id, RestMethod method) noexcept {
    const u32 submissions = capture.submissions;
    const auto& route = capture.route;
    return account_saved_messages_submit(rest, &request, id).ok() && capture.submissions == submissions + 1 &&
           capture.safe && capture.client == rest && capture.request_id == id && route.method == method &&
           route.major == RestMajorParameter::none && !route.major_key && rest_route_valid(route);
}

void request() noexcept {
    RestClient details{};
    SavedMessagesRequest list{};
    // Userdoccers, List Saved Messages; Discord's client adds bookmark_ids=true (SavedMessagesActions).
    check(sent(&details, list, 401, RestMethod::get) && !capture.json && !capture.body_bytes &&
              utf8_equal(target(), utf8_literal("/api/v9/users/@me/saved-messages?bookmark_ids=true")),
          "saved: the list is a GET of the reminders and the bookmarks' IDs");
    SavedMessagesRequest page{};
    page.operation = SavedMessagesOperation::bookmarks;
    check(sent(&details, page, 402, RestMethod::get) && !capture.body_bytes &&
              utf8_equal(target(), utf8_literal("/api/v9/users/@me/saved-messages/bookmarks?limit=25")),
          "saved: the first bookmarks page asks 25 without a cursor");
    const Utf8View cursor = utf8_literal("2026-01-02T03:04:05.678000+00:00");
    copy_bytes(page.before, cursor.data, cursor.bytes);
    page.before_bytes = static_cast<u8>(cursor.bytes);
    check(sent(&details, page, 403, RestMethod::get) &&
              utf8_equal(target(), utf8_literal("/api/v9/users/@me/saved-messages/bookmarks?before="
                                                "2026-01-02T03%3A04%3A05.678000%2B00%3A00&limit=25")),
          "saved: a later page asks before the last saved_at, percent-encoded, then the limit");
    SavedMessagesRequest save{};
    save.operation = SavedMessagesOperation::save;
    save.channel_id = 20;
    save.message_id = 1440000000000000001ull;
    check(sent(&details, save, 404, RestMethod::put) && capture.json &&
              utf8_equal(target(), utf8_literal("/api/v9/users/@me/saved-messages/20/1440000000000000001")) &&
              utf8_equal(body(), utf8_literal(R"({"source":"long_press_action_sheet"})")),
          "saved: a bookmark is a PUT of the message's path with its source and no due time");
    save.due_at_ms = 1767323045678ull;
    save.source = SavedMessageSource::for_later_list;
    check(sent(&details, save, 405, RestMethod::put) &&
              utf8_equal(body(), utf8_literal(R"({"due_at":"2026-01-02T03:04:05.678Z","source":"for_later_list"})")),
          "saved: a reminder carries its due time as JavaScript writes a date, then its source");
    save.source = SavedMessageSource::long_press_action_sheet;
    check(sent(&details, save, 406, RestMethod::put) && capture.body_bytes == kSavedMessagesBodyBytes,
          "saved: the longest body fits exactly");
    SavedMessagesRequest unsave = save;
    unsave.operation = SavedMessagesOperation::unsave;
    check(sent(&details, unsave, 407, RestMethod::delete_method) && !capture.json && !capture.body_bytes &&
              utf8_equal(target(), utf8_literal("/api/v9/users/@me/saved-messages/20/1440000000000000001")),
          "saved: unsave is a DELETE of the same path without a body");
    const u32 submissions = capture.submissions;
    SavedMessagesRequest no_channel = save;
    no_channel.channel_id = 0;
    SavedMessagesRequest no_message = unsave;
    no_message.message_id = 0;
    SavedMessagesRequest bad_cursor = page;
    bad_cursor.before[4] = 'x';
    check(!account_saved_messages_submit(&details, &no_channel, 408).ok() &&
              !account_saved_messages_submit(&details, &no_message, 409).ok() &&
              !account_saved_messages_submit(&details, &bad_cursor, 410).ok() && capture.submissions == submissions,
          "saved: a save or unsave without both IDs, or a cursor that is not a timestamp, sends nothing");
    check(saved_messages_route(SavedMessagesOperation::list).route_id !=
                  saved_messages_route(SavedMessagesOperation::bookmarks).route_id &&
              saved_messages_route(SavedMessagesOperation::save).route_id ==
                  saved_messages_route(SavedMessagesOperation::unsave).route_id,
          "saved: the list and the bookmarks are two routes, a save and an unsave one");
}

struct Seen {
    u32 count, bookmarks;
    u64 ids[8], channels[8], guilds[8], authors[8], due[8], saved[8], bookmark_ids[8];
    bool message[8];
    char content[8][32], cursor[8][40];
    u8 content_bytes[8], cursor_bytes[8];
};
bool seen(void* context, const SavedMessageInput& input) noexcept {
    auto& s = *static_cast<Seen*>(context);
    if (s.count == 8) return false;
    const u32 at = s.count++;
    s.ids[at] = input.message_id;
    s.channels[at] = input.channel_id;
    s.guilds[at] = input.guild_id;
    s.authors[at] = input.author_id;
    s.due[at] = input.due_at_ms;
    s.saved[at] = input.saved_at_ms;
    s.message[at] = input.message != nullptr;
    s.content_bytes[at] = 0;
    if (input.message && input.message->id == input.message_id && input.message->content.bytes <= 32) {
        copy_bytes(s.content[at], input.message->content.data, input.message->content.bytes);
        s.content_bytes[at] = static_cast<u8>(input.message->content.bytes);
    }
    s.cursor_bytes[at] = static_cast<u8>(input.saved_at.bytes <= 40 ? input.saved_at.bytes : 0);
    copy_bytes(s.cursor[at], input.saved_at.data, s.cursor_bytes[at]);
    return true;
}
bool bookmark(void* context, u64 id) noexcept {
    auto& s = *static_cast<Seen*>(context);
    if (s.bookmarks == 8) return false;
    s.bookmark_ids[s.bookmarks++] = id;
    return true;
}
bool content(const Seen& s, u32 at, Utf8View text) noexcept {
    return utf8_equal({s.content[at], s.content_bytes[at]}, text);
}

void answer() noexcept {
    static u32 structurals[4096];
    static char text[4096];
    static GatewayMessageNamedUser mentions[8];
    const SavedMessagesScratch scratch{{structurals, 4096}, {text, sizeof(text)}, {mentions, 8}};
    // Userdoccers' saved message: the message (or null) and its save data.
    const auto list = utf8_literal(
        R"({"reminders":[{"message":{"id":"500","channel_id":"20","author":{"id":"7","username":"kit"},)"
        R"("content":"call \"mum\"","timestamp":"2026-01-01T00:00:00.000000+00:00"},)"
        R"("save_data":{"channel_id":"20","message_id":"500","guild_id":"9",)"
        R"("saved_at":"2026-01-01T00:00:00.000000+00:00",)"
        R"("author_summary":"","channel_summary":"","message_summary":"","notes":"","author_id":"7",)"
        R"("due_at":"2026-01-02T03:04:05.678000+00:00"}},)"
        R"({"message":null,"save_data":{"channel_id":"21","message_id":"600",)"
        R"("saved_at":"2026-01-01T00:00:01.000000+00:00",)"
        R"("due_at":"2026-01-03T00:00:00.000000+00:00"}},)"
        R"({"message":null,"save_data":{"message_id":"700","saved_at":"2026-01-01T00:00:01.000000+00:00"}}],)"
        R"("bookmark_ids":["501","1440000000000000001"]})");
    Seen s{};
    bool more = true;
    const SavedMessagesVisitor visitor{&s, seen, bookmark};
    check(saved_messages_decode(list, SavedMessagesShape::list, scratch, visitor, &more) && s.count == 2 &&
              s.ids[0] == 500 && s.channels[0] == 20 && s.guilds[0] == 9 && s.authors[0] == 7 && s.message[0] &&
              content(s, 0, utf8_literal("call \"mum\"")) && s.due[0] == 1767323045678ull &&
              s.saved[0] == 1767225600000ull && s.ids[1] == 600 && !s.message[1] && !s.guilds[1] &&
              s.due[1] == 1767398400000ull && s.bookmarks == 2 && s.bookmark_ids[0] == 501 &&
              s.bookmark_ids[1] == 1440000000000000001ull,
          "saved: the list's reminders with their message, due and saved times (a missing message too), then the "
          "bookmarks' IDs; a saved message without its channel is left out");
    const auto page = utf8_literal(
        R"({"results":[{"save_data":{"channel_id":"20","message_id":"501",)"
        R"("saved_at":"2026-01-01T00:00:02.000000+00:00",)"
        R"("due_at":null},"message":{"id":"501","channel_id":"20","author":{"id":"8","username":"pal"},)"
        R"("content":"later","timestamp":"2026-01-01T00:00:00.000000+00:00"}}],"has_more":true})");
    Seen p{};
    more = false;
    check(saved_messages_decode(page, SavedMessagesShape::bookmarks, scratch, {&p, seen, bookmark}, &more) && more &&
              p.count == 1 && p.ids[0] == 501 && !p.due[0] && content(p, 0, utf8_literal("later")) &&
              utf8_equal({p.cursor[0], p.cursor_bytes[0]}, utf8_literal("2026-01-01T00:00:02.000000+00:00")),
          "saved: a bookmarks page's bookmark (no due time), its saved_at as the next cursor, and has_more");
    const auto one = utf8_literal(R"({"message":null,"save_data":{"channel_id":"20","message_id":"502",)"
                                  R"("saved_at":"2026-01-01T00:00:02.000000+00:00","due_at":null}})");
    Seen o{};
    check(saved_messages_decode(one, SavedMessagesShape::saved, scratch, {&o, seen, bookmark}, &more) &&
              o.count == 1 && o.ids[0] == 502 && !o.message[0],
          "saved: one saved message, as a save answers it and SAVED_MESSAGE_CREATE carries it");
    Seen none{};
    check(!saved_messages_decode(utf8_literal("[]"), SavedMessagesShape::list, scratch, {&none, seen, bookmark},
                                 &more) &&
              !saved_messages_decode(utf8_literal(R"({"results":[{)"), SavedMessagesShape::bookmarks, scratch,
                                     {&none, seen, bookmark}, &more) &&
              !none.count,
          "saved: an answer of another shape or broken JSON fails");
    u64 channel = 0, message = 0;
    check(saved_message_delete_decode(utf8_literal(R"({"channel_id":"20","message_id":"500"})"),
                                      {structurals, 4096}, &channel, &message) &&
              channel == 20 && message == 500 &&
              !saved_message_delete_decode(utf8_literal(R"({"channel_id":"20"})"), {structurals, 4096}, &channel,
                                           &message),
          "saved: SAVED_MESSAGE_DELETE names the channel and the message");
}
} // namespace for_later_test
} // namespace maicord

extern "C" __declspec(noreturn) void WINAPI maicord_for_later_test_entry() noexcept {
    using namespace maicord::for_later_test;
    maicord::rest_install_capture(capture);
    request();
    answer();
    maicord::test_process_exit(maicord::g_failures ? 1 : 0);
}
