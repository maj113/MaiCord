// The system side of game detection: one process snapshot per scan, the "Add it!" program list, the saved games
// and detectable list files, and the detectable list's refresh worker. Matching is game_detection.cpp, the list's
// format and build detectable_list.cpp.
#include "maicord/app/account/game_detection.hpp"
#include "maicord/app/account/account_profile.hpp"
#include "maicord/app/net/file_persistence.hpp"
#include "maicord/app/update/https.hpp"
#include "maicord/core/ascii.hpp"
#include "maicord/core/data_path.hpp"
#include "maicord/core/interlocked.hpp"
#include "maicord/core/memory.hpp"
#include "maicord/core/scratch_pages.hpp"
#include "maicord/core/win32_process.hpp"
#include "maicord/os/file.hpp"
#include "maicord/os/thread.hpp"
#if defined(_WIN32)
#include "maicord/core/win32_user.hpp"
#include "maicord/os/text.hpp"
#include "maicord/sys/process_info.hpp"
#else
#include "maicord/sys/linux/calls.hpp"
#endif

namespace maicord {
namespace {
constexpr u32 kRecordBytes = 5 + kRegisteredGameMaximum * (19 + kRegisteredGameNameBytes + kRegisteredGameExecutableBytes);
// The command-line buffer, grown to the longest line read and reused (on Windows the query's UNICODE_STRING and
// its text, folded in place); only processes an argument entry names are read, so it usually never exists.
u8* g_line;
u32 g_line_capacity;
bool line_room(u32 bytes) noexcept {
    if (bytes <= g_line_capacity)
        return true;
    if (g_line)
        pages_release(g_line, g_line_capacity);
    g_line_capacity = (bytes + 4095) & ~4095u;
    g_line = static_cast<u8*>(commit_pages(g_line_capacity));
    if (!g_line)
        g_line_capacity = 0;
    return g_line != nullptr;
}
// Folds a line to lowercase ASCII (other characters become '?'): argument texts are ASCII.
char fold(u32 c) noexcept {
    return c && c < 0x80 ? ascii_lower(static_cast<char>(c)) : c ? '?' : ' ';
}

// Appends a candidate: its normalized path (or its file name when the path is unknown) and the argument texts its
// command line holds.
void add_process(GameScan* scan, u32* used, u32 pid, Utf8View path, Utf8View command_line,
                 const DetectableList& list) noexcept {
    char* text = scan->text + *used;
    const u32 room = sizeof(scan->text) - *used;
    u8 bytes = 0;
    if (room < kRegisteredGameExecutableBytes || !game_detection_normalize(path, text, &bytes))
        return;
    const Utf8View normalized{text, bytes};
    const u32 arguments = command_line.bytes ? game_detection_arguments(list, game_detection_file(normalized),
                                                                       command_line, {text + bytes, room - bytes})
                                             : 0;
    scan->processes[scan->count++] = {normalized, {text + bytes, arguments}, pid, true};
    *used += bytes + arguments;
}

#if defined(_WIN32)
constexpr u32 kProcessCommandLineInformation = 60; // PROCESSINFOCLASS; a UNICODE_STRING and its text follow.
constexpr u32 kCommandLineQueryLimit = 65536 + 16;
// The fields of SYSTEM_PROCESS_INFORMATION (winternl.h) that a scan reads. This is not the SDK struct: the SDK
// renamed a later field between generations, so no mirror of the whole record passes the conformance unit with each
// SDK. The three offsets read here (0, 56 and 80) are the same in all of them.
struct ProcessEntry {
    ULONG next_entry_offset, thread_count;
    u8 reserved[48];
    UNICODE_STRING image_name;
    LONG base_priority;
    HANDLE process_id;
};
static_assert(__builtin_offsetof(ProcessEntry, image_name) == 56 && __builtin_offsetof(ProcessEntry, process_id) == 80);
// The process list's size at the last scan: the first guess of the next scan.
u32 g_list_bytes;
constexpr u32 kListMarginBytes = 64 * 1024, kListMaximumBytes = 16 * 1024 * 1024;

struct WindowOwners {
    DWORD pids[512];
    u32 count;
    bool titled; // Only windows with a title (the "Add it!" list).
};
void add_owner(WindowOwners& owners, HWND window) noexcept {
    DWORD pid = 0;
    GetWindowThreadProcessId(window, &pid);
    for (u32 i = 0; i < owners.count; ++i)
        if (owners.pids[i] == pid)
            return;
    if (owners.count < 512)
        owners.pids[owners.count++] = pid;
}
BOOL CALLBACK collect_child(HWND window, LPARAM opaque) {
    add_owner(*reinterpret_cast<WindowOwners*>(opaque), window);
    return TRUE;
}
// Visible top-level windows that no other window owns. A packaged (UWP) app's frame belongs to the frame host; the
// app's own process owns the core window inside it.
BOOL CALLBACK collect_window(HWND window, LPARAM opaque) {
    auto& owners = *reinterpret_cast<WindowOwners*>(opaque);
    constexpr wchar_t kFrame[] = L"ApplicationFrameWindow";
    wchar_t name[sizeof(kFrame) / sizeof(kFrame[0])];
    if (!IsWindowVisible(window) || GetWindow(window, GW_OWNER) ||
        (owners.titled && GetWindowTextW(window, name, 2) <= 0))
        return TRUE;
    add_owner(owners, window);
    if (GetClassNameW(window, name, sizeof(kFrame) / sizeof(kFrame[0])) == sizeof(kFrame) / sizeof(kFrame[0]) - 1 &&
        bytes_equal(name, kFrame, sizeof(kFrame)))
        EnumChildWindows(window, collect_child, opaque);
    return TRUE;
}
bool owns_window(const WindowOwners& owners, u32 pid) noexcept {
    for (u32 i = 0; i < owners.count; ++i)
        if (owners.pids[i] == pid)
            return true;
    return false;
}
// The image path of a process as UTF-8, or 0: the query QueryFullProcessImageNameW makes (ProcessImageFileNameWin32,
// 43 in ntddk.h; a UNICODE_STRING and its text follow) into the 2,064 bytes that call gives it, without its heap copy.
u32 image_path(HANDLE process, char* output, u32 capacity) noexcept {
    UNICODE_STRING image[1 + 2048 / sizeof(UNICODE_STRING)];
    if (!process ||
        NtQueryInformationProcess(process, static_cast<PROCESSINFOCLASS>(43), image, sizeof(image), nullptr) < 0)
        return 0;
    return utf16_to_utf8(image->Buffer, image->Length / 2u, output, capacity, false);
}
Utf8View command_line(HANDLE process) noexcept {
    if (!process)
        return {};
    const auto query = [&](ULONG* needed) noexcept {
        return NtQueryInformationProcess(process, static_cast<PROCESSINFOCLASS>(kProcessCommandLineInformation),
                                         g_line, g_line_capacity, needed) >= 0;
    };
    ULONG needed = 0;
    if (!query(&needed) && (!needed || needed > kCommandLineQueryLimit || !line_room(needed) || !query(&needed)))
        return {};
    // Character i lands at byte i, before any character still to be read (they start past the header).
    const auto& line = *reinterpret_cast<const UNICODE_STRING*>(g_line);
    const wchar_t* text = line.Buffer;
    const u32 units = line.Length / 2;
    char* output = reinterpret_cast<char*>(g_line);
    for (u32 i = 0; i < units; ++i)
        output[i] = fold(text[i]);
    return {output, units};
}
// The file name of a list entry, normalized, or 0. Tool Help cut a name at MAX_PATH - 1 characters: so does this.
u32 file_name(const wchar_t* name, u32 units, char* output) noexcept {
    char utf8[kRegisteredGameExecutableBytes * 3];
    const u32 converted = utf16_to_utf8(name, minimum(units, 259u), utf8, sizeof(utf8), false);
    u8 bytes = 0;
    return converted && game_detection_normalize({utf8, converted}, output, &bytes) ? bytes : 0;
}
} // namespace

void game_detection_scan(const RegisteredGames& custom, const DetectableList& list, GameScan* scan) noexcept {
    scan->count = scan->foreground_pid = 0;
    // One query lists every process (Tool Help mapped its snapshot again for each entry). The list can grow between
    // two queries: each of three tries has room for the size the last one needed and a margin. A scan that gets no
    // list reports no game. The pages go back after the scan.
    u8* entries = nullptr;
    ULONG capacity = 0, bytes = 0;
    for (u32 attempt = 0; attempt < 3; ++attempt) {
        capacity = (g_list_bytes + kListMarginBytes + 4095) & ~4095u;
        entries = static_cast<u8*>(commit_pages(capacity));
        if (entries && NtQuerySystemInformation(SystemProcessInformation, entries, capacity, &bytes) >= 0 &&
            bytes <= capacity)
            break;
        if (entries)
            pages_release(entries, capacity);
        entries = nullptr;
        if (bytes <= capacity || bytes > kListMaximumBytes)
            return;
        g_list_bytes = bytes;
    }
    if (!entries)
        return;
    g_list_bytes = bytes;
    const DWORD self = process_id();
    const usize base = reinterpret_cast<usize>(entries);
    u32 used = 0;
    // Offsets and name ranges are checked against the bytes the query returned.
    for (u32 at = 0; scan->count < kGameScanProcesses && bytes - at >= sizeof(ProcessEntry);) {
        ProcessEntry entry;
        copy_bytes(&entry, entries + at, sizeof(entry));
        const DWORD pid = static_cast<DWORD>(reinterpret_cast<usize>(entry.process_id));
        const usize name = reinterpret_cast<usize>(entry.image_name.Buffer);
        const bool named = name >= base && name - base <= bytes && entry.image_name.Length <= bytes - (name - base);
        char file[kRegisteredGameExecutableBytes];
        const u32 file_bytes = pid == self || pid <= 4 || !named
                                   ? 0
                                   : file_name(entry.image_name.Buffer, entry.image_name.Length / 2u, file);
        const auto candidate = file_bytes ? game_detection_candidate(custom, list, {file, file_bytes})
                                          : GameCandidate{};
        if (candidate.named) {
            // A process MaiCord may not query keeps its file name.
            const HANDLE process = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid);
            char path[1024 * 3];
            const u32 path_bytes = image_path(process, path, sizeof(path));
            add_process(scan, &used, pid, path_bytes ? Utf8View{path, path_bytes} : Utf8View{file, file_bytes},
                        candidate.arguments ? command_line(process) : Utf8View{}, list);
            if (process)
                CloseHandle(process);
        }
        if (!entry.next_entry_offset || entry.next_entry_offset > bytes - at)
            break;
        at += entry.next_entry_offset;
    }
    pages_release(entries, capacity);
    if (!scan->count)
        return;
    WindowOwners owners; // only the first `count` pids are read
    owners.count = 0;
    owners.titled = false;
    EnumWindows(collect_window, reinterpret_cast<LPARAM>(&owners));
    for (u32 i = 0; i < scan->count; ++i)
        scan->processes[i].windowed = owns_window(owners, scan->processes[i].pid);
    DWORD foreground = 0;
    if (const HWND window = GetForegroundWindow())
        GetWindowThreadProcessId(window, &foreground);
    scan->foreground_pid = foreground;
}
u32 game_detection_choices(Slice<char> storage, Slice<Utf8View> paths) noexcept {
    WindowOwners owners;
    owners.count = 0;
    owners.titled = true;
    EnumWindows(collect_window, reinterpret_cast<LPARAM>(&owners));
    const DWORD self = process_id();
    u32 count = 0, used = 0;
    for (u32 i = 0; i < owners.count && count < paths.count; ++i) {
        if (owners.pids[i] == self || owners.pids[i] <= 4)
            continue;
        const HANDLE process = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, owners.pids[i]);
        char path[1024 * 3];
        const u32 path_bytes = image_path(process, path, sizeof(path));
        if (process)
            CloseHandle(process);
        u8 bytes = 0;
        if (!path_bytes || storage.count - used < kRegisteredGameExecutableBytes ||
            !game_detection_normalize({path, path_bytes}, storage.data + used, &bytes))
            continue;
        const Utf8View normalized{storage.data + used, bytes};
        bool listed = false;
        for (u32 k = 0; k < count && !listed; ++k)
            listed = utf8_equal(paths[k], normalized);
        if (listed)
            continue;
        paths[count++] = normalized;
        used += bytes;
    }
    return count;
}
#else
// Linux reads /proc as the official client does. /proc/<pid>/exe names a process's program, and only the
// user's own processes let it be read, so other users' and the kernel's are skipped; Wine and Proton keep
// the program's Windows path in argv[0], and Python runs the script its arguments name. Wayland tells no
// client which process owns a window, so every process counts as windowed and none as focused.
bool parse_pid(const char* name, u32* pid) noexcept {
    u32 value = 0;
    if (!*name)
        return false;
    for (; *name; ++name) {
        if (*name < '0' || *name > '9')
            return false;
        value = value * 10 + static_cast<u32>(*name - '0');
    }
    *pid = value;
    return true;
}
// A process's program, folded as game_detection_normalize folds it.
struct ProcessName {
    char path[kRegisteredGameExecutableBytes];
    u8 bytes;
    int fd; // /proc/<pid>/cmdline, open
};
bool has(Utf8View text, Utf8View part) noexcept {
    for (u32 at = 0; at + part.bytes <= text.bytes; ++at)
        if (bytes_equal(text.data + at, part.data, part.bytes))
            return true;
    return false;
}
// argv[0] as Wine and Proton set it: a drive path, or a file named *.exe.
bool windows_program(Utf8View argv0) noexcept {
    const Utf8View file = game_detection_file(argv0);
    const char* end = file.data + file.bytes;
    return (argv0.bytes > 2 && argv0.data[1] == ':') ||
           (file.bytes > 4 && end[-4] == '.' && ascii_lower(end[-3]) == 'e' &&
            ascii_lower(end[-2]) == 'x' && ascii_lower(end[-1]) == 'e');
}
// The programs the official client leaves out: under an sbin directory or /bin, and services (the path ends
// in "-daemon", "-monitor" or "-service" after its last '-').
bool system_program(Utf8View path) noexcept {
    u32 dash = path.bytes;
    while (dash && path.data[dash - 1] != '-')
        --dash;
    const Utf8View tail = dash ? Utf8View{path.data + dash - 1, path.bytes - dash + 1} : Utf8View{};
    return has(path, utf8_literal("/sbin/")) || utf8_starts_with(path, utf8_literal("/bin/")) ||
           utf8_equal(tail, utf8_literal("-daemon")) || utf8_equal(tail, utf8_literal("-monitor")) ||
           utf8_equal(tail, utf8_literal("-service"));
}
// The script of a Python command line (`arguments`: those after argv[0], each ended by '\0'): the first one
// that is not an option, past the values of -W and -X (-m's module counts); none for -c, or when the read
// cut the line before it.
Utf8View python_script(const char* arguments, u32 bytes) noexcept {
    bool value = false;
    for (u32 at = 0, end = 0; at < bytes; at = end + 1) {
        end = at;
        while (end < bytes && arguments[end])
            ++end;
        const Utf8View argument{arguments + at, end - at};
        if (end == bytes || !argument.bytes || utf8_equal(argument, utf8_literal("-c")))
            return {};
        if (value) {
            value = false;
        } else if (argument.data[0] != '-') {
            return argument;
        } else {
            value = utf8_equal(argument, utf8_literal("-W")) || utf8_equal(argument, utf8_literal("-X"));
        }
    }
    return {};
}
bool open_process(int proc, const char* pid, ProcessName* name) noexcept {
    char link[40] = "/proc/";
    u32 length = 6;
    for (; *pid && length < 26; ++pid)
        link[length++] = *pid;
    copy_bytes(link + length, "/exe", 5);
    char exe[1024];
    const long exe_bytes = sys_readlink(link, exe, sizeof(exe));
    if (exe_bytes <= 0)
        return false;
    copy_bytes(link + length, "/cmdline", 9);
    const long fd = sys_openat(proc, link + 6, kOpenReadOnly | kOpenCloseOnExec);
    if (fd < 0)
        return false;
    char line[512];
    const long read = sys_read(static_cast<int>(fd), line, sizeof(line));
    const u32 line_bytes = read > 0 ? static_cast<u32>(read) : 0;
    u32 first = 0;
    while (first < line_bytes && line[first])
        ++first;
    Utf8View program{exe, static_cast<u32>(exe_bytes)};
    if (windows_program({line, first})) {
        program = {line, first};
    } else if (has(program, utf8_literal("/bin/python")) && first < line_bytes) {
        const Utf8View script = python_script(line + first + 1, line_bytes - first - 1);
        if (script.bytes)
            program = script;
    }
    if (!game_detection_normalize(program, name->path, &name->bytes) ||
        system_program({name->path, name->bytes})) {
        sys_close(static_cast<int>(fd));
        return false;
    }
    name->fd = static_cast<int>(fd);
    return true;
}
constexpr u32 kCommandLineReadLimit = 1024 * 1024;
Utf8View command_line(int fd) noexcept {
    for (;;) {
        if (!line_room(4096))
            return {};
        const long bytes = sys_pread(fd, g_line, g_line_capacity, 0);
        if (bytes <= 0)
            return {};
        // A full buffer may have cut the line: read it again into a larger one.
        if (static_cast<u32>(bytes) == g_line_capacity && g_line_capacity < kCommandLineReadLimit &&
            line_room(g_line_capacity * 2))
            continue;
        char* line = reinterpret_cast<char*>(g_line);
        for (long i = 0; i < bytes; ++i)
            line[i] = fold(static_cast<u8>(line[i]));
        return {line, static_cast<u32>(bytes)};
    }
}
// Calls visit(pid, ProcessName) for each of the user's processes but this one and the system's, until it
// returns false.
template <typename Visit> void each_process(Visit visit) noexcept {
    const long proc = sys_open("/proc", kOpenReadOnly | kOpenDirectory);
    if (proc < 0)
        return;
    const u32 self = process_id();
    alignas(8) char records[4096];
    for (bool more = true; more;) {
        const long count = sys_getdents(static_cast<int>(proc), records, sizeof(records));
        if (count == -kErrorInterrupted)
            continue;
        if (count <= 0)
            break;
        for (long at = 0; at < count && more;) {
            const auto* record = reinterpret_cast<const Dirent64*>(records + at);
            at += record->record_length;
            const char* name = reinterpret_cast<const char*>(record) + kDirentNameOffset;
            u32 pid = 0;
            ProcessName process{};
            if (!parse_pid(name, &pid) || pid == self || !open_process(static_cast<int>(proc), name, &process))
                continue;
            more = visit(pid, process);
            sys_close(process.fd);
        }
    }
    sys_close(static_cast<int>(proc));
}
} // namespace

void game_detection_scan(const RegisteredGames& custom, const DetectableList& list, GameScan* scan) noexcept {
    scan->count = scan->foreground_pid = 0;
    u32 used = 0;
    each_process([&](u32 pid, const ProcessName& process) noexcept {
        const Utf8View path{process.path, process.bytes};
        const auto candidate = game_detection_candidate(custom, list, game_detection_file(path));
        if (candidate.named)
            add_process(scan, &used, pid, path, candidate.arguments ? command_line(process.fd) : Utf8View{},
                        list);
        return scan->count < kGameScanProcesses;
    });
}
u32 game_detection_choices(Slice<char> storage, Slice<Utf8View> paths) noexcept {
    // Each program takes a slot of the storage; once all are taken the oldest gives way, so the newest
    // processes stay (pids grow).
    const u32 slots = minimum<u32>(paths.count, storage.count / kRegisteredGameExecutableBytes);
    if (!slots)
        return 0;
    u32 count = 0, oldest = 0;
    each_process([&](u32, const ProcessName& process) noexcept {
        const Utf8View path{process.path, process.bytes};
        for (u32 k = 0; k < count; ++k)
            if (utf8_equal(paths[k], path))
                return true;
        u32 slot = count;
        if (count < slots) {
            ++count;
        } else {
            slot = oldest;
            oldest = (oldest + 1) % slots;
        }
        char* text = storage.data + slot * kRegisteredGameExecutableBytes;
        copy_bytes(text, path.data, path.bytes);
        paths[slot] = {text, path.bytes};
        return true;
    });
    // Oldest first, the slots run from `oldest` round to it; reversing both runs lists the newest first.
    const auto reverse = [&](u32 first, u32 end) noexcept {
        for (; first + 1 < end; ++first, --end) {
            const Utf8View swap = paths[first];
            paths[first] = paths[end - 1];
            paths[end - 1] = swap;
        }
    };
    reverse(0, oldest);
    reverse(oldest, count);
    return count;
}
#endif

void game_detection_release() noexcept {
    if (g_line)
        pages_release(g_line, g_line_capacity);
    g_line = nullptr;
    g_line_capacity = 0;
}

namespace {
bool detectables_path(wchar_t* path, u32* length, bool create) noexcept {
    const DataPathResult built = data_path(path, kAccountProfileMaximumPathCharacters, L"detectables.bin", create);
    *length = built.length;
    return built.ok();
}
// The refresh worker: one thread per refresh (once a day), joined by the UI thread.
struct Refresh {
    Thread* thread;
    UpdateHttpsTransport* https;
    volatile LONG finished;
    u64 now_ms;
    DetectableRefreshResult result;
} g_refresh;
UpdateTransportError native_exchange(void* context, const UpdateHttpRequest& request,
                                     const HttpsExchangeOptions& options, UpdateHttpResponse* response) noexcept {
    return https_exchange(static_cast<UpdateHttpsTransport*>(context), request, options, response);
}
u32 refresh_main(void*) noexcept {
    auto& r = g_refresh;
    u32 previous_bytes = 0;
    u8* previous = detectable_image_load(&previous_bytes);
    r.result = detectable_refresh_run({native_exchange, r.https, {previous, previous_bytes}, r.now_ms});
    if (previous)
        pages_release(previous, previous_bytes);
    wchar_t path[kAccountProfileMaximumPathCharacters];
    u32 length = 0;
    // An image that cannot be saved still serves this run.
    if (r.result.image && detectables_path(path, &length, true))
        file_persistence_write_atomic(path, length, {r.result.image, r.result.bytes}, false);
    InterlockedExchange(&r.finished, 1);
    return 0;
}
void refresh_close() noexcept {
    auto& r = g_refresh;
    thread_close(r.thread);
    update_https_release(r.https);
    pages_release(r.https, sizeof(UpdateHttpsTransport));
    r.thread = nullptr;
    r.https = nullptr;
}
} // namespace

u8* detectable_image_load(u32* bytes) noexcept {
    *bytes = 0;
    wchar_t path[kAccountProfileMaximumPathCharacters];
    u32 length = 0;
    if (!detectables_path(path, &length, false))
        return nullptr;
    const FileHandle file =
        file_open(path, {FileAccess::read, FileCreate::existing, kFileShareRead | kFileShareWrite | kFileShareDelete, 0});
    if (file == INVALID_HANDLE_VALUE)
        return nullptr;
    u64 size = 0;
    u8* image = file_size(file, &size) && size && size <= kDetectableGamesMaximumBytes
                    ? static_cast<u8*>(commit_pages(static_cast<usize>(size)))
                    : nullptr;
    u32 error = 0;
    const bool read = image && file_persistence_read_complete(file, {image, static_cast<u32>(size)}, &error);
    file_close(file);
    if (image && !read) {
        pages_release(image, static_cast<usize>(size));
        image = nullptr;
    }
    *bytes = image ? static_cast<u32>(size) : 0;
    return image;
}
bool detectable_refresh_start(u64 now_ms) noexcept {
    auto& r = g_refresh;
    if (r.thread)
        return false;
    r.https = static_cast<UpdateHttpsTransport*>(commit_pages(sizeof(UpdateHttpsTransport)));
    if (!r.https || !update_https_initialize(r.https)) {
        if (r.https)
            pages_release(r.https, sizeof(UpdateHttpsTransport));
        r.https = nullptr;
        return false;
    }
    r.now_ms = now_ms;
    r.result = {};
    InterlockedExchange(&r.finished, 0);
    r.thread = thread_start(refresh_main, nullptr, 256 * 1024, nullptr);
    if (!r.thread) {
        update_https_release(r.https);
        pages_release(r.https, sizeof(UpdateHttpsTransport));
        r.https = nullptr;
    }
    return r.thread != nullptr;
}
DetectableRefreshResult detectable_refresh_take(bool* finished) noexcept {
    auto& r = g_refresh;
    *finished = r.thread && read_acquire(&r.finished) && thread_wait(r.thread, 0);
    if (!*finished)
        return {};
    refresh_close();
    const DetectableRefreshResult result = r.result;
    r.result = {};
    return result;
}
void detectable_refresh_cancel() noexcept {
    auto& r = g_refresh;
    if (!r.thread)
        return;
    update_https_cancel(r.https);
    // A worker that does not stop keeps its memory: it may still be writing to it.
    if (!thread_wait(r.thread, 5000))
        return;
    refresh_close();
    if (r.result.image)
        pages_release(r.result.image, r.result.bytes);
    r.result = {};
}

bool registered_games_load(RegisteredGames* games) noexcept {
    reset_value(games);
    wchar_t path[kAccountProfileMaximumPathCharacters];
    if (!data_path(path, kAccountProfileMaximumPathCharacters, L"games.bin").ok())
        return false;
    u8 record[kRecordBytes];
    const FileReadResult read = file_persistence_read_file(path, {record, sizeof(record)});
    return read.error == FileReadError::missing || (read.ok() && registered_games_decode({record, read.bytes}, games));
}
bool registered_games_save(const RegisteredGames& games) noexcept {
    wchar_t path[kAccountProfileMaximumPathCharacters];
    u8 record[kRecordBytes];
    const u32 bytes = registered_games_encode(games, {record, sizeof(record)});
    const DataPathResult built = data_path(path, kAccountProfileMaximumPathCharacters, L"games.bin", true);
    return built.ok() && file_persistence_write_atomic(path, built.length, {record, bytes}).ok();
}
} // namespace maicord
