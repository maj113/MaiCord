#pragma once
#include "maicord/render/text/effect.hpp"
#include "maicord/render/d3d11/layer_presentation.hpp"

#include "maicord/core/base.hpp"
#include "maicord/render/media/animation_frame_cache_gpu.hpp"
#include "maicord/render/text/content_text_retention.hpp"
#include "maicord/render/d3d11/background_fx.hpp"
#include "maicord/render/d3d11/effect_renderer.hpp"
#include "maicord/render/d3d11/device.hpp"
#include "maicord/render/d3d11/draw_pipeline.hpp"
#include "maicord/render/d3d11/glyph_text.hpp"
#include "maicord/render/media/icon_atlas.hpp"
#include "maicord/render/text/edit_layout.hpp"
#include "maicord/render/text/message_hit_test.hpp"
#include "maicord/ui/chat/messages/text_selection.hpp"
#include "maicord/render/media/atlas_gpu.hpp"
#include "maicord/render/d3d11/presentation_damage.hpp"
#include "maicord/render/media/renderer_media_draw_storage.hpp"
#include "maicord/ui/media/zoom_lens.hpp"

#include "maicord/render/text/renderer_text_storage.hpp"
#include "maicord/ui/text/edit_field.hpp"
#include "maicord/ui/account/login_view.hpp"
#include "maicord/ui/core/paint.hpp"
#include "maicord/ui/shell/presentation.hpp"
#include "maicord/ui/widgets/qr_code.hpp"
#if defined(MAICORD_TOUCH_SHELL)
#include "maicord/ui/media/qr_scanner.hpp"
#endif
#include "maicord/ui/chat/messages/typing_indicator.hpp"
#include "maicord/ui/core/widget_manager.hpp"
#include "maicord/core/win32_records.hpp"
#include <stddef.h>
#include "maicord/gpu/gpu.hpp"
#include "maicord/platform/window/window.hpp"
#if defined(MAICORD_TOUCH_SHELL)
#include "maicord/render/d3d11/stretch_pose.hpp"
#include "maicord/ui/text/touch_selection.hpp"
#endif

namespace maicord {

struct ChatStateStore;
struct GameStore;
struct ForumPostSurface;
struct GuildRailScene;
struct LoginScene;
struct MemberListScene;
struct MessageActionBar;
struct MessageComposerScene;
struct MessageScene;
struct MessageTextHit;
struct MessageTextPresentation;
struct NavigationView;
struct PopupScene;
struct ProfileScene;
struct UiStoreScene;
struct ReactionViewer;
struct ShellNavigationScene;
struct TextFormSurface;
struct Theme;
struct UiAudioScene;
struct UiCallScene;
struct UiCaptionBarState;
struct UiCaptionTitle;
struct UiDownloadScene;
struct UiFriendsScene;
struct UiGuildBannerView;
struct UiGuildCardScene;
struct UiChannelTopicText;
struct UiImageViewer;
struct UiInboxScene;
struct UiGoLiveScene;
struct UiMediaPickerScene;
struct UiMessageForwardScene;
struct UiPinnedMessagesScene;
struct UiPollScene;
struct UiPollVotersScene;
struct UiProfileDialogScene;
struct UiQuickSwitcherScene;
struct UiScene;
struct UiSearchScene;
struct UiSettingsScene;
struct UiShortcutsScene;
struct UiStreamCardScene;
struct UiNamesCardScene;
struct UiExpressionCardScene;
struct UiTextMeasureCache;
struct UiTextMeasureRequest;
struct UiTextMeasureValue;
struct UiThemeEditorScene;
struct UiThreadBrowserScene;
struct UiThreadHeader;
struct UiToastScene;
struct UiInAppNoticeScene;
struct UiTooltipScene;
struct UiUnreadBannerScene;
struct UiVideoScene;
struct UiWidgetManager;
struct UserStore;

struct D3D11Renderer;
struct RendererTypographyOwner;
struct RendererTypographyCandidate {
    RendererTypographyOwner* owner{};
    D3D11Renderer* renderer{};
    u64 source_identity{};
    u32 source_revision{};
    bool prepared{};
};

// One resident asset can be instanced many times (for example a repeated
// custom emoji), so draw capacity is independent of atlas identity capacity.
inline constexpr u32 kRendererMessageMediaCommandCapacity = 256;
inline constexpr u32 kRendererLoginCompositionCapacity = kTextCompositionSpanCapacity;

// The picture a magnifier shows and where it lands. Each layout resolves it
// from the media quad under the lens (the viewer's image or a chat preview);
// `ready` is false until one qualifies, and no lens draws.
struct RendererZoomLensSource {
    MediaAtlasResult allocation;
    UiZoomLensView view;
    u8 domain;
    bool ready;
};

struct RendererLoginCompositionMetric {
    TextEditMetric metric;
    TextCompositionSpan span;
};

struct RendererPresentationStamp {
    u64 primary;
    // Every input except the message timeline's (its scene, text and
    // selection): unchanged, the paint built before the timeline is too.
    u64 shell;
    u32 count;
    bool valid; // Set by every capture. The renderer clears its retained stamp to force a rebuild.
    bool timeline; // Pushes go to primary only.
};

static_assert(sizeof(RendererPresentationStamp) == 24);

struct RendererLoginFormTextStorage;

enum class RendererInlineMediaLayer : u8 {
    base,
    profile,
    gallery,
    popup,
    settings_choice,
    settings_page,
    theme_editor,
    form,
    search,
    forum,
    count
};
inline constexpr u8 kRendererSearchSemanticFlag = 0x80u;
inline constexpr u32 kRendererInlineFlagCapacity = 512;
struct RendererInlineFlag {
    UiWidgetReference owner;
    UiRect rectangle, clip;
    u16 flag;
    RendererInlineMediaLayer layer;
};
struct RendererInlineMediaStorage {
    RendererInlineFlag* flags;
    u32 count;
};

// Cursors into existing storage; no second glyph, semantic or source bank.
// Shell commands lead the content stream, then messages, then overlays.
// A build whose shell projection and glyph inputs are unchanged keeps the
// shell's quads (shell_*) and rewrites only messages and overlays; one whose
// messages are also unchanged keeps both and rewrites the overlays.
struct RendererTextShellStatic {
    u64 signature, key;
    u32 count, quads, batches, semantics, hits, effects, inline_flags, last_batch_quads, serial;
    bool animated, valid;
};
struct RendererTextShellPrefix {
    RendererTextStorage* storage;
    u64 signature;
    u64 theme_signature;
    // The shell projection itself (emitter signature and count) and stamps
    // of the scenes and stores it reads, for scroll_hint builds: all of them,
    // and those of the part before the member list rows.
    u64 projection_signature;
    u64 scene_stamp;
    u64 static_stamp;
    u32 projection_count;
    u32 quads, batches, semantics, hits, effects, inline_flags;
    u32 dpi, atlas_evicted_entries, atlas_full_resets;
    u32 build_serial, retention_generation, reuses;
    bool animated;
    // Set by the host around a rebuild in which only the message viewport
    // moved, or only the member list: an unchanged scene stamp then skips
    // projecting the shell at all, an unchanged static stamp the part before
    // the member list rows.
    bool scroll_hint;
    // The member list rows follow the static part, and the composer's draft ends the shell. The part before the
    // rows (projection signature and count, its glyph key with the inputs the projection does not hash, stream
    // marks with the last batch's own quad count, and the rebuild that rastered it) stays when only the rows or the
    // draft change; the part through the rows (the same marks) stays when only the draft changes.
    RendererTextShellStatic static_marks;
    RendererTextShellStatic rows_marks;
};
static_assert(sizeof(RendererTextShellPrefix) == 216);
struct RendererTextPrefix {
    RendererTextStorage* storage;
    UiWidgetReference message_root;
    u32 quads, batches, semantics, hits, effects, inline_flags;
    u32 build_serial, base_builds, overlay_builds;
    // What the raster of the messages read besides the retention key, for a
    // build that only moves them (the shell before them changed after its static part):
    // the room the stream had left at their first command, the commands whose
    // text the selected audio and poll cards draw instead, the viewport and
    // the clip their first batch was made with.
    u32 room;
    UiWidgetReference audio_owner, poll_owner;
    UiRect viewport, first_clip;
    bool animated;
    // Whether a scroll was moving; whether their first quads began a batch of
    // their own; whether one of their effects moves; whether a command was cut
    // short (a substitution, which may depend on the room).
    bool scroll_moving, own_batch, message_animated, substituted;
    RendererTextShellPrefix shell;
};
static_assert(sizeof(RendererTextPrefix) == 352);

enum class RendererNavigationHitKind : u8 { none, guild, channel, home };

struct RendererNavigationHit {
    u64 id;
    RendererNavigationHitKind kind;
    bool selectable;
};

// Draw-time factors only: retained geometry/text/media signatures exclude them.
struct RendererLayerOpacity {
    float gallery, popup, settings_choice, theme_editor, profile;
    float forum_form;
};
static_assert(sizeof(RendererLayerOpacity) == 24);
// A surface's draw-time pose (renderer_set_layer_transform): uniform scale about a DIP origin, then a DIP shift.
struct RendererLayerTransform {
    float scale, origin_x, origin_y, shift_x, shift_y;
};

// A built frame's retained copy: paint quads, clips and batches, and the media
// quads with their handles, domains and batches (renderer_frame_copy_record).
struct RendererFrameCopy {
    StableStorage paint_quads;
    StableStorage media_quads;
    StableStorage media_handles;
    StableStorage media_domains;
    StableStorage media_batches;
    PaintClip clips[kMaxPaintClips];
    PaintBatch batches[kMaxPaintBatches];
    u32 paint_count, clip_count, batch_count, media_count, media_batch_count;
};

// The previous built frame, kept to turn a rebuild whose draw structure is
// unchanged into damage covering only the quads that differ.
struct RendererPaintDiff {
    RendererFrameCopy frame;
    u64 text_signature;
    u64 layout_signature;
    bool pending;
    bool valid;
#if defined(MAICORD_TOUCH_SHELL)
    // The expression keyboard's grid lays out again as it scrolls past its band and as its emoji arrive: its text and
    // pictures change, the rest of the frame stays. The previous frame's text and the grid's ranges let such a rebuild
    // damage only the grid's clips (picker_diff_damage); `text_valid` while they hold that frame's.
    StableStorage text_quads, text_batches;
    u32 text_quad_count, text_batch_count;
    u32 picker_text_first, picker_text_end, picker_media_first, picker_media_end;
    u64 text_base_signature, picker_layout_signature;
    bool text_valid;
#endif
};

// The paint and media build_layout emits before the message timeline (the
// chrome, server rail, channel and member lists, their avatars and the overlays over those), kept
// with the key it was built under: the presentation stamp's shell hash and
// the composer's selection and caret. A rebuild driven by a stamp change in
// the timeline alone (a scroll, new history) replays it instead of building it
// again; an invalidated stamp (an unhashed input moved) builds it afresh.
struct RendererShellSegment {
    RendererFrameCopy frame;
    ShellPresentationRegions regions;
    // The tracks of the bars the segment painted (the channel and member lists).
    UiScrollbarTracks scrollbar_tracks;
    u64 key;
    u32 builds, replays;
    bool valid;
};

struct PickerGlyphCache;
struct ShapedTextCache;
struct RendererCaption;

// The composer's animated typing dots in the built paint stream. A step
// (renderer_step_typing_dots) patches their quads in place, writes them alone
// into the instance ring and presents only their damage; the next full upload
// restores them in place.
struct RendererTypingDots {
    UiTypingDotsPaint paint;
    // While `moved`, the dots draw from instance gpu_first of the ring, not from their place in the paint stream.
    u32 gpu_first;
    u32 steps, uploads;
    bool upload_pending, moved;
};

struct D3D11Renderer {
    // Frequent draw/layout accesses use short x64 displacements. Keep these
    // fields ahead of the large inline effect, atlas and selection arrays.
    D3D11DeviceOwner graphics;
    RendererTextStorage* content_text;
    u32 media_quad_count;
    u32 media_batch_count;
    // Content size: the target less the caption rows above it.
    u32 width;
    u32 height;
    u32 dpi;
    // Startup storage remains zero-filled; renderer_initialize binds identity.
    RendererLayerOpacity layer_opacity;
    float background_phase_seconds;
    u64 background_next_frame_ms;
    bool background_motion_running;
    TextEffectConstants text_effects;
    GpuBuffer* text_effect_buffer;
    u32 text_effect_count;
    bool text_effect_animated;
    bool reduced_motion;
    // Windows' client-area animation setting reported off, published by the app with its cached copy.
    bool system_animation_off;
    u8 text_effect_uploaded_count;
    u64 text_effect_next_ms;
    // Per material slot: DIP area an animated effect can touch, including its
    // vertex-shader displacement. Shader time is not part of the retained
    // stamp; animation ticks repaint only these areas.
    UiRect text_effect_bounds[kTextEffectCapacity];
    ProfileScene* profile_scene;
    // The DM profile panel in the shell's member slot (a ProfileScene in panel
    // presentation): base content, drawn with the shell's paint, media and text.
    ProfileScene* dm_profile_panel;
    RendererTypographyOwner* typography_owner;
    u32 typography_revision;
    u16 text_measure_revision;
    u32 native_text_faces[static_cast<u32>(UiTextFace::count)];
    D3D11DrawPipelineOwner pipeline;
    D3D11GlyphTextOwner glyph_text;
    IconAtlas icon_atlas;
    PickerGlyphCache* picker_glyph_cache;
    ShapedTextCache* shaped_text_cache;
    const LoginScene* login_scene;
    QrCode login_qr_code;
    MediaAtlas* media_atlas;
    MediaAtlas* preview_media_atlas;
    MediaAtlasGpu media_gpu;
    AnimationFrameCacheGpu animation_gpu;
    AnimationFrameCacheGpu preview_animation_gpu;
    // Since when the window is hidden (0: shown; renderer_set_shown).
    u64 hidden_since_ms;
    RendererMediaDrawStorage media_draw;
    const UiScene* ui_scene;
    const UiThreadHeader* thread_header;
    const UiWidgetManager* focus_owner;
    const GuildRailScene* guild_rail_scene;
    const ShellNavigationScene* shell_navigation_scene;
    const MessageScene* message_scene;
    const MessageActionBar* message_action_bar;
    const MessageComposerScene* message_composer_scene;
    const MemberListScene* member_list_scene;
    const PopupScene* popup_scene;
    UiRect scrollbar_viewport;
    // The bar the pointer lights (UiScrollbarHot); part of the presentation stamp.
    UiScrollbarHot scrollbar_hot;
    TextEditLayoutOwner profile_edit_layout;
    TextEditMetric profile_edit_selections[kTextEditSelectionCapacity];
    TextEditLayoutOwner popup_edit_layout;
    TextEditMetric popup_edit_selections[kTextEditSelectionCapacity];
    TextFormSurface* text_form;
    ForumPostSurface* forum_form;
    const ReactionViewer* reaction_viewer;
    const UiImageViewer* image_viewer;
#if defined(MAICORD_TOUCH_SHELL)
    const UiQrScanner* qr_scanner; // Scan QR Code's page: drawn over everything while active
    u32 qr_scanner_overlay_batch;  // its viewfinder's first paint batch, over the camera's picture
#endif
    const UiVideoScene* video_scene;
    MediaAssetKey inline_embed_video;
    bool video_scene_search_result;
    bool video_scene_viewer; // The scene is hosted by the media viewer.
    bool video_scene_page;   // The scene is hosted by the media page.
    // A media page (media tab) over the content column, drawn in the side-panel layer like the call view.
    const UiImageViewer* media_page;
    MediaAssetKey media_page_key, media_page_fallback;
    u32 interaction_text_media_page_revision;

    const UiAudioScene* audio_scene;
    const UiPollScene* poll_scene;
    const UiPollVotersScene* poll_voters_scene;
    const UiSettingsScene* settings_scene;
    const UiThemeEditorScene* theme_editor_scene;
    const UiTooltipScene* tooltip_scene;
    const UiUnreadBannerScene* unread_banner_scene;
    // Drawn last, above every layer, at toast_opacity from its first batches.
    const UiToastScene* toast_scene;
    u32 toast_paint_first_batch, toast_text_first_batch;
    float toast_opacity;
#if defined(MAICORD_TOUCH_SHELL)
    // The in-app notification (ui/widgets/in_app_notice.hpp) leads the toast's batches, posed by its own layer: its
    // paint ends at in_app_notice_paint_end_batch, its text at in_app_notice_text_end_batch, and its avatar is the
    // media batches [in_app_notice_media_first_batch, in_app_notice_media_end_batch).
    const UiInAppNoticeScene* in_app_notice_scene;
    u32 in_app_notice_paint_end_batch, in_app_notice_text_end_batch, in_app_notice_media_first_batch,
        in_app_notice_media_end_batch, interaction_text_in_app_notice_revision;
    // The paint stream's clip of the notification's countdown bar, which the frame narrows (~0u: none).
    u32 in_app_notice_bar_clip;
#endif
    // What remains of the tooltip's entrance (renderer_set_tooltip_entrance), 0 when settled: it draws at opacity
    // 1 - remaining and grows from kUiMotionTooltipScale about its centre.
    float tooltip_entrance_remaining;
    const UiFriendsScene* friends_scene;
    const UiFriendsScene* friends_requests_scene;
    const UiSearchScene* search_scene;
    const MessageTextPresentation* search_message_text;
    UiTextMeasureCache* search_message_measure_cache;
    const UserStore* search_message_users;
    TextEditLayoutOwner search_layout;
    TextEditMetric search_edit_selections[kTextEditSelectionCapacity];
    UiEditGeometry search_edit_geometry;
    u32 interaction_text_search_revision;
    const UiPinnedMessagesScene* pinned_messages_scene;
    u32 interaction_text_pinned_messages_revision;
    // Inbox popout, painted in the popup layer.
    const UiInboxScene* inbox_scene;
    u32 interaction_text_inbox_revision;
    UiThreadBrowserScene* thread_browser_scene;
    u64 interaction_text_thread_browser_publication;
    u32 interaction_text_thread_browser_revision;
    // A page in place of the chat column and the member list (the Server Hub): its scene and the channel-list row
    // it belongs to, which shows as selected and names the header.
    const UiStoreScene* content_page;
    u64 content_page_row;
    const UiQuickSwitcherScene* quick_switcher_scene;
    u32 interaction_text_quick_switcher_revision;
    const UiMessageForwardScene* message_forward_scene;
    u32 interaction_text_message_forward_revision;
    const UiDownloadScene* download_scene;
    u32 interaction_text_download_revision;
    // Go Live's screen share dialog (popup layer), drawn with the other message modals.
    const UiGoLiveScene* go_live_scene;
    u32 interaction_text_go_live_revision;
    // Keyboard shortcuts overlay (Ctrl+/), drawn above the message modals.
    const UiShortcutsScene* shortcuts_scene;
    u32 interaction_text_shortcuts_revision;
    // Call view over the content column (or the whole window in fullscreen),
    // drawn in the side-panel layer between the base content and popups.
    const UiCallScene* call_scene;
    u32 interaction_text_call_revision;
    // Go Live preview card beside a voice channel's live user, popup layer.
    const UiStreamCardScene* stream_card_scene;
    u32 interaction_text_stream_card_revision;
    // The names popout under a one-to-one DM header's avatar and name (popup layer).
    const UiNamesCardScene* names_card_scene;
    u32 interaction_text_names_card_revision;
    // Server tag popout (popup layer), opened from a server tag chip.
    const UiGuildCardScene* guild_card_scene;
    u32 interaction_text_guild_card_revision;
    // Emoji and sticker popout beside a message's emoji or sticker (popup layer).
    const UiExpressionCardScene* expression_card_scene;
    u32 interaction_text_expression_card_revision;
    // The selected server's banner over the channel list (shell layer).
    const UiGuildBannerView* guild_banner;
    const UiMediaPickerScene* media_picker_scene;
    TextEditLayoutOwner media_picker_layout;
    TextEditMetric media_picker_edit_selections[kTextEditSelectionCapacity];
    UiEditGeometry media_picker_edit_geometry;
    u32 interaction_text_media_picker_revision;
    MediaAssetKey image_viewer_key, image_viewer_fallback;
    // The magnifier: the app-owned lens state and the picture it magnifies.
    const UiZoomLens* zoom_lens;
    RendererZoomLensSource zoom_lens_source;
    // The hovered chat GIF's media widget and its favourite state.
    UiWidgetHandle gif_favorite_owner;
    bool gif_favorite, gif_favorite_pending;
    u32 interaction_text_profile_revision;
    u32 interaction_text_image_viewer_revision;
    u64 interaction_text_video_revision;
    u64 interaction_text_audio_revision;
    u64 interaction_text_poll_revision;
    u64 interaction_text_poll_voters_revision;
    u32 interaction_text_settings_revision;
    u32 interaction_text_theme_editor_revision;
    u32 interaction_text_tooltip_revision;
    u32 interaction_text_unread_banner_revision;
    u32 interaction_text_toast_revision;
    u32 interaction_text_friends_revision;
    u32 interaction_text_friends_requests_revision;
    const MessageTextPresentation* message_text;
    // Borrowed from the same account/probe owner as message_text. Author
    // measurement must remain available when the member pane is absent.
    UiTextMeasureCache* message_measure_cache;
    const ChatStateStore* chat_state;
    const UserStore* user_store;
    // Game mention icons (chat/game_lookup.hpp); null before the first game.
    const GameStore* game_store;
    const NavigationView* navigation_view;
    RendererLoginFormTextStorage* login_form_text;
    RendererInlineMediaStorage inline_media;
    u32 inline_media_first_batch, inline_media_last_batch;
    u32 inline_media_layer_first[static_cast<u32>(RendererInlineMediaLayer::count)];
    u32 inline_media_layer_end[static_cast<u32>(RendererInlineMediaLayer::count)];
    ContentTextRetentionOwner content_text_retention;
    RendererTextPrefix content_text_prefix;
    Arena shell_text_storage;
    // Background effect passes: the theme's built-in Stars/Comets, and the selected package effect.
    D3D11BackgroundFxOwner background_fx;
    D3D11EffectOwner effect;
    TextEditMetric edit_selections[kTextEditSelectionCapacity];
    TextEditLayoutOwner* edit_selection_owner;
    TextEditLayoutOwner composer_layout;
    // Friends borrows composer_layout while the chat composer is hidden.
    UiEditGeometry friends_search_geometry;
    TextEditLayoutOwner login_edit;
    MessageHitTestCacheOwner message_hit_test;
    RendererLoginCompositionMetric login_composition_metrics[kRendererLoginCompositionCapacity];
    PaintStream paint_stream;
    RendererPresentationStamp retained_presentation;
    PresentationDamageTracker presentation_damage;
    // The pictures the frame last built draws (its media quads and the settings backdrop's), a bit per atlas slot as
    // presentation_damage numbers them (renderer_media_drawn). A build that changes them sets drawn_media_changed: the
    // media pump then observes its animations again, so one that came into view plays.
    u64 drawn_media[kPresentationDamageMediaWordCapacity];
    RendererPaintDiff paint_diff;
    RendererShellSegment shell_segment;
    // Per-frame layout arrays too large for the stack (renderer_layout.cpp);
    // committed on first use, resident only where a frame writes.
    void* layout_scratch;
    RendererTypingDots typing_dots;
    Win32Rect present_dirty_rect;
    // Flip-sequential rotates between two independently retained back buffers.
    // `previous_buffer_damage_rect` is the logical damage submitted on the prior
    // Present; it must be repainted into the next buffer before that buffer is
    // displayed, even when the current BeginFrame contains no new mutation.
    Win32Rect previous_buffer_damage_rect;
    Win32Rect present_logical_damage_rect;
    u64 first_frame_cpu_us;
    // renderer_initialize adopted the prestarted device (bit 0), draw
    // pipeline (bit 1) and glyph atlas (bit 2) instead of creating them on the
    // main thread.
    u8 startup_prestart;
    u32 painted_frames;
    u32 draw_calls_last_frame;
    u32 media_draws_last_frame;
    u32 media_draws_total;
    u32 media_instance_uploads;
    u32 text_instance_uploads;
    u32 paint_instance_uploads;
    // Instance bytes written to the GPU (paint and glyph streams).
    u64 paint_upload_bytes, text_upload_bytes;
    u32 paint_stream_builds;
    u32 full_present_draws;
    u32 partial_present_draws;
    u64 partial_present_pixels;
    u32 media_overlay_paint_first_batch;
    u32 profile_foreground_first_batch, profile_controls_first_batch;
    u32 profile_paint_first_batch, profile_paint_end_batch;
    u32 profile_text_first_batch, profile_text_end_batch;
    u32 profile_media_first_batch, profile_effect_media_first_batch, profile_media_end_batch;
    u32 popup_media_first_batch;
    u32 menu_paint_first_batch;
    u32 menu_media_first_batch;
    u32 menu_text_first_batch;
    u32 overlay_paint_first_batch;
    u32 edit_overlay_paint_first_batch;
    u32 overlay_text_first_batch;
    // Timeline-owned interaction text (inline video, audio and poll controls)
    // leads the overlay text and ends here: it draws with the message text,
    // under the timeline overlays (unread banner, call view, panels, popups).
    u32 timeline_text_end_batch;
    // The unread banner closes the timeline overlays: its paint and glyphs end
    // here, so panels drawn over the timeline (pinned messages, search, friend
    // requests) cover its labels as well as its card.
    u32 unread_banner_paint_end_batch, unread_banner_text_end_batch;
    u32 friends_requests_foreground_first_batch, friends_requests_paint_end_batch;
    u32 friends_requests_media_first_batch, friends_requests_media_end_batch;
    // Link chip server icons: the timeline's last media batches, drawn after
    // the message text.
    u32 chip_media_first_batch, chip_media_end_batch;
    // A content page's foreground pictures (the Server Hub's server icon): drawn after the media overlay paint,
    // which holds the page's top paint layer (the hub banner's scrim over the banner's picture). Empty without a page.
    u32 content_page_foreground_media_first_batch, content_page_foreground_media_end_batch;
    u32 friends_requests_text_end_batch;
    u32 media_picker_paint_first_batch, media_picker_paint_end_batch;
    u32 media_picker_foreground_first_batch;
    u32 media_picker_media_first_batch, media_picker_media_end_batch;
    u32 media_picker_text_first_batch, media_picker_text_end_batch;
    // Half-open ranges isolate only PopupScene, excluding reaction/image viewers.
    u32 popup_paint_first_batch, popup_paint_end_batch;
    u32 popup_scene_media_first_batch, popup_scene_media_end_batch;
    u32 popup_text_first_batch, popup_text_end_batch;
    // The popup menu's own paint, media and text inside those ranges (the reaction viewer follows it). It draws
    // after the popup layer's other surfaces, their media and text included: a menu over the Go Live dialog or a
    // popout covers their pictures.
    u32 popup_menu_paint_first_batch, popup_menu_media_first_batch, popup_menu_text_first_batch;
    // Server tag popout with a banner picture: its card and banner paint, the
    // banner media, then its foreground (icon ring, chips) under the icon.
    u32 guild_card_foreground_first_batch, guild_card_banner_media_end_batch;
    // Popup paint that draws over the popup layer's media (a server tag popout's game markers), from here to the
    // theme editor's paint; ~0u without any.
    u32 popup_overlay_paint_first_batch;
    // Settings page stays outside its optional choice popup's ranges.
    u32 settings_choice_paint_first_batch, settings_choice_paint_end_batch;
    u32 settings_choice_media_first_batch, settings_choice_media_end_batch;
    u32 settings_choice_text_first_batch, settings_choice_text_end_batch;
    u32 theme_editor_paint_first_batch, theme_editor_paint_end_batch;
    // Quick switcher status dots: drawn over its avatar media, faded and
    // scaled with the popup layer.
    u32 quick_switcher_status_first_batch, quick_switcher_status_end_batch;
    u32 theme_editor_text_first_batch, theme_editor_text_end_batch;
    // Settings avatar rows (My account card): media over the page's initials.
    u32 settings_page_media_first_batch, settings_page_media_end_batch;
    // Profile editor overlays on a settings page: the live preview card (a
    // ProfileScene in preview presentation) and its modal dialog (image crop,
    // collectible picker). Each draws paint, media, foreground, then text.
    const ProfileScene* settings_profile_preview;
    // The Plugins, Themes and Effects pages (UiStoreScene): drawn in the profile preview's slot and its
    // dialog's, since only one of the two is ever on screen.
    const UiStoreScene* settings_store;
    const UiProfileDialogScene* settings_profile_dialog;
    // The Server Profile settings page's live preview: a guild card pinned in the page's aside, drawn in the
    // profile preview's slot (with the marks over the page's grid cells).
    const UiGuildCardScene* settings_guild_preview;
    // The selected channel's topic (ui/shell/channel_topic.hpp): a text command of its text or line takes its
    // semantics, and its custom emoji draw within that command's clip (channel_topic_clip, set as it lays out).
    const UiChannelTopicText* channel_topic;
    UiRect channel_topic_clip;
    u32 settings_preview_paint_first_batch, settings_preview_foreground_first_batch,
        settings_preview_paint_end_batch;
    u32 settings_preview_media_first_batch, settings_preview_effect_media_first_batch,
        settings_preview_media_end_batch;
    u32 settings_preview_controls_first_batch;
    u32 settings_preview_text_first_batch, settings_preview_text_end_batch;
    u32 settings_dialog_paint_first_batch, settings_dialog_foreground_first_batch,
        settings_dialog_paint_end_batch;
    u32 settings_dialog_media_first_batch, settings_dialog_media_end_batch;
    u32 settings_dialog_text_first_batch, settings_dialog_text_end_batch;
    // Modal settings: dialog batches drawn with the entrance transform over the
    // scrim, above an offscreen render of the live shell. The shell is drawn
    // again only when its stamp (content, theme, size) changes.
    u32 settings_modal_paint_first_batch;
    float settings_modal_progress;
    GpuTexture* settings_backdrop;
    GpuSrv* settings_backdrop_view;
    GpuRtv* settings_backdrop_target;
    GpuBuffer* settings_backdrop_quad;
    u32 settings_backdrop_width, settings_backdrop_height;
    // The shell stamp the backdrop was last drawn (or rejected) for, and the
    // media it drew: a new frame of any of them (GIF, animated emoji or
    // avatar) redraws the backdrop at that animation's own cadence.
    RendererPresentationStamp settings_backdrop_stamp;
    u32 settings_backdrop_renders, settings_backdrop_media_count;
    MediaAtlasHandle settings_backdrop_media[kRendererMediaQuadCapacity];
    u8 settings_backdrop_media_domain[kRendererMediaQuadCapacity];
    // Frozen: the backdrop holds the sign-in screen settings opened over, so
    // it is never redrawn from the (signed-out, empty) shell.
    bool settings_backdrop_valid, settings_backdrop_frozen;
    // Layer transform currently bound while drawing; scissors follow it.
    float draw_layer_scale, draw_layer_origin_x, draw_layer_origin_y, draw_layer_shift_x, draw_layer_shift_y;
    // Entrance and exit poses by RendererLayerSurface, identity (scale 1) when settled.
    RendererLayerTransform layer_transform[static_cast<u32>(RendererLayerSurface::count)];
#if defined(MAICORD_TOUCH_SHELL)
    // The touch shell's page transition (renderer_set_stack_pose), all 0 at rest, and its scrim's one-quad buffer.
    // stack_backdrop: the lower page is the frozen shell under the settings scene or the search page.
    float stack_under_shift, stack_over_shift, stack_split, stack_scrim;
    float stack_fixed; // the DIPs at the left that stay as laid out (Home beside the pages)
    GpuBuffer* stack_scrim_quad;
    bool stack_backdrop;
    // Discord's modal and slide (renderer_set_stack_layers): the lower page spans the screen under the upper one
    // (stack_overlap), which stands stack_rise of the height lower; the pages' opacities; the page drawn as the copy
    // of the page at rest (stack_ghost: 1 the lower, 2 the upper), and the copy (its target, view and quad) holding
    // the transition stack_ghost_serial.
    float stack_rise, stack_under_alpha, stack_over_alpha;
    bool stack_overlap;
    u8 stack_ghost;
    u32 stack_ghost_serial, stack_ghost_drawn;
    GpuTexture* stack_ghost_texture;
    GpuSrv* stack_ghost_view;
    GpuRtv* stack_ghost_target;
    GpuBuffer* stack_ghost_quad;
    u32 stack_ghost_width, stack_ghost_height;
    // The call scene's batches (from overlay_paint_first_batch, its media, its foreground): a floating call tile
    // draws apart from the sliding pages, where it floats (renderer_draw's stack passes).
    u32 call_paint_end_batch, call_media_first_batch, call_media_end_batch;
    u32 call_foreground_first_batch, call_foreground_end_batch;
    // The touch shell's stretch overscroll (renderer_set_stretch) and swiped row (renderer_set_row_shift) on the
    // scrolling content (stretch_pose.hpp); the GPU copies hold stretch_drawn of stretch_serial.
    RendererStretchPose stretch;
    u32 stretch_serial, stretch_drawn;
    // A bottom sheet's offset below its laid-out place, DIPs, on `sheet_surface`, and the opacity of the black scrim
    // under it (renderer_set_sheet_pose); a popout's sheet: its container, and the card's offset to its place in it
    // (renderer_set_sheet_card; empty: the sheet is a menu or the picker).
    float sheet_shift, sheet_scrim;
    RendererLayerSurface sheet_surface;
    UiRect sheet_container;
    float sheet_dx, sheet_dy;
    // The chat page's riders on the expression keyboard while it moves (renderer_set_lift_pose): the column under the
    // page's header (DIPs), the laid-out top of what rides on the keyboard (the composer, under the message list), and
    // the DIPs they draw higher than laid out; lift_list: the list keeps its bottom and moves with them. 0 is rest.
    UiRect lift_column;
    float lift_rider_top, lift;
    bool lift_list;
    // Predictive back's scale of the sheet about its bottom edge's middle (renderer_set_sheet_scale; 0 is 1).
    float sheet_scale;
    // A closed sheet's picture sliding out (renderer_capture_sheet_ghost): a copy of `sheet_ghost_rect` (DIPs, where
    // the sheet showed) taken at the end of the frame after the request, drawn `sheet_ghost_shift` DIPs lower over a
    // black scrim at `sheet_ghost_scrim`, above the pages and under every overlay.
    GpuTexture* sheet_ghost;
    GpuSrv* sheet_ghost_view;
    GpuBuffer* sheet_ghost_quad;
    UiRect sheet_ghost_rect;
    float sheet_ghost_shift, sheet_ghost_scrim;
    bool sheet_ghost_capture, sheet_ghost_valid;
    // A text field's selection handles and edit toolbar (renderer_set_touch_selection), over every surface that can
    // hold the field (the pages, Settings, the forms, the popups) and under the in-app notification.
    PaintQuad touch_selection[kUiTouchSelectionQuads];
    u32 touch_selection_count;
    // The screen reader's focus ring (renderer_set_access_focus), over everything; drawn while access_focus_shown.
    PaintQuad access_focus;
    bool access_focus_shown;
#endif
    u32 form_text_first_batch, form_paint_first_batch;
    u32 forum_paint_end_batch, forum_text_end_batch;
    u32 interaction_text_action_bar_revision;
    u32 interaction_text_popup_revision;
    u32 interaction_text_reaction_viewer_revision;
    u32 interaction_text_form_revision;
    u32 interaction_text_forum_form_revision;
    u32 stale_interaction_text_suppressions;
    u32 login_composition_metric_count;
    // The timeline's text selection; resolved against the presentation when message text is built.
    MessageTextSelectionRange message_text_selection;
    u32 uploaded_text_rebuild;
    u32 uploaded_text_quad_count;
    const RendererTextStorage* uploaded_text_storage;
    // Content glyphs [0, text_stable_quads) are unchanged since the text
    // rebuild numbered text_stable_serial: the shell (or, after an
    // overlay-only rebuild, the shell and messages). An upload leaves them
    // where the glyph ring already holds them and writes only the rest.
    u32 text_stable_quads, text_stable_serial, text_shell_serial, text_message_serial;
    // The message glyphs were rastered from projection build text_message_builds,
    // which had then scrolled text_message_shift_base DIPs; scroll steps since
    // moved them text_message_shift_px device pixels. Shiftable when no message
    // batch carries effects and each draws under the viewport scissor or under
    // the clip of one command (a glyph crossed it): text_message_clipped holds
    // those batches, by index after the shell's, and their commands.
    u32 text_message_builds;
    i32 text_message_shift_px;
    float text_message_shift_base;
    bool text_message_shiftable;
    u8 text_message_clipped_count;
    static constexpr u32 kTextMessageClippedBatches = 8;
    struct {
        u16 batch, command;
    } text_message_clipped[kTextMessageClippedBatches];
    // Scroll positions of the shell's lists when the shell was last rastered.
    u64 text_shell_scroll_key;
    // The channel list's part of it: unchanged while only the members moved.
    u64 text_shell_navigation_scroll_key;
    // The uploaded stream in the instance ring: [0, uploaded_text_prefix) from glyph instance prefix_base (written by
    // text rebuild prefix_serial in ring epoch prefix_epoch), the remainder from instance suffix_base (written in ring
    // epoch uploaded_text_epoch).
    u32 uploaded_text_prefix, uploaded_text_prefix_base, uploaded_text_suffix_base;
    u32 uploaded_text_prefix_serial, uploaded_text_prefix_epoch, uploaded_text_epoch;
    // The paint and media instances in the ring start at instance paint_ring_base (media_ring_base) and were written in
    // ring epoch paint_ring_epoch (media_ring_epoch). instance_ring_epoch counts the ring's discards: a stream written
    // in another epoch is no longer in the ring.
    u32 paint_ring_base, paint_ring_epoch, media_ring_base, media_ring_epoch, instance_ring_epoch;
    // Window caption drawn above the content (renderer_set_caption_height).
    RendererCaption* caption;
#if defined(__ANDROID__)
    // No caption: the activity's window is full screen (src/app/shell/caption.hpp).
    static constexpr u32 caption_height = 0;
#else
    u32 caption_height;
#endif
    // Rows above the content in the bound target: caption_height for the swap
    // chain, zero for offscreen targets that hold only content.
    u32 target_origin_y;
    bool has_presented;
    bool present_required;
    bool present_full;
    bool previous_buffer_damage_valid;
    bool previous_buffer_damage_full;
    bool present_logical_damage_valid;
    bool present_logical_damage_full;
    bool live_resize;
    bool paint_overflow_reported;
    bool login_visible;
    bool login_qr_ready;
    bool login_caret_visible;
    bool begin_frame_permit;
    // A frame only pictures asked for (an animation advanced or a picture uploaded: they note their own damage) keeps
    // a held permit when nothing on screen changed. Any other frame presents with its permit even then, so a motion
    // stepping on display frames waits for the display: a held permit starts the loop's next turn at once.
    bool keep_idle_permit;
    bool drawn_media_changed;
    // The main window is not in focus, published by the app: as in the official client (all.css .app-focused), a
    // hovered role gradient holds still.
    bool window_inactive;
    u32 interaction_text_active_mask;
    LoginStatus login_status;
    // A removal or reset was seen; recovery clears it and counts a new device.
    bool device_lost;
    // The preview pages and the animation caches went while the window was hidden (renderer_media_maintain), and
    // after them the memory the device held for what was released (Windows).
    bool hidden_media_released;
    bool hidden_memory_returned;
    u32 device_generation;
    // What a recovery re-creates the device from, and the adapter per-GPU records are keyed by.
    NativeWindow window;
    u64 adapter_key;
};
static_assert(offsetof(D3D11Renderer, dpi) < 128);
#if defined(_WIN32) && !defined(MAICORD_TOUCH_SHELL)
static_assert(sizeof(D3D11Renderer) == 128256);
#endif

// Starts hardware device and draw-pipeline creation on a worker at process
// entry; the next renderer_initialize adopts them. Main thread only.
void renderer_prestart() noexcept;
// Joins the worker and releases anything renderer_initialize did not adopt.
void renderer_prestart_cancel() noexcept;
bool renderer_initialize(D3D11Renderer* renderer, const GpuSurfaceDesc& surface) noexcept;
// The surface a window needs: its native handle, client size (at least one pixel each way) and DPI.
inline GpuSurfaceDesc renderer_window_surface(Window window) noexcept {
    const WindowMetrics metrics = window_metrics(window);
    return GpuSurfaceDesc{window_surface_native(window), maximum<u32>(1, metrics.width_px),
                          maximum<u32>(1, metrics.height_px), metrics.dpi == 0 ? 96 : metrics.dpi};
}
bool renderer_resize(D3D11Renderer* renderer, u32 width, u32 height) noexcept;
// The top `height` pixels of the swap chain hold the window caption; width,
// height and every content coordinate exclude them. Before renderer_initialize
// the initial client splits the same way; afterwards follow a change with
// renderer_resize to the new content size. Zero (the default) removes it.
#if !defined(__ANDROID__)
void renderer_set_caption_height(D3D11Renderer* renderer, u32 height) noexcept;
#endif
// Caption state and title (ui_caption_title: text with its glyph or server
// icon) for the next frame. The caption is redrawn, and presented as its own
// dirty rectangle, only when its appearance changes.
bool renderer_set_caption(D3D11Renderer* renderer, const UiCaptionBarState& state,
                          const UiCaptionTitle& title) noexcept;
// The app icon for the caption: `extent` x `extent` premultiplied BGRA, kept
// as one texture until another extent replaces it. Needs renderer_set_caption.
bool renderer_set_caption_icon(D3D11Renderer* renderer, const u32* pixels, u32 extent) noexcept;
// Viewport origin for the bound target; an offscreen content-only replay
// binds zero and restores caption_height.
void renderer_bind_target_origin(D3D11Renderer* renderer, u32 origin_y) noexcept;
// Only sampled presentation state and full-surface damage change. Scene,
// widget, retained paint/text and media generations remain untouched.
// Returns success, including an unchanged valid phase; invalid input fails.
bool renderer_set_background_phase(D3D11Renderer*, float seconds) noexcept;
// The selected package background effect (maicord/sdk/background.hlsli), applied every frame: repaints when
// the package or the user's settings change, and does nothing when neither did. The result carries the
// device's CreatePixelShader failure, or `refused` when the cost probe judged the effect too heavy here;
// renderer.effect.verdict says when the renderer later turned it off. A package selected while another is
// active replaces it.
EffectSelectResult renderer_select_effect(D3D11Renderer*, const BackgroundEffectSpec&,
                                          const EffectSettings&) noexcept;
void renderer_clear_effect(D3D11Renderer*) noexcept;
// The selected package's mc_ambient values (EffectAmbientValue order), as the host eased them this frame. A change
// repaints the window even while the background clock stands still; the pass passes on only declared inputs.
void renderer_set_effect_ambient(D3D11Renderer*, const float (&values)[4]) noexcept;
// The selected package's light adaptation amount (0..1, effect_ambient_sample), as the host eased it this frame;
// a change repaints the window like an ambient value. Anything outside 0..1 reads as 0.
void renderer_set_effect_light(D3D11Renderer*, float amount) noexcept;
// Device loss. renderer_device_lost is true once the device reports a removal or reset (a failed present or
// draw is checked for one; the flag stays until recovery). renderer_recover_device then rebuilds everything
// that lived on the lost device on a new one, on the window's swap chain: the draw pipeline, the glyph, icon and
// media atlases (empty: text rasterizes and media is requested again), the caption, the effect passes and the
// timers. Scenes and bindings stay. The effect that had a frame in flight becomes the effect verdict. False
// leaves the renderer lost; the caller tries again on a later frame.
bool renderer_device_lost(D3D11Renderer* renderer) noexcept;
bool renderer_recover_device(D3D11Renderer* renderer) noexcept;
// Drops every media surface and all media residency (the owners request what is visible again).
void renderer_release_media_surfaces(D3D11Renderer* renderer) noexcept;
// Resize keeps an acquired swap-chain slot. Only a successful Present consumes it.
bool renderer_finish_resize(D3D11Renderer* renderer, u32 width, u32 height) noexcept;
void renderer_set_live_resize(D3D11Renderer* renderer, bool live_resize) noexcept;
void renderer_accept_begin_frame(D3D11Renderer* renderer) noexcept;
bool renderer_present(D3D11Renderer* renderer, const Theme& theme) noexcept;
bool renderer_bind_ui_scene(D3D11Renderer* renderer, const UiScene* scene) noexcept;
bool renderer_bind_thread_header(D3D11Renderer* renderer, const UiThreadHeader* header) noexcept;
void renderer_bind_thread_browser_scene(D3D11Renderer* renderer, UiThreadBrowserScene* scene) noexcept;
// Null scene: no content page.
void renderer_bind_content_page(D3D11Renderer* renderer, const UiStoreScene* scene, u64 row) noexcept;
bool renderer_bind_audio_scene(D3D11Renderer* renderer, const UiAudioScene* scene) noexcept;
bool renderer_bind_poll_scene(D3D11Renderer*, const UiPollScene*) noexcept;
bool renderer_bind_poll_voters_scene(D3D11Renderer*, const UiPollVotersScene*) noexcept;
// Caller owns the manager until unbound. Generational focus and layout changes
// participate in retained presentation invalidation.
void renderer_bind_focus_owner(D3D11Renderer* renderer, const UiWidgetManager* owner) noexcept;
bool renderer_bind_guild_rail_scene(D3D11Renderer* renderer, const GuildRailScene* scene) noexcept;
bool renderer_bind_shell_navigation_scene(D3D11Renderer* renderer,
                                          const ShellNavigationScene* scene) noexcept;
bool renderer_bind_message_scene(D3D11Renderer* renderer, const MessageScene* scene) noexcept;
void renderer_bind_message_action_bar(D3D11Renderer* renderer, const MessageActionBar* bar) noexcept;
bool renderer_bind_message_composer_scene(D3D11Renderer* renderer,
                                          const MessageComposerScene* scene) noexcept;
bool renderer_bind_member_list_scene(D3D11Renderer* renderer, const MemberListScene* scene) noexcept;
// The scene is not null; once bound, a popup scene stays bound (a closed one draws nothing).
bool renderer_bind_popup_scene(D3D11Renderer* renderer, const PopupScene* scene) noexcept;
void renderer_bind_forum_form(D3D11Renderer* renderer, ForumPostSurface* surface) noexcept;
void renderer_bind_text_form(D3D11Renderer* renderer, TextFormSurface* surface) noexcept;
// Model-free login confirmations prepare this lazy text bank before measuring,
// then refresh the current login view before rasterization. Detach the form
// before releasing; ordinary login never allocates this storage.
bool renderer_prepare_login_form_text(D3D11Renderer* renderer) noexcept;
void renderer_release_login_form_text(D3D11Renderer* renderer) noexcept;
void renderer_bind_reaction_viewer(D3D11Renderer* renderer, const ReactionViewer* viewer) noexcept;
bool renderer_measure_message_composer(D3D11Renderer* renderer, float* preferred_height) noexcept;
bool renderer_bind_message_text_presentation(D3D11Renderer* renderer,
                                             const MessageTextPresentation* presentation) noexcept;
void renderer_unbind_message_text_presentation(D3D11Renderer* renderer) noexcept;
bool renderer_bind_search_message_text_presentation(D3D11Renderer*, const MessageTextPresentation*,
                                                    const UserStore*, UiTextMeasureCache*) noexcept;
void renderer_unbind_search_message_text_presentation(D3D11Renderer*) noexcept;
bool renderer_set_login_view(D3D11Renderer* renderer, const LoginScene* scene,
                             const LoginView& view, const Theme& theme) noexcept;
bool renderer_login_edit_hit_test(const D3D11Renderer& renderer, const UiRect& text_rectangle,
                                  Utf8View visible_text, i32 client_x_pixels, i32 client_y_pixels,
                                  u32* codepoint) noexcept;
bool renderer_message_composer_edit_hit_test(const D3D11Renderer& renderer, i32 client_x_pixels,
                                             i32 client_y_pixels, u32* model_byte_offset) noexcept;
bool renderer_message_composer_edit_move_vertical(const D3D11Renderer& renderer, bool down,
                                                  u32* model_byte_offset) noexcept;
void renderer_set_login_caret_visible(D3D11Renderer* renderer, bool visible) noexcept;
bool renderer_message_view_hit_test(const D3D11Renderer& renderer, i32 client_x_pixels,
                                    i32 client_y_pixels) noexcept;
bool renderer_guild_rail_hit_test(const D3D11Renderer& renderer, i32 client_x_pixels,
                                  i32 client_y_pixels) noexcept;
RendererNavigationHit renderer_navigation_hit_test(const D3D11Renderer& renderer, i32 client_x_pixels,
                                                   i32 client_y_pixels) noexcept;
void renderer_bind_navigation_view(D3D11Renderer* renderer, const ChatStateStore* state,
                                const UserStore* users, const NavigationView* view) noexcept;
bool renderer_bind_media_atlas(D3D11Renderer* renderer, MediaAtlas* atlas) noexcept;
// UI thread, every loop turn (cheap when nothing is due): records time for
// the atlases' recency windows and runs their idle trims (shrink/compact the
// media atlases, release unused disposal backups and idle frame caches).
// True when a surface changed; retained quads refresh their UVs at the next paint.
bool renderer_media_maintain(D3D11Renderer* renderer, u64 now_ms) noexcept;
// Earliest pending idle trim (0: none), for the scheduler's wait timeout.
u64 renderer_media_next_trim_ms(const D3D11Renderer& renderer) noexcept;
// UI thread, every loop turn: whether the window is shown. kHiddenMediaReleaseMs after it was hidden,
// renderer_media_maintain releases the preview pages and the animation caches (the owners request what shows again
// when the window returns); on Android it also lets the GPU driver return their memory.
void renderer_set_shown(D3D11Renderer* renderer, bool shown, u64 now_ms) noexcept;
// True once after an idle trim moved or shrank the glyph atlas: every retained
// glyph quad is stale, so the caller rebuilds text and repaints.
bool renderer_glyph_atlas_take_stale(D3D11Renderer* renderer) noexcept;
#if defined(MAICORD_TOUCH_SHELL)
// True once a build draws more colour glyphs (emoji) than the last one (the budget allows more, or a decode finished):
// the host draws a frame, whose interaction text check builds again. glyph_text.color_waiting says the last build left
// new ones for later builds.
bool renderer_color_glyphs_due(const D3D11Renderer& renderer) noexcept;
#if defined(__ANDROID__)
// The upload time of decoded emoji the next text builds may spend (kRendererColorUploadMovingNs or RestNs).
void renderer_set_color_upload_budget(D3D11Renderer* renderer, u64 budget_ns) noexcept;
// The grid's fling came to rest: the emoji it prefetched become plain requests.
void renderer_end_color_prefetch(D3D11Renderer* renderer) noexcept;
// The glyph atlas pages backed ahead of use (d3d11_glyph_text_prewarm_pages); false until the surfaces exist.
bool renderer_prewarm_glyph_pages(D3D11Renderer* renderer, u32 pages) noexcept;
// Decodes ahead the colour emoji `glyphs`, drawn as `style_flags` text in cells width x height DIPs: a fling's landing
// rows, before any build asks for them. Each call starts a new prefetch that replaces the last.
void renderer_prefetch_color_emoji(D3D11Renderer* renderer, ConstSlice<Utf8View> glyphs, u32 style_flags,
                                   float width, float height) noexcept;
#endif
#endif
// Paint programs compiled by the account module's media worker.
MediaAtlasGpuResult renderer_upload_regional_flag(D3D11Renderer* renderer, MediaAssetKey key,
                                                  const ColrPaintProgram& program) noexcept;
MediaAtlasGpuResult renderer_upload_lottie_program(D3D11Renderer* renderer, MediaAssetKey key,
                                                   const ColrPaintProgram& program) noexcept;
// maximum_extent applies to call video keys only (0: native picture).
MediaAtlasGpuResult renderer_present_video_frame(D3D11Renderer* renderer, MediaAssetKey key,
                                                 const GpuVideoFrame& frame, u32 maximum_extent = 0) noexcept;
bool renderer_bind_preview_media_atlas(D3D11Renderer* renderer, MediaAtlas* atlas) noexcept;
// Copies one resident media allocation to straight RGBA8 rows (Copy image).
bool renderer_read_media_rgba(D3D11Renderer* renderer, MediaAssetKey key, Slice<u8> rgba, u32* width,
                              u32* height) noexcept;
// image_palette of one resident media allocation, read back from the GPU (a stall: callers keep the result):
// writes up to kImagePaletteColors colours and returns how many; 0 while `key` is not resident or when the read
// fails.
u32 renderer_media_palette(D3D11Renderer* renderer, MediaAssetKey key, u32* colors) noexcept;
// A picked local picture as its crop draws it, `size` pixels square: the crop rectangle in the
// source's pixels (source_width wide, before rotation) and the clockwise turn (0, 90, 180, 270).
struct RendererPaletteCrop {
    u32 x, y, width, height, source_width, size;
    u16 rotation;
};
// image_palette of that drawn crop; 0 while the picture is not resident or when the read fails.
u32 renderer_media_crop_palette(D3D11Renderer* renderer, MediaAssetKey key, const RendererPaletteCrop& crop,
                                u32* colors) noexcept;
// The first colour of image_palette of one resident media allocation, read back from the GPU (a stall: callers
// keep the result). False while `key` is not resident or when the read fails.
bool renderer_media_dominant_color(D3D11Renderer* renderer, MediaAssetKey key, u32* rgb) noexcept;
void renderer_unbind_media_atlas(D3D11Renderer* renderer) noexcept;
MediaAtlasGpuResult renderer_upload_media_straight_rgba8(D3D11Renderer* renderer, MediaAssetKey key,
                                                         u16 width, u16 height, u32 row_pitch,
                                                         ConstSlice<u8> straight_rgba8) noexcept;
bool renderer_capture_animation_frame(D3D11Renderer* renderer,
                                      const AnimationFrameCacheDescriptor& descriptor) noexcept;
bool renderer_restore_animation_frame(D3D11Renderer* renderer, const AnimationFrameCacheKey& key,
                                      AnimationFrameCacheResult* result) noexcept;
bool renderer_materialize_animation_frame(D3D11Renderer* renderer, MediaAssetKey key) noexcept;
// Whether the frame last built draws the resident picture of `key`. A picture outside its clip has no quad (the
// renderer culls it) even when its row is on screen.
bool renderer_media_drawn(D3D11Renderer* renderer, const MediaAssetKey& key) noexcept;
MediaAtlasGpuResult renderer_upload_png_scanlines(D3D11Renderer* renderer, MediaAssetKey key,
                                                  const PngImage& image,
                                                  ConstSlice<u8> reconstructed_scanlines) noexcept;
MediaAtlasGpuResult renderer_upload_jpeg(D3D11Renderer* renderer, MediaAssetKey key, const JpegImage& image,
                                         const JpegCoefficientWorkspace& coefficients) noexcept;
MediaAtlasGpuResult renderer_begin_apng(D3D11Renderer* renderer, MediaAssetKey key, u16 canvas_width,
                                        u16 canvas_height, const ApngFrame& frame,
                                        const PngImage& frame_image,
                                        ConstSlice<u8> reconstructed_scanlines) noexcept;
MediaAtlasGpuResult renderer_advance_apng(D3D11Renderer* renderer, MediaAssetKey key,
                                          const ApngFrame& previous_frame, const ApngFrame& frame,
                                          const PngImage& frame_image,
                                          ConstSlice<u8> reconstructed_scanlines) noexcept;
MediaAtlasGpuResult renderer_begin_gif(D3D11Renderer* renderer, MediaAssetKey key, u16 canvas_width,
                                       u16 canvas_height, const GifFrame& frame, const GifPalette& palette,
                                       ConstSlice<u8> indices) noexcept;
MediaAtlasGpuResult renderer_advance_gif(D3D11Renderer* renderer, MediaAssetKey key,
                                         const GifFrame& previous_frame, const GifFrame& frame,
                                         const GifPalette& palette, ConstSlice<u8> indices) noexcept;
MediaAtlasGpuResult renderer_begin_animated_webp(D3D11Renderer* renderer, MediaAssetKey key,
                                                 u16 canvas_width, u16 canvas_height, u32 background_rgba,
                                                 const AnimatedWebpFrame& frame,
                                                 ConstSlice<u8> straight_rgba8) noexcept;
MediaAtlasGpuResult renderer_advance_animated_webp(D3D11Renderer* renderer, MediaAssetKey key,
                                                   u32 background_rgba,
                                                   const AnimatedWebpFrame& previous_frame,
                                                   const AnimatedWebpFrame& frame,
                                                   ConstSlice<u8> straight_rgba8) noexcept;
MediaAtlasGpuResult renderer_begin_animated_webp_vp8(
    D3D11Renderer* renderer, MediaAssetKey key, u16 canvas_width, u16 canvas_height, u32 background_rgba,
    const AnimatedWebpFrame& animation_frame, const Vp8Keyframe& vp8_frame, const Vp8ControlHeader& header,
    const Vp8ModeWorkspace& modes, const Vp8CoefficientWorkspace& coefficients,
    ConstSlice<u8> alpha) noexcept;
MediaAtlasGpuResult renderer_advance_animated_webp_vp8(
    D3D11Renderer* renderer, MediaAssetKey key, u32 background_rgba,
    const AnimatedWebpFrame& previous_frame, const AnimatedWebpFrame& animation_frame,
    const Vp8Keyframe& vp8_frame, const Vp8ControlHeader& header, const Vp8ModeWorkspace& modes,
    const Vp8CoefficientWorkspace& coefficients, ConstSlice<u8> alpha) noexcept;
// Whether lossy WebP decodes on this renderer's GPU (the renderer_*_vp8 calls); otherwise the media pipeline decodes
// it on the CPU into RGBA8 and no VP8 shader is ever made. Every Direct3D 11 device qualifies; an OpenGL ES device
// must pass media_atlas_gpu_vp8_supported (render/media/atlas_gpu.hpp).
#if defined(_WIN32)
constexpr bool renderer_vp8_gpu(const D3D11Renderer&) noexcept { return true; }
#else
bool renderer_vp8_gpu(const D3D11Renderer& renderer) noexcept;
#endif
MediaAtlasGpuResult renderer_reconstruct_vp8_keyframe(D3D11Renderer* renderer, const Vp8Keyframe& frame,
                                                      const Vp8ModeWorkspace& modes,
                                                      const Vp8CoefficientWorkspace& coefficients) noexcept;
MediaAtlasGpuResult renderer_filter_vp8_keyframe(D3D11Renderer* renderer, const Vp8Keyframe& frame,
                                                 const Vp8ControlHeader& header,
                                                 const Vp8ModeWorkspace& modes,
                                                 const Vp8CoefficientWorkspace& coefficients) noexcept;
MediaAtlasGpuResult renderer_upload_vp8_keyframe(D3D11Renderer* renderer, MediaAssetKey key,
                                                 const Vp8Keyframe& frame, const Vp8ControlHeader& header,
                                                 const Vp8ModeWorkspace& modes,
                                                 const Vp8CoefficientWorkspace& coefficients,
                                                 ConstSlice<u8> alpha) noexcept;
void renderer_unbind_navigation_view(D3D11Renderer* renderer) noexcept;
bool renderer_bind_text_storage(D3D11Renderer* renderer, RendererTextStorage* storage) noexcept;
void renderer_unbind_text_storage(D3D11Renderer* renderer) noexcept;
TextSystem renderer_text_system(D3D11Renderer*, UiTextFace) noexcept;
// Cold UI-thread transaction. A failed prepare/commit preserves active resources.
// Prepared candidates own resources until commit or explicit discard; no copying.
bool renderer_prepare_typography(D3D11Renderer*, const UiThemeTypography&,
                                 RendererTypographyCandidate*) noexcept;
bool renderer_commit_typography(D3D11Renderer*, RendererTypographyCandidate*) noexcept;
void renderer_discard_typography(RendererTypographyCandidate*) noexcept;
// Shutdown-only: called after the glyph TextSystem has released its policy borrow.
void renderer_release_typography(D3D11Renderer*) noexcept;
u32 renderer_typography_revision(const D3D11Renderer&) noexcept;
inline constexpr u16 renderer_text_measure_revision(const D3D11Renderer& renderer) noexcept {
    return renderer.text_measure_revision ? renderer.text_measure_revision : 1;
}
bool renderer_text_measure_backend(void* context, const UiTextMeasureRequest& request,
                                   UiTextMeasureValue* value) noexcept;
// A text build without measure failures ends the failure run: each later failure logs again.
void renderer_text_measure_failures_settled() noexcept;
bool renderer_rebuild_content_text(D3D11Renderer* renderer, const Theme& theme) noexcept;
// Synchronize retained interaction glyphs after the host's final surface
// publication. Unchanged account frames and standalone login text stay cheap.
bool renderer_refresh_interaction_text(D3D11Renderer* renderer, const Theme& theme) noexcept;
// Replays the shell and overlay text of the bound account surfaces (not the
// standalone login card or message bodies) through consume, without drawing.
// Accessibility names text by its owner widget.
void renderer_project_accessible_text(D3D11Renderer* renderer, const Theme& theme, UiTextConsumeFunction consume,
                                      void* context) noexcept;
bool renderer_rebuild_shell_text(D3D11Renderer* renderer, const Theme& theme) noexcept;
MessageTextHit renderer_content_hit_test(const D3D11Renderer& renderer, i32 client_x_pixels,
                                         i32 client_y_pixels) noexcept;
MessagePositionHit renderer_message_text_position_hit_test(D3D11Renderer& renderer,
                                                           i32 client_x_pixels,
                                                           i32 client_y_pixels) noexcept;
// Where a held selection drag at a point lands: the text under it or else the nearest visible message text, the
// point first brought into the message view (a drag past its edge reaches the first or last visible line).
MessagePositionHit renderer_message_text_drag_hit_test(D3D11Renderer& renderer, i32 client_x_pixels,
                                                       i32 client_y_pixels) noexcept;
// The emoji under a DIP point in the visible message timeline's body text.
MessageEmojiHit renderer_message_emoji_hit_test(D3D11Renderer& renderer, float x, float y) noexcept;
// The "(edited)" label under a DIP point: its message and revision, the edit time and the visible part of its
// rectangle. A timeline label counts inside the message view, a search result's inside the results list.
struct RendererEditedLabelHit {
    u64 message_id;
    u64 edited_unix_seconds;
    UiRect rectangle;
    u32 message_revision;
    bool search;
    bool valid;
};
RendererEditedLabelHit renderer_edited_label_hit_test(const D3D11Renderer& renderer, float x, float y) noexcept;
// Shows a text selection over the timeline (an empty range shows none).
void renderer_set_message_text_selection(D3D11Renderer* renderer, const MessageTextSelectionRange& range) noexcept;
void renderer_clear_message_text_selection(D3D11Renderer* renderer) noexcept;
void renderer_set_dpi(D3D11Renderer* renderer, u32 dpi) noexcept;
void renderer_shutdown(D3D11Renderer* renderer) noexcept;
void renderer_bind_theme_editor_scene(D3D11Renderer*, const UiThemeEditorScene*) noexcept;
void renderer_bind_settings_scene(D3D11Renderer* renderer, const UiSettingsScene* scene) noexcept;
void renderer_release_settings_backdrop(D3D11Renderer* renderer) noexcept;
#if defined(MAICORD_TOUCH_SHELL)
// Releases the frozen shell once nothing shows it: a touch screen's settings pages are opaque, so it is needed only
// while a page slides over the shell (renderer_set_stack_pose's backdrop), and a slide that wants it again redraws it.
// The same for the copy a settings slide draws (renderer_set_stack_layers' ghost): released once no slide wants it.
void renderer_trim_settings_backdrop(D3D11Renderer* renderer) noexcept;
#endif
// True while a modal or dialog needs the shell beneath it redrawn: it was
// never drawn, or the shell, theme or size changed since.
bool renderer_settings_backdrop_stale(D3D11Renderer* renderer, const Theme& theme) noexcept;
// Draws the shell offscreen as it would appear with no modal, then restores
// the modal's text. A shell that cannot draw yet leaves the previous image
// (or a flat base) and returns true; false only when the modal text fails.
bool renderer_refresh_settings_backdrop(D3D11Renderer* renderer, const Theme& theme) noexcept;
// Draws the visible sign-in screen into the backdrop and freezes it there, so
// Settings opened before sign-in enters over it. Call before hiding the
// sign-in view; the next settings binding keeps it.
bool renderer_freeze_login_backdrop(D3D11Renderer* renderer, const Theme& theme) noexcept;
// Keeps the media the backdrop was drawn from resident while it is in use.
// Call after each visibility epoch begins on a frame that draws the modal
// stream: those frames pin only the modal's own media.
void renderer_pin_settings_backdrop_media(D3D11Renderer* renderer) noexcept;
void renderer_bind_friends_scene(D3D11Renderer* renderer, const UiFriendsScene* scene) noexcept;
void renderer_bind_friends_requests_scene(D3D11Renderer* renderer, const UiFriendsScene* scene) noexcept;

} // namespace maicord
