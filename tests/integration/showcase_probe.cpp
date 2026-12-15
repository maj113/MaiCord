#include "showcase_probe_internal.hpp"
// Website screenshots through the real renderer: a server channel with
// avatars, server tags, an image, a link embed, reactions, a reply, the full
// header and the member list, under the caption, in dark, light and gradient
// themes; the profile popout and full profile with an activity; Settings >
// Appearance; the slash command picker; a bot's answer with buttons; a
// theme-switch loop; and an animated hero where typing, messages, reactions and
// a slash command arrive through the timeline and rich store as the Gateway
// path applies them. Every name, message and image is invented and generated
// here. Opt-in (label showcase); frames go to
// MAICORD_UI_PROBE_CAPTURE_DIR as showcase-*.bmp, at 1440x900 DIP and 1x/2x.
#include "probe_capture.hpp"
#include "probe_surface.hpp"
#include "../support/ui_scene_fixtures.hpp"
#include "settings/catalog.hpp"
#include "shell/content_page.hpp"
#include "../../src/app/shell/app_icon.hpp"
#include "../../src/render/d3d11/renderer_caption.hpp"
#include "../../src/render/d3d11/renderer_draw.hpp"
#include "maicord/app/settings/client_theme.hpp"
#include "maicord/app/settings/client_theme_document.hpp"
#include "maicord/app/packages/mcfx.hpp"
#include "maicord/core/win32_kernel.hpp"
#include "maicord/core/hash.hpp"
#include "maicord/core/log.hpp"
#include "maicord/core/virtual_memory.hpp"
#include "maicord/media/core/asset.hpp"
#include "maicord/media/image/png.hpp"
#include "maicord/media/core/presentation_policy.hpp"
#include "maicord/model/guild/member_store.hpp"
#include "maicord/model/guild/display_order.hpp"
#include "maicord/model/guild/permission_bits.hpp"
#include "maicord/render/d3d11/layer_presentation.hpp"
#include "maicord/ui/guild/rail_scene.hpp"
#include "maicord/ui/guild/member_list_scene.hpp"
#include "maicord/ui/chat/composer/message_composer_scene.hpp"
#include "../support/composer_height_model.hpp"
#include "maicord/ui/chat/messages/text_coordinator.hpp"
#include "maicord/ui/shell/popup_scene.hpp"
#include "maicord/ui/widgets/presence.hpp"
#include "maicord/ui/account/friends_scene.hpp"
#include "maicord/ui/account/profile_media.hpp"
#include "maicord/ui/core/scene.hpp"
#include "maicord/ui/media/picker.hpp"
#include "maicord/ui/widgets/spinner.hpp"
#include "maicord/ui/chat/search/scene.hpp"
#include "maicord/ui/chat/messages/typing_presentation.hpp"
#include "maicord/ui/settings/scene.hpp"
#include "maicord/ui/shell/navigation_scene.hpp"
#include "maicord/ui/shell/caption_bar.hpp"
#include "maicord/ui/voice/panel.hpp"
#include "maicord/core/time.hpp"
#include "maicord/ui/guild/context_policy.hpp"
#include "maicord/ui/text/timestamp_format.hpp"
#include "maicord/ui/theme/style_projection.hpp"
#include "../support/test_user_bank.hpp"
#include "../support/presence_activities.hpp"
#include "../support/gateway_message_decode.hpp"
#include "maicord/core/text_bank.hpp"
#include "maicord/ui/chat/messages/component_media.hpp"

namespace maicord {
namespace {

// --- Fixture -------------------------------------------------------------
struct Person {
    u64 id;
    const char* name;
    const char* username;
    u64 role;
    GuildMemberStatus status;
    u32 colors[2];
    const char* activity;
    const char* emoji;
};
// Display names, roles, presence and avatar colours; all invented.
constexpr Person kPeople[]{
    {kSelf,
     "Mai",
     "mai",
     kRoleMaintainers,
     GuildMemberStatus::online,
     {0x5865f2, 0x9b6bff},
     "Shipping 0.8.4",
     nullptr},
    {11,
     "Ada Park",
     "ada.park",
     kRoleMaintainers,
     GuildMemberStatus::online,
     {0xf0a04b, 0xe0457b},
     "Reviewing pull requests",
     "\xF0\x9F\x9B\xA0\xEF\xB8\x8F"},
    {12,
     "Milo Reyes",
     "milo.makes",
     kRoleDesigners,
     GuildMemberStatus::online,
     {0x2bc0e4, 0x5b6cf0},
     "Playing Lumen Drift",
     nullptr},
    {13,
     "Juniper",
     "juniper.ink",
     kRoleDesigners,
     GuildMemberStatus::idle,
     {0x8bd17c, 0x2f9e8f},
     "Listening to Lab Radio",
     nullptr},
    {14,
     "Theo Lang",
     "theo.lang",
     kRoleContributors,
     GuildMemberStatus::online,
     {0xff9a8b, 0xff6a88},
     nullptr,
     nullptr},
    {15,
     "Priya N.",
     "priya.n",
     kRoleContributors,
     GuildMemberStatus::dnd,
     {0xa18cd1, 0xfbc2eb},
     "Deep in shaders",
     "\xF0\x9F\x8E\xA8"},
    {16,
     "Sam Okafor",
     "sam.okafor",
     0,
     GuildMemberStatus::online,
     {0xf6d365, 0xfda085},
     "Writing the theme docs",
     "\xE2\x9C\x8D\xEF\xB8\x8F"},
    {17, "Ezra Bloom", "ezra.bloom", 0, GuildMemberStatus::online, {0x43e97b, 0x38a3d1}, nullptr, nullptr},
    {18,
     "Lena Fischer",
     "lena.f",
     0,
     GuildMemberStatus::idle,
     {0x667eea, 0x764ba2},
     "Back in ten",
     "\xE2\x98\x95"},
    {19, "Kai", "kai.dev", 0, GuildMemberStatus::dnd, {0x30cfd0, 0x330867}, nullptr, nullptr},
    {20, "Rosa Lima", "rosa.lima", 0, GuildMemberStatus::offline, {0xfa709a, 0xfee140}, nullptr, nullptr},
    {21, "Noor", "noor", 0, GuildMemberStatus::offline, {0x96fbc4, 0x4fa3a5}, nullptr, nullptr},
    {kBot, "Lab Bot", "labbot", 0, GuildMemberStatus::online, {0xc471f5, 0x5b6cf0}, "Watching the builds", nullptr},
};
constexpr u32 kPeopleCount = sizeof(kPeople) / sizeof(kPeople[0]);

// Server tags: the badge is the tagged server's icon at 32 px.
struct Tag {
    u64 user, guild;
    const char *tag, *badge;
};
constexpr Tag kTags[]{{11, kGuild, "LAB", "5lab0badge"}, {12, kGuild, "LAB", "5lab0badge"},
                      {14, kGuild, "LAB", "5lab0badge"}, {13, 200, "PXL", "5pixel0badge"},
                      {16, 201, "OWL", "5owl0badge"},    {17, 203, "SYN", "5synth0badge"}};

struct Line {
    u64 author;
    u32 minutes, serial;
    const char* text;
};
constexpr Line kLines[]{
    {11, 52, 0,
     "Morning, everyone! \xE2\x98\x80\xEF\xB8\x8F The 0.8.4 release notes are pinned in <#302>."},
    {12, 20, 0,
     "Tried the **Aurora** gradient on my laptop and it idles at basically 0% CPU. "
     "Here's a palette study for the website:"},
    {14, 14, 0, "That sunset is gorgeous. Mind if we use it for the release banner?"},
    {16, 6, 0,
     "<@&902> writing up the theme docs next, draft is here: https://lab.example/notes/theme-gallery"},
};
constexpr u32 kLineCount = sizeof(kLines) / sizeof(kLines[0]);

// Display name styles (Settings > Profiles): a name's font and colour. In a server the name keeps the style's font and
// shows the role colour, as in the official client.
struct NameStyle {
    u64 user;
    u8 font;
    u32 color;
};
constexpr NameStyle kNameStyles[]{{12, 6, 0xb57bff}, {13, 16, 0x5fd3a5}, {18, 8, 0x8fa8ff}};
// The roles' enhanced colours (MaiCord Lab has ENHANCED_ROLE_COLORS): names, role mentions and reply names show the
// gradient from the role's colour to its second one.
struct RoleSeed {
    u64 id;
    const char* name;
    u32 position, color, secondary;
};
constexpr RoleSeed kLabRoles[]{{kRoleMaintainers, "Maintainers", 3, 0xf0b232, 0xff6a3d},
                               {kRoleDesigners, "Designers", 2, 0xeb6fa1, 0x9b6bff},
                               {kRoleContributors, "Contributors", 1, 0x3fbfa8, 0x7ee081}};

// MAICORD_SHOWCASE_GALLERY: Pixel Garden's #gallery instead, two pixel-art posts with reactions, under the server's
// own roles and members.
constexpr u64 kGalleryGuild = 200, kGalleryChannel = 400, kGalleryList = 2;
constexpr u64 kRoleGardeners = 911, kRoleSprouts = 912;
constexpr RoleSeed kGalleryRoles[]{{kRoleGardeners, "Gardeners", 2, 0x8bd17c, 0},
                                   {kRoleSprouts, "Sprouts", 1, 0xf6c177, 0}};
struct GalleryMember {
    u64 user, role;
};
constexpr GalleryMember kGalleryMembers[]{{13, kRoleGardeners}, {19, kRoleGardeners}, {kSelf, kRoleSprouts},
                                          {12, kRoleSprouts},   {18, kRoleSprouts},   {17, 0},
                                          {20, 0},              {21, 0}};
constexpr Line kGalleryLines[]{
    {13, 41, 0, "moonrise study, drawn 160 pixels wide and scaled up with no smoothing \xF0\x9F\x8C\x95"},
    {19, 12, 0, "pixel city, round two! added rooftop lights"},
};
constexpr u64 kGalleryMoon = 0x5c0010, kGalleryCity = 0x5c0011;
// The guild, channel and member list the views show: MaiCord Lab's #general, or the gallery.
bool g_gallery;
u64 g_guild = kGuild, g_channel = kChannel, g_list = kList;
// The row of the content page that shows (the Server Hub, Channels & Roles), 0 for the channel.
u64 g_page_row;
// The shot's theme as the settings rows read it.
constinit ClientPreferences g_preferences = client_preferences_defaults();

Utf8View text(const char* s) noexcept { return {s, c_string_length(s)}; }

struct Fixture {
    ChatStateStore state;
    GuildRecord guilds[kGuilds];
    u16 guild_order[kGuilds];
    ChannelRecord channels[kChannels];
    u16 channel_order[kChannels];
    RoleRecord roles[16];
    PermissionOverwriteRecord overwrites[16];
    u8 names[8192];
    UserStore users;
    TestUserBank<kUsers, 4096> user_bank;
    char avatar_hashes[kUsers][33];
    char icon_hashes[kGuilds][33];
    GuildMemberStore members;
    GuildMemberRecord member_records[kMembers];
    u32 member_order[kMembers];
    MemberListView member_view;
    MemberListRow member_rows[kMembers * 2];
    MemberListSortKey member_scratch[kMembers];
    NavigationView view;
    GuildViewRow guild_rows[kGuilds];
    ChannelViewRow channel_rows[kChannels];
    u16 channel_scratch[kChannels];
    u8 channel_visibility[kChannels];
    ChannelSortKey channel_keys[kChannels];
    MessageStore store;
    MessageRecord records[kMessages];
    u32 order[kMessages], heights[kMessages];
    u64 fenwick[kMessages];
    u8 text[8192], rich_text[32768];
    u16 rich_order[kMessages];
    MessageRichStore rich;
    StableStorage rich_storage;
    UiVariableList list;
    MessageTimeline timeline;
    UiScene shell;
    GuildRailScene rail;
    GuildRailRowWidget rail_rows[kGuilds];
    UiWidget rail_widgets[kGuilds + 2];
    UiLayoutNode rail_nodes[kGuilds + 2];
    ShellNavigationScene navigation;
    ShellNavigationRowWidget navigation_rows[kChannels];
    UiWidget navigation_widgets[kChannels * 4 + 2];
    UiLayoutNode navigation_nodes[kChannels * 4 + 2];
    PopupScene popup;
    UiWidget popup_widgets[70];
    UiLayoutNode popup_nodes[70];
    MessageScene messages;
    UiWidget message_widgets[kRows * kMessageSceneWidgetsPerRow + 1];
    UiLayoutNode message_nodes[kRows * kMessageSceneWidgetsPerRow + 1];
    MessageComposer composer;
    char composer_text[256];
    MessageComposerScene composer_scene;
    MemberListScene member_scene;
    MemberListRowWidget member_scene_rows[48];
    UiWidget member_widgets[193];
    UiLayoutNode member_nodes[193];
    MessageTextPresentation presentation;
    MediaAtlas atlas, preview_atlas;
    MediaAtlasEntry atlas_entries[64], preview_entries[64];
    u32 atlas_buckets[128], preview_buckets[128];
    GlyphAtlasEntry atlas_allocations[64], preview_allocations[64];
    GlyphAtlasRow atlas_rows[32], preview_rows[32];
    ProfileScene profile;
    UiSearchScene search;
    UiSearchContent search_content;
    TypingStore typing;
    TypingRecord typing_records[8];
    char typing_label[kMessageTypingLabelMaximumBytes];
    UiPage pages[kSettingsPanelCount];
    UiSettingsPageContent contents[kSettingsPanelCount];
    UiSettingsControl controls[kSettingsPanelCount][32];
    UiSettingsControlPresentation looks[kSettingsPanelCount][32];
    UiPageRegistry registry;
    UiSettingsScene settings;
    Theme theme;
    // The selected slash command's option bar and chips, and /gif's inline results.
    MessageComposerProjectionContext command;
    UiMediaPickerScene gifs;
    UiMediaPickerSource gif_source;
    UiMediaPickerContent gif_content;
};
// Generated pixels (RGBA rows), filled once.
constexpr u32 kPhotoW = 1280, kCardW = 1024, kAvatar = 128, kIcon = 96;
constexpr u32 kBannerW = 600, kBannerH = 240, kArt = 256;
u32 g_failures;
// /gif's six results at the strip's tile height of 150 DIP, painted at 2x.
constexpr u32 kGifTiles = 6, kGifHeight = 300;
constexpr u64 kGifMessage = snowflake(0, 40);
constexpr u32 kGifSizes[kGifTiles][2]{{450, 300}, {400, 300}, {450, 300},
                                      {450, 300}, {300, 300}, {400, 300}};
// The fixture and the pixels: pages the probe takes when it runs. In the image they were 21 MB that every
// probe process committed, 1.6 MB of them file bytes (the fixture's nonzero member defaults).
struct Storage {
    Fixture fixture;
    u8 photo[kPhotoW * kPhotoW * 4];
    u8 card[kCardW * kCardW * 4];
    u8 avatars[kPeopleCount][kAvatar * kAvatar * 4];
    u8 icons[kGuilds][kIcon * kIcon * 4];
    u8 badges[kGuilds][32 * 32 * 4];
    u8 banner[kBannerW * kBannerH * 4];
    u8 game[kArt * kArt * 4], record[kArt * kArt * 4], scanlines[kPhotoW * kPhotoW * 4 + kPhotoW];
    u32 caption_icon[kAppIconLargestExtent * kAppIconLargestExtent];
    u8 gif[450 * kGifHeight * 4];
};
Storage* g_storage;
GuildFolderSettings g_folders;
u64 g_expanded_folder;

bool check(bool ok, const char* what) noexcept {
    if (!ok) {
        ++g_failures;
        log_write(LogLevel::error, "showcase", what);
    }
    return ok;
}

void make_hash(u64 seed, char* out) noexcept {
    constexpr char digits[] = "0123456789abcdef";
    u64 a = hash64_mix(kHash64Seed, seed * 0x9e3779b97f4a7c15ull), b = hash64_mix(a, seed + 17);
    for (u32 i = 0; i < 32; ++i) {
        const u64 v = i < 16 ? a : b;
        out[i] = digits[(v >> ((i & 15) * 4)) & 15];
    }
    out[0] = '5'; // never the animated "a_" prefix
    out[32] = 0;
}

// Small images (at most 512 px a side, the straight upload's limit).
bool upload_rgba(D3D11Renderer& r, MediaAssetKey key, const u8* pixels, u32 w, u32 h) noexcept {
    MediaAtlas* atlas = r.preview_media_atlas;
    if (media_atlas_peek(r.media_atlas, key).ok() || (atlas && media_atlas_peek(atlas, key).ok()))
        return true;
    return renderer_upload_media_straight_rgba8(&r, key, static_cast<u16>(w), static_cast<u16>(h), w * 4,
                                                {pixels, w * h * 4})
        .ok();
}
// Larger images and profile media go through the PNG path, as decoded PNGs do.
bool upload_png(D3D11Renderer& r, MediaAssetKey key, const u8* pixels, u32 w, u32 h) noexcept {
    if (media_atlas_peek(r.media_atlas, key).ok() ||
        (r.preview_media_atlas && media_atlas_peek(r.preview_media_atlas, key).ok()))
        return true;
    PngImage image{};
    if (!png_image_configure(&image, w, h, 8, 6)) return false;
    for (u32 y = 0; y < h; ++y) {
        g_storage->scanlines[y * (w * 4 + 1)] = 0;
        copy_bytes(g_storage->scanlines + y * (w * 4 + 1) + 1, pixels + y * w * 4, w * 4);
    }
    return renderer_upload_png_scanlines(&r, key, image, {g_storage->scanlines, h * (w * 4 + 1)}).ok();
}

// A user's server tag (the global appearance record carries it).
void apply_tag(UserAppearance* a, const Tag& t) noexcept {
    const Utf8View tag = text(t.tag), badge = text(t.badge);
    a->user_id = t.user;
    a->fields |= appearance_guild_tag;
    a->primary_enabled = true;
    a->primary_guild_id = t.guild;
    copy_bytes(a->primary_tag.data, tag.data, tag.bytes);
    a->primary_tag.bytes = static_cast<u16>(tag.bytes);
    copy_bytes(a->primary_badge.data, badge.data, badge.bytes);
    a->primary_badge.bytes = static_cast<u16>(badge.bytes);
}

struct GuildSeed {
    u64 id;
    const char* name;
    u32 colors[2];
    u32 shape;
};
constexpr GuildSeed kGuildSeeds[]{
    {kGuild, "MaiCord Lab", {0, 0}, 0},           {200, "Pixel Garden", {0x56ab2f, 0x2f8f6f}, 3},
    {201, "Night Owls", {0x23074d, 0x7b4397}, 0}, {202, "Study Hall", {0xf7971e, 0xd35400}, 4},
    {203, "Synth Club", {0xec008c, 0x6a3093}, 2}, {204, "Trail Crew", {0x134e5e, 0x3ca55c}, 1}};

constexpr u32 kGuildSeedCount = sizeof(kGuildSeeds) / sizeof(kGuildSeeds[0]);

bool build_state(Fixture& f) noexcept {
    constexpr u64 everyone = kPermissionViewChannel | kPermissionSendMessages |
                             kPermissionReadMessageHistory | kPermissionAddReactions |
                             kPermissionEmbedLinks | kPermissionAttachFiles | kPermissionConnect |
                             kPermissionSpeak | kPermissionCreateInvite;
    const auto& guilds = kGuildSeeds;
    bool ok = chat_state_store_initialize(&f.state, {f.guilds, kGuilds}, {f.guild_order, kGuilds},
                                          {f.channels, kChannels}, {f.channel_order, kChannels},
                                          {f.names, sizeof(f.names)}) &&
              chat_state_store_bind_permissions(&f.state, {f.roles, 16}, {f.overwrites, 16});
    for (u32 i = 0; ok && i < kGuildSeedCount; ++i) {
        make_hash(guilds[i].id + 1000, f.icon_hashes[i]);
        GuildInput input{guilds[i].id, text(guilds[i].name), GuildMutationKind::create, 999};
        input.icon_hash = {f.icon_hashes[i], 32};
        input.icon_known = true;
        // MaiCord Lab is a community server with onboarding questions (its list leads with Channels & Roles) and
        // enhanced role colours.
        if (guilds[i].id == kGuild) {
            input.upload_features = guild_record_community | guild_record_onboarding_prompts;
            input.upload_features_known = input.enhanced_role_colors = true;
        }
        ok = chat_state_store_upsert_guild(&f.state, input).ok() &&
             chat_state_store_upsert_role(
                 &f.state, RoleInput{guilds[i].id, guilds[i].id, everyone, utf8_literal("@everyone")}) &&
             chat_state_store_set_self_roles(&f.state, guilds[i].id, 999, kSelf, {});
        if (i == 0) {
            paint_logo(g_storage->icons[i], kIcon);
            paint_logo(g_storage->badges[i], 32);
        } else {
            paint_guild_icon(g_storage->icons[i], kIcon, guilds[i].colors[0], guilds[i].colors[1], guilds[i].shape);
            paint_guild_icon(g_storage->badges[i], 32, guilds[i].colors[0], guilds[i].colors[1], guilds[i].shape);
        }
    }
    struct ChannelSeed {
        u64 id, guild, parent;
        u32 position;
        u8 type;
        const char* name;
    };
    constexpr ChannelSeed channels[]{{300, kGuild, 0, 0, 4, "Information"},
                                     {301, kGuild, 300, 0, 0, "welcome"},
                                     {302, kGuild, 300, 1, 5, "announcements"},
                                     {310, kGuild, 0, 1, 4, "Studio"},
                                     {311, kGuild, 310, 0, 0, "general"},
                                     {312, kGuild, 310, 1, 0, "design-crit"},
                                     {313, kGuild, 310, 2, 0, "show-and-tell"},
                                     {314, kGuild, 310, 3, 0, "plugins"},
                                     {315, kGuild, 310, 4, 0, "off-topic"},
                                     {320, kGuild, 0, 2, 4, "Voice"},
                                     {321, kGuild, 320, 0, 2, "Lounge"},
                                     {322, kGuild, 320, 1, 2, "Pairing Room"},
                                     {405, 200, 0, 0, 4, "Gallery"},
                                     {400, 200, 405, 0, 0, "gallery"},
                                     {406, 200, 405, 1, 0, "wip"},
                                     {407, 200, 405, 2, 0, "palettes"},
                                     {408, 200, 0, 1, 4, "Hangout"},
                                     {409, 200, 408, 0, 0, "chat"},
                                     {410, 200, 408, 1, 2, "Sketch Session"},
                                     {401, 201, 0, 0, 0, "general"},
                                     {402, 202, 0, 0, 0, "general"},
                                     {403, 203, 0, 0, 0, "general"},
                                     {404, 204, 0, 0, 0, "general"}};
    for (const auto& c : channels)
        ok = ok && chat_state_store_upsert_channel(
                       &f.state, ChannelInput{c.id, c.guild, c.parent, text(c.name), c.position, 0, c.type})
                       .ok();
    const auto role = [&](u64 guild, const RoleSeed& seed) noexcept {
        RoleInput input{seed.id, guild, 0, text(seed.name), seed.position, seed.color, true};
        input.secondary_color = seed.secondary ? seed.secondary | kRoleColorPresent : 0;
        return chat_state_store_upsert_role(&f.state, input);
    };
    // The channels Mai follows (Browse Channels): the Information category, #general, #design-crit, #plugins and the
    // Lounge.
    constexpr u64 kFollowed[]{300, 311, 312, 314, 321};
    for (const u64 followed : kFollowed)
        ok = ok && chat_state_store_set_channel_opted_in(&f.state, followed, true);
    for (const RoleSeed& seed : kLabRoles) ok = ok && role(kGuild, seed);
    for (const RoleSeed& seed : kGalleryRoles) ok = ok && role(kGalleryGuild, seed);
    const u64 self_roles[]{kRoleMaintainers}, gallery_roles[]{kRoleSprouts};
    ok = ok && chat_state_store_set_self_roles(&f.state, kGuild, 999, kSelf, {self_roles, 1}) &&
         chat_state_store_set_self_roles(&f.state, kGalleryGuild, 999, kSelf, {gallery_roles, 1});
    for (const auto& g : guilds) chat_state_store_recompute_guild_permissions(&f.state, g.id);
    // Unread channels and servers, with a couple of mentions.
    ok = ok && chat_state_store_note_message(&f.state, 302, snowflake(70), 11, true, false) &&
         chat_state_store_note_message(&f.state, 312, snowflake(15), 12, false, false) &&
         chat_state_store_note_message(&f.state, 314, snowflake(12), 15, false, false) &&
         chat_state_store_note_message(&f.state, 401, snowflake(20), 18, true, false) &&
         chat_state_store_note_message(&f.state, 401, snowflake(19), 18, true, false) &&
         chat_state_store_note_message(&f.state, 403, snowflake(25), 19, false, false) &&
         chat_state_store_select_channel(&f.state, g_channel).ok();
    return check(ok, "state_failed");
}

// The server list as the account's folder settings arrange it: Lab, a "Side
// projects" folder holding Pixel Garden, Night Owls and Study Hall, then the
// two single servers. The folder shows its members (and their pills) open.
void build_folders(Fixture& f) noexcept {
    constexpr u64 ids[]{kGuild, 200, 201, 202, 203, 204};
    constexpr struct {
        u16 first, count;
        u64 id;
    } layout[]{{0, 1, 0}, {1, 3, 0x5a1f}, {4, 1, 0}, {5, 1, 0}};
    auto& s = g_folders;
    for (u32 i = 0; i < 6; ++i) s.guild_ids[i] = ids[i];
    for (u32 i = 0; i < 4; ++i) {
        auto& folder = s.folders[i];
        folder.first_guild = layout[i].first;
        folder.guild_count = layout[i].count;
        folder.id = layout[i].id;
        folder.has_id = layout[i].id != 0;
        if (folder.has_id) {
            const Utf8View name = utf8_literal("Side projects");
            copy_bytes(folder.name, name.data, name.bytes);
            folder.name_bytes = static_cast<u8>(name.bytes);
            folder.color = 0x7c5cff;
            folder.has_color = true;
        }
    }
    s.guild_id_count = 6;
    s.folder_count = 4;
    s.present = true;
    g_expanded_folder = guild_folder_row_key(s, 1);
    f.view.guild_folders = &s;
    f.view.expanded_folders = &g_expanded_folder;
    f.view.expanded_folder_count = 1;
    ++f.view.folder_revision;
}

bool build_people(Fixture& f, D3D11Renderer& r) noexcept {
    bool ok =
        f.user_bank.init(&f.users) &&
        guild_member_store_initialize(&f.members, {f.member_records, kMembers}, {f.member_order, kMembers});
    for (u32 i = 0; ok && i < kPeopleCount; ++i) {
        const Person& p = kPeople[i];
        make_hash(p.id, f.avatar_hashes[i]);
        paint_avatar(g_storage->avatars[i], kAvatar, p.colors[0], p.colors[1], i);
        const Utf8View hash{f.avatar_hashes[i], 32};
        const u64 roles[]{p.role};
        ok = user_store_upsert(&f.users, p.id, text(p.name), text(p.username)).ok() &&
             user_store_set_avatar(&f.users, p.id, hash) &&
             upload_rgba(r, media_asset_user_avatar(p.id, user_avatar_variant(hash), false), g_storage->avatars[i],
                         kAvatar, kAvatar) &&
             (g_gallery || guild_member_store_upsert(&f.members, f.state, kGuild, p.id, {},
                                                     {roles, p.role ? 1u : 0u}, true, p.status, i, kList)
                               .ok());
        for (u32 m = 0; ok && g_gallery && m < sizeof(kGalleryMembers) / sizeof(kGalleryMembers[0]); ++m)
            if (kGalleryMembers[m].user == p.id) {
                const u64 gallery_role[]{kGalleryMembers[m].role};
                ok = guild_member_store_upsert(&f.members, f.state, kGalleryGuild, p.id, {},
                                               {gallery_role, gallery_role[0] ? 1u : 0u}, true, p.status, m,
                                               kGalleryList)
                         .ok();
            }
        if (ok && p.id == kBot) {
            UserAppearance bot{};
            bot.user_id = p.id;
            bot.fields = appearance_bot;
            bot.bot = true;
            ok = user_appearance_upsert(&f.users.appearance, bot);
        }
        if (ok && p.activity) {
            UserAppearance appearance{};
            appearance.user_id = p.id;
            appearance.fields = appearance_activity;
            const Utf8View activity = text(p.activity), emoji = text(p.emoji);
            copy_bytes(appearance.activity.data, activity.data, activity.bytes);
            appearance.activity.bytes = static_cast<u16>(activity.bytes);
            copy_bytes(appearance.status_emoji.data, emoji.data, emoji.bytes);
            appearance.status_emoji.bytes = static_cast<u16>(emoji.bytes);
            ok = user_appearance_upsert(&f.users.appearance, appearance);
        }
    }
    for (u32 i = 0; ok && i < kGuildSeedCount; ++i) {
        const GuildRecord* guild = chat_state_store_find_guild(f.state, kGuildSeeds[i].id);
        if (guild && guild->icon_variant)
            ok = upload_rgba(r, media_asset_guild_icon(guild->id, guild->icon_variant, false), g_storage->icons[i],
                             kIcon, kIcon);
    }
    for (const Tag& t : kTags) {
        u32 seed = 0;
        while (seed + 1 < kGuildSeedCount && kGuildSeeds[seed].id != t.guild) ++seed;
        UserAppearance tag{};
        apply_tag(&tag, t);
        ok = ok && user_appearance_upsert(&f.users.appearance, tag);
        ProfileMedia badge{};
        if (ok && user_guild_badge_media(tag, {}, {}, &badge))
            ok = upload_png(r, badge.key, g_storage->badges[seed], 32, 32);
    }
    for (const NameStyle& s : kNameStyles) {
        UserAppearance style{};
        if (const auto* old = user_appearance_find(f.users.appearance, s.user))
            user_appearance_expand(*old, &style);
        style.user_id = s.user;
        style.fields |= appearance_name;
        style.name.font_id = s.font;
        style.name.color_count = 1;
        style.name.colors[0] = s.color;
        ok = ok && user_appearance_upsert(&f.users.appearance, style);
    }
    ok = ok &&
         member_list_view_initialize(&f.member_view, {f.member_rows, kMembers * 2},
                                     {f.member_scratch, kMembers}) &&
         member_list_view_rebuild(&f.member_view, f.members, f.users, f.state, g_guild, g_list).ok();
    return check(ok, "people_failed");
}

bool build_messages(Fixture& f) noexcept {
    bool ok = message_store_initialize(&f.store, {f.records, kMessages}, {f.order, kMessages},
                                       {f.text, sizeof(f.text)});
    const ConstSlice<Line> lines = g_gallery ? ConstSlice<Line>{kGalleryLines, sizeof(kGalleryLines) / sizeof(Line)}
                                             : ConstSlice<Line>{kLines, kLineCount};
    for (u32 i = 0; i < lines.count; ++i) {
        const Line& line = lines[i];
        const u64 id = snowflake(line.minutes, line.serial);
        ok = ok &&
             message_store_upsert(&f.store, MessageInput{id, g_channel, line.author,
                                                         snowflake_timestamp_ms(id), 0, text(line.text), 0})
                 .ok();
    }
    ok = ok &&
         message_rich_store_initialize_owned_sparse(&f.rich, &f.rich_storage, kMessages,
                                                    {f.rich_order, kMessages},
                                                    {f.rich_text, sizeof(f.rich_text)}) &&
         ui_variable_list_initialize(&f.list, {f.heights, kMessages}, {f.fenwick, kMessages},
                                     static_cast<u32>(lines.count), ui_extent_units(48)) &&
         message_timeline_initialize(&f.timeline, &f.store, &f.list, ui_extent_units(48),
                                     ui_extent_units(800), true) &&
         message_timeline_bind_rich_store(&f.timeline, &f.rich) &&
         message_scene_initialize_owned(&f.messages, &f.timeline, kRows, 8,
                                        {f.message_widgets, kRows * kMessageSceneWidgetsPerRow + 1},
                                        {f.message_nodes, kRows * kMessageSceneWidgetsPerRow + 1});
    if (!check(ok, "message_store_failed")) return false;
    const auto apply = [&](u64 id, GatewayMessageEvent& event) noexcept {
        const auto found = message_store_find(f.store, id);
        const MessageRecord* record = found.ok() ? message_store_resolve(f.store, found.handle) : nullptr;
        event.id = id;
        return record && message_rich_store_apply(&f.rich, id, record->revision, event).ok();
    };
    if (g_gallery) {
        // The two posts: each picture at its own size, with the reactions they got.
        const struct {
            u32 minutes;
            u64 id;
            const char* name;
            u16 width, height;
            Utf8View emoji;
            u32 count;
        } posts[]{{41, kGalleryMoon, "moonrise.png", 480, 270, utf8_literal("\xF0\x9F\x92\x9C"), 9},
                  {12, kGalleryCity, "pixel-city.png", 560, 315, utf8_literal("\xF0\x9F\x8C\x99"), 6}};
        bool posted = true;
        for (const auto& post : posts) {
            GatewayMessageAttachment picture{};
            picture.id = post.id;
            picture.size = 24'000 + post.width * 7;
            picture.filename = text(post.name);
            picture.content_type = utf8_literal("image/png");
            picture.url = utf8_literal("https://cdn.discordapp.com/attachments/400/6029320/gallery.png");
            picture.width = post.width;
            picture.height = post.height;
            picture.has_width = picture.has_height = true;
            GatewayMessageReaction reaction{0, post.emoji, post.count, post.count, 0, post.id == kGalleryMoon};
            GatewayMessageEvent event{};
            event.fields = gateway_message_field_attachments | gateway_message_field_reactions;
            event.attachments = {&picture, 1};
            event.reactions = {&reaction, 1};
            posted = apply(snowflake(post.minutes), event) && posted;
        }
        return check(posted, "gallery_apply_failed");
    }
    // The palette study, with reactions.
    GatewayMessageAttachment photo{};
    photo.id = 0x5c0001;
    photo.size = 418'204;
    photo.filename = utf8_literal("palette-study.png");
    photo.content_type = utf8_literal("image/png");
    photo.url = utf8_literal("https://cdn.discordapp.com/attachments/311/6029312/palette-study.png");
    // Shown at its own size: small enough to keep the reply in view.
    photo.width = 480;
    photo.height = 250;
    photo.has_width = photo.has_height = true;
    GatewayMessageReaction photo_reactions[3]{};
    photo_reactions[0] = {0, utf8_literal("\xF0\x9F\x98\x8D"), 4, 4, 0, true};
    photo_reactions[1] = {0, utf8_literal("\xF0\x9F\x94\xA5"), 6, 6, 0, false};
    photo_reactions[2] = {0, utf8_literal("\xF0\x9F\x91\x80"), 2, 2, 0, false};
    GatewayMessageEvent photo_event{};
    photo_event.fields = gateway_message_field_attachments | gateway_message_field_reactions;
    photo_event.attachments = {&photo, 1};
    photo_event.reactions = {photo_reactions, 3};
    // Theo's reply to it.
    GatewayMessageEvent reply{};
    reply.fields = gateway_message_field_message_reference | gateway_message_field_referenced_message;
    reply.reference.message_id = snowflake(20);
    reply.reference.channel_id = kChannel;
    reply.reference.guild_id = kGuild;
    reply.reference.author_id = 12;
    reply.reference.author_name = utf8_literal("Milo Reyes");
    reply.reference.content =
        utf8_literal("Tried the **Aurora** gradient on my laptop and it idles at basically 0% CPU.");
    reply.reference.state = GatewayMessageReferenceState::available;
    GatewayMessageReaction reply_reactions[1]{};
    reply_reactions[0] = {0, utf8_literal("\xF0\x9F\x91\x8D"), 3, 3, 0, false};
    reply.fields |= gateway_message_field_reactions;
    reply.reactions = {reply_reactions, 1};
    // The docs link with its preview card.
    GatewayMessageEmbed card{};
    card.type = GatewayMessageEmbedType::rich;
    card.provider_name = utf8_literal("MaiCord Lab Notes");
    card.title = utf8_literal("Building a theme gallery");
    card.url = utf8_literal("https://lab.example/notes/theme-gallery");
    card.description = utf8_literal("How the gradient presets, background effects and accent colours fit "
                                    "together, with palettes you can copy.");
    card.color = 0x7c5cff;
    card.has_color = card.has_title = true;
    card.thumbnail.url =
        utf8_literal("https://cdn.discordapp.com/attachments/311/6029313/theme-gallery.png");
    card.thumbnail.width = 400;
    card.thumbnail.height = 400;
    card.thumbnail.has_width = card.thumbnail.has_height = true;
    GatewayMessageReaction card_reactions[2]{};
    card_reactions[0] = {0, utf8_literal("\xF0\x9F\x8E\x89"), 5, 5, 0, true};
    card_reactions[1] = {0, utf8_literal("\xE2\x9D\xA4\xEF\xB8\x8F"), 3, 3, 0, false};
    GatewayMessageEvent card_event{};
    card_event.fields = gateway_message_field_embeds | gateway_message_field_reactions;
    card_event.embeds = {&card, 1};
    card_event.reactions = {card_reactions, 2};
    return check(apply(snowflake(20), photo_event) && apply(snowflake(14), reply) &&
                     apply(snowflake(6), card_event),
                 "rich_apply_failed");
}

// The displayed rectangle in pixels, at most max_w wide.
void display_pixels(float w_dip, float h_dip, u32 dpi, u32 max_w, u32* w, u32* h) noexcept {
    *w = static_cast<u32>(w_dip * dpi / 96.f + .5f);
    *w = *w < 16 ? 16 : *w > max_w ? max_w : *w;
    *h = static_cast<u32>(static_cast<float>(*w) * h_dip / (w_dip > 1 ? w_dip : 1) + .5f);
    *h = *h < 16 ? 16 : *h > max_w ? max_w : *h;
}

// Attachment and embed pixels for the keys the laid-out rows ask for, painted
// at the displayed size as the media proxy would deliver them.
bool upload_rows(Fixture& f, D3D11Renderer& r) noexcept {
    static u32 photo_w, photo_h, card_w, card_h, photo_kind;
    bool ok = true;
    for (u32 i = 0; i < f.messages.count; ++i) {
        const MessageSceneRowWidget& row = f.messages.rows[i];
        const MessageRichRecord* rich = message_rich_store_find(f.rich, row.message_id);
        if (!rich) continue;
        for (u32 a = 0; a < rich->attachment_count; ++a) {
            const auto& attachment = rich->attachments[a];
            const auto format = message_rich_attachment_format(f.rich, attachment);
            const auto [w, h] = message_rich_attachment_preview_extent(f.rich, attachment, row.measured_width);
            if (!(w > 0.0f)) continue;
            const auto tier =
                media_resolution_tier_for_display(w, h, r.dpi, media_preview_extent_cap(format));
            u32 pw{}, ph{};
            display_pixels(w, h, r.dpi, kPhotoW, &pw, &ph);
            // 0 the palette study, 1 the party GIF, 2 and 3 the gallery's moon and city.
            const u32 kind = row.message_id == kGifMessage   ? 1u
                             : attachment.id == kGalleryMoon ? 2u
                             : attachment.id == kGalleryCity ? 3u
                                                             : 0u;
            if (pw != photo_w || ph != photo_h || kind != photo_kind) {
                if (kind == 1) paint_party(g_storage->photo, pw, ph, 1);
                else if (kind >= 2) paint_pixel_scene(g_storage->photo, pw, ph, kind - 2);
                else paint_landscape(g_storage->photo, pw, ph);
                photo_w = pw, photo_h = ph, photo_kind = kind;
            }
            ok = upload_png(r, media_asset_attachment(attachment.id, format, tier), g_storage->photo, photo_w,
                            photo_h) &&
                 ok;
        }
        for (u32 e = 0; e < rich->embed_count; ++e) {
            // The large image, or else the corner thumbnail of a link card.
            MessageRichEmbedMediaSelection selected{};
            float w = row.rich_item_layout.embed_media_widths[e], h = row.rich_item_layout.embed_media_heights[e];
            if (!message_rich_embed_media_select(f.rich, rich->embeds[e], &selected)) {
                const UiSize thumbnail = message_rich_embed_thumbnail_extent(f.rich, rich->embeds[e], row.measured_width);
                w = thumbnail.width, h = thumbnail.height;
                if (!(w > 0.0f) ||
                    !message_rich_embed_resource_select(f.rich, rich->embeds[e], MediaEmbedResource::thumbnail, &selected))
                    continue;
            }
            const auto tier =
                media_resolution_tier_for_display(w, h, r.dpi, media_preview_extent_cap(selected.format));
            const auto key = media_asset_embed(rich->message_id, rich->message_revision, static_cast<u8>(e),
                                               selected.resource, selected.format, selected.animated, tier,
                                               rich->forwarded_snapshot_child);
            u32 cw{}, ch{};
            display_pixels(w, h, r.dpi, kCardW, &cw, &ch);
            if (cw != card_w || ch != card_h) {
                paint_gallery(g_storage->card, cw, ch);
                card_w = cw, card_h = ch;
            }
            ok = upload_png(r, key, g_storage->card, card_w, card_h) && ok;
        }
    }
    return ok;
}

const UiLayoutNode* node(const UiScene& scene, UiSemantic semantic) noexcept {
    return ui_scene_node(scene, semantic);
}

// /gif's inline results, as the client floats them over the option bar: a
// heading and a row of reaction GIFs (each painted here), the first selected
// until a key steps on. Phase 1 loads (the spinner), 2 shows the row.
u32 g_gif_phase, g_gif_selected;
u64 g_clock_ms;
bool gif_resolve(void*, u32 i, UiMediaPickerItem* out) noexcept {
    if (!out || i >= kGifTiles) return false;
    *out = {};
    const auto key = media_asset_catalog_preview(0x7100 + i, 1, MediaAttachmentFormat::webp);
    out->id = 0x7100 + i;
    out->asset_id = key.id;
    out->variant = key.variant;
    out->asset_flags = key.flags;
    out->label = utf8_literal("Party GIF");
    out->enabled = true;
    out->kind = UiMediaPickerItemKind::gif;
    out->width = kGifSizes[i][0] / 3;
    out->height = kGifSizes[i][1] / 3;
    return true;
}
bool upload_gif_tiles(D3D11Renderer& r) noexcept {
    bool ok = true;
    for (u32 i = 0; i < kGifTiles; ++i) {
        paint_party(g_storage->gif, kGifSizes[i][0], kGifSizes[i][1], i);
        ok = upload_rgba(r, media_asset_catalog_preview(0x7100 + i, 1, MediaAttachmentFormat::webp), g_storage->gif,
                         kGifSizes[i][0], kGifSizes[i][1]) &&
             ok;
    }
    return check(ok, "gif_upload_failed");
}
bool place_gifs(Fixture& f, D3D11Renderer& r) noexcept {
    static u32 shown;
    if (!g_gif_phase) {
        r.media_picker_scene = nullptr;
        shown = 0;
        return true;
    }
    const auto* surface = ui_widget_manager_layout_node(f.composer_scene.widgets, f.composer_scene.surface);
    if (!check(surface != nullptr, "gif_anchor_missing")) return false;
    auto& content = f.gif_content;
    content.phase = g_gif_phase == 1 ? UiMediaPickerPhase::loading : UiMediaPickerPhase::ready;
    content.revision += shown != g_gif_phase;
    shown = g_gif_phase;
    const UiRect viewport{0, 0, r.width * 96.f / r.dpi, r.height * 96.f / r.dpi};
    if (!check(ui_media_picker_scene_update(&f.gifs, &f.gif_source, &content, viewport, surface->rectangle),
               "gif_strip_failed"))
        return false;
    if (g_gif_phase == 2) ui_media_picker_scene_select(&f.gifs, g_gif_selected);
    f.gifs.spinner_phase = ui_spinner_phase(g_clock_ms, false);
    r.media_picker_scene = &f.gifs;
    return true;
}

// "Show time on reply previews", on for the extras capture.
bool g_reply_timestamps;

// Lays the shell out at the renderer's size and converges message text.
bool project(Fixture& f, D3D11Renderer& r) noexcept {
    const float width = r.width * 96.f / r.dpi, height = r.height * 96.f / r.dpi;
    // The typing line as the composer gets it from the typing store.
    MessageTypingName typing_names[3]{};
    const auto typed = message_typing_presentation_build(f.typing, f.users, g_channel, kSelf,
                                                         {f.typing_label, sizeof(f.typing_label)}, typing_names);
    const Utf8View typing{f.typing_label, typed.ok() ? typed.bytes : 0};
    // Pins and threads as a readable channel with history shows them, a content page's title alone, and Invite
    // People while a channel of the server takes invites (shell_header_flags).
    UiShellLayoutMetrics metrics = ui_guild_channel_shell_layout_metrics(ui_theme_metrics(f.theme.styles));
    metrics.flags = static_cast<u16>(metrics.flags | (g_page_row ? ui_shell_layout_page
                                                                 : ui_shell_layout_pins | ui_shell_layout_threads));
    if (guild_context_invite_channel(f.state, g_guild, g_channel))
        metrics.flags = static_cast<u16>(metrics.flags | ui_shell_layout_guild_invite);
    // The scenes take the theme's styles before they lay out, as synchronize_shell_layout binds them.
    message_composer_scene_bind_theme_styles(&f.composer_scene, f.theme.styles);
    message_scene_bind_theme_styles(&f.messages, f.theme.styles);
    ui_search_scene_bind_theme_styles(&f.search, f.theme.styles);
    popup_scene_bind_theme_styles(&f.popup, f.theme.styles);
    const bool bar = f.command.command_bar_name.bytes != 0;
    metrics.composer_height =
        message_composer_scene_preferred_height(f.composer, ui_scene_composer_width(metrics, width), false) +
        (bar ? message_composer_scene_chrome_height(false, 0, nullptr, true) -
                   message_composer_scene_chrome_height(false, 0, nullptr, false)
             : 0.f);
    // The typing strip draws over the bottom of the message list, as in the application.
    metrics.composer_overlap = message_composer_scene_chrome_height(false, 0);
    metrics.revision += 10'000u + ui_extent_units(metrics.composer_height) + metrics.flags * 7u;
    message_scene_set_display(&f.messages, {0, false, MessageSceneClock::meridiem, g_reply_timestamps, true});
    if (!navigation_view_rebuild(&f.view, f.state).ok() ||
        !ui_scene_layout_with_metrics(&f.shell, UiShellView::guild_channel, metrics, width, height))
        return check(false, "shell_layout_failed");
    const UiLayoutNode* rail = node(f.shell, UiSemantic::guild_navigation);
    const UiLayoutNode* channels = node(f.shell, UiSemantic::channel_navigation);
    const UiLayoutNode* body = node(f.shell, UiSemantic::message_view);
    const UiLayoutNode* compose = node(f.shell, UiSemantic::composer);
    const UiLayoutNode* pane = node(f.shell, UiSemantic::member_sidebar);
    MessageComposerProjectionContext& projection = f.command;
    projection.users = &f.users;
    projection.state = &f.state;
    projection.guild_id = g_guild;
    // Send and Upload a File as the channel's permissions allow them, as the application derives them.
    const ChannelViewRow* row = navigation_view_find_channel(f.view, g_channel);
    const u32 actions = row ? row->actions : 0;
    MessageComposerAttachmentInput attachments{};
    attachments.can_attach = (actions & (channel_action_send_messages | channel_action_attach_files)) ==
                             (channel_action_send_messages | channel_action_attach_files);
    // A content page has no member list (an empty pane, as the application gives a hidden list).
    if (!check(rail && channels && body && compose && (pane || g_page_row), "shell_nodes_missing") ||
        !check(guild_rail_scene_update(&f.rail, &f.view, rail->rectangle, 0).ok(), "rail_update_failed") ||
        !check(shell_navigation_scene_update(&f.navigation, &f.view, channels->rectangle, 0).ok(),
               "channels_update_failed") ||
        !check(message_scene_update(&f.messages, body->rectangle).ok(), "messages_update_failed") ||
        !check(message_composer_scene_update(&f.composer_scene, &f.composer, compose->rectangle,
                                             (actions & channel_action_send_messages) != 0, 0, {}, &projection,
                                             typing, attachments)
                   .ok(),
               "composer_update_failed") ||
        !check(member_list_scene_update(&f.member_scene, &f.member_view, &f.members, &f.users, &f.state,
                                        pane ? pane->rectangle : UiRect{}, 0)
                   .ok(),
               "members_update_failed"))
        return false;
    // The header's search field, bound the way the conversation view binds it; a content page has none.
    UiRect search_viewport = ui_scene_content_rectangle(f.shell, UiSemantic::content);
    search_viewport.right = width;
    const UiShellHeaderGeometry header = ui_scene_header_geometry(f.shell);
    const UiLayoutNode* title = node(f.shell, UiSemantic::title_bar);
    if (!g_page_row && !check(title && ui_search_scene_update(&f.search, nullptr, &f.search_content,
                                                              search_viewport, title->rectangle, &header),
                              "search_update_failed"))
        return false;
    // Built-in extras: reply previews show their time in the extras capture only. As in the application, the
    // typing names are bold and collapse when they do not fit.
    f.composer_scene.typing_name_count = 0;
    for (u32 i = 0; typed.ok() && i < typed.named && i < 3; ++i)
        f.composer_scene.typing_names[f.composer_scene.typing_name_count++] = typing_names[i];
    f.composer_scene.typing_collapsible = typed.ok() && typing.bytes != 0 && typed.users <= 3;
    if (!place_gifs(f, r)) return false;
    r.search_scene = g_page_row ? nullptr : &f.search;
    f.composer_scene.typing_dots = typing.bytes != 0;
    f.composer_scene.caret_visible = false;
    if (!renderer_bind_ui_scene(&r, &f.shell) || !renderer_bind_guild_rail_scene(&r, &f.rail) ||
        !renderer_bind_shell_navigation_scene(&r, &f.navigation) ||
        !renderer_bind_message_scene(&r, &f.messages) ||
        !renderer_bind_message_composer_scene(&r, &f.composer_scene) ||
        !renderer_bind_member_list_scene(&r, &f.member_scene))
        return check(false, "scene_bind_failed");
    renderer_bind_navigation_view(&r, &f.state, &f.users, &f.view);
    r.retained_presentation.valid = false;
    content_text_retention_invalidate(&r.content_text_retention);
    MessageTextCoordinatorResult result = message_text_coordinator_converge(
        {&f.messages, &f.presentation, r.message_measure_cache, &f.state, &f.users, &f.view, &f.theme, kNowSeconds,
         static_cast<u16>(r.dpi), nullptr});
    if (result.ok() && !renderer_rebuild_content_text(&r, f.theme))
        result.error = MessageTextCoordinatorError::finalization;
    if (!result.ok()) {
        log_u64(LogLevel::error, "showcase", "converge_error", static_cast<u32>(result.error));
        log_u64(LogLevel::error, "showcase", "converge_scene_error", static_cast<u32>(result.scene_error));
        log_u64(LogLevel::error, "showcase", "converge_presentation_error",
                static_cast<u32>(result.presentation_error));
        return check(false, "converge_failed");
    }
    // A missing image is counted but still leaves a usable frame.
    check(upload_rows(f, r), "media_upload_failed");
    return true;
}

ClientPreferences preferences(ClientTheme theme, BackgroundEffect effect) noexcept {
    ClientPreferences p = client_preferences_defaults();
    p.theme = theme;
    p.gradient = background_theme_defaults();
    p.gradient.effect = effect;
    // Turned up in the theme editor's own ranges (0-100) so the effect reads at a glance.
    if (effect != BackgroundEffect::none) {
        p.gradient.speed = 80;
        p.gradient.strength = 100;
        p.gradient.density = 80;
    }
    return p;
}

// The window caption: the shown server's icon and name, as the app sets them for a server channel. With the channel
// tabs on (g_tabs) the strip takes the bar and the server's icon and name its region beside the window buttons.
const UiTabStripView* g_tabs;
bool set_caption(Fixture& f, D3D11Renderer& r) noexcept {
    UiCaptionBarState state{
        UiCaptionPart::none, UiCaptionPart::none, true, false, UiCaptionUpdate::hidden, false, 0};
    state.tabs = g_tabs;
    const GuildRecord* guild = chat_state_store_find_guild(f.state, g_guild);
    UiCaptionTitleInput title{};
    title.signed_in = guild != nullptr;
    title.guild_id = g_guild;
    title.guild_icon_variant = guild ? guild->icon_variant : 0;
    title.guild_name = guild ? chat_state_store_guild_name(f.state, *guild) : Utf8View{};
    return renderer_set_caption(&r, state, ui_caption_title(title));
}

// Integration assertions cover paint, damage, swaps and interaction. Desktop
// refresh pacing is a separate concern; preserve accepted BeginFrame permits
// and restore the caller's resize policy after this unsynchronized present.
bool probe_present(D3D11Renderer* renderer, const Theme& theme) noexcept {
    const bool live_resize = renderer->live_resize;
    renderer->live_resize = true;
    const bool result = renderer_present(renderer, theme);
    renderer->live_resize = live_resize;
    return result;
}

// Frame, then the caption over it, read back with the caption rows.
bool shot(Fixture& f, D3D11Renderer& r, const wchar_t* name, float phase = 6.f) noexcept {
    if (!set_caption(f, r) ||
        !renderer_set_background_phase(&r, phase) || !renderer_rebuild_content_text(&r, f.theme) ||
        !probe_present(&r, f.theme))
        return check(false, "present_failed");
    const float black[4]{0, 0, 0, 1};
    r.graphics.context->ClearRenderTargetView(r.graphics.surface.target, black);
    // The clear takes the caption's pixels too: draw the bar again even when it did not change.
    d3d11_renderer_caption_invalidate(&r);
    if (!renderer_set_background_phase(&r, phase) ||
        !d3d11_renderer_draw_stream(&r, f.theme, true, true, nullptr, 10'000))
        return check(false, "draw_failed");
    r.present_full = true;
    d3d11_renderer_caption_pending(&r, f.theme);
    const bool caption = d3d11_renderer_caption_draw(&r, f.theme);
    r.present_full = false;
    ProbeTargetReadback image{};
    const bool ok = caption && !probe_target_readback(r, &image) && probe_write_capture(image, name);
    if (ok) log_write(LogLevel::info, "showcase", "captured");
    return check(ok, "capture_failed");
}

bool set_theme(Fixture& f, D3D11Renderer& r, ClientTheme theme,
               BackgroundEffect effect = BackgroundEffect::none) noexcept {
    g_preferences = preferences(theme, effect);
    f.theme = client_theme_projection(g_preferences);
    return project(f, r);
}

// The window in DIPs, the caption included: 1440x900 unless MAICORD_SHOWCASE_HERO names another.
u32 g_width = kWidth, g_height = kHeight;
// Content size for the window at `dpi`.
bool size_window(Fixture& f, D3D11Renderer& r, u32 dpi) noexcept {
    const float scale = dpi / 96.f;
    renderer_set_dpi(&r, dpi);
    const u32 caption = static_cast<u32>(ui_caption_bar_height(f.theme) * scale + .5f);
    const u32 icon = static_cast<u32>(f.theme.scale.caption_icon * scale + .5f);
    renderer_set_caption_height(&r, caption);
    return check(renderer_resize(&r, static_cast<u32>(g_width * scale),
                                 static_cast<u32>(g_height * scale) - caption) &&
                     set_caption(f, r) &&
                     icon <= kAppIconLargestExtent &&
                     app_icon_decode(icon, g_storage->caption_icon) &&
                     renderer_set_caption_icon(&r, g_storage->caption_icon, icon),
                 "window_size_failed");
}

// Milo's profile: bio, banner, roles and a game activity with a second card.
UserProfile* g_profile;
bool open_profile(Fixture& f, D3D11Renderer& r, bool modal) noexcept {
    ProfileScene& scene = f.profile;
    const float width = r.width * 96.f / r.dpi, height = r.height * 96.f / r.dpi;
    const UiRect viewport{0, 0, width, height};
    static bool decoded, decode_failed;
    if (decode_failed) return false;
    if (!decoded) {
        decode_failed = true;
        g_profile = static_cast<UserProfile*>(
            VirtualAlloc(nullptr, sizeof(UserProfile), MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE));
        static u32 scratch[2048];
        char json[1024]{};
        const auto append = [&](u32* used, const char* s) noexcept {
            for (u32 i = 0; s[i] && *used + 1 < sizeof(json); ++i) json[(*used)++] = s[i];
        };
        u32 used = 0;
        append(&used,
               R"({"user":{"id":"12","username":"milo.makes","global_name":"Milo Reyes","avatar":")");
        append(&used, f.avatar_hashes[2]);
        append(
            &used,
            R"("},"user_profile":{"bio":"Pixel pusher and palette hoarder. I make the gradients you scroll )"
            R"(past, then argue about them in #design-crit.","pronouns":"he/him","banner":"5b4e7e1a2c3d4f5061)"
            R"(728394a5b6c7d8"},"guild_member":{"roles":["902"],"joined_at":"2025-03-14T12:00:00.000Z"}})");
        static UserActivitySet activities{};
        const auto presence = utf8_literal(R"({"activities":[
            {"type":0,"name":"Lumen Drift","application_id":"700000000000000001","details":"Chapter 3: Glass Canyon",
             "state":"Exploring","created_at":1700000000100,"timestamps":{"start":1700000000000},
             "party":{"id":"p","size":[2,4]},
             "assets":{"large_image":"700000000000000002","large_text":"Glass Canyon",
                       "small_image":"700000000000000003","small_text":"Cartographer"}},
            {"type":2,"name":"Lab Radio","details":"Night Shift","state":"Synthwave Collective",
             "created_at":1700000000200,"timestamps":{"start":1700000000000,"end":1700000240000},
             "assets":{"large_image":"mp:external/lab/https/lab.example/radio.png","large_text":"Late Hours"}}]})");
        bool ok =
            check(g_profile && user_profile_decode({json, used}, {scratch, 2048}, 12, kGuild, g_profile),
                  "profile_json_failed");
        ok = ok && check(presence_activities(presence, 12, &activities) && activities.count == 2,
                         "activity_json_failed");
        if (ok) {
            const u64 now = clock_unix_milliseconds();
            activities.items[0].start_ms = now - 2'754'000;
            activities.items[1].start_ms = now - 95'000;
            activities.items[1].end_ms = now + 145'000;
            auto& appearance = g_profile->user_appearance;
            const Utf8View activity = text(kPeople[2].activity);
            appearance.fields |= appearance_activity;
            copy_bytes(appearance.activity.data, activity.data, activity.bytes);
            appearance.activity.bytes = static_cast<u16>(activity.bytes);
            apply_tag(&appearance, kTags[1]);
            ok = user_activity_upsert(&f.users.activities, activities) &&
                 user_appearance_upsert(&f.users.appearance, appearance);
        }
        paint_banner(g_storage->banner, kBannerW, kBannerH);
        paint_game_art(g_storage->game, kArt);
        paint_record(g_storage->record, kArt);
        if (!check(ok, "profile_decode_failed")) return false;
        decoded = true;
        decode_failed = false;
    }
    // Anchor the popout on Milo's member row, as a click there opens it.
    UiRect anchor{width - 240, 120, width - 8, 164};
    for (u32 i = 0; i < f.member_scene.count; ++i)
        if (f.member_scene.rows[i].user_id == 12)
            if (const auto* row =
                    member_list_scene_layout_node(f.member_scene, f.member_scene.rows[i].widget))
                anchor = row->rectangle;
    profile_scene_release(&scene);
    scene = {};
    scene.phase = ProfilePhase::ready;
    scene.measure = r.message_measure_cache;
    if (!profile_scene_open(&scene, g_profile, &f.state, &f.users, kSelf, anchor, viewport))
        return check(false, "profile_open_failed");
    scene.presence = UiPresence::online;
    if (modal) {
        scene.presentation = ProfilePresentation::modal;
        scene.section = ProfileTab::activity;
        if (!profile_scene_layout(&scene, viewport, true)) return check(false, "profile_layout_failed");
    }
    ++scene.revision;
    for (u32 i = 0; i < scene.part_count; ++i) {
        ProfileMedia media{};
        if (!profile_media_resolve(scene, i, &media)) continue;
        const auto kind = scene.parts[i].media;
        bool ok = true;
        if (kind == ProfileMediaKind::avatar)
            ok = upload_png(r, media.key, g_storage->avatars[2], kAvatar, kAvatar);
        else if (kind == ProfileMediaKind::banner)
            ok = upload_png(r, media.key, g_storage->banner, kBannerW, kBannerH);
        else if (kind == ProfileMediaKind::activity_large)
            ok = upload_png(r, media.key, scene.parts[i].source ? g_storage->record : g_storage->game, kArt, kArt);
        else if (kind == ProfileMediaKind::activity_small)
            ok = upload_png(r, media.key, g_storage->avatars[5], kAvatar, kAvatar);
        else
            // Milo's server tag badge and the Member Since icon: both are MaiCord Lab, the first server.
            ok = upload_png(r, media.key, g_storage->icons[0], kIcon, kIcon);
        check(ok, "profile_media_failed");
    }
    renderer_set_layer_opacity(&r, RendererLayerSurface::profile, 1);
    r.profile_scene = &scene;
    return true;
}

// Settings catalog rows at representative values (see user_settings_ui_probe), the theme rows at the shot's theme
// (g_preferences).
SettingBinding binding_of(u64 id) noexcept {
    UiSettingsSchemaLocation location{};
    const auto* n = settings_control_location(id, &location) ? settings_catalog_node(location) : nullptr;
    return n ? static_cast<SettingBinding>(n->binding()) : SettingBinding::none;
}
bool palette(void*, u64 id, u32 choice, BackgroundTheme* output) noexcept {
    return settings_theme_swatch(g_preferences, binding_of(id), choice, output);
}
constexpr Utf8View kDevices[]{utf8_literal("Default"), utf8_literal("Speakers (Synthetic Audio)")};
constexpr Utf8View kGames[]{utf8_literal("Lumen Drift")};
constexpr Utf8View kBrowseThemes[]{utf8_literal("Browse")};
u32 project_panel(u32 panel, UiSettingsControl* out, UiSettingsControlPresentation* looks) noexcept {
    const auto& nodes = settings_catalog_panel(static_cast<SettingsPanel>(panel)).nodes;
    u32 count = 0;
    for (u32 i = 0; i < nodes.count && count < 32; ++i) {
        const auto& n = nodes[i];
        if ((n.flags & ui_settings_schema_search_hidden) || (n.kind == UiSettingsControlKind::category && n.binding()))
            continue;
        auto& c = out[count];
        c = {settings_control_id(panel, i),
             n.label(),
             n.description(),
             n.kind,
             true,
             (i % 3) != 1,
             n.choices(),
             n.default_choice() < n.choices().count ? n.default_choice() : 0,
             n.action_label(),
             nullptr};
        if (n.kind == UiSettingsControlKind::choice && !c.choices.count)
            c.choices = n.binding() == static_cast<u32>(SettingBinding::add_game)
                            ? ConstSlice<Utf8View>{kGames, 1}
                            : ConstSlice<Utf8View>{kDevices, 2};
        if (n.kind == UiSettingsControlKind::slider && c.choices.count > 120)
            c.selected_choice = c.choices.count * 2 / 3;
        looks[count] = {
            static_cast<UiSettingsVariant>(n.variant),
            static_cast<u8>(n.flags & ui_settings_schema_marks ? ui_settings_presentation_marks : 0),
            n.default_choice() < kUiSettingsNoDefault ? static_cast<u16>(n.default_choice())
                                                      : kUiSettingsNoDefault};
        SettingValue value{};
        if (n.kind == UiSettingsControlKind::palette &&
            settings_store_read(g_preferences, static_cast<SettingBinding>(n.binding()), &value))
            c.selected_choice = value.choice;
        // "Your themes" with no theme installed: the application lists only the Browse tile, drawn as an arrow,
        // and checks none.
        if (n.binding() == static_cast<u32>(SettingBinding::installed_themes)) {
            c.choices = {kBrowseThemes, 1};
            c.selected_choice = kUiSettingsNoChoice;
            looks[count].icon_plus_one = static_cast<u8>(static_cast<u8>(UiIcon::arrow_right) + 1);
        }
        ++count;
    }
    return count;
}
bool open_settings(Fixture& f, D3D11Renderer& r, SettingsPanel shown = SettingsPanel::appearance) noexcept {
    static bool registered;
    if (!registered) ui_page_registry_initialize(&f.registry, {f.pages, kSettingsPanelCount});
    bool ok = true;
    for (u32 panel = 0; ok && panel < kSettingsPanelCount; ++panel) {
        const auto& source = settings_catalog_panel(static_cast<SettingsPanel>(panel));
        // As settings_projection's ensure(): the store pages are wide hosts without a summary or rows of their own.
        const auto owner = static_cast<SettingsPanel>(panel);
        const bool store =
            owner == SettingsPanel::plugins || owner == SettingsPanel::themes || owner == SettingsPanel::effects;
        const u32 count = store ? 0 : project_panel(panel, f.controls[panel], f.looks[panel]);
        const u32 revision = f.contents[panel].revision + 1;
        f.contents[panel] = {source.title, store ? Utf8View{} : source.summary, {f.controls[panel], count},
                             revision};
        f.contents[panel].host = f.contents[panel].wide = store;
        f.contents[panel].presentation = f.looks[panel];
        ok = registered ||
             ui_page_registry_register(&f.registry,
                                       {{kSettingsNativeOwner, panel + 1u}, source.title, &f.contents[panel]})
                 .ok();
    }
    if (!registered) {
        ok = ok && ui_settings_scene_set_presentation(&f.settings, UiSettingsPresentation::modal) &&
             ui_settings_scene_bind_navigation(&f.settings, settings_catalog_navigation(true), 1);
        ui_settings_scene_bind_palette(&f.settings, {&f, palette, 1});
        if (!check(ok, "settings_registry_failed")) return false;
        registered = true;
    }
    const UiRect viewport{0, 0, r.width * 96.f / r.dpi, r.height * 96.f / r.dpi};
    const UiPageKey page{kSettingsNativeOwner, static_cast<u64>(shown) + 1};
    // The chrome as bind_chrome sets it: the text cache, the search field and the build under the sidebar. The
    // shots name the release they show, not the build's own version.
    ui_settings_scene_bind_theme_styles(&f.settings, f.theme.styles);
    ui_settings_scene_bind_measure(&f.settings, r.message_measure_cache);
    ui_settings_scene_set_navigation_note(&f.settings, utf8_literal("MaiCord 0.8.4\nWindows x64"));
    ui_settings_scene_set_search(&f.settings, {{{}, 0, 0, true, false, false}, nullptr, utf8_literal("Search")});
    renderer_bind_settings_scene(&r, &f.settings);
    const bool store =
        shown == SettingsPanel::plugins || shown == SettingsPanel::themes || shown == SettingsPanel::effects;
    return check(ui_page_registry_select(&f.registry, page).ok() &&
                     ui_settings_scene_update(&f.settings, &f.registry, viewport) &&
                     (store || f.settings.content.controls.count),
                 "settings_open_failed");
}
// Settings on the Plugins, Themes or Effects page over the catalog (showcase_probe_store.cpp).
bool open_store(Fixture& f, D3D11Renderer& r, CatalogKind kind) noexcept {
    const SettingsPanel panel = kind == CatalogKind::plugin  ? SettingsPanel::plugins
                                : kind == CatalogKind::theme ? SettingsPanel::themes
                                                             : SettingsPanel::effects;
    const UiRect viewport{0, 0, r.width * 96.f / r.dpi, r.height * 96.f / r.dpi};
    return open_settings(f, r, panel) &&
           check(showcase_store_page(r, &f.settings, &f.registry, kind, viewport), "store_page_failed");
}
void close_settings(D3D11Renderer& r) noexcept {
    showcase_store_close(r);
    renderer_bind_settings_scene(&r, nullptr);
}

// --- Content pages (the Server Hub, Channels & Roles) ---------------------------------------------------------------

// The hub's numbers: the members' week of play, the games and their players. All invented. Eight leaders fill the
// leaderboard's list without a scroll.
constexpr ShowcaseLeader kLeaders[]{{12, 1730, {0, 3, 1}, 3, 5}, {13, 1265, {2}, 1, 1},    {19, 1090, {1, 0}, 2, 2},
                                    {kSelf, 905, {0, 4}, 2, 2},  {15, 760, {3, 2, 4}, 3, 3}, {17, 540, {1}, 1, 1},
                                    {14, 420, {4, 0}, 2, 2},     {18, 255, {2}, 1, 1}};
constexpr const char* kGameNames[kShowcaseGames]{"Lumen Drift", "Neon Circuit", "Moss & Lanterns", "Ringfall",
                                                 "Harbor Blocks"};
constexpr u32 kGamePlayers[kShowcaseGames]{7, 5, 4, 3, 3};
u64 g_people_ids[kPeopleCount];

ShowcaseWorld world(Fixture& f, D3D11Renderer& r) noexcept {
    for (u32 i = 0; i < kPeopleCount; ++i) g_people_ids[i] = kPeople[i].id;
    const GuildRecord* guild = chat_state_store_find_guild(f.state, kGuild);
    return {&f.state,
            &f.users,
            &f.members,
            kGuild,
            kList,
            media_asset_guild_icon(kGuild, guild ? guild->icon_variant : 0, false),
            g_people_ids,
            kPeopleCount,
            r.dpi,
            r.width,
            r.height,
            1284,
            312,
            14,
            kLeaders,
            sizeof(kLeaders) / sizeof(kLeaders[0]),
            kGameNames,
            kGamePlayers,
            11,
            14};
}

// The page as the application's content page host shows it (src/app/shell/content_page.cpp): a centred column of
// the content area under the header, the chat column and the member list covered, its row selected in the list.
UiStoreScene g_page_scene;
UiStoreMeasure g_page_measure;
const app_detail::ContentPageOwner* g_page_owner;
bool page_media_key(const void*, u32 slot, const UiRect&, MediaAssetKey* key, u8* domain) noexcept {
    const auto* media = g_page_owner ? g_page_owner->media(slot) : nullptr;
    if (!media || !media->key.id) return false;
    *key = media->key;
    *domain = 0;
    return true;
}
// The page's pictures that are not resident yet (the avatars and the server icon are), painted at their size.
bool upload_page_pictures(D3D11Renderer& r, bool hub) noexcept {
    UiStoreMedia media{};
    u32 cursor = 0;
    bool ok = true;
    while (ui_store_scene_next_media(g_page_scene, &cursor, &media)) {
        if (media_atlas_peek(r.media_atlas, media.key).ok()) continue;
        const ShowcasePicture picture = hub ? showcase_hub_picture(media.slot) : ShowcasePicture{};
        u32 w{}, h{};
        display_pixels(ui_rect_width(media.rect), ui_rect_height(media.rect), r.dpi, kPhotoW, &w, &h);
        if (picture.art == ShowcaseArt::game_icon || picture.art == ShowcaseArt::game_cover)
            paint_game_cover(g_storage->photo, w, h, static_cast<u32>(picture.subject));
        else if (picture.art == ShowcaseArt::banner) paint_banner(g_storage->photo, w, h);
        else {
            u32 person = 0;
            while (person < kPeopleCount && kPeople[person].id != picture.subject) ++person;
            if (!check(picture.art == ShowcaseArt::avatar && person < kPeopleCount, "page_picture_unknown")) {
                ok = false;
                continue;
            }
            ok = upload_png(r, media.key, g_storage->avatars[person], kAvatar, kAvatar) && ok;
            continue;
        }
        ok = upload_png(r, media.key, g_storage->photo, w, h) && ok;
    }
    return ok;
}
void browse_clock(Fixture& f, bool now) noexcept;
bool show_page(Fixture& f, D3D11Renderer& r, const app_detail::ContentPageOwner* owner, bool hub) noexcept {
    if (!check(owner != nullptr, "page_owner_missing")) return false;
    g_page_owner = owner;
    g_page_row = owner->row;
    if (!project(f, r)) return false;
    // Browse Channels reads the times after the channel list was laid out, so the list keeps its unread marks.
    if (!hub) browse_clock(f, true);
    if (!g_page_scene.nodes && !check(ui_store_scene_open(&g_page_scene), "page_open_failed")) return false;
    g_page_measure = ui_store_cache_measure(r.message_measure_cache);
    g_page_scene.measure = &g_page_measure;
    g_page_scene.media_key = page_media_key;
    g_page_scene.active = true;
    UiRect viewport = ui_scene_content_rectangle(f.shell, UiSemantic::content);
    viewport.top = ui_scene_content_rectangle(f.shell, UiSemantic::title_bar).bottom;
    viewport.right = r.width * 96.f / r.dpi;
    const float pad = owner->padding;
    const float room = maximum(1.f, ui_rect_width(viewport) - pad * 2);
    const float width = minimum(room, owner->column_maximum);
    const float left = viewport.left + pad + (room - width) * .5f;
    const UiRect column{left, viewport.top + pad, left + width, viewport.bottom - pad};
    ui_store_scene_begin(&g_page_scene);
    UiStoreBuilder builder(&g_page_scene);
    owner->build(builder, width);
    if (!check(ui_store_scene_commit(&g_page_scene, viewport, column, viewport), "page_commit_failed"))
        return false;
    renderer_bind_content_page(&r, &g_page_scene, owner->row);
    r.retained_presentation.valid = false;
    return check(upload_page_pictures(r, hub), "page_pictures_failed");
}
void close_page(Fixture& f, D3D11Renderer& r) noexcept {
    renderer_bind_content_page(&r, nullptr, 0);
    g_page_owner = nullptr;
    g_page_row = 0;
    project(f, r);
}
// Browse Channels says when each channel was last active by the real clock: for its shot the channels of the server
// take messages from minutes to days before now, and give back their own afterwards.
u64 g_saved_last[kChannels];
void browse_clock(Fixture& f, bool now) noexcept {
    constexpr u32 kMinutesAgo[]{0, 2 * 1440, 5, 0, 3, 40, 6 * 60, 2 * 1440 + 30, 26 * 60, 0, 0, 0};
    u32 next = 0;
    for (u32 i = 0; i < f.state.channel_count && i < kChannels; ++i) {
        ChannelRecord& c = f.state.channels[i];
        if (c.guild_id != kGuild) continue;
        if (now) {
            g_saved_last[i] = c.last_message_id;
            const u32 minutes = next < sizeof(kMinutesAgo) / sizeof(kMinutesAgo[0]) ? kMinutesAgo[next] : 60;
            ++next;
            if (c.type != 4 && c.type != 2)
                c.last_message_id =
                    ((clock_unix_milliseconds() - minutes * 60'000ull - kSnowflakeEpochMs) << 22) + i;
        } else {
            c.last_message_id = g_saved_last[i];
        }
    }
}

wchar_t g_frame_name[64];
const wchar_t* frame_name(const wchar_t* stem, u32 index) noexcept {
    u32 n = 0;
    for (const wchar_t* s = L"showcase-anim-"; *s; ++s) g_frame_name[n++] = *s;
    for (const wchar_t* s = stem; *s; ++s) g_frame_name[n++] = *s;
    g_frame_name[n++] = L'-';
    g_frame_name[n++] = static_cast<wchar_t>(L'0' + index / 100 % 10);
    g_frame_name[n++] = static_cast<wchar_t>(L'0' + index / 10 % 10);
    g_frame_name[n++] = static_cast<wchar_t>(L'0' + index % 10);
    for (const wchar_t* s = L".bmp"; *s; ++s) g_frame_name[n++] = *s;
    g_frame_name[n] = 0;
    return g_frame_name;
}

// A message arriving as the Gateway pump applies MESSAGE_CREATE: the
// author's typing ends and the timeline inserts it, following the bottom.
bool arrive(Fixture& f, u64 id, u64 author, Utf8View content, u64 reply_to = 0, u64 reply_author = 0,
            Utf8View reply_name = {}, Utf8View reply_content = {}) noexcept {
    GatewayMessageEvent m{};
    m.id = id;
    m.channel_id = kChannel;
    m.author_id = author;
    m.timestamp_ms = snowflake_timestamp_ms(id);
    m.content = content;
    m.fields = gateway_message_field_id | gateway_message_field_channel_id |
               gateway_message_field_author_id | gateway_message_field_content |
               gateway_message_field_timestamp;
    if (reply_to) {
        m.fields |= gateway_message_field_message_reference | gateway_message_field_referenced_message;
        m.reference = {reply_to,   kChannel, kGuild,        reply_author,
                       reply_name, {},       reply_content, GatewayMessageReferenceState::available};
    }
    (void)typing_store_note_message(&f.typing, kChannel, author, false);
    return check(message_timeline_apply_created(&f.timeline, m).ok(), "message_create_failed");
}

// MESSAGE_REACTION_ADD into the rich store, as the pump applies it.
bool react(Fixture& f, u64 id, Utf8View emoji, bool self) noexcept {
    const auto found = message_store_find(f.store, id);
    const MessageRecord* record = found.ok() ? message_store_resolve(f.store, found.handle) : nullptr;
    return check(record &&
                     message_rich_store_mutate_reaction(&f.rich, id, record->revision,
                                                        {0, emoji, MessageReactionType::normal,
                                                         MessageRichReactionMutationKind::add, self, false})
                         .ok(),
                 "reaction_add_failed");
}

// The bot's deferred answer to /release: the attribution header with "is
// thinking...", then the release card and link buttons replace it. As on
// Discord, the interaction's id comes just before its response message's.
bool answer_release(Fixture& f, u64 id, bool ready) noexcept {
    GatewayMessageEmbed card{};
    card.type = GatewayMessageEmbedType::rich;
    card.title = utf8_literal("MaiCord 0.8.4");
    card.url = utf8_literal("https://lab.example/releases/0.8.4");
    card.description = utf8_literal("More reliable voice calls, MaiCord's own HE-AAC decoder and profile cards that "
                                    "move apart.");
    card.color = 0x7c5cff;
    card.has_color = card.has_title = true;
    GatewayMessageComponent components[3]{};
    components[0].type = gateway_component_action_row;
    components[0].parent = 0xFFFFu;
    components[1].type = components[2].type = gateway_component_button;
    components[1].style = components[2].style = 5;
    components[1].label = utf8_literal("Release notes");
    components[1].url = utf8_literal("https://lab.example/releases/0.8.4");
    components[2].label = utf8_literal("Download");
    components[2].url = utf8_literal("https://lab.example/download");
    components[2].order = 1;
    GatewayMessageEvent m{};
    m.id = id;
    m.channel_id = kChannel;
    m.author_id = kBot;
    m.author_bot = true;
    m.timestamp_ms = snowflake_timestamp_ms(id);
    m.fields = gateway_message_field_id | gateway_message_field_channel_id | gateway_message_field_author_id |
               gateway_message_field_content | gateway_message_field_timestamp | gateway_message_field_type |
               gateway_message_field_flags | gateway_message_field_interaction;
    m.type = 20;
    m.interaction = {id - 1, kSelf, utf8_literal("Mai"), {f.avatar_hashes[0], 32}, utf8_literal("release"), 2};
    if (!ready) {
        m.flags = 1u << 7; // The API's LOADING flag.
        return check(message_timeline_apply_created(&f.timeline, m).ok(), "bot_message_failed");
    }
    m.fields |= gateway_message_field_embeds | gateway_message_field_components;
    m.embeds = {&card, 1};
    m.components = {components, 3};
    return check(message_timeline_apply_updated(&f.timeline, m).ok(), "bot_answer_failed");
}

// The composer's picker as a slash opens it: the bot's commands and the
// built-in ones beside their rail, or under a title, what a query matches.
// list: the default discovery or /release query, what "/g" matches (/gif), or
// /gif's required option once the command is chosen.
enum class CommandList : u8 { release, gif, gif_option };
bool open_commands(Fixture& f, D3D11Renderer& r, Utf8View title = {},
                   CommandList list = CommandList::release) noexcept {
    const UiLayoutNode* compose =
        ui_widget_manager_layout_node(f.composer_scene.widgets, f.composer_scene.surface);
    if (!check(compose != nullptr, "picker_anchor_missing")) return false;
    const auto picture = [&](PopupItem& item) noexcept {
        item.flags |= popup_item_avatar;
        item.media_id = kBot;
        item.media_variant = user_avatar_variant({f.avatar_hashes[kPeopleCount - 1], 32});
    };
    const auto command = [](PopupItem& item, u32 action, Utf8View name, Utf8View detail) noexcept {
        item = {name, action, popup_item_enabled | popup_item_command_row, 0};
        item.detail = detail;
    };
    const auto release = utf8_literal("/release"),
               release_detail = utf8_literal("Post the release notes\x1FLab Bot\x1Fversion");
    PopupItem items[9]{};
    u32 count = 0;
    const bool query = title.bytes != 0;
    if (list == CommandList::gif) {
        items[count++] = {title, 1, popup_item_command_section, 0};
        command(items[count], 2, utf8_literal("/gif"),
                utf8_literal("Search Animated GIFs on the Web\x1F"
                             "Built-in\x1Fquery"));
        // Query results show the app's picture: Built-in's is the command icon.
        items[count++].presentation = ui_menu_row_presentation(UiIcon::command);
    } else if (list == CommandList::gif_option) {
        items[count++] = {utf8_literal("REQUIRED OPTIONS"), 1, popup_item_command_section, 0};
        items[count] = {utf8_literal("query"), 2, popup_item_enabled, 0};
        items[count++].detail = utf8_literal("Search for a GIF");
    } else if (query) {
        items[count++] = {title, 1, popup_item_command_section, 0};
        command(items[count], 2, release, release_detail);
        picture(items[count++]);
    } else {
        items[count] = {utf8_literal("Lab Bot"), 1,
                        popup_item_enabled | popup_item_command_category | popup_item_checked, 0};
        picture(items[count++]);
        items[count] = {utf8_literal("Built-in"), 2,
                        popup_item_enabled | popup_item_command_category | popup_item_separator_before, 0};
        items[count++].presentation = ui_menu_row_presentation(UiIcon::command);
        items[count] = {utf8_literal("Lab Bot"), 3, popup_item_command_section, 0};
        picture(items[count++]);
        command(items[count++], 4, release, release_detail);
        command(items[count++], 5, utf8_literal("/nightly"),
                utf8_literal("Show the latest nightly build\x1FLab Bot"));
        command(items[count++], 6, utf8_literal("/poll"),
                utf8_literal("Ask the channel a question\x1FLab Bot\x1Fquestion answers"));
        items[count] = {utf8_literal("Built-in"), 7, popup_item_command_section, 0};
        items[count++].presentation = ui_menu_row_presentation(UiIcon::command);
        command(items[count++], 8, utf8_literal("/shrug"),
                utf8_literal("Appends \xC2\xAF\\_(\xE3\x83\x84)_/\xC2\xAF to your message.\x1F"
                             "Built-in\x1Fmessage"));
    }
    const UiRect viewport{0, 0, r.width * 96.f / r.dpi, r.height * 96.f / r.dpi};
    if (!check(popup_scene_open(&f.popup, PopupKind::autocomplete, kChannel, {items, count}, compose->rectangle,
                                viewport, ui_rect_width(compose->rectangle), true)
                   .ok(),
               "picker_open_failed"))
        return false;
    // As in the application, query results focus their first row. The discovery list and the unset options list
    // start without a selection.
    f.popup.selected_index = query ? 1 : ~0u;
    renderer_set_layer_opacity(&r, RendererLayerSurface::popup, 1);
    return check(renderer_bind_popup_scene(&r, &f.popup), "picker_bind_failed");
}
// The popup alone; the draft stays.
void close_popup(Fixture& f) noexcept { popup_scene_close(&f.popup); }
void close_commands(Fixture& f) noexcept {
    close_popup(f);
    message_composer_clear(&f.composer);
    f.command = {};
    g_gif_phase = g_gif_selected = 0;
}

// The selected /gif as the composer projects it: the option bar, then the
// query chip once its key is typed, holding `query_bytes` of value.
void gif_command(Fixture& f, bool chip, u32 query_bytes) noexcept {
    auto& c = f.command;
    c.command.name_bytes = 4;
    c.option_chip_count = chip ? 1 : 0;
    if (chip) {
        const u16 end = static_cast<u16>(11 + query_bytes);
        c.option_chips[0] = {4, 5, 11, end, end, message_composer_chip_active};
    }
    c.command_bar_name = chip ? utf8_literal("query") : utf8_literal("/gif");
    c.command_bar_detail =
        chip ? utf8_literal("Search for a GIF") : utf8_literal("Search Animated GIFs on the Web");
}

// Mai sends the second result: the GIF arrives as an image on her message.
bool send_gif(Fixture& f) noexcept {
    GatewayMessageAttachment gif{};
    gif.id = 0x5c0002;
    gif.size = 96'412;
    gif.filename = utf8_literal("party-blob.gif");
    gif.content_type = utf8_literal("image/gif");
    gif.url = utf8_literal("https://cdn.discordapp.com/attachments/311/6029314/party-blob.gif");
    gif.width = 400;
    gif.height = 300;
    gif.has_width = gif.has_height = true;
    GatewayMessageEvent m{};
    m.id = kGifMessage;
    m.channel_id = kChannel;
    m.author_id = kSelf;
    m.timestamp_ms = snowflake_timestamp_ms(kGifMessage);
    m.fields = gateway_message_field_id | gateway_message_field_channel_id |
               gateway_message_field_author_id | gateway_message_field_content |
               gateway_message_field_timestamp | gateway_message_field_attachments;
    m.attachments = {&gif, 1};
    return check(message_timeline_apply_created(&f.timeline, m).ok(), "gif_message_failed");
}

// The animated hero: 10.7 s at 12.5 fps over the look the caller set, its effect running from `phase`.
// Juniper finishes typing and posts, reactions land and Ada replies. Mai then
// types /gif: the picker narrows to it, its option bar and query chip appear,
// the results open above them and the second one is sent. Last she types a
// slash, picks /release and the bot thinks and answers. The clock, dots and
// effect phase are fixed per frame, so every run draws the same frames. `silk`:
// under the Silk Waves theme, where Juniper talks about its colours and Ada
// answers with the theme's code.
void hero_loop(Fixture& f, D3D11Renderer& r, bool silk, float phase) noexcept {
    constexpr u32 kFrames = 134;
    constexpr float kStep = .08f;
    // Snowflakes grow with every arrival, so each message lands at the bottom; the /release response comes
    // after the GIF Mai sent before it.
    const u64 juniper = snowflake(0, 10), ada = snowflake(0, 20), release = snowflake(0, 51);
    static_assert(snowflake(0, 51) - 1 > kGifMessage);
    constexpr u32 kFrameMs = 80, kThinking = 113, kAnswer = 121;
    constexpr Utf8View fire = utf8_literal("\xF0\x9F\x94\xA5"), eyes = utf8_literal("\xF0\x9F\x98\x8D");
    constexpr Utf8View rocket = utf8_literal("\xF0\x9F\x9A\x80"), party = utf8_literal("\xF0\x9F\x8E\x89");
    const Utf8View juniper_text =
        silk ? utf8_literal("<@14> the ribbon went purple for September and the whole theme followed it "
                            "\xF0\x9F\x92\x9C")
             : utf8_literal("<@14> the comets at 80% speed look amazing with Ocean \xF0\x9F\x8C\x8A");
    const Utf8View ada_text =
        silk ? utf8_literal("Love it. Let's ship it Friday \xF0\x9F\x9A\x80 This is all a theme needs:\n"
                            "```json\n"
                            "\"background\": {\n"
                            "  \"effect\": \"silk-waves\",\n"
                            "  \"follow\": {\"month\": \"month\", \"phase\": \"sky\"}\n"
                            "}\n"
                            "```")
             : utf8_literal("Love it. Let's ship it Friday \xF0\x9F\x9A\x80");
    // What the popup lists now, the draft's first frame and its query length.
    enum class Popup : u8 { none, discover, release, gif, gif_option } popup = Popup::none;
    Utf8View title{};
    u32 composing_from = 0, popup_from = 0, query_bytes = 0;
    bool composing = false;
    const auto insert = [&](const char* s) noexcept {
        message_composer_insert_utf8(&f.composer, text(s));
    };
    const auto open = [&](Popup next, const char* heading, u32 frame) noexcept {
        popup = next;
        title = text(heading);
        popup_from = frame;
    };
    const auto start_composing = [&](u32 frame) noexcept {
        f.composer.focused = true;
        composing = true;
        composing_from = frame;
    };
    for (u32 frame = 0; frame < kFrames; ++frame) {
        bool changed = true;
        g_clock_ms = u64{frame} * kFrameMs;
        f.composer_scene.typing_phase = f.messages.interaction_phase =
            ui_typing_dots_phase(g_clock_ms, true);
        switch (frame) {
        case 8:
            arrive(f, juniper, 13, juniper_text);
            break;
        case 13:
            react(f, juniper, fire, false);
            break;
        case 16:
            react(f, juniper, eyes, false);
            break;
        case 20:
            check(typing_store_start(&f.typing, kChannel, 11, kNowSeconds * 1000 + 3'500).ok(),
                  "typing_failed");
            break;
        case 30:
            arrive(f, ada, 11, ada_text, juniper, 13, utf8_literal("Juniper"), juniper_text);
            break;
        case 35:
            react(f, ada, rocket, true);
            break;
        case 38:
            react(f, ada, rocket, false);
            break;
        // Mai types /gif: the picker opens on the slash and narrows as she types.
        case 42:
            start_composing(frame);
            insert("/");
            open(Popup::discover, "", frame);
            break;
        // The application writes the results' title in capitals, the query too.
        case 47:
            insert("g");
            open(Popup::gif, "COMMANDS MATCHING /G", frame);
            break;
        case 49:
            insert("i");
            open(Popup::gif, "COMMANDS MATCHING /GI", frame);
            break;
        case 51:
            insert("f");
            open(Popup::gif, "COMMANDS MATCHING /GIF", frame);
            break;
        // The command is chosen: its option bar shows, with the required option listed.
        case 54:
            insert(" ");
            gif_command(f, false, 0);
            open(Popup::gif_option, "", frame);
            break;
        // The option is picked: its chip opens and the list closes.
        case 58:
            insert("query:");
            gif_command(f, true, 0);
            popup = Popup::none;
            close_popup(f);
            break;
        case 60:
        case 62:
        case 64:
        case 66:
        case 68:
        {
            const char letter[2]{"party"[query_bytes], 0};
            insert(letter);
            f.composer.focused = true;
            gif_command(f, true, ++query_bytes);
            break;
        }
        // After the 300 ms debounce the results load, then show.
        case 72:
            g_gif_phase = 1;
            break;
        case 75:
            g_gif_phase = 2;
            break;
        case 81:
            g_gif_selected = 1;
            break;
        case 87:
            composing = false;
            f.composer.focused = false;
            close_commands(f);
            send_gif(f);
            query_bytes = 0;
            break;
        case 92:
        case 95:
            react(f, kGifMessage, party, false);
            break;
        // Then a slash, /rel and the bot's answer.
        case 99:
            start_composing(frame);
            insert("/");
            open(Popup::discover, "", frame);
            break;
        case 104:
            insert("r");
            open(Popup::release, "COMMANDS MATCHING /R", frame);
            break;
        case 106:
            insert("e");
            open(Popup::release, "COMMANDS MATCHING /RE", frame);
            break;
        case 108:
            insert("l");
            open(Popup::release, "COMMANDS MATCHING /REL", frame);
            break;
        case kThinking:
            composing = false;
            popup = Popup::none;
            f.composer.focused = false;
            close_commands(f);
            answer_release(f, release, false);
            break;
        case kAnswer:
            answer_release(f, release, true);
            break;
        case 127:
            react(f, release, party, false);
            break;
        case 130:
            react(f, release, rocket, false);
            break;
        default:
            // "is working..." is message text, so its dots lay out again.
            changed = frame > kThinking && frame < kAnswer;
        }
        if ((changed || composing) && !project(f, r)) return;
        if (composing) {
            f.composer_scene.caret_visible = (frame - composing_from) / 6 % 2 == 0;
            r.retained_presentation.valid = false;
        }
        if (popup != Popup::none) {
            open_commands(f, r, title,
                          popup == Popup::gif          ? CommandList::gif
                          : popup == Popup::gif_option ? CommandList::gif_option
                                                       : CommandList::release);
            if (frame - popup_from < 2 && popup == Popup::discover)
                renderer_set_layer_opacity(&r, RendererLayerSurface::popup,
                                           frame == popup_from ? .5f : 1.f);
        }
        shot(f, r, frame_name(L"hero", frame), phase + frame * kStep);
    }
}

// MAICORD_SHOWCASE_THEME names a theme that changes with the time of day (the catalog's Silk Waves theme) and
// MAICORD_SHOWCASE_EFFECT, optionally, the .mcfx it asks for: then the probe takes only the main window at 03:00,
// 08:00, 12:00, 18:00 and 21:00 in April and October (showcase-day-MM-HH.bmp), with the theme's look and the
// effect's mc_ambient as MaiCord sets them at that moment.
u8* read_whole(const wchar_t* variable, u32 maximum, u32* bytes) noexcept {
    wchar_t path[600];
    const DWORD length = GetEnvironmentVariableW(variable, path, 600);
    if (!length || length >= 600) return nullptr;
    auto* data = static_cast<u8*>(VirtualAlloc(nullptr, maximum, MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE));
    const HANDLE file = CreateFileW(path, GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, 0, nullptr);
    DWORD read = 0;
    const bool ok = data && file != INVALID_HANDLE_VALUE && ReadFile(file, data, maximum, &read, nullptr) && read;
    if (file != INVALID_HANDLE_VALUE) CloseHandle(file);
    if (!ok && data) VirtualFree(data, 0, MEM_RELEASE);
    *bytes = read;
    return ok ? data : nullptr;
}
u32 g_theme_scratch[kClientThemeDocumentMaximumBytes / 2];
ClientThemeDocument g_day_theme{};
McfxWorkspace g_effect_workspace;
// The mean colour of the frame just drawn (whatever the channel order), for strip checks.
bool frame_mean(D3D11Renderer& r, float (&mean)[3]) noexcept {
    ProbeTargetReadback image{};
    if (probe_target_readback(r, &image)) return false;
    double sum[3]{};
    for (u32 y = 0; y < image.height; ++y) {
        const u8* row = static_cast<const u8*>(image.mapped.pData) + y * image.mapped.RowPitch;
        for (u32 x = 0; x < image.width; ++x)
            for (u32 c = 0; c < 3; ++c)
                sum[c] += row[x * 4 + c];
    }
    for (u32 c = 0; c < 3; ++c)
        mean[c] = static_cast<float>(sum[c] / (static_cast<double>(image.width) * image.height));
    return true;
}
// The squared distance between two mean colours.
float mean_distance2(const float (&a)[3], const float (&b)[3]) noexcept {
    float sum = 0;
    for (u32 c = 0; c < 3; ++c) sum += (a[c] - b[c]) * (a[c] - b[c]);
    return sum;
}
// MAICORD_SHOWCASE_TRANSITIONS, with the theme and its effect: two strips run at 30 fps, every fourth frame written.
// showcase-anim-glide-NNN.bmp: on 3 October the clock jumps from 12:00 to 21:00, and the theme glides from its day look
// to its night look (client_theme_glide over kEffectAmbientEaseMs) while the effect's appearance eases beside it.
// showcase-anim-month-NNN.bmp: at noon the effect's Month knob turns from October to April halfway through a run; the
// frames must pass through colours between the two, no capture to the next moving more than half the way.
bool transitions(Fixture& f, D3D11Renderer& r, const BackgroundEffectSpec& base, const McfxPackage& effect) noexcept {
    BackgroundEffectSpec spec = base;
    McfxKnobValue values[kMcfxKnobMaximum];
    mcfx_knob_defaults(effect, values);
    u32 month = ~0u;
    for (u32 k = 0; k < effect.knob_count; ++k)
        if (bytes_equal(effect.knobs[k].id, "month", 6)) month = k;
    if (!check(month != ~0u, "transition_month_knob_missing")) return false;
    const auto select = [&](u32 knob_month) noexcept {
        values[month].number = static_cast<float>(knob_month);
        mcfx_knob_pack(effect, values, spec.knobs);
        return renderer_select_effect(&r, spec, {1.f, 1.f, spec.blend, 4, 2, EffectBudget::high, false}).state !=
               EffectSelect::rejected;
    };
    const auto inputs = [&](EffectAmbient& ambient, u16 hour, u64 now) noexcept {
        float values_now[4];
        const EffectAmbientSources sources{{2026, 10, 3, hour, 0}, f.theme.appearance != ThemeAppearance::light, false,
                                           true};
        renderer_set_effect_light(&r, effect_ambient_sample(&ambient, effect.uses, sources, now, true, false, values_now));
        renderer_set_effect_ambient(&r, values_now);
    };
    // The day to night glide: a second of the day look, then the jump.
    Theme day = client_theme_document_at(g_day_theme, 12 * 60, 10, 3);
    Theme night = client_theme_document_at(g_day_theme, 21 * 60, 10, 3);
    ui_theme_resolve_emphasis(&day);
    ui_theme_resolve_emphasis(&night);
    renderer_clear_effect(&r);
    if (!check(select(0) && r.effect.selected, "transition_effect_select_failed")) return false;
    r.effect.step = r.effect.budget.step = r.effect.budget.ceiling = 4;
    r.effect.budget.warmup = 0x7fffffff;
    EffectAmbient ambient{};
    float phase = 6.f;
    u64 now = 1000;
    u32 captured = 0;
    constexpr u32 kRunIn = 30, kFrames = kRunIn + kEffectAmbientEaseMs * 30 / 1000 + 4;
    for (u32 frame = 0; frame < kFrames; ++frame, phase += 1.f / 30, now += 33) {
        f.theme = frame < kRunIn ? day : night;
        if (frame >= kRunIn)
            client_theme_glide(&f.theme, day, now - (1000 + kRunIn * 33), kEffectAmbientEaseMs);
        inputs(ambient, frame < kRunIn ? 12 : 21, now);
        if (frame + 2 >= kRunIn && (frame + 2 - kRunIn) % 4 == 0) {
            if (!project(f, r) || !shot(f, r, frame_name(L"glide", captured++), phase)) return false;
        } else if (!check(renderer_set_background_phase(&r, phase) &&
                              d3d11_renderer_draw_stream(&r, f.theme, true, true, nullptr, 10'000),
                          "transition_frame_failed")) {
            return false;
        }
    }
    // The month: a second of October at noon, then April.
    f.theme = day;
    if (!project(f, r)) return false;
    renderer_clear_effect(&r);
    if (!check(select(10) && r.effect.selected, "transition_effect_select_failed")) return false;
    r.effect.step = r.effect.budget.step = r.effect.budget.ceiling = 4;
    r.effect.budget.warmup = 0x7fffffff;
    ambient = {};
    float means[16][3]{};
    captured = 0;
    for (u32 frame = 0; frame < kRunIn + 48; ++frame, phase += 1.f / 30, now += 33) {
        if (frame == kRunIn && !check(select(4), "transition_month_select_failed")) return false;
        inputs(ambient, 12, now);
        if (frame + 4 >= kRunIn && (frame + 4 - kRunIn) % 4 == 0 && captured < 16) {
            if (!shot(f, r, frame_name(L"month", captured), phase) || !frame_mean(r, means[captured]))
                return check(false, "transition_month_capture_failed");
            ++captured;
        } else if (!check(renderer_set_background_phase(&r, phase) &&
                              d3d11_renderer_draw_stream(&r, f.theme, true, true, nullptr, 10'000),
                          "transition_frame_failed")) {
            return false;
        }
    }
    // means[0] is October, the last April; the ones between must be on the way (10 % to 90 % of it), in steps no
    // longer than half of it. Distances squared.
    const float total = mean_distance2(means[0], means[captured - 1]);
    u32 between = 0;
    float largest = 0;
    for (u32 i = 1; i < captured; ++i) {
        const float to_end = mean_distance2(means[i], means[captured - 1]), step = mean_distance2(means[i], means[i - 1]);
        between += to_end > total * .01f && to_end < total * .81f;
        largest = step > largest ? step : largest;
    }
    renderer_clear_effect(&r);
    return check(total > 1.f && between >= 3 && largest <= total * .25f, "transition_month_jumped");
}
// MAICORD_SHOWCASE_THEME's document into g_day_theme and, when MAICORD_SHOWCASE_EFFECT names one, its effect into
// g_effect_workspace and `spec`; *package is then the file, which the caller frees. *taken: a theme is named.
bool load_day(bool* taken, BackgroundEffectSpec* spec, u8** package) noexcept {
    u32 bytes = 0;
    u8* text = read_whole(L"MAICORD_SHOWCASE_THEME", kClientThemeDocumentMaximumBytes, &bytes);
    *taken = text != nullptr;
    *package = nullptr;
    if (!text) return true;
    const bool parsed = client_theme_document_parse({reinterpret_cast<const char*>(text), bytes},
                                                    client_theme_document_defaults(),
                                                    {g_theme_scratch, kClientThemeDocumentMaximumBytes / 2},
                                                    &g_day_theme)
                            .ok() &&
                        client_theme_document_scheduled(g_day_theme);
    VirtualFree(text, 0, MEM_RELEASE);
    if (!check(parsed, "day_theme_parse_failed")) return false;
    u32 package_bytes = 0;
    *package = read_whole(L"MAICORD_SHOWCASE_EFFECT", 2u << 20, &package_bytes);
    const McfxPackage& effect = g_effect_workspace.package;
    if (*package) {
        if (!check(mcfx_parse({*package, package_bytes}, &g_effect_workspace).ok(), "day_effect_parse_failed"))
            return false;
        McfxKnobValue values[kMcfxKnobMaximum];
        mcfx_knob_defaults(effect, values);
        mcfx_knob_pack(effect, values, spec->knobs);
        spec->bytecode = effect.shaders[0];
        spec->identity = hash64_bytes(kHash64Seed, *package, package_bytes) | 1;
        spec->uses = effect.uses;
        spec->blend = effect.blend;
        if (effect.graph.pass_count) {
            spec->graph = &effect.graph;
            spec->shaders = effect.shaders;
        }
    }
    return true;
}
// f.theme as the day theme has it at `hour` on the 3rd of `month`, the view laid out by `layout`, and with a package
// its effect, selected afresh so the cloth starts over, run for two seconds at 30 fps up to *phase.
bool day_moment(Fixture& f, D3D11Renderer& r, const BackgroundEffectSpec& spec, bool package, u32 month, u32 hour,
                bool (*layout)(Fixture&, D3D11Renderer&) noexcept, float* phase) noexcept {
    f.theme = client_theme_document_at(g_day_theme, hour * 60, month, 3);
    ui_theme_resolve_emphasis(&f.theme);
    *phase = 6.f;
    if (package) {
        renderer_clear_effect(&r);
        if (!check(renderer_select_effect(&r, spec, {1.f, 1.f, spec.blend, 4, 2, EffectBudget::high, false}).state !=
                           EffectSelect::rejected &&
                       r.effect.selected,
                   "day_effect_select_failed"))
            return false;
        r.effect.step = r.effect.budget.step = r.effect.budget.ceiling = 4;
        r.effect.budget.warmup = 0x7fffffff;
        EffectAmbient ambient{};
        float inputs[4];
        // The 3rd: Silk Waves turns toward the next month's colours from the 5th.
        const EffectAmbientSources sources{{2026, static_cast<u16>(month), 3, static_cast<u16>(hour), 0},
                                           f.theme.appearance != ThemeAppearance::light, false, true};
        renderer_set_effect_light(&r, effect_ambient_sample(&ambient, g_effect_workspace.package.uses, sources, 1000,
                                                            false, false, inputs));
        renderer_set_effect_ambient(&r, inputs);
    }
    if (!layout(f, r)) return false;
    for (u32 step = 0; package && step < 60; ++step, *phase += 1.f / 30)
        if (!check(renderer_set_background_phase(&r, *phase) &&
                       d3d11_renderer_draw_stream(&r, f.theme, true, true, nullptr, 10'000),
                   "day_effect_frame_failed"))
            return false;
    return true;
}
// MAICORD_SHOWCASE_HERO (the window in DIPs, "1440x900"), with the day theme: only the hero, in that
// theme at 23:00 on 3 September (Silk Waves' violet month) with the channel tabs on: four channel tabs
// (#general shows, #design-crit has unread messages) and a media tab whose trailer plays in the
// background, the server's name in its region beside the window buttons. Stills at 2x and 1x
// (showcase-hero-day@2x.bmp, @1x), then the animated loop at 1x from the 1x still
// (showcase-anim-hero-NNN.bmp).
UiTabStripView g_hero_tabs;
bool hero_day(Fixture& f, D3D11Renderer& r, const BackgroundEffectSpec& spec, bool package,
              const wchar_t* size) noexcept {
    u32 extent[2]{}, which = 0;
    for (const wchar_t* c = size; *c; ++c)
        if (*c == L'x' && !which) which = 1;
        else if (*c >= L'0' && *c <= L'9' && extent[which] < 10'000)
            extent[which] = extent[which] * 10 + static_cast<u32>(*c - L'0');
        else return check(false, "hero_size_invalid");
    if (!check(extent[0] >= 800 && extent[0] <= 3840 && extent[1] >= 600 && extent[1] <= 2160,
               "hero_size_invalid"))
        return false;
    g_width = extent[0];
    g_height = extent[1];
    struct Tab {
        const char* label;
        UiIcon icon;
        u8 flags;
    };
    // Every label fits the caption's 16 glyph quads a tab.
    constexpr Tab kTabs[]{{"general", UiIcon::channel, kUiTabActive},
                          {"design-crit", UiIcon::channel, kUiTabUnread},
                          {"show-and-tell", UiIcon::channel, 0},
                          {"Pairing Room", UiIcon::speaker, 0},
                          {"Launch trailer", UiIcon::audio_lines, kUiTabPlaying}};
    for (const Tab& tab : kTabs)
        g_hero_tabs.items[g_hero_tabs.count++] = {
            text(tab.label), tab.icon, tab.flags, 0, 0, 0, tab.flags & kUiTabActive ? 1.f : 0.f, {}};
    g_tabs = &g_hero_tabs;
    constexpr u32 kMonth = 9, kHour = 23;
    float phase = 6.f;
    if (!size_window(f, r, 192) || !day_moment(f, r, spec, package, kMonth, kHour, project, &phase) ||
        !shot(f, r, L"showcase-hero-day@2x.bmp", phase) || !size_window(f, r, 96) ||
        !day_moment(f, r, spec, package, kMonth, kHour, project, &phase) ||
        !shot(f, r, L"showcase-hero-day@1x.bmp", phase))
        return false;
    hero_loop(f, r, true, phase);
    return true;
}
bool theme_day(Fixture& f, D3D11Renderer& r, bool* taken) noexcept {
    BackgroundEffectSpec spec{};
    u8* package = nullptr;
    if (!load_day(taken, &spec, &package)) return false;
    if (!*taken) return true;
    wchar_t hero[16]{};
    const DWORD hero_length = GetEnvironmentVariableW(L"MAICORD_SHOWCASE_HERO", hero, 16);
    if (hero_length && hero_length < 16) {
        const bool ok = hero_day(f, r, spec, package != nullptr, hero);
        if (package) VirtualFree(package, 0, MEM_RELEASE);
        return ok && g_failures == 0;
    }
    constexpr u32 kMonths[]{4, 10}, kHours[]{3, 8, 12, 18, 21};
    for (const u32 month : kMonths)
        for (const u32 hour : kHours) {
            float phase = 6.f;
            if (!day_moment(f, r, spec, package != nullptr, month, hour, project, &phase)) return false;
            wchar_t name[40] = L"showcase-day-MM-HH.bmp";
            name[13] = static_cast<wchar_t>(L'0' + month / 10);
            name[14] = static_cast<wchar_t>(L'0' + month % 10);
            name[16] = static_cast<wchar_t>(L'0' + hour / 10);
            name[17] = static_cast<wchar_t>(L'0' + hour % 10);
            shot(f, r, name, phase);
        }
    if (package && GetEnvironmentVariableW(L"MAICORD_SHOWCASE_TRANSITIONS", nullptr, 0) &&
        !transitions(f, r, spec, g_effect_workspace.package))
        return false;
    if (package) VirtualFree(package, 0, MEM_RELEASE);
    return g_failures == 0;
}
// MAICORD_SHOWCASE_FRIENDS: only the Friends page (Online, its search and the empty Active now column, as Home
// shows it), in Dark, Light, AMOLED and the Aurora gradient (showcase-friends-<theme>.bmp), and with
// MAICORD_SHOWCASE_THEME (and _EFFECT) that theme at 12:00 and 03:00 on 3 October (showcase-friends-day.bmp, -night).
UiFriendsScene g_friends;
bool friend_row(void*, u32 index, UiFriendsRow* out) noexcept {
    constexpr u32 kFriends[]{1, 2, 3, 5, 6}; // Ada, Milo, Juniper, Priya, Sam
    if (index >= sizeof(kFriends) / sizeof(kFriends[0])) return false;
    const Person& p = kPeople[kFriends[index]];
    *out = {p.id,
            text(p.name),
            text(p.username),
            p.activity ? text(p.activity) : Utf8View{},
            p.status == GuildMemberStatus::idle  ? UiPresence::idle
            : p.status == GuildMemberStatus::dnd ? UiPresence::busy
                                                 : UiPresence::online,
            UiFriendsKind::friend_user,
            false};
    return true;
}
bool project_friends(Fixture& f, D3D11Renderer& r) noexcept {
    static const UiFriendsSource source{nullptr, 5, 1, friend_row};
    static const UiFriendsContent content{{{}, 0, 0, true, false, false}, 5, 1};
    static const UiFriendsActiveNow active{nullptr, 0, 1, false};
    const float width = r.width * 96.f / r.dpi, height = r.height * 96.f / r.dpi;
    if (!chat_state_store_select_home(&f.state).ok()) return check(false, "friends_home_failed");
    f.state.selected_channel_id = 0;
    if (!navigation_view_rebuild(&f.view, f.state).ok() ||
        !ui_scene_layout_with_metrics(&f.shell, UiShellView::friends,
                                      ui_friends_shell_layout_metrics(ui_theme_metrics(f.theme.styles)), width,
                                      height))
        return check(false, "friends_layout_failed");
    const UiLayoutNode* rail = node(f.shell, UiSemantic::guild_navigation);
    const UiLayoutNode* channels = node(f.shell, UiSemantic::channel_navigation);
    if (!check(rail && channels && guild_rail_scene_update(&f.rail, &f.view, rail->rectangle, 0).ok() &&
                   shell_navigation_scene_update(&f.navigation, &f.view, channels->rectangle, 0).ok() &&
                   ui_friends_scene_update(&g_friends, &source, UiFriendsTab::online, UiFriendsPhase::ready, {},
                                           ui_scene_content_rectangle(f.shell, UiSemantic::message_view), &content,
                                           nullptr, &active),
               "friends_update_failed"))
        return false;
    r.search_scene = nullptr;
    renderer_bind_friends_scene(&r, &g_friends);
    if (!renderer_bind_ui_scene(&r, &f.shell) || !renderer_bind_guild_rail_scene(&r, &f.rail) ||
        !renderer_bind_shell_navigation_scene(&r, &f.navigation))
        return check(false, "friends_bind_failed");
    renderer_bind_navigation_view(&r, &f.state, &f.users, &f.view);
    r.retained_presentation.valid = false;
    content_text_retention_invalidate(&r.content_text_retention);
    return true;
}
bool friends_pages(Fixture& f, D3D11Renderer& r) noexcept {
    if (!size_window(f, r, 96)) return false;
    struct Look {
        ClientTheme theme;
        const wchar_t* name;
    };
    constexpr Look kLooks[]{{ClientTheme::dark, L"showcase-friends-dark.bmp"},
                            {ClientTheme::light, L"showcase-friends-light.bmp"},
                            {ClientTheme::amoled, L"showcase-friends-amoled.bmp"},
                            {ClientTheme::aurora, L"showcase-friends-aurora.bmp"}};
    for (const Look& look : kLooks) {
        f.theme = client_theme_projection(preferences(look.theme, BackgroundEffect::none));
        if (project_friends(f, r)) shot(f, r, look.name);
    }
    bool taken = false;
    BackgroundEffectSpec spec{};
    u8* package = nullptr;
    if (load_day(&taken, &spec, &package) && taken) {
        float phase = 6.f;
        if (day_moment(f, r, spec, package != nullptr, 10, 12, project_friends, &phase))
            shot(f, r, L"showcase-friends-day.bmp", phase);
        if (day_moment(f, r, spec, package != nullptr, 10, 3, project_friends, &phase))
            shot(f, r, L"showcase-friends-night.bmp", phase);
        renderer_clear_effect(&r);
    }
    if (package) VirtualFree(package, 0, MEM_RELEASE);
    renderer_bind_friends_scene(&r, nullptr);
    ui_friends_scene_release(&g_friends);
    log_u64(g_failures ? LogLevel::error : LogLevel::info, "showcase", "failures", g_failures);
    return g_failures == 0;
}
bool setup(Fixture& f, D3D11Renderer& r, MessageTextPresentation& presentation) noexcept {
    f.theme = kDefaultTheme;
    // The header times follow the user's locale: the shots use the 12-hour cycle on every computer.
    timestamp_set_hour_cycle(HourCycle::h12);
    // Atlases that hold every image at both scales; nothing is uploaded yet. The primary one has the client's
    // extent: a 1024-pixel square left no room for the second activity's art beside what the hero frames pin.
    renderer_unbind_media_atlas(&r);
    bool ok = media_atlas_initialize(&f.atlas, kMediaAtlasExtent, kMediaAtlasExtent, 1, {f.atlas_entries, 64},
                                     {f.atlas_buckets, 128}, {f.atlas_allocations, 64}, {f.atlas_rows, 32}) &&
              media_atlas_initialize(&f.preview_atlas, 4096, 4096, 1, {f.preview_entries, 64},
                                     {f.preview_buckets, 128}, {f.preview_allocations, 64},
                                     {f.preview_rows, 32}) &&
              renderer_bind_media_atlas(&r, &f.atlas) &&
              renderer_bind_preview_media_atlas(&r, &f.preview_atlas);
    if (!check(ok, "atlas_failed") || !size_window(f, r, 96) || !build_state(f) || !build_people(f, r) ||
        !build_messages(f))
        return false;
    ok = navigation_view_initialize(&f.view, {f.guild_rows, kGuilds}, {f.channel_rows, kChannels},
                                    {f.channel_scratch, kChannels}, {f.channel_visibility, kChannels},
                                    {f.channel_keys, kChannels}) &&
         ui_scene_initialize_bootstrap(&f.shell) &&
         guild_rail_scene_initialize(&f.rail, {f.rail_rows, kGuilds}, {f.rail_widgets, kGuilds + 2},
                                     {f.rail_nodes, kGuilds + 2}) &&
         shell_navigation_scene_initialize(&f.navigation, {f.navigation_rows, kChannels},
                                           {f.navigation_widgets, kChannels * 4 + 2},
                                           {f.navigation_nodes, kChannels * 4 + 2}) &&
         message_composer_initialize(&f.composer, {f.composer_text, sizeof(f.composer_text)}) &&
         message_composer_scene_initialize_owned(&f.composer_scene) &&
         member_list_scene_initialize(&f.member_scene, {f.member_scene_rows, 48}, {f.member_widgets, 193},
                                      {f.member_nodes, 193}) &&
         popup_scene_initialize_owned(&f.popup, 32, {f.popup_widgets, 70}, {f.popup_nodes, 70});
    if (!check(ok, "scene_initialize_failed")) return false;
    f.member_scene.media_cache = test_member_media_cache();
    message_composer_reset(&f.composer, g_channel, false);
    f.search_content.edit = {{}, 0, 0, true, false, false};
    f.search_content.heading = f.search_content.placeholder =
        g_gallery ? utf8_literal("Search Pixel Garden") : utf8_literal("Search MaiCord Lab");
    f.search_content.revision = 1;
    build_folders(f);
    // The rows that lead MaiCord Lab's list: the Server Hub and Channels & Roles, as the hub and community modules
    // set them for a community server with a published hub.
    f.view.hub_row = f.view.channels_roles_row = !g_gallery;
    ++f.view.events_revision;
    // The application always binds its voice view: the account panel shows the microphone and deafen buttons, and
    // the connection card stays hidden while no call is up.
    static constexpr UiVoicePanelView kNoCall{};
    f.view.voice_panel = &kNoCall;
    f.gif_source = {nullptr, 0x72, 1, kGifTiles, 1, {}, gif_resolve};
    auto& gifs = f.gif_content;
    gifs.account_scope = f.gif_source.account_scope;
    gifs.query_generation = f.gif_source.query_generation;
    gifs.revision = 1;
    gifs.kind = UiMediaPickerKind::gif;
    gifs.available_tabs = ui_media_picker_tab_bit(UiMediaPickerKind::gif);
    gifs.variant = UiMediaPickerVariant::inline_results;
    gifs.heading = utf8_literal("Gif content matching party");
    gifs.heading_plain = 21;
    if (!upload_gif_tiles(r)) return false;
    // Juniper is typing when the stills are taken; the hero loop starts there.
    if (!check(typing_store_initialize(&f.typing, {f.typing_records, 8}) &&
                   typing_store_start(&f.typing, kChannel, 13, kNowSeconds * 1000).ok(),
               "typing_failed"))
        return false;
    f.composer.focused = false;
    f.member_scene.measure = r.message_measure_cache;
    // Borrow the fixture's command storage; the bound presentation starts empty.
    f.presentation = presentation;
    f.presentation.active = false;
    f.presentation.projection_signature = 0;
    f.presentation.command_count = f.presentation.measurement_count = 0;
    // Rebinding clears the renderer's measure cache; keep the fixture's.
    UiTextMeasureCache* measure = r.message_measure_cache;
    renderer_unbind_message_text_presentation(&r);
    const bool bound = message_text_presentation_bind_guild_members(&f.presentation, &f.members) &&
                       renderer_bind_message_text_presentation(&r, &f.presentation);
    r.message_measure_cache = measure;
    return check(bound, "presentation_bind_failed");
}

// The Server Hub and Channels & Roles (Browse Channels) as content pages of MaiCord Lab.
void page_shots(Fixture& f, D3D11Renderer& r, const wchar_t* hub, const wchar_t* channels) noexcept {
    if (show_page(f, r, showcase_hub_page(world(f, r)), true)) shot(f, r, hub);
    close_page(f, r);
    // Its times go back before the next layout (close_page).
    if (show_page(f, r, showcase_channels_page(world(f, r)), false)) shot(f, r, channels);
    browse_clock(f, false);
    close_page(f, r);
}
// MAICORD_SHOWCASE_README: the README's stills, the window at 1600x900 DIPs and 2x (readme-*.bmp): the channel in
// Dark and Light, the profile popout, the Server Hub, Channels & Roles, and Settings on Appearance, Themes, Effects
// and Plugins in the Aurora theme. With MAICORD_SHOWCASE_GALLERY only Pixel Garden's #gallery (readme-servers.bmp).
bool readme_shots(Fixture& f, D3D11Renderer& r) noexcept {
    g_width = 1600;
    g_height = 900;
    if (!size_window(f, r, 192)) return false;
    if (g_gallery) {
        if (set_theme(f, r, ClientTheme::dark)) shot(f, r, L"readme-servers.bmp");
        return g_failures == 0;
    }
    if (set_theme(f, r, ClientTheme::dark)) {
        shot(f, r, L"readme-chat.bmp");
        if (open_profile(f, r, false)) shot(f, r, L"readme-profile.bmp");
        r.profile_scene = nullptr;
        page_shots(f, r, L"readme-hub.bmp", L"readme-channels.bmp");
    }
    if (set_theme(f, r, ClientTheme::light)) shot(f, r, L"readme-chat-light.bmp");
    if (set_theme(f, r, ClientTheme::aurora)) {
        if (open_settings(f, r)) shot(f, r, L"readme-themes.bmp");
        if (open_store(f, r, CatalogKind::theme)) shot(f, r, L"readme-themes-store.bmp");
        if (open_store(f, r, CatalogKind::effect)) shot(f, r, L"readme-effects.bmp");
        if (open_store(f, r, CatalogKind::plugin)) shot(f, r, L"readme-plugins.bmp");
        close_settings(r);
    }
    log_u64(g_failures ? LogLevel::error : LogLevel::info, "showcase", "failures", g_failures);
    return g_failures == 0;
}

// MAICORD_SHOWCASE_CHECKPOINT: three shared Checkpoint cards at the end of #general, decoded from checkpoint_data in
// the shape of real cards with invented values: the 2025 card (a custom emoji, a game without an icon), the 2026 card
// (a server, a game, a Unicode emoji) and a 2026 card shared as "Character", which has no stats. Dark and Light at 1x
// and 2x (checkpoint-*.bmp). Their pictures are painted here.
bool post_checkpoint(Fixture& f, D3D11Renderer& r, u64 id, u64 author, Utf8View json) noexcept {
    static u32 structurals[1024];
    static char text[4096];
    static GatewayMessageComponent components[16];
    GatewayMessageEvent m{};
    u32 used = 0;
    const GatewayMessageRichScratch scratch{{}, {}, {}, {}, {}, {components, 16}};
    if (!check(gateway_decode_message_rich_fields({json, 0, JsonValueKind::object}, {structurals, 1024}, 32,
                                                  {text, sizeof(text)}, &used, scratch, &m)
                   .ok(),
               "checkpoint_decode_failed"))
        return false;
    m.id = id;
    m.channel_id = kChannel;
    m.author_id = author;
    m.timestamp_ms = snowflake_timestamp_ms(id);
    m.fields |= gateway_message_field_id | gateway_message_field_channel_id | gateway_message_field_author_id |
                gateway_message_field_content | gateway_message_field_timestamp;
    if (!check(message_timeline_apply_created(&f.timeline, m).ok(), "checkpoint_create_failed")) return false;
    // The server's icon is its own; the game's and the emoji's are painted.
    const MessageRichRecord* rich = message_rich_store_find(f.rich, id);
    bool ok = check(rich != nullptr, "checkpoint_rich_missing");
    for (u32 i = 0; ok && i < rich->component_count; ++i) {
        const MessageRichComponent& stat = rich->components[i];
        char url[192];
        const u32 bytes = message_checkpoint_icon_url(f.rich, stat, {url, sizeof(url)});
        const MediaAssetKey key =
            message_component_media_key(hash64_words(kHash64Seed, url, bytes), MediaAttachmentFormat::png);
        u32 guild = 0;
        while (guild < kGuildSeedCount && kGuildSeeds[guild].id != stat.emoji_id) ++guild;
        if (bytes && stat.style == gateway_checkpoint_top_guild && guild < kGuildSeedCount) {
            ok = upload_png(r, key, g_storage->icons[guild], kIcon, kIcon);
        } else if (bytes) {
            paint_game_cover(g_storage->photo, kIcon, kIcon, 1);
            ok = upload_png(r, key, g_storage->photo, kIcon, kIcon);
        } else if (stat.type == gateway_component_checkpoint_stat && stat.style == gateway_checkpoint_top_emoji &&
                   stat.emoji_id) {
            paint_avatar(g_storage->photo, 64, 0xf6c177, 0xeb6fa1, 2);
            ok = upload_rgba(r, media_asset_custom_emoji(stat.emoji_id, false), g_storage->photo, 64, 64);
        }
    }
    return check(ok, "checkpoint_pictures_failed");
}

bool checkpoint_shots(Fixture& f, D3D11Renderer& r) noexcept {
    char json[1024];
    TextWriter w{{json, sizeof(json)}};
    w.add(R"({"components":[{"type":20,"id":1,"checkpoint_data":{"version":1,)");
    w.add(R"("character":{"base":1,"shoes":2,"outfit":3,"face":4,"hat":5,"wearable":6,"aura":7},)");
    w.add(R"("stats":{"total_voice_minutes":5123.716666666667,"num_messages_sent":48213,"num_emojis_sent":1907,)");
    w.add(R"("total_days_played":17,"top_emoji":{"emoji_id":41,"emoji_name":"\ud83d\ude2d"},)");
    w.add(R"("top_guild":{"guild_id":"200","guild_name":"Pixel Garden","guild_icon":")");
    w.add(f.icon_hashes[1], 32);
    w.add(R"("},"top_guild_num_days_interacted":212,"top_game":{"application_id":"720000000000000002",)");
    w.add(R"("application_name":"Star Courier","application_image_id":"5c0de0f1e2d3c4b5a69788796a5b4c3d"},)");
    w.add(R"("power_level":91234.5678,"power_level_percentile":97.25},"card_color_palette":2}}]})");
    if (!check(w.ok, "checkpoint_json_failed") || !post_checkpoint(f, r, snowflake(3), 12, {json, w.used}))
        return false;
    w.used = 0;
    w.add(R"({"components":[{"type":20,"id":1,"checkpoint_data":{"version":1,)");
    w.add(R"("character":{"base":3,"shoes":9,"outfit":12,"face":5,"hat":11,"wearable":4,"aura":8},)");
    w.add(R"("card_color_palette":4}}]})");
    if (!check(w.ok, "checkpoint_json_failed") || !post_checkpoint(f, r, snowflake(4), 14, {json, w.used}))
        return false;
    w.used = 0;
    w.add(R"({"components":[{"type":20,"id":1,"checkpoint_data":{"version":0,"card_id":5,)");
    w.add(R"("num_messages_sent":53146,"total_voice_minutes":6.3231166666666665e3,"num_emojis_sent":13096,)");
    w.add(R"("top_emoji":{"emoji_id":"900000000000000123","emoji_name":"blob_wave"},)");
    w.add(R"("top_guild":{"guild_id":"201","guild_name":"Night Owls","guild_icon":")");
    w.add(f.icon_hashes[2], 32);
    w.add(R"("},"top_game":{"application_id":"720000000000000004","application_name":"Lantern Valley",)");
    w.add(R"("application_image_id":null},"power_level":83732.3,"power_level_percentile":96.71}}]})");
    if (!check(w.ok, "checkpoint_json_failed") || !post_checkpoint(f, r, snowflake(1), 14, {json, w.used}))
        return false;
    constexpr u32 kDpis[]{96, 192};
    for (u32 dpi : kDpis) {
        const bool two = dpi == 192;
        if (!size_window(f, r, dpi)) return false;
        if (set_theme(f, r, ClientTheme::dark))
            shot(f, r, two ? L"checkpoint-dark@2x.bmp" : L"checkpoint-dark@1x.bmp");
        if (set_theme(f, r, ClientTheme::light))
            shot(f, r, two ? L"checkpoint-light@2x.bmp" : L"checkpoint-light@1x.bmp");
    }
    log_u64(g_failures ? LogLevel::error : LogLevel::info, "showcase", "failures", g_failures);
    return g_failures == 0;
}

} // namespace

bool showcase_ui_probe(D3D11Renderer& r, MessageTextPresentation& presentation) noexcept {
    void* pages = pages_allocate(sizeof(Storage));
    if (!check(pages != nullptr, "storage_failed")) return false;
    // Value-initialized: the fixture's member defaults are not all zero.
    g_storage = ::new (pages) Storage{};
    Fixture& f = g_storage->fixture;
    if (GetEnvironmentVariableW(L"MAICORD_SHOWCASE_GALLERY", nullptr, 0)) {
        g_gallery = true;
        g_guild = kGalleryGuild;
        g_channel = kGalleryChannel;
        g_list = kGalleryList;
    }
    if (!r.message_text || !r.message_measure_cache || !setup(f, r, presentation)) return false;
    if (GetEnvironmentVariableW(L"MAICORD_SHOWCASE_README", nullptr, 0)) return readme_shots(f, r);
    if (GetEnvironmentVariableW(L"MAICORD_SHOWCASE_CHECKPOINT", nullptr, 0)) return checkpoint_shots(f, r);
    if (GetEnvironmentVariableW(L"MAICORD_SHOWCASE_FRIENDS", nullptr, 0)) return friends_pages(f, r);
    bool day_only = false;
    if (!theme_day(f, r, &day_only) || day_only) return g_failures == 0;
    constexpr u32 kDpis[]{96, 192};
    for (u32 dpi : kDpis) {
        const bool two = dpi == 192;
        if (!size_window(f, r, dpi)) return false;
        // The hero in each theme; Aurora with its stars and comets.
        if (set_theme(f, r, ClientTheme::dark))
            shot(f, r, two ? L"showcase-hero-dark@2x.bmp" : L"showcase-hero-dark@1x.bmp");
        if (set_theme(f, r, ClientTheme::light))
            shot(f, r, two ? L"showcase-hero-light@2x.bmp" : L"showcase-hero-light@1x.bmp");
        if (set_theme(f, r, ClientTheme::aurora, BackgroundEffect::stars_and_comets))
            shot(f, r, two ? L"showcase-hero-aurora@2x.bmp" : L"showcase-hero-aurora@1x.bmp");
        if (set_theme(f, r, ClientTheme::dark)) {
            g_reply_timestamps = true;
            if (project(f, r)) shot(f, r, two ? L"showcase-extras@2x.bmp" : L"showcase-extras@1x.bmp");
            g_reply_timestamps = false;
            project(f, r);
            if (open_profile(f, r, false))
                shot(f, r, two ? L"showcase-profile-popout@2x.bmp" : L"showcase-profile-popout@1x.bmp");
            if (open_profile(f, r, true))
                shot(f, r, two ? L"showcase-profile-full@2x.bmp" : L"showcase-profile-full@1x.bmp");
            r.profile_scene = nullptr;
            if (open_settings(f, r))
                shot(f, r,
                     two ? L"showcase-settings-appearance@2x.bmp" : L"showcase-settings-appearance@1x.bmp");
            renderer_bind_settings_scene(&r, nullptr);
            page_shots(f, r, two ? L"showcase-hub@2x.bmp" : L"showcase-hub@1x.bmp",
                       two ? L"showcase-channels@2x.bmp" : L"showcase-channels@1x.bmp");
            message_composer_insert_utf8(&f.composer, utf8_literal("/"));
            if (project(f, r) && open_commands(f, r))
                shot(f, r, two ? L"showcase-commands@2x.bmp" : L"showcase-commands@1x.bmp");
            close_commands(f);
        }
        if (two) continue;
        // One frame per theme for the theme-switch loop.
        const ClientTheme themes[]{ClientTheme::dark, ClientTheme::light, ClientTheme::aurora,
                                   ClientTheme::sunset, ClientTheme::ocean};
        for (u32 i = 0; i < 5; ++i)
            if (set_theme(f, r, themes[i],
                          i >= 2 ? BackgroundEffect::stars_and_comets : BackgroundEffect::none))
                shot(f, r, frame_name(L"themes", i));
    }
    // Last, since it changes the conversation: the animated hero at 1x under
    // Aurora with its stars and comets, then where it ends, with the bot's
    // answer on screen.
    if (size_window(f, r, 96) && set_theme(f, r, ClientTheme::aurora, BackgroundEffect::stars_and_comets))
        hero_loop(f, r, false, 6.f);
    for (u32 dpi : kDpis)
        if (size_window(f, r, dpi) && set_theme(f, r, ClientTheme::sunset, BackgroundEffect::stars_and_comets))
            shot(f, r, dpi == 192 ? L"showcase-bot@2x.bmp" : L"showcase-bot@1x.bmp");
    r.media_picker_scene = nullptr;
    ui_media_picker_scene_release(&f.gifs);
    log_u64(g_failures ? LogLevel::error : LogLevel::info, "showcase", "failures", g_failures);
    return g_failures == 0;
}

} // namespace maicord
