#include "maicord/core/ascii.hpp"
#include "maicord/core/data_path.hpp"
#include "maicord/core/hash.hpp"
#include "maicord/core/log.hpp"
#include "maicord/core/memory.hpp"
#include "maicord/core/slice.hpp"
#include "maicord/platform/dbus/bus.hpp"
#include "maicord/platform/dbus/instance.hpp"
#include "maicord/platform/dbus/session.hpp"
#include "maicord/sys/linux/calls.hpp"
#include "maicord/sys/linux/path.hpp"

namespace maicord::dbus {
namespace {

constexpr const char kApplicationInterface[] = "org.freedesktop.Application";

struct Instance {
    bool primary;
    bool bus_backend;
    bool hook_added;
    char name[160];
    char path[200];
    InstanceHandler handler;
    bool pending;
    LaunchRequest pending_request;
    int lock_fd;  // the profile's lock file without a session bus; 0 when none (descriptor 0 is standard input)
};

Instance g;

// The interface only: object_handle_standard (bus.cpp) adds the node and the standard interfaces.
const char kApplicationIntrospection[] =
    "<interface name=\"org.freedesktop.Application\">"
    "<method name=\"Activate\"><arg type=\"a{sv}\" name=\"platform_data\"/></method>"
    "<method name=\"Open\"><arg type=\"as\" name=\"uris\"/><arg type=\"a{sv}\" name=\"platform_data\"/></method>"
    "<method name=\"ActivateAction\"><arg type=\"s\" name=\"action_name\"/><arg type=\"av\" name=\"parameter\"/>"
    "<arg type=\"a{sv}\" name=\"platform_data\"/></method>"
    "</interface>";

// FNV-1a of a, 0xFF, b, 0xFF.
u64 hash_of(const char* a, const char* b) noexcept {
    const u64 first = hash64_mix(hash64_bytes(kHash64Seed, a, c_string_length(a)), 0xFF);
    return hash64_mix(hash64_bytes(first, b, c_string_length(b)), 0xFF);
}

void hex16(u64 value, char* out) noexcept {
    for (u32 i = 0; i < 16; ++i) out[i] = ascii_hex_digit(static_cast<u32>(value >> ((15 - i) * 4)));
}

// A request, delivered now or kept until a handler is set.
void deliver(const LaunchRequest& request) noexcept {
    if (g.handler) {
        g.handler(request);
        return;
    }
    g.pending = true;
    g.pending_request = request;
}

// The activation token of a platform-data dictionary, at the reader's `a{sv}`.
void read_platform_data(Reader* r, char (&token)[kLaunchTokenCapacity]) noexcept {
    token[0] = 0;
    if (!reader_enter_array(r)) return;
    while (reader_more(*r)) {
        const char* key = nullptr;
        const char* signature = nullptr;
        if (!reader_enter_struct(r) || !reader_string(r, &key, nullptr) || !reader_enter_variant(r, &signature))
            break;
        if (signature[0] == 's' &&
            (c_string_equal(key, "activation-token") || (c_string_equal(key, "desktop-startup-id") && !token[0]))) {
            const char* value = nullptr;
            if (reader_string(r, &value, nullptr)) c_string_copy(token, sizeof(token), value);
        }
        if (!reader_leave(r) || !reader_leave(r))  // the variant, then the entry
            break;
    }
}

bool application_call(void*, Connection* c, const Message& call) noexcept {
    const ExportedObject object{nullptr, nullptr, nullptr, kApplicationIntrospection};
    if (object_handle_standard(c, call, object)) return true;
    if (!call.interface || !c_string_equal(call.interface, kApplicationInterface)) return false;
    Reader r;
    message_reader(call, &r);
    LaunchRequest request{};
    if (c_string_equal(call.member, "Activate")) {
        read_platform_data(&r, request.activation_token);
    } else if (c_string_equal(call.member, "Open")) {
        if (!reader_enter_array(&r)) {
            connection_reply_error(c, call, "org.freedesktop.DBus.Error.InvalidArgs", "Open(as a{sv})");
            return true;
        }
        const char* uri = nullptr;
        u32 length = 0;
        if (reader_more(r) && reader_string(&r, &uri, &length) && length < kLaunchUrlCapacity) {
            copy_bytes(request.url, uri, length + 1);
            request.url_bytes = length;
            request.url_present = true;
        }
        if (!reader_leave(&r)) {
            connection_reply_error(c, call, "org.freedesktop.DBus.Error.InvalidArgs", "Open(as a{sv})");
            return true;
        }
        read_platform_data(&r, request.activation_token);
    } else if (c_string_equal(call.member, "ActivateAction")) {
        // Actions are not defined: the application comes forward.
    } else {
        return false;
    }
    connection_reply(c, call, nullptr);
    deliver(request);
    return true;
}

void export_application(Connection* c) noexcept { connection_export_object(c, g.path, application_call); }

// The bus backend: take the name again after a reconnect.
void on_session(Connection* c) noexcept {
    if (!g.primary || !g.bus_backend) return;
    if (connection_request_name(c, g.name, 3000)) export_application(c);
    else log_write(LogLevel::warning, "instance", "the application's bus name was lost");
}

InstanceResult forward_over_bus(Connection* c, const LaunchRequest& request, u32 timeout_ms) noexcept {
    Builder body;
    builder_init(&body);
    const bool open = request.url_present;
    if (open) {
        builder_open_array(&body, "s");
        builder_string(&body, request.url, request.url_bytes);
        builder_close_array(&body);
    }
    builder_open_array(&body, "{sv}");
    if (request.activation_token[0])
        builder_dict_string(&body, "activation-token", request.activation_token);
    builder_close_array(&body);
    const CallTarget target{g.name, g.path, kApplicationInterface, open ? "Open" : "Activate"};
    Message reply;
    const Status status = connection_call_sync(c, target, &body, timeout_ms, &reply);
    builder_release(&body);
    message_release(&reply);
    return status == Status::ok ? InstanceResult::forwarded : InstanceResult::refused;
}

// The profile's lock file without a session bus: an exclusive flock that a second process cannot take while the first
// one runs. Open for the life of the process (the kernel drops the lock when the process ends). The answer is
// primary, refused (another process holds it) or unguarded (no data directory).
InstanceResult lock_profile() noexcept {
    wchar_t wide[1024];
    char path[3072];
    if (!data_path(wide, 1024, L"instance.lock", true).ok() || !path_to_utf8(wide, path, sizeof(path))) {
        log_write(LogLevel::warning, "instance", "no single-instance lock: the data directory is not available");
        return InstanceResult::unguarded;
    }
    const long opened = sys_open(path, kOpenReadWrite | kOpenCreate, 0600);
    if (syscall_failed(opened)) {
        log_write(LogLevel::warning, "instance", "no single-instance lock: the lock file does not open");
        return InstanceResult::unguarded;
    }
    const int fd = static_cast<int>(opened);
    if (sys_flock(fd, kLockExclusive | kLockNonBlock) == -kErrorAgain) {
        sys_close(fd);
        static constexpr char kText[] =
            "MaiCord already runs on this profile, and without a D-Bus session bus it cannot take this launch\n";
        sys_write(2, kText, sizeof(kText) - 1);
        log_write(LogLevel::warning, "instance", "another process holds the profile's lock and there is no session bus");
        return InstanceResult::refused;
    }
    g.lock_fd = fd;
    g.primary = true;
    return InstanceResult::primary;
}

} // namespace

bool instance_bus_name(const char* application_id, const char* profile_key, char* name, u32 name_capacity, char* path,
                       u32 path_capacity) noexcept {
    const u32 length = c_string_length(application_id);
    u32 elements = 1;
    bool element_start = true;
    for (u32 i = 0; i < length; ++i) {
        const char c = application_id[i];
        const bool alpha = (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || c == '_' || c == '-';
        const bool digit = c >= '0' && c <= '9';
        if (c == '.') {
            if (element_start) return false;
            element_start = true;
            ++elements;
            continue;
        }
        if (!alpha && !digit) return false;
        if (element_start && digit) return false;
        element_start = false;
    }
    if (element_start || elements < 2 || length > 100) return false;
    const bool profile = profile_key && *profile_key;
    char suffix[20];
    u32 suffix_length = 0;
    if (profile) {
        suffix[suffix_length++] = '.';
        suffix[suffix_length++] = 'p';
        hex16(hash_of(application_id, profile_key), suffix + suffix_length);
        suffix_length += 16;
    }
    if (length + suffix_length + 1 > name_capacity || length + suffix_length + 2 > path_capacity)
        return false;
    copy_bytes(name, application_id, length);
    copy_bytes(name + length, suffix, suffix_length);
    name[length + suffix_length] = 0;
    // The object path: '/' and the name's elements, '.' as '/', '-' as '_' (a path element has no dash).
    path[0] = '/';
    for (u32 i = 0; i < length + suffix_length; ++i)
        path[i + 1] = name[i] == '.' ? '/' : name[i] == '-' ? '_' : name[i];
    path[length + suffix_length + 1] = 0;
    return true;
}

InstanceResult instance_acquire(const InstanceConfig& config, const LaunchRequest& request, u32 timeout_ms) noexcept {
    if (g.primary) return InstanceResult::primary;
    if (!instance_bus_name(config.application_id, config.profile_key, g.name, sizeof(g.name), g.path, sizeof(g.path))) {
        log_write(LogLevel::warning, "instance", "the application id is not a valid bus name");
        return InstanceResult::unguarded;
    }
    if (session_bus_open()) {
        Connection* c = session_bus();
        const u32 owner = c ? connection_name_reply(c, g.name, true, 5000) : 0;
        if (owner == 1 || owner == 4) {
            g.primary = true;
            g.bus_backend = true;
            export_application(c);
            if (!g.hook_added) {
                g.hook_added = true;
                session_bus_add_hook(on_session);
            }
            return InstanceResult::primary;
        }
        if (owner == 3) return forward_over_bus(c, request, timeout_ms);
        log_write(LogLevel::info, "instance", "the bus did not grant the application's name");
    }
    return lock_profile();
}

void instance_set_handler(InstanceHandler handler) noexcept {
    g.handler = handler;
    if (handler && g.pending) {
        g.pending = false;
        const LaunchRequest request = g.pending_request;
        handler(request);
    }
}

void instance_release() noexcept {
    if (g.lock_fd > 0) {
        sys_close(g.lock_fd);
        g.lock_fd = 0;
    }
    if (g.primary && g.bus_backend) {
        if (Connection* c = session_bus()) {
            connection_unexport_object(c, g.path);
            connection_release_name(c, g.name, 1000);
        }
    }
    g.primary = false;
    g.bus_backend = false;
}

} // namespace maicord::dbus
