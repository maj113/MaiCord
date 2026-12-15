#include "maicord/app/account/account_profile_edit.hpp"
#include "maicord/core/memory.hpp"
#include "maicord/model/user/profile_editor.hpp"
#include "../../support/rest_submit_hook.hpp"
#include "../../support/test_check.hpp"
#include "maicord/core/win32_kernel.hpp"

namespace maicord {
namespace profile_editor_test {

// The last request the transport saw; large bodies only record their size.
struct Capture {
    RestRouteKey route;
    u32 submissions, large_submissions, target_bytes, body_bytes, timeout_ms, header_bytes;
    u8 target[kRestClientMaximumTargetBytes], body[4096], headers[256];
    bool json, large;
} capture;

bool same(const void* data, u32 bytes, Utf8View expected) noexcept {
    return utf8_equal({static_cast<const char*>(data), bytes}, expected);
}
// Exact target and body of a valid request.
bool writes(const ProfileEditRequest& request, Utf8View target, Utf8View body) noexcept {
    u8 t[kProfileEditMaximumTargetBytes], b[2048];
    const auto written_target = profile_edit_write_target(request, {t, sizeof(t)});
    const auto written_body = profile_edit_write_body(request, {b, sizeof(b)});
    const bool get = profile_edit_method(request.operation) == RestMethod::get;
    return profile_edit_request_valid(request) && written_target.ok && same(t, written_target.bytes, target) &&
           (get ? !written_body.ok && !body.bytes : written_body.ok && same(b, written_body.bytes, body)) &&
           (get || profile_edit_body_capacity(request) >= written_body.bytes);
}
ProfileEditRequest user_request(const UserPatch* patch) noexcept {
    ProfileEditRequest r{};
    r.operation = ProfileEditOperation::user_patch;
    r.user = patch;
    return r;
}
ProfileEditRequest profile_request(const ProfilePatch* patch, u64 guild = 0) noexcept {
    ProfileEditRequest r{};
    r.operation = guild ? ProfileEditOperation::member_profile_patch : ProfileEditOperation::user_profile_patch;
    r.guild_id = guild;
    r.profile = patch;
    return r;
}
ProfileEditRequest member_request(const MemberEditPatch* patch) noexcept {
    ProfileEditRequest r{};
    r.operation = ProfileEditOperation::member_patch;
    r.guild_id = 10;
    r.member = patch;
    return r;
}

constexpr Utf8View kAvatarUri = utf8_literal("data:image/png;base64,iVBORw0KGgo=");
constexpr Utf8View kBannerUri = utf8_literal("data:image/gif;base64,R0lGODlhAQABAAAAACw=");

// The official client's PATCH bodies: only changed fields, in its key order.
void test_protocol() noexcept {
    const auto me = utf8_literal("/api/v9/users/@me");
    const auto me_profile = utf8_literal("/api/v9/users/@me/profile");
    UserPatch name{};
    name.fields = user_patch_global_name;
    name.global_name = utf8_literal("Ada \"Q\" L\xC3\xB6we");
    check(writes(user_request(&name), me, utf8_literal("{\"global_name\":\"Ada \\\"Q\\\" L\xC3\xB6we\"}")),
          "profile edit: a display name alone PATCHes /users/@me, JSON-escaped");
    name.global_name = {};
    check(writes(user_request(&name), me, utf8_literal(R"({"global_name":""})")),
          "profile edit: clearing the display name sends an empty string");
    UserPatch avatar{};
    avatar.fields = user_patch_avatar;
    avatar.avatar = kAvatarUri;
    avatar.avatar_description = utf8_literal("cat photo");
    check(writes(user_request(&avatar), me,
                 utf8_literal(R"({"avatar":"data:image/png;base64,iVBORw0KGgo=","avatar_description":"cat photo"})")),
          "profile edit: a new avatar is a data URI with its description");
    avatar.avatar = {};
    avatar.avatar_description = {};
    check(writes(user_request(&avatar), me, utf8_literal(R"({"avatar":null})")),
          "profile edit: removing the avatar sends null");
    UserPatch all{};
    all.fields = user_patch_avatar | user_patch_global_name | user_patch_avatar_decoration;
    all.avatar = kAvatarUri;
    all.global_name = utf8_literal("Ada");
    all.avatar_decoration_sku = 1144058522808614923ull;
    check(writes(user_request(&all), me,
                 utf8_literal(R"({"avatar":"data:image/png;base64,iVBORw0KGgo=","global_name":"Ada",)"
                              R"("avatar_decoration_sku_id":"1144058522808614923"})")),
          "profile edit: avatar, name and decoration keep the client's key order");
    UserPatch decoration{};
    decoration.fields = user_patch_avatar_decoration;
    check(writes(user_request(&decoration), me, utf8_literal(R"({"avatar_decoration_sku_id":null})")),
          "profile edit: removing the decoration sends a null sku");
    UserPatch styled{};
    styled.fields = user_patch_name_style | user_patch_nameplate;
    styled.name_style = {12, 2, 2, {0x5865F2, 0xEB459E}};
    styled.nameplate_sku = 1344802364934062152ull;
    check(writes(user_request(&styled), me,
                 utf8_literal(R"({"nameplate_sku_id":"1344802364934062152","display_name_font_id":12,)"
                              R"("display_name_effect_id":2,"display_name_colors":[5793266,15418782]})")),
          "profile edit: a display name style and a nameplate PATCH /users/@me");
    styled.name_style = {};
    styled.nameplate_sku = 0;
    check(writes(user_request(&styled), me,
                 utf8_literal(R"({"nameplate_sku_id":null,"display_name_font_id":null,)"
                              R"("display_name_effect_id":null,"display_name_colors":null})")),
          "profile edit: removing the style and the nameplate sends nulls");
    styled.name_style = {12, 2, 0, {}};
    check(!profile_edit_request_valid(user_request(&styled)), "profile edit: a style needs a colour");
    styled.fields = user_patch_name_style;
    styled.name_style = profile_name_style_with_effect({}, profile_name_effect_index(7));
    check(styled.name_style.color_count == 5 &&
              writes(user_request(&styled), me,
                     utf8_literal(R"({"display_name_font_id":11,"display_name_effect_id":7,)"
                                  R"("display_name_colors":[16683586,3534206,16769095,16731346,5793266]})")),
          "profile edit: Prism sends its five-colour palette, as the official client does");
    styled.name_style.color_count = 6;
    check(!profile_edit_request_valid(user_request(&styled)), "profile edit: a style takes at most five colours");
    const auto gummy = profile_name_style_with_effect({8, 2, 2, {1, 2}}, profile_name_effect_index(8));
    check(gummy.font == 8 && gummy.effect == 8 && gummy.color_count == 4 && gummy.colors[0] == 0xE9A9D5,
          "profile style: a palette effect starts from its own palette");
    MemberEditPatch member_style{};
    member_style.fields = member_edit_name_style | member_edit_nameplate;
    member_style.name_style = {3, 4, 1, {0xF42098, 0}};
    member_style.nameplate_sku = 77;
    check(writes(member_request(&member_style), utf8_literal("/api/v9/guilds/10/members/@me"),
                 utf8_literal(R"({"collectibles":{"nameplate":{"sku_id":"77"}},"display_name_font_id":3,)"
                              R"("display_name_effect_id":4,"display_name_colors":[15999128]})")),
          "profile edit: a server style and nameplate PATCH the member like the official client");
    member_style.fields = member_edit_nameplate;
    member_style.name_style = {};
    member_style.nameplate_sku = 0;
    check(writes(member_request(&member_style), utf8_literal("/api/v9/guilds/10/members/@me"),
                 utf8_literal(R"({"collectibles":{"nameplate":null}})")),
          "profile edit: removing a server nameplate sends a null nameplate");

    ProfilePatch text{};
    text.fields = profile_patch_bio | profile_patch_pronouns;
    text.bio = utf8_literal("Line one\nTab\there \"quoted\"");
    text.pronouns = utf8_literal("she/her");
    check(writes(profile_request(&text), me_profile,
                 utf8_literal(R"({"bio":"Line one\nTab\there \"quoted\"","pronouns":"she/her"})")),
          "profile edit: bio and pronouns PATCH /users/@me/profile");
    ProfilePatch everything{};
    everything.fields = profile_patch_banner | profile_patch_bio | profile_patch_pronouns | profile_patch_accent |
                        profile_patch_theme | profile_patch_collectibles;
    everything.banner = kBannerUri;
    everything.accent_color = 0x5865F2;
    everything.theme_colors[0] = 0x112233;
    everything.theme_colors[1] = 0xABCDEF;
    everything.collectibles[0] = 11;
    everything.collectibles[1] = 22;
    everything.collectible_count = 2;
    check(writes(profile_request(&everything), me_profile,
                 utf8_literal(R"({"banner":"data:image/gif;base64,R0lGODlhAQABAAAAACw=","bio":"","pronouns":"",)"
                              R"("accent_color":5793266,"theme_colors":[1122867,11259375],)"
                              R"("collectibles_sku_ids":["11","22"]})")),
          "profile edit: banner, bio, pronouns, accent, theme and collectibles in order");
    ProfilePatch removal{};
    removal.fields = profile_patch_banner | profile_patch_theme | profile_patch_accent | profile_patch_collectibles;
    removal.theme = ProfileThemePatch::none;
    removal.accent_none = true;
    check(writes(profile_request(&removal), me_profile,
                 utf8_literal(R"({"banner":null,"accent_color":null,"theme_colors":null,"collectibles_sku_ids":[]})")),
          "profile edit: removals send null and an empty collectibles list");

    const auto member_target = utf8_literal("/api/v9/guilds/10/members/@me");
    const auto member_profile = utf8_literal("/api/v9/guilds/10/profile/@me");
    MemberEditPatch nick{};
    nick.fields = member_edit_nick | member_edit_avatar | member_edit_avatar_decoration;
    nick.avatar = kAvatarUri;
    nick.avatar_decoration_sku = 7;
    check(writes(member_request(&nick), member_target,
                 utf8_literal(R"({"nick":"","avatar":"data:image/png;base64,iVBORw0KGgo=","avatar_decoration_sku_id":"7"})")),
          "profile edit: server nickname reset, avatar and decoration share the member PATCH");
    ProfilePatch reset{};
    reset.fields = profile_patch_theme | profile_patch_banner;
    reset.theme = ProfileThemePatch::reset;
    check(writes(profile_request(&reset, 10), member_profile, utf8_literal(R"({"banner":null,"theme_colors":[null,null]})")),
          "profile edit: Reset Theme sends [null,null] to the member profile");
    const auto route = profile_edit_route(profile_request(&reset, 10));
    check(route.major == RestMajorParameter::guild && route.major_key == 10 &&
              route.method == RestMethod::patch,
          "profile edit: member saves are guild-major PATCHes");

    ProfileEditRequest fetch{};
    fetch.operation = ProfileEditOperation::profile_fetch;
    fetch.id = 42;
    check(writes(fetch,
                 utf8_literal("/api/v9/users/42/profile?with_mutual_guilds=false&with_mutual_friends=false"
                              "&with_mutual_friends_count=false"),
                 {}),
          "profile edit: the editor loads the profile without mutuals");
    fetch.guild_id = 10;
    check(writes(fetch,
                 utf8_literal("/api/v9/users/42/profile?with_mutual_guilds=false&with_mutual_friends=false"
                              "&with_mutual_friends_count=false&guild_id=10"),
                 {}),
          "profile edit: the per-server tab adds its guild");
    ProfileEditRequest owned{};
    owned.operation = ProfileEditOperation::collectibles;
    check(writes(owned, utf8_literal("/api/v9/users/@me/collectibles-purchases?variants_return_style=2"), {}),
          "profile edit: owned collectibles come from collectibles-purchases");
    ProfileEditRequest product{};
    product.operation = ProfileEditOperation::collectible_product;
    product.id = 99;
    check(writes(product, utf8_literal("/api/v9/collectibles-products/99"), {}),
          "profile edit: an effect's layers come from its product");

    // Rejections: each differs from a valid request by one property.
    UserPatch url{};
    url.fields = user_patch_avatar;
    url.avatar = utf8_literal("https://cdn.example/a.png");
    bool rejected = !profile_edit_request_valid(user_request(&url));
    UserPatch stray{};
    stray.fields = user_patch_global_name;
    stray.avatar = kAvatarUri;
    rejected = rejected && !profile_edit_request_valid(user_request(&stray));
    UserPatch long_name{};
    long_name.fields = user_patch_global_name;
    long_name.global_name = utf8_literal("123456789012345678901234567890123");
    rejected = rejected && !profile_edit_request_valid(user_request(&long_name));
    ProfilePatch member_accent{};
    member_accent.fields = profile_patch_accent;
    rejected = rejected && !profile_edit_request_valid(profile_request(&member_accent, 10)) &&
               profile_edit_request_valid(profile_request(&member_accent));
    ProfilePatch main_reset{};
    main_reset.fields = profile_patch_theme;
    main_reset.theme = ProfileThemePatch::reset;
    rejected = rejected && !profile_edit_request_valid(profile_request(&main_reset));
    ProfilePatch zero_sku{};
    zero_sku.fields = profile_patch_collectibles;
    zero_sku.collectible_count = 1;
    rejected = rejected && !profile_edit_request_valid(profile_request(&zero_sku));
    ProfileEditRequest no_guild = member_request(&nick);
    no_guild.guild_id = 0;
    rejected = rejected && !profile_edit_request_valid(no_guild);
    check(rejected, "profile edit: malformed requests are rejected");
}

void test_transport() noexcept {
    RestClient details{};
    capture = {};
    UserPatch name{};
    name.fields = user_patch_global_name;
    name.global_name = utf8_literal("Ada");
    auto request = user_request(&name);
    const auto submitted = account_profile_edit_submit(&details, &request, 5);
    check(submitted.ok() && capture.submissions == 1 && !capture.large && capture.json &&
              same(capture.target, capture.target_bytes, utf8_literal("/api/v9/users/@me")) &&
              same(capture.body, capture.body_bytes, utf8_literal(R"({"global_name":"Ada"})")) &&
              capture.route.method == RestMethod::patch,
          "profile edit transport: a small save goes out as one JSON PATCH");
    // An avatar data URI over the ordinary ceiling takes the large path.
    const u32 bytes = 200 * 1024;
    auto* uri = static_cast<char*>(VirtualAlloc(nullptr, bytes, MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE));
    bool large = false;
    if (uri) {
        copy_bytes(uri, "data:image/png;base64,", 22);
        for (u32 i = 22; i < bytes; ++i) uri[i] = 'A';
        UserPatch avatar{};
        avatar.fields = user_patch_avatar;
        avatar.avatar = {uri, bytes};
        request = user_request(&avatar);
        capture = {};
        large = account_profile_edit_submit(&details, &request, 6).ok() && capture.large_submissions == 1 &&
                capture.large && capture.body_bytes == bytes + 13 && capture.timeout_ms >= 60'000;
        VirtualFree(uri, 0, MEM_RELEASE);
    }
    check(large, "profile edit transport: image saves use the large body path with a long timeout");
    ProfileEditRequest fetch{};
    fetch.operation = ProfileEditOperation::profile_fetch;
    fetch.id = 42;
    capture = {};
    check(account_profile_edit_submit(&details, &fetch, 7).ok() && capture.submissions == 1 && !capture.body_bytes &&
              capture.route.method == RestMethod::get,
          "profile edit transport: loads are bodyless GETs");
    // A new image carries the MD5 of the picked original file, as the official client reports it.
    constexpr auto md5 = utf8_literal("0123456789abcdef0123456789abcdef");
    UserPatch picked{};
    picked.fields = user_patch_avatar;
    picked.avatar = kAvatarUri;
    picked.avatar_md5 = md5;
    auto picked_request = user_request(&picked);
    capture = {};
    check(account_profile_edit_submit(&details, &picked_request, 8).ok() &&
              same(capture.headers, capture.header_bytes,
                   utf8_literal("X-Discord-Original-MD5: user_default_profile_avatar=\"0123456789abcdef0123456789abcdef\"\r\n")),
          "profile edit transport: a new avatar reports its original's MD5 header");
    picked.avatar_md5 = {};
    capture = {};
    check(account_profile_edit_submit(&details, &picked_request, 9).ok() && !capture.header_bytes,
          "profile edit transport: no MD5 means no header");
    u8 value[96];
    ProfilePatch banner{};
    banner.fields = profile_patch_banner;
    banner.banner = kBannerUri;
    banner.banner_md5 = md5;
    MemberEditPatch member_avatar{};
    member_avatar.fields = member_edit_avatar;
    member_avatar.avatar = kAvatarUri;
    member_avatar.avatar_md5 = md5;
    const auto banner_value = profile_edit_write_md5(profile_request(&banner), {value, sizeof(value)});
    const bool banner_ok = same(value, banner_value, utf8_literal("user_default_profile_banner=\"0123456789abcdef0123456789abcdef\""));
    const auto guild_banner_value = profile_edit_write_md5(profile_request(&banner, 10), {value, sizeof(value)});
    const bool guild_banner_ok =
        same(value, guild_banner_value, utf8_literal("user_guild_profile_banner=\"0123456789abcdef0123456789abcdef\""));
    const auto member_value = profile_edit_write_md5(member_request(&member_avatar), {value, sizeof(value)});
    check(banner_ok && guild_banner_ok &&
              same(value, member_value, utf8_literal("user_guild_profile_avatar=\"0123456789abcdef0123456789abcdef\"")),
          "profile edit: MD5 keys follow the image: default and per-server avatar and banner");
    banner.banner_md5 = utf8_literal("0123456789ABCDEF0123456789abcdef");
    check(!profile_edit_request_valid(profile_request(&banner)), "profile edit: an MD5 must be 32 lowercase hex digits");
    banner.banner_md5 = md5;
    banner.banner = {};
    check(!profile_edit_request_valid(profile_request(&banner)), "profile edit: an MD5 needs its image");
}

void test_decode() noexcept {
    static u32 structurals[4096];
    const auto body = utf8_literal(
        R"({"user":{"id":"42","username":"ada","global_name":"Ada","avatar":"a_0123456789abcdef0123456789abcdef",)"
        R"("avatar_decoration_data":{"asset":"a_dec","sku_id":"1144"},"banner":null},)"
        R"("user_profile":{"bio":"Hi","pronouns":"she/her","banner":"b1","accent_color":5793266,)"
        R"("theme_colors":[1,2],"collectibles":[{"sku_id":"800","type":1},{"sku_id":"900","type":3}]},)"
        R"("guild_member":{"nick":"Server Ada","avatar":null,"avatar_decoration_data":null},)"
        R"("guild_member_profile":{"bio":"","pronouns":"they","banner":null,"theme_colors":[null,null]},)"
        R"("premium_type":2})");
    ProfileEditSaved saved{};
    const bool decoded = profile_edit_decode_profile(body, {structurals, 4096}, 42, 10, &saved);
    check(decoded && utf8_equal(saved.global_name.view(), utf8_literal("Ada")) && saved.decoration_sku == 1144 &&
              utf8_equal(saved.decoration_asset.view(), utf8_literal("a_dec")) && saved.has_theme &&
              saved.theme_colors[1] == 2 && saved.has_accent && saved.accent_color == 5793266 &&
              saved.collectible_count == 2 &&
              profile_edit_collectible({saved.collectibles, saved.collectible_count},
                                       ProfileCollectibleType::profile_effect) == 800 &&
              utf8_equal(saved.nick.view(), utf8_literal("Server Ada")) &&
              !saved.has_member_theme && utf8_equal(saved.member_pronouns.view(), utf8_literal("they")) &&
              saved.premium_type == 2,
          "profile decode: the editor reads user, profile, member and member profile values");
    check(!profile_edit_decode_profile(body, {structurals, 4096}, 43, 0, &saved),
          "profile decode: another user's profile is rejected");
    const auto styled = utf8_literal(
        R"({"user":{"id":"42","username":"ada","avatar_decoration_data":null,)"
        R"("display_name_styles":{"font_id":12,"effect_id":2,"colors":[1,2,3]},)"
        R"("collectibles":{"nameplate":{"asset":"nameplates/n/angel/","sku_id":"55","palette":"bubble_gum"}}},)"
        R"("user_profile":{},"guild_member":{"nick":null,"avatar_decoration_data":null,"display_name_styles":null,)"
        R"("collectibles":{"nameplate":null}},)"
        R"("guild_member_profile":{},"premium_type":2})");
    check(profile_edit_decode_profile(styled, {structurals, 4096}, 42, 10, &saved) && saved.name_style.font == 12 &&
              saved.name_style.effect == 2 && saved.name_style.color_count == 3 && saved.name_style.colors[2] == 3 &&
              saved.nameplate_sku == 55 &&
              utf8_equal(saved.nameplate_asset.view(), utf8_literal("nameplates/n/angel/")) &&
              !profile_name_style_set(saved.member_name_style) && !saved.member_nameplate_sku,
          "profile decode: display name styles and nameplates of the user and the member");

    ProfileEditErrors errors{};
    const auto invalid = utf8_literal(
        R"({"code":50035,"errors":{"bio":{"_errors":[{"code":"BASE_TYPE_MAX_LENGTH","message":"Must be 190 or fewer in length."}]},)"
        R"("avatar_decoration_sku_id":{"_errors":[{"code":"X","message":"Not owned."}]}},"message":"Invalid Form Body"})");
    check(profile_edit_decode_errors(invalid, {structurals, 4096}, &errors) && errors.code == 50035 &&
              utf8_equal(errors.fields[static_cast<u32>(ProfileEditErrorField::bio)].view(),
                         utf8_literal("Must be 190 or fewer in length.")) &&
              utf8_equal(errors.fields[static_cast<u32>(ProfileEditErrorField::misc)].view(), utf8_literal("Not owned.")) &&
              utf8_equal(errors.message.view(), utf8_literal("Invalid Form Body")),
          "profile errors: 50035 field errors flatten to their first message");
    const auto username = utf8_literal(R"({"code":50035,"errors":{"username":{"_errors":[{"message":"Bad name"}]}}})");
    check(profile_edit_decode_errors(username, {structurals, 4096}, &errors) && errors.username &&
              utf8_equal(errors.fields[static_cast<u32>(ProfileEditErrorField::nick)].view(), utf8_literal("Bad name")),
          "profile errors: a username error marks the account and shows as the nickname's");
    const auto limited = utf8_literal(R"({"message":"You are being rate limited.","retry_after":1.5,"global":false})");
    check(profile_edit_decode_errors(limited, {structurals, 4096}, &errors) && !errors.code &&
              utf8_equal(errors.message.view(), utf8_literal("You are being rate limited.")),
          "profile errors: other failures keep their message");
    const auto style_errors = utf8_literal(
        R"({"code":50035,"errors":{"display_name_colors":{"_errors":[{"message":"Too many colors."}]},)"
        R"("nameplate_sku_id":{"_errors":[{"message":"Not owned."}]}}})");
    check(profile_edit_decode_errors(style_errors, {structurals, 4096}, &errors) &&
              utf8_equal(errors.fields[static_cast<u32>(ProfileEditErrorField::name_style)].view(),
                         utf8_literal("Too many colors.")) &&
              utf8_equal(errors.fields[static_cast<u32>(ProfileEditErrorField::nameplate)].view(),
                         utf8_literal("Not owned.")),
          "profile errors: name style and nameplate errors show beside their fields");

    ProfileCollectible owned[8]{};
    const auto purchases = utf8_literal(
        R"([{"sku_id":"1","name":"Cat Ears","items":[{"type":0,"sku_id":"1","asset":"a_cat","label":""}]},)"
        R"({"sku_id":"2","name":"Snow","items":[{"type":1,"sku_id":"2","title":"Snowfall","thumbnailPreviewSrc":"https://cdn.discordapp.com/x.png"}]},)"
        R"({"sku_id":"3","name":"Bundle","items":[{"type":2,"sku_id":"3"}],"variants":[{"sku_id":"4","name":"Red",)"
        R"("items":[{"type":0,"sku_id":"4","asset":"red","label":"Red Ears"}]}]},)"
        R"({"sku_id":"1","name":"Cat Ears","items":[{"type":0,"sku_id":"1","asset":"a_cat"}]}])");
    const u32 count = profile_edit_decode_collectibles(purchases, {structurals, 4096}, {owned, 8});
    check(count == 4 && owned[0].sku == 1 && utf8_equal(owned[0].label.view(), utf8_literal("Cat Ears")) &&
              utf8_equal(owned[0].asset.view(), utf8_literal("a_cat")) &&
              owned[1].type == ProfileCollectibleType::profile_effect &&
              utf8_equal(owned[1].label.view(), utf8_literal("Snowfall")) && owned[2].sku == 3 &&
              owned[2].type == ProfileCollectibleType::nameplate &&
              utf8_equal(owned[2].label.view(), utf8_literal("Bundle")) && owned[3].sku == 4 &&
              utf8_equal(owned[3].label.view(), utf8_literal("Red Ears")),
          "profile collectibles: owned decorations, effects and nameplates, variants flattened, duplicates once");
    check(profile_edit_decode_collectibles(utf8_literal("{\"oops\":1}"), {structurals, 4096}, {owned, 8}) == ~0u,
          "profile collectibles: a malformed body is reported");
}

} // namespace profile_editor_test

static RestClientSubmitResult submit_stub(RestClient*,
                                          const RestClientRequest& request) noexcept {
    auto& c = profile_editor_test::capture;
    ++c.submissions;
    c.large = false;
    c.route = request.route;
    c.timeout_ms = request.timeout_ms;
    c.json = request.json_body;
    if (request.target.count > sizeof(c.target) || request.body.count > sizeof(c.body))
        return {RestClientSubmitError::body_capacity};
    c.target_bytes = request.target.count;
    c.body_bytes = request.body.count;
    copy_bytes(c.target, request.target.data, request.target.count);
    copy_bytes(c.body, request.body.data, request.body.count);
    c.header_bytes = request.extra_headers.count <= sizeof(c.headers) ? request.extra_headers.count : 0;
    copy_bytes(c.headers, request.extra_headers.data, c.header_bytes);
    return {RestClientSubmitError::none};
}
static RestClientSubmitResult submit_large_stub(RestClient*,
                                                const RestClientRequest& request) noexcept {
    auto& c = profile_editor_test::capture;
    ++c.large_submissions;
    c.large = true;
    c.route = request.route;
    c.timeout_ms = request.timeout_ms;
    c.json = request.json_body;
    c.target_bytes = request.target.count <= sizeof(c.target) ? request.target.count : 0;
    copy_bytes(c.target, request.target.data, c.target_bytes);
    c.body_bytes = request.body.count;
    return {RestClientSubmitError::none};
}
static bool cancel_stub(RestClient*, u64) noexcept { return true; }

} // namespace maicord

extern "C" __declspec(noreturn) void WINAPI maicord_profile_editor_entry() noexcept {
    maicord::rest_install_hooks({.submit = maicord::submit_stub,
        .submit_large = maicord::submit_large_stub,
        .cancel = maicord::cancel_stub});
    using namespace maicord::profile_editor_test;
    test_protocol();
    test_transport();
    test_decode();
    maicord::test_exit(maicord::g_failures, "profile editor");
}
