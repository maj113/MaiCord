// The accessibility server on Android. TalkBack and the other accessibility services read an app through the view
// tree: here the Editor view's AccessibilityNodeProvider (android/java Access.java), whose virtual nodes this file makes
// from the shared snapshot (src/app/accessibility: the nodes UI Automation and AT-SPI serve) through platform/nodeinfo.
// A double tap on a node is the finger's tap at its middle (touch.cpp), a double tap and hold its long press; scrolling,
// values, text and the focus go through the shared actions (accessibility_actions.cpp); Reply on a message is the swipe's.
//
// Nothing runs until a service is on: AccessibilityManager's listeners tell the client (onAccessibility), and until then
// a frame costs a store and a flag test. While TalkBack explores by touch (or a service has asked for a node), presented
// frames publish the snapshot's changes as events, coalesced as on the desktop (ui_access_throttle): content changes,
// the input focus, the focused edit's text and selection. Touch exploration's hover events reach explore() through the
// window backend. The system draws no accessibility focus on a window whose surface the app takes (NativeActivity), so
// the renderer draws the ring (renderer_set_access_focus).
#include "../accessibility/accessibility_internal.hpp"
#include "../accessibility/accessibility.hpp"
#include "../shell/state.hpp"
#include "android.hpp"
#include "maicord/core/android/jni_scope.hpp"
#include "maicord/core/log.hpp"
#include "maicord/core/log_event.hpp"
#include "maicord/core/time.hpp"
#include "maicord/os/text.hpp"
#include "maicord/platform/nodeinfo/map.hpp"
#include "maicord/platform/window/android.hpp"
#include "maicord/platform/window/event.hpp"
#include "maicord/render/d3d11/layer_presentation.hpp"
#include "maicord/render/d3d11/renderer.hpp"
#include "maicord/ui/input/gesture.hpp"
#include "maicord/ui/shell/popup_scene.hpp"

namespace maicord::app_detail {
namespace {

using namespace nodeinfo;

// AccessibilityEvent.TYPE_* and CONTENT_CHANGE_TYPE_*, AccessibilityNodeInfo.FOCUS_*, the provider's HOST_VIEW_ID,
// View.ACCESSIBILITY_LIVE_REGION_POLITE and RangeInfo.RANGE_TYPE_INT and RANGE_TYPE_FLOAT.
constexpr jint kViewFocused = 0x8, kViewTextChanged = 0x10, kViewHoverEnter = 0x80, kViewHoverExit = 0x100,
               kWindowContentChanged = 0x800, kViewTextSelectionChanged = 0x2000, kAccessibilityFocused = 0x8000,
               kAccessibilityFocusCleared = 0x10000;
constexpr jint kChangeUndefined = 0, kChangeSubtree = 1, kChangeText = 2, kChangeDescription = 4;
constexpr jint kFocusInput = 1, kFocusAccessibility = 2;
constexpr jint kHostId = -1;
constexpr jint kLivePolite = 1, kRangeInt = 0, kRangeFloat = 1;
constexpr u32 kChildCapacity = 512;
// Android's accessibility focus highlight (config_accessibilityFocusHighlightStrokeWidth).
constexpr float kRingWidth = 4;

enum NodeCall : u32 {
    node_make,
    node_make_host,
    node_initialize,
    node_package,
    node_class,
    node_parent,
    node_parent_host,
    node_child,
    node_bounds,
    node_visible,
    node_enabled,
    node_clickable,
    node_long_clickable,
    node_focusable,
    node_focused,
    node_checkable,
    node_checked,
    node_selected,
    node_scrollable,
    node_editable,
    node_password,
    node_multi_line,
    node_heading,
    node_accessibility_focused,
    node_live,
    node_pane,
    node_text,
    node_description,
    node_hint,
    node_state,
    node_selection,
    node_range,
    node_collection,
    node_item,
    node_action,
    node_action_object,
    node_call_count,
};
constexpr JniMethod kNodeCalls[node_call_count] = {
    {"<init>", "(Landroid/view/View;I)V", false},
    {"<init>", "(Landroid/view/View;)V", false},
    {"onInitializeAccessibilityNodeInfo", "(Landroid/view/accessibility/AccessibilityNodeInfo;)V", false},
    {"setPackageName", "(Ljava/lang/CharSequence;)V", false},
    {"setClassName", "(Ljava/lang/CharSequence;)V", false},
    {"setParent", "(Landroid/view/View;I)V", false},
    {"setParent", "(Landroid/view/View;)V", false},
    {"addChild", "(Landroid/view/View;I)V", false},
    {"setBoundsInScreen", "(Landroid/graphics/Rect;)V", false},
    {"setVisibleToUser", "(Z)V", false},
    {"setEnabled", "(Z)V", false},
    {"setClickable", "(Z)V", false},
    {"setLongClickable", "(Z)V", false},
    {"setFocusable", "(Z)V", false},
    {"setFocused", "(Z)V", false},
    {"setCheckable", "(Z)V", false},
    {"setChecked", "(Z)V", false},
    {"setSelected", "(Z)V", false},
    {"setScrollable", "(Z)V", false},
    {"setEditable", "(Z)V", false},
    {"setPassword", "(Z)V", false},
    {"setMultiLine", "(Z)V", false},
    {"setHeading", "(Z)V", false},
    {"setAccessibilityFocused", "(Z)V", false},
    {"setLiveRegion", "(I)V", false},
    {"setPaneTitle", "(Ljava/lang/CharSequence;)V", false},
    {"setText", "(Ljava/lang/CharSequence;)V", false},
    {"setContentDescription", "(Ljava/lang/CharSequence;)V", false},
    {"setHintText", "(Ljava/lang/CharSequence;)V", false},
    {"setStateDescription", "(Ljava/lang/CharSequence;)V", false},
    {"setTextSelection", "(II)V", false},
    {"setRangeInfo", "(Landroid/view/accessibility/AccessibilityNodeInfo$RangeInfo;)V", false},
    {"setCollectionInfo", "(Landroid/view/accessibility/AccessibilityNodeInfo$CollectionInfo;)V", false},
    {"setCollectionItemInfo", "(Landroid/view/accessibility/AccessibilityNodeInfo$CollectionItemInfo;)V", false},
    {"addAction", "(I)V", false},
    {"addAction", "(Landroid/view/accessibility/AccessibilityNodeInfo$AccessibilityAction;)V", false},
};
// The flags and the setter each one takes (setVisibleToUser and setEnabled are set apart).
struct FlagCall {
    u32 flag;
    NodeCall call;
};
constexpr FlagCall kFlagCalls[] = {
    {flag_clickable, node_clickable},   {flag_long_clickable, node_long_clickable}, {flag_focusable, node_focusable},
    {flag_focused, node_focused},       {flag_checkable, node_checkable},           {flag_checked, node_checked},
    {flag_selected, node_selected},     {flag_scrollable, node_scrollable},         {flag_editable, node_editable},
    {flag_password, node_password},     {flag_multi_line, node_multi_line},         {flag_heading, node_heading},
};

enum EventCall : u32 {
    event_make,
    event_package,
    event_class,
    event_source,
    event_source_host,
    event_changes,
    event_text,
    event_before,
    event_from,
    event_to,
    event_added,
    event_removed,
    event_items,
    event_call_count,
};
constexpr JniMethod kEventCalls[event_call_count] = {
    {"<init>", "(I)V", false},
    {"setPackageName", "(Ljava/lang/CharSequence;)V", false},
    {"setClassName", "(Ljava/lang/CharSequence;)V", false},
    {"setSource", "(Landroid/view/View;I)V", false},
    {"setSource", "(Landroid/view/View;)V", false},
    {"setContentChangeTypes", "(I)V", false},
    {"getText", "()Ljava/util/List;", false},
    {"setBeforeText", "(Ljava/lang/CharSequence;)V", false},
    {"setFromIndex", "(I)V", false},
    {"setToIndex", "(I)V", false},
    {"setAddedCount", "(I)V", false},
    {"setRemovedCount", "(I)V", false},
    {"setItemCount", "(I)V", false},
};

struct Server {
    // Global references: the framework classes, the reused Rect and int[2], the set-progress action, the package's
    // name; the Editor view, its parent and AccessibilityManager (each activity's).
    jclass node_type, event_type, range_type, collection_type, item_type, action_type;
    jobject rect, location, set_progress, package;
    jobject host, parent, manager;
    jfieldID editor;
    jmethodID node[node_call_count], event[event_call_count];
    jmethodID rect_set, range_make, collection_make, item_make, action_make, list_add, send, announce, locate;
    jmethodID enabled_call, exploring_call;
    IdMap ids;
    u32 front;        // nodeinfo::front_branch of the snapshot
    i32 origin_x, origin_y;
    i32 focused_id;   // the accessibility focus (0: none)
    i32 hovered_id;   // the node under the exploring finger (0: none)
    u64 told_key;
    u32 told_bytes;
    char told[kUiAccessValueMaximumBytes];
    bool ready, failed;          // the framework's classes and methods are found (or could not be)
    bool enabled, exploring, queried;
};
Server g;
i32 g_ids[kNodeCapacity];
u32 g_id_table[kNodeCapacity * 2];
wchar_t g_units[kUiAccessValueMaximumBytes];

bool listening() noexcept { return g.enabled && (g.exploring || g.queried) && !g_access.shut_down; }

// A Java string of UTF-8 text (the snapshot's), through UTF-16: NewStringUTF takes modified UTF-8 only.
jstring text(JNIEnv* env, Utf8View view) noexcept {
    const u32 units = view.bytes ? utf8_to_utf16(view.data, view.bytes, g_units, kUiAccessValueMaximumBytes, false) : 0;
    return env->NewString(reinterpret_cast<const jchar*>(g_units), static_cast<jsize>(units));
}

// The framework's classes and methods, found once, the first time a service is on.
bool ensure(JNIEnv* env) noexcept {
    if (g.ready || g.failed) return g.ready;
    g.failed = true;
    JniScope jni;
    const auto type = [&](const char* name) noexcept {
        return static_cast<jclass>(jni_global(env, jni.type(name)));
    };
    g.node_type = type("android/view/accessibility/AccessibilityNodeInfo");
    g.event_type = type("android/view/accessibility/AccessibilityEvent");
    g.range_type = type("android/view/accessibility/AccessibilityNodeInfo$RangeInfo");
    g.collection_type = type("android/view/accessibility/AccessibilityNodeInfo$CollectionInfo");
    g.item_type = type("android/view/accessibility/AccessibilityNodeInfo$CollectionItemInfo");
    g.action_type = type("android/view/accessibility/AccessibilityNodeInfo$AccessibilityAction");
    const jclass view = jni.type("android/view/View"), rect = jni.type("android/graphics/Rect");
    if (!jni.ok() || !g.node_type || !g.event_type || !g.range_type || !g.collection_type || !g.item_type ||
        !g.action_type || !view || !rect)
        return false;
    // onInitializeAccessibilityNodeInfo is the host view's, the rest the node's.
    if (!jni_methods(env, g.node_type, kNodeCalls, node_initialize, g.node) ||
        !jni_methods(env, view, kNodeCalls + node_initialize, 1, g.node + node_initialize) ||
        !jni_methods(env, g.node_type, kNodeCalls + node_initialize + 1, node_call_count - node_initialize - 1,
                     g.node + node_initialize + 1) ||
        !jni_methods(env, g.event_type, kEventCalls, event_call_count, g.event))
        return false;
    g.rect_set = jni.method("android/graphics/Rect", "set", "(IIII)V");
    g.range_make = env->GetMethodID(g.range_type, "<init>", "(IFFF)V");
    g.collection_make = env->GetMethodID(g.collection_type, "<init>", "(IIZ)V");
    g.item_make = env->GetMethodID(g.item_type, "<init>", "(IIIIZZ)V");
    g.action_make = env->GetMethodID(g.action_type, "<init>", "(ILjava/lang/CharSequence;)V");
    g.list_add = jni.method("java/util/List", "add", "(Ljava/lang/Object;)Z");
    g.send = jni.method("android/view/ViewParent", "requestSendAccessibilityEvent",
                        "(Landroid/view/View;Landroid/view/accessibility/AccessibilityEvent;)Z");
    g.announce = env->GetMethodID(view, "announceForAccessibility", "(Ljava/lang/CharSequence;)V");
    g.locate = env->GetMethodID(view, "getLocationOnScreen", "([I)V");
    const jfieldID progress = env->GetStaticFieldID(g.action_type, "ACTION_SET_PROGRESS",
                                                    "Landroid/view/accessibility/AccessibilityNodeInfo$AccessibilityAction;");
    g.set_progress = progress ? jni_global(env, env->GetStaticObjectField(g.action_type, progress)) : nullptr;
    g.rect = jni_global(env, env->NewObject(rect, env->GetMethodID(rect, "<init>", "()V")));
    g.location = jni_global(env, env->NewIntArray(2));
    if (!jni.ok() || !g.rect_set || !g.range_make || !g.collection_make || !g.item_make || !g.action_make ||
        !g.list_add || !g.send || !g.announce || !g.locate || !g.set_progress || !g.rect || !g.location) {
        log_write(LogLevel::warning, "accessibility", "android_framework_missing");
        return false;
    }
    g.ids = {{g_ids, kNodeCapacity}, {g_id_table, kNodeCapacity * 2}};
    g.failed = false;
    g.ready = true;
    return true;
}

// The Editor view (made after the native start, in onCreate) and its parent, which sends the events.
bool host(JNIEnv* env) noexcept {
    if (g.host && g.parent) return true;
    if (!g.host && g.editor) g.host = jni_global(env, env->GetObjectField(jni_activity(), g.editor));
    if (g.host && !g.parent) {
        JniScope jni;
        g.parent = jni_global(env, jni.call<jobject>(g.host, "android/view/View", "getParent", "()Landroid/view/ViewParent;"));
    }
    return g.host && g.parent;
}

float scale() noexcept { return access_scale(nullptr); }

// The window's origin on the screen (another app beside it, a freeform window).
void locate(JNIEnv* env) noexcept {
    jint at[2] = {};
    env->CallVoidMethod(g.host, g.locate, g.location);
    if (!jni_exception_clear(env)) env->GetIntArrayRegion(static_cast<jintArray>(g.location), 0, 2, at);
    g.origin_x = at[0];
    g.origin_y = at[1];
}

// The surfaces that cover the pages under them while they show (nodeinfo::front_branch).
u32 modal_surfaces() noexcept {
    u32 mask = 1u << surface_profile | 1u << surface_viewer | 1u << surface_form | 1u << surface_forum |
               1u << surface_quick;
    if (g_app.popup_scene.active && popup_scene_sheet(g_app.popup_scene, g_app.popup_scene.kind))
        mask |= 1u << surface_popup;
    return mask;
}

const UiAccessTree* snapshot(JNIEnv* env) noexcept {
    const bool fresh = g_access.dirty || !g_access.tree.finished;
    const UiAccessTree* tree = access_tree(nullptr);
    if (!tree) return nullptr;
    if (fresh) {
        id_map_build(&g.ids, *tree);
        g.front = front_branch(*tree, modal_surfaces());
        locate(env);
    }
    return tree;
}

// The node of a virtual id that the services may see, else 0.
u32 node_of(const UiAccessTree& tree, jint id) noexcept {
    const u32 node = id_map_node(g.ids, tree, id);
    return shown(tree, node, g.front) ? node : 0;
}

void call(JNIEnv* env, jobject target, NodeCall which, jboolean value) noexcept {
    env->CallVoidMethod(target, g.node[which], value);
}

void call_text(JNIEnv* env, jobject target, NodeCall which, Utf8View view) noexcept {
    if (!view.bytes) return;
    const jstring value = text(env, view);
    env->CallVoidMethod(target, g.node[which], value);
    env->DeleteLocalRef(value);
}

bool context_menu(const UiAccessNode& node) noexcept {
    if (node.role == UiAccessRole::list_item)
        return node.surface == surface_channels || node.surface == surface_guilds ||
               node.surface == surface_messages || node.surface == surface_members;
    return node.source.manager == &g_app.shell_scene.widgets &&
           ui_widget_handle_equal(node.source.handle, ui_scene_widget(g_app.shell_scene, UiSemantic::channel_footer));
}

jobject host_node(JNIEnv* env) noexcept {
    const jobject info = env->NewObject(g.node_type, g.node[node_make_host], g.host);
    if (!info) return nullptr;
    env->CallVoidMethod(g.host, g.node[node_initialize], info);
    // The host is the window's content, never a stop of the screen reader's itself.
    call(env, info, node_focusable, false);
    call(env, info, node_focused, false);
    env->CallVoidMethod(g.rect, g.rect_set, g.origin_x, g.origin_y, g.origin_x + static_cast<jint>(g_app.renderer.width),
                        g.origin_y + static_cast<jint>(g_app.renderer.height));
    env->CallVoidMethod(info, g.node[node_bounds], g.rect);
    return info;
}

jobject virtual_node(JNIEnv* env, const UiAccessTree& tree, u32 node, jint id) noexcept {
    const UiAccessNode& n = tree.nodes[node];
    const NodeView view = view_for(n, context_menu(n));
    const jobject info = env->NewObject(g.node_type, g.node[node_make], g.host, id);
    if (!info) return nullptr;
    env->CallVoidMethod(info, g.node[node_package], g.package);
    const jstring class_name = env->NewStringUTF(view.class_name);
    env->CallVoidMethod(info, g.node[node_class], class_name);
    env->DeleteLocalRef(class_name);
    if (const u32 parent = shown_parent(tree, node, g.front))
        env->CallVoidMethod(info, g.node[node_parent], g.host, g.ids.ids[parent]);
    else env->CallVoidMethod(info, g.node[node_parent_host], g.host);
    u32 children[kChildCapacity];
    const u32 count = minimum(shown_children(tree, node, g.front, children, kChildCapacity), kChildCapacity);
    for (u32 i = 0; i < count; ++i)
        env->CallVoidMethod(info, g.node[node_child], g.host, g.ids.ids[children[i]]);
    const PixelRect r = screen_bounds(tree, node, scale(), g.origin_x, g.origin_y);
    env->CallVoidMethod(g.rect, g.rect_set, r.left, r.top, r.right, r.bottom);
    env->CallVoidMethod(info, g.node[node_bounds], g.rect);
    call(env, info, node_visible, true);
    call(env, info, node_enabled, (view.flags & flag_enabled) != 0);
    for (const FlagCall& flag : kFlagCalls)
        if (view.flags & flag.flag) call(env, info, flag.call, true);
    call(env, info, node_accessibility_focused, id == g.focused_id);
    if (view.flags & flag_live) env->CallVoidMethod(info, g.node[node_live], kLivePolite);
    const Utf8View name = ui_access_name(tree, node), value = ui_access_value(tree, node);
    const bool password = (view.flags & flag_password) != 0;
    if (view.flags & flag_pane) call_text(env, info, node_pane, name);
    // A help text follows the name it explains ("Maj, Online, Account and status"); a hint would be read before it.
    const Utf8View help = ui_access_help(tree, node);
    if (view.name_as == NameAs::description && help.bytes) {
        UiAccessNameBuilder described;
        described.clear().add(name).part(help);
        call_text(env, info, node_description, described.view());
    } else {
        call_text(env, info,
                  view.name_as == NameAs::text   ? node_text
                  : view.name_as == NameAs::hint ? node_hint
                                                 : node_description,
                  name);
    }
    if (n.role == UiAccessRole::edit) {
        // The password's text never leaves the client.
        if (!password) {
            call_text(env, info, node_text, value);
            env->CallVoidMethod(info, g.node[node_selection],
                                static_cast<jint>(utf16_offset(value, minimum(n.placement.selection_anchor,
                                                                              n.placement.selection_caret))),
                                static_cast<jint>(utf16_offset(value, maximum(n.placement.selection_anchor,
                                                                              n.placement.selection_caret))));
        }
    } else if (view.state) {
        const jstring state = env->NewStringUTF(view.state);
        env->CallVoidMethod(info, g.node[node_state], state);
        env->DeleteLocalRef(state);
    } else if (!password) {
        call_text(env, info, node_state, value);
    }
    if (view.flags & flag_range) {
        const bool whole = n.range.step >= 1 && n.range.value == static_cast<float>(static_cast<i32>(n.range.value));
        const jobject range = env->NewObject(g.range_type, g.range_make, whole ? kRangeInt : kRangeFloat,
                                             n.range.minimum, n.range.maximum, n.range.value);
        env->CallVoidMethod(info, g.node[node_range], range);
        env->DeleteLocalRef(range);
        env->CallVoidMethod(info, g.node[node_action_object], g.set_progress);
    }
    if (n.role == UiAccessRole::list || n.role == UiAccessRole::tree || n.role == UiAccessRole::menu) {
        const jint rows = static_cast<jint>(n.placement.set_size ? n.placement.set_size : count);
        const jobject collection = env->NewObject(g.collection_type, g.collection_make, rows, 1, false);
        env->CallVoidMethod(info, g.node[node_collection], collection);
        env->DeleteLocalRef(collection);
    } else if (n.placement.position) {
        const jobject item = env->NewObject(g.item_type, g.item_make, static_cast<jint>(n.placement.position - 1), 1, 0,
                                            1, false, (view.flags & flag_selected) != 0);
        env->CallVoidMethod(info, g.node[node_item], item);
        env->DeleteLocalRef(item);
    }
    env->CallVoidMethod(info, g.node[node_action],
                        static_cast<jint>(view.actions | (id == g.focused_id ? action_clear_accessibility_focus
                                                                              : action_accessibility_focus)));
    // A message's Reply, View Profile and Add Reaction (Discord's app offers them so).
    NamedAction named[kNamedActionMaximum];
    for (u32 i = 0, count = named_actions(n, named); i < count; ++i) {
        const jstring label = env->NewStringUTF(named[i].label);
        const jobject object = env->NewObject(g.action_type, g.action_make, named[i].id, label);
        env->CallVoidMethod(info, g.node[node_action_object], object);
        env->DeleteLocalRef(object);
        env->DeleteLocalRef(label);
    }
    return info;
}

// A new event of `type` about the virtual node `id` (the host for kHostId), or null.
jobject new_event(JNIEnv* env, jint type, jint id) noexcept {
    const jobject event = env->NewObject(g.event_type, g.event[event_make], type);
    if (!event) return nullptr;
    env->CallVoidMethod(event, g.event[event_package], g.package);
    if (id == kHostId) env->CallVoidMethod(event, g.event[event_source_host], g.host);
    else env->CallVoidMethod(event, g.event[event_source], g.host, id);
    return event;
}

void add_text(JNIEnv* env, jobject event, Utf8View value) noexcept {
    const jobject list = env->CallObjectMethod(event, g.event[event_text]);
    const jstring string = text(env, value);
    if (list) env->CallBooleanMethod(list, g.list_add, string);
    env->DeleteLocalRef(string);
    env->DeleteLocalRef(list);
}

// Sends the event through the host's parent, and frees it.
void post(JNIEnv* env, jobject event) noexcept {
    env->CallBooleanMethod(g.parent, g.send, g.host, event);
    env->DeleteLocalRef(event);
    jni_exception_clear(env);
}

void send(JNIEnv* env, const UiAccessTree* tree, jint id, jint type, jint changes = kChangeUndefined) noexcept {
    const jobject event = new_event(env, type, id);
    if (!event) return;
    if (const u32 node = id != kHostId && tree ? node_of(*tree, id) : 0) {
        const NodeView view = view_for(tree->nodes[node], false);
        const jstring class_name = env->NewStringUTF(view.class_name);
        env->CallVoidMethod(event, g.event[event_class], class_name);
        env->DeleteLocalRef(class_name);
        if (type != kWindowContentChanged) add_text(env, event, ui_access_name(*tree, node));
    }
    if (type == kWindowContentChanged) env->CallVoidMethod(event, g.event[event_changes], changes);
    post(env, event);
}

void show_ring(const UiAccessTree& tree) noexcept {
    const u32 node = g.focused_id ? node_of(tree, g.focused_id) : 0;
    bool changed;
    if (!node) {
        changed = renderer_set_access_focus(&g_app.renderer, nullptr);
    } else {
        // Just outside the node, within the window, in the text's colour: it stands out from the node (an accent
        // button) and from the surface under it in either scheme.
        const UiRect& window = tree.nodes[0].rectangle;
        const UiRect& v = tree.nodes[node].visible;
        PaintQuad ring{maximum(v.left - kRingWidth, window.left), maximum(v.top - kRingWidth, window.top),
                       minimum(v.right + kRingWidth, window.right), minimum(v.bottom + kRingWidth, window.bottom), {},
                       application_theme().text_primary, kUiThemeMetricsDefault.compact_radius + kRingWidth,
                       kRingWidth, 0, 0};
        changed = renderer_set_access_focus(&g_app.renderer, &ring);
    }
    if (changed) application_request_frame();
}

void set_focus(JNIEnv* env, const UiAccessTree& tree, jint id) noexcept {
    if (g.focused_id && g.focused_id != id) send(env, &tree, g.focused_id, kAccessibilityFocusCleared);
    g.focused_id = id;
    send(env, &tree, id, kAccessibilityFocused);
    show_ring(tree);
}

void clear_focus(JNIEnv* env, const UiAccessTree& tree) noexcept {
    const jint id = g.focused_id;
    g.focused_id = 0;
    send(env, &tree, id, kAccessibilityFocusCleared);
    show_ring(tree);
}

// The focused edit's text changed: what went and what came, in UTF-16 units, for the screen reader's typing echo.
void send_text_change(JNIEnv* env, const UiAccessTree& tree, u32 node) noexcept {
    const Utf8View now = ui_access_value(tree, node), before{g.told, g.told_bytes};
    const TextChange change = text_change(before, now);
    const jobject event = new_event(env, kViewTextChanged, g.ids.ids[node]);
    if (!event) return;
    const jstring class_name = env->NewStringUTF("android.widget.EditText");
    env->CallVoidMethod(event, g.event[event_class], class_name);
    const jstring old_text = text(env, before);
    env->CallVoidMethod(event, g.event[event_before], old_text);
    add_text(env, event, now);
    env->CallVoidMethod(event, g.event[event_from], static_cast<jint>(change.from));
    env->CallVoidMethod(event, g.event[event_removed], static_cast<jint>(change.removed));
    env->CallVoidMethod(event, g.event[event_added], static_cast<jint>(change.added));
    env->DeleteLocalRef(class_name);
    env->DeleteLocalRef(old_text);
    post(env, event);
}

void send_selection(JNIEnv* env, const UiAccessTree& tree, u32 node) noexcept {
    const UiAccessNode& n = tree.nodes[node];
    const Utf8View value = ui_access_value(tree, node);
    const jobject event = new_event(env, kViewTextSelectionChanged, g.ids.ids[node]);
    if (!event) return;
    add_text(env, event, value);
    env->CallVoidMethod(event, g.event[event_from],
                        static_cast<jint>(utf16_offset(value, minimum(n.placement.selection_anchor,
                                                                      n.placement.selection_caret))));
    env->CallVoidMethod(event, g.event[event_to],
                        static_cast<jint>(utf16_offset(value, maximum(n.placement.selection_anchor,
                                                                      n.placement.selection_caret))));
    env->CallVoidMethod(event, g.event[event_items], static_cast<jint>(utf16_offset(value, value.bytes)));
    post(env, event);
}

void remember_text(const UiAccessTree& tree, u32 node) noexcept {
    const Utf8View value = ui_access_value(tree, node);
    g.told_key = tree.nodes[node].key;
    g.told_bytes = minimum<u32>(value.bytes, sizeof(g.told));
    copy_bytes(g.told, value.data, g.told_bytes);
}

void publish() noexcept {
    JNIEnv* env = jni_env();
    if (!env || !g.ready || !host(env) || env->PushLocalFrame(32) != kJniOk) return;
    const UiAccessTree* tree = snapshot(env);
    UiAccessEventPlan plan; // ui_access_plan_events clears it before it writes it
    if (tree && ui_access_plan_events(&g_access.events, *tree, &plan)) {
        const u32 focus = tree->focus;
        const bool edit = focus != kUiAccessNone && focus < tree->count && tree->nodes[focus].role == UiAccessRole::edit &&
                          !(tree->nodes[focus].state & ui_access_password);
        if (edit && tree->nodes[focus].key != g.told_key) remember_text(*tree, focus);
        if (plan.structure_root) send(env, tree, kHostId, kWindowContentChanged, kChangeSubtree);
        for (u32 i = 0; !plan.structure_root && i < plan.structure_count; ++i) {
            const u32 node = node_of(*tree, g.ids.ids[plan.structures[i]]) ? plan.structures[i] : 0;
            send(env, tree, node ? g.ids.ids[node] : kHostId, kWindowContentChanged, kChangeSubtree);
        }
        for (u32 i = 0; i < plan.property_count; ++i) {
            const UiAccessPropertyChange& change = plan.properties[i];
            if (!node_of(*tree, g.ids.ids[change.node])) continue;
            const jint id = g.ids.ids[change.node];
            if (change.property == UiAccessProperty::value && edit && change.node == focus) {
                send_text_change(env, *tree, focus);
                remember_text(*tree, focus);
            } else if (change.property == UiAccessProperty::text_selection && edit && change.node == focus) {
                send_selection(env, *tree, focus);
            } else {
                send(env, tree, id, kWindowContentChanged,
                     change.property == UiAccessProperty::name ? kChangeText | kChangeDescription : kChangeUndefined);
            }
        }
        if (plan.focus_changed && focus != kUiAccessNone && node_of(*tree, g.ids.ids[focus]))
            send(env, tree, g.ids.ids[focus], kViewFocused);
        announce_status(*tree, clock_monotonic_milliseconds());
    }
    if (tree) {
        if (g.focused_id && !node_of(*tree, g.focused_id)) g.focused_id = 0;
        show_ring(*tree);
    }
    env->PopLocalFrame(nullptr);
}

void publish_when_due(u64 now_ms) noexcept {
    const UiAccessThrottleDecision decision = ui_access_throttle_frame(&g_access.throttle, now_ms, true);
    if (decision == UiAccessThrottleDecision::build) publish();
}

void explore(float x, float y, bool exit) noexcept {
    JNIEnv* env = jni_env();
    if (!env || !g.ready || !host(env) || env->PushLocalFrame(16) != kJniOk) return;
    const UiAccessTree* tree = snapshot(env);
    jint target = 0;
    if (tree && !exit) {
        const float to_dips = 1 / scale();
        const u32 node = explore_target(*tree, x * to_dips, y * to_dips, g.front);
        target = node ? g.ids.ids[node] : 0;
    }
    if (target != g.hovered_id) {
        if (target) send(env, tree, target, kViewHoverEnter);
        if (g.hovered_id) send(env, tree, g.hovered_id, kViewHoverExit);
        g.hovered_id = target;
    }
    env->PopLocalFrame(nullptr);
}

void follow_services(JNIEnv* env) noexcept {
    if (!g.manager) return;
    const bool was = listening();
    g.enabled = env->CallBooleanMethod(g.manager, g.enabled_call) != 0;
    g.exploring = g.enabled && env->CallBooleanMethod(g.manager, g.exploring_call) != 0;
    jni_exception_clear(env);
    if (!g.enabled) g.queried = false;
    const bool now = listening() && ensure(env);
    window_android_set_explore_listener(now && g.exploring ? explore : nullptr);
    if (now == was) return;
    LogEvent("accessibility_service").field("on", u64{now}).field("exploring", u64{g.exploring}).write(LogLevel::info,
                                                                                                     "android");
    if (now) {
        g_access.initialized = true;
        ui_access_throttle_mark_urgent(&g_access.throttle);
    } else {
        g.focused_id = g.hovered_id = 0;
        g.told_key = 0;
        g_access.events.primed = false;
        g_access.events.focus_key = 0;
        forget_status();
        if (g_app.renderer_ready) renderer_set_access_focus(&g_app.renderer, nullptr);
    }
    if (g_app.renderer_ready) application_request_frame();
}

jobject access_node(JNIEnv* env, jclass, jint id) {
    if (g_access.shut_down || !ensure(env) || !host(env)) return nullptr;
    if (!g.queried && g.enabled) {
        g.queried = true;
        follow_services(env);
    }
    if (env->PushLocalFrame(48) != kJniOk) return nullptr;
    const UiAccessTree* tree = snapshot(env);
    const u32 node = tree && id != kHostId ? node_of(*tree, id) : 0;
    jobject info = !tree ? nullptr : id == kHostId ? host_node(env) : node ? virtual_node(env, *tree, node, id) : nullptr;
    if (info && id == kHostId) {
        u32 children[kChildCapacity];
        const u32 count = minimum(shown_children(*tree, 0, g.front, children, kChildCapacity), kChildCapacity);
        for (u32 i = 0; i < count; ++i)
            env->CallVoidMethod(info, g.node[node_child], g.host, g.ids.ids[children[i]]);
    }
    if (jni_exception_clear(env)) info = nullptr;
    return env->PopLocalFrame(info);
}

jobject access_focus(JNIEnv* env, jclass type, jint focus) {
    if (!g.ready || !host(env)) return nullptr;
    const UiAccessTree* tree = snapshot(env);
    if (!tree) return nullptr;
    jint id = 0;
    if (focus == kFocusAccessibility) id = g.focused_id;
    else if (focus == kFocusInput && tree->focus != kUiAccessNone && node_of(*tree, g.ids.ids[tree->focus]))
        id = g.ids.ids[tree->focus];
    return id ? access_node(env, type, id) : nullptr;
}

// The middle of a node's part on the screen, in DIPs.
UiPoint middle(const UiAccessTree& tree, u32 node) noexcept {
    const UiRect& window = tree.nodes[0].rectangle;
    const UiRect& v = tree.nodes[node].visible;
    return center({maximum(v.left, window.left), maximum(v.top, window.top), minimum(v.right, window.right),
                   minimum(v.bottom, window.bottom)});
}

jint bundle_int(JniScope& jni, jobject bundle, const char* key) noexcept {
    return jni.call<jint>(bundle, "android/os/BaseBundle", "getInt", "(Ljava/lang/String;I)I", jni.text(key), -1);
}

jboolean access_action(JNIEnv* env, jclass, jint id, jint action, jobject arguments) {
    if (g_access.shut_down || !g.ready || !host(env)) return false;
    const UiAccessTree* tree = snapshot(env);
    const u32 node = tree ? node_of(*tree, id) : 0;
    if (!node) return false;
    // A copy: the actions below may build the snapshot again.
    const UiAccessNode n = tree->nodes[node];
    const UiPoint at = middle(*tree, node);
    const Utf8View value = ui_access_value(*tree, node);
    bool done = true;
    switch (action) {
    case action_accessibility_focus:
        set_focus(env, *tree, id);
        return true;
    case action_clear_accessibility_focus:
        if (g.focused_id == id) clear_focus(env, *tree);
        return true;
    case action_click:
        application_android_gesture({UiGestureKind::tap, UiGestureAxis::none, 1, at.x, at.y, 0, 0, 1, 0, 0});
        break;
    case action_long_click:
        application_android_gesture({UiGestureKind::long_press, UiGestureAxis::none, 1, at.x, at.y, 0, 0, 1, 0, 0});
        application_android_gesture({UiGestureKind::release, UiGestureAxis::none, 1, at.x, at.y, 0, 0, 1, 0, 0});
        break;
    case action_focus:
        done = access_act(nullptr, n.key, UiAccessAction::focus, 0, {});
        break;
    case action_expand:
    case action_collapse:
        done = access_act(nullptr, n.key, action == action_expand ? UiAccessAction::expand : UiAccessAction::collapse,
                          0, {});
        break;
    case action_scroll_forward:
    case action_scroll_backward: {
        const bool forward = action == action_scroll_forward;
        if (n.actions & ui_access_action_range) {
            const float step = n.range.large_step > 0 ? n.range.large_step : n.range.step > 0 ? n.range.step : 1;
            done = access_act(nullptr, n.key, UiAccessAction::set_range, n.range.value + (forward ? step : -step), {});
        } else {
            done = access_act(nullptr, n.key, UiAccessAction::scroll,
                              static_cast<double>(static_cast<u32>(forward ? UiAccessScroll::large_increment
                                                                           : UiAccessScroll::large_decrement)),
                              {});
        }
        break;
    }
    case kActionSetProgress: {
        JniScope jni;
        const jfloat progress = jni.ok() && arguments
                                    ? env->CallFloatMethod(arguments,
                                                           jni.method("android/os/BaseBundle", "getFloat",
                                                                      "(Ljava/lang/String;F)F"),
                                                           jni.text("android.view.accessibility.action."
                                                                    "ARGUMENT_PROGRESS_VALUE"),
                                                           static_cast<double>(n.range.value))
                                    : n.range.value;
        done = access_act(nullptr, n.key, UiAccessAction::set_range, progress, {});
        break;
    }
    case action_set_text: {
        JniScope jni;
        jobject sequence = jni.call<jobject>(arguments, "android/os/Bundle", "getCharSequence",
                                             "(Ljava/lang/String;)Ljava/lang/CharSequence;",
                                             jni.text("ACTION_ARGUMENT_SET_TEXT_CHARSEQUENCE"));
        const jstring string = static_cast<jstring>(
            jni.call<jobject>(sequence, "java/lang/Object", "toString", "()Ljava/lang/String;"));
        char utf8[kUiAccessValueMaximumBytes];
        u32 bytes = 0;
        if (string) {
            const jsize units = env->GetStringLength(string);
            const jchar* chars = env->GetStringChars(string, nullptr);
            bytes = units ? utf16_to_utf8(reinterpret_cast<const wchar_t*>(chars), static_cast<u32>(units), utf8,
                                          sizeof(utf8), false)
                          : 0;
            env->ReleaseStringChars(string, chars);
        }
        done = jni.ok() && access_act(nullptr, n.key, UiAccessAction::set_value, 0, {utf8, bytes});
        break;
    }
    case action_set_selection: {
        JniScope jni;
        const jint start = bundle_int(jni, arguments, "ACTION_ARGUMENT_SELECTION_START_INT");
        const jint end = bundle_int(jni, arguments, "ACTION_ARGUMENT_SELECTION_END_INT");
        const u32 anchor = start < 0 ? 0 : utf8_offset(value, static_cast<u32>(start));
        const u32 caret = end < 0 ? anchor : utf8_offset(value, static_cast<u32>(end));
        done = jni.ok() &&
               access_act(nullptr, n.key, UiAccessAction::select_text, ui_access_text_selection_pack(anchor, caret), {});
        break;
    }
    default: {
        // A named action: the shared server runs it as AT-SPI's does.
        NamedAction named[kNamedActionMaximum];
        const u32 count = named_actions(n, named);
        u32 i = 0;
        while (i < count && named[i].id != action) ++i;
        if (i == count) return false;
        done = access_act(nullptr, n.key, named[i].action, 0, {});
        break;
    }
    }
    // The result is told at once, not with the throttle's next interval.
    ui_access_throttle_mark_urgent(&g_access.throttle);
    application_request_frame();
    return done;
}

void on_accessibility(JNIEnv* env, jclass) { follow_services(env); }

}

namespace accessibility_detail {

void android_announce(Utf8View message) noexcept {
    JNIEnv* env = jni_env();
    if (!env || !g.ready || !host(env) || !message.bytes) return;
    const jstring value = text(env, message);
    env->CallVoidMethod(g.host, g.announce, value);
    env->DeleteLocalRef(value);
    jni_exception_clear(env);
}

}

void application_android_accessibility_start(JNIEnv* env, jclass activity) noexcept {
    const JNINativeMethod natives[] = {
        {"accessNode", "(I)Landroid/view/accessibility/AccessibilityNodeInfo;", jni_native<access_node>()},
        {"accessAction", "(IILandroid/os/Bundle;)Z", jni_native<access_action>()},
        {"accessFocus", "(I)Landroid/view/accessibility/AccessibilityNodeInfo;", jni_native<access_focus>()},
        {"onAccessibility", "()V", jni_native<on_accessibility>()},
    };
    if (env->RegisterNatives(activity, natives, static_cast<jint>(sizeof(natives) / sizeof(natives[0]))) != kJniOk) {
        jni_exception_clear(env);
        return;
    }
    // This activity's view and AccessibilityManager; the last activity's go.
    jni_drop(env, &g.host);
    jni_drop(env, &g.parent);
    jni_drop(env, &g.manager);
    g.focused_id = g.hovered_id = 0;
    g.editor = env->GetFieldID(activity, "editor", "Lio/github/maj113/MaiCord/Editor;");
    JniScope jni;
    const jobject context = jni_activity();
    if (!g.package)
        g.package = jni_global(env, jni.call<jobject>(context, "android/content/Context", "getPackageName",
                                                  "()Ljava/lang/String;"));
    g.manager = jni_global(env, jni.call<jobject>(context, "android/content/Context", "getSystemService",
                                              "(Ljava/lang/String;)Ljava/lang/Object;", jni.text("accessibility")));
    constexpr char kManager[] = "android/view/accessibility/AccessibilityManager";
    jni.call<jboolean>(g.manager, kManager, "addAccessibilityStateChangeListener",
                       "(Landroid/view/accessibility/AccessibilityManager$AccessibilityStateChangeListener;)Z", context);
    jni.call<jboolean>(g.manager, kManager, "addTouchExplorationStateChangeListener",
                       "(Landroid/view/accessibility/AccessibilityManager$TouchExplorationStateChangeListener;)Z",
                       context);
    g.enabled_call = jni.method(kManager, "isEnabled", "()Z");
    g.exploring_call = jni.method(kManager, "isTouchExplorationEnabled", "()Z");
    if (!jni.ok() || !g.manager || !g.enabled_call || !g.exploring_call) {
        log_write(LogLevel::warning, "accessibility", "android_manager_missing");
        jni_drop(env, &g.manager);
        return;
    }
    follow_services(env);
}

void application_android_accessibility_stop(jobject activity) noexcept {
    JNIEnv* env = jni_env();
    if (!env || !g.manager) return;
    JniScope jni;
    constexpr char kManager[] = "android/view/accessibility/AccessibilityManager";
    jni.call<jboolean>(g.manager, kManager, "removeAccessibilityStateChangeListener",
                       "(Landroid/view/accessibility/AccessibilityManager$AccessibilityStateChangeListener;)Z",
                       activity);
    jni.call<jboolean>(g.manager, kManager, "removeTouchExplorationStateChangeListener",
                       "(Landroid/view/accessibility/AccessibilityManager$TouchExplorationStateChangeListener;)Z",
                       activity);
}

void application_android_accessibility_turn() noexcept {
    if (!listening() || !g_access.throttle.deferred) return;
    const u64 now = clock_monotonic_milliseconds();
    if (!ui_access_throttle_delay(g_access.throttle, now)) publish_when_due(now);
}

u32 application_android_accessibility_wait_ms() noexcept {
    return listening() && g_access.throttle.deferred
               ? static_cast<u32>(ui_access_throttle_delay(g_access.throttle, clock_monotonic_milliseconds()))
               : 0xFFFF'FFFFu;
}

// Input that can move the focus or change the structure makes the next snapshot urgent.
bool application_accessibility_window_event(const WindowEvent& event) noexcept {
    switch (event.type) {
    case EventType::wake:
        if (event.wake.cause != wake_accessibility) return false;
        g_access.posted = false;
        run_pending();
        return true;
    case EventType::destroyed:
        application_accessibility_shutdown();
        return false;
    case EventType::key_down:
    case EventType::character:
    case EventType::focus_changed:
    case EventType::activation_changed:
        if (listening()) ui_access_throttle_mark_urgent(&g_access.throttle);
        return false;
    default: return false;
    }
}

void application_accessibility_frame_presented() noexcept {
    g_access.dirty = true;
    if (listening()) publish_when_due(clock_monotonic_milliseconds());
}

void application_accessibility_shutdown() noexcept {
    if (g_access.shut_down) return;
    g_access.shut_down = true;
    window_android_set_explore_listener(nullptr);
}

}
