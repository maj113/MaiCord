#pragma once
// Shared by search.cpp and its parts (search_*.cpp); private to them.
#include "../../account/account_presentation.hpp"
#include "../threads/browser.hpp"
#include "../channel_authority.hpp"
#include "maicord/model/chat/message_search.hpp"
#include "maicord/model/chat/message_poll_store.hpp"
#include "maicord/ui/chat/search/filter_context.hpp"
#include "maicord/app/chat/search/recent.hpp"
#if defined(MAICORD_TOUCH_SHELL)
#include "touch_search.hpp"
#include "../../shell/touch_shell.hpp"
#endif

namespace maicord::app_detail {
namespace search_detail {}
using namespace search_detail;
namespace search_detail {

// Two fixed-address banks with independently committed prefixes. Switching a
// model text bank never commits the unused gap between the two prefixes.
struct SearchTextBanks {
    u8* data{};
    u32 committed[2]{};
};

bool text_reserve_both(SearchTextBanks& storage, u32 bytes) noexcept;

struct SearchTextOwner {
    MessageTextPresentation presentation;
    MessageTextCommand commands[kMaximumMessageTextCommands];
    char utf8[kMaximumMessageTextUtf8Bytes];
    TextStyleSpan styles[kMaximumMessageTextStyleSpans];
    MessageMarkdownSemantic semantics[kMaximumMessageTextSemantics];
    MessageTextMeasurement measurements[kMaximumMessageTextMeasurements];
    MessageTextSpoilerReveal reveals[kMaximumMessageTextSpoilerReveals];
    u32 byte_styles[kMessageTextByteStyleScratchCapacity];
    u64 input_signature;
};
#if defined(MAICORD_TOUCH_SHELL)
// The touch shell's results grow as their list scrolls (Discord's): a bank holds up to kSearchBankPages API pages of
// the same search, decoded in order (search.cpp: the appended page). Committed pages hold only what is used.
inline constexpr u32 kSearchBankPages = 8;
#else
inline constexpr u32 kSearchBankPages = 1;
#endif
inline constexpr u32 kSearchBankGroups = kMessageSearchMaximumGroups * kSearchBankPages,
                     kSearchBankMessages = kMessageSearchMaximumMessages * kSearchBankPages;
static_assert(kSearchBankMessages <= kUiSearchSourceMaximum, "The search scene lists every message of a bank.");
struct SearchBank {
    MessageSearchPage page;
    MessageSearchGroup groups[kSearchBankGroups];
    MessageSearchMessage messages[kSearchBankMessages];
    char channels[kSearchBankGroups][128];
    u8 channel_bytes[kSearchBankGroups];
    char details[kSearchBankMessages][32];
    u8 detail_bytes[kSearchBankMessages];
    MessageStore store;
    MessageRecord records[kSearchBankMessages];
    u32 order[kSearchBankMessages];
    MessageHandle result_handles[kSearchBankMessages];
    MessageRichStore rich;
    MessagePollStore staged_polls;
    MessageScenePollBinding polls;
    u8 poll_fields[kSearchBankMessages]; // 0 omitted, 1 null, 2 present
    StableStorage content_storage, rich_storage;
    SearchTextBanks rich_text;
    u16 rich_order[kSearchBankMessages];
    UserStore users;
    GuildMemberStore members;
    GuildMemberRecord member_records[kSearchBankMessages];
    u32 member_order[kSearchBankMessages];
    UiVariableList list;
    u32 heights[kSearchBankMessages];
    u64 fenwick[kSearchBankMessages];
    MessageTimeline timeline;
    char author_names[kSearchBankMessages][128];
    char avatars[kSearchBankMessages][34];
    u8 author_bytes[kSearchBankMessages],
        avatar_bytes[kSearchBankMessages];
    u16 channel_generations[kSearchBankMessages];
    bool unavailable[kSearchBankMessages];
    bool access_checks[kSearchBankMessages];
    u64 action_epoch, account_scope, profile_id, self_id;
    const void* account_instance;
    const AccountUiRuntime* account_ui;
    u32 publication;
    bool initialized;
};
struct SearchFilterStamp {
    const void *actor{}, *ui{}, *relationships{}, *private_channels{};
    u64 account{}, profile{}, epoch{}, channel_epoch{}, active{}, document{};
    u32 text{}, anchor{}, caret{}, guilds{}, channels{}, permissions{}, names{}, users{}, members{},
        relationship_revision{}, private_revision{}, created{}, updated{}, deleted{}, compacted{},
        publication{};
    bool operator==(const SearchFilterStamp&) const noexcept = default;
};
struct SearchFilterChoices {
    UiSearchFilterChoiceView rows[kUiSearchFilterChoiceMaximum];
    char labels[kUiSearchFilterChoiceMaximum][128], details[kUiSearchFilterChoiceMaximum][64],
        values[kUiSearchFilterChoiceMaximum][24], avatars[kUiSearchFilterChoiceMaximum][kUserAvatarHashMaximumBytes];
    u8 ranks[kUiSearchFilterChoiceMaximum];
    UiSearchFilterContext filter;
    UiSearchFilterChoiceSource source;
    SearchFilterStamp stamp;
    bool initialized, capacity_limited;
#if defined(MAICORD_TOUCH_SHELL)
    // The touch page's Suggested people for its empty field (no typed filter): each value is a whole from: filter.
    bool suggested;
    // The conversations that hold every DM's typed field (no filter): each value is "dm:" and the conversation's id,
    // which a tap opens.
    bool conversations;
#endif
};

}

#if defined(MAICORD_TOUCH_SHELL)
// A server page's Members or Channels tab (UiSearchContent::touch_list): its rows and their text, and the key of the
// stores they came from (a new key builds them again).
struct SearchTouchList {
    UiSearchTouchListRow rows[kUiSearchTouchListMaximum];
    char labels[kUiSearchTouchListMaximum][96], details[kUiSearchTouchListMaximum][40],
        avatars[kUiSearchTouchListMaximum][kUserAvatarHashMaximumBytes];
    u32 count;
    u64 key, signature;
};
#endif

struct ApplicationSearch {
    MessageComposer edit;
    char query_text[kMessageSearchContentBytes];
    MessageSearchController controller;
    MessageSearchToken submitted;
    MessagePollResultTicket* submitted_poll_tickets;
    u32 submitted_poll_count;
    u64 submitted_poll_gateway_serial;
    SearchBank* bank;
    SearchBank* candidate;
    SearchFilterChoices* choices;
    SearchTextOwner* text_owner;
    UiSearchScene scene;
    UiSearchSource source;
    UiSearchContent content;
    UiSearchTarget pressed;
    u64 scope_id, blink_at, account_id, account_scope, profile_id, submitted_account_scope,
        submitted_profile_id, action_epoch;
    u32 held_key, pressed_revision, edit_revision, committed_edit_revision;
    MessageSearchScope scope;
    MessageSearchSort sort;
    Utf8View validation;
    char scope_heading[160];
    u16 heading_bytes;
    float thumb_grab;
    bool panel, focused, caret_visible, dragging, filters, suggestions, sort_menu, admission_busy, captured,
        scrollbar_dragging, submitted_cancelled, member_query_active;
    // Selected tab, the tab of the published bank, and per-tab totals from the tabs endpoint.
    MessageSearchTab tab, result_tab;
    u8 tab_known;
    bool tabs_unavailable;
    u64 tab_totals[kMessageSearchTabCount];
    SearchRecentList* recent;
    u64 recent_profile;
    Utf8View recent_views[kSearchRecentCapacity];
    u32 recent_published;
    // While the thread browser is open the field searches its thread names.
    // The browser session the user widened to the whole server, if any.
    u64 widened_thread_session;
#if defined(MAICORD_TOUCH_SHELL)
    // The touch page opened from a channel of a server: that channel is the field's chip ("#name", as Discord's
    // mobile field shows it) and the search's in: filter, so the field holds no in: text. Zero: no chip.
    u64 scope_channel;
    char scope_channel_text[72];
    u8 scope_channel_bytes;
    // The Members or Channels tab (kUiSearchTabMembers, kUiSearchTabChannels) while it is selected, else 0.
    u8 list_tab;
    SearchTouchList* touch_list;
    u64 list_signature; // the published list's (SearchTouchList::signature)
#endif
};

namespace search_detail {

extern u32 filter_publication_counter;
#if defined(MAICORD_TOUCH_SHELL)
// The touch shell's search page (touch_search.hpp): open while the stack shows it, with the scope it opened for (an
// id of 0 with private_channels: every DM). With `details` the search is the details page's Media, Links or Files
// (application_touch_search_details_want) rather than the page: its results fill `body`, the details page's list.
struct SearchTouchPage {
    MessageSearchScope scope;
    u64 scope_id;
    bool open;
    bool details;
    u64 details_channel;
    UiRect body;
    // The bodies of the API pages in the bank, in order: an appended page decodes after them again (pages_decode).
    char* page_bodies[kSearchBankPages];
    u32 page_bytes[kSearchBankPages];
    u32 pages;
    // A failed next page asks again by itself once (auto_retried) when the list comes back to its end after leaving
    // it (retry_armed); a published page resets both.
    bool retry_armed, auto_retried;
};
extern SearchTouchPage touch_page;
// Opens the details page's wished results, or ends them when the page lets them go (application_search_tick).
void details_follow() noexcept;
// The touch list grows as it scrolls (Discord's): near its end the bank's next page loads (application_search_tick),
// and a published page is kept for the next one (pages_keep; a search's first page drops the earlier search's).
void pages_follow() noexcept;
// Asks again for the bank's failed next page (the retry row's tap, or pages_follow once).
bool pages_retry(ApplicationSearch& s) noexcept;
// The submitted search is the bank's next page.
bool appending(const ApplicationSearch& s) noexcept;
#if defined(MAICORD_TOUCH_SHELL)
// Builds the selected Members or Channels tab's rows into s.touch_list when their stores changed; false without room.
bool touch_list_build(ApplicationSearch& s) noexcept;
#endif
// The bank's pages, then `body`, into s.candidate. The result's page counts them all; `last` is `body`'s own page.
struct SearchDecodeScratch;
MessageSearchDecodeResult pages_decode(const ApplicationSearch& s, Utf8View body, char* text,
                                       SearchDecodeScratch& scratch, bool append, MessageSearchPage* last) noexcept;
void pages_keep(Utf8View body, bool append) noexcept;
void pages_drop() noexcept;
// Opens a conversation the touch page listed: the page leaves and the chat shows it (Discord's DMRow, GroupDMRow).
bool touch_open_conversation(u64 channel) noexcept;
#endif
Utf8View without_prefix(const Utf8View& value, char prefix) noexcept;
__declspec(noinline) void menus_close(ApplicationSearch& s) noexcept;
__declspec(noinline) void suggestions_open(ApplicationSearch& s) noexcept;
bool edit_replace(ApplicationSearch& s, u32 begin, u32 end, const Utf8View& text) noexcept;
void member_query_withdraw(ApplicationSearch& s, bool invalidate_choices = false) noexcept;
void choices_release(ApplicationSearch& s) noexcept;
MessagePollResultTicket poll_ticket(const ApplicationSearch& s, u64 id) noexcept;
void bank_release(SearchBank* bank) noexcept;
bool bank_initialize(SearchBank& b) noexcept;
bool bank_user(SearchBank& b, u64 id, const Utf8View& name, const Utf8View& avatar = {}) noexcept;
bool bank_mentions(SearchBank& b, ConstSlice<GatewayMessageNamedUser> users) noexcept;
bool bank_accept(void* opaque, u32 index, const MessageSearchMessage& item) noexcept;

struct SearchDecodeScratch {
    GatewayMessagePollAnswer poll_answers[kGatewayMessagePollMaximumAnswers];
    GatewayMessagePollAnswerCount poll_counts[kGatewayMessagePollMaximumAnswers];
    u64 mention_roles[kGatewayMessageMentionRoleMaximumIds],
        member_roles[kGatewayMessageMemberRoleMaximumIds];
    GatewayMessageNamedUser mention_users[kGatewayMessageMentionUserMaximum],
        snapshot_users[kGatewayMessageMentionUserMaximum];
    GatewayMessageReaction reactions[kGatewayMessageReactionMaximum];
    GatewayMessageAttachment attachments[2][kGatewayMessageAttachmentMaximum];
    GatewayMessageEmbed embeds[2][kGatewayMessageEmbedMaximum];
    GatewayMessageEmbedField fields[2][kGatewayMessageEmbedFieldMaximum];
    GatewayMessageSticker stickers[2][kGatewayMessageStickerMaximum];
    GatewayMessageComponent components[2][kGatewayMessageComponentMaximum];
};

bool publish_polls(ApplicationSearch& s, SearchBank& bank, u32 message_count) noexcept;
MessageSearchRichScratch decode_scratch(SearchDecodeScratch& s) noexcept;
bool available() noexcept;
bool front() noexcept;
bool thread_scope(const ApplicationSearch& s, ApplicationThreadBrowserSearchScope* out) noexcept;
bool resolve(void* context, u32 index, UiSearchRow* out) noexcept;
void cancel_submitted(ApplicationSearch& s) noexcept;
void focus(ApplicationSearch& s, bool value) noexcept;
void release_pointer(ApplicationSearch& s) noexcept;
void focus_widget(ApplicationSearch& s, u32 index) noexcept;
bool focus_target(ApplicationSearch& s, UiSearchAction action, u32 source_index = ~0u) noexcept;
bool repaint() noexcept;
bool menu_focus(ApplicationSearch& s, const bool& opened, UiSearchAction first) noexcept;
UiScrollbarGeometry body_scrollbar(const ApplicationSearch& s) noexcept;
bool selected_scope(MessageSearchScope* kind, u64* id) noexcept;
bool context_current(const ApplicationSearch& s) noexcept;
bool source_current(void* opaque) noexcept;
void retire_actions(ApplicationSearch& s) noexcept;
void current_scope(ApplicationSearch& s) noexcept;
// threads: the thread browser scope of the field, or null.
bool heading(ApplicationSearch& s, const ApplicationThreadBrowserSearchScope* threads) noexcept;
bool choices_current(void* opaque) noexcept;
bool channel_usable(const ChannelRecord& c) noexcept;
bool channel_view_denied(const ChatStateStore& state, const ChannelRecord& c) noexcept;
bool choices_synchronize(ApplicationSearch& s) noexcept;
bool choice_accept(ApplicationSearch& s, u32 revision, u32 index) noexcept;
bool choice_move(ApplicationSearch& s, bool previous) noexcept;
bool resolve_user(void*, Utf8View, u64*) noexcept;
bool resolve_channel(void*, Utf8View, u64*) noexcept;
bool local_date(void*, Utf8View date, u64* first, u64* last) noexcept;
void recent_load(ApplicationSearch& s) noexcept;
void recent_store(ApplicationSearch& s) noexcept;
bool commit(ApplicationSearch& s, bool tab_switch = false) noexcept;
void close_panel(ApplicationSearch& s) noexcept;
void decorate(SearchBank& bank) noexcept;
bool activate(ApplicationSearch& s, UiSearchTarget target) noexcept;
bool scroll_read(void* opaque, u64 key, UiScrollRange* out) noexcept;
bool scroll_write(void* opaque, u64 key, double offset, bool* changed) noexcept;
// row_unavailable stores the row's resident channel (or null) in *channel for row_access_check.
bool row_unavailable(const ApplicationSearch&, u32, const ChannelRecord** channel) noexcept;
bool row_access_check(const ApplicationSearch&, u32, const ChannelRecord* channel) noexcept;

}
}
