#include "../../support/fake_text_measure.hpp"
#include "maicord/ui/account/friends_scene.hpp"
#include "maicord/ui/chat/messages/mention_badge.hpp"
#include "maicord/ui/shell/text_presentation.hpp"
#include "maicord/core/memory.hpp"
#include "maicord/model/chat/message_composer.hpp"
#include "maicord/ui/guild/rail_scene.hpp"
#include "maicord/ui/chat/composer/message_composer_scene.hpp"
#include "../../support/composer_height_model.hpp"
#include "maicord/ui/widgets/presence.hpp"
#include "maicord/ui/shell/navigation_scene.hpp"

namespace maicord {
namespace text_emitter_probe {
#include "../../support/text_projection_fixture.inc"
struct Comparison {
    const UiTextCommandStream* expected;
    u32 calls = 0, fail_at = ~0u;
    bool equal = true;
};
bool consume(void* context, const UiTextCommand& command, u32 ordinal) noexcept {
    auto& c = *static_cast<Comparison*>(context);
    ++c.calls;
    if (ordinal == c.fail_at) return false;
    if (!c.expected || ordinal >= c.expected->count) { c.equal = false; return false; }
    const auto& e = c.expected->storage[ordinal];
    c.equal &= ordinal + 1 == c.calls && utf8_equal(command.text, e.text) &&
        command.owner.manager == e.owner.manager && command.owner.handle.slot == e.owner.handle.slot &&
        command.owner.handle.generation == e.owner.handle.generation &&
        ui_rect_equal(command.rectangle, e.rectangle) && ui_rect_equal(command.clip, e.clip) &&
        bytes_equal(&command.color, &e.color, sizeof(Color)) && command.style_flags == e.style_flags &&
        command.horizontal_alignment == e.horizontal_alignment && command.vertical_alignment == e.vertical_alignment &&
        command.wrapping == e.wrapping && command.overflow == e.overflow && command.face == e.face &&
        command.effect.kind == e.effect.kind && command.effect.count == e.effect.count &&
        command.effect.animate == e.effect.animate && command.effect.started_ms == e.effect.started_ms &&
        bytes_equal(command.effect.colors, e.effect.colors, sizeof(e.effect.colors)) &&
        command.styles.count == e.styles.count &&
        bytes_equal(command.styles.data, e.styles.data, e.styles.count * sizeof(TextStyleSpan));
    return c.equal;
}
UiTextCommand sample() noexcept {
    auto& f = fixture;
    const auto* home = ui_scene_node(f.shell, UiSemantic::home_button);
    return {utf8_literal("sample"), {&f.shell.widgets, ui_scene_widget(f.shell, UiSemantic::home_button)}, home->rectangle, home->rectangle,
        kDefaultTheme.text_primary, text_style_bold, UiTextAlignment::center, UiTextAlignment::end,
        TextWrapping::no_wrap, TextOverflow::ellipsis, UiTextFace::normal, {}, {f.styles, 2}};
}
bool transient_projection(UiTextOutput* output) noexcept {
    for (u32 index = 0; index < 3; ++index) {
        char label[]{static_cast<char>('A' + index), 'x', 'y'};
        auto command = sample(); command.text = {label, 3};
        UiTextEffect effect{}; effect.kind = 3; effect.count = 8; effect.animate = true;
        effect.started_ms = 100 + index;
        for (u32 color = 0; color < 8; ++color) effect.colors[color] = 0x112233u + color + index;
        command.effect = effect;
        if (!ui_text_output_push_owned(output, command)) return false;
        label[0] = label[1] = label[2] = '!';
    }
    const auto command = sample();
    return ui_mention_badge_text_output(1000, *command.owner.manager, command.owner.handle,
        command.rectangle, command.clip, output);
}
} // namespace text_emitter_probe

void test_text_emitter(void (*check)(bool, const char*) noexcept) noexcept {
    using namespace text_emitter_probe;
    auto& f = fixture;
    const bool initialized = initialize();
    check(initialized, "text emitter: real tall shell and Friends scene initialize");
    if (!initialized) { ui_friends_scene_release(&f.friends); ui_scene_release(&f.shell); return; }
    f.styles[0] = {0, 1, text_style_bold}; f.styles[1] = {1, 2, text_style_subtext};
    UiTextOutput stored{&f.stream, nullptr};
    check(transient_projection(&stored), "text emitter: stored adapter owns transient strings and inline effects");
    Comparison comparison{&f.stream}; UiTextEmitter emitter{};
    UiTextOutput emitted{nullptr, &emitter};
    ui_text_emitter_initialize(&emitter, consume, &comparison);
    check(transient_projection(&emitted) &&
        comparison.equal && comparison.calls == f.stream.count && emitter.signature == f.stream.signature,
        "text emitter: synchronous transient text styles effects and numeric labels equal stored commands in order");
    UiTextEmitter preflight{}; UiTextOutput checked{nullptr, &preflight};
    ui_text_emitter_initialize(&preflight);
    check(transient_projection(&checked) &&
        preflight.signature == emitter.signature && preflight.count == emitter.count,
        "text emitter: callback-free structural preflight preserves complete ordered signature");
    // Session signatures must retain every packed field and every color bit.
    const auto signature_of = [](const UiTextCommand& command) noexcept {
        UiTextEmitter target{};
        UiTextOutput output{nullptr, &target};
        ui_text_emitter_initialize(&target);
        return ui_text_output_push(&output, command) ? target.signature : 0;
    };
    const auto base = sample();
    const u64 base_signature = signature_of(base);
    bool complete_signature = base_signature != 0;
    for (u32 color = 0; color < 8; ++color) {
        for (u32 bit = 0; bit < 32; ++bit) {
            auto changed = base;
            changed.effect.colors[color] ^= 1u << bit;
            complete_signature &= signature_of(changed) != base_signature;
        }
        for (u32 other = color + 1; other < 8; ++other) {
            auto changed = base;
            changed.effect.colors[color] ^= 0x80000000u;
            changed.effect.colors[other] ^= 0x80000000u;
            complete_signature &= signature_of(changed) != base_signature;
        }
    }
    for (u32 bit = 0; bit < 8; ++bit) {
        auto kind = base, count = base;
        kind.effect.kind = static_cast<u8>(1u << bit);
        count.effect.count = static_cast<u8>(1u << bit);
        const auto a = signature_of(kind), b = signature_of(count);
        complete_signature &= a != base_signature && b != base_signature && a != b;
    }
    auto animated = base; animated.effect.animate = true;
    complete_signature &= signature_of(animated) != base_signature;
    auto themed = base; themed.effect.themed_styles = true;
    complete_signature &= signature_of(themed) != base_signature;
    u64 layouts[36]; u32 layout_count = 0;
    for (u32 horizontal = 0; horizontal < 3; ++horizontal)
        for (u32 vertical = 0; vertical < 3; ++vertical)
            for (u32 wrap = 0; wrap < 2; ++wrap)
                for (u32 overflow = 0; overflow < 2; ++overflow) {
                    auto changed = base;
                    changed.horizontal_alignment = static_cast<UiTextAlignment>(horizontal);
                    changed.vertical_alignment = static_cast<UiTextAlignment>(vertical);
                    changed.wrapping = static_cast<TextWrapping>(wrap);
                    changed.overflow = static_cast<TextOverflow>(overflow);
                    const auto hash = signature_of(changed);
                    complete_signature &= hash != 0;
                    for (u32 i = 0; i < layout_count; ++i) complete_signature &= layouts[i] != hash;
                    layouts[layout_count++] = hash;
                }
    check(complete_signature && layout_count == 36,
          "text emitter: color bits, paired high bits, effect metadata and layout combinations invalidate signatures");
    auto invalid = sample(); invalid.owner.handle.generation = 0;
    const auto signature = preflight.signature; const auto count = preflight.count;
    check(!ui_text_output_push(&checked, invalid) && preflight.count == count &&
        preflight.signature == signature && preflight.rejected == 1 &&
        preflight.reject_check == UiTextRejectCheck::owner && preflight.reject_values[1] == 0,
        "text emitter: malformed later owner rejects without publishing partial signature or ordinal");
    auto inverted = sample(); inverted.rectangle.right = inverted.rectangle.left - 4;
    check(!ui_text_output_push(&checked, inverted) && preflight.reject_check == UiTextRejectCheck::rectangle &&
        preflight.reject_values[0] == 0 && preflight.reject_values[1] == 1 &&
        preflight.reject_owner.handle.slot == inverted.owner.handle.slot,
        "text emitter: a rejected command records its failing check, the axes compared and its owner");
    comparison = {&f.stream, 0, 1};
    ui_text_emitter_initialize(&emitter, consume, &comparison);
    check(!transient_projection(&emitted) &&
        emitter.count == 1 && emitter.rejected == 1 && comparison.calls == 2,
        "text emitter: consumer failure stops at the failed command and keeps only successful prefix");
    ui_text_emitter_initialize(&preflight, nullptr, nullptr, 1);
    check(!transient_projection(&checked) && preflight.count == 1 && preflight.rejected == 1 &&
        preflight.reject_check == UiTextRejectCheck::limit && preflight.reject_values[0] == 1 &&
        preflight.reject_values[1] == 1,
        "text emitter: explicit caller bound rejects before unbounded projection");
    ui_text_output_reset(&checked);
    auto invisible = sample();
    invisible.clip.right = invisible.clip.left;
    check(ui_text_output_push(&checked, invisible) && !preflight.count && !preflight.rejected,
          "text emitter: valid clipped overscan consumes no ordinal or capacity");
    UiTextCommand hidden_storage[1]{};
    UiTextCommandStream hidden_stream{};
    ui_text_command_stream_initialize(&hidden_stream, {hidden_storage, 1});
    UiTextOutput hidden_output{&hidden_stream, nullptr};
    invisible.rectangle = {0, 0, 20, 20};
    const UiRect outside[]{{20, 0, 40, 20}, {-20, 0, 0, 20}, {0, 20, 20, 40},
                           {0, -20, 20, 0}, {5, 5, 5, 15},   {5, 5, 15, 5}};
    const u64 hidden_signature = hidden_stream.signature;
    for (const auto& clip : outside) {
        invisible.clip = clip;
        check(ui_text_output_push(&checked, invisible) && !preflight.count && !preflight.rejected &&
                  preflight.signature == hidden_signature &&
                  ui_text_output_push_owned(&hidden_output, invisible) && !hidden_stream.count &&
                  !hidden_stream.rejected && !hidden_stream.owned_bytes &&
                  hidden_stream.signature == hidden_signature,
              "text emitter: disjoint and empty clips need no owned bytes or reservation");
    }
    invisible.owner.handle.generation = 0;
    check(!ui_text_output_push(&checked, invisible) &&
              !ui_text_output_push_owned(&hidden_output, invisible),
          "text emitter: invisible commands still validate ownership");
    invisible.owner = sample().owner;
    invisible.clip = {19, 0, 40, 20};
    check(ui_text_output_push(&checked, invisible) && preflight.count == 1 &&
              ui_text_command_stream_push(&hidden_stream, invisible) && hidden_stream.count == 1 &&
              preflight.signature == hidden_stream.signature,
          "text emitter: a partially clipped label remains in both projections");
    const auto resolutions = f.resolutions;
    ui_text_command_stream_reset(&f.stream);
    // Friend row actions (Accept, Ignore, Message, More) are icon buttons and emit no text commands.
    check(tall_projection(&stored) && f.stream.count > 800 && f.stream.count <= 1500,
        "text emitter: supported 8192-DIP pending Friends with populated navigation fits the stream bank");
    comparison = {&f.stream};
    ui_text_emitter_initialize(&emitter, consume, &comparison);
    check(tall_projection(&emitted) &&
        comparison.equal && comparison.calls == f.stream.count && emitter.count == f.stream.count &&
        emitter.signature == f.stream.signature && f.resolutions == resolutions,
        "text emitter: tall real production producers match stored stream without extra source resolution or retained copy");
    ++f.source.revision;
    ui_text_emitter_initialize(&preflight);
    check(!tall_projection(&checked),
        "text emitter: stale Friends source is rejected during structural preflight");
    char composer_storage[64]{};
    MessageComposer composer{};
    MessageComposerScene composer_scene{};
    bool semantic_composer =
        message_composer_initialize(&composer, {composer_storage, sizeof(composer_storage)}) &&
        message_composer_scene_initialize_owned(&composer_scene);
    Theme composer_themes[]{kDefaultTheme, kLightTheme, kDefaultTheme, kLightTheme};
    composer_themes[2].background = background_theme_defaults();
    composer_themes[3].background = background_theme_defaults();
    bool placeholder_signature = true;
    for (auto& theme : composer_themes) {
        theme.text_secondary = {.13f, .47f, .29f, .61f};
        for (u32 mode = 0; mode < 3; ++mode) {
            message_composer_reset(&composer, 80, false);
            if (mode == 1)
                semantic_composer &= message_composer_insert_utf8(&composer, utf8_literal("draft")) ==
                                     MessageComposerResult::changed;
            if (mode == 2)
                composer.phase = MessageComposerPhase::failed;
            semantic_composer &=
                message_composer_scene_update(
                    &composer_scene, &composer,
                    {0, 0, 304, message_composer_scene_preferred_height(composer, 304, false)}, true)
                    .ok() &&
                shell_text_presentation_build_output(f.shell, f.state, f.view, theme, f.navigation,
                                                     &composer_scene, nullptr, nullptr, &stored, nullptr,
                                                     &f.rail);
            const auto expected = mode == 1   ? theme.text_primary
                                  : mode == 2 ? theme.notification
                                              : theme.text_secondary;
            bool found = false;
            for (u32 index = 0; index < f.stream.count; ++index) {
                const auto& command = f.commands[index];
                if (command.owner.manager == &composer_scene.widgets &&
                    command.owner.handle.slot == composer_scene.edit.slot &&
                    command.owner.handle.generation == composer_scene.edit.generation) {
                    const auto expected_text = mode == 1
                                                   ? utf8_literal("draft")
                                                   : message_composer_scene_placeholder(composer_scene);
                    found = utf8_equal(command.text, expected_text) &&
                            bytes_equal(&command.color, &expected, sizeof(Color));
                }
            }
            semantic_composer &= found;
            if (mode == 0) {
                const auto original_signature = f.stream.signature;
                Theme recolored = theme;
                recolored.text_secondary.green = .48f;
                placeholder_signature &=
                    shell_text_presentation_build_output(f.shell, f.state, f.view, recolored, f.navigation,
                                                         &composer_scene, nullptr, nullptr, &stored,
                                                         nullptr, &f.rail) &&
                    f.stream.signature != original_signature;
            }
        }
    }
    check(semantic_composer, "text emitter: actual shell composer preserves custom secondary RGBA for "
                             "flat/active Dark/Light placeholders and primary/error draft semantics");
    check(placeholder_signature, "text emitter: custom secondary token changes invalidate actual shell "
                                 "placeholder command signatures");
    {
        // The typing line: names draw bold; one to three names collapse to "Multiple people are typing..."
        // when they do not fit the row (8 DIP per character here), "Several people" never does.
        UiTextMeasureRecord records[32]{};
        UiTextMeasureCache measure{};
        const bool measuring = ui_text_measure_cache_initialize(&measure, {records, 32}, fake_text_measure<>, nullptr);
        struct Typing {
            char joined[96];
            u32 bold;
            bool ok;
        };
        const auto typing_line = [&](float width, Utf8View label, const MessageTypingName* spans, u32 count,
                                     bool collapsible) noexcept {
            Typing line{};
            message_composer_reset(&composer, 80, false);
            line.ok = measuring &&
                      message_composer_scene_update(
                          &composer_scene, &composer,
                          {0, 0, width, message_composer_scene_preferred_height(composer, width, false)}, true, 0, {},
                          nullptr, label)
                          .ok();
            composer_scene.typing_name_count = static_cast<u8>(count);
            for (u32 i = 0; i < count; ++i)
                composer_scene.typing_names[i] = spans[i];
            composer_scene.typing_collapsible = collapsible;
            line.ok = line.ok && shell_text_presentation_build_output(
                                     f.shell, f.state, f.view, kDefaultTheme, f.navigation, &composer_scene, nullptr,
                                     nullptr, &stored, nullptr, &f.rail, 0, &measure);
            u32 used = 0;
            for (u32 index = 0; line.ok && index < f.stream.count; ++index) {
                const auto& command = f.commands[index];
                if (command.owner.manager != &composer_scene.widgets ||
                    command.owner.handle.slot != composer_scene.typing_indicator.slot ||
                    used + command.text.bytes >= sizeof(line.joined))
                    continue;
                for (u32 byte = 0; byte < command.text.bytes; ++byte)
                    line.joined[used++] = static_cast<char>(command.text.data[byte]);
                line.bold += (command.style_flags & text_style_bold) != 0;
            }
            line.joined[used] = 0;
            return line;
        };
        const auto says = [](const Typing& line, const char* text) noexcept {
            return line.ok && utf8_equal(Utf8View{line.joined, c_string_length(line.joined)},
                                         Utf8View{text, c_string_length(text)});
        };
        const MessageTypingName names[3]{{0, 5}, {7, 3}, {15, 4}};
        const MessageTypingName one_name[1]{{0, 5}};
        const MessageTypingName several_name[1]{{0, 14}};
        const Utf8View three = utf8_literal("Alice, Bob and Cara are typing...");
        const Typing wide = typing_line(740, three, names, 3, true);
        const Typing narrow = typing_line(304, three, names, 3, true);
        const Typing single = typing_line(304, utf8_literal("Alice is typing..."), one_name, 1, true);
        const Typing crowd = typing_line(232, utf8_literal("Several people are typing..."), several_name, 1, false);
        check(says(wide, "Alice, Bob and Cara are typing...") && wide.bold == 3,
              "text emitter: typing line keeps three names bold when they fit the row");
        check(says(narrow, "Multiple people are typing...") && narrow.bold == 1,
              "text emitter: three typing names collapse to Multiple people, bold, when they do not fit the row");
        check(says(single, "Alice is typing...") && single.bold == 1,
              "text emitter: one short typing name stays at a narrow row");
        check(says(crowd, "Several people are typing...") && crowd.bold == 1,
              "text emitter: Several people is never collapsed and is drawn bold");
        // The Boost Goal row: the count ends the row and the name ends 8 DIPs before its text ("2/33 Boosts", 11
        // characters, 88 DIPs here); both centre on the row's head, where its icon and chevron centre.
        f.channel_rows[0] = {};
        f.channel_rows[0].id = kNavigationBoostRowId;
        f.channel_rows[0].type = kNavigationBoostRowType;
        f.view.boost_count = 2;
        f.view.boost_goal = 33;
        ++f.view.channel_revision;
        const auto* channels = ui_scene_node(f.shell, UiSemantic::channel_navigation);
        const bool boost_built =
            measuring && channels && shell_navigation_scene_update(&f.navigation, &f.view, channels->rectangle, 0).ok() &&
            shell_text_presentation_build_output(f.shell, f.state, f.view, kDefaultTheme, f.navigation, nullptr, nullptr,
                                                 nullptr, &stored, nullptr, &f.rail, 0, &measure);
        const UiTextCommand* goal = nullptr;
        const UiTextCommand* count = nullptr;
        for (u32 index = 0; boost_built && index < f.stream.count; ++index) {
            if (utf8_equal(f.commands[index].text, utf8_literal("Boost Goal")))
                goal = &f.commands[index];
            if (utf8_equal(f.commands[index].text, utf8_literal("2/33 Boosts")))
                count = &f.commands[index];
        }
        const auto* boost_row = shell_navigation_scene_layout_node(f.navigation, f.navigation.rows[0]);
        const float head_middle = boost_row ? boost_row->rectangle.top + shell_navigation_head_height() * .5f : -1.f;
        check(goal && count && goal->rectangle.right + 8 <= count->rectangle.right - 88 &&
                  goal->vertical_alignment == UiTextAlignment::center &&
                  count->vertical_alignment == UiTextAlignment::center && goal->rectangle.top == count->rectangle.top &&
                  goal->rectangle.bottom == count->rectangle.bottom &&
                  (goal->rectangle.top + goal->rectangle.bottom) * .5f == head_middle,
              "text emitter: the Boost Goal name ends 8 DIPs before its count and both centre on the row's head");
    }
    message_composer_scene_release(&composer_scene);
    ui_friends_scene_release(&f.friends);
    ui_scene_release(&f.shell);
}
} // namespace maicord
