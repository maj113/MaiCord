// The events UI Automation clients hear (focus, property, structure and live-region changes, new messages) and the
// text units a screen reader moves by.
#include "accessibility_internal.hpp"
#include "maicord/ui/accessibility/accessibility.hpp"

namespace maicord::accessibility_test {
namespace {

// ---- event decisions -----------------------------------------------------
struct EventShape {
    bool checked;
    u32 selected;
    u32 children;
    u32 focus;
    const char* live;
    u32 live_bytes;
    float range;
};

bool event_tree(UiAccessTree* tree, const EventShape& shape) noexcept {
    if (!ui_access_tree_reset(tree, utf8_literal("Events"), {0, 0, 100, 100})) return false;
    UiAccessNodeDesc list{};
    list.key = 1;
    list.rectangle = {0, 0, 50, 100};
    list.role = UiAccessRole::list;
    list.name = utf8_literal("List");
    const u32 list_node = ui_access_add(tree, 0, list);
    for (u32 index = 0; index < shape.children; ++index) {
        UiAccessNodeDesc item{};
        item.key = 10 + index;
        item.rectangle = {0, 10.0f * index, 50, 10.0f * index + 10};
        item.role = UiAccessRole::list_item;
        item.name = utf8_literal("Item");
        item.state = static_cast<u16>(ui_access_selectable | (index == shape.selected ? ui_access_selected : 0) |
                                      (index == shape.focus ? ui_access_focused : 0));
        item.actions = ui_access_action_select;
        ui_access_add(tree, list_node, item);
    }
    UiAccessNodeDesc toggle{};
    toggle.key = 2;
    toggle.rectangle = {60, 0, 100, 10};
    toggle.role = UiAccessRole::check_box;
    toggle.name = utf8_literal("Mute");
    toggle.state = static_cast<u16>(shape.checked ? ui_access_checked : 0);
    toggle.actions = ui_access_action_toggle;
    ui_access_add(tree, 0, toggle);
    UiAccessNodeDesc status{};
    status.key = 3;
    status.rectangle = {60, 20, 100, 30};
    status.role = UiAccessRole::status;
    status.name = {shape.live, shape.live_bytes};
    status.state = ui_access_live;
    ui_access_add(tree, 0, status);
    UiAccessNodeDesc slider{};
    slider.key = 4;
    slider.rectangle = {60, 40, 100, 50};
    slider.role = UiAccessRole::slider;
    slider.name = utf8_literal("Volume");
    slider.range = {shape.range, 0, 10, 1};
    slider.actions = ui_access_action_range;
    ui_access_add(tree, 0, slider);
    return ui_access_tree_finish(tree);
}

} // namespace

namespace accessibility_detail {

bool has_property(const UiAccessEventPlan& plan, const UiAccessTree& tree, u64 key, UiAccessProperty property) noexcept {
    for (u32 index = 0; index < plan.property_count; ++index)
        if (plan.properties[index].property == property && tree.nodes[plan.properties[index].node].key == key)
            return true;
    return false;
}

void test_events(UiAccessTree* tree) noexcept {
    static UiAccessObservation current[64], previous[64];
    UiAccessEventState state{};
    check(ui_access_event_state_initialize(&state, {current, 64}, {previous, 64}), "event state initializes");
    UiAccessEventPlan plan{};
    EventShape shape{false, 0, 3, 0, "Connecting", 10, 5};
    check(event_tree(tree, shape) && ui_access_plan_events(&state, *tree, &plan) && plan.focus_changed &&
              !plan.property_count && !plan.structure_count && !plan.structure_root,
          "the first snapshot only announces focus");
    check(event_tree(tree, shape) && ui_access_plan_events(&state, *tree, &plan) && !plan.focus_changed &&
              !plan.property_count && !plan.structure_count,
          "an unchanged snapshot raises nothing");
    shape.checked = true;
    shape.selected = 1;
    shape.range = 7;
    check(event_tree(tree, shape) && ui_access_plan_events(&state, *tree, &plan) &&
              has_property(plan, *tree, 2, UiAccessProperty::toggle) &&
              has_property(plan, *tree, 10, UiAccessProperty::selected) &&
              has_property(plan, *tree, 11, UiAccessProperty::selected) &&
              has_property(plan, *tree, 4, UiAccessProperty::range) && plan.properties[0].old_range >= 0,
          "toggle, selection and range changes raise property events");
    shape.children = 4;
    shape.focus = 3;
    check(event_tree(tree, shape) && ui_access_plan_events(&state, *tree, &plan) && plan.structure_count == 1 &&
              tree->nodes[plan.structures[0]].key == 1 && plan.focus_changed &&
              tree->nodes[plan.focus_node].key == 13,
          "a changed list raises a structure change and focus follows the new item");
    shape.live = "Connected";
    shape.live_bytes = 9;
    check(event_tree(tree, shape) && ui_access_plan_events(&state, *tree, &plan) &&
              has_property(plan, *tree, 3, UiAccessProperty::name) && !plan.focus_changed,
          "live status text changes are announced");

    UiAccessMessageCursor cursor{};
    check(!ui_access_message_should_announce(&cursor, 5, 100, false), "the first observed message only primes");
    check(!ui_access_message_should_announce(&cursor, 5, 100, false), "no new message, no announcement");
    check(ui_access_message_should_announce(&cursor, 5, 101, false), "a new message in the same channel announces");
    check(!ui_access_message_should_announce(&cursor, 5, 102, true), "own messages are not announced");
    check(!ui_access_message_should_announce(&cursor, 6, 500, false), "switching channels primes again");
    check(!ui_access_message_should_announce(&cursor, 6, 400, false), "older history never announces");
    check(ui_access_message_should_announce(&cursor, 6, 501, false), "the next new message after a switch announces");
}

// ---- text pattern ----------------------------------------------------------
void test_text_units() noexcept {
    const Utf8View text = utf8_literal("one two, three\nfour \xF0\x9F\x91\x8D\xF0\x9F\x8F\xBD!");
    u32 start = 4, end = 4;
    ui_access_text_expand(text, UiAccessTextUnit::word, &start, &end);
    check(start == 4 && end == 7, "word unit: a word with its trailing space");
    start = 5;
    end = 5;
    ui_access_text_expand(text, UiAccessTextUnit::line, &start, &end);
    check(start == 0 && end == 15, "line unit ends after the line feed");
    start = 21;
    end = 21;
    ui_access_text_expand(text, UiAccessTextUnit::character, &start, &end);
    check(start == 20 && end == 28, "character unit keeps an emoji with its skin tone");
    check(ui_access_text_align(text, 22) == 20, "offsets align to cluster starts");
    start = 0;
    end = 3;
    check(ui_access_text_move(text, UiAccessTextUnit::word, 2, &start, &end) == 2 && start == 7 && end == 9,
          "Move by two words lands on the punctuation word");
    start = end = text.bytes;
    check(ui_access_text_move(text, UiAccessTextUnit::line, -1, &start, &end) == -1 && start == 15 && end == 15,
          "degenerate Move back one line from the end");
    u32 offset = 0;
    check(ui_access_text_move_endpoint(text, UiAccessTextUnit::document, 5, &offset) == 1 && offset == text.bytes &&
              ui_access_text_move_endpoint(text, UiAccessTextUnit::character, -100, &offset) < 0 && offset == 0,
          "endpoints move by document and clamp at the start");
    start = 0;
    end = 4;
    check(ui_access_text_move(text, UiAccessTextUnit::line, 5, &start, &end) == 1 && start == 15 && end == text.bytes,
          "Move never starts a unit at the text end");
    start = end = 0;
    ui_access_text_expand({}, UiAccessTextUnit::word, &start, &end);
    check(start == 0 && end == 0, "empty text expands to an empty range");
    u32 anchor = 0, caret = 0;
    ui_access_text_selection_unpack(ui_access_text_selection_pack(12, 7000), &anchor, &caret);
    check(anchor == 12 && caret == 7000, "selection packs into an action number");
}

} // namespace accessibility_detail
} // namespace maicord::accessibility_test
