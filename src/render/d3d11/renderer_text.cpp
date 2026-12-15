#include "renderer_text_internal.hpp"
#include "maicord/ui/text/native_text_candidate.hpp"
#include "maicord/render/effects/colr_paint.hpp"
#include "../text/picker_glyph_cache.hpp"
#include "../text/shaped_text_cache.hpp"
#include "maicord/model/guild/member_store.hpp"
#include "maicord/ui/theme/role_color.hpp"
#include "maicord/ui/chat/messages/text_presentation.hpp"
#include "maicord/model/user/private_channel_store.hpp"
#include "maicord/render/media/inline_media.hpp"
#include "maicord/ui/chat/threads/header.hpp"
#include "renderer_edit.hpp"
#include "maicord/render/d3d11/renderer_presentation.hpp"
#include "renderer_login_form.hpp"
#include "maicord/core/data_path.hpp"
#include "maicord/os/file.hpp"
#include "maicord/platform/font/default_fonts.hpp"
#include "maicord/core/scratch_pages.hpp"
#include "maicord/core/log_event.hpp"
#include "maicord/core/time.hpp"

namespace maicord {
struct RendererTypographyOwner {
    TextSystem system{};
    TextSystemTypography policy{};
    u32 native_code_format{};
    // The interface's per-face formats at the chat size (Text size in chat), made when chat text first asks. They live
    // with the owner: its text context made them, and a new owner starts without.
    u32 native_chat_faces[static_cast<u32>(UiTextFace::count)]{};
};
namespace renderer_text_detail {

// A text build's colour jobs (3 KiB), off the stack (no stack probe); every scope resets them, so no exit destructor.
[[clang::no_destroy]] static constinit ColrPaintBatch g_color_batch{nullptr};
struct TextRasterScope {
    D3D11GlyphTextOwner& owner;
    ColrPaintBatch* previous;
    explicit TextRasterScope(D3D11Renderer& renderer) noexcept
        : owner(renderer.glyph_text), previous(owner.color_batch) {
        if (previous) previous->reset();
        g_color_batch.context = renderer.graphics.context;
        owner.color_batch = &g_color_batch;
    }
    ~TextRasterScope() noexcept {
        g_color_batch.reset();
        owner.color_batch = previous;
    }
};

// Out of line, like resolve_role_effect: the glyph append compiles for speed and calls both only for mentions.
__declspec(noinline) bool resolve_mention_color(const D3D11Renderer* renderer, u64 message_id,
                                                MessageMarkdownSemanticKind kind, u64 target, Color* color) noexcept {
    const bool user = kind == MessageMarkdownSemanticKind::user_mention;
    // Message id zero is the composer: its projected role spans carry colours.
    if (message_id == 0 && renderer->message_composer_scene) {
        const auto& composer = *renderer->message_composer_scene;
        for (u32 index = 0; !user && composer.projection_spans && index < composer.projection_span_count; ++index) {
            const auto& span = composer.projection_spans[index];
            if (span.kind == MessageComposerProjectionKind::role && span.target == target && span.color) {
                *color = color_from_rgb24(span.color);
                return true;
            }
        }
        return false;
    }
    if (!renderer->chat_state || !renderer->message_scene || !renderer->message_scene->timeline ||
        !renderer->message_scene->timeline->store || message_id == 0)
        return false;
    const MessageStoreResult found =
        message_store_find(*renderer->message_scene->timeline->store, message_id);
    const MessageRecord* message =
        found.ok() ? message_store_resolve(*renderer->message_scene->timeline->store, found.handle)
                   : nullptr;
    const ChannelRecord* channel =
        message ? chat_state_store_find_channel(*renderer->chat_state, message->channel_id) : nullptr;
    if (user) {
        // "Role colors everywhere": a mention takes the member's colour role.
        const GuildMemberStore* members = renderer->message_text ? renderer->message_text->guild_members : nullptr;
        const GuildMemberRecord* member =
            members && channel && channel->guild_id != 0 && renderer->message_scene->display.role_colors
                ? guild_member_store_find(*members, channel->guild_id, target)
                : nullptr;
        if (!member || member->role_color == 0) return false;
        *color = color_from_rgb24(member->role_color);
        return true;
    }
    const RoleRecord* role =
        channel && channel->guild_id != 0
            ? chat_state_store_find_role(*renderer->chat_state, channel->guild_id, target)
            : nullptr;
    if (!role || role->color == 0) return false;
    *color = color_from_rgb24(role->color);
    return true;
}

// A still role-gradient material for part of a command (a role mention, a reply's author) from `left`: its slot
// plus one, or 0 when the gradient is not drawn or the table is full.
u32 role_gradient_material(D3D11Renderer* renderer, const UiTextEffect& effect, float left, float top) noexcept {
    if (effect.kind != kUiTextEffectRoleGradient || !effect.count || renderer->text_effect_count >= kTextEffectCapacity)
        return 0;
    const u32 slot = renderer->text_effect_count++;
    auto& material = renderer->text_effects.materials[slot];
    renderer->text_effect_uploaded_count = 0;
    reset_value(&material);
    material.left = left;
    material.width = 1;
    material.kind = effect.kind;
    material.count = effect.count;
    material.reserved[2] = top;
    renderer->text_effect_bounds[slot] = {left, top, left, top};
    for (u32 i = 0; i < effect.count; ++i) material.colors[i] = color_from_rgb24(effect.colors[i]);
    return slot + 1;
}

// The guild of the message's channel when its names take role colours ("In names") in the timeline; 0 otherwise.
u64 role_gradient_guild(const D3D11Renderer& renderer, u64 message_id, const MessageRecord** message) noexcept {
    const auto* scene = renderer.message_scene;
    if (!renderer.chat_state || !scene || !scene->timeline || !scene->timeline->store || !message_id ||
        scene->display.role_style != kMessageRoleColorsOnNames)
        return 0;
    const MessageStoreResult found = message_store_find(*scene->timeline->store, message_id);
    *message = found.ok() ? message_store_resolve(*scene->timeline->store, found.handle) : nullptr;
    const auto* channel = *message ? chat_state_store_find_channel(*renderer.chat_state, (*message)->channel_id)
                                   : nullptr;
    return channel ? channel->guild_id : 0;
}

__declspec(noinline) u32 resolve_role_effect(D3D11Renderer* renderer, const Theme& theme, u64 message_id, u64 role_id,
                                             float left, float top) noexcept {
    const MessageRecord* message = nullptr;
    const u64 guild_id = role_gradient_guild(*renderer, message_id, &message);
    const auto* role = guild_id ? chat_state_store_find_role(*renderer->chat_state, guild_id, role_id) : nullptr;
    return role ? role_gradient_material(renderer, ui_role_gradient_effect(theme, *renderer->chat_state, *role),
                                         left, top)
                : 0;
}

u32 reply_author_role_effect(D3D11Renderer* renderer, const Theme& theme, const MessageTextCommand& command) noexcept {
    const MessageRecord* message = nullptr;
    const u64 guild_id =
        command.inline_role_color.alpha > 0 ? role_gradient_guild(*renderer, command.message_id, &message) : 0;
    const auto& scene = *renderer->message_scene;
    const auto* row = guild_id && command.owner_manager == &scene.widgets
                          ? message_scene_resolve(scene, command.owner_handle)
                          : nullptr;
    if (!row || !renderer->message_text || !renderer->message_text->guild_members) return 0;
    // The inline role-coloured name of a reply line is the quoted author's; a compact row's is its own author's.
    u64 author = 0;
    if (ui_widget_handle_equal(row->reply, command.owner_handle) && scene.timeline->rich_store) {
        const auto* rich = message_rich_store_find(*scene.timeline->rich_store, message->id);
        author = rich && rich->message_revision == message->revision ? message_rich_header_user(*rich) : 0;
    } else if (scene.display.compact && ui_widget_handle_equal(row->content, command.owner_handle)) {
        author = message->author_id;
    }
    const auto* member =
        author ? guild_member_store_find(*renderer->message_text->guild_members, guild_id, author) : nullptr;
    const auto* role = member && member->color_role_id
                           ? chat_state_store_find_role(*renderer->chat_state, guild_id, member->color_role_id)
                           : nullptr;
    return role && role->color == member->role_color
               ? role_gradient_material(renderer, ui_role_gradient_effect(theme, *renderer->chat_state, *role),
                                        command.rectangle.left, command.rectangle.top)
               : 0;
}

float aligned_text_origin(UiTextAlignment alignment, float start, float available, float used) noexcept {
    const float remaining = maximum(0.0f, available - used);
    if (alignment == UiTextAlignment::center) return start + remaining * 0.5f;
    if (alignment == UiTextAlignment::end) return start + remaining;
    return start;
}

bool append_login_text_command(D3D11Renderer* renderer, const UiTextCommand& command,
                               bool* atlas_invalidated) noexcept {
    if (command.text.bytes == 0) return true;
    const TextStyleSpan span{0, command.text.bytes, command.style_flags};
    const float maximum_width = maximum(ui_rect_width(command.rectangle), 1.0f);
    const float maximum_height = maximum(ui_rect_height(command.rectangle), 1.0f);
    const TextShapeResult shaped = text_shape_utf8(
        &renderer->glyph_text.system,
        {command.text, {&span, command.style_flags == text_style_none ? 0u : 1u}, maximum_width, maximum_height,
         command.wrapping, command.overflow},
        &renderer->glyph_text.title);
    if (!shaped.ok()) return false;
    const float origin_x = aligned_text_origin(command.horizontal_alignment, command.rectangle.left,
                                               maximum_width, renderer->glyph_text.title.width);
    const float origin_y = aligned_text_origin(command.vertical_alignment, command.rectangle.top,
                                               maximum_height, renderer->glyph_text.title.height);
    const D3D11GlyphTextAppendRequest request{.text = &renderer->glyph_text.title,
                                              .output = renderer->glyph_text.title_quads,
                                              .count = &renderer->glyph_text.title_quad_count,
                                              .atlas_invalidated = atlas_invalidated,
                                              .color = command.color,
                                              .origin_x = origin_x,
                                              .origin_y = origin_y,
                                              .capacity = kRendererGlyphCapacity,
                                              .dpi = renderer->dpi};
    return d3d11_glyph_text_append(&renderer->glyph_text, renderer->graphics.context, request);
}

// Appends the login commands to a fresh title stream; a full atlas is reset and the
// stream rebuilt, up to `attempts` times.
bool append_login_commands(D3D11Renderer* renderer, const UiTextCommand* commands, u32 count,
                           u32 attempts) noexcept {
    for (u32 attempt = 0; attempt < attempts; ++attempt) {
        bool invalidated = false;
        bool valid = true;
        TextRasterScope raster_scope(*renderer);
        renderer->glyph_text.title_quad_count = 0;
        for (u32 i = 0; valid && i < count; ++i)
            valid = append_login_text_command(renderer, commands[i], &invalidated) && !invalidated;
        if (valid) return true;
        if (!invalidated) return false;
        d3d11_glyph_text_reset_atlas(&renderer->glyph_text);
    }
    return false;
}

} // namespace renderer_text_detail
using namespace renderer_text_detail;

bool d3d11_renderer_rebuild_login_text(D3D11Renderer* renderer, const UiTextCommandStream& stream) noexcept {
    return append_login_commands(renderer, stream.storage.data, stream.count, 2) &&
           renderer->glyph_text.title_quad_count != 0;
}

bool d3d11_renderer_capture_login_form_text(D3D11Renderer* renderer, const UiTextCommandStream& source) noexcept {
    auto* owned = renderer->login_form_text;
    u32 bytes = 0;
    for (u32 i = 0; i < source.count; ++i) {
        if (source.storage[i].styles.count || source.storage[i].text.bytes > sizeof(owned->display) - bytes)
            return false;
        bytes += source.storage[i].text.bytes;
    }
    const u64 previous = owned->projection.signature;
    if (!ui_text_command_stream_initialize(&owned->projection, {owned->commands, kMaximumLoginTextCommands},
                                           {owned->display, sizeof(owned->display)}))
        return false;
    for (u32 i = 0; i < source.count; ++i)
        if (!ui_text_command_stream_push_owned(&owned->projection, source.storage[i])) {
            owned->valid = false;
            return false;
        }
    if (!owned->valid || previous != owned->projection.signature)
        content_text_retention_invalidate(&renderer->content_text_retention);
    owned->valid = true;
    return true;
}

bool d3d11_renderer_restore_login_form_base(D3D11Renderer* renderer) noexcept {
    const auto* owned = renderer->login_form_text;
    if (!owned || !owned->valid) return false;
    return append_login_commands(renderer, owned->projection.storage.data, owned->projection.count, 4);
}

namespace renderer_text_detail {
// One diagnostic per kind every five seconds (the rest only counted): a failing rebuild repeats once per frame.
bool text_diagnostic_due(TextDiagnostic kind, u32* suppressed) noexcept {
    static u64 last[static_cast<u32>(TextDiagnostic::count)];
    static u32 held[static_cast<u32>(TextDiagnostic::count)];
    const u32 index = static_cast<u32>(kind);
    const u64 now = clock_monotonic_milliseconds();
    if (last[index] && now - last[index] < 5000) {
        if (held[index] != ~0u) ++held[index];
        return false;
    }
    last[index] = now ? now : 1;
    *suppressed = held[index];
    held[index] = 0;
    return true;
}

// Whether every quad of [first, end) lies inside `bounds`.
static bool glyph_quads_inside(const GlyphQuad* quads, u32 first, u32 end, const UiRect bounds) noexcept {
    for (u32 i = first; i < end; ++i) {
        const auto& q = quads[i];
        if (q.left < bounds.left || q.top < bounds.top || q.right > bounds.right || q.bottom > bounds.bottom)
            return false;
    }
    return true;
}

bool append_text_batch(RendererTextStorage* storage, const UiRect* clip, u32 first_quad,
                       bool force_new_batch, const UiRect* batch_clip) noexcept {
    if (first_quad > storage->quad_count) return false;
    const u32 count = storage->quad_count - first_quad;
    if (count == 0) return true;
    // A row/control scissor does no work when all its ink is inside it: only
    // the shared clip still bounds it, so adjacent runs can occupy one batch.
    if (batch_clip && !ui_rect_equal(*clip, *batch_clip) &&
        glyph_quads_inside(storage->quads, first_quad, storage->quad_count, *clip))
        clip = batch_clip;
    if (!force_new_batch && storage->batch_count != 0) {
        GlyphDrawBatch& last = storage->batches[storage->batch_count - 1];
        if (ui_rect_equal(last.clip, *clip) && last.first_quad + last.quad_count == first_quad) {
            last.quad_count += count;
            return true;
        }
    }
    if (storage->batch_count >= storage->batch_capacity) return false;
    storage->batches[storage->batch_count++] = GlyphDrawBatch{*clip, first_quad, count};
    return true;
}

// The font of each UiTextFace, in face order: the first kSystemFaces are system faces the platform names, the rest ship
// in the fonts directory beside the executable. Their family names, the file names of the shipped ones and every face's
// extra tracking. The file names are ASCII: the path copy widens each byte.
constexpr u32 kSystemFaces = 6;
constexpr wchar_t kFontFamilies[] =
    L"Segoe UI\0Bahnschrift\0Georgia\0Arial Rounded MT Bold\0Consolas\0Segoe Print\0Orbitron\0Bangers\0"
    L"MaiCord BioRhyme\0Cherry Bomb One\0Chicle\0Compagnon\0MaiCord MuseoModerno\0MaiCord Medieval\0"
    L"MaiCord Pixelify\0Ribes\0Sinistre\0Zilla Slab\0MaiCord Playpen\0New Rocker\0Kalam\0MaiCord Teko\0";
constexpr char kFontFiles[] =
    "Orbitron.ttf\0Bangers.ttf\0BioRhyme.ttf\0CherryBomb.ttf\0Chicle.ttf\0Compagnon.otf\0MuseoModerno.ttf\0"
    "NeoCastel.otf\0Pixelify.ttf\0Ribes.otf\0Sinistre.otf\0ZillaSlab.ttf\0Playpen.ttf\0NewRocker.ttf\0Kalam.ttf\0"
    "Teko.ttf\0";
constexpr float kFontTracking[]{0,    0,    0,    0,    0,   0,   .03f, 0,    0,   .04f, 0,
                                0,    .01f, .02f, .02f, 0,   .01f, .03f, 0,   0,    0,   0};
// The index-th name of a list of NUL-terminated names; the list's own terminator past its last.
template <typename Char> constexpr const Char* font_name_at(const Char* list, u32 index) noexcept {
    for (; index; --index)
        while (*list++) {
        }
    return list;
}
constexpr u32 kFontCount = static_cast<u32>(UiTextFace::count);
static_assert(sizeof(kFontTracking) / sizeof(kFontTracking[0]) == kFontCount &&
              font_name_at(kFontFamilies, kFontCount) == kFontFamilies + sizeof(kFontFamilies) / sizeof(wchar_t) - 1 &&
              font_name_at(kFontFiles, kFontCount - kSystemFaces) == kFontFiles + sizeof(kFontFiles) - 1);
// The family of face `index`. The six system faces take the platform's own names: Windows names them in the list
// above; Linux resolves the interface, display, serif, rounded, monospace and handwriting roles to installed families
// (maicord/platform/font/default_fonts.hpp).
__forceinline const wchar_t* text_font_family(u32 index) noexcept {
#if defined(_WIN32)
    return font_name_at(kFontFamilies, index);
#else
    static constexpr DefaultFont roles[]{DefaultFont::ui,   DefaultFont::display,   DefaultFont::serif,
                                         DefaultFont::rounded, DefaultFont::monospace, DefaultFont::handwriting};
    return index < sizeof(roles) / sizeof(roles[0]) ? default_font_family(roles[index])
                                                    : font_name_at(kFontFamilies, index);
#endif
}
#if defined(__ANDROID__)
// The APK ships no font files (the build copies them beside the desktop executables only): every
// profile font takes its system family.
constexpr bool profile_font_path(u32, wchar_t*) noexcept { return false; }
#else
bool profile_font_path(u32 index, wchar_t* path) noexcept {
    if (index < kSystemFaces) return false;
    const char* file_name = font_name_at(kFontFiles, index - kSystemFaces);
    const u32 count = executable_path(path, 1024);
    if (!count || count >= 900) return false;
    u32 at = count;
    while (at && path[at - 1] != L'\\' && path[at - 1] != L'/') --at;
    const wchar_t prefix[] = L"fonts\\";
    for (u32 i = 0; i < 6; ++i) path[at++] = prefix[i];
    for (u32 i = 0; file_name[i]; ++i) path[at++] = static_cast<u8>(file_name[i]);
    path[at] = 0;
    return true;
}
#endif
void release_typography_owner(RendererTypographyOwner* owner) noexcept {
    if (!owner) return;
    text_system_release(&owner->system);
    pages_release(owner);
}
// The renderer's body-weight format for one family, in the scope its font file registered.
bool create_face_format(const TextSystem& system, const wchar_t* family, u32 scope, u32* format) noexcept {
    u32 units = 0;
    while (family[units]) ++units;
    return native_text_format_create(system.native_text,
                                     {{reinterpret_cast<const u16*>(family), units},
                                      scope,
                                      {400, 5, 0},
                                      system.em_size,
                                      system.em_size * 4,
                                      true},
                                     format);
}
bool prepare_typography_face(RendererTypographyOwner& owner, UiTextFace face, u32* native_format) noexcept {
    const u32 index = static_cast<u32>(face);
    auto& system = owner.system;
    wchar_t path[1024];
    const bool private_font = index >= kSystemFaces;
    if (private_font && (!profile_font_path(index, path) || !file_path_kind(path, nullptr))) return false;
    if (!system.native_text) return false;
    u32 scope{};
    return (!private_font || native_text_register_font_path(system.native_text, path, &scope)) &&
           create_face_format(system, text_font_family(index), scope, native_format);
}
// Registers the font file of `font`, when there is one, and creates its format into `*cache`. Kept out of
// face_format: its 2 KB path buffer and its saved registers would otherwise cost every cached lookup.
__declspec(noinline) void create_cached_face_format(const TextSystem& system, u32 font, u32* cache) noexcept {
    wchar_t path[1024];
    u32 scope = 0, format = 0;
    // Missing optional assets retain system-family fallback; existing files
    // are registered directly.
    const bool available = profile_font_path(font, path) && file_path_kind(path, nullptr);
    if ((!available || native_text_register_font_path(system.native_text, path, &scope)) &&
        create_face_format(system, text_font_family(font), scope, &format))
        *cache = format;
}
// The format of font `font` at `system`'s em size, kept in `*cache` (one of the renderer's per-face format sets).
u32 face_format(const TextSystem& system, u32 font, u32* cache) noexcept {
    if (!*cache && system.native_text) create_cached_face_format(system, font, cache);
    return *cache;
}

// Plain text of a flag-capable owner is projected into object cells (a flag
// per cell); the projection is large, so only that path keeps one.
bool flag_projection_wanted(const D3D11Renderer& renderer, const ContentTextRequest& request,
                            RendererInlineMediaLayer* layer) noexcept {
    const ConstSlice<TextStyleSpan> styles = request.styles;
    return request.plain_flags && !request.semantics.count && !request.selection_active &&
           renderer_inline_media_owner(renderer, request.layout_owner, layer) &&
           ui_widget_manager_resolve(*request.layout_owner.manager, request.layout_owner.handle)->kind !=
               UiWidgetKind::text_field &&
           (!styles.count || (styles.count == 1 && !styles[0].byte_offset && styles[0].byte_count == request.input.bytes));
}
} // namespace renderer_text_detail
namespace {

u32 float_word(float value) noexcept {
    union {
        float number;
        u32 word;
    } bits{value};
    return bits.word;
}

// The widget manager state the shell text depends on. Two 32-bit inputs share one mix: the packing keeps them
// apart, so the stamp tells the same changes apart with fewer dependent multiplies.
__declspec(noinline) u64 mix_widget_state(u64 hash, const UiWidgetManager& manager) noexcept {
    hash = hash64_mix(hash, manager.hovered.slot | u64{manager.hovered.generation} << 16 |
                                u64{manager.focused.slot} << 32 | u64{manager.focused.generation} << 48);
    hash = hash64_mix(hash, manager.hover_started_ms);
    return hash64_mix(hash, manager.count | u64{manager.generation} << 32);
}

// Revisions and positions of every scene and store the shell projection
// reads. The host only offers a scroll_hint when no account source changed;
// these stamps still catch pointer, layout and composer changes in between.
// `static_part` leaves out what only the member list rows read (the list and
// the DM profile panel in its slot, project_shell_member_text).
struct ShellSceneStamps {
    u64 shell, static_part;
};
ShellSceneStamps shell_scene_stamps(const D3D11Renderer& renderer) noexcept {
    u64 hash = kHash64Seed;
    // Inlined so the running hash stays in a register instead of being reloaded
    // and stored through its capture at each of the ~35 mixes.
    const auto mix = [&hash](u64 value) __attribute__((always_inline)) noexcept { hash = hash64_mix(hash, value); };
    const auto pair = [&mix](u32 low, u32 high) __attribute__((always_inline)) noexcept {
        mix(low | u64{high} << 32);
    };
    const auto widgets = [&hash](const UiWidgetManager& manager) __attribute__((always_inline)) noexcept {
        hash = mix_widget_state(hash, manager);
    };
    if (const auto* scene = renderer.ui_scene) {
        mix(reinterpret_cast<usize>(scene));
        pair(scene->layout_rebuilds, scene->layout_passes);
        pair(scene->layout_metrics_revision, scene->widgets.generation);
        pair(static_cast<u8>(scene->view), scene->guild_menu_expanded);
        widgets(scene->widgets);
    }
    if (const auto* scene = renderer.shell_navigation_scene) {
        pair(scene->rebuilds, scene->layout_passes);
        pair(scene->first, scene->count);
        pair(scene->source_revision, float_word(scene->scroll_dips));
        widgets(scene->widgets);
    }
    if (const auto* scene = renderer.guild_rail_scene) {
        pair(scene->rebuilds, scene->layout_passes);
        pair(scene->first, scene->count);
        pair(scene->source_revision, float_word(scene->scroll_dips));
        pair(scene->data_updates, scene->active);
        widgets(scene->widgets);
    }
    if (const auto* composer = renderer.message_composer_scene) {
        mix(composer->display_signature);
        pair(composer->display_anchor, composer->display_caret);
        pair(composer->observed_revision, composer->composition_revision);
        pair(composer->observed_geometry_revision, composer->active);
        widgets(composer->widgets);
    }
    const auto& layout = renderer.composer_layout;
    pair(float_word(layout.origin_x), float_word(layout.origin_y));
    pair(float_word(layout.width), float_word(layout.layout_height));
    if (const auto* state = renderer.chat_state) {
        pair(state->guild_mutations, state->channel_mutations);
        pair(state->permission_mutations, state->activity_mutations);
        pair(state->emoji_mutations, state->compactions);
        pair(state->name_used, state->selection_revision);
        mix(state->selected_guild_id);
        mix(state->selected_channel_id);
        mix(state->restore_channel_id);
        pair(state->private_channels ? state->private_channels->revision : 0u, state->home_selected);
    }
    if (renderer.navigation_view) mix(renderer.navigation_view->revision);
    if (const auto* users = renderer.user_store) pair(users->revision, users->appearance.revision);
    mix(renderer.thread_header ? renderer.thread_header->revision : 0u);
    const u64 static_part = hash;
    if (const auto* scene = renderer.member_list_scene) {
        pair(scene->rebuilds, scene->layout_passes);
        pair(scene->first, scene->count);
        pair(scene->source_revision, float_word(scene->scroll_dips));
        mix(scene->active);
        widgets(scene->widgets);
    }
    // The DM profile panel's text is shell text: showing, hiding, laying out
    // or scrolling it must not keep a retained shell.
    mix(reinterpret_cast<usize>(renderer.dm_profile_panel));
    if (const auto* panel = renderer.dm_profile_panel) {
        pair(panel->revision, float_word(panel->scroll));
        mix(panel->active);
        widgets(panel->widgets);
    }
    return {hash, static_part};
}

// Scroll positions of the shell's text lists (members, channels). Any change
// moves shell glyphs; the server rail is left out, its rows carry little text.
u64 shell_list_scroll(u64 hash, bool active, u32 first, u32 count, float scroll) noexcept {
    if (!active || !count) return hash;
    hash = hash64_mix(hash, (static_cast<u64>(first) << 32) | count);
    return hash64_mix(hash, float_word(scroll));
}
u64 shell_navigation_scroll_key(const D3D11Renderer& renderer) noexcept {
    const auto* scene = renderer.shell_navigation_scene;
    return scene ? shell_list_scroll(kHash64Seed, scene->active, scene->first, scene->count,
                                     scene->scroll_dips)
                 : kHash64Seed;
}
u64 shell_scroll_key(const D3D11Renderer& renderer) noexcept {
    u64 hash = kHash64Seed;
    if (const auto* scene = renderer.member_list_scene)
        hash = shell_list_scroll(hash, scene->active, scene->first, scene->count, scene->scroll_dips);
    if (const auto* scene = renderer.shell_navigation_scene)
        hash = shell_list_scroll(hash, scene->active, scene->first, scene->count, scene->scroll_dips);
    return hash | 1;
}
// The shell through its static part, or through the member rows, as one build left it.
RendererTextShellStatic shell_static_marks(const D3D11Renderer& renderer, const UiTextEmitter& emitter, u64 key,
                                    u32 serial) noexcept {
    const RendererTextStorage& storage = *renderer.content_text;
    return {emitter.signature,
            key,
            emitter.count,
            storage.quad_count,
            storage.batch_count,
            storage.content_semantic_count,
            storage.content_hit_region_count,
            renderer.text_effect_count,
            renderer.inline_media.count,
            storage.batch_count ? storage.batches[storage.batch_count - 1].quad_count : 0u,
            serial,
            renderer.text_effect_animated,
            true};
}

// The previous build's messages while the shell after its static part (the
// member list rows, the composer's draft) is rastered again: where they began
// (the end of the shell) and how many quads and batches they hold, parked at the
// end of the storage.
struct ParkedMessageText {
    u32 rows_quads, rows_batches, rows_semantics, rows_hits, rows_effects, rows_inline_flags;
    u32 quads, batches;
    bool parked;
};
// The owner of the timeline commands whose text the selected audio or poll
// card draws instead (d3d11_renderer_audio_owner): none while it does not show.
UiWidgetReference omitted_audio_owner(const D3D11Renderer& renderer, u32 shown) noexcept {
    return (shown & d3d11_surface_audio) ? renderer.audio_scene->owner : UiWidgetReference{};
}
UiWidgetReference omitted_poll_owner(const D3D11Renderer& renderer, u32 shown) noexcept {
    return (shown & d3d11_surface_poll) ? renderer.poll_scene->owner : UiWidgetReference{};
}
bool same_owner(const UiWidgetReference& left, const UiWidgetReference& right) noexcept {
    return left.manager == right.manager && ui_widget_handle_equal(left.handle, right.handle);
}

// Scroll steps move the projection's commands without rebuilding it. Move the
// glyphs rastered from them by the same whole device pixels, or drop them so
// the build rasters the moved commands.
void sync_message_scroll(D3D11Renderer* renderer) noexcept {
    const MessageTextPresentation& presentation = *renderer->message_text;
    RendererTextStorage* storage = renderer->content_text;
    auto& prefix = renderer->content_text_prefix;
    if (prefix.storage != storage || prefix.build_serial != storage->rebuilds) return;
    const float scale = static_cast<float>(renderer->dpi) / 96.0f;
    const float moved = presentation.scroll_shift_dips - renderer->text_message_shift_base;
    const bool same_build = presentation.builds == renderer->text_message_builds;
    // Glyphs rastered from an earlier build that a later, identical build kept
    // still sit where that build's commands were; once either moved, raster.
    if (moved == 0.0f && renderer->text_message_shift_px == 0) return;
    const i32 target = static_cast<i32>(moved * scale + (moved < 0 ? -0.5f : 0.5f));
    if (same_build && presentation.scroll_moving && target == renderer->text_message_shift_px) return;
    const auto& shell = prefix.shell;
    // A settled scroll rasters at its exact position: whole-pixel moves round
    // each line's baseline differently than rastering there would.
    if (!same_build || !presentation.scroll_moving || !renderer->text_message_shiftable ||
        shell.storage != storage || shell.build_serial != storage->rebuilds ||
        !(moved <= kMessageTextRasterMarginDips) || !(moved >= -kMessageTextRasterMarginDips)) {
        prefix.storage = nullptr;
        renderer->content_text_retention.key.message_signature = ~presentation.projection_signature;
        renderer->text_message_shift_px = 0;
        return;
    }
    const float shift = static_cast<float>(target - renderer->text_message_shift_px) / scale;
    for (u32 i = shell.quads; i < prefix.quads; ++i) {
        storage->quads[i].top += shift;
        storage->quads[i].bottom += shift;
    }
    // A batch under a command's clip takes the clip the raster of this step
    // would give it: the moved command's clip, or the viewport alone when no
    // glyph crosses it, within the viewport.
    const UiRect& viewport = renderer->message_scene->viewport;
    for (u32 i = 0; i < renderer->text_message_clipped_count; ++i) {
        const auto& clipped = renderer->text_message_clipped[i];
        GlyphDrawBatch& batch = storage->batches[shell.batches + clipped.batch];
        const UiRect& clip = presentation.commands[clipped.command].clip;
        batch.clip = ui_rect_intersection(
            glyph_quads_inside(storage->quads, batch.first_quad, batch.first_quad + batch.quad_count, clip) ? viewport
                                                                                                           : clip,
            viewport);
    }
    for (u32 i = shell.hits; i < prefix.hits; ++i) {
        storage->content_hit_regions[i].top += shift;
        storage->content_hit_regions[i].bottom += shift;
    }
    for (u32 i = shell.inline_flags; i < prefix.inline_flags; ++i) {
        RendererInlineFlag& flag = renderer->inline_media.flags[i];
        flag.rectangle.top += shift;
        flag.rectangle.bottom += shift;
        flag.clip.top += shift;
        flag.clip.bottom += shift;
    }
    renderer->text_message_shift_px = target;
    // A new stream: the shell's glyphs stay where the glyph ring holds them,
    // the moved messages are written again.
    prefix.build_serial = prefix.shell.build_serial = ++storage->rebuilds;
    renderer->text_message_serial = storage->rebuilds;
    renderer->text_stable_quads = shell.quads;
    renderer->text_stable_serial = renderer->text_shell_serial;
}

// One line per failure episode (a build that projects every overlay re-arms it): which projection rejected which
// element, the check it failed and the values compared. Only code-given widget names, never text or IDs.
bool g_projection_reject_logged;
// The last build drew the overlays without their text because one could not be projected.
bool g_overlay_text_withheld;
__declspec(noinline) bool projection_rejected(const char* projection, const UiTextEmitter& e) noexcept {
    if (g_projection_reject_logged) return false;
    g_projection_reject_logged = true;
    const UiWidgetManager* m = e.reject_check != UiTextRejectCheck::none ? e.reject_owner.manager : nullptr;
    const UiWidget* widget = m ? ui_widget_manager_resolve(*m, e.reject_owner.handle) : nullptr;
    const u64 values[]{e.count, static_cast<u64>(e.reject_check), e.reject_values[0], e.reject_values[1],
                       widget ? static_cast<u64>(widget->kind) : ~0ull, e.reject_owner.handle.slot};
    LogEvent line("text_projection_rejected");
    line.field("projection", projection).fields("commands\0check\0first\0second\0widget_kind\0widget_slot", values);
    // Debug names are code literals ("UserProfile", "ProfilePart"); a bounded copy terminates them.
    const auto named = [&](const char* key, const UiLayoutNode* node) noexcept {
        char name[24]{};
        if (node) copy_bytes(name, node->spec.debug_name, minimum<u32>(node->spec.debug_name_bytes, 23));
        line.field(key, name);
    };
    if (m && m->layout.count) {
        named("scene", &m->layout.storage[0]);
        named("element", widget ? ui_widget_manager_layout_node(*m, e.reject_owner.handle) : nullptr);
    }
    line.write(LogLevel::error, "render");
    return false;
}
// `theme_signature`: the theme's text signature mixed with the typography source (one per rebuild).
bool build_content_text_once(D3D11Renderer* renderer, u32 shown, const Theme& theme, u64 theme_signature,
                             bool* atlas_invalidated, bool* storage_modified, bool* prefix_reused,
                             bool include_messages) noexcept {
    const bool login_form = d3d11_renderer_login_form_text(*renderer);
    const bool settings_active = !login_form && (shown & d3d11_surface_settings_page);
    const bool friends_active = !login_form && !settings_active && renderer->friends_scene &&
                                renderer->friends_scene->active;
    const bool browser_active = !login_form && (shown & d3d11_surfaces_content_panel);
    include_messages = include_messages && !login_form && !settings_active && !friends_active &&
                       !browser_active && d3d11_renderer_active(renderer->message_scene);
    RendererTextStorage* storage = renderer->content_text;
    const MessageTextPresentation* presentation = renderer->message_text;
    if (include_messages && (!presentation || !presentation->active)) return false;
    *atlas_invalidated = false;
    *storage_modified = false;
    *prefix_reused = false;
    storage->last_error = RendererTextBuildError::layout;
    storage->last_shape_error = TextShapeError::none;
    if (!login_form && !settings_active &&
        (!renderer->ui_scene || renderer->ui_scene->count == 0 || !renderer->shell_navigation_scene))
        return false;
    UiTextEmitter shell{}, overlay{};
    OverlayReservation reservation{storage->quad_capacity, 0};
    TextOverlayBoundaries boundaries{};
    // A scroll-only rebuild over unchanged shell scenes keeps the shell's
    // projection (and, below, its glyphs) from the build that made them.
    auto& retained_shell = renderer->content_text_prefix.shell;
    const ShellSceneStamps stamps =
        login_form || settings_active ? ShellSceneStamps{} : shell_scene_stamps(*renderer);
    const u64 scene_stamp = stamps.shell;
    const bool shell_current = retained_shell.scroll_hint && !login_form && !settings_active && !friends_active &&
                               !browser_active && retained_shell.storage == storage &&
                               retained_shell.build_serial == storage->rebuilds &&
                               retained_shell.retention_generation == renderer->content_text_retention.generation;
    const bool shell_retained = shell_current && retained_shell.scene_stamp == scene_stamp;
    // A shell list (members, channels, servers) scrolled since the shell was
    // rastered: its glyphs moved, so a signature-only projection could only
    // confirm the miss. Project it once, rastering as it goes.
    const u64 shell_scroll = login_form || settings_active ? 0 : shell_scroll_key(*renderer);
    const u64 navigation_scroll =
        login_form || settings_active ? 0 : shell_navigation_scroll_key(*renderer);
    const bool shell_moved = !shell_retained && !login_form && !settings_active && !friends_active &&
                             !browser_active && retained_shell.storage == storage &&
                             retained_shell.build_serial == storage->rebuilds &&
                             renderer->text_shell_scroll_key && renderer->text_shell_scroll_key != shell_scroll;
    ui_text_emitter_initialize(&shell);
    ui_text_emitter_initialize(&overlay, reserve_overlay_text, &reservation);
    u64 static_signature = 0;
    u32 static_count = 0;
    bool static_known = false;
    const auto project_static = [&]() noexcept {
        if (!project_shell_static_text(renderer, shown, theme, &shell)) return false;
        static_signature = shell.signature;
        static_count = shell.count;
        static_known = true;
        return true;
    };
    // The rows' projection continues from the static part's; the composer's draft follows them.
    u64 rows_signature = 0;
    u32 rows_count = 0;
    bool rows_known = false;
    const auto project_rows = [&]() noexcept {
        if (!project_shell_member_text(renderer, shown, theme, &shell)) return false;
        rows_signature = shell.signature;
        rows_count = shell.count;
        rows_known = static_known;
        return project_shell_composer_text(renderer, shown, theme, &shell);
    };
    if (shell_retained) {
        shell.signature = retained_shell.projection_signature;
        shell.count = retained_shell.projection_count;
        static_signature = retained_shell.static_marks.signature;
        static_count = retained_shell.static_marks.count;
        static_known = retained_shell.static_marks.valid;
    } else if (shell_moved) {
        // Only the member list scrolled: the static shell keeps its projection
        // when its scenes are unchanged under the host's hint, as the whole
        // shell does above; else its signature confirms it. Either way its
        // glyphs can stay; the rows are rastered below.
        if (renderer->text_shell_navigation_scroll_key == navigation_scroll) {
            if (shell_current && retained_shell.static_marks.valid &&
                retained_shell.static_stamp == stamps.static_part) {
                static_signature = retained_shell.static_marks.signature;
                static_count = retained_shell.static_marks.count;
                static_known = true;
            } else if (!project_static()) {
                return projection_rejected("shell", shell);
            }
        }
    } else if (!project_static() || !project_rows()) {
        return projection_rejected(rows_known ? "composer" : static_known ? "members" : "shell", shell);
    }
    // An overlay whose text has no valid geometry (a scene left without layout) shows without text for this
    // build; the shell and the messages beneath it keep theirs. Anything else (a stale owner, a scene that
    // refused, capacity) still refuses the build.
    g_overlay_text_withheld = false;
    if (!project_overlay_text(renderer, shown, theme, &overlay, &boundaries)) {
        projection_rejected("overlay", overlay);
        if (overlay.reject_check != UiTextRejectCheck::rectangle && overlay.reject_check != UiTextRejectCheck::clip)
            return false;
        g_overlay_text_withheld = true;
        reservation = {storage->quad_capacity, 0};
        reset_value(&boundaries);
        ui_text_emitter_initialize(&overlay, reserve_overlay_text, &reservation);
    }
    // The shell's glyph inputs beyond its projection, read once: every shell key below mixes them in.
    const u64 shell_inputs = login_form ? 0 : retention_shell_inputs(*renderer, shown);
    const auto shell_key = [shell_inputs](u64 signature) noexcept { return hash64_mix(signature, shell_inputs); };
    // The whole shell's key adds the composer's inputs, which only its draft's glyphs read.
    const u64 composer_inputs = login_form ? 0 : retention_composer_inputs(*renderer, shown);
    const auto full_shell_key = [&shell_key, composer_inputs](u64 signature) noexcept {
        return hash64_mix(shell_key(signature), composer_inputs);
    };
    // Message text rasters only the lines in its viewport's rows (append_message_text_command): rows that move with
    // the same projection (the keyboard opening over a list that keeps its place) raster again.
    u64 message_rows = 0;
    if (include_messages && renderer->message_scene) {
        const float rows[]{renderer->message_scene->viewport.top, renderer->message_scene->viewport.bottom};
        copy_bytes(&message_rows, rows, sizeof(message_rows));
    }
    ContentTextRetentionKey retention_key{
        full_shell_key(shell.signature),
        include_messages ? hash64_mix(presentation->projection_signature, message_rows) : 0,
        overlay.signature,
        theme_signature,
        include_messages ? renderer->message_text_selection.signature : 0,
        renderer->dpi,
        renderer->glyph_text.allocator.evicted_entries,
        renderer->glyph_text.allocator.full_resets,
        include_messages,
    };
    if (shell_retained && (retention_key.shell_signature != retained_shell.signature ||
                           retention_key.theme_signature != retained_shell.theme_signature ||
                           retention_key.dpi != retained_shell.dpi ||
                           retention_key.atlas_evicted_entries != retained_shell.atlas_evicted_entries ||
                           retention_key.atlas_full_resets != retained_shell.atlas_full_resets)) {
        ui_text_emitter_initialize(&shell);
        if (!project_static() || !project_rows())
            return projection_rejected(rows_known ? "composer" : static_known ? "members" : "shell", shell);
        retention_key.shell_signature = full_shell_key(shell.signature);
    }
    if (!shell_moved && content_text_retention_base_current(renderer->content_text_retention, retention_key) &&
        renderer->content_text_retention.key.popup_signature == retention_key.popup_signature) {
        d3d11_renderer_commit_interaction_text_state(renderer, shown);
        storage->last_error = RendererTextBuildError::none;
        return true;
    }

    auto& prefix = renderer->content_text_prefix;
    // Nothing outside this build invalidated the stream since the shell
    // prefix was committed (bindings, theme consumers, reduced motion).
    const bool shell_generation_current =
        prefix.shell.retention_generation == renderer->content_text_retention.generation;
    const auto* messages = renderer->message_scene;
    const bool message_prefix =
        include_messages && messages && prefix.storage == storage && prefix.build_serial == storage->rebuilds &&
        prefix.message_root.manager == &messages->widgets &&
        ui_widget_handle_equal(prefix.message_root.handle, messages->root) &&
        ui_widget_manager_resolve(messages->widgets, messages->root) &&
        prefix.quads <= storage->quad_count && prefix.batches <= storage->batch_count &&
        prefix.semantics <= storage->content_semantic_count &&
        prefix.hits <= storage->content_hit_region_count && prefix.effects <= renderer->text_effect_count &&
        prefix.inline_flags <= renderer->inline_media.count;
    const bool reuse =
        !shell_moved && message_prefix &&
        content_text_retention_base_current(renderer->content_text_retention, retention_key);
    // Only the shell after its static part changed (member list rows, the composer's draft): the messages' glyphs can
    // follow the shell's new end when their raster read nothing that changed (the key, then what it does not hold)
    // and they sit where it put them (no scroll step moved them since). Parking them needs the static part kept,
    // which also holds the shell's glyph inputs that message text reads. A later build of the same projection (each
    // keystroke converges the messages again) qualifies at the raster's scroll shift: a build's signature holds its
    // commands before any shift.
    const bool messages_current =
        message_prefix &&
        content_text_retention_messages_current(renderer->content_text_retention, retention_key) &&
        prefix.own_batch && !prefix.substituted && prefix.scroll_moving == presentation->scroll_moving &&
        ui_rect_equal(prefix.viewport, messages->viewport) &&
        same_owner(prefix.audio_owner, omitted_audio_owner(*renderer, shown)) &&
        same_owner(prefix.poll_owner, omitted_poll_owner(*renderer, shown)) &&
        renderer->text_message_shift_px == 0 && renderer->text_message_shift_base == presentation->scroll_shift_dips;

#if defined(MAICORD_TOUCH_SHELL)
    // A rebuild that finds the text current returned above: only one that places glyphs moves the window of the text
    // on screen, so the glyphs the last such build used stay shown through the ones that change nothing.
    d3d11_glyph_text_begin_atlas_build(&renderer->glyph_text);
#endif
    // The last complete stream stays live until presentation is known to be
    // valid, so transient clipped geometry cannot blank every glyph during a
    // live resize.
    TextRasterScope raster_scope(*renderer);
    *storage_modified = true;
    // Any failure after a suffix mutation must retry from a full build; the old
    // key cannot describe partially rewritten overlay tails.
    content_text_retention_invalidate(&renderer->content_text_retention);
    *prefix_reused = reuse;
    TextRasterConsumer raster{renderer, &theme, shown, atlas_invalidated, &boundaries, false};
    if (reuse) {
        storage->quad_count = prefix.quads;
        storage->batch_count = prefix.batches;
        storage->content_semantic_count = prefix.semantics;
        storage->content_hit_region_count = prefix.hits;
        renderer->inline_media.count = prefix.inline_flags;
        renderer->text_effect_count = prefix.effects;
        renderer->text_effect_animated = prefix.animated;
        // Shell and message glyphs stay as the message build wrote them.
        renderer->text_stable_quads = prefix.quads;
        renderer->text_stable_serial = renderer->text_message_serial;
    } else {
        prefix.storage = nullptr;
        // Messages changed (a scroll, a new message) under an unchanged shell:
        // keep the shell's glyphs instead of projecting and rastering it again.
        auto& shell_prefix = prefix.shell;
        ParkedMessageText parked{shell_prefix.quads, shell_prefix.batches, shell_prefix.semantics, shell_prefix.hits,
                                 shell_prefix.effects, shell_prefix.inline_flags, 0, 0, false};
        // Glyph inputs beyond the projection (appearance and thread header
        // revisions, a hovered name effect) key the static part and the rows
        // exactly as they key the whole shell.
        const u64 static_key = static_known ? shell_key(static_signature) : 0;
        const RendererTextShellStatic previous_static = shell_prefix.static_marks;
        const RendererTextShellStatic previous_rows = shell_prefix.rows_marks;
        RendererTextShellStatic static_marks = previous_static;
        RendererTextShellStatic rows_marks = previous_rows;
        const bool shell_storage_current =
            shell_prefix.storage == storage && shell_prefix.build_serial == storage->rebuilds;
        const bool shell_reuse =
            !shell_moved && shell_generation_current && shell_storage_current &&
            shell_prefix.signature == retention_key.shell_signature &&
            shell_prefix.theme_signature == retention_key.theme_signature && shell_prefix.dpi == retention_key.dpi &&
            shell_prefix.atlas_evicted_entries == retention_key.atlas_evicted_entries &&
            shell_prefix.atlas_full_resets == retention_key.atlas_full_resets &&
            shell_prefix.quads <= storage->quad_capacity && shell_prefix.batches <= storage->batch_capacity &&
            shell_prefix.semantics <= storage->content_semantic_capacity &&
            shell_prefix.hits <= storage->content_hit_region_capacity;
        shell_prefix.storage = nullptr;
        if (shell_reuse) {
            storage->quad_count = shell_prefix.quads;
            storage->batch_count = shell_prefix.batches;
            storage->content_semantic_count = shell_prefix.semantics;
            storage->content_hit_region_count = shell_prefix.hits;
            renderer->inline_media.count = shell_prefix.inline_flags;
            renderer->text_effect_count = shell_prefix.effects;
            renderer->text_effect_animated = shell_prefix.animated;
            saturating_increment(shell_prefix.reuses);
            renderer->text_stable_quads = shell_prefix.quads;
            renderer->text_stable_serial = renderer->text_shell_serial;
        } else {
            const bool static_reuse =
                static_known && previous_static.valid && shell_generation_current &&
                previous_static.signature == static_signature && previous_static.count == static_count &&
                previous_static.key == static_key && shell_storage_current &&
                shell_prefix.theme_signature == retention_key.theme_signature &&
                shell_prefix.dpi == retention_key.dpi &&
                shell_prefix.atlas_evicted_entries == retention_key.atlas_evicted_entries &&
                shell_prefix.atlas_full_resets == retention_key.atlas_full_resets &&
                previous_static.quads <= storage->quad_capacity &&
                previous_static.batches <= storage->batch_capacity &&
                previous_static.semantics <= storage->content_semantic_capacity &&
                previous_static.hits <= storage->content_hit_region_capacity;
            // The rows stay as well when their projection is the one rastered after this static part: only the draft
            // changed.
            const bool rows_reuse =
                static_reuse && rows_known && previous_rows.valid && previous_rows.signature == rows_signature &&
                previous_rows.count == rows_count && previous_rows.key == shell_key(rows_signature) &&
                previous_rows.quads <= storage->quad_capacity && previous_rows.batches <= storage->batch_capacity &&
                previous_rows.semantics <= storage->content_semantic_capacity &&
                previous_rows.hits <= storage->content_hit_region_capacity;
            UiTextEmitter shell_raster{};
            ui_text_emitter_initialize(&shell_raster, raster_text_command, &raster);
            if (static_reuse) {
                const RendererTextShellStatic& kept = rows_reuse ? previous_rows : previous_static;
                storage->quad_count = kept.quads;
                storage->batch_count = kept.batches;
                storage->content_semantic_count = kept.semantics;
                storage->content_hit_region_count = kept.hits;
                // A batch of the next part sharing the last kept clip was merged into it.
                if (kept.batches) storage->batches[kept.batches - 1].quad_count = kept.last_batch_quads;
                renderer->inline_media.count = kept.inline_flags;
                renderer->text_effect_count = kept.effects;
                renderer->text_effect_animated = kept.animated;
                shell_raster.signature = kept.signature;
                shell_raster.count = kept.count;
            } else {
                renderer->text_effect_count = 0;
                renderer->text_effect_animated = false;
                storage->quad_count = 0;
                storage->batch_count = 0;
                storage->content_semantic_count = 0;
                storage->content_hit_region_count = 0;
                renderer->inline_media.count = 0;
                if (!project_shell_static_text(renderer, shown, theme, &shell_raster) ||
                    (static_known &&
                     (shell_raster.signature != static_signature || shell_raster.count != static_count)))
                    return false;
                // This build's serial is rebuilds + 1. A known static part matched shell_raster's signature above.
                static_marks = shell_static_marks(*renderer, shell_raster, shell_key(shell_raster.signature),
                                                  storage->rebuilds + 1);
            }
            // Messages that can stay wait at the end of the storage while the
            // rows and the draft are rastered with that much less room.
            if (messages_current && static_reuse && storage->substitutions != 0xFFFF) {
                parked.quads = prefix.quads - parked.rows_quads;
                parked.batches = prefix.batches - parked.rows_batches;
                parked.parked = storage->quad_count + parked.quads <= storage->quad_capacity &&
                                storage->batch_count + parked.batches <= storage->batch_capacity;
            }
            if (parked.parked) {
                storage->quad_capacity -= parked.quads;
                storage->batch_capacity -= parked.batches;
                copy_bytes(storage->quads + storage->quad_capacity, storage->quads + parked.rows_quads,
                           parked.quads * static_cast<u32>(sizeof(GlyphQuad)));
                copy_bytes(storage->batches + storage->batch_capacity, storage->batches + parked.rows_batches,
                           parked.batches * static_cast<u32>(sizeof(GlyphDrawBatch)));
            }
            const u16 substitutions = storage->substitutions;
            bool rows = rows_reuse || project_shell_member_text(renderer, shown, theme, &shell_raster);
            if (!rows_reuse)
                rows_marks = shell_static_marks(*renderer, shell_raster, shell_key(shell_raster.signature),
                                                storage->rebuilds + 1);
            rows = rows && project_shell_composer_text(renderer, shown, theme, &shell_raster);
            if (parked.parked) {
                storage->quad_capacity += parked.quads;
                storage->batch_capacity += parked.batches;
                // A row the smaller room cut short (substituted, or out of room)
                // may go otherwise with the whole storage: start over without
                // parking.
                if (storage->substitutions != substitutions ||
                    (!rows && (storage->quad_count + parked.quads >= storage->quad_capacity ||
                               storage->batch_count + parked.batches >= storage->batch_capacity))) {
                    *prefix_reused = true;
                    return false;
                }
            }
            if (!rows || (!shell_moved &&
                          (shell_raster.signature != shell.signature || shell_raster.count != shell.count)))
                return false;
            if (shell_moved) {
                shell.signature = shell_raster.signature;
                shell.count = shell_raster.count;
                // Only the shell moved: a raster that evicted or reset the atlas failed the projection above.
                retention_key.shell_signature = full_shell_key(shell.signature);
            }
            renderer->text_shell_scroll_key = shell_scroll;
            renderer->text_shell_navigation_scroll_key = navigation_scroll;
            renderer->text_shell_serial = storage->rebuilds + 1;
            renderer->text_stable_quads = rows_reuse     ? rows_marks.quads
                                          : static_reuse ? static_marks.quads
                                                         : storage->quad_count;
            renderer->text_stable_serial = rows_reuse     ? rows_marks.serial
                                           : static_reuse ? static_marks.serial
                                                          : renderer->text_shell_serial;
        }
        shell_prefix = RendererTextShellPrefix{storage,
                                               retention_key.shell_signature,
                                               retention_key.theme_signature,
                                               shell.signature,
                                               scene_stamp,
                                               stamps.static_part,
                                               shell.count,
                                               storage->quad_count,
                                               storage->batch_count,
                                               storage->content_semantic_count,
                                               storage->content_hit_region_count,
                                               renderer->text_effect_count,
                                               renderer->inline_media.count,
                                               retention_key.dpi,
                                               retention_key.atlas_evicted_entries,
                                               retention_key.atlas_full_resets,
                                               ~0u, // committed with the build below
                                               0,
                                               shell_prefix.reuses,
                                               renderer->text_effect_animated,
                                               shell_prefix.scroll_hint};
        shell_prefix.static_marks = static_marks;
        shell_prefix.rows_marks = rows_marks;
        const u32 full_quad_capacity = storage->quad_capacity;
        const u32 full_batch_capacity = storage->batch_capacity;
        const u32 popup_quad_reserve = reservation.quads;
        if (popup_quad_reserve < full_quad_capacity - storage->quad_count) {
            storage->quad_capacity = maximum(storage->quad_count, full_quad_capacity - popup_quad_reserve);
        } else {
            storage->quad_capacity = storage->quad_count;
        }
        if (reservation.batches < full_batch_capacity - storage->batch_count) {
            storage->batch_capacity = maximum(storage->batch_count, full_batch_capacity - reservation.batches);
        } else {
            storage->batch_capacity = storage->batch_count;
        }
#if defined(MAICORD_TOUCH_SHELL)
        // The timeline's glyphs (stretch_pose.hpp): its bars' glyphs, clipped inside it too, follow them.
        renderer->stretch.text_first = storage->quad_count;
#endif
        if (include_messages) {
            const u32 first_quad = storage->quad_count, first_batch = storage->batch_count;
            const u32 room = storage->quad_capacity - first_quad;
            // Parked messages go where their raster would put them when it would
            // place them alike: after the same semantic, hit, effect and flag
            // counts (the indices they hold), with room for every check and
            // write of their commands (the room they were rastered with, or more
            // than one command can ask) and for their batches, and no row batch
            // with the clip their first batch was made with to join.
            const u32 command_quads = storage->glyph_capacity + storage->decoration_capacity;
            const bool moved =
                parked.parked && storage->content_semantic_count == parked.rows_semantics &&
                storage->content_hit_region_count == parked.rows_hits &&
                renderer->text_effect_count == parked.rows_effects &&
                renderer->inline_media.count == parked.rows_inline_flags &&
                (room >= prefix.room || (room >= parked.quads && room - parked.quads >= command_quads)) &&
                storage->batch_capacity - first_batch >= parked.batches &&
                !(parked.quads && first_batch &&
                  ui_rect_equal(storage->batches[first_batch - 1].clip, prefix.first_clip));
            if (moved) {
                const u32 from_quads = full_quad_capacity - parked.quads;
                const u32 from_batches = full_batch_capacity - parked.batches;
                copy_bytes(storage->quads + first_quad, storage->quads + from_quads,
                           parked.quads * static_cast<u32>(sizeof(GlyphQuad)));
                for (u32 index = 0; index < parked.batches; ++index) {
                    GlyphDrawBatch batch = storage->batches[from_batches + index];
                    batch.first_quad = batch.first_quad - parked.rows_quads + first_quad;
                    storage->batches[first_batch + index] = batch;
                }
                storage->quad_count = first_quad + parked.quads;
                storage->batch_count = first_batch + parked.batches;
                storage->content_semantic_count = prefix.semantics;
                storage->content_hit_region_count = prefix.hits;
                renderer->text_effect_count = prefix.effects;
                renderer->inline_media.count = prefix.inline_flags;
                renderer->text_effect_animated = renderer->text_effect_animated || prefix.message_animated;
            } else {
                // Text projection also contains offscreen overscan commands so
                // their real heights are known before scrolling reveals them. Only
                // those visible, or near the viewport while scrolling, are shaped
                // and uploaded.
                const UiRect viewport = renderer->message_scene ? renderer->message_scene->viewport : UiRect{};
                const float margin = presentation->scroll_moving ? kMessageTextRasterMarginDips : 0.0f;
                const UiRect band{viewport.left, viewport.top - margin, viewport.right, viewport.bottom + margin};
                const u32 effects = renderer->text_effect_count;
                const bool animated = renderer->text_effect_animated;
                const u16 substitutions = storage->substitutions;
                renderer->text_effect_animated = false;
                // The selection is held by message ids and offsets; this build's commands place it.
                const MessageTextSelectionSpan selection =
                    message_text_selection_span(renderer->message_text_selection, *presentation);
                // The batches a command opens under its own clip (a glyph crosses it) take that clip again at each
                // scroll step; a batch under another clip, or more of them than the renderer holds, rasters again.
                renderer->text_message_clipped_count = 0;
                bool clipped_kept = true;
                for (u32 index = 0; index < presentation->command_count; ++index) {
                    const MessageTextCommand& command = presentation->commands[index];
                    if (renderer->message_scene && !ui_rect_intersects(command.clip, band)) continue;
                    const u32 batches = storage->batch_count;
                    if (!append_message_text_command(renderer, presentation, command, index, theme, shown,
                                                     atlas_invalidated, false, false, &selection) ||
                        *atlas_invalidated) {
                        storage->quad_capacity = full_quad_capacity;
                        storage->batch_capacity = full_batch_capacity;
                        return false;
                    }
                    for (u32 batch = batches; batch < storage->batch_count; ++batch) {
                        const UiRect& clip = storage->batches[batch].clip;
                        if (ui_rect_equal(clip, viewport)) continue;
                        u8& count = renderer->text_message_clipped_count;
                        clipped_kept = clipped_kept && ui_rect_equal(clip, command.clip) &&
                                       count < D3D11Renderer::kTextMessageClippedBatches;
                        if (clipped_kept)
                            renderer->text_message_clipped[count++] = {static_cast<u16>(batch - first_batch),
                                                                       static_cast<u16>(index)};
                    }
                }
                // What a later build that only moves these messages checks, read
                // before the viewport bounds their batches.
                prefix.room = room;
                prefix.audio_owner = omitted_audio_owner(*renderer, shown);
                prefix.poll_owner = omitted_poll_owner(*renderer, shown);
                prefix.viewport = viewport;
                prefix.first_clip = storage->batch_count > first_batch ? storage->batches[first_batch].clip : UiRect{};
                prefix.scroll_moving = presentation->scroll_moving;
                prefix.own_batch = storage->quad_count == first_quad ||
                                   (storage->batch_count > first_batch &&
                                    storage->batches[first_batch].first_quad == first_quad);
                prefix.message_animated = renderer->text_effect_animated;
                prefix.substituted = storage->substitutions != substitutions || substitutions == 0xFFFF;
                renderer->text_effect_animated = renderer->text_effect_animated || animated;
                // Row clips extend past the viewport; it bounds every message batch.
                for (u32 index = first_batch; renderer->message_scene && index < storage->batch_count; ++index) {
                    UiRect& clip = storage->batches[index].clip;
                    clip = ui_rect_intersection(clip, viewport);
                }
                const bool viewport_only = effects == renderer->text_effect_count && clipped_kept;
                renderer->text_message_builds = presentation->builds;
                renderer->text_message_shift_base = presentation->scroll_shift_dips;
                renderer->text_message_shift_px = 0;
                renderer->text_message_shiftable = viewport_only && presentation->scroll_moving;
            }
        }
        storage->quad_capacity = full_quad_capacity;
        storage->batch_capacity = full_batch_capacity;
        renderer->text_message_serial = storage->rebuilds + 1;
        if (include_messages && messages && ui_widget_manager_resolve(messages->widgets, messages->root)) {
            prefix.storage = storage;
            prefix.message_root = {&messages->widgets, messages->root};
            prefix.quads = storage->quad_count;
            prefix.batches = storage->batch_count;
            prefix.semantics = storage->content_semantic_count;
            prefix.hits = storage->content_hit_region_count;
            prefix.effects = renderer->text_effect_count;
            prefix.inline_flags = renderer->inline_media.count;
            prefix.animated = renderer->text_effect_animated;
        }
    }
    renderer->overlay_text_first_batch = storage->batch_count;
    renderer->form_text_first_batch = ~0u;
    renderer->menu_text_first_batch = ~0u;
    renderer->toast_text_first_batch = ~0u;
#if defined(MAICORD_TOUCH_SHELL)
    renderer->in_app_notice_text_end_batch = ~0u;
#endif
    renderer->timeline_text_end_batch = renderer->unread_banner_text_end_batch =
        renderer->friends_requests_text_end_batch = storage->batch_count;
    renderer->media_picker_text_first_batch = renderer->media_picker_text_end_batch = storage->batch_count;
    reset_motion_text_ranges(renderer, storage->batch_count);
    raster.overlay = true;
    UiTextEmitter overlay_raster{};
    TextOverlayBoundaries raster_boundaries{};
    ui_text_emitter_initialize(&overlay_raster, raster_text_command, &raster);
#if defined(MAICORD_TOUCH_SHELL)
    // While a phone's expression keyboard is up (on Android any picker: a tablet's popover too), its grid and the other
    // overlays draw at most a budget of new colour glyphs a build, and on Android the decode worker decodes them. The
    // desktop picker draws all of them at once.
    const UiMediaPickerScene* picker = renderer->media_picker_scene;
#if defined(__ANDROID__)
    if (picker && picker->active)
#else
    if (picker && picker->active && picker->sheet)
#endif
        d3d11_glyph_text_begin_color_budget(&renderer->glyph_text);
#endif
    const bool overlay_built =
        g_overlay_text_withheld ||
        (project_overlay_text(renderer, shown, theme, &overlay_raster, &raster_boundaries) &&
         overlay_raster.signature == overlay.signature && overlay_raster.count == overlay.count &&
         bytes_equal(&raster_boundaries, &boundaries, kComparedOverlayBoundaryBytes));
#if defined(MAICORD_TOUCH_SHELL)
    d3d11_glyph_text_end_color_budget(&renderer->glyph_text);
#endif
    if (!overlay_built) return false;
    for (u32 index = 0; index < kOverlayEndBoundaryCount; ++index) {
        const auto& entry = kOverlayBatchBoundaries[index];
        if (overlay_boundary(boundaries, entry) == overlay.count)
            overlay_batch(renderer, entry) = storage->batch_count;
    }
#if defined(MAICORD_TOUCH_SHELL)
    // The timeline's glyphs end where its inline controls' (a video's labels, an audio card's, a poll's) do: they lead
    // the overlay stream, follow the message text and belong to their row.
    renderer->stretch.text_end = renderer->timeline_text_end_batch < storage->batch_count
                                     ? storage->batches[renderer->timeline_text_end_batch].first_quad
                                     : storage->quad_count;
#endif
    // A boundary at end-of-stream has no command callback. Publish its batch
    // endpoint, including settings without an active popup.
    if (boundaries.form_start == overlay.count) renderer->form_text_first_batch = storage->batch_count;
    if (boundaries.forum_end == overlay.count) renderer->forum_text_end_batch = storage->batch_count;
    if (prefix.storage) prefix.build_serial = storage->rebuilds + 1;
    if (prefix.shell.storage) {
        prefix.shell.build_serial = storage->rebuilds + 1;
        // An overlay-only rebuild keeps the shell; its scenes may have moved
        // without changing a glyph (a hover with no text effect).
        prefix.shell.scene_stamp = scene_stamp;
        prefix.shell.static_stamp = stamps.static_part;
    }
    if (reuse) saturating_increment(prefix.overlay_builds);
    else saturating_increment(prefix.base_builds);
    storage->last_error = RendererTextBuildError::none;
    renderer->content_text_retention.key = retention_key;
    renderer->content_text_retention.valid = true;
    prefix.shell.retention_generation = renderer->content_text_retention.generation;
    d3d11_renderer_commit_interaction_text_state(renderer, shown);
    return true;
}

void discard_content_text(D3D11Renderer* renderer) noexcept {
    renderer->content_text->quad_count = 0;
    renderer->content_text->batch_count = 0;
    renderer->content_text->content_semantic_count = 0;
    renderer->content_text->content_hit_region_count = 0;
    renderer->text_effect_count = 0;
    renderer->text_effect_animated = false;
    renderer->content_text_prefix.storage = nullptr;
    renderer->content_text_prefix.shell.storage = nullptr;
    renderer->overlay_text_first_batch = 0;
    renderer->text_stable_quads = 0;
    reset_motion_text_ranges(renderer, 0);
    content_text_retention_invalidate(&renderer->content_text_retention);
}

void discard_retained_overlay_text(D3D11Renderer* renderer) noexcept {
    RendererTextStorage* storage = renderer->content_text;
    if (renderer->overlay_text_first_batch > storage->batch_count) return;
    storage->batch_count = renderer->overlay_text_first_batch;
    storage->quad_count = storage->batch_count == 0
                              ? 0
                              : storage->batches[storage->batch_count - 1].first_quad +
                                    storage->batches[storage->batch_count - 1].quad_count;
    const auto& prefix = renderer->content_text_prefix;
    if (prefix.storage == storage && prefix.batches == storage->batch_count &&
        prefix.quads == storage->quad_count && prefix.semantics <= storage->content_semantic_count &&
        prefix.hits <= storage->content_hit_region_count) {
        storage->content_semantic_count = prefix.semantics;
        storage->content_hit_region_count = prefix.hits;
        renderer->inline_media.count = prefix.inline_flags;
        renderer->text_effect_count = prefix.effects;
        renderer->text_effect_animated = prefix.animated;
    } else {
        renderer->inline_media.count = 0;
    }
    renderer->overlay_text_first_batch = storage->batch_count;
    renderer->form_text_first_batch = ~0u;
    reset_motion_text_ranges(renderer, storage->batch_count);
    content_text_retention_invalidate(&renderer->content_text_retention);
}

} // namespace

namespace {
// The fields holding the committed revision of each interaction text source,
// in the order interaction_text_source_values computes them.
constexpr u32 kInteractionTextSourceOffsets[]{
    offsetof(D3D11Renderer, interaction_text_forum_form_revision),
    offsetof(D3D11Renderer, interaction_text_theme_editor_revision),
    offsetof(D3D11Renderer, interaction_text_settings_revision),
    offsetof(D3D11Renderer, interaction_text_active_mask),
    offsetof(D3D11Renderer, interaction_text_thread_browser_revision),
    offsetof(D3D11Renderer, interaction_text_thread_browser_publication),
    offsetof(D3D11Renderer, interaction_text_video_revision),
    offsetof(D3D11Renderer, interaction_text_audio_revision),
    offsetof(D3D11Renderer, interaction_text_poll_revision),
    offsetof(D3D11Renderer, interaction_text_poll_voters_revision),
    offsetof(D3D11Renderer, interaction_text_tooltip_revision),
    offsetof(D3D11Renderer, interaction_text_unread_banner_revision),
    offsetof(D3D11Renderer, interaction_text_toast_revision),
    offsetof(D3D11Renderer, interaction_text_search_revision),
    offsetof(D3D11Renderer, interaction_text_pinned_messages_revision),
    offsetof(D3D11Renderer, interaction_text_quick_switcher_revision),
    offsetof(D3D11Renderer, interaction_text_inbox_revision),
    offsetof(D3D11Renderer, interaction_text_message_forward_revision),
    offsetof(D3D11Renderer, interaction_text_download_revision),
    offsetof(D3D11Renderer, interaction_text_shortcuts_revision),
    offsetof(D3D11Renderer, interaction_text_call_revision),
    offsetof(D3D11Renderer, interaction_text_stream_card_revision),
    offsetof(D3D11Renderer, interaction_text_guild_card_revision),
    offsetof(D3D11Renderer, interaction_text_media_picker_revision),
    offsetof(D3D11Renderer, interaction_text_expression_card_revision),
    offsetof(D3D11Renderer, interaction_text_go_live_revision),
    offsetof(D3D11Renderer, interaction_text_friends_revision),
    offsetof(D3D11Renderer, interaction_text_friends_requests_revision),
    offsetof(D3D11Renderer, interaction_text_profile_revision),
    offsetof(D3D11Renderer, interaction_text_image_viewer_revision),
    offsetof(D3D11Renderer, interaction_text_action_bar_revision),
    offsetof(D3D11Renderer, interaction_text_popup_revision),
    offsetof(D3D11Renderer, interaction_text_reaction_viewer_revision),
    offsetof(D3D11Renderer, interaction_text_form_revision),
    offsetof(D3D11Renderer, interaction_text_names_card_revision),
    offsetof(D3D11Renderer, interaction_text_media_page_revision),
#if defined(MAICORD_TOUCH_SHELL)
    offsetof(D3D11Renderer, interaction_text_in_app_notice_revision),
#endif
};
constexpr u32 kInteractionTextSourceCount = sizeof(kInteractionTextSourceOffsets) / sizeof(u32);
// Sources 0 to 25 apply on every page; 26 to 33 are friends, friends requests, profile, image viewer,
// action bar, popup, reaction viewer and form; 34 is the names card and 35 the media page; 36 the in-app notification
// (touch).
constexpr u32 kInteractionTextProfileSource = 28, kInteractionTextActionBarSource = 30,
              kInteractionTextPopupSource = 31, kInteractionTextFormSource = 33;
constexpr u64 kInteractionTextStaticSources = (1ull << 26) - 1,
              kInteractionTextAllSources = (1ull << kInteractionTextSourceCount) - 1;
// Sources 5 to 9 are 64-bit fields; the rest are 32-bit.
constexpr u32 kInteractionTextWideSources = 0x3E0u;
static_assert(sizeof(D3D11Renderer::interaction_text_thread_browser_publication) == sizeof(u64) &&
              sizeof(D3D11Renderer::interaction_text_video_revision) == sizeof(u64) &&
              sizeof(D3D11Renderer::interaction_text_audio_revision) == sizeof(u64) &&
              sizeof(D3D11Renderer::interaction_text_poll_revision) == sizeof(u64) &&
              sizeof(D3D11Renderer::interaction_text_poll_voters_revision) == sizeof(u64) &&
              sizeof(D3D11Renderer::interaction_text_media_picker_revision) == sizeof(u32));

// The sources a surface switches on in the active mask (the modal dialogs share one).
struct ActiveBit {
    u32 surfaces, bit;
};
constexpr ActiveBit kActiveBits[]{
    {d3d11_surface_video, 1u << 9},
    {d3d11_surface_tooltip, 1u << 10},
    {d3d11_surface_search, 1u << 11},
    {d3d11_surface_media_picker, 1u << 12},
    {d3d11_surface_theme_editor, 1u << 13},
    {d3d11_surface_pinned_messages, 1u << 14},
    {d3d11_surface_quick_switcher | d3d11_surface_message_forward | d3d11_surface_download |
         d3d11_surface_go_live,
     1u << 15},
    {d3d11_surface_audio, 1u << 17},
    {d3d11_surface_poll, 1u << 18},
    {d3d11_surface_poll_voters, 1u << 19},
    {d3d11_surface_unread_banner, 1u << 20},
    {d3d11_surface_call, 1u << 21},
    {d3d11_surface_stream_card, 1u << 22},
    {d3d11_surface_guild_card, 1u << 23},
    {d3d11_surface_toast, 1u << 24},
#if defined(MAICORD_TOUCH_SHELL)
    {d3d11_surface_in_app_notice, 1u << 24},
#endif
    {d3d11_surface_expression_card, 1u << 25},
    {d3d11_surface_names_card, 1u << 26},
    {d3d11_surface_media_page, 1u << 27},
};
u32 interaction_text_active_mask(const D3D11Renderer& renderer, u32 shown) noexcept {
    if (shown & d3d11_surface_settings_page)
        return (d3d11_renderer_forum_form_active(renderer) ? d3d11_interaction_text_forum_form : 0) |
               (1u << 6) | (d3d11_renderer_settings_popup(renderer) ? d3d11_interaction_text_popup : 0) |
               (d3d11_renderer_text_form_active(renderer) ? d3d11_interaction_text_form : 0) |
               ((shown & d3d11_surface_toast) ? 1u << 24 : 0)
#if defined(MAICORD_TOUCH_SHELL)
               | ((shown & d3d11_surface_in_app_notice) ? 1u << 24 : 0)
#endif
        ;
    u32 mask = 0;
    for (const auto& active : kActiveBits)
        if (shown & active.surfaces) mask |= active.bit;
    const bool friends = d3d11_renderer_active(renderer.friends_scene);
    if (friends) mask |= 1u << 7;
    if (d3d11_renderer_active(renderer.friends_requests_scene)) mask |= 1u << 8;
    if (d3d11_renderer_active(renderer.profile_scene)) mask |= 1u << 5;
    if (d3d11_renderer_active(renderer.image_viewer)) mask |= 1u << 4;
    if (!friends && !(shown & (d3d11_surfaces_content_panel | d3d11_surface_call | d3d11_surface_media_page)) &&
        d3d11_renderer_active(renderer.message_action_bar))
        mask |= d3d11_interaction_text_action_bar;
    if (d3d11_renderer_active(renderer.popup_scene)) mask |= d3d11_interaction_text_popup;
    if (d3d11_renderer_active(renderer.reaction_viewer)) mask |= d3d11_interaction_text_reaction_viewer;
    if (d3d11_renderer_text_form_active(renderer)) mask |= d3d11_interaction_text_form;
    if (d3d11_renderer_forum_form_active(renderer)) mask |= d3d11_interaction_text_forum_form;
    return mask;
}

// The surfaces whose scene revision is a source of its own: the source's slot, where the scene is bound in the
// renderer and where its (32-bit) revision lies.
struct SurfaceRevision {
    u32 surface, scene;
    u16 revision;
    u8 source;
};
constexpr SurfaceRevision kSurfaceRevisions[]{
    {d3d11_surface_tooltip, offsetof(D3D11Renderer, tooltip_scene), offsetof(UiTooltipScene, revision), 10},
    {d3d11_surface_unread_banner, offsetof(D3D11Renderer, unread_banner_scene),
     offsetof(UiUnreadBannerScene, revision), 11},
    {d3d11_surface_toast, offsetof(D3D11Renderer, toast_scene), offsetof(UiToastScene, revision), 12},
    {d3d11_surface_search, offsetof(D3D11Renderer, search_scene), offsetof(UiSearchScene, revision), 13},
    {d3d11_surface_pinned_messages, offsetof(D3D11Renderer, pinned_messages_scene),
     offsetof(UiPinnedMessagesScene, revision), 14},
    {d3d11_surface_quick_switcher, offsetof(D3D11Renderer, quick_switcher_scene),
     offsetof(UiQuickSwitcherScene, revision), 15},
    {d3d11_surface_inbox, offsetof(D3D11Renderer, inbox_scene), offsetof(UiInboxScene, revision), 16},
    {d3d11_surface_message_forward, offsetof(D3D11Renderer, message_forward_scene),
     offsetof(UiMessageForwardScene, revision), 17},
    {d3d11_surface_download, offsetof(D3D11Renderer, download_scene), offsetof(UiDownloadScene, revision), 18},
    {d3d11_surface_shortcuts, offsetof(D3D11Renderer, shortcuts_scene), offsetof(UiShortcutsScene, revision), 19},
    {d3d11_surface_call, offsetof(D3D11Renderer, call_scene), offsetof(UiCallScene, revision), 20},
    {d3d11_surface_stream_card, offsetof(D3D11Renderer, stream_card_scene),
     offsetof(UiStreamCardScene, revision), 21},
    {d3d11_surface_guild_card, offsetof(D3D11Renderer, guild_card_scene), offsetof(UiGuildCardScene, revision), 22},
    {d3d11_surface_media_picker, offsetof(D3D11Renderer, media_picker_scene),
     offsetof(UiMediaPickerScene, revision), 23},
    {d3d11_surface_expression_card, offsetof(D3D11Renderer, expression_card_scene),
     offsetof(UiExpressionCardScene, revision), 24},
    {d3d11_surface_go_live, offsetof(D3D11Renderer, go_live_scene), offsetof(UiGoLiveScene, revision), 25},
    {d3d11_surface_names_card, offsetof(D3D11Renderer, names_card_scene), offsetof(UiNamesCardScene, revision),
     34},
    {d3d11_surface_media_page, offsetof(D3D11Renderer, media_page), offsetof(UiImageViewer, revision), 35},
#if defined(MAICORD_TOUCH_SHELL)
    {d3d11_surface_in_app_notice, offsetof(D3D11Renderer, in_app_notice_scene),
     offsetof(UiInAppNoticeScene, revision), 36},
#endif
};
static_assert(sizeof(UiTooltipScene::revision) == 4 && sizeof(UiUnreadBannerScene::revision) == 4 &&
              sizeof(UiToastScene::revision) == 4 && sizeof(UiSearchScene::revision) == 4 &&
              sizeof(UiPinnedMessagesScene::revision) == 4 && sizeof(UiQuickSwitcherScene::revision) == 4 &&
              sizeof(UiInboxScene::revision) == 4 && sizeof(UiMessageForwardScene::revision) == 4 &&
              sizeof(UiDownloadScene::revision) == 4 && sizeof(UiShortcutsScene::revision) == 4 &&
              sizeof(UiCallScene::revision) == 4 && sizeof(UiStreamCardScene::revision) == 4 &&
              sizeof(UiGuildCardScene::revision) == 4 && sizeof(UiMediaPickerScene::revision) == 4 &&
              sizeof(UiExpressionCardScene::revision) == 4 && sizeof(UiGoLiveScene::revision) == 4 &&
              sizeof(UiNamesCardScene::revision) == 4 && sizeof(UiImageViewer::revision) == 4);

// Fills the revision of every interaction text source and returns the mask of the sources that
// apply: the settings page tracks only the popup, profile overlay and form of the page-dependent ones.
u64 interaction_text_source_values(const D3D11Renderer& renderer, u32 shown, u64* values) noexcept {
    const bool thread_browser = (shown & d3d11_surface_thread_browser) != 0;
    values[0] = renderer.forum_form && renderer.forum_form->scene ? renderer.forum_form->scene->revision : 0;
    values[1] = (shown & d3d11_surface_theme_editor) ? renderer.theme_editor_scene->revision : 0;
    values[2] = renderer.settings_scene ? renderer.settings_scene->revision : 0;
    values[3] = interaction_text_active_mask(renderer, shown);
    // A content page's revision covers its scroll: the thread browser's slot holds it while the browser is closed.
    values[4] = thread_browser                                ? renderer.thread_browser_scene->revision
                : (shown & d3d11_surface_content_page) != 0 ? renderer.content_page->revision
                                                              : 0;
    values[5] = thread_browser ? renderer.thread_browser_scene->source_publication : 0;
    values[6] = (shown & (d3d11_surface_video | d3d11_surface_viewer_video | d3d11_surface_page_video))
                    ? ui_video_scene_text_paint_revision(*renderer.video_scene)
                    : 0;
    values[7] = (shown & d3d11_surface_audio) ? ui_audio_scene_text_revision(*renderer.audio_scene) : 0;
    values[8] = (shown & d3d11_surface_poll) ? ui_poll_scene_text_revision(*renderer.poll_scene) : 0;
    values[9] =
        (shown & d3d11_surface_poll_voters) ? ui_poll_voters_scene_text_revision(*renderer.poll_voters_scene) : 0;
    for (const auto& entry : kSurfaceRevisions) {
        const u8* const scene =
            (shown & entry.surface)
                ? *reinterpret_cast<const u8* const*>(reinterpret_cast<const u8*>(&renderer) + entry.scene)
                : nullptr;
        values[entry.source] = scene ? *reinterpret_cast<const u32*>(scene + entry.revision) : 0;
    }
    values[kInteractionTextFormSource] =
        renderer.text_form && renderer.text_form->scene ? renderer.text_form->scene->revision : 0;
    if (shown & d3d11_surface_settings_page) {
        const auto* popup = d3d11_renderer_settings_popup(renderer);
        values[kInteractionTextPopupSource] = popup ? popup->revision : 0;
        values[kInteractionTextProfileSource] = d3d11_renderer_settings_overlay_revision(renderer);
        return kInteractionTextStaticSources | 1ull << kInteractionTextProfileSource |
               1ull << kInteractionTextPopupSource | 1ull << kInteractionTextFormSource
#if defined(MAICORD_TOUCH_SHELL)
               | 1ull << 36
#endif
            ;
    }
    values[26] = renderer.friends_scene ? renderer.friends_scene->revision : 0;
    values[27] = renderer.friends_requests_scene ? renderer.friends_requests_scene->revision : 0;
    values[kInteractionTextProfileSource] = renderer.profile_scene ? renderer.profile_scene->revision : 0;
    values[29] = renderer.image_viewer ? renderer.image_viewer->revision : 0;
    values[kInteractionTextActionBarSource] =
        renderer.message_action_bar ? renderer.message_action_bar->revision : 0;
    values[kInteractionTextPopupSource] = renderer.popup_scene ? renderer.popup_scene->revision : 0;
    values[32] = renderer.reaction_viewer ? renderer.reaction_viewer->revision : 0;
    return kInteractionTextAllSources;
}
// Stores every applying source's revision, each bit flipped by `flip`: 0 commits the state, all ones (invalidate)
// stores values no source holds. Inlined so each caller keeps its own loop without the flip.
__forceinline void store_interaction_text_state(D3D11Renderer* renderer, u32 shown, u64 flip) noexcept {
    u64 values[kInteractionTextSourceCount];
    const u64 used = interaction_text_source_values(*renderer, shown, values);
    for (u32 i = 0; i < kInteractionTextSourceCount; ++i) {
        if (!(used >> i & 1u)) continue;
        u8* field = reinterpret_cast<u8*>(renderer) + kInteractionTextSourceOffsets[i];
        if (kInteractionTextWideSources >> i & 1u) *reinterpret_cast<u64*>(field) = values[i] ^ flip;
        else *reinterpret_cast<u32*>(field) = static_cast<u32>(values[i] ^ flip);
    }
}
} // namespace

void d3d11_renderer_commit_interaction_text_state(D3D11Renderer* renderer, u32 shown) noexcept {
    store_interaction_text_state(renderer, shown, 0);
}

namespace {
// A rebuild that could not finish writes one rate-limited line with the failure's counts and capacities, never text.
// First it marks the text stale: the text layer was dropped or left short, so nothing the interaction sources
// committed describes it any more, every "is the text current?" check (a settings page's revision, the stale-overlay
// suppression, the account refresh) fails and the next one rebuilds. Without this a failed build left the settings
// page "current" with an empty text layer until something changed its revision (a resize).
void text_rebuild_failed(D3D11Renderer* renderer, u32 shown, TextDiagnostic kind, u32 attempts) noexcept {
    store_interaction_text_state(renderer, shown, ~0ull);
    u32 suppressed = 0;
    if (!text_diagnostic_due(kind, &suppressed)) return;
    const auto& s = *renderer->content_text;
    const auto& a = renderer->glyph_text.allocator;
    const u64 values[]{static_cast<u64>(kind),
                       static_cast<u64>(s.last_error),
                       static_cast<u64>(s.last_shape_error),
                       d3d11_glyph_text_append_failure(),
                       attempts,
                       suppressed,
                       s.quad_count,
                       s.quad_capacity,
                       s.batch_count,
                       s.batch_capacity,
                       s.content_semantic_count,
                       s.content_semantic_capacity,
                       s.content_hit_region_count,
                       s.content_hit_region_capacity,
                       a.entry_count,
                       a.entry_capacity,
                       a.row_count,
                       a.row_capacity,
                       a.evicted_entries,
                       a.full_resets,
                       s.rejected,
                       s.substitutions};
    LogEvent("content_text_rebuild_failed")
        .fields("kind\0build_error\0shape_error\0append_failure\0attempts\0suppressed\0quads\0quad_capacity\0batches\0"
                "batch_capacity\0semantics\0semantic_capacity\0hit_regions\0hit_capacity\0atlas_entries\0"
                "atlas_entry_capacity\0atlas_rows\0atlas_row_capacity\0atlas_evictions\0atlas_resets\0rejected\0"
                "substitutions",
                values)
        .write(LogLevel::error, "render");
}
} // namespace

bool d3d11_renderer_interaction_text_state_current(const D3D11Renderer& renderer) noexcept {
    const u32 shown = d3d11_renderer_frame_surfaces(renderer);
    u64 values[kInteractionTextSourceCount];
    u64 used = interaction_text_source_values(renderer, shown, values);
    // Friends, the thread browser, a content page and a media page hide the action bar.
    if (d3d11_renderer_active(renderer.friends_scene) ||
        (shown & (d3d11_surfaces_content_panel | d3d11_surface_media_page)))
        used &= ~(1ull << kInteractionTextActionBarSource);
    for (u32 i = 0; i < kInteractionTextSourceCount; ++i) {
        if (!(used >> i & 1u)) continue;
        const u8* field = reinterpret_cast<const u8*>(&renderer) + kInteractionTextSourceOffsets[i];
        if ((kInteractionTextWideSources >> i & 1u ? *reinterpret_cast<const u64*>(field)
                                                    : *reinterpret_cast<const u32*>(field)) != values[i])
            return false;
    }
    return true;
}

void renderer_project_accessible_text(D3D11Renderer* renderer, const Theme& theme, UiTextConsumeFunction consume,
                                      void* context) noexcept {
    if (renderer->login_visible) return;
    const u32 shown = d3d11_renderer_frame_surfaces(*renderer);
    const bool shell_ready = d3d11_renderer_login_form_text(*renderer) || (shown & d3d11_surface_settings_page) ||
                             (renderer->ui_scene && renderer->ui_scene->count && renderer->shell_navigation_scene &&
                              renderer->chat_state && renderer->navigation_view);
    UiTextEmitter shell{}, overlay{};
    TextOverlayBoundaries boundaries{};
    ui_text_emitter_initialize(&shell, consume, context);
    ui_text_emitter_initialize(&overlay, consume, context);
    if (shell_ready && project_shell_static_text(renderer, shown, theme, &shell))
        project_shell_member_text(renderer, shown, theme, &shell);
    project_overlay_text(renderer, shown, theme, &overlay, &boundaries);
}

bool renderer_refresh_interaction_text(D3D11Renderer* renderer, const Theme& theme) noexcept {
    if (renderer->login_visible || !renderer->content_text) return true;
    // Emoji a build left for later draw in the frame's interaction text check alone (once the budget allows more, or
    // the worker decoded one): the sources stay current, so no surface's own revision check builds the text in another
    // stage of the frame.
#if defined(MAICORD_TOUCH_SHELL)
    if (!d3d11_glyph_text_color_due(renderer->glyph_text) && d3d11_renderer_interaction_text_state_current(*renderer))
#else
    if (d3d11_renderer_interaction_text_state_current(*renderer))
#endif
        return true;
    return renderer_rebuild_content_text(renderer, theme);
}

// The text system of `face`: the body system with the face's format, tracking and weight, at the chat size for chat
// faces.
TextSystem renderer_text_system(D3D11Renderer* renderer, UiTextFace face) noexcept {
    auto system = renderer->glyph_text.system;
    auto* owner = renderer->typography_owner;
    const u32 index = static_cast<u32>(ui_text_face_base(face));
    if (index >= static_cast<u32>(UiTextFace::count)) return system;
    u32* formats = renderer->native_text_faces;
    // Chat text takes Text size in chat as its em, with formats of that size; at the body size it is the same text.
    const bool chat = ui_text_face_is_chat(face) && owner && ui_theme_chat_size(owner->policy.value) != system.em_size;
    if (chat) {
        system.em_size = ui_theme_chat_size(owner->policy.value);
        formats = owner->native_chat_faces;
    } else if (!index) {
        return system;
    }
    if (index == static_cast<u32>(UiTextFace::mono) && owner) {
        const auto selected = static_cast<u32>(owner->policy.value.code_face);
        system.native_format = chat ? face_format(system, selected, &formats[index]) : owner->native_code_format;
        system.tracking = kFontTracking[selected];
        system.fixed_weight = selected >= kSystemFaces;
    } else {
        // The body face of `normal` keeps the body system's tracking and weight.
        system.native_format =
            face_format(system, index ? index : static_cast<u32>(owner->policy.value.body_face), &formats[index]);
        if (index) {
            system.tracking = kFontTracking[index];
            system.fixed_weight = index >= kSystemFaces;
        }
    }
    return chat && !system.native_format ? renderer->glyph_text.system : system;
}

bool renderer_prepare_typography(D3D11Renderer* renderer, const UiThemeTypography& value,
                                 RendererTypographyCandidate* candidate) noexcept {
    if (candidate->prepared || !renderer->glyph_text.ready ||
        !ui_theme_typography_valid(value))
        return false;
    const auto& source = renderer->glyph_text.system;
    const UiThemeTypography defaults{};
    const auto& current = renderer->typography_owner ? renderer->typography_owner->policy.value : defaults;
    RendererTypographyCandidate prepared{nullptr, renderer, native_text_format_identity(source),
                                         renderer->typography_revision, true};
    if (ui_theme_typography_equal(current, value)) {
        *candidate = prepared;
        return true;
    }
    if (renderer->typography_revision == ~u32{0}) return false;
    auto* owner = static_cast<RendererTypographyOwner*>(
        commit_pages(sizeof(RendererTypographyOwner)));
    if (!owner) return false;
    // Fresh zeroed storage supplies the system fields; policy defaults are replaced below.
    static_assert(is_trivial_v<TextSystem>);
    owner->policy.value = value;
    owner->policy.code_fixed_weight = static_cast<u32>(value.code_face) >= kSystemFaces;
    auto& system = owner->system;
    system.em_size = value.body_size;
    system.typography = &owner->policy;
    system.tracking = kFontTracking[static_cast<u32>(value.body_face)];
    system.fixed_weight = static_cast<u32>(value.body_face) >= kSystemFaces;
    if (!source.native_fonts || !native_font_session_retain(source.native_fonts)) {
        release_typography_owner(owner);
        return false;
    }
    system.native_fonts = source.native_fonts;
    if (!native_text_context_initialize(&system.native_text, system.native_fonts)) {
        release_typography_owner(owner);
        return false;
    }
    const bool ready_faces =
        prepare_typography_face(*owner, value.body_face, &system.native_format) &&
        prepare_typography_face(*owner, value.code_face, &owner->native_code_format);
    bool ready = ready_faces &&
                 native_text_context_set_code_format(system.native_text, owner->native_code_format) &&
                 native_text_format_prepare(system.native_text, system.native_format) &&
                 native_text_format_prepare(system.native_text, owner->native_code_format);
    if (ready) {
        const auto body =
            text_measure_utf8(&system, {utf8_literal("Typography 012"), {}, 4096, 4096, TextWrapping::no_wrap});
        const TextStyleSpan code_style{0, 14, text_style_monospace};
        const auto code = text_measure_utf8(
            &system, {utf8_literal("Typography 012"), {&code_style, 1}, 4096, 4096, TextWrapping::no_wrap});
        ready = body.ok() && code.ok();
    }
    if (!ready) {
        release_typography_owner(owner);
        return false;
    }
    prepared.owner = owner;
    *candidate = prepared;
    return true;
}

void renderer_discard_typography(RendererTypographyCandidate* candidate) noexcept {
    release_typography_owner(candidate->owner);
    reset_value(candidate);
}

bool renderer_commit_typography(D3D11Renderer* renderer, RendererTypographyCandidate* candidate) noexcept {
    if (!candidate->prepared || candidate->renderer != renderer ||
        candidate->source_revision != renderer->typography_revision ||
        candidate->source_identity != native_text_format_identity(renderer->glyph_text.system))
        return false;
    if (!candidate->owner) {
        reset_value(candidate);
        return true;
    }
    auto* previous_owner = renderer->typography_owner;
    auto previous_system = renderer->glyph_text.system;
    auto* owner = candidate->owner;
    // Edit layouts keep font-independent geometry and owned COM references
    // until their next measurement, where font guards reject stale ones;
    // remeasuring preserves the logical selection and clamped manual scroll.
    message_hit_test_cache_invalidate(&renderer->message_hit_test);
    shaped_text_reset(&renderer->glyph_text.title);
    renderer->glyph_text.title_quad_count = 0;
    if (renderer->content_text) {
        auto& text = *renderer->content_text;
        shaped_text_reset(&text.scratch);
        text.quad_count = text.batch_count = text.content_semantic_count = text.content_hit_region_count =
            0;
    }
    for (auto& handle : renderer->native_text_faces) handle = 0;
    if (renderer->picker_glyph_cache) reset_value(renderer->picker_glyph_cache);
    shaped_text_cache_clear(renderer->shaped_text_cache);
    renderer->glyph_text.system = owner->system;
    reset_value(&owner->system);
    renderer->typography_owner = owner;
    ++renderer->typography_revision;
    // The public measure revision is 16-bit; it wraps to 1, never 0.
    renderer->text_measure_revision = renderer->text_measure_revision == 65535
                                          ? 1
                                          : static_cast<u16>(renderer_text_measure_revision(*renderer) + 1);
    if (renderer->message_measure_cache) ui_text_measure_cache_invalidate(renderer->message_measure_cache);
    if (renderer->search_message_measure_cache &&
        renderer->search_message_measure_cache != renderer->message_measure_cache)
        ui_text_measure_cache_invalidate(renderer->search_message_measure_cache);
    content_text_retention_invalidate(&renderer->content_text_retention);
    renderer->interaction_text_active_mask = ~u32{0};
    renderer->uploaded_text_storage = nullptr;
    renderer->uploaded_text_rebuild = renderer->uploaded_text_quad_count = 0;
    renderer->retained_presentation.valid = false;
    presentation_damage_invalidate_full(&renderer->presentation_damage);
    text_system_release(&previous_system);
    release_typography_owner(previous_owner);
    reset_value(candidate);
    return true;
}

void renderer_release_typography(D3D11Renderer* renderer) noexcept {
    if (renderer->typography_owner &&
        renderer->glyph_text.system.typography == &renderer->typography_owner->policy)
        return;
    release_typography_owner(renderer->typography_owner);
    renderer->typography_owner = nullptr;
}
u32 renderer_typography_revision(const D3D11Renderer& renderer) noexcept {
    return renderer.typography_revision;
}

void renderer_bind_thread_browser_scene(D3D11Renderer* renderer, UiThreadBrowserScene* scene) noexcept {
    if (renderer->thread_browser_scene == scene) return;
    renderer->thread_browser_scene = scene;
    text_edit_layout_invalidate(&renderer->composer_layout);
    content_text_retention_invalidate(&renderer->content_text_retention);
}

void renderer_bind_content_page(D3D11Renderer* renderer, const UiStoreScene* scene, u64 row) noexcept {
    if (renderer->content_page == scene && renderer->content_page_row == row) return;
    renderer->content_page = scene;
    renderer->content_page_row = scene ? row : 0;
    text_edit_layout_invalidate(&renderer->composer_layout);
    content_text_retention_invalidate(&renderer->content_text_retention);
}

bool d3d11_renderer_rebuild_text_mode(D3D11Renderer* renderer, const Theme& theme,
                                      bool include_messages) noexcept {
    const u32 shown = d3d11_renderer_frame_surfaces(*renderer);
    const bool login_form = d3d11_renderer_login_form_text(*renderer);
    const bool settings_active = !login_form && (shown & d3d11_surface_settings_page);
    const bool friends_active = !login_form && !settings_active && renderer->friends_scene &&
                                renderer->friends_scene->active;
    const bool browser_active = !login_form && (shown & d3d11_surfaces_content_panel);
    include_messages = include_messages && !login_form && !settings_active && !friends_active &&
                       !browser_active && renderer->message_scene && renderer->message_scene->active;
    if (!renderer->content_text ||
        (!login_form && !settings_active && (!renderer->chat_state || !renderer->navigation_view)) ||
        !renderer->glyph_text.ready ||
        (include_messages && (!renderer->message_text || !renderer->message_text->active)))
        return false;
    if (!friends_active) reset_value(&renderer->friends_search_geometry);
    if (settings_active || login_form) text_edit_layout_invalidate(&renderer->composer_layout);
    if (include_messages) sync_message_scroll(renderer);
    // Each key of this rebuild holds the theme's signature, hashed again only for a new theme.
    const u64 theme_signature = hash64_mix(renderer_theme_text_signature(theme),
                                           native_text_format_identity(renderer->glyph_text.system));
    // The last attempt keeps what it places: a glyph that no longer fits is left out of this build instead of
    // evicting the glyphs before it, which made every attempt fail and left the text empty until a restart.
    struct KeepResident {
        GlyphAtlasAllocator& atlas;
        ~KeepResident() noexcept { atlas.keep_resident = false; }
    } keep{renderer->glyph_text.allocator};
#if defined(MAICORD_TOUCH_SHELL)
    // A fling's rows of new emoji: a rebuild draws kRendererColorGlyphsPerBuild of them over all its attempts, the
    // next frames the rest (on Android: those the decode worker finished). The text this build keeps lacks the others:
    // no later build may skip it, and a later frame's interaction text check builds it again (the host asks for one
    // when renderer_color_glyphs_due).
    struct ColorBudget {
        D3D11GlyphTextOwner& owner;
        bool& retained;
        ~ColorBudget() noexcept {
            if (d3d11_glyph_text_take_color_deferred(&owner)) retained = false;
        }
    } budget{renderer->glyph_text, renderer->content_text_retention.valid};
    d3d11_glyph_text_begin_color_rebuild(&budget.owner);
#endif
    for (u32 attempt = 0; attempt < 8; ++attempt) {
        keep.atlas.keep_resident = attempt == 7;
        bool atlas_invalidated = false;
        bool storage_modified = false;
        bool prefix_reused = false;
        const bool composer_measured =
            (login_form ||
             ((!renderer->forum_form ||
               forum_post_surface_update(renderer->forum_form, renderer->glyph_text.system)) &&
              (settings_active ? d3d11_renderer_measure_settings_edit(renderer)
                               : ((friends_active || browser_active) ? measure_content_search(renderer)
                                                                     : d3d11_renderer_measure_composer_edit(renderer)) &&
                                     measure_message_search(renderer, shown) && measure_media_picker(renderer, shown) &&
                                     d3d11_renderer_measure_popup_edit(renderer, shown) &&
                                     d3d11_renderer_measure_profile_edit(renderer)))) &&
            (!renderer->text_form || text_form_surface_update(renderer->text_form, renderer->glyph_text.system));
        const bool content_built =
            composer_measured &&
            build_content_text_once(renderer, shown, theme, theme_signature, &atlas_invalidated, &storage_modified,
                                    &prefix_reused, include_messages);
        if (content_built) {
            if (!g_overlay_text_withheld) g_projection_reject_logged = false;
            if (storage_modified) ++renderer->content_text->rebuilds;
            return true;
        }
        if (atlas_invalidated) {
            // Eviction invalidates geometry, not the surviving rasterized tiles.
            // Reserve a full reset for the last attempt if eviction keeps invalidating the build.
            if (attempt == 6) d3d11_glyph_text_reset_atlas(&renderer->glyph_text);
            continue;
        }
        // A longer overlay can exhaust the retained suffix's capacity. Rebuild
        // the base once with the current reservation rather than keeping tails
        // from the previous time/status label or allocating another text bank.
        if (prefix_reused) continue;
        ++renderer->content_text->rejected;
        if (!storage_modified) {
            // Shell/message glyphs may survive a transient scene rejection, but
            // interaction overlays are tied to short-lived widget handles; drop
            // them so no stale hover/popup emoji batch outlives its owner.
            discard_retained_overlay_text(renderer);
            text_rebuild_failed(renderer, shown, TextDiagnostic::rebuild_rejected, attempt + 1);
            return false;
        }
        // A content rebuild writes retained buffers in place; after a
        // capacity, shape or composer failure the partial command stream is
        // dropped so a retry cannot see stale indices.
        discard_content_text(renderer);
        text_rebuild_failed(renderer, shown, TextDiagnostic::rebuild_discarded, attempt + 1);
        return false;
    }
    ++renderer->content_text->rejected;
    renderer->content_text->last_error = RendererTextBuildError::atlas;
    discard_content_text(renderer);
    text_rebuild_failed(renderer, shown, TextDiagnostic::rebuild_atlas, 8);
    return false;
}

} // namespace maicord
