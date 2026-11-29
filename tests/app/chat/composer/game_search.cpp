// The composer's game search through game_search.cpp itself: a typed "@game " becomes the game token, and that
// rewritten draft reaches the draft store as every composer edit does. No account, network or renderer is involved.
#include "../../../../src/app/chat/composer/game_search.cpp"
#include "../../../support/test_output.hpp"
#include "maicord/app/chat/composer/message_composer_controller.hpp"

namespace maicord::app_detail {
MessageComposerController game_search_controller;
// What the search asks of the rest of the application: no games are known, the setting is on.
const GameStore* application_games() noexcept {
    return nullptr;
}
void game_lookup_search(Utf8View) noexcept {}
GameSearchResults game_lookup_results(Utf8View) noexcept {
    return {};
}
bool application_user_settings_game_mentions_autocomplete() noexcept {
    return true;
}
void close_composer_popup() noexcept {}
void set_popup_owner(PopupOwnerKind) noexcept {}
UiRect application_viewport_dips() noexcept {
    return {};
}
// An applied edit commits the draft (composer.cpp).
bool composer_apply_result(MessageComposerResult result, bool) noexcept {
    return result != MessageComposerResult::changed ||
           message_composer_controller_commit_draft(&game_search_controller).ok();
}
} // namespace maicord::app_detail

namespace maicord::game_search_test {
using namespace app_detail;
u32 failures;
void check(bool value, const char* label) noexcept {
    test_check(&failures, value, label);
}

void run() noexcept {
    char text[128];
    MessageDraftRecord records[4]{};
    u8 draft_text[256]{};
    MessageDraftStore drafts{};
    MessageComposer& composer = g_app.message_composer;
    bool handled = false;
    const bool ready =
        message_composer_initialize(&composer, {text, sizeof(text)}) &&
        message_draft_store_initialize(&drafts, {records, 4}, {draft_text, sizeof(draft_text)}) &&
        message_composer_controller_initialize(&game_search_controller, &composer, &drafts, nullptr, {});
    check(ready, "game_search_fixture");
    if (!ready)
        return;
    message_composer_reset(&composer, 7, false);
    // "@game" is typed and saved, then a space; each key's edit is saved before the composer syncs.
    check(composer_apply_result(message_composer_insert_utf8(&composer, utf8_literal("@game")), true) &&
              application_game_search_sync(&handled) &&
              composer_apply_result(message_composer_insert_scalar(&composer, ' '), true) &&
              application_game_search_sync(&handled),
          "game_search_typed_space_syncs");
    MessageDraftSnapshot draft{};
    const Utf8View now = message_composer_text(composer);
    check(!utf8_equal(now, utf8_literal("@game ")) && message_draft_store_snapshot(drafts, 7, &draft) &&
              utf8_equal(draft.text, now) && draft.caret == composer.caret,
          "game_search_token_reaches_the_draft_store");
}
} // namespace maicord::game_search_test

MAICORD_TEST_ENTRY(maicord_game_search_entry) {
    maicord::game_search_test::run();
    maicord::test_exit(maicord::game_search_test::failures, "composer game search");
}
