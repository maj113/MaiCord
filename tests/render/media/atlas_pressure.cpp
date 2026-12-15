// A user reported profile cards whose effect layers never showed: the visible pictures of the session filled the
// identity surface. Every visible picture must keep its place while the layers land (no eviction, move or reset).
#include "maicord/render/media/atlas.hpp"
#include "maicord/media/core/asset.hpp"

namespace maicord {
namespace {

MediaAssetKey profile_image_key(u64 id) noexcept {
    auto key = media_asset_embed(id, 1, 0, MediaEmbedResource::image, MediaAttachmentFormat::png, false,
                                 MediaResolutionTier::px512);
    key.kind = MediaAssetKind::profile_image;
    return key;
}

MediaAssetKey avatar_key(u64 id) noexcept { return media_asset_user_avatar(id, id + 1, false); }

// The client's identity surface: 2048 x 8 pages of 1024 rows with the profile pools.
constexpr u32 kSessionEntries = 256;
constexpr u32 kSessionRows = 128;

struct SessionAtlas {
    MediaAtlasEntry entries[kSessionEntries];
    u32 buckets[kSessionEntries * 2];
    GlyphAtlasEntry allocations[kSessionEntries];
    GlyphAtlasRow rows[kSessionRows];
    MediaAtlas atlas;
    u64 serial;
    bool ready() noexcept {
        serial = 0;
        return media_atlas_initialize(&atlas, kMediaAtlasExtent, kMediaAtlasPageRows, 1, {entries, kSessionEntries},
                                      {buckets, kSessionEntries * 2}, {allocations, kSessionEntries},
                                      {rows, kSessionRows}) &&
               media_atlas_configure_surface(&atlas, MediaAtlasSurface::identity);
    }
};

struct Resident {
    MediaAssetKey key;
    MediaAtlasResult placed;
};

// Pinned this frame, as a drawn frame pins what it shows.
void show(MediaAtlas* atlas, const Resident* residents, u32 count) noexcept {
    media_atlas_begin_visibility(atlas);
    for (u32 i = 0; i < count; ++i) media_atlas_find(atlas, residents[i].key);
}

// Every resident still holds its handle at the place its pixels were uploaded to.
bool untouched(const MediaAtlas& atlas, const Resident* residents, u32 count) noexcept {
    for (u32 i = 0; i < count; ++i) {
        MediaAtlasResult now{};
        if (!media_atlas_validate(atlas, residents[i].placed.handle, &now) || now.x != residents[i].placed.x ||
            now.y != residents[i].placed.y)
            return false;
    }
    return true;
}

// The reporter's session: 59 pinned pictures (native 288 px decorations, avatars, nameplates, emoji and the
// card's 600x211 banner) refused the 450x880 effect layers (fixed in v0.7). They land, and nothing visible moves.
void test_reported_working_set(void (*check)(bool, const char*) noexcept) noexcept {
    static SessionAtlas session;
    static Resident pinned[59];
    bool ok = session.ready();
    u32 count = 0;
    const auto place = [&](MediaAssetKey key, u16 width, u16 height) noexcept {
        pinned[count] = {key, media_atlas_allocate(&session.atlas, key, width, height)};
        ok = ok && pinned[count++].placed.ok();
    };
    for (u32 i = 0; i < 16; ++i) place(profile_image_key(++session.serial), 288, 288);
    for (u32 i = 0; i < 16; ++i) place(avatar_key(2'000 + i), 64, 64);
    for (u32 i = 0; i < 12; ++i) place(profile_image_key(++session.serial), 448, 84);
    for (u32 i = 0; i < 14; ++i) place(media_asset_custom_emoji(3'000 + i, false), 48, 48);
    place(profile_image_key(++session.serial), 600, 211);
    show(&session.atlas, pinned, count);
    MediaAtlasResult layers[4]{};
    bool placed = true;
    u32 evicted = 0;
    for (u32 i = 0; i < 4; ++i) {
        layers[i] = media_atlas_allocate(&session.atlas, profile_image_key(++session.serial), 450, 880);
        placed = placed && layers[i].ok();
        evicted += layers[i].evicted_entries;
    }
    check(ok && count == 59 && placed && evicted == 0 && untouched(session.atlas, pinned, count) &&
              session.atlas.allocations.full_resets == 0,
          "atlas_reported_working_set_takes_the_effect_layers_without_evicting");
}

} // namespace

void test_atlas_pressure(void (*check)(bool, const char*) noexcept) noexcept { test_reported_working_set(check); }
}
