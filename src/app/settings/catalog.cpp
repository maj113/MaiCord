#include "catalog.hpp"
#include "maicord/core/memory.hpp"
#include "maicord/app/settings/client_theme.hpp"
#include "maicord/core/decimal.hpp"
#include "maicord/core/packed_reader.hpp"
#include "maicord/media/compression/inflated_block.hpp"
#include "maicord/core/name_list.hpp"
#include "maicord/ui/settings/scene.hpp"
#include "maicord/ui/theme/background_color_math.hpp"
#if defined(__ANDROID__)
#include "maicord/platform/audio/voice_audio_capture.hpp"
#endif

namespace maicord {
namespace {
constexpr ClientTheme base_theme_values[]{ClientTheme::light, ClientTheme::dark, ClientTheme::amoled};
constexpr ClientTheme color_theme_values[]{ClientTheme::aurora, ClientTheme::sunset, ClientTheme::ocean,
                                           ClientTheme::custom_gradient, ClientTheme::custom_light_gradient};

// Numeric slider labels: "0°".."360°", "0%".."200%", and for voice
// "−100 dB".."0 dB" (sensitivity) and "0 ms".."2000 ms" in 10 ms steps. They are
// formatted into zeroed storage by the catalog accessors on first use rather
// than shipping ~20 KB of text, views and relocations in the image.
template <u32 Count, u32 Width>
struct NumberLabels {
    char text[Count][Width];
    Utf8View values[Count];
};
NumberLabels<361, 6> degree_labels;
NumberLabels<201, 5> percent_labels;
NumberLabels<101, 10> decibel_labels;
NumberLabels<201, 8> millisecond_labels;
// Image zoom sliders: "1x".."50x" in half steps and "50 px".."1000 px" in tens.
NumberLabels<99, 6> zoom_labels;
NumberLabels<96, 8> lens_labels;
bool number_labels_ready;

template <u32 Count, u32 Width>
void append_suffix(NumberLabels<Count, Width>& labels, u32 value, u32 at, const char* suffix,
                   u32 suffix_bytes) noexcept {
    for (u32 i = 0; i < suffix_bytes; ++i) labels.text[value][at++] = suffix[i];
    labels.values[value] = {labels.text[value], at};
}
void number_labels_initialize() noexcept {
    if (number_labels_ready) return;
    for (u32 value = 0; value <= 360; ++value)
        append_suffix(degree_labels, value, decimal_write(degree_labels.text[value], value), "°", 2);
    for (u32 value = 0; value <= 200; ++value)
        append_suffix(percent_labels, value, decimal_write(percent_labels.text[value], value), "%", 1);
    for (u32 value = 0; value <= 100; ++value) {
        const u32 db = 100 - value;
        char* text = decibel_labels.text[value];
        u32 at = 0;
        if (db) {
            static constexpr char minus[] = "\xE2\x88\x92";
            for (u32 i = 0; i < 3; ++i) text[at++] = minus[i];
        }
        append_suffix(decibel_labels, value, at + decimal_write(text + at, db), " dB", 3);
    }
    for (u32 value = 0; value <= 200; ++value)
        append_suffix(millisecond_labels, value, decimal_write(millisecond_labels.text[value], value * 10),
                      " ms", 3);
    for (u32 half = 2; half <= 100; ++half) {
        char* text = zoom_labels.text[half - 2];
        u32 at = decimal_write(text, half / 2);
        if (half & 1) {
            text[at++] = '.';
            text[at++] = '5';
        }
        append_suffix(zoom_labels, half - 2, at, "x", 1);
    }
    for (u32 tens = 5; tens <= 100; ++tens)
        append_suffix(lens_labels, tens - 5, decimal_write(lens_labels.text[tens - 5], tens * 10), " px", 3);
    number_labels_ready = true;
}

constexpr u32 none = kUiSettingsNoChoice;
constexpr u32 bind(SettingBinding binding) noexcept { return static_cast<u32>(binding); }

// The catalog's text and tables (src/app/settings/catalog_data.inc) ship as one zlib stream that
// tools/pack_settings_catalog.py writes: the first use inflates it and fills the zeroed tables below, instead of
// the image holding the strings, the node and panel tables and their relocations as constants.
#include <settings_catalog_pack.inc>
static_assert(kSettingsCatalogPanels == kSettingsCatalogPanelCount);

// The sidebar's order: a group header (kNavigationHeader | section), a panel (kNavigationPinned pins it to the
// foot) or the Log Out action; both lists are in the same order.
constexpr u8 kNavigationHeader = 0x80, kNavigationPinned = 0x40, kNavigationLogOut = 0xff;
constexpr u8 header(u32 section) noexcept { return static_cast<u8>(kNavigationHeader | section); }
constexpr u8 page(SettingsPanel panel, bool pinned = false) noexcept {
    return static_cast<u8>(static_cast<u32>(panel) | (pinned ? kNavigationPinned : 0));
}
// The official client's order: the profile entry and the account pages under no title, then titled groups.
constexpr u8 kNavigation[]{
    page(SettingsPanel::profiles),
    page(SettingsPanel::account),
    // Devices is nested in My Account, as in the official client: Account's entry stays selected on it.
    page(SettingsPanel::data_privacy),
    page(SettingsPanel::content_social),
    page(SettingsPanel::notifications),
    header(1),
    page(SettingsPanel::voice),
    page(SettingsPanel::appearance),
    page(SettingsPanel::accessibility),
    page(SettingsPanel::system),
    page(SettingsPanel::keybinds),
    page(SettingsPanel::language_time),
    header(2),
    page(SettingsPanel::registered_games),
    page(SettingsPanel::activity_privacy),
    page(SettingsPanel::authorized_apps),
    header(3),
    page(SettingsPanel::updates),
    page(SettingsPanel::plugins),
    page(SettingsPanel::themes),
    page(SettingsPanel::effects),
    page(SettingsPanel::advanced, true),
    kNavigationLogOut,
};
constexpr u8 kSignedOutNavigation[]{
    header(1),
    page(SettingsPanel::voice),
    page(SettingsPanel::appearance),
    page(SettingsPanel::accessibility),
    page(SettingsPanel::system),
    page(SettingsPanel::keybinds),
    page(SettingsPanel::language_time),
    header(3),
    page(SettingsPanel::updates),
    page(SettingsPanel::advanced, true),
};
constexpr u32 kNavigationCount = sizeof(kNavigation), kSignedOutNavigationCount = sizeof(kSignedOutNavigation);
static_assert(kNavigationCount <= kUiSettingsNavigationMaximum);

#if defined(MAICORD_TOUCH_SHELL)
// Discord's mobile Chat page (App Settings > Chat, a screen Discord still names Text & Images). The owner's recording
// does not open it: its titles and labels are Discord's own strings (phoenix 358200, ref/host358_strings.txt), and the
// order is MaiCord's reading of them. A moved row is Appearance's row with its binding, so its storage and its sync
// stay. Appearance leaves it out on a touch screen (settings_node_touch). A shared row stands on both pages. An own row
// is the Chat page's only, as Discord's mobile chat settings are. A title with no row under it is left out. The other
// touch pages (Web Browser) take the same steps.
enum class ChatPlace : u8 { own, moved, shared };
struct ChatStep {
    ChatPlace place;
    // Own: the whole row. Moved and shared: the row's key on the Chat page and the binding of the row it shows.
    UiSettingsSchemaNode node;
};
constexpr ChatStep chat_title(Utf8View key, Utf8View label) noexcept {
    return {ChatPlace::own, {key, label, {}, {}, UiSettingsControlKind::category, 0, 0, {}, none, 0, {}}};
}
constexpr ChatStep chat_row(ChatPlace place, Utf8View key, SettingBinding binding) noexcept {
    return {place, {key, {}, {}, {}, UiSettingsControlKind::category, 0, 0, {}, none, bind(binding), {}}};
}
constexpr ChatStep chat_own(Utf8View key, UiSettingsControlKind kind, Utf8View label, Utf8View description,
                            Utf8View keywords, SettingBinding binding, ConstSlice<Utf8View> choices = {}) noexcept {
    return {ChatPlace::own, {key, label, description, keywords, kind, 0, 0, choices, none, bind(binding), {}}};
}
#if defined(__ANDROID__)
// Discord's two choices of Swipe right to left, in its order.
constexpr Utf8View kSwipeChoices[]{utf8_literal("Show Channel Details"), utf8_literal("Reply to Message")};
// Discord's three choices of Video Uploads, in its order (kVideoUploadsOrder maps them to ClientVideoUploads).
constexpr Utf8View kVideoUploadsChoices[]{utf8_literal("Best Quality"), utf8_literal("Standard (recommended)"),
                                          utf8_literal("Data Saver")};
#endif
constexpr ChatStep kTouchChat[]{
    chat_row(ChatPlace::shared, utf8_literal("chat.synced_notice"), SettingBinding::chat_notice),
    chat_title(utf8_literal("chat.media"), utf8_literal("Show images and videos...")),
    chat_row(ChatPlace::moved, utf8_literal("chat.inline_embed_media"), SettingBinding::inline_embed_media),
    chat_row(ChatPlace::moved, utf8_literal("chat.inline_attachment_media"), SettingBinding::inline_attachment_media),
    chat_row(ChatPlace::moved, utf8_literal("chat.render_spoilers"), SettingBinding::render_spoilers),
    chat_title(utf8_literal("chat.embeds"), utf8_literal("Embeds and Link Previews")),
    chat_row(ChatPlace::moved, utf8_literal("chat.render_embeds"), SettingBinding::render_embeds),
    chat_title(utf8_literal("chat.emoji"), utf8_literal("Emoji")),
    chat_row(ChatPlace::moved, utf8_literal("chat.render_reactions"), SettingBinding::render_reactions),
    chat_title(utf8_literal("chat.input"), utf8_literal("Chat Input")),
    chat_row(ChatPlace::moved, utf8_literal("chat.convert_emoticons"), SettingBinding::convert_emoticons),
    chat_row(ChatPlace::moved, utf8_literal("chat.sticker_autocomplete"), SettingBinding::sticker_autocomplete),
    chat_row(ChatPlace::moved, utf8_literal("chat.game_mentions_autocomplete"),
             SettingBinding::game_mentions_autocomplete),
#if defined(__ANDROID__)
    chat_title(utf8_literal("chat.gestures"), utf8_literal("Gestures")),
    chat_own(utf8_literal("chat.swipe_right_to_left"), UiSettingsControlKind::choice, utf8_literal("Swipe right to left"),
             utf8_literal("Swiping a message from right to left replies to it, or shows the channel's details: search, "
                          "members, media, pins, threads, and more."),
             utf8_literal("swipe gesture reply channel details members"), SettingBinding::swipe_right_to_left,
             {kSwipeChoices, 2}),
    chat_own(utf8_literal("chat.double_tap_react"), UiSettingsControlKind::toggle,
             utf8_literal("Double tap to react"),
             utf8_literal("Double tap a message to react with your default emoji. Change the emoji any time."),
             utf8_literal("double tap react reaction emoji quick gesture"), SettingBinding::double_tap_react),
    chat_title(utf8_literal("chat.data"), utf8_literal("Data Consumption")),
    // Discord's footer ends with a link to its help article, which MaiCord leaves out.
    chat_own(utf8_literal("chat.video_uploads"), UiSettingsControlKind::radio, utf8_literal("Video Uploads"),
             utf8_literal("Best Quality uses more data. Data Saver uploads faster with less mobile data."),
             utf8_literal("video upload quality transcode compress data saver cellular"), SettingBinding::video_uploads,
             {kVideoUploadsChoices, 3}),
    chat_own(utf8_literal("chat.data_saving"), UiSettingsControlKind::toggle, utf8_literal("Data Saving Mode"),
             utf8_literal("On mobile networks, send smaller images and videos."),
             utf8_literal("data saver cellular mobile network upload photo image video quality"),
             SettingBinding::data_saving),
#endif
};
constexpr u32 kTouchChatSteps = sizeof(kTouchChat) / sizeof(kTouchChat[0]);
// Discord's mobile Web Browser page (App Settings > Web Browser, route rn_web_browser), which the recording does not
// open either. Of Discord's choices (strings "In-App Browser", "Chrome", "External Browser") MaiCord has two: its
// in-app browser is a Custom Tab of the default browser, and the external one is the app the system names for the
// link (src/platform/desktop/android/link_open.hpp). Chrome (a Custom Tab of Chrome only) and Clear Browser Data
// (Discord's in-app browser keeps its own cookies; a Custom Tab's are the browser's) have nothing behind them.
constexpr Utf8View kWebBrowserChoices[]{utf8_literal("In-App Browser"), utf8_literal("External Browser")};
constexpr ChatStep kTouchWebBrowser[]{
    chat_own(utf8_literal("web_browser.browser"), UiSettingsControlKind::radio, utf8_literal("Web Browser"), {},
             utf8_literal("browser links open custom tabs chrome external in-app website"), SettingBinding::web_browser,
             {kWebBrowserChoices, 2}),
};
constexpr u32 kTouchWebBrowserSteps = sizeof(kTouchWebBrowser) / sizeof(kTouchWebBrowser[0]);
// Appearance's Customize theme on a touch screen: the desktop's theme editor (ui/settings/theme_editor.hpp) as a page
// of Settings, as Discord's mobile custom theme editor: the base, up to five colours (a tap opens the colour picker,
// Add makes another), the gradient's angle and the colours' intensity (Discord's "the gradient angle is 0-360", "the
// colour intensity is 0-100"), the background effect and its knobs, and the editor's Surprise me, Remove color and
// Reset. theme_editor.cpp projects and applies the rows; the colours row's captions are its own.
constexpr Utf8View kThemeBaseChoices[]{utf8_literal("Dark"), utf8_literal("Light")};
constexpr Utf8View kThemeEffectChoices[]{utf8_literal("None"), utf8_literal("Stars"), utf8_literal("Comets"),
                                         utf8_literal("Stars and comets")};
static_assert(sizeof(kThemeEffectChoices) / sizeof(kThemeEffectChoices[0]) == kBackgroundEffectCount);
constexpr Utf8View kThemeActionChoices[]{utf8_literal("Surprise me"), utf8_literal("Remove color"),
                                         utf8_literal("Reset")};
constexpr ChatStep kTouchCustomizeTheme[]{
    chat_own(utf8_literal("customize_theme.base"), UiSettingsControlKind::segments, utf8_literal("Theme"),
             utf8_literal("The surfaces under your colors."), utf8_literal("dark light mode base"),
             SettingBinding::theme_editor_base, {kThemeBaseChoices, 2}),
    chat_own(utf8_literal("customize_theme.colors"), UiSettingsControlKind::colors, utf8_literal("Colors"),
             utf8_literal("Up to five colors make the gradient. Tap a color to change it."),
             utf8_literal("custom theme gradient colours color picker hex add"), SettingBinding::theme_editor_colors),
    chat_own(utf8_literal("customize_theme.direction"), UiSettingsControlKind::slider, utf8_literal("Gradient Angle"),
             {}, utf8_literal("gradient angle direction rotation degrees"), SettingBinding::theme_editor_direction,
             {degree_labels.values, 361}),
    chat_own(utf8_literal("customize_theme.intensity"), UiSettingsControlKind::slider, utf8_literal("Color Intensity"),
             utf8_literal("How strongly the colors show behind content."),
             utf8_literal("gradient intensity strength opacity"), SettingBinding::theme_editor_intensity,
             {percent_labels.values, 101}),
    chat_own(utf8_literal("customize_theme.effect"), UiSettingsControlKind::radio, utf8_literal("Background Effect"),
             {}, utf8_literal("background effect stars comets animation"), SettingBinding::theme_editor_effect,
             {kThemeEffectChoices, kBackgroundEffectCount}),
    chat_own(utf8_literal("customize_theme.speed"), UiSettingsControlKind::slider, utf8_literal("Speed"), {},
             utf8_literal("effect speed animation"), SettingBinding::theme_editor_speed, {percent_labels.values, 101}),
    chat_own(utf8_literal("customize_theme.strength"), UiSettingsControlKind::slider, utf8_literal("Strength"), {},
             utf8_literal("effect strength brightness"), SettingBinding::theme_editor_strength,
             {percent_labels.values, 101}),
    chat_own(utf8_literal("customize_theme.density"), UiSettingsControlKind::slider, utf8_literal("Density"), {},
             utf8_literal("effect density amount"), SettingBinding::theme_editor_density, {percent_labels.values, 101}),
    chat_own(utf8_literal("customize_theme.actions"), UiSettingsControlKind::buttons, {}, {},
             utf8_literal("surprise random remove reset defaults"), SettingBinding::theme_editor_actions,
             {kThemeActionChoices, 3}),
};
constexpr u32 kTouchCustomizeThemeSteps = sizeof(kTouchCustomizeTheme) / sizeof(kTouchCustomizeTheme[0]);
#if defined(__ANDROID__)
// Discord mobile's Voice Processing section, after its Noise Suppression switch (the catalog's voice processing row,
// which kLinuxNodeText names so). Discord's Advanced Voice Activity has nothing behind it in MaiCord and is left out.
constexpr ChatStep kTouchVoice[]{
    chat_title(utf8_literal("voice.voice_processing"), utf8_literal("Voice Processing")),
    chat_own(utf8_literal("voice.echo_cancellation"), UiSettingsControlKind::toggle, utf8_literal("Echo Cancellation"),
             {}, utf8_literal("echo cancellation aec speaker feedback"), SettingBinding::voice_echo_cancellation),
    chat_own(utf8_literal("voice.gain_control"), UiSettingsControlKind::toggle, utf8_literal("Automatic Gain Control"),
             utf8_literal("Keep the microphone level steady."),
             utf8_literal("automatic gain control agc microphone volume level"), SettingBinding::voice_gain_control),
};
constexpr u32 kTouchVoiceSteps = sizeof(kTouchVoice) / sizeof(kTouchVoice[0]);
// The Voice page's rows with kTouchVoice: room for the catalog's (19) and some to spare.
constexpr u32 kTouchVoiceRows = 32;
#endif
#endif

struct Tables {
    UiSettingsSchemaSection sections[kSettingsCatalogSections];
    UiSettingsSchemaPanel panels[kSettingsPanelCount];
    UiSettingsSchemaNode nodes[kSettingsCatalogNodes];
#if defined(MAICORD_TOUCH_SHELL)
    UiSettingsSchemaNode chat[kTouchChatSteps], web_browser[kTouchWebBrowserSteps],
        customize_theme[kTouchCustomizeThemeSteps];
#endif
#if defined(__ANDROID__)
    UiSettingsSchemaNode voice[kTouchVoiceRows];
#endif
    Utf8View choices[kSettingsCatalogChoices];
    UiSettingsSchema schema;
    UiSettingsNavEntry navigation[kNavigationCount], signed_out_navigation[kSignedOutNavigationCount];
};
Tables g{}; // value-initialised: constant-initialised zeros, so no dynamic initializer (.CRT) and no .data
InflatedBlock block;
// The inflated stream's format is in tools/pack_settings_catalog.py.
// The six numbered label sets, in the order the packer numbers them.
const Utf8View* label_set(u32 set) noexcept {
    return set == 0   ? degree_labels.values
           : set == 1 ? percent_labels.values
           : set == 2 ? decibel_labels.values
           : set == 3 ? millisecond_labels.values
           : set == 4 ? zoom_labels.values
                      : lens_labels.values;
}
void build_navigation(UiSettingsNavEntry* out, const u8* steps, u32 count) noexcept {
    for (u32 i = 0; i < count; ++i) {
        const u32 step = steps[i];
        if (step == kNavigationLogOut) {
            out[i] = {UiSettingsNavKind::action, true, UiIcon::log_out, utf8_literal("Log Out"), {}, kSettingsLogOutAction,
                      true};
        } else if (step & kNavigationHeader) {
            out[i] = {UiSettingsNavKind::header, false, UiIcon::count, g.sections[step & ~u32{kNavigationHeader}].header,
                      {}, 0};
        } else {
            const u32 panel = step & ~u32{kNavigationPinned};
            out[i] = {UiSettingsNavKind::page,
                      false,
                      g.panels[panel].icon,
                      g.panels[panel].title,
                      {kSettingsNativeOwner, static_cast<u64>(panel) + 1},
                      0,
                      (step & kNavigationPinned) != 0};
            if (panel == static_cast<u32>(SettingsPanel::account))
                out[i].subpage = {kSettingsNativeOwner, static_cast<u64>(SettingsPanel::devices) + 1};
        }
    }
}

#if !defined(_WIN32)
// The Linux and the Android wording of what catalog_data.inc says in Windows terms. The data file and its shipped
// stream stay the Windows text (the Windows image reads them as they are); the build replaces these fields once after
// inflating. An entry is four names (key, label, description, keywords); an empty field keeps the data's.
struct LinuxText {
    Utf8View key, label, description, keywords;
};
#if defined(__ANDROID__)
// A phone names no desktop and no Linux (tools/check_linux_ui_text.py --android), and is tapped, not clicked. The
// rows and pages Android leaves out (ui_settings_schema_desktop, settings_panel_touch) need no wording.
constexpr char kLinuxNodeText[] =
    "notifications.desktop\0" "Enable Notifications\0"
    "For per-channel or per-server notifications, long-press a server icon and open Notification Settings.\0" "\0"
    "notifications.windows\0" "System notification settings\0"
    "Choose how Android shows MaiCord's notifications: sound, vibration and the lock screen.\0"
    "system permission channels sound vibration lock screen\0"
    "notifications.taskbar_flash\0" "Stay connected\0"
    "Keeps MaiCord connected in the background, so that messages notify you at once. Shows a silent notification and "
    "uses some battery.\0" "background push battery connection service always\0"
    // No speech rate on Android (a desktop row): the description does not point to it.
    "notifications.tts_command\0" "\0" "Using the /tts command speaks your message out loud. Turn this off if you "
    "prefer to see /tts messages as text only.\0" "\0"
    "language.time_format\0" "\0" "Auto follows your system locale.\0" "\0"
    // Discord mobile's Noise Suppression switch where Krisp is not supported. The Voice Processing section follows.
    "voice.processing_category\0" "Noise Suppression\0" "\0" "\0"
    "voice.processing\0" "Noise Suppression\0" "Remove background noise from your microphone.\0"
    "noise suppression background mic microphone\0"
    "accessibility.reduced_motion_sync\0" "Sync with device setting\0" "\0" "\0"
    "content.nsfw_guilds\0" "\0" "Access age-restricted servers (18+) on iOS devices, after joining them on another "
    "device.\0" "\0"
    // Discord mobile's own text where it has one (stickers, GIFs); it keeps "On click" for spoilers.
    "appearance.render_spoilers\0" "\0" "Hidden until revealed, always shown, or shown in servers you moderate.\0" "\0"
    "accessibility.zoom\0" "\0" "Adjust the size of the interface.\0" "\0"
    "accessibility.animate_stickers\0" "\0" "This controls when stickers animate.\0" "\0"
    "accessibility.gif_autoplay\0" "\0" "Play GIFs automatically.\0" "\0"
    // A footnote's text is its label.
    "updates.assets\0" "An update replaces the whole app. Android checks its signature before it installs it.\0" "\0" "\0";
constexpr char kLinuxPanelText[] = "updates\0" "\0" "Updates are signed. Android asks you before it installs one.\0" "\0";
#else
constexpr char kLinuxNodeText[] =
    "notifications.setup\0" "\0" "\0" "permission enable notification service desktop\0"
    "notifications.taskbar_flash\0" "Enable App Icon Flashing\0"
    "Flashes the app's icon in your dock or panel when you have new notifications.\0"
    "dock launcher panel icon flash attention blink urgent\0"
    "notifications.unread_badge\0" "\0" "\0" "dock launcher icon overlay badge count dot\0"
    "language.time_format\0" "\0" "Auto follows your system locale.\0" "\0"
    "voice.push_to_talk_key\0" "\0"
    "Hold this key to talk. Where your desktop allows global shortcuts it works in the background too.\0" "\0"
    "keybinds.custom\0" "\0"
    "Keybinds are custom keyboard shortcuts that let you perform specific actions in MaiCord without needing to "
    "click through menus. Voice keybinds also work in the background during a call if your desktop allows "
    "global shortcuts.\0" "\0"
    // A footnote's text is its label.
    "updates.assets\0" "Updates replace MaiCord, its fonts and its licenses.\0" "\0" "\0";
constexpr char kLinuxPanelText[] =
    "system\0" "\0" "Startup, the tray and how links open on your desktop.\0" "startup autostart tray links protocol\0"
    "updates\0" "\0" "Updates are signed. Nothing installs until you restart.\0" "\0";
#endif
LinuxText next_text(NameList& list) noexcept {
    LinuxText text{};
    Utf8View* const fields[]{&text.key, &text.label, &text.description, &text.keywords};
    for (Utf8View* field : fields) {
        *field = list.name();
        list.next();
    }
    return text;
}
void apply_linux_text() noexcept {
    for (NameList list{kLinuxNodeText}; list;) {
        const LinuxText text = next_text(list);
        for (auto& node : g.nodes) {
            if (!utf8_equal(node.key(), text.key)) continue;
            if (text.label.bytes) {
                node.label_data = text.label.data;
                node.label_bytes = static_cast<u8>(text.label.bytes);
            }
            if (text.description.bytes) {
                node.description_data = text.description.data;
                node.description_bytes = static_cast<u8>(text.description.bytes);
            }
            if (text.keywords.bytes) {
                node.keywords_data = text.keywords.data;
                node.keywords_bytes = static_cast<u8>(text.keywords.bytes);
            }
            break;
        }
    }
    for (NameList list{kLinuxPanelText}; list;) {
        const LinuxText text = next_text(list);
        for (auto& panel : g.panels) {
            if (!utf8_equal(panel.key, text.key)) continue;
            if (text.description.bytes) panel.summary = text.description;
            if (text.keywords.bytes) panel.keywords = text.keywords;
            break;
        }
    }
}
#endif
#if defined(MAICORD_TOUCH_SHELL)
// A touch screen's page after the catalog's panels (Chat, Web Browser), from its steps into `out`: its own rows, and
// copies of the rows it shows, which keep their bindings and take the page's keys. Returns the rows.
u32 touch_page_rows(ConstSlice<ChatStep> steps, UiSettingsSchemaNode* out) noexcept {
    u32 rows = 0;
    for (u32 s = 0; s < steps.count; ++s) {
        const ChatStep& step = steps[s];
        UiSettingsSchemaNode row = step.node;
        if (step.place != ChatPlace::own) {
            const UiSettingsSchemaNode* source = nullptr;
            for (u32 i = 0; !source && i < kSettingsCatalogNodes; ++i)
                if (g.nodes[i].binding() == step.node.binding()) source = &g.nodes[i];
            if (!source) continue;
            row = *source;
            row.key_data = step.node.key_data;
            row.key_bytes = step.node.key_bytes;
        }
        if (row.kind == UiSettingsControlKind::category && rows && out[rows - 1].kind == UiSettingsControlKind::category)
            --rows;
        out[rows++] = row;
    }
    if (rows && out[rows - 1].kind == UiSettingsControlKind::category) --rows;
    return rows;
}
#endif
// Runs once on the inflated bytes, before any thread sees them.
void publish(const u8* data) noexcept {
    PackedReader in{data};
    in.byte();
    for (auto& section : g.sections) section.header = in.text();
    in.byte();
    u32 first = 0;
#if defined(MAICORD_TOUCH_SHELL)
    for (u32 p = 0; p < kSettingsCatalogPanels; ++p) {
        auto& panel = g.panels[p];
#else
    for (auto& panel : g.panels) {
#endif
        panel.key = in.text();
        panel.title = in.text();
        panel.keywords = in.text();
        panel.summary = in.text();
        panel.icon = static_cast<UiIcon>(in.byte());
        panel.section = static_cast<u8>(in.byte());
        const u32 count = in.word();
        panel.nodes = count ? ConstSlice<UiSettingsSchemaNode>{g.nodes + first, count} : ConstSlice<UiSettingsSchemaNode>{};
        first += count;
    }
    u32 choices = 0;
    for (auto& node : g.nodes) {
        const Utf8View key = in.text(), label = in.text(), description = in.text(), keywords = in.text(),
                       action = in.text();
        node.key_data = key.data;
        node.key_bytes = static_cast<u8>(key.bytes);
        node.label_data = label.data;
        node.label_bytes = static_cast<u8>(label.bytes);
        node.description_data = description.data;
        node.description_bytes = static_cast<u8>(description.bytes);
        node.keywords_data = keywords.data;
        node.keywords_bytes = static_cast<u8>(keywords.bytes);
        node.action_data = action.data;
        node.action_bytes = static_cast<u8>(action.bytes);
        node.kind = static_cast<UiSettingsControlKind>(in.byte());
        node.variant = static_cast<u8>(in.byte());
        node.flags = static_cast<u16>(in.word());
        node.binding_slot = static_cast<u16>(in.word());
        node.default_choice_slot = static_cast<u16>(in.word());
        node.choice_data = nullptr;
        node.choice_count = 0;
        if (const u32 mode = in.byte(); mode == 1) {
            node.choice_count = static_cast<u16>(in.byte());
            node.choice_data = g.choices + choices;
            for (u32 i = 0; i < node.choice_count; ++i) g.choices[choices++] = in.text();
        } else if (mode == 2) {
            const u32 set = in.byte();
            node.choice_count = static_cast<u16>(in.word());
            node.choice_data = label_set(set);
        }
    }
#if !defined(_WIN32)
    apply_linux_text();
#endif
#if defined(__ANDROID__)
    // Android has no taskbar: Notifications' row of taskbar flashing is Stay connected there (its text is in
    // kLinuxNodeText).
    for (auto& node : g.nodes)
        if (node.binding() == bind(SettingBinding::taskbar_flash))
            node.binding_slot = static_cast<u16>(bind(SettingBinding::stay_connected));
    // The Voice page takes Discord mobile's Voice Processing section after its Noise Suppression row.
    auto& voice = g.panels[static_cast<u32>(SettingsPanel::voice)];
    if (voice.nodes.count + kTouchVoiceSteps <= kTouchVoiceRows) {
        u32 voice_rows = 0;
        for (u32 i = 0; i < voice.nodes.count; ++i) {
            g.voice[voice_rows++] = voice.nodes[i];
            if (voice.nodes[i].binding() == bind(SettingBinding::voice_processing))
                for (const ChatStep& step : kTouchVoice)
                    g.voice[voice_rows++] = step.node;
        }
        voice.nodes = {g.voice, voice_rows};
    }
#endif
#if defined(MAICORD_TOUCH_SHELL)
    // Discord's mobile Chat and Web Browser pages after the catalog's panels.
    auto& chat = g.panels[static_cast<u32>(SettingsPanel::chat)];
    chat.key = utf8_literal("chat");
    chat.title = utf8_literal("Chat");
    chat.keywords = utf8_literal("messages images videos links embeds previews emoji reactions spoilers stickers "
                                 "emoticons autocomplete gestures swipe double tap data saving");
    chat.summary = utf8_literal("How messages and their media show, and how you write them.");
    chat.icon = UiIcon::direct_message;
    chat.section = 1;
    chat.nodes = {g.chat, touch_page_rows({kTouchChat, kTouchChatSteps}, g.chat)};
    auto& browser = g.panels[static_cast<u32>(SettingsPanel::web_browser)];
    browser.key = utf8_literal("web_browser");
    browser.title = utf8_literal("Web Browser");
    browser.keywords = utf8_literal("browser links websites custom tabs chrome external in-app open");
    browser.summary = utf8_literal("Where web links open.");
    browser.icon = UiIcon::globe;
    browser.section = 1;
    browser.nodes = {g.web_browser, touch_page_rows({kTouchWebBrowser, kTouchWebBrowserSteps}, g.web_browser)};
    auto& customize = g.panels[static_cast<u32>(SettingsPanel::customize_theme)];
    customize.key = utf8_literal("customize_theme");
    customize.title = utf8_literal("Customize Theme");
    customize.keywords = utf8_literal("custom theme editor colors gradient angle intensity effect");
    customize.summary = utf8_literal("Edit the colors, gradient and background effect of the theme you're using.");
    customize.icon = UiIcon::palette;
    customize.section = 1;
    customize.nodes = {g.customize_theme,
                       touch_page_rows({kTouchCustomizeTheme, kTouchCustomizeThemeSteps}, g.customize_theme)};
#endif
    g.schema = {{g.sections, kSettingsCatalogSections}, {g.panels, kSettingsPanelCount}};
    build_navigation(g.navigation, kNavigation, kNavigationCount);
    build_navigation(g.signed_out_navigation, kSignedOutNavigation, kSignedOutNavigationCount);
}
// False only when the pages for the tables could not be allocated or the stream failed to inflate.
bool ready() noexcept {
    number_labels_initialize();
    return block.state == 2 || inflated_block_load(block, kSettingsCatalogPacked, sizeof(kSettingsCatalogPacked),
                                                   kSettingsCatalogBytes, publish) != nullptr;
}
struct LocalToggle {
    SettingBinding binding;
    bool ClientPreferences::* field;
};
constexpr LocalToggle toggles[]{
    {SettingBinding::member_list, &ClientPreferences::member_pane_visible},
    {SettingBinding::reduced_motion, &ClientPreferences::reduced_motion},
    {SettingBinding::smooth_scroll, &ClientPreferences::smooth_scroll},
    {SettingBinding::desktop_notifications, &ClientPreferences::desktop_enabled},
    {SettingBinding::message_sounds, &ClientPreferences::message_sounds_enabled},
    {SettingBinding::selected_channel_sounds, &ClientPreferences::selected_message_sounds_enabled},
    {SettingBinding::developer_mode, &ClientPreferences::developer_mode},
    {SettingBinding::unread_badge, &ClientPreferences::unread_badge},
    {SettingBinding::taskbar_flash, &ClientPreferences::taskbar_flash},
    {SettingBinding::start_minimized, &ClientPreferences::start_minimized},
    {SettingBinding::minimize_to_tray, &ClientPreferences::minimize_to_tray},
    {SettingBinding::spellcheck, &ClientPreferences::spellcheck},
    {SettingBinding::role_colors_everywhere, &ClientPreferences::role_colors_everywhere},
    {SettingBinding::reply_timestamps, &ClientPreferences::reply_timestamps},
    {SettingBinding::folders_close_others, &ClientPreferences::folders_close_others},
    {SettingBinding::folders_close_on_home, &ClientPreferences::folders_close_on_home},
    {SettingBinding::folders_follow_selection, &ClientPreferences::folders_follow_selection},
    {SettingBinding::show_hidden_channels, &ClientPreferences::show_hidden_channels},
    {SettingBinding::tabs, &ClientPreferences::tabs_enabled},
    {SettingBinding::image_zoom, &ClientPreferences::image_zoom},
    {SettingBinding::image_zoom_square, &ClientPreferences::image_zoom_square},
    {SettingBinding::game_detection, &ClientPreferences::game_detection},
    {SettingBinding::underline_links, &ClientPreferences::underline_links},
    {SettingBinding::display_name_styles, &ClientPreferences::display_name_styles},
    {SettingBinding::profile_decorations, &ClientPreferences::profile_decorations},
    {SettingBinding::desaturate_user_colors, &ClientPreferences::desaturate_user_colors},
    {SettingBinding::reduced_motion_sync, &ClientPreferences::reduced_motion_sync},
    {SettingBinding::streamer_mode, &ClientPreferences::streamer_mode},
    {SettingBinding::streamer_auto, &ClientPreferences::streamer_auto},
    {SettingBinding::streamer_hide_personal, &ClientPreferences::streamer_hide_personal},
    {SettingBinding::streamer_hide_invites, &ClientPreferences::streamer_hide_invites},
    {SettingBinding::streamer_disable_sounds, &ClientPreferences::streamer_disable_sounds},
    {SettingBinding::streamer_disable_notifications, &ClientPreferences::streamer_disable_notifications},
    {SettingBinding::streamer_hide_window, &ClientPreferences::streamer_hide_window},
#if defined(__ANDROID__)
    {SettingBinding::data_saving, &ClientPreferences::data_saving},
#endif
};
bool ClientPreferences::* toggle_field(SettingBinding binding) noexcept {
    for (const auto& toggle : toggles)
        if (toggle.binding == binding) return toggle.field;
    return nullptr;
}
#if defined(__ANDROID__)
// Video Uploads' choice in Discord's order for each ClientVideoUploads, and the reverse (a swap of the first two).
constexpr u8 kVideoUploadsOrder[]{client_video_uploads_best, client_video_uploads_standard,
                                  client_video_uploads_data_saver};
#endif

u32 theme_index(const ClientTheme* values, u32 count, ClientTheme theme) noexcept {
    for (u32 i = 0; i < count; ++i)
        if (values[i] == theme) return i;
    return none;
}
}

SettingBackend settings_binding_backend(SettingBinding binding) noexcept {
    switch (binding) {
    case SettingBinding::theme_base:
    case SettingBinding::theme_color:
    case SettingBinding::background_effect:
    case SettingBinding::gradient_direction:
    case SettingBinding::gradient_intensity:
    case SettingBinding::member_list:
    case SettingBinding::reduced_motion:
    case SettingBinding::smooth_scroll:
    case SettingBinding::desktop_notifications:
    case SettingBinding::message_sounds:
    case SettingBinding::selected_channel_sounds:
    case SettingBinding::output_volume:
    case SettingBinding::developer_mode:
    case SettingBinding::group_spacing:
    case SettingBinding::unread_badge:
    case SettingBinding::taskbar_flash:
    case SettingBinding::start_minimized:
    case SettingBinding::minimize_to_tray:
    case SettingBinding::spellcheck:
    case SettingBinding::role_colors_everywhere:
    case SettingBinding::reply_timestamps:
    case SettingBinding::folders_close_others:
    case SettingBinding::folders_close_on_home:
    case SettingBinding::folders_follow_selection:
    case SettingBinding::show_hidden_channels:
    case SettingBinding::tabs:
    case SettingBinding::image_zoom:
    case SettingBinding::image_zoom_square:
    case SettingBinding::image_zoom_factor:
    case SettingBinding::image_zoom_size:
    case SettingBinding::game_detection:
    case SettingBinding::chat_font_size:
    case SettingBinding::underline_links:
    case SettingBinding::display_name_styles:
    case SettingBinding::profile_decorations:
    case SettingBinding::zoom:
    case SettingBinding::saturation:
    case SettingBinding::desaturate_user_colors:
    case SettingBinding::role_style:
    case SettingBinding::reduced_motion_sync:
    case SettingBinding::speech_rate:
    case SettingBinding::streamer_mode:
    case SettingBinding::streamer_auto:
    case SettingBinding::streamer_hide_personal:
    case SettingBinding::streamer_hide_invites:
    case SettingBinding::streamer_disable_sounds:
    case SettingBinding::streamer_disable_notifications:
    case SettingBinding::streamer_hide_window:
    case SettingBinding::speak_messages:
    case SettingBinding::server_list:
#if defined(__ANDROID__)
    case SettingBinding::data_saving:
    case SettingBinding::video_uploads:
#endif
#if defined(MAICORD_TOUCH_SHELL)
    case SettingBinding::web_browser:
#endif
        return SettingBackend::local;
    case SettingBinding::open_on_startup:
    case SettingBinding::protocol_handler:
#if defined(__ANDROID__)
    case SettingBinding::stay_connected:
#endif
        return SettingBackend::os;
    case SettingBinding::dm_from_members:
    case SettingBinding::message_requests:
    case SettingBinding::nsfw_commands:
    case SettingBinding::dm_spam_filter:
    case SettingBinding::explicit_friends:
    case SettingBinding::explicit_others:
    case SettingBinding::explicit_guilds:
    case SettingBinding::friend_everyone:
    case SettingBinding::friend_mutual_friends:
    case SettingBinding::friend_mutual_guilds:
    case SettingBinding::profile_visibility:
    case SettingBinding::profile_updates:
    case SettingBinding::message_display:
    case SettingBinding::time_format:
    case SettingBinding::user_settings_notice:
    case SettingBinding::privacy_notice:
    case SettingBinding::language_notice:
    case SettingBinding::chat_notice:
    case SettingBinding::inline_attachment_media:
    case SettingBinding::inline_embed_media:
    case SettingBinding::render_embeds:
    case SettingBinding::render_reactions:
    case SettingBinding::gif_autoplay:
    case SettingBinding::animate_emoji:
    case SettingBinding::animate_stickers:
    case SettingBinding::render_spoilers:
    case SettingBinding::convert_emoticons:
    case SettingBinding::nsfw_guilds:
    case SettingBinding::friend_request_notes:
    case SettingBinding::sponsored_activity:
    case SettingBinding::sponsored_third_party:
    case SettingBinding::share_online:
    case SettingBinding::share_streaming:
    case SettingBinding::activity_servers:
    case SettingBinding::join_friends:
    case SettingBinding::join_voice:
    case SettingBinding::activity_notice:
    case SettingBinding::accessibility_notice:
    case SettingBinding::language:
    case SettingBinding::notifications_notice:
    case SettingBinding::notify_go_live:
    case SettingBinding::notify_friend_online:
    case SettingBinding::notify_profile_updates:
    case SettingBinding::notify_anniversaries:
    case SettingBinding::notify_reactions:
    case SettingBinding::mobile_push_delay:
    case SettingBinding::game_mentions_autocomplete:
    case SettingBinding::ui_density:
    case SettingBinding::compact_avatars:
    case SettingBinding::image_descriptions:
    case SettingBinding::sticker_autocomplete:
    case SettingBinding::tts_command:
#if defined(__ANDROID__)
    // Discord's chat gestures (appearance.swipe_right_to_left_mode, text_and_images.default_reaction_emoji).
    case SettingBinding::double_tap_react:
    case SettingBinding::swipe_right_to_left:
#endif
        return SettingBackend::proto1;
    case SettingBinding::account_card:
    case SettingBinding::account_devices:
    case SettingBinding::account_display_name:
    case SettingBinding::account_username:
    case SettingBinding::account_email:
    case SettingBinding::account_phone:
    case SettingBinding::account_password:
    case SettingBinding::account_mfa:
    case SettingBinding::account_notice:
    case SettingBinding::profile_notice:
    case SettingBinding::devices_notice:
    case SettingBinding::apps_notice:
    case SettingBinding::profile_display_name:
    case SettingBinding::profile_pronouns:
    case SettingBinding::profile_bio:
    case SettingBinding::devices_list:
    case SettingBinding::apps_list:
    case SettingBinding::account_totp:
    case SettingBinding::account_sms:
    case SettingBinding::account_backup_codes:
    case SettingBinding::security_keys_list:
    case SettingBinding::account_key_add:
    case SettingBinding::account_disable:
    case SettingBinding::account_delete:
    case SettingBinding::devices_logout_all:
    case SettingBinding::connections_list:
    case SettingBinding::data_notice:
    case SettingBinding::data_usage_statistics:
    case SettingBinding::data_activity_link:
    case SettingBinding::data_request:
    case SettingBinding::harvest_account:
    case SettingBinding::harvest_analytics:
    case SettingBinding::harvest_activities:
    case SettingBinding::harvest_ads:
    case SettingBinding::harvest_messages:
    case SettingBinding::harvest_servers:
    case SettingBinding::harvest_zendesk:
    case SettingBinding::blocked_list:
    case SettingBinding::ignored_list: return SettingBackend::account;
    case SettingBinding::voice_input_device:
    case SettingBinding::voice_output_device:
    case SettingBinding::voice_input_volume:
    case SettingBinding::voice_output_volume:
    case SettingBinding::voice_input_mode:
    case SettingBinding::voice_auto_sensitivity:
    case SettingBinding::voice_sensitivity:
    case SettingBinding::voice_push_to_talk_key:
    case SettingBinding::voice_push_to_talk_release:
    case SettingBinding::voice_processing:
    case SettingBinding::voice_soundboard_volume:
    case SettingBinding::voice_soundboard_muted:
    case SettingBinding::voice_connection_sounds:
    case SettingBinding::voice_connection_sound_volume:
#if defined(__ANDROID__)
    case SettingBinding::voice_echo_cancellation:
    case SettingBinding::voice_gain_control:
#endif
        return SettingBackend::voice;
    case SettingBinding::keybinds_custom:
    case SettingBinding::keybinds_add:
    case SettingBinding::keybinds_defaults: return SettingBackend::keybinds;
    default: return SettingBackend::action;
    }
}

#if !defined(_WIN32)
bool settings_binding_unavailable(SettingBinding binding) noexcept {
#if defined(__ANDROID__)
    // The desktop's rows are not in the Android catalog (ui_settings_schema_desktop). Echo Cancellation and Automatic
    // Gain Control show where the device has the effect to switch on its own (voice_effects_controlled). Noise
    // Suppression always shows: the voice communication input backs it. Notifications need no setup: the service
    // starts with the client, and Enable Notifications asks for the permission.
    if (binding == SettingBinding::notification_setup) return true;
    return (binding == SettingBinding::voice_echo_cancellation || binding == SettingBinding::voice_gain_control) &&
           !(voice_effects_controlled(voice_audio_capture_effects_available()) &
             (binding == SettingBinding::voice_echo_cancellation ? voice_effect_echo : voice_effect_gain));
#else
    return binding == SettingBinding::windows_notification_settings || binding == SettingBinding::voice_processing ||
           binding == SettingBinding::streamer_hide_window;
#endif
}
#endif

const UiSettingsSchema& settings_catalog() noexcept {
    ready();
    return g.schema;
}
const UiSettingsSchemaPanel& settings_catalog_panel(SettingsPanel panel) noexcept {
    ready();
    return g.panels[static_cast<u32>(panel)];
}

ConstSlice<UiSettingsNavEntry> settings_catalog_navigation(bool log_out) noexcept {
    return ready() ? ConstSlice<UiSettingsNavEntry>{g.navigation, log_out ? kNavigationCount : kNavigationCount - 1}
                   : ConstSlice<UiSettingsNavEntry>{};
}
ConstSlice<UiSettingsNavEntry> settings_catalog_navigation_signed_out() noexcept {
    return ready() ? ConstSlice<UiSettingsNavEntry>{g.signed_out_navigation, kSignedOutNavigationCount}
                   : ConstSlice<UiSettingsNavEntry>{};
}
ConstSlice<UiSettingsNavEntry> settings_catalog_navigation_dotted(ConstSlice<UiSettingsNavEntry> navigation,
                                                                   UiSettingsNavEntry* storage) noexcept {
    copy_bytes(storage, navigation.data, navigation.count * sizeof(UiSettingsNavEntry));
    for (u32 i = 0; i < navigation.count; ++i)
        if (storage[i].kind == UiSettingsNavKind::page &&
            ui_page_key_equal(storage[i].page, {kSettingsNativeOwner, static_cast<u64>(SettingsPanel::updates) + 1}))
            storage[i].badge = kUiSettingsNavDot;
    return {storage, navigation.count};
}
#if defined(MAICORD_TOUCH_SHELL)
namespace {
// Discord's mobile list (the owner's recording discord-ref/50, Discord 358200 on a phone): its group titles, then its
// rows that MaiCord has a page for, under Discord's names, and MaiCord's own pages where they fit. Discord's rows
// with nothing behind them in MaiCord are left out: Get Nitro, Family Center, Clips, the Billing Settings, Typing
// Indicator, App Icon, Phoenix, the Support group, Device Info, Client Info, Logs and Cache Actions. Each row opens a
// page of its own: What's New the updater's page, App Version the Developer page (Developer Mode, Discord's Advanced
// row), so App Settings has no Advanced row.
enum class TouchRow : u8 { title, page, scan_qr, log_out };
enum class TouchValue : u8 { none, voice, appearance, language, version };
struct TouchStep {
    TouchRow row;
    SettingsPanel panel;
    Utf8View label;
    TouchValue value;
};
constexpr TouchStep title(Utf8View label) noexcept {
    return {TouchRow::title, SettingsPanel::count, label, TouchValue::none};
}
constexpr TouchStep row(SettingsPanel panel, Utf8View label, TouchValue value = TouchValue::none) noexcept {
    return {TouchRow::page, panel, label, value};
}
constexpr TouchStep kTouchNavigation[]{
    title(utf8_literal("Account Settings")),
    row(SettingsPanel::profiles, utf8_literal("Profiles")),
    row(SettingsPanel::account, utf8_literal("Account")),
    row(SettingsPanel::content_social, utf8_literal("Content & Social")),
    row(SettingsPanel::data_privacy, utf8_literal("Data & Privacy")),
    row(SettingsPanel::devices, utf8_literal("Devices")),
    row(SettingsPanel::authorized_apps, utf8_literal("Connected Apps")),
    row(SettingsPanel::activity_privacy, utf8_literal("Activity Privacy")),
    {TouchRow::scan_qr, SettingsPanel::count, utf8_literal("Scan QR Code"), TouchValue::none},
    title(utf8_literal("App Settings")),
    row(SettingsPanel::voice, utf8_literal("Voice & Video"), TouchValue::voice),
    row(SettingsPanel::appearance, utf8_literal("Appearance"), TouchValue::appearance),
    row(SettingsPanel::themes, utf8_literal("Themes")),
    row(SettingsPanel::effects, utf8_literal("Effects")),
    row(SettingsPanel::accessibility, utf8_literal("Accessibility")),
    row(SettingsPanel::language_time, utf8_literal("Language"), TouchValue::language),
    row(SettingsPanel::chat, utf8_literal("Chat")),
    row(SettingsPanel::web_browser, utf8_literal("Web Browser")),
    row(SettingsPanel::notifications, utf8_literal("Notifications")),
    title(utf8_literal("What's New")),
    row(SettingsPanel::updates, utf8_literal("What's New")),
    {TouchRow::log_out, SettingsPanel::count, {}, TouchValue::none},
    title(utf8_literal("Developer Settings")),
    row(SettingsPanel::advanced, utf8_literal("App Version"), TouchValue::version),
};
static_assert(sizeof(kTouchNavigation) / sizeof(kTouchNavigation[0]) <= kUiSettingsNavigationMaximum);
}
ConstSlice<UiSettingsNavEntry> settings_catalog_navigation_touch(ConstSlice<UiSettingsNavEntry> navigation,
                                                                  UiSettingsNavEntry* storage,
                                                                  const SettingsTouchValues& values) noexcept {
    u32 count = 0, titled = 0;
    bool rows = false;
    for (const TouchStep& step : kTouchNavigation) {
        UiSettingsNavEntry entry{};
        if (step.row == TouchRow::title) {
            if (count && !rows) count = titled;
            titled = count;
            rows = false;
            storage[count++] = {UiSettingsNavKind::header, false, UiIcon::count, step.label, {}, 0};
            continue;
        }
        const UiSettingsNavEntry* found = nullptr;
        for (u32 i = 0; !found && i < navigation.count; ++i) {
            const auto& e = navigation[i];
            if (step.row == TouchRow::log_out ? e.kind == UiSettingsNavKind::action && e.action == kSettingsLogOutAction
                                              : e.kind == UiSettingsNavKind::page &&
                                                    e.page.owner_id == kSettingsNativeOwner &&
                                                    e.page.page_id == static_cast<u64>(step.panel) + 1)
                found = &e;
        }
        if (step.row == TouchRow::scan_qr) {
            // Scan QR Code is the account's: it follows the signed-in pages only.
            if (!rows) continue;
            entry = {UiSettingsNavKind::action, false, UiIcon::smartphone, step.label, {}, kSettingsScanQrAction};
        } else if (found) {
            entry = *found;
            entry.pinned = false;
            if (step.row == TouchRow::page) entry.label = step.label;
            entry.value = step.value == TouchValue::voice        ? values.voice
                          : step.value == TouchValue::appearance ? values.appearance
                          : step.value == TouchValue::language   ? values.language
                          : step.value == TouchValue::version    ? values.version
                                                                  : Utf8View{};
        } else if (step.row == TouchRow::page && navigation.count &&
                   (step.panel == SettingsPanel::web_browser ||
                    ((step.panel == SettingsPanel::devices || step.panel == SettingsPanel::chat) &&
                     navigation[0].kind == UiSettingsNavKind::page))) {
            // Devices is the Account entry's subpage in the catalog's list, and Chat and Web Browser are a touch
            // screen's pages: Discord lists them on their own. Web Browser, the device's choice, needs no account.
            const auto& panel = settings_catalog_panel(step.panel);
            entry = {UiSettingsNavKind::page, false, panel.icon, step.label,
                     {kSettingsNativeOwner, static_cast<u64>(step.panel) + 1}, 0};
        } else continue;
        storage[count++] = entry;
        rows = true;
    }
    if (count && !rows) count = titled;
    return {storage, count};
}
bool settings_node_touch(const UiSettingsSchemaNode& node) noexcept {
    if (node.flags & ui_settings_schema_desktop) return false;
    // Appearance's rows that the Chat page holds show there only (kTouchChat); its copies have the keys "chat.*".
    if (node.key().bytes > 5 && utf8_equal({node.key().data, 5}, utf8_literal("chat."))) return true;
    for (const ChatStep& step : kTouchChat)
        if (step.place == ChatPlace::moved && node.binding() == step.node.binding()) return false;
    return true;
}
Utf8View settings_search_crumb_touch(u32 panel, u32 node, char* buffer, u32 capacity) noexcept {
    if (!ready() || panel >= kSettingsPanelCount || node >= g.panels[panel].nodes.count) return {};
    const auto& source = g.panels[panel];
    Utf8View group{};
    for (u32 i = node; i-- > 0 && !group.bytes;)
        if (source.nodes[i].kind == UiSettingsControlKind::category) group = source.nodes[i].label();
    static constexpr char kArrow[] = " \xE2\x86\x92 ";
    constexpr u32 arrow = sizeof(kArrow) - 1;
    // Whole names only: a group that does not fit is left out, a page title that does not fit gives no crumb.
    if (source.title.bytes > capacity) return {};
    copy_bytes(buffer, source.title.data, source.title.bytes);
    u32 bytes = source.title.bytes;
    if (group.bytes && bytes + arrow + group.bytes <= capacity) {
        copy_bytes(buffer + bytes, kArrow, arrow);
        copy_bytes(buffer + bytes + arrow, group.data, group.bytes);
        bytes += arrow + group.bytes;
    }
    return {buffer, bytes};
}
#endif

bool settings_control_location(u64 id, UiSettingsSchemaLocation* location) noexcept {
    const u64 panel = (id >> 16) - 1, node = (id & 0xffff) - 1;
    if (!(id >> 16) || !(id & 0xffff) || (id >> 32) || panel >= kSettingsPanelCount || !ready() ||
        node >= g.panels[panel].nodes.count)
        return false;
    *location = {static_cast<u32>(panel), static_cast<u32>(node)};
    return true;
}
// Callers pass a location settings_control_location accepted, which also loaded the catalog.
const UiSettingsSchemaNode* settings_catalog_node(UiSettingsSchemaLocation location) noexcept {
    return &g.panels[location.panel].nodes[location.node];
}
const UiSettingsSchemaNode* settings_catalog_binding(SettingBinding binding,
                                                     UiSettingsSchemaLocation* location) noexcept {
    if (!ready()) return nullptr;
    for (u32 p = 0; p < kSettingsPanelCount; ++p)
        for (u32 n = 0; n < g.panels[p].nodes.count; ++n)
            if (g.panels[p].nodes[n].binding() == bind(binding)) {
                *location = {p, n};
                return &g.panels[p].nodes[n];
            }
    return nullptr;
}

static ClientTheme settings_theme_choice(SettingBinding palette, u32 choice) noexcept {
    if (palette == SettingBinding::theme_base && choice < 3) return base_theme_values[choice];
    if (palette == SettingBinding::theme_color && choice < 5) return color_theme_values[choice];
    return ClientTheme::dark;
}

bool settings_theme_swatch(const ClientPreferences& preferences, SettingBinding palette, u32 choice,
                           BackgroundTheme* output) noexcept {
    if ((palette != SettingBinding::theme_base && palette != SettingBinding::theme_color) ||
        choice >= (palette == SettingBinding::theme_base ? 3u : 5u))
        return false;
    const ClientTheme theme_choice = settings_theme_choice(palette, choice);
    // A gradient theme shows its gradient background, which is always valid: the rest of the projection is unused.
    if (client_theme_gradient(theme_choice)) {
        *output = client_theme_gradient_background(theme_choice, preferences.gradient);
        return true;
    }
    auto swatch = preferences;
    swatch.theme = theme_choice;
    const auto theme = client_theme_projection(swatch);
    *output = theme.background;
    if (!background_theme_valid(*output)) {
        *output = background_theme_defaults();
        const u32 rgb = background_color_pack(theme.base_low);
        output->colors[0] = output->colors[1] = rgb;
        output->colors[2] = output->colors[3] = output->colors[4] = 0;
        output->color_count = 2;
        output->intensity = 100;
        output->effect = BackgroundEffect::none;
    }
    return true;
}

bool settings_store_read(const ClientPreferences& p, SettingBinding binding, SettingValue* value) noexcept {
    reset_value(value);
    if (const auto field = toggle_field(binding)) {
        value->checked = p.*field;
        return true;
    }
    switch (binding) {
    case SettingBinding::theme_base:
        value->choice = theme_index(base_theme_values, 3, p.theme);
        return true;
    case SettingBinding::theme_color:
        value->choice = theme_index(color_theme_values, 5, p.theme);
        return true;
    case SettingBinding::background_effect:
        value->choice = static_cast<u32>(p.gradient.effect);
        return true;
    case SettingBinding::gradient_direction:
        value->choice = p.gradient.angle_degrees;
        return true;
    case SettingBinding::gradient_intensity:
        value->choice = p.gradient.intensity;
        return true;
    case SettingBinding::output_volume:
        value->choice = p.output_volume;
        return true;
    case SettingBinding::group_spacing:
        value->choice = p.message_group_spacing ? p.message_group_spacing - 1u : kUiSettingsNoChoice;
        return true;
    case SettingBinding::image_zoom_factor:
        value->choice = p.image_zoom_factor - 2u;
        return true;
    case SettingBinding::image_zoom_size:
        value->choice = p.image_zoom_size - 5u;
        return true;
    case SettingBinding::chat_font_size:
        // Unset follows the theme's body size; the projection marks the nearest size.
        value->choice = p.chat_font_size ? client_preferences_nearest_mark(kClientPreferencesFontSizes, p.chat_font_size)
                                         : none;
        return true;
    case SettingBinding::zoom:
        value->choice = client_preferences_nearest_mark(kClientPreferencesZoomScales, p.zoom);
        return true;
    case SettingBinding::saturation:
        value->choice = 100u - p.desaturation;
        return true;
    case SettingBinding::role_style:
        value->choice = p.role_style;
        return true;
    case SettingBinding::speech_rate:
        value->choice = p.speech_rate;
        return true;
    case SettingBinding::speak_messages:
        // Choices in the official order: all channels, the selected channel, never.
        value->choice = client_speak_messages_all - u32{p.speak_messages};
        return true;
    case SettingBinding::server_list:
        // Left, then Top.
        value->choice = p.server_list_top;
        return true;
#if defined(__ANDROID__)
    case SettingBinding::video_uploads:
        // Choices in Discord's order: Best Quality, Standard (recommended), Data Saver. The order swaps the first two
        // of ClientVideoUploads, and the swap is its own inverse.
        value->choice = kVideoUploadsOrder[p.video_uploads];
        return true;
#endif
#if defined(MAICORD_TOUCH_SHELL)
    case SettingBinding::web_browser:
        // In-App Browser, then External Browser.
        value->choice = p.external_browser;
        return true;
#endif
    default: return false;
    }
}

bool settings_store_write(ClientPreferences* p, SettingBinding binding, SettingValue value) noexcept {
    if (const auto field = toggle_field(binding)) {
        p->*field = value.checked;
        return true;
    }
    switch (binding) {
    case SettingBinding::theme_base:
    case SettingBinding::theme_color:
        if (value.choice >= (binding == SettingBinding::theme_base ? 3u : 5u)) return false;
        p->theme = settings_theme_choice(binding, value.choice);
        return true;
    case SettingBinding::background_effect: {
        if (value.choice >= kBackgroundEffectCount) return false;
        // Each effect keeps its own speed, strength and density profile.
        const u32 previous = background_effect_profile_index(p->gradient.effect);
        if (previous < kBackgroundEffectProfileCount)
            p->effect_profiles[previous] = background_effect_settings(p->gradient);
        p->gradient.effect = static_cast<BackgroundEffect>(value.choice);
        const u32 index = background_effect_profile_index(p->gradient.effect);
        const auto effect = index < kBackgroundEffectProfileCount
                                ? p->effect_profiles[index]
                                : background_effect_settings_defaults(BackgroundEffect::none);
        p->gradient.speed = effect.speed;
        p->gradient.strength = effect.strength;
        p->gradient.density = effect.density;
        return true;
    }
    case SettingBinding::gradient_direction:
    case SettingBinding::gradient_intensity: {
        if (value.choice > (binding == SettingBinding::gradient_direction ? 360u : 100u)) return false;
        if (binding == SettingBinding::gradient_direction)
            p->gradient.angle_degrees = static_cast<u16>(value.choice);
        else p->gradient.intensity = static_cast<u8>(value.choice);
        // Editing the gradient selects the custom gradient of the same appearance.
        p->theme = p->theme == ClientTheme::light || p->theme == ClientTheme::custom_light_gradient
                       ? ClientTheme::custom_light_gradient
                       : ClientTheme::custom_gradient;
        return true;
    }
    case SettingBinding::output_volume:
        if (value.choice > 200) return false;
        p->output_volume = static_cast<u8>(value.choice);
        return true;
    case SettingBinding::group_spacing:
        if (value.choice >= kClientPreferencesGroupSpacingCount - 1u) return false;
        p->message_group_spacing = static_cast<u8>(value.choice + 1);
        return true;
    case SettingBinding::image_zoom_factor:
        if (value.choice > 98) return false;
        p->image_zoom_factor = static_cast<u8>(value.choice + 2);
        return true;
    case SettingBinding::image_zoom_size:
        if (value.choice > 95) return false;
        p->image_zoom_size = static_cast<u8>(value.choice + 5);
        return true;
    case SettingBinding::chat_font_size:
        if (value.choice >= sizeof(kClientPreferencesFontSizes)) return false;
        p->chat_font_size = kClientPreferencesFontSizes[value.choice];
        return true;
    case SettingBinding::zoom:
        if (value.choice >= sizeof(kClientPreferencesZoomScales)) return false;
        p->zoom = kClientPreferencesZoomScales[value.choice];
        return true;
    case SettingBinding::saturation:
        if (value.choice > 100) return false;
        p->desaturation = static_cast<u8>(100 - value.choice);
        return true;
    case SettingBinding::role_style:
    case SettingBinding::speech_rate:
        if (value.choice > (binding == SettingBinding::role_style ? u32{client_role_style_hidden}
                                                                  : kClientPreferencesSpeechRateCount - 1u))
            return false;
        (binding == SettingBinding::role_style ? p->role_style : p->speech_rate) = static_cast<u8>(value.choice);
        return true;
    case SettingBinding::speak_messages:
        if (value.choice > client_speak_messages_all) return false;
        p->speak_messages = static_cast<u8>(client_speak_messages_all - value.choice);
        return true;
    case SettingBinding::server_list:
        if (value.choice > 1) return false;
        p->server_list_top = value.choice == 1;
        return true;
#if defined(__ANDROID__)
    case SettingBinding::video_uploads:
        if (value.choice > client_video_uploads_data_saver) return false;
        p->video_uploads = kVideoUploadsOrder[value.choice];
        return true;
#endif
#if defined(MAICORD_TOUCH_SHELL)
    case SettingBinding::web_browser:
        if (value.choice > 1) return false;
        p->external_browser = value.choice == 1;
        return true;
#endif
    default: return false;
    }
}

}
