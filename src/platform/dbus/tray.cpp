#include "maicord/core/decimal.hpp"
#include "maicord/core/heap.hpp"
#include "maicord/core/log.hpp"
#include "maicord/core/memory.hpp"
#include "maicord/core/slice.hpp"
#include "maicord/platform/dbus/bus.hpp"
#include "maicord/platform/dbus/session.hpp"
#include "maicord/platform/dbus/tray.hpp"
#include "maicord/sys/linux/process.hpp"

namespace maicord::dbus {
namespace {

constexpr const char* kWatcherName = "org.kde.StatusNotifierWatcher";
constexpr const char* kWatcherPath = "/StatusNotifierWatcher";
constexpr const char* kItemPath = "/StatusNotifierItem";
constexpr const char* kMenuPath = "/MenuBar";
constexpr const char* kItemInterface = "org.kde.StatusNotifierItem";
constexpr const char* kMenuInterface = "com.canonical.dbusmenu";
constexpr u32 kMaxPixmapPixels = 64 * 64;
constexpr u32 kMaxItems = 32;  // menu entries and the separators between them
constexpr u32 kLabelBytes = 96;

struct Item {
    u32 command;  // 0 for a separator
    bool checkable, checked, separator;
    char label[kLabelBytes];
};

struct Tray {
    bool started;
    bool registered;
    bool hook_added;
    TrayHandler handler;
    void* context;
    u32 watch;
    char service[96];
    char title[64];
    char tooltip[192];
    u32 icon_count;
    u32 icon_width[kTrayMaximumPixmaps];
    u32 icon_height[kTrayMaximumPixmaps];
    u32 pixels[kTrayMaximumPixmaps][kMaxPixmapPixels];
    Item items[kMaxItems];
    u32 item_count;
    u32 revision;
    // ProvideXdgActivationToken's token for the next event; "" when none.
    char activation_token[kTrayTokenCapacity];
};

Tray g;

// The interfaces only: object_handle_standard (bus.cpp) adds the node and the standard interfaces.
const char kItemIntrospection[] =
    "<interface name=\"org.kde.StatusNotifierItem\">"
    "<property name=\"Category\" type=\"s\" access=\"read\"/>"
    "<property name=\"Id\" type=\"s\" access=\"read\"/>"
    "<property name=\"Title\" type=\"s\" access=\"read\"/>"
    "<property name=\"Status\" type=\"s\" access=\"read\"/>"
    "<property name=\"WindowId\" type=\"u\" access=\"read\"/>"
    "<property name=\"IconThemePath\" type=\"s\" access=\"read\"/>"
    "<property name=\"Menu\" type=\"o\" access=\"read\"/>"
    "<property name=\"ItemIsMenu\" type=\"b\" access=\"read\"/>"
    "<property name=\"IconName\" type=\"s\" access=\"read\"/>"
    "<property name=\"IconPixmap\" type=\"a(iiay)\" access=\"read\"/>"
    "<property name=\"OverlayIconName\" type=\"s\" access=\"read\"/>"
    "<property name=\"OverlayIconPixmap\" type=\"a(iiay)\" access=\"read\"/>"
    "<property name=\"AttentionIconName\" type=\"s\" access=\"read\"/>"
    "<property name=\"AttentionIconPixmap\" type=\"a(iiay)\" access=\"read\"/>"
    "<property name=\"AttentionMovieName\" type=\"s\" access=\"read\"/>"
    "<property name=\"ToolTip\" type=\"(sa(iiay)ss)\" access=\"read\"/>"
    "<method name=\"ContextMenu\"><arg type=\"i\" name=\"x\"/><arg type=\"i\" name=\"y\"/></method>"
    "<method name=\"Activate\"><arg type=\"i\" name=\"x\"/><arg type=\"i\" name=\"y\"/></method>"
    "<method name=\"SecondaryActivate\"><arg type=\"i\" name=\"x\"/><arg type=\"i\" name=\"y\"/></method>"
    "<method name=\"ProvideXdgActivationToken\"><arg type=\"s\" name=\"token\"/></method>"
    "<method name=\"Scroll\"><arg type=\"i\" name=\"delta\"/><arg type=\"s\" name=\"orientation\"/></method>"
    "<signal name=\"NewTitle\"/>"
    "<signal name=\"NewIcon\"/>"
    "<signal name=\"NewAttentionIcon\"/>"
    "<signal name=\"NewOverlayIcon\"/>"
    "<signal name=\"NewToolTip\"/>"
    "<signal name=\"NewStatus\"><arg type=\"s\" name=\"status\"/></signal>"
    "</interface>";

const char kMenuIntrospection[] =
    "<interface name=\"com.canonical.dbusmenu\">"
    "<property name=\"Version\" type=\"u\" access=\"read\"/>"
    "<property name=\"TextDirection\" type=\"s\" access=\"read\"/>"
    "<property name=\"Status\" type=\"s\" access=\"read\"/>"
    "<property name=\"IconThemePath\" type=\"as\" access=\"read\"/>"
    "<method name=\"GetLayout\"><arg type=\"i\" name=\"parentId\"/><arg type=\"i\" name=\"recursionDepth\"/>"
    "<arg type=\"as\" name=\"propertyNames\"/><arg type=\"u\" name=\"revision\" direction=\"out\"/>"
    "<arg type=\"(ia{sv}av)\" name=\"layout\" direction=\"out\"/></method>"
    "<method name=\"GetGroupProperties\"><arg type=\"ai\" name=\"ids\"/><arg type=\"as\" name=\"propertyNames\"/>"
    "<arg type=\"a(ia{sv})\" name=\"properties\" direction=\"out\"/></method>"
    "<method name=\"GetProperty\"><arg type=\"i\" name=\"id\"/><arg type=\"s\" name=\"name\"/>"
    "<arg type=\"v\" name=\"value\" direction=\"out\"/></method>"
    "<method name=\"Event\"><arg type=\"i\" name=\"id\"/><arg type=\"s\" name=\"eventId\"/>"
    "<arg type=\"v\" name=\"data\"/><arg type=\"u\" name=\"timestamp\"/></method>"
    "<method name=\"EventGroup\"><arg type=\"a(isvu)\" name=\"events\"/><arg type=\"ai\" name=\"idErrors\" direction=\"out\"/></method>"
    "<method name=\"AboutToShow\"><arg type=\"i\" name=\"id\"/><arg type=\"b\" name=\"needUpdate\" direction=\"out\"/></method>"
    "<method name=\"AboutToShowGroup\"><arg type=\"ai\" name=\"ids\"/><arg type=\"ai\" name=\"updatesNeeded\" direction=\"out\"/>"
    "<arg type=\"ai\" name=\"idErrors\" direction=\"out\"/></method>"
    "<signal name=\"ItemsPropertiesUpdated\"><arg type=\"a(ia{sv})\" name=\"updatedProps\"/><arg type=\"a(ias)\" name=\"removedProps\"/></signal>"
    "<signal name=\"LayoutUpdated\"><arg type=\"u\" name=\"revision\"/><arg type=\"i\" name=\"parent\"/></signal>"
    "<signal name=\"ItemActivationRequested\"><arg type=\"i\" name=\"id\"/><arg type=\"u\" name=\"timestamp\"/></signal>"
    "</interface>";

void emit_event(TrayEventKind kind, i32 x, i32 y, u32 command) noexcept {
    if (!g.handler)
        return;
    TrayEvent event{};
    event.kind = kind;
    event.x = x;
    event.y = y;
    event.command = command;
    event.activation_token = g.activation_token;
    g.handler(g.context, event);
    g.activation_token[0] = 0;
}

// StatusNotifierItem properties ---------------------------------------------------------------------------------------

void variant_text(Builder* b, const char* signature, const char* text) noexcept {
    builder_open_variant(b, signature);
    builder_string(b, text);
    builder_close_variant(b);
}

// The ARGB32 byte order the SNI property wants (network order: alpha, red, green, blue) from 0xAARRGGBB pixels.
void pixmap_bytes(const u32* pixels, u32 count, u8* bytes) noexcept {
    for (u32 i = 0; i < count; ++i) {
        const u32 p = pixels[i];
        bytes[i * 4] = static_cast<u8>(p >> 24);
        bytes[i * 4 + 1] = static_cast<u8>(p >> 16);
        bytes[i * 4 + 2] = static_cast<u8>(p >> 8);
        bytes[i * 4 + 3] = static_cast<u8>(p);
    }
}

// a(iiay) of the state's icons (empty when there are none), as the value of the open variant.
void write_pixmaps(Builder* b) noexcept {
    builder_open_variant(b, "a(iiay)");
    builder_open_array(b, "(iiay)");
    for (u32 i = 0; i < g.icon_count; ++i) {
        const u32 count = g.icon_width[i] * g.icon_height[i];
        u8* bytes = static_cast<u8*>(heap_allocate(count * 4 + 1));
        if (!bytes) {
            b->failed = true;
            break;
        }
        pixmap_bytes(g.pixels[i], count, bytes);
        builder_open_struct(b, "(iiay)");
        builder_i32(b, static_cast<i32>(g.icon_width[i]));
        builder_i32(b, static_cast<i32>(g.icon_height[i]));
        builder_byte_array(b, bytes, count * 4);
        builder_close_struct(b);
        heap_free(bytes);
    }
    builder_close_array(b);
    builder_close_variant(b);
}

void write_empty_pixmaps(Builder* b) noexcept {
    builder_open_variant(b, "a(iiay)");
    builder_open_array(b, "(iiay)");
    builder_close_array(b);
    builder_close_variant(b);
}

#define TRAY_ENUMERATOR(name) name,
#define TRAY_NAME(name) #name "\0"

// The properties in the order the writer takes their index: the enumerators are the positions in the name pool.
#define TRAY_ITEM_PROPERTIES(M)                                                                                      \
    M(Category) M(Id) M(Title) M(Status) M(WindowId) M(IconThemePath) M(Menu) M(ItemIsMenu) M(IconName)               \
    M(IconPixmap) M(OverlayIconName) M(OverlayIconPixmap) M(AttentionIconName) M(AttentionIconPixmap)                \
    M(AttentionMovieName) M(ToolTip)
enum class ItemProperty : u32 { TRAY_ITEM_PROPERTIES(TRAY_ENUMERATOR) };
constexpr char kItemPropertyNames[] = TRAY_ITEM_PROPERTIES(TRAY_NAME);

void write_item_property(u32 index, Builder* b) noexcept {
    using enum ItemProperty;
    switch (static_cast<ItemProperty>(index)) {
    case Category:
        variant_text(b, "s", "ApplicationStatus");
        break;
    case Id:
        variant_text(b, "s", "maicord");  // the application's id for the host
        break;
    case Title:
        variant_text(b, "s", g.title);
        break;
    case Status:
        variant_text(b, "s", "Active");
        break;
    case WindowId:
        builder_open_variant(b, "u");
        builder_u32(b, 0);
        builder_close_variant(b);
        break;
    case IconThemePath:
    case IconName:
    case OverlayIconName:
    case AttentionIconName:
    case AttentionMovieName:
        variant_text(b, "s", "");
        break;
    case Menu:
        builder_open_variant(b, "o");
        builder_object_path(b, kMenuPath);
        builder_close_variant(b);
        break;
    case ItemIsMenu:
        builder_open_variant(b, "b");
        builder_bool(b, false);
        builder_close_variant(b);
        break;
    case IconPixmap:
    case AttentionIconPixmap:
        write_pixmaps(b);
        break;
    case OverlayIconPixmap:
        write_empty_pixmaps(b);
        break;
    case ToolTip:
        // (icon name, icon pixmaps, title, description)
        builder_open_variant(b, "(sa(iiay)ss)");
        builder_open_struct(b, "(sa(iiay)ss)");
        builder_string(b, "");
        builder_open_array(b, "(iiay)");
        builder_close_array(b);
        builder_string(b, g.title);
        builder_string(b, g.tooltip);
        builder_close_struct(b);
        builder_close_variant(b);
        break;
    }
}

ExportedObject item_object() noexcept {
    return ExportedObject{kItemInterface, kItemPropertyNames, write_item_property, kItemIntrospection};
}

bool item_call(void*, Connection* c, const Message& call) noexcept {
    if (object_handle_standard(c, call, item_object()))
        return true;
    if (!call.interface || !c_string_equal(call.interface, kItemInterface))
        return false;
    Reader r;
    message_reader(call, &r);
    if (c_string_equal(call.member, "Activate") || c_string_equal(call.member, "SecondaryActivate") ||
        c_string_equal(call.member, "ContextMenu")) {
        i32 x = 0;
        i32 y = 0;
        if (!reader_i32(&r, &x) || !reader_i32(&r, &y)) {
            connection_reply_error(c, call, "org.freedesktop.DBus.Error.InvalidArgs", "(ii)");
            return true;
        }
        connection_reply(c, call, nullptr);
        emit_event(c_string_equal(call.member, "Activate")            ? TrayEventKind::activate
                   : c_string_equal(call.member, "SecondaryActivate") ? TrayEventKind::secondary_activate
                                                                  : TrayEventKind::context_menu,
                   x, y, 0);
        return true;
    }
    if (c_string_equal(call.member, "Scroll")) {
        connection_reply(c, call, nullptr);
        return true;
    }
    // Plasma sends a token just before it activates the item or one of its menu entries.
    if (c_string_equal(call.member, "ProvideXdgActivationToken")) {
        const char* token = nullptr;
        u32 length = 0;
        if (!reader_string(&r, &token, &length)) {
            connection_reply_error(c, call, "org.freedesktop.DBus.Error.InvalidArgs", "(s)");
            return true;
        }
        g.activation_token[0] = 0;
        if (length < sizeof(g.activation_token))
            c_string_copy(g.activation_token, sizeof(g.activation_token), token);
        connection_reply(c, call, nullptr);
        return true;
    }
    return false;
}

// dbusmenu --------------------------------------------------------------------------------------------------------------

#define TRAY_MENU_PROPERTIES(M) M(Version) M(TextDirection) M(Status) M(IconThemePath)
enum class MenuProperty : u32 { TRAY_MENU_PROPERTIES(TRAY_ENUMERATOR) };
constexpr char kMenuPropertyNames[] = TRAY_MENU_PROPERTIES(TRAY_NAME);

void write_menu_property(u32 index, Builder* b) noexcept {
    using enum MenuProperty;
    switch (static_cast<MenuProperty>(index)) {
    case Version:
        builder_open_variant(b, "u");
        builder_u32(b, 3);
        builder_close_variant(b);
        break;
    case TextDirection:
        variant_text(b, "s", "ltr");
        break;
    case Status:
        variant_text(b, "s", "normal");
        break;
    case IconThemePath:
        builder_open_variant(b, "as");
        builder_open_array(b, "s");
        builder_close_array(b);
        builder_close_variant(b);
        break;
    }
}

ExportedObject menu_object() noexcept {
    return ExportedObject{kMenuInterface, kMenuPropertyNames, write_menu_property, kMenuIntrospection};
}

const Item* item_by_id(i32 id) noexcept {
    return id >= 1 && static_cast<u32>(id) <= g.item_count ? &g.items[id - 1] : nullptr;
}

// One property of an item as dbusmenu has it: a name and a string, boolean or integer value.
struct Property {
    const char* name;
    char kind;  // 's', 'b' or 'i'
    const char* text;
    i32 number;
};
constexpr u32 kMaxProperties = 5;

// The properties of an item (id 0 is the root menu); how many.
u32 item_properties(i32 id, Property (&out)[kMaxProperties]) noexcept {
    u32 count = 0;
    if (id == 0) {
        out[count++] = {"children-display", 's', "submenu", 0};
    } else if (const Item* item = item_by_id(id)) {
        if (item->separator) {
            out[count++] = {"type", 's', "separator", 0};
        } else {
            out[count++] = {"label", 's', item->label, 0};
            out[count++] = {"enabled", 'b', nullptr, 1};
            out[count++] = {"visible", 'b', nullptr, 1};
            if (item->checkable) {
                out[count++] = {"toggle-type", 's', "checkmark", 0};
                out[count++] = {"toggle-state", 'i', nullptr, item->checked ? 1 : 0};
            }
        }
    }
    return count;
}

// The variant holding a property's value.
void write_property_value(Builder* b, const Property& property) noexcept {
    const char signature[2] = {property.kind, 0};
    builder_open_variant(b, signature);
    if (property.kind == 's')
        builder_string(b, property.text);
    else if (property.kind == 'b')
        builder_bool(b, property.number != 0);
    else
        builder_i32(b, property.number);
    builder_close_variant(b);
}

// a{sv} of one item.
void write_item_properties(Builder* b, i32 id) noexcept {
    Property properties[kMaxProperties];
    const u32 count = item_properties(id, properties);
    builder_open_array(b, "{sv}");
    for (u32 i = 0; i < count; ++i) {
        builder_open_entry(b);
        builder_string(b, properties[i].name);
        write_property_value(b, properties[i]);
        builder_close_entry(b);
    }
    builder_close_array(b);
}

// (ia{sv}av): the item and, within the depth, its children (only the root has any).
void write_layout(Builder* b, i32 id, i32 depth) noexcept {
    builder_open_struct(b, "(ia{sv}av)");
    builder_i32(b, id);
    write_item_properties(b, id);
    builder_open_array(b, "v");
    if (id == 0 && depth != 0) {
        for (u32 i = 0; i < g.item_count; ++i) {
            builder_open_variant(b, "(ia{sv}av)");
            write_layout(b, static_cast<i32>(i + 1), depth - 1);
            builder_close_variant(b);
        }
    }
    builder_close_array(b);
    builder_close_struct(b);
}

void menu_clicked(i32 id) noexcept {
    const Item* item = item_by_id(id);
    if (item && item->command)  // a separator's is 0
        emit_event(TrayEventKind::command, 0, 0, item->command);
}

// An InvalidArgs error for `call`, dropping the reply body being built.
bool reject(Connection* c, const Message& call, Builder* body, const char* text) noexcept {
    builder_release(body);
    connection_reply_error(c, call, "org.freedesktop.DBus.Error.InvalidArgs", text);
    return true;
}

bool menu_call(void*, Connection* c, const Message& call) noexcept {
    if (object_handle_standard(c, call, menu_object()))
        return true;
    if (!call.interface || !c_string_equal(call.interface, kMenuInterface))
        return false;
    Reader r;
    message_reader(call, &r);
    Builder body;
    builder_init(&body);
    bool ok = true;
    if (c_string_equal(call.member, "GetLayout")) {
        i32 parent = 0;
        i32 depth = 0;
        ok = reader_i32(&r, &parent) && reader_i32(&r, &depth);
        if (!ok || (parent != 0 && !item_by_id(parent)))
            return reject(c, call, &body, "no such menu item");
        builder_u32(&body, g.revision);
        write_layout(&body, parent, depth);
    } else if (c_string_equal(call.member, "GetGroupProperties")) {
        bool all = true;
        ok = reader_enter_array(&r);
        u32 ids[kMaxItems + 1];
        u32 count = 0;
        while (ok && reader_more(r)) {
            i32 id = 0;
            ok = reader_i32(&r, &id);
            if (ok && count < kMaxItems + 1)
                ids[count++] = static_cast<u32>(id);
            all = false;
        }
        ok = ok && reader_leave(&r);
        if (all) {
            for (u32 i = 0; i < g.item_count; ++i)
                ids[count++] = i + 1;
        }
        builder_open_array(&body, "(ia{sv})");
        for (u32 i = 0; ok && i < count; ++i) {
            if (ids[i] != 0 && !item_by_id(static_cast<i32>(ids[i])))
                continue;
            builder_open_struct(&body, "(ia{sv})");
            builder_i32(&body, static_cast<i32>(ids[i]));
            write_item_properties(&body, static_cast<i32>(ids[i]));
            builder_close_struct(&body);
        }
        builder_close_array(&body);
    } else if (c_string_equal(call.member, "GetProperty")) {
        i32 id = 0;
        const char* name = nullptr;
        Property properties[kMaxProperties];
        const u32 count = reader_i32(&r, &id) && reader_string(&r, &name, nullptr) ? item_properties(id, properties) : 0;
        u32 found = 0;
        while (found < count && !c_string_equal(properties[found].name, name))
            ++found;
        if (found == count)
            return reject(c, call, &body, "no such property");
        write_property_value(&body, properties[found]);
    } else if (c_string_equal(call.member, "Event")) {
        i32 id = 0;
        const char* event = nullptr;
        ok = reader_i32(&r, &id) && reader_string(&r, &event, nullptr);
        if (ok && c_string_equal(event, "clicked"))
            menu_clicked(id);
    } else if (c_string_equal(call.member, "EventGroup")) {
        ok = reader_enter_array(&r);
        while (ok && reader_more(r)) {
            i32 id = 0;
            const char* event = nullptr;
            ok = reader_enter_struct(&r) && reader_i32(&r, &id) && reader_string(&r, &event, nullptr) && reader_leave(&r);
            if (ok && c_string_equal(event, "clicked"))
                menu_clicked(id);
        }
        builder_open_array(&body, "i");
        builder_close_array(&body);
    } else if (c_string_equal(call.member, "AboutToShow")) {
        builder_bool(&body, false);
    } else if (c_string_equal(call.member, "AboutToShowGroup")) {
        builder_open_array(&body, "i");
        builder_close_array(&body);
        builder_open_array(&body, "i");
        builder_close_array(&body);
    } else {
        builder_release(&body);
        return false;
    }
    if (!ok || !builder_ok(body))
        return reject(c, call, &body, "malformed arguments");
    connection_reply(c, call, &body);
    builder_release(&body);
    return true;
}

void on_register_reply(void*, Status status, const Message* reply) noexcept {
    g.registered = status == Status::ok;
    if (!g.registered)
        log_write(LogLevel::trace, "tray", reply_error_name(status, reply, "registration failed"));
}

void register_item(Connection* c) noexcept {
    Builder body;
    builder_init(&body);
    builder_string(&body, g.service);
    const CallTarget target{kWatcherName, kWatcherPath, kWatcherName, "RegisterStatusNotifierItem"};
    connection_call(c, target, &body, 10000, on_register_reply, nullptr);
    builder_release(&body);
}

void on_watcher(void*, const char*, bool owned) noexcept {
    Connection* c = session_bus();
    if (!c || !g.started)
        return;
    if (owned)
        register_item(c);
    else
        g.registered = false;
}

void on_session(Connection* c) noexcept {
    if (!g.started)
        return;
    g.registered = false;
    if (!connection_request_name(c, g.service, 3000)) {
        log_write(LogLevel::trace, "tray", "the item's bus name could not be taken");
        return;
    }
    connection_export_object(c, kItemPath, item_call, nullptr);
    connection_export_object(c, kMenuPath, menu_call, nullptr);
    g.watch = connection_watch_name(c, kWatcherName, on_watcher, nullptr);
}

// Whether the item keeps `icon`: pixels and a size up to 64 x 64.
bool kept(const TrayPixmap& icon) noexcept {
    return icon.pixels && icon.width && icon.height && icon.width * icon.height <= kMaxPixmapPixels;
}

// Whether the icons the item would keep of `state` (the first kTrayMaximumPixmaps it can show) are the ones it holds.
bool same_icons(const TrayState& state) noexcept {
    u32 count = 0;
    for (u32 i = 0; i < state.icon_count && count < kTrayMaximumPixmaps; ++i) {
        const TrayPixmap& icon = state.icons[i];
        if (!kept(icon))
            continue;
        if (count == g.icon_count || icon.width != g.icon_width[count] || icon.height != g.icon_height[count] ||
            !bytes_equal(icon.pixels, g.pixels[count], icon.width * icon.height * 4))
            return false;
        ++count;
    }
    return count == g.icon_count;
}

bool same_menu(const TrayState& state) noexcept {
    u32 expected = 0;
    for (u32 i = 0; i < state.menu_count; ++i)
        expected += state.menu[i].separator_before ? 2 : 1;
    if (expected != g.item_count)
        return false;
    u32 at = 0;
    for (u32 i = 0; i < state.menu_count; ++i) {
        if (state.menu[i].separator_before && !g.items[at++].separator)
            return false;
        const Item& item = g.items[at++];
        if (item.command != state.menu[i].command || item.checkable != state.menu[i].checkable ||
            item.checked != state.menu[i].checked || !c_string_equal(item.label, state.menu[i].label))
            return false;
    }
    return true;
}

} // namespace

bool tray_start(TrayHandler handler, void* context) noexcept {
    if (g.started)
        return true;
    g.started = true;
    g.handler = handler;
    g.context = context;
    // org.kde.StatusNotifierItem-<pid>-<n>: the name hosts expect (the watcher is told it).
    const char prefix[] = "org.kde.StatusNotifierItem-";
    copy_bytes(g.service, prefix, sizeof(prefix) - 1);
    u32 length = sizeof(prefix) - 1;
    length += decimal_write(g.service + length, process_id());
    g.service[length++] = '-';
    g.service[length++] = '1';
    g.service[length] = 0;
    if (!g.hook_added) {
        g.hook_added = true;
        session_bus_add_hook(on_session);  // runs at once when the bus is already open
    }
    return session_bus_open() && session_bus() != nullptr;
}

bool tray_available() noexcept {
    return g.started && g.registered;
}

void tray_update(const TrayState& state) noexcept {
    const bool title_changed = !c_string_equal(g.title, state.title ? state.title : "");
    const bool tooltip_changed = !c_string_equal(g.tooltip, state.tooltip ? state.tooltip : "");
    const bool icons_changed = !same_icons(state);
    const bool menu_changed = !same_menu(state);
    if (!title_changed && !tooltip_changed && !icons_changed && !menu_changed)
        return;
    c_string_copy(g.title, sizeof(g.title), state.title);
    c_string_copy(g.tooltip, sizeof(g.tooltip), state.tooltip);
    if (icons_changed) {
        g.icon_count = 0;
        for (u32 i = 0; i < state.icon_count && g.icon_count < kTrayMaximumPixmaps; ++i) {
            const TrayPixmap& icon = state.icons[i];
            if (!kept(icon))
                continue;
            g.icon_width[g.icon_count] = icon.width;
            g.icon_height[g.icon_count] = icon.height;
            copy_bytes(g.pixels[g.icon_count], icon.pixels, icon.width * icon.height * 4);
            ++g.icon_count;
        }
    }
    if (menu_changed) {
        g.item_count = 0;
        for (u32 i = 0; i < state.menu_count && g.item_count + 2 <= kMaxItems; ++i) {
            if (state.menu[i].separator_before) {
                Item& separator = g.items[g.item_count++];
                separator = Item{};
                separator.separator = true;
            }
            Item& item = g.items[g.item_count++];
            item = Item{};
            item.command = state.menu[i].command;
            item.checkable = state.menu[i].checkable;
            item.checked = state.menu[i].checked;
            c_string_copy(item.label, sizeof(item.label), state.menu[i].label);
        }
        ++g.revision;
    }
    Connection* c = session_bus();
    if (!c || !g.started)
        return;
    if (title_changed)
        connection_emit(c, kItemPath, kItemInterface, "NewTitle", nullptr);
    if (icons_changed) {
        connection_emit(c, kItemPath, kItemInterface, "NewIcon", nullptr);
        connection_emit(c, kItemPath, kItemInterface, "NewAttentionIcon", nullptr);
    }
    if (tooltip_changed || title_changed)
        connection_emit(c, kItemPath, kItemInterface, "NewToolTip", nullptr);
    if (menu_changed) {
        Builder body;
        builder_init(&body);
        builder_u32(&body, g.revision);
        builder_i32(&body, 0);
        connection_emit(c, kMenuPath, kMenuInterface, "LayoutUpdated", &body);
        builder_release(&body);
    }
}

void tray_stop() noexcept {
    if (!g.started)
        return;
    if (Connection* c = session_bus()) {
        connection_unwatch_name(c, g.watch);
        connection_unexport_object(c, kItemPath);
        connection_unexport_object(c, kMenuPath);
        connection_release_name(c, g.service, 1000);
    }
    g.started = false;
    g.registered = false;
    g.watch = 0;
}

} // namespace maicord::dbus
