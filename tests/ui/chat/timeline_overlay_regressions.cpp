// Regressions reported in live use: a hidden loading spinner kept its frame clock armed (the client never went
// idle), and Add Reaction on the hover toolbar opened the picker for another message.
#include "maicord/app/chat/messages/timeline.hpp"
#include "../../support/ui_scene_fixtures.hpp"
#include "maicord/model/chat/message_store.hpp"
#include "maicord/model/chat/reaction_preferences.hpp"
#include "maicord/ui/chat/messages/action_bar.hpp"
#include "maicord/ui/chat/messages/scene.hpp"
#include "maicord/ui/widgets/spinner.hpp"
#include "../../support/message_timeline_fixture.hpp"

namespace maicord {
namespace {
using Check = void (*)(bool, const char*) noexcept;

void test_spinner_clock(Check check) noexcept {
    UiSpinnerClock clock{};
    // A visible spinner samples a phase and arms the next 32 ms step.
    const bool first = ui_spinner_clock_tick(&clock, 1'000, true, false);
    check(first && clock.visible && clock.phase == ui_spinner_phase(1'000, false) &&
              clock.wake_ms == ui_spinner_next_wake(1'000, true, false) && clock.wake_ms > 1'000 &&
              !ui_spinner_clock_due(clock, clock.wake_ms - 1) && ui_spinner_clock_due(clock, clock.wake_ms),
          "spinner clock: a visible loading spinner arms its next frame and becomes due on time");
    const u64 wake = clock.wake_ms;
    check(ui_spinner_clock_tick(&clock, wake, true, false) && clock.wake_ms > wake,
          "spinner clock: each due frame arms the next");
    check(!ui_spinner_clock_tick(&clock, clock.wake_ms + 5, false, false) && !clock.visible && !clock.wake_ms &&
              !ui_spinner_clock_due(clock, ~u64{0} >> 1),
          "spinner clock: hiding the spinner disarms the clock so nothing polls");
    check(ui_spinner_clock_tick(&clock, 5'000, true, true) && !clock.wake_ms && clock.phase == 0 &&
              !ui_spinner_clock_due(clock, 6'000),
          "spinner clock: reduced motion paints a still spinner without scheduling frames");
}

struct TimelineFixture : MessageTimelineStorage<2, 128> {
    MessageScene scene;
    UiWidget widgets[2 * kMessageSceneWidgetsPerRow + 1];
    UiLayoutNode layout_nodes[2 * kMessageSceneWidgetsPerRow + 1];
    ReactionPreferenceStore preferences;
};

bool timeline_ready(TimelineFixture& f, UiRect viewport) noexcept {
    const u32 units = ui_extent_units(kUiBootstrapMessageRowHeight);
    return f.open_store() &&
           message_store_upsert(&f.store, MessageInput{71, 7, 9, 1'700'000'000'000ull, 0, utf8_literal("first"), 0})
               .ok() &&
           message_store_upsert(&f.store, MessageInput{72, 7, 10, 1'700'000'500'000ull, 0, utf8_literal("second"), 0})
               .ok() &&
           f.open_timeline(2, units, ui_extent_units(360.0f), true) &&
           message_scene_initialize_owned(&f.scene, &f.timeline, kMessageSceneTestRows, 2,
                                          Slice<UiWidget>{f.widgets, 2 * kMessageSceneWidgetsPerRow + 1},
                                          Slice<UiLayoutNode>{f.layout_nodes, 2 * kMessageSceneWidgetsPerRow + 1}) &&
           message_scene_update(&f.scene, viewport).ok() && f.scene.count == 2 &&
           reaction_preferences_initialize(&f.preferences);
}

bool open_bar(TimelineFixture& f, MessageActionBar* bar, u32 row) noexcept {
    const auto& widget = f.scene.rows[row];
    const auto* record = message_store_find_record(f.store, widget.message_id);
    return record && message_action_bar_open(bar, f.scene, {widget.message_id, widget.widget, widget.source_index},
                                             *record, &f.preferences)
                         .ok();
}

// The toolbar of the second message: its Add Reaction button targets that message.
void test_add_reaction_target(Check check) noexcept {
    static TimelineFixture f{};
    static MessageActionBar bar{};
    const UiRect viewport{312.0f, 48.0f, 1040.0f, 700.0f};
    if (!timeline_ready(f, viewport) || !open_bar(f, &bar, 1)) {
        check(false, "add reaction: timeline fixture");
        return;
    }
    u32 add = kMessageActionBarNoItem;
    for (u32 i = 0; i < bar.item_count; ++i)
        if (bar.items[i].action == MessageActionBarAction::add_reaction) add = i;
    const auto cell = add < bar.item_count ? bar.items[add].rectangle : UiRect{};
    const auto hit = message_action_bar_hit_test(bar, (cell.left + cell.right) * .5f, (cell.top + cell.bottom) * .5f);
    check(hit.action == MessageActionBarAction::add_reaction && hit.message_id == f.scene.rows[1].message_id,
          "add reaction: the toolbar button targets its own message");
}
} // namespace

void test_timeline_overlay_regressions(void (*check)(bool, const char*) noexcept) noexcept {
    test_spinner_clock(check);
    test_add_reaction_target(check);
}
} // namespace maicord
