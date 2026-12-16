#include "maicord/app/settings/client_preferences.hpp"
#include "maicord/core/byte_order.hpp"
#include "maicord/core/hash.hpp"
#include "maicord/core/win32_kernel.hpp"

namespace maicord {
namespace {
bool fixture_write(const wchar_t* path, const u8* bytes, u32 count) noexcept {
    // Atomic persistence commits its hidden temporary sibling to this path.
    // CREATE_ALWAYS must repeat FILE_ATTRIBUTE_HIDDEN for that existing file,
    // otherwise Windows denies the fixture rewrite before load is exercised.
    HANDLE file = CreateFileW(path, GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS,
                              FILE_ATTRIBUTE_HIDDEN | FILE_ATTRIBUTE_TEMPORARY, nullptr);
    if (file == INVALID_HANDLE_VALUE) return false;
    DWORD written = 0;
    const bool ok = WriteFile(file, bytes, count, &written, nullptr) && written == count;
    CloseHandle(file);
    return ok;
}
} // namespace

void test_client_preferences(void (*check)(bool, const char*) noexcept) noexcept {
    const auto defaults = client_preferences_defaults();
    ClientPreferences decoded = defaults;
    constexpr u32 kBytes = kClientPreferencesRecordBytes, kSum = kBytes - 8;
    u8 record[kBytes + 1]{};
    // Records older than the current version are not migrated: they are reported as
    // `version`, which startup treats like a missing file.
    auto stale = [&](u32 version) noexcept {
        if (!client_preferences_encode(defaults, {record, kBytes}).ok()) return false;
        byte_store_le32(record + 8, version);
        byte_store_le64(record + kSum, hash64_bytes(kHash64Seed, record, kSum));
        return true;
    };
    const auto round = [&](const ClientPreferences& value) noexcept {
        return client_preferences_encode(value, {record, kBytes}).ok() &&
               client_preferences_decode({record, kBytes}, &decoded).ok() && client_preferences_equal(value, decoded);
    };
    bool round_trip = true;
    constexpr u32 volumes[]{0, 1, 2, 3, 4, 5, 6, 7, 8, 100, 199, 200};
    for (u32 theme = 0; theme < 8; ++theme)
        for (const u32 volume : volumes) {
            auto value = defaults;
            value.theme = static_cast<ClientTheme>(theme);
            value.output_volume = static_cast<u8>(volume);
            value.selected_message_sounds_enabled = (volume & 1) != 0;
            value.speak_messages = static_cast<u8>(volume % 3);
            value.test_mode_application = volume * 0x0123456789ull;
            value.gradient = {{0xff0000, 0x00ff00, 0x0000ff, 0x102030, 0xffffff},
                              static_cast<u16>(volume % 361),
                              5,
                              static_cast<u8>(volume % 101),
                              static_cast<BackgroundEffect>(volume % kBackgroundEffectCount),
                              static_cast<u8>(volume % 101),
                              25,
                              35};
            for (u32 i = 0; i < kBackgroundEffectProfileCount; ++i)
                value.effect_profiles[i] = {static_cast<u8>((volume + i * 7) % 101),
                                            static_cast<u8>((volume + i * 11) % 101),
                                            static_cast<u8>((volume + i * 13) % 101)};
            round_trip = round_trip && round(value);
        }
    check(round_trip,
          "preferences: all eight themes, exact volumes, five gradient stops and effects round trip");
    auto solid = defaults;
    solid.theme = ClientTheme::custom_gradient;
    solid.gradient = {{0x00e0ff, 0, 0, 0, 0}, 271, 1, 100, BackgroundEffect::comets, 20, 22, 30};
    auto sentinel = defaults;
    sentinel.theme = ClientTheme::custom_gradient;
    sentinel.gradient = {{0x112233, 0xfedcba, 0, 0, 0},      360, 2,  100,
                         BackgroundEffect::stars_and_comets, 100, 25, 35};
    check(round(solid) && round(sentinel),
          "preferences: a single color with independent effect settings, angle 360 and maximum intensity/speed round trip");
    auto both = solid;
    both.gradient.effect = BackgroundEffect::stars_and_comets;
    both.effect_profiles[2] = {0, 100, 37};
    check(round(both) && record[44] == 3 && record[54] == 0 && record[55] == 100 && record[56] == 37 && record[57] == 1 &&
              record[65] == 0,
          "preferences: exact third profile and Stars and comets mode share the record");
    // The last built-in theme survives a custom theme's base (byte 57 = theme + 1); zero there is malformed.
    auto remembered = defaults;
    remembered.theme = ClientTheme::dark;
    remembered.builtin_theme = ClientTheme::sunset;
    bool builtin_kept = client_preferences_encode(remembered, {record, kBytes}).ok() && record[57] == 4 &&
                        client_preferences_decode({record, kBytes}, &decoded).ok() &&
                        decoded.builtin_theme == ClientTheme::sunset && decoded.theme == ClientTheme::dark;
    remembered.theme = ClientTheme::ocean;
    builtin_kept = builtin_kept && client_preferences_encode(remembered, {record, kBytes}).ok();
    record[57] = 0;
    byte_store_le64(record + kSum, hash64_bytes(kHash64Seed, record, kSum));
    builtin_kept = builtin_kept && client_preferences_decode({record, kBytes}, &decoded).error ==
                                       ClientPreferencesError::format &&
                   decoded.builtin_theme == ClientTheme::sunset;
    check(builtin_kept, "preferences: the last built-in theme round trips and a zero byte 57 is rejected");
    // A saved effect that no longer exists restores None with its default tuning; the
    // rest of the record (theme, palette, other profiles) is kept.
    bool removed_effects = true;
    for (u32 stored = 4; stored < 8; ++stored) {
        removed_effects = removed_effects && client_preferences_encode(both, {record, kBytes}).ok();
        record[44] = static_cast<u8>(stored);
        record[45] = 77;
        record[46] = 66;
        record[47] = 55;
        record[63] = 0x40 + 63;
        record[64] = 0x40 + 64;
        byte_store_le64(record + kSum, hash64_bytes(kHash64Seed, record, kSum));
        const auto none_settings = background_effect_settings_defaults(BackgroundEffect::none);
        removed_effects =
            removed_effects && client_preferences_decode({record, kBytes}, &decoded).ok() &&
            decoded.gradient.effect == BackgroundEffect::none &&
            decoded.gradient.speed == none_settings.speed &&
            decoded.gradient.strength == none_settings.strength &&
            decoded.gradient.density == none_settings.density && decoded.theme == both.theme &&
            decoded.gradient.colors[0] == both.gradient.colors[0] &&
            decoded.effect_profiles[2].density == 37 && background_theme_valid(decoded.gradient);
    }
    check(removed_effects, "preferences: a saved removed effect falls back to None with default tuning "
                           "instead of rejecting the record");
    decoded = sentinel;
    auto reset = [&]() noexcept { return client_preferences_encode(defaults, {record, kBytes}).ok(); };
    auto checksum = [&]() noexcept { byte_store_le64(record + kSum, hash64_bytes(kHash64Seed, record, kSum)); };
    auto reject = [&](ClientPreferencesError error, u32 bytes = kBytes) noexcept {
        return client_preferences_decode({record, bytes}, &decoded).error == error &&
               client_preferences_equal(decoded, sentinel);
    };
    auto refuses_byte = [&](u32 offset, u8 value) noexcept {
        reset();
        record[offset] = value;
        checksum();
        return reject(ClientPreferencesError::format);
    };
    check(reset() && record[8] == 10 && record[12] == kBytes && record[17] == 30 && record[18] == 100 &&
              byte_load_le32(record + 20) == 0x6935b8 && byte_load_le16(record + 40) == 120 &&
              record[42] == 3 && record[43] == 40,
          "preferences: portable fields use a trailing checksum without struct serialization");
    auto developer = defaults;
    developer.developer_mode = true;
    check(round(developer) && record[17] == (30 | 64), "preferences: v8 developer mode roundtrips as flag 64");
    decoded = sentinel;
    bool old_versions = true;
    for (u32 version = 1; version < kClientPreferencesVersion; ++version)
        old_versions = old_versions && stale(version) && reject(ClientPreferencesError::version);
    // Older layouts were shorter; the header alone identifies them as stale.
    old_versions = old_versions && stale(4) && reject(ClientPreferencesError::version, 32) &&
                   stale(5) && reject(ClientPreferencesError::version, 64);
    check(old_versions, "preferences: every older version is rejected without migration");
    const auto tampered = [&](u32 offset, u8 mask, ClientPreferencesError error) noexcept {
        reset();
        record[offset] ^= mask;
        return reject(error);
    };
    check(tampered(0, 1, ClientPreferencesError::format) && tampered(8, 1, ClientPreferencesError::version) &&
              tampered(12, kBytes ^ 32, ClientPreferencesError::format) &&
              tampered(kSum, 1, ClientPreferencesError::checksum) && tampered(17, 1, ClientPreferencesError::checksum),
          "preferences: a damaged magic, future version, wrong header length, checksum or value is refused intact");
    auto attention = defaults;
    attention.taskbar_flash = false;
    attention.unread_badge = false;
    attention.message_group_spacing = 5;
    check(round(attention) && record[66] == 3 && record[67] == 5,
          "preferences: v9 taskbar flash, unread badge and group spacing roundtrip at bytes 66/67");
    decoded = sentinel;
    check(refuses_byte(67, kClientPreferencesGroupSpacingCount) && refuses_byte(66, 128),
          "preferences: v9 unknown attention flags and spacing codes are rejected");
    auto desktop = defaults;
    desktop.minimize_to_tray = false;
    desktop.start_minimized = true;
    desktop.spellcheck = false;
    check(round(desktop) && record[66] == 28, "preferences: tray, start minimized and spellcheck bits roundtrip at byte 66");
    auto games = defaults;
    games.game_detection = true;
    check(round(games) && record[66] == 32, "preferences: opt-in game detection bit roundtrips at byte 66");
    auto panel = defaults;
    panel.dm_profile_visible = false;
    check(round(panel) && record[66] == 64, "preferences: the DM profile panel's hidden bit roundtrips at byte 66");
    auto extras = defaults;
    bool extras_roundtrip = reset() && record[65] == 0;
    constexpr u8 extra_bits[]{1, 2, 4, 8, 16, 32};
    for (u32 bit = 0; bit < 6; ++bit) {
        extras = defaults;
        (bit == 0   ? extras.role_colors_everywhere
         : bit == 1 ? extras.reply_timestamps
         : bit == 2 ? extras.folders_close_others
         : bit == 3 ? extras.folders_close_on_home
         : bit == 4 ? extras.folders_follow_selection
                    : extras.show_hidden_channels) = bit != 0;
        extras_roundtrip = extras_roundtrip && round(extras) && record[65] == extra_bits[bit];
    }
    check(extras_roundtrip, "preferences: the built-in extras roundtrip bit by bit at byte 65, zero bits keep defaults");
    decoded = sentinel;
    check(refuses_byte(65, 64), "preferences: unknown byte 65 bits cannot publish");
    auto picker = defaults;
    picker.expression_picker_width = 750;
    check(reset() && byte_load_le16(record + 58) == 0 && round(picker) && byte_load_le16(record + 58) == 750,
          "preferences: expression drawer width uses reserved bytes without changing the record version or "
          "size");
    auto panes = defaults;
    panes.channel_pane_width = 312;
    panes.member_pane_width = kClientPreferencesPaneWidthMaximum;
    check(reset() && byte_load_le16(record + 68) == 0 && byte_load_le16(record + 70) == 0 && round(panes) &&
              byte_load_le16(record + 68) == 312 && byte_load_le16(record + 70) == kClientPreferencesPaneWidthMaximum,
          "preferences: v9 splitter pane widths roundtrip at bytes 68..71; zero keeps theme defaults");
    decoded = sentinel;
    bool pane_bounds = true;
    constexpr u16 invalid_widths[]{1, kClientPreferencesPaneWidthMinimum - 1, kClientPreferencesPaneWidthMaximum + 1,
                                   0xFFFF};
    for (u32 offset = 68; offset < 72; offset += 2)
        for (const u16 width : invalid_widths) {
            reset();
            record[offset] = static_cast<u8>(width);
            record[offset + 1] = static_cast<u8>(width >> 8);
            checksum();
            pane_bounds = pane_bounds && reject(ClientPreferencesError::format);
        }
    check(pane_bounds, "preferences: checksum-valid out-of-range pane widths are rejected on decode");
    auto zoom = defaults;
    zoom.image_zoom = false;
    zoom.image_zoom_square = true;
    zoom.image_zoom_factor = 9;
    zoom.image_zoom_size = 55;
    check(reset() && record[60] == 0 && record[61] == 4 && record[62] == 20 && round(zoom) && record[60] == 3 &&
              record[61] == 9 && record[62] == 55,
          "preferences: image zoom roundtrips at bytes 60..62 (off, square, half-unit zoom, size in tens)");
    check(reset() && (record[61] = 0, record[62] = 0, checksum(), true) &&
              client_preferences_decode({record, kBytes}, &decoded).ok() && decoded.image_zoom &&
              decoded.image_zoom_factor == 4 && decoded.image_zoom_size == 20,
          "preferences: a record from before image zoom (zero bytes) restores its defaults");
    decoded = sentinel;
    bool zoom_bounds = true;
    constexpr u8 invalid_zoom[][2]{{60, 4}, {60, 0x80}, {61, 1}, {61, 101}, {61, 255}, {62, 4}, {62, 101}, {62, 255}};
    for (const auto& entry : invalid_zoom) zoom_bounds = zoom_bounds && refuses_byte(entry[0], entry[1]);
    check(zoom_bounds, "preferences: checksum-valid out-of-range image zoom bytes are rejected on decode");
    bool profile_bounds = true;
    for (u32 offset = 46; offset <= 56; ++offset)
        profile_bounds = profile_bounds && refuses_byte(offset, 101);
    check(profile_bounds, "preferences: every active and retained effect setting rejects values above100");
    constexpr u32 offsets[]{16, 17, 18, 23, 40, 42, 43, 45};
    constexpr u8 values[]{8, 128, 201, 1, 255, 6, 101, 101};
    bool invalid = true;
    for (u32 i = 0; i < sizeof(offsets) / sizeof(offsets[0]); ++i) {
        reset();
        record[offsets[i]] = values[i];
        if (offsets[i] == 40) record[41] = 1;
        checksum();
        invalid = invalid && reject(ClientPreferencesError::format);
    }
    invalid = invalid && refuses_byte(32, 1);
    check(invalid,
          "preferences: unknown enums, flags, bounds, RGB high bits and unused stops cannot publish");
    reset();
    check(reject(ClientPreferencesError::size, 15) && reject(ClientPreferencesError::size, kBytes - 1) &&
              reject(ClientPreferencesError::size, kBytes + 1),
          "preferences: only the exact current length can be decoded");
    // Accessibility and Streamer Mode fields round trip at bytes 72..77; out-of-range values and unknown flag bits
    // cannot publish.
    auto access = defaults;
    access.chat_font_size = 20;
    access.desaturation = 65;
    access.zoom = 125;
    access.speech_rate = 40;
    access.reduced_motion_sync = false;
    access.desaturate_user_colors = access.underline_links = true;
    access.role_style = client_role_style_dot;
    // Display Name Styles off is bit 5 of byte 76 (on, the default, encodes as zero).
    access.display_name_styles = false;
    // Profile Decorations off is bit 6 (on, the default, encodes as zero, as in records written before it).
    access.profile_decorations = false;
    access.streamer_mode = access.streamer_auto = access.streamer_hide_window = true;
    access.streamer_disable_sounds = false;
    access.speak_messages = client_speak_messages_selected;
    access.test_mode_application = 0x1122334455667788ull;
    access.tabs_enabled = true;
    // A touch screen's double tap to react is on by default; off is bit 1 of byte 79. Data Saving Mode (off by
    // default) is bit 2, Video Uploads (Standard, 0, by default) bits 3 and 4, and Web Browser's External Browser (the
    // In-App Browser by default) bit 5.
    access.double_tap_react = false;
    access.data_saving = true;
    access.video_uploads = client_video_uploads_data_saver;
    access.external_browser = true;
    // The desktop's server list along the top (left by default) is bit 6.
    access.server_list_top = true;
    check(round(access) && record[72] == 20 && record[73] == 65 && record[74] == 125 && record[75] == 40 &&
              record[76] == (2 | 4 | 8 | 32 | 64) && record[77] == (1 | 2 | 4 | 8 | 32 | 64) && record[78] == 1 &&
              record[79] == (1 | 2 | 4 | 16 | 32 | 64) && byte_load_le64(record + 80) == 0x1122334455667788ull,
          "preferences: accessibility, Streamer Mode, speech, test mode, tabs, double tap, data saving, video upload, "
          "web browser and server list fields roundtrip at bytes 72..87");
    decoded = sentinel;
    bool access_bounds = true;
    constexpr u8 invalid_access[][2]{{72, 11}, {72, 25}, {73, 101}, {74, 49}, {74, 201}, {75, 41},
                                     {76, 3 << 3}, {76, 128}, {77, 128}, {78, 3}, {79, 3 << 3}, {79, 0x80}};
    for (const auto& entry : invalid_access)
        access_bounds = access_bounds && refuses_byte(entry[0], entry[1]);
    check(access_bounds, "preferences: out-of-range accessibility values are rejected on decode");
    reset();
    wchar_t directory[MAX_PATH]{}, path[MAX_PATH]{};
    const DWORD length = GetTempPathW(MAX_PATH, directory);
    const bool fixture = length && length < MAX_PATH && GetTempFileNameW(directory, L"MCP", 0, path);
    check(fixture, "preferences: external temporary fixture initialized");
    if (!fixture) return;
    struct Cleanup {
        const wchar_t* path;
        ~Cleanup() noexcept { DeleteFileW(path); }
    } cleanup{path};
    DeleteFileW(path);
    check(client_preferences_load_file(path, &decoded).error == ClientPreferencesError::missing &&
              client_preferences_equal(decoded, sentinel),
          "preferences: missing file retains current choices");
    const bool stale_written = stale(8) && fixture_write(path, record, 80);
    check(stale_written && client_preferences_load_file(path, &decoded).error == ClientPreferencesError::version &&
              client_preferences_equal(decoded, sentinel) && stale(4) && fixture_write(path, record, 32) &&
              client_preferences_load_file(path, &decoded).error == ClientPreferencesError::version &&
              client_preferences_equal(decoded, sentinel),
          "preferences: older files load as absent and retain current choices");
    check(client_preferences_save_file(path, sentinel).ok() &&
              client_preferences_load_file(path, &decoded).ok() &&
              client_preferences_equal(decoded, sentinel),
          "preferences: custom gradient persists through atomic file round trip");
    HANDLE file = CreateFileW(path, GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, 0, nullptr);
    check(file != INVALID_HANDLE_VALUE, "preferences: destination locked against atomic replacement");
    if (file != INVALID_HANDLE_VALUE) {
        check(client_preferences_save_file(path, defaults).error == ClientPreferencesError::commit,
              "preferences: replacement failure categorized");
        CloseHandle(file);
        check(client_preferences_load_file(path, &decoded).ok() &&
                  client_preferences_equal(decoded, sentinel),
              "preferences: failed replacement retains complete custom theme");
    }
    reset();
    record[kSum] ^= 1;
    check(fixture_write(path, record, kBytes) &&
              client_preferences_load_file(path, &decoded).error == ClientPreferencesError::checksum &&
              client_preferences_equal(decoded, sentinel),
          "preferences: corrupt new file preserves current theme");
    check(fixture_write(path, record, 63) &&
              client_preferences_load_file(path, &decoded).error == ClientPreferencesError::size &&
              client_preferences_equal(decoded, sentinel),
          "preferences: truncated new file cannot publish partial gradient");
    check(client_preferences_save_file(path, defaults).ok() &&
              client_preferences_load_file(path, &decoded).ok() &&
              client_preferences_equal(decoded, defaults),
          "preferences: explicit save repairs corrupt record");
    // Older clients wrote a sound pack choice (0..8) to byte 19. Their files load, and the client ignores the byte.
    constexpr u8 packs[]{1, 8, 255};
    bool sound_pack = true;
    for (const u8 pack : packs) {
        reset();
        record[19] = pack;
        checksum();
        decoded = sentinel;
        sound_pack = sound_pack && fixture_write(path, record, kBytes) &&
                     client_preferences_load_file(path, &decoded).ok() && client_preferences_equal(decoded, defaults);
    }
    check(sound_pack && reset() && record[19] == 0,
          "preferences: files with the old sound pack byte load, and save writes zero there");
}
} // namespace maicord
