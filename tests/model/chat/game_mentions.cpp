#include "maicord/protocol/guild/admin.hpp"
#include "maicord/protocol/guild/game_profile.hpp"
#include "maicord/core/memory.hpp"
#include "../../support/test_check.hpp"

// The games API: the requests' targets and the game profile's details.
namespace maicord {
namespace {
using Check = void (*)(bool, const char*) noexcept;

bool contains(Utf8View text, Utf8View part) noexcept {
    for (u32 at = 0; part.bytes <= text.bytes && at <= text.bytes - part.bytes; ++at)
        if (bytes_equal(text.data + at, part.data, part.bytes)) return true;
    return false;
}

void test_requests(Check check) noexcept {
    u8 target[256];
    GuildAdminRequest request{};
    request.operation = GuildAdminOperation::game_search;
    request.game_query = utf8_literal("  Star_Fall ");
    auto written = guild_admin_write_target(request, {target, sizeof(target)});
    const Utf8View search{reinterpret_cast<const char*>(target), written.bytes};
    check(written.ok() && contains(search, utf8_literal("games/autocomplete?q=star%20fall&filter_group=default")),
          "game requests: the search is GET /games/autocomplete with the normalized query");
    const u64 ids[]{10, 11};
    request = {};
    request.operation = GuildAdminOperation::games_list;
    request.game_ids = {ids, 2};
    written = guild_admin_write_target(request, {target, sizeof(target)});
    const Utf8View list{reinterpret_cast<const char*>(target), written.bytes};
    check(written.ok() && contains(list, utf8_literal("games?game_ids=10&game_ids=11")),
          "game requests: the lookup is GET /games?game_ids= per id");
}

void test_profile(Check check) noexcept {
    static u32 scratch[4096];
    static GameProfile profile;
    const Utf8View body = utf8_literal(
        R"([{"id":"9","name":"Other"},{"id":"10","name":"Starfall Tactics","description":"Top summary.",)"
        R"("genres":[48,53],"platforms":[0,6,1],"companies":[{"name":"QA Publishing","roles":[1]},)"
        R"({"name":"Fake Studio","roles":[2]},{"name":"Both Co","roles":[1,2]}],)"
        R"("first_release_date":"2024-03-14T00:00:00+00:00","websites":[{"url":"https://example.com","category":1},)"
        R"({"url":"https://example.com/x","category":5}],)"
        R"("supplemental_game_data":{"summary":"Supplemental.","publisher_names":["Other"],"genres":[1]}}])");
    check(game_profile_decode(body, {scratch, 4096}, 10, &profile) && profile.id == 10 &&
              utf8_equal({profile.summary, profile.summary_bytes}, utf8_literal("Top summary.")) &&
              profile.genre_count == 2 && profile.genres[0] == 48 && profile.genres[1] == 53 &&
              profile.platforms == ((1u << 0) | (1u << 6) | (1u << 1)) && profile.publisher_count == 2 &&
              utf8_equal({profile.publishers, profile.publishers_bytes}, utf8_literal("QA Publishing, Both Co")) &&
              utf8_equal({profile.developers, profile.developers_bytes}, utf8_literal("Fake Studio, Both Co")) &&
              profile.release_ms == 1710374400000ull && profile.link_count == 2 && profile.links[1].category == 5,
          "game profile: the top-level details win over the supplemental data");
    const Utf8View supplemental = utf8_literal(
        R"([{"id":"10","name":"S","supplemental_game_data":{"summary":"Only here.","summary_localized":"Localized.",)"
        R"("publisher_names":["P1","P2"],"developer_names":["D"],"genres":[1]}}])");
    check(game_profile_decode(supplemental, {scratch, 4096}, 10, &profile) &&
              utf8_equal({profile.summary, profile.summary_bytes}, utf8_literal("Localized.")) &&
              utf8_equal({profile.publishers, profile.publishers_bytes}, utf8_literal("P1, P2")) &&
              profile.developer_count == 1 && profile.genre_count == 1,
          "game profile: the supplemental data fills what the top level leaves out");
    check(!game_profile_decode(body, {scratch, 4096}, 12, &profile) &&
              !game_profile_decode(utf8_literal("{}"), {scratch, 4096}, 10, &profile),
          "game profile: a missing game or a body that is no list fails");
}

} // namespace

void test_game_mentions(Check check) noexcept {
    test_requests(check);
    test_profile(check);
}
} // namespace maicord

MAICORD_TEST_ENTRY(maicord_game_mentions_tests_entry) {
    maicord::test_game_mentions(maicord::check);
    ::maicord::test_process_exit(maicord::g_failures ? 1 : 0);
}
