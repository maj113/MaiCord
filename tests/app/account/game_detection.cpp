// Game detection's formats: Discord's detectable list (decode, the image build, the image as saved and loaded again,
// the refresh against a fake server with ETags and 304s) and the saved games record.
#include "maicord/app/account/game_detection.hpp"
#include "maicord/app/update/https.hpp"
#include "maicord/core/crc32.hpp"
#include "maicord/core/memory.hpp"
#include "maicord/core/scratch_pages.hpp"
#include "../../support/test_check.hpp"

namespace maicord::game_detection_test {
bool same(Utf8View a, Utf8View b) noexcept { return utf8_equal(a, b); }

constexpr u64 kRoblox = 363445589247131668ull;
constexpr u64 kMinecraft = 1402418491272986635ull;
constexpr Utf8View kRobloxDirectory = utf8_literal("c:/users/u/appdata/local/roblox/versions/version-1/");

// Discord's own entries (cdn.discordapp.com/detectables/games-v1.json, store SKUs left out), plus a game it knows
// only by SKU and one with macOS executables alone.
constexpr Utf8View kGames = utf8_literal(
    R"([{"aliases":["Garry's Mod"],"executables":[{"arguments":"-game garrysmod","name":"hl2.exe","os":"win32"},)"
    R"({"arguments":"-game garrysmod","name":">hl2_osx","os":"darwin"},{"name":"win64/gmod.exe","os":"win32"},)"
    R"({"name":"bin/gmad.exe","os":"win32"},{"arguments":"-game garrysmod","name":">hl2.exe","os":"win32"},)"
    R"({"arguments":"-game garrysmod","name":"garrysmod/hl2.exe","os":"win32"}],"id":"356879032584896512",)"
    R"("name":"Garry's Mod"},{"executables":[{"arguments":"-game tf","name":">hl2.exe","os":"win32"},)"
    R"({"arguments":"-game tf","name":"hl2tf.exe","os":"win32"},{"arguments":"-game tf","name":">hl2_osx",)"
    R"("os":"darwin"}],"id":"356888577310851072","name":"Team Fortress 2"},{"aliases":["Stardew Valley"],)"
    R"("executables":[{"name":"stardew valley.exe","os":"win32"},{"name":"stardew valley/stardew valley.exe",)"
    R"("os":"win32"}],"id":"359509387670192128","name":"Stardew Valley"},{"aliases":["Roblox"],"executables":)"
    R"([{"name":"roblox.exe","os":"win32"},{"name":"robloxplayerbeta.exe","os":"win32"},{"name":"roblox.app",)"
    R"("os":"darwin"}],"id":"363445589247131668","name":"ROBLOX"},{"aliases":["Counter-Strike 2"],"executables":)"
    R"([{"name":"win64/cs2.exe","os":"win32"}],"id":"1158877933042143272","name":"Counter-Strike 2"},)"
    R"({"aliases":["Terraria"],"executables":[{"name":"terraria.app","os":"darwin"},{"name":"terraria/terraria.exe",)"
    R"("os":"win32"},{"name":"terraria.bin.x86","os":"linux"},{"name":"terraria.exe","os":"win32"}],)"
    R"("id":"1402418344912752671","name":"Terraria"},{"executables":[{"arguments":"net.minecraft.client.main.Main",)"
    R"("name":">java","os":"darwin"},{"arguments":"net.minecraft.client.main.Main","name":">javaw.exe","os":"win32"},)"
    R"({"name":"minecraft.windows.exe","os":"win32"}],"id":"1402418491272986635",)"
    R"("name":"Minecraft"},{"executables":[{"name":"league of legends.exe","os":"win32"},{"is_launcher":true,)"
    R"("name":"leagueclientux.exe","os":"win32"},{"name":"league of legends.app","os":"darwin"}],)"
    R"("id":"1402418696126992445","name":"League of Legends"},{"id":"1","name":"Store only",)"
    R"("third_party_skus":[{"distributor":"steam","id":"1"}]},{"executables":[{"name":"mac only.app","os":"darwin"}],)"
    R"("id":"2","name":"Mac only"}])");
// GET /games/detectable/exclusions as Discord answers it.
constexpr Utf8View kExclusions = utf8_literal(
    R"({"executables":["brocrashreporter.exe","crashreportclient.exe","install.exe","launcher.exe",)"
    R"("unitycrashhandler64.exe","UE4PrereqSetup_x64.exe"],"patterns":["vcredist.*\\.exe$","^(a|b)\\.exe"]})");

alignas(8) u8 g_image[64 * 1024];
u32 g_structurals[16384];
DetectableGameRow g_rows[64];
DetectableKey g_keys[128];
char g_text[16384];
DetectableBuildScratch scratch() noexcept {
    return {{g_structurals, 16384}, {g_rows, 64}, {g_keys, 128}, {g_text, sizeof(g_text)}};
}
DetectableList fixture_list() noexcept {
    const u32 bytes = detectable_list_build({kGames, kExclusions, {}, utf8_literal("W/\"g1\""),
                                             utf8_literal("W/\"e1\""), 1000, 2000},
                                            scratch(), {g_image, sizeof(g_image)});
    DetectableList list{};
    detectable_list_view({g_image, bytes}, &list);
    return list;
}

GameProcess process(Utf8View path, u32 pid, bool windowed = true, Utf8View arguments = {}) noexcept {
    return {path, arguments, pid, windowed};
}
char g_paths[8][160];
Utf8View roblox(u32 slot, Utf8View file) noexcept {
    copy_bytes(g_paths[slot], kRobloxDirectory.data, kRobloxDirectory.bytes);
    copy_bytes(g_paths[slot] + kRobloxDirectory.bytes, file.data, file.bytes);
    return {g_paths[slot], kRobloxDirectory.bytes + file.bytes};
}
DetectableList g_list;

void decode() noexcept {
    g_list = fixture_list();
    const auto* h = g_list.header;
    check(h && h->game_count == 9 && h->games_checked_ms == 1000 && h->exclusions_checked_ms == 2000 &&
              same({h->games_etag, h->games_etag_bytes}, utf8_literal("W/\"g1\"")),
          "decode: games with executables are kept (not SKU-only ones), with the ETags");
    const auto gmod = detectable_list_game(g_list, 0);
    check(gmod.application_id == 356879032584896512ull && same(gmod.name, utf8_literal("Garry's Mod")) &&
              same(gmod.executables,
                   utf8_literal("hl2.exe?-game garrysmod|>hl2_osx?-game garrysmod|win64/gmod.exe|"
                                "bin/gmad.exe|>hl2.exe?-game garrysmod|"
                                "garrysmod/hl2.exe?-game garrysmod")),
          "decode: executables of every system keep their path, >, arguments (lowercase)");
    const Utf8View exclusions{g_list.text + h->games_text_bytes, h->exclusions_bytes};
    const Utf8View patterns{exclusions.data + exclusions.bytes, h->patterns_bytes};
    check(same(exclusions, utf8_literal("brocrashreporter.exe|crashreportclient.exe|install.exe|launcher.exe|"
                                        "unitycrashhandler64.exe|ue4prereqsetup_x64.exe")) &&
              same(patterns, utf8_literal("vcredist.*\\.exe$")),
          "decode: exclusions are lowercased; patterns outside the supported subset are dropped");
    check(!detectable_list_build({utf8_literal("[{\"id\":"), {}, {}, {}, {}, 0, 0}, scratch(),
                                 {g_image + 32768, 32768}) &&
              !detectable_list_build({kGames, {}, {}, {}, {}, 0, 0}, scratch(), {g_image + 32768, 256}),
          "decode: malformed JSON or an image that does not fit builds nothing");
    g_list = fixture_list();
}

void image() noexcept {
    alignas(8) static u8 copy[64 * 1024];
    const u32 bytes = g_list.header->bytes;
    copy_bytes(copy, g_image, bytes);
    DetectableList loaded{};
    const GameProcess player[]{process(roblox(0, utf8_literal("robloxplayerbeta.exe")), 100)};
    check(detectable_list_view({copy, bytes}, &loaded) && loaded.header->game_count == 9 &&
              game_detection_select({}, loaded, {player, 1}, 0, 0).application_id == kRoblox,
          "image: a saved image read back matches as the built one");
    const auto refuse = [&](u32 offset, u8 value, u32 size) noexcept {
        copy_bytes(copy, g_image, bytes);
        copy[offset] = value;
        DetectableList view{};
        return !detectable_list_view({copy, size}, &view) && !view.header;
    };
    const u32 keys = sizeof(DetectableImageHeader) + g_list.header->game_count * sizeof(DetectableGameRow);
    // Byte 7 of a key is its game index's top byte; byte 15 of a row its executables offset's.
    check(refuse(16, 'X', bytes) && refuse(0, 0, bytes - 1) && refuse(keys + 7, 0xFF, bytes) &&
              refuse(sizeof(DetectableImageHeader) + 15, 0xFF, bytes),
          "image: a wrong magic, a truncated file, a key past the games or a row past the text are refused");
}

// Issue #49: a Linux Minecraft is java running the client's main class, which Discord lists for macOS
// alone.
void native() noexcept {
    const GameProcess java[]{process(utf8_literal("/usr/lib/jvm/java-21-openjdk/bin/java"), 300, true,
                                     utf8_literal("net.minecraft.client.main.main\n"))};
    check(game_detection_select({}, g_list, {java, 1}, 0, 0).application_id == kMinecraft,
          "native: java running Minecraft's client is Minecraft");
}

// The fake server: the CDN's games list and the API's exclusions, each with an ETag, answering 304 to a matching
// If-None-Match; `games` and `exclusions` are what it serves, `games_tag`/`exclusions_tag` their ETags.
struct FakeServer {
    Utf8View games, exclusions, games_tag, exclusions_tag;
    bool offline;
    u32 requests, not_modified;
    // 0 plain; with Accept-Encoding: gzip, 1 a valid gzip body, 2 one with a wrong CRC-32, 3 one cut short.
    u8 gzip;
    bool asked_gzip;
};
UpdateTransportError fake_exchange(void* context, const UpdateHttpRequest& request, const HttpsExchangeOptions& options,
                                   UpdateHttpResponse* response) noexcept {
    auto& s = *static_cast<FakeServer*>(context);
    ++s.requests;
    reset_value(response);
    if (s.offline) return UpdateTransportError::connect;
    const bool games = same(request.host_name, utf8_literal("cdn.discordapp.com")) &&
                       same({request.target.data, request.target.count}, utf8_literal("/detectables/games-v1.json"));
    const bool exclusions = same(request.host_name, utf8_literal("discord.com")) &&
                            same({request.target.data, request.target.count},
                                 utf8_literal("/api/v9/games/detectable/exclusions"));
    if (!games && !exclusions) {
        response->status = 404;
        return UpdateTransportError::none;
    }
    const Utf8View body = games ? s.games : s.exclusions, tag = games ? s.games_tag : s.exclusions_tag;
    Utf8View sent{};
    for (u32 i = 0; i < options.headers.count; ++i)
        if (same(options.headers[i].name, utf8_literal("If-None-Match"))) sent = options.headers[i].value;
    copy_bytes(response->etag, tag.data, tag.bytes);
    response->etag_bytes = static_cast<u8>(tag.bytes);
    if (sent.bytes && same(sent, tag)) {
        ++s.not_modified;
        response->status = 304;
        return UpdateTransportError::none;
    }
    response->status = 200;
    s.asked_gzip |= options.accept_gzip;
    if (s.gzip && options.accept_gzip) {
        // A gzip member of stored deflate blocks, then CRC-32 and ISIZE (RFC 1952).
        static u8 packed[64 * 1024];
        constexpr u8 kHeader[10]{0x1f, 0x8b, 8, 0, 0, 0, 0, 0, 0, 0xff};
        copy_bytes(packed, kHeader, 10);
        u32 at = 10;
        for (u32 done = 0; done < body.bytes || !done;) {
            const u32 n = minimum<u32>(body.bytes - done, 0xFFFF);
            packed[at++] = done + n == body.bytes ? 1 : 0;
            const u8 lengths[4]{static_cast<u8>(n), static_cast<u8>(n >> 8), static_cast<u8>(~n),
                                static_cast<u8>(~n >> 8)};
            copy_bytes(packed + at, lengths, 4);
            copy_bytes(packed + at + 4, body.data + done, n);
            at += 4 + n;
            done += n;
            if (!n) break;
        }
        const u32 crc = crc32_extend(0, body.data, body.bytes) ^ (s.gzip == 2 ? 1u : 0u);
        for (u32 i = 0; i < 4; ++i) {
            packed[at + i] = static_cast<u8>(crc >> (8 * i));
            packed[at + 4 + i] = static_cast<u8>(body.bytes >> (8 * i));
        }
        at += 8;
        if (s.gzip == 3)
            at -= 20; // the end of the data and the trailer's CRC never arrive
        response->gzip = true;
        response->body_bytes = at;
        return request.sink(request.sink_context, {packed, at}) ? UpdateTransportError::none
                                                                : UpdateTransportError::sink;
    }
    response->body_bytes = body.bytes;
    return request.sink(request.sink_context, {reinterpret_cast<const u8*>(body.data), body.bytes})
               ? UpdateTransportError::none
               : UpdateTransportError::sink;
}
// Content-Encoding: gzip, as the CDN answers the official client: inflated and checked before the build.
void refresh_gzip() noexcept {
    FakeServer server{kGames, kExclusions, utf8_literal("W/\"g1\""), utf8_literal("W/\"e1\""), false, 0, 0, 1, false};
    const auto packed = detectable_refresh_run({fake_exchange, &server, {}, 5000});
    DetectableList list{};
    check(server.asked_gzip && packed.image && detectable_list_view({packed.image, packed.bytes}, &list) &&
              list.header->game_count == 9 && list.header->exclusions_bytes != 0,
          "gzip: the lists are asked for gzipped and inflated before the build");
    if (packed.image) pages_release(packed.image, packed.bytes);
    for (u8 damage = 2; damage <= 3; ++damage) {
        server.gzip = damage;
        check(!detectable_refresh_run({fake_exchange, &server, {}, 5000}).image,
              damage == 2 ? "gzip: a body whose CRC-32 does not match builds nothing"
                          : "gzip: a truncated body builds nothing");
    }
}

void refresh() noexcept {
    FakeServer server{kGames, kExclusions, utf8_literal("W/\"g1\""), utf8_literal("W/\"e1\""), true, 0, 0};
    check(!detectable_refresh_run({fake_exchange, &server, {}, 5000}).image && server.requests == 2,
          "refresh: offline with nothing saved yields nothing");
    server.offline = false;
    const auto first = detectable_refresh_run({fake_exchange, &server, {}, 5000});
    DetectableList list{};
    check(first.image && detectable_list_view({first.image, first.bytes}, &list) &&
              list.header->game_count == 9 && list.header->games_checked_ms == 5000 &&
              list.header->exclusions_checked_ms == 5000 &&
              same({list.header->games_etag, list.header->games_etag_bytes}, utf8_literal("W/\"g1\"")) &&
              same({list.header->exclusions_etag, list.header->exclusions_etag_bytes},
                   utf8_literal("W/\"e1\"")),
          "refresh: the first run fetches both lists and keeps their ETags");
    // A day later nothing changed: both answer 304 and the saved lists stay, checked again.
    const auto second = detectable_refresh_run({fake_exchange, &server, {first.image, first.bytes}, 90'000'000});
    DetectableList kept{};
    check(second.image && detectable_list_view({second.image, second.bytes}, &kept) &&
              server.not_modified == 2 && kept.header->game_count == 9 &&
              kept.header->games_checked_ms == 90'000'000 &&
              kept.header->exclusions_checked_ms == 90'000'000 && second.bytes == first.bytes &&
              bytes_equal(first.image + sizeof(DetectableImageHeader),
                          second.image + sizeof(DetectableImageHeader),
                          first.bytes - sizeof(DetectableImageHeader)),
          "refresh: 304s keep the saved lists as they were and note the check");
    server.games = utf8_literal(R"([{"executables":[{"name":"newgame.exe","os":"win32"}],"id":"77","name":"New"}])");
    server.games_tag = utf8_literal("W/\"g2\"");
    const auto third = detectable_refresh_run({fake_exchange, &server, {second.image, second.bytes}, 180'000'000});
    DetectableList changed{};
    check(third.image && detectable_list_view({third.image, third.bytes}, &changed) &&
              changed.header->game_count == 1 && detectable_list_game(changed, 0).application_id == 77 &&
              changed.header->exclusions_bytes == kept.header->exclusions_bytes && server.not_modified == 3 &&
              same({changed.header->games_etag, changed.header->games_etag_bytes}, utf8_literal("W/\"g2\"")),
          "refresh: a changed games list replaces the games and keeps the exclusions");
    server.offline = true;
    check(!detectable_refresh_run({fake_exchange, &server, {third.image, third.bytes}, 270'000'000}).image,
          "refresh: a failed run keeps the saved image");
    const DetectableRefreshResult* results[]{&first, &second, &third};
    for (const auto* r : results)
        if (r->image) pages_release(r->image, r->bytes);
}

void record() noexcept {
    RegisteredGames games{};
    const u32 seen = registered_games_seen(&games, utf8_literal("ROBLOX"), kRoblox);
    games.items[seen].last_played_ms = 1'700'000'000'000ull;
    games.items[seen].flags = registered_game_detection_off;
    check(registered_games_add(&games, utf8_literal("Lumen Drift"), utf8_literal("d:/games/lumen/lumen.exe")) &&
              registered_games_seen(&games, utf8_literal("ROBLOX"), kRoblox) == seen,
          "record: a detected game has one entry");
    u8 bytes[16384];
    RegisteredGames back{};
    const u32 size = registered_games_encode(games, {bytes, sizeof(bytes)});
    check(size && registered_games_decode({bytes, size}, &back) && back.count == 2 &&
              back.items[0].application_id == kRoblox && back.items[0].last_played_ms == 1'700'000'000'000ull &&
              back.items[0].flags == registered_game_detection_off && back.items[1].flags == registered_game_added &&
              same({back.items[1].executable, back.items[1].executable_bytes}, utf8_literal("d:/games/lumen/lumen.exe")),
          "record: entries keep their id, flags, last played time and path");
    check(!registered_games_decode({bytes, size - 1}, &back), "record: a truncated record is refused");
    RegisteredGames full{};
    for (u32 i = 0; i < kRegisteredGameMaximum; ++i) {
        const u32 slot = registered_games_seen(&full, utf8_literal("Game"), 1000 + i);
        full.items[slot].last_played_ms = 5000 - i;
    }
    full.items[kRegisteredGameMaximum - 2].flags = registered_game_detection_off;
    const u32 replaced = registered_games_seen(&full, utf8_literal("New"), 99);
    check(replaced == kRegisteredGameMaximum - 1 && full.count == kRegisteredGameMaximum &&
              full.items[replaced].application_id == 99,
          "record: a full list replaces the detected game played longest ago");
}
} // namespace maicord::game_detection_test

extern "C" __declspec(noreturn) void WINAPI maicord_game_detection_entry() noexcept {
    using namespace maicord::game_detection_test;
    decode();
    image();
    native();
    refresh();
    refresh_gzip();
    record();
    maicord::test_process_exit(maicord::g_failures ? 1 : 0);
}
